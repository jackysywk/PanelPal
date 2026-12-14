/* ES8311 + I2S tone generator for the BOX-3 speaker.
 *
 * The ES8311 register init is the vendored espressif/es8311 driver; the shared
 * I2C bus lives in i2c_bus.c (the touch controller needs it too), and we only
 * add the I2S clocking here.
 *
 * Cues are short synthesised tones -- no audio files, nothing to flash.
 */
#include "audio.h"

#include <math.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "i2c_bus.h"
#include "freertos/task.h"

#include "es8311.h"
#include "pins.h"

static const char *TAG = "audio";

#define I2C_PORT        APP_I2C_PORT
#define ES8311_I2C_ADDR 0x18
#define SAMPLE_RATE     16000
#define MCLK_FREQ       (SAMPLE_RATE * 256)
#define CHUNK           256

static i2s_chan_handle_t s_tx;
static es8311_handle_t s_codec;
static QueueHandle_t s_queue;
static bool s_muted;

typedef struct {
    float freq;
    uint16_t ms;
} tone_t;

typedef struct {
    const tone_t *tones;
    uint8_t count;
} pattern_t;

/* rising two-note "ding-dong" */
static const tone_t k_done[] = {{880.0f, 90}, {0.0f, 40}, {1320.0f, 170}};
/* three urgent short blips */
static const tone_t k_approval[] = {{1046.0f, 70}, {0.0f, 60}, {1046.0f, 70}, {0.0f, 60}, {1046.0f, 70}};
/* two lower, slower "question" blips -- distinct from the three urgent
 * approval blips and from the rising done chime */
static const tone_t k_question[] = {{784.0f, 90}, {0.0f, 60}, {784.0f, 90}};
/* low buzz */
static const tone_t k_error[] = {{300.0f, 140}, {0.0f, 60}, {220.0f, 220}};
/* soft single blip */
static const tone_t k_ack[] = {{1568.0f, 45}};

static const pattern_t k_patterns[] = {
    [CUE_NONE] = {NULL, 0},
    [CUE_DONE] = {k_done, sizeof(k_done) / sizeof(k_done[0])},
    [CUE_APPROVAL] = {k_approval, sizeof(k_approval) / sizeof(k_approval[0])},
    [CUE_QUESTION] = {k_question, sizeof(k_question) / sizeof(k_question[0])},
    [CUE_ERROR] = {k_error, sizeof(k_error) / sizeof(k_error[0])},
    [CUE_ACK] = {k_ack, sizeof(k_ack) / sizeof(k_ack[0])},
};

static esp_err_t i2c_bus_init(void)
{
    return i2c_bus_ensure();
}

static esp_err_t i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "i2s_new_channel");

    const i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK,
            .bclk = PIN_I2S_BCLK,
            .ws = PIN_I2S_WS,
            .dout = PIN_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "i2s_channel_init_std_mode");
    return i2s_channel_enable(s_tx);
}

static esp_err_t codec_init(void)
{
    s_codec = es8311_create(I2C_PORT, ES8311_I2C_ADDR);
    ESP_RETURN_ON_FALSE(s_codec != NULL, ESP_ERR_NO_MEM, TAG, "es8311_create");

    const es8311_clock_config_t clk = {
        .mclk_inverted = false,
        .sclk_inverted = false,
        .mclk_from_mclk_pin = true,
        .mclk_frequency = MCLK_FREQ,
        .sample_frequency = SAMPLE_RATE,
    };
    ESP_RETURN_ON_ERROR(es8311_init(s_codec, &clk, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16), TAG, "es8311_init");
    ESP_RETURN_ON_ERROR(es8311_voice_volume_set(s_codec, 75, NULL), TAG, "es8311_voice_volume_set");
    return es8311_voice_mute(s_codec, false);
}

static void pa_enable(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_PA_EN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_set_level(PIN_PA_EN, 0)); /* amp off while the codec settles */
}

static void play_tone(float freq, uint16_t ms)
{
    if (freq <= 0.0f || ms == 0) {
        /* silence */
        size_t written = 0;
        static int16_t silence[CHUNK];
        int chunks = (SAMPLE_RATE * ms / 1000) / CHUNK;
        for (int i = 0; i < chunks; i++) {
            i2s_channel_write(s_tx, silence, sizeof(silence), &written, pdMS_TO_TICKS(200));
        }
        return;
    }

    const int total = SAMPLE_RATE * (int)ms / 1000;
    const int fade = SAMPLE_RATE / 200; /* 5 ms */
    int16_t buf[CHUNK];
    int done = 0;

    while (done < total) {
        int n = total - done;
        if (n > CHUNK) {
            n = CHUNK;
        }
        for (int i = 0; i < n; i++) {
            int idx = done + i;
            float env = 1.0f;
            if (idx < fade) {
                env = (float)idx / (float)fade;
            } else if (idx > total - fade) {
                env = (float)(total - idx) / (float)fade;
            }
            float phase = 2.0f * (float)M_PI * freq * (float)idx / (float)SAMPLE_RATE;
            buf[i] = (int16_t)(sinf(phase) * env * 9000.0f);
        }
        size_t written = 0;
        i2s_channel_write(s_tx, buf, (size_t)n * sizeof(int16_t), &written, pdMS_TO_TICKS(500));
        done += n;
    }
}

static void audio_task(void *arg)
{
    uint8_t cue;
    for (;;) {
        if (xQueueReceive(s_queue, &cue, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (cue >= sizeof(k_patterns) / sizeof(k_patterns[0])) {
            continue;
        }
        if (s_muted) {
            continue;
        }
        const pattern_t *p = &k_patterns[cue];
        for (int i = 0; i < p->count; i++) {
            play_tone(p->tones[i].freq, p->tones[i].ms);
        }
    }
}

void audio_init(void)
{
    ESP_ERROR_CHECK(i2c_bus_init());
    pa_enable();
    ESP_ERROR_CHECK(i2s_init());
    ESP_ERROR_CHECK(codec_init());

    s_queue = xQueueCreate(8, sizeof(uint8_t));
    configASSERT(s_queue);
    xTaskCreate(audio_task, "audio", 4096, NULL, 4, NULL);

    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_ERROR_CHECK(gpio_set_level(PIN_PA_EN, 1));
    ESP_LOGI(TAG, "codec ready @ %d Hz", SAMPLE_RATE);
}

void audio_play(audio_cue_t cue)
{
    if (s_queue == NULL || cue == CUE_NONE) {
        return;
    }
    if (s_muted) {
        return;
    }
    uint8_t value = (uint8_t)cue;
    xQueueSend(s_queue, &value, 0);
}

void audio_set_muted(bool muted)
{
    s_muted = muted;
}

bool audio_muted(void)
{
    return s_muted;
}
