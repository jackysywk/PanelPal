/* ESP32-S3-BOX-3 agent status panel -- M2 (screen + sound).
 *
 * Buttons (BOX-3):
 *   GPIO1 (MUTE)   toggle sound
 *   GPIO0 (CONFIG) acknowledge -> clears DONE, asks the bridge to reset
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "audio.h"
#include "i2c_bus.h"
#include "lcd.h"
#include "link.h"
#include "panel.h"
#include "pins.h"
#include "touch.h"
#include "ui.h"

#define UI_PERIOD_MS 250

#define BUTTON_ACTIVE_LEVEL 0
#define DEBOUNCE_MS         25

typedef struct {
    gpio_num_t pin;
    int stable;      /* debounced level */
    int64_t changed; /* last raw change, us */
} button_t;

static button_t s_btn_mute = {.pin = PIN_BTN_MUTE, .stable = 1};
static button_t s_btn_ack = {.pin = PIN_BTN_CONFIG, .stable = 1};

static void buttons_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_BTN_MUTE) | (1ULL << PIN_BTN_CONFIG),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

static void toggle_mute(void)
{
    /* Mute first, then confirm only when sound is coming back: muting has to be
     * silent (that is the whole point), unmuting should be audible so you know
     * it worked. The old code let CUE_ACK through even when muted, which made
     * "mute" look broken -- every tap still beeped. */
    const bool next_muted = !audio_muted();
    audio_set_muted(next_muted);
    if (!next_muted) {
        audio_play(CUE_ACK);
    }
    g_panel.muted = next_muted;

    char body[96];
    snprintf(body, sizeof(body),
             "{\"v\":2,\"ev\":\"mute\",\"muted\":%s}",
             g_panel.muted ? "true" : "false");
    link_send_event(body);
}

/* One tap handler for the touch panel. The UI owns the geometry, so this is
 * only the policy: which hit box becomes which DSH action. */
static void handle_tap(int x, int y)
{
    if (g_panel.cal != 0) {
        return; /* calibration cards are look-only */
    }

    const ui_target_t target = ui_hit_test(&g_panel, x, y);
    char body[128];

    /* Flash whatever was hit. The screen is muted most of the time, so without
     * this a correct tap and a dead panel look exactly the same. */
    if (target.what != UI_HIT_NONE) {
        g_panel.press_hit = (uint8_t)target.what;
        g_panel.press_until_ms = (uint32_t)(esp_timer_get_time() / 1000) + 260;
    }

    switch (target.what) {
    case UI_HIT_MUTE:
        toggle_mute();
        break;

    case UI_HIT_BACK:
        ui_nav_home(&g_panel);
        audio_play(CUE_ACK);
        link_send_event("{\"v\":2,\"ev\":\"nav\",\"v2\":\"home\"}");
        break;

    case UI_HIT_ROW:
        ui_nav_detail(&g_panel, target.idx);
        audio_play(CUE_ACK);
        snprintf(body, sizeof(body),
                 "{\"v\":2,\"ev\":\"nav\",\"v2\":\"detail\",\"i\":%d}", target.idx);
        link_send_event(body);
        break;

    case UI_HIT_APPROVE:
    case UI_HIT_DENY:
        snprintf(body, sizeof(body),
                 "{\"v\":2,\"ev\":\"act\",\"a\":\"%s\",\"aid\":%u,\"i\":%u}",
                 target.what == UI_HIT_APPROVE ? "allow" : "deny",
                 (unsigned)g_panel.aid, (unsigned)g_panel.focus);
        link_send_event(body);
        audio_play(CUE_ACK);
        /* Optimistic: the host answers with `aid:0`, but clearing it here
         * stops a second tap from sending a duplicate decision. */
        g_panel.aid = 0;
        break;

    case UI_HIT_ACK:
        link_send_ack((int)g_panel.focus);
        audio_play(CUE_ACK);
        break;

    case UI_HIT_ASK: {
        /* A long approval text is paged: 2 short lines on page 1, then 4
         * full-width lines per page. */
        const int pages = ui_ask_page_count(&g_panel);
        if (pages > 1) {
            g_panel.ask_page = (uint8_t)(((int)g_panel.ask_page + 1) % pages);
            audio_play(CUE_ACK);
        }
        break;
    }

    case UI_HIT_QUESTION: {
        /* The question (header, prompt and option labels) is paged: 4 lines
         * per page, page 1 beside Barry and later pages full width. */
        const int pages = ui_question_page_count(&g_panel);
        if (pages > 1) {
            g_panel.q_page = (uint8_t)(((int)g_panel.q_page + 1) % pages);
            audio_play(CUE_ACK);
        }
        break;
    }

    default:
        break; /* empty space does nothing -- no ack spam */
    }

    /* Redraw at once instead of waiting for the 250 ms tick, so the press flash
     * is actually seen and navigations feel immediate. */
    if (target.what != UI_HIT_NONE) {
        ui_render(&g_panel, (uint32_t)(esp_timer_get_time() / 1000));
    }
}

/* returns true on a falling edge (press) */
static bool button_pressed(button_t *btn)
{
    const int raw = gpio_get_level(btn->pin);
    const int64_t now = esp_timer_get_time();
    if (raw != btn->stable) {
        if (now - btn->changed > DEBOUNCE_MS * 1000LL) {
            btn->stable = raw;
            btn->changed = now;
            return raw == BUTTON_ACTIVE_LEVEL;
        }
    } else {
        btn->changed = now;
    }
    return false;
}

void app_main(void)
{
    ESP_LOGI("main", "status panel M2 booting");

    buttons_init();
    link_init();
    i2c_bus_ensure(); /* touch + codec share this bus */
    touch_prepare();  /* INT low while the shared reset line pulses */

    lcd_init();
    ui_init();
    ui_boot_screen();

    audio_init();

    vTaskDelay(pdMS_TO_TICKS(200));

    if (touch_init() == ESP_OK) {
        g_panel.touch_present = true;
        g_panel.touch_transform = (uint8_t)touch_transform();
        char body[96];
        snprintf(body, sizeof(body),
                 "{\"v\":1,\"ev\":\"boot\",\"fw\":\"%s\",\"touch\":\"0x%02X\"}",
                 PANEL_FW_VERSION, touch_address());
        link_send_event(body);
    } else {
        link_send_event("{\"v\":1,\"ev\":\"boot\",\"fw\":\"" PANEL_FW_VERSION "\",\"touch\":\"none\"}");
    }

    audio_play(CUE_ACK);

    int64_t last_beat = 0;
    int64_t last_ui = 0;
    int64_t last_diag = 0;

    for (;;) {
        if (button_pressed(&s_btn_mute)) {
            toggle_mute();
        }

        if (button_pressed(&s_btn_ack)) {
            link_send_ack((int)g_panel.focus);
            audio_play(CUE_ACK);
        }

        touch_point_t tp;
        if (touch_poll(&tp) > 0) {
            g_panel.touching = tp.down;
            g_panel.tx = tp.x;
            g_panel.ty = tp.y;
            if (tp.pressed) {
                char body[160];
                snprintf(body, sizeof(body),
                         "{\"v\":1,\"ev\":\"tap\",\"x\":%d,\"y\":%d,"
                         "\"rx\":%d,\"ry\":%d,\"st\":%u,\"n\":%u}",
                         tp.x, tp.y, tp.raw_x, tp.raw_y,
                         (unsigned)tp.status, (unsigned)tp.points);
                link_send_event(body);
                handle_tap(tp.x, tp.y);
            }
        }

        link_tick();

        const int64_t now = esp_timer_get_time();

        if (g_panel.diag > 0 && now - last_diag > 150000LL) {
            last_diag = now;
            g_panel.diag--;
            char detail[160];
            touch_diag(detail, sizeof(detail));
            char body[224];
            snprintf(body, sizeof(body), "{\"v\":1,\"ev\":\"tdiag\",\"d\":\"%s\"}", detail);
            link_send_event(body);
        } else if (g_panel.cal == 3 && now - last_diag > 400000LL) {
            /* Touch-test screen: stream the raw registers so the PC can see
             * what the controller holds while a finger is down. */
            last_diag = now;
            char detail[160];
            touch_diag(detail, sizeof(detail));
            char body[224];
            snprintf(body, sizeof(body), "{\"v\":1,\"ev\":\"tdiag\",\"d\":\"%s\"}", detail);
            link_send_event(body);
        }

        if (now - last_ui > UI_PERIOD_MS * 1000LL) {
            last_ui = now;
            ui_render(&g_panel, (uint32_t)(now / 1000));
        }

        if (now - last_beat > 5000000LL) {
            last_beat = now;
            char body[160];
            snprintf(body, sizeof(body),
                     "{\"v\":1,\"ev\":\"hb\",\"fw\":\"%s\",\"up\":%lld,\"st\":\"%s\",\"muted\":%s,"
                     "\"o\":%u,\"col\":%u,\"cal\":%u,\"tf\":%u,\"tp\":%s}",
                     PANEL_FW_VERSION, now / 1000000LL, panel_state_name(g_panel.st),
                     g_panel.muted ? "true" : "false", (unsigned)g_panel.orient,
                     (unsigned)g_panel.color_mode, (unsigned)g_panel.cal,
                     (unsigned)g_panel.touch_transform,
                     g_panel.touch_present ? "true" : "false");
            link_send_event(body);
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
