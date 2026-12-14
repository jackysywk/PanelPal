/* USB Serial/JTAG receive + tiny JSON reader.
 *
 * The wire format is produced by our own bridge (see docs/protocol.md), so it
 * is flat, ASCII-only and free of escapes. That means a 40-line field extractor
 * is enough -- no cJSON dependency, no allocation, no surprises.
 */
#include "link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "audio.h"
#include "lcd.h"
#include "panel.h"
#include "touch.h"
#include "ui.h"

static const char *TAG = "link";

/* NB: LINE_MAX is already defined by newlib's <limits.h>. */
#define BOX_LINE_MAX 4096
#define RX_CHUNK     256
#define STALE_US     (10LL * 1000 * 1000)

panel_t g_panel;

static char s_tx[768];

const char *panel_state_name(panel_state_t st)
{
    switch (st) {
    case PANEL_IDLE:     return "IDLE";
    case PANEL_WORKING:  return "WORKING";
    case PANEL_APPROVAL: return "APPROVAL";
    case PANEL_QUESTION: return "QUESTION";
    case PANEL_DONE:     return "DONE";
    case PANEL_ERROR:    return "ERROR";
    case PANEL_OFFLINE:  return "NO LINK";
    default:             return "?";
    }
}

uint32_t panel_state_color(panel_state_t st)
{
    /* Screen background, RGB888, converted at use site.
     * Idle is graphite on purpose: green is reserved for DONE, so a glance
     * across the room never confuses "nothing happening" with "finished". */
    switch (st) {
    case PANEL_IDLE:     return 0x202227;
    case PANEL_WORKING:  return 0x122A44;
    case PANEL_APPROVAL: return 0x3A2508;
    case PANEL_QUESTION: return 0x281640;
    case PANEL_DONE:     return 0x113421;
    case PANEL_ERROR:    return 0x3A1414;
    case PANEL_OFFLINE:  return 0x1C1C20;
    default:             return 0x1C1C20;
    }
}

uint32_t panel_state_accent(panel_state_t st)
{
    /* Label, mascot antenna and outlines -- the colour that carries meaning. */
    switch (st) {
    case PANEL_IDLE:     return 0x8B93A1;
    case PANEL_WORKING:  return 0x4FA3F7;
    case PANEL_APPROVAL: return 0xF5A524;
    case PANEL_QUESTION: return 0xC792FF;
    case PANEL_DONE:     return 0x3DDC84;
    case PANEL_ERROR:    return 0xFF5C5C;
    case PANEL_OFFLINE:  return 0x787880;
    default:             return 0x787880;
    }
}

char panel_state_letter(panel_state_t st)
{
    switch (st) {
    case PANEL_IDLE:     return 'i';
    case PANEL_WORKING:  return 'w';
    case PANEL_APPROVAL: return 'a';
    case PANEL_QUESTION: return 'q';
    case PANEL_DONE:     return 'd';
    case PANEL_ERROR:    return 'e';
    default:             return 'i';
    }
}

panel_state_t panel_state_from_letter(char c)
{
    switch (c) {
    case 'w': return PANEL_WORKING;
    case 'a': return PANEL_APPROVAL;
    case 'q': return PANEL_QUESTION;
    case 'd': return PANEL_DONE;
    case 'e': return PANEL_ERROR;
    default:  return PANEL_IDLE;
    }
}

/* ------------------------------------------------------------------ */
/* minimal JSON field reader                                           */
/* ------------------------------------------------------------------ */

static const char *find_key(const char *s, const char *key)
{
    char needle[48];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(s, needle);
    if (p == NULL) {
        return NULL;
    }
    p += strlen(needle);
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p != ':') {
        return NULL;
    }
    p++;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static bool json_str(const char *s, const char *key, char *out, size_t out_len)
{
    const char *p = find_key(s, key);
    if (p == NULL || *p != '"') {
        return false;
    }
    p++;
    size_t n = 0;
    while (*p != '"' && *p != '\0' && n + 1 < out_len) {
        if (*p == '\\' && p[1] != '\0') {
            if (p[1] == 'u') {
                /* JSON's \uXXXX (ui-demo / Python's json.dumps emit this for
                 * non-ASCII although the JS plugin sends raw UTF-8). BMP only:
                 * the panel has no astral glyphs anyway. */
                unsigned value = 0;
                int ok = 1;
                for (int k = 0; k < 4; k++) {
                    const char c = p[2 + k];
                    if (c >= '0' && c <= '9') {
                        value = value * 16 + (unsigned)(c - '0');
                    } else if (c >= 'a' && c <= 'f') {
                        value = value * 16 + (unsigned)(c - 'a' + 10);
                    } else if (c >= 'A' && c <= 'F') {
                        value = value * 16 + (unsigned)(c - 'A' + 10);
                    } else {
                        ok = 0;
                        break;
                    }
                }
                if (!ok) {
                    out[n++] = '?';
                    p += 2;
                    continue;
                }
                if (value < 0x80 && n + 1 < out_len) {
                    out[n++] = (char)value;
                } else if (value < 0x800 && n + 2 < out_len) {
                    out[n++] = (char)(0xC0 | (value >> 6));
                    out[n++] = (char)(0x80 | (value & 0x3F));
                } else if (value >= 0x800 && n + 3 < out_len) {
                    out[n++] = (char)(0xE0 | (value >> 12));
                    out[n++] = (char)(0x80 | ((value >> 6) & 0x3F));
                    out[n++] = (char)(0x80 | (value & 0x3F));
                }
                p += 6;
                continue;
            }
            p++;
            switch (*p) {
            case 'n': out[n++] = '\n'; break;
            case 'r': break;
            case 't': out[n++] = ' '; break;
            default: out[n++] = *p; break;
            }
            p++;
            continue;
        }
        out[n++] = *p++;
    }
    out[n] = '\0';
    return true;
}

static bool json_int(const char *s, const char *key, int32_t *out)
{
    const char *p = find_key(s, key);
    if (p == NULL) {
        return false;
    }
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) {
        return false;
    }
    *out = (int32_t)v;
    return true;
}

/* ------------------------------------------------------------------ */
/* state application                                                   */
/* ------------------------------------------------------------------ */

static panel_state_t parse_state(const char *s)
{
    if (strcmp(s, "idle") == 0)     return PANEL_IDLE;
    if (strcmp(s, "working") == 0)  return PANEL_WORKING;
    if (strcmp(s, "approval") == 0) return PANEL_APPROVAL;
    if (strcmp(s, "question") == 0) return PANEL_QUESTION;
    if (strcmp(s, "done") == 0)     return PANEL_DONE;
    if (strcmp(s, "error") == 0)    return PANEL_ERROR;
    return g_panel.st;
}

/* One session record: "<st>|<proj>|<tool>|<el>|<tc>|<acts>".
 * The host sanitises the strings (no '|', no quotes), so splitting on '|' is
 * safe and needs no allocation. Missing tail fields keep their defaults. */
static void parse_session(const char *rec, panel_session_t *out)
{
    char buf[120];
    snprintf(buf, sizeof(buf), "%s", rec);

    char *field[6] = {buf, NULL, NULL, NULL, NULL, NULL};
    int nf = 1;
    for (char *p = buf; *p != '\0' && nf < 6; p++) {
        if (*p == '|') {
            *p = '\0';
            field[nf++] = p + 1;
        }
    }

    memset(out, 0, sizeof(*out));
    out->st = panel_state_from_letter(field[0][0]);
    if (nf > 1) {
        snprintf(out->proj, sizeof(out->proj), "%s", field[1]);
    }
    if (nf > 2 && strcmp(field[2], "-") != 0) {
        snprintf(out->tool, sizeof(out->tool), "%s", field[2]);
    }
    if (nf > 3) {
        out->elapsed = (uint32_t)strtoul(field[3], NULL, 10);
    }
    if (nf > 4) {
        out->tool_calls = (uint32_t)strtoul(field[4], NULL, 10);
    }
    if (nf > 5) {
        out->acts = (uint32_t)strtoul(field[5], NULL, 10);
    }
}

static void apply_payload(const char *body)
{
    char st[16] = {0};
    int32_t v = 0;
    bool question_changed = false;

    if (json_int(body, "seq", &v) && (uint32_t)v == g_panel.seq && g_panel.seq != 0) {
        return; /* duplicate, ignore */
    }
    if (json_int(body, "seq", &v)) {
        g_panel.seq = (uint32_t)v;
    }

    if (json_str(body, "st", st, sizeof(st))) {
        const panel_state_t next = parse_state(st);
        if (next != g_panel.st) {
            switch (next) {
            case PANEL_DONE:     audio_play(CUE_DONE); break;
            case PANEL_APPROVAL: audio_play(CUE_APPROVAL); break;
            case PANEL_ERROR:    audio_play(CUE_ERROR); break;
            default: break;
            }
            ESP_LOGI(TAG, "state %s -> %s", panel_state_name(g_panel.st), panel_state_name(next));
            g_panel.st = next;
        }
    }

    if (json_int(body, "el", &v))  g_panel.elapsed = (uint32_t)v;
    if (json_int(body, "tc", &v))  g_panel.tool_calls = (uint32_t)v;
    if (json_int(body, "acts", &v)) g_panel.acts = (uint32_t)v;

    if (json_int(body, "o", &v)) {
        const unsigned mode = (unsigned)v & 3u;
        if (mode != g_panel.orient) {
            g_panel.orient = (uint8_t)mode;
            ui_set_orient(mode);
            ESP_LOGI(TAG, "orient %u (flip_x=%u flip_y=%u)",
                     mode, mode & 1u, (mode >> 1) & 1u);
        }
    }

    if (json_int(body, "col", &v)) {
        const unsigned mode = (unsigned)v & 3u;
        if (mode != g_panel.color_mode) {
            g_panel.color_mode = (uint8_t)mode;
            lcd_set_color_mode(mode);
            ESP_LOGI(TAG, "colour mode %u (bgr=%u inv=%u)",
                     mode, mode & 1u, (mode >> 1) & 1u);
        }
    }

    if (json_int(body, "cal", &v)) {
        g_panel.cal = (uint8_t)(v < 0 ? 0 : (v > 6 ? 6 : v));
    }

    if (json_int(body, "ct", &v)) {
        g_panel.ct = (uint8_t)(v < 0 ? 0 : v);
    }

    if (json_int(body, "ch", &v)) {
        g_panel.ch = (uint8_t)(v < 0 ? 0 : v);
    }

    if (json_int(body, "diag", &v)) {
        g_panel.diag = (uint8_t)(v != 0);
    }

    if (json_int(body, "tf", &v)) {
        const unsigned mode = (unsigned)v & 3u;
        if (mode != g_panel.touch_transform) {
            g_panel.touch_transform = (uint8_t)mode;
            touch_set_transform(mode);
            ESP_LOGI(TAG, "touch transform %u (flip_x=%u flip_y=%u)",
                     mode, mode & 1u, (mode >> 1) & 1u);
        }
    }

    {
        int32_t ax = 0, ay = 0, bx = 0, by = 0, sw = 0;
        if (json_int(body, "ax", &ax) && json_int(body, "ay", &ay)) {
            touch_affine_t aff = *touch_affine();
            aff.ax = ax;
            aff.ay = ay;
            if (json_int(body, "bx", &bx)) {
                aff.bx = bx;
            }
            if (json_int(body, "by", &by)) {
                aff.by = by;
            }
            if (json_int(body, "sw", &sw)) {
                aff.swap_xy = (uint8_t)(sw != 0);
            }
            touch_set_affine(&aff);
            ESP_LOGI(TAG, "touch affine x=%+ld/256%+ld y=%+ld/256%+ld swap=%u",
                     (long)aff.ax, (long)aff.bx, (long)aff.ay, (long)aff.by,
                     (unsigned)aff.swap_xy);
        }
    }

    json_str(body, "tool", g_panel.tool, sizeof(g_panel.tool));
    json_str(body, "proj", g_panel.proj, sizeof(g_panel.proj));
    json_str(body, "note", g_panel.note, sizeof(g_panel.note));
    /* v2: what the pending approval is about. Absent frames keep whatever the
     * host last said, which is what we want while an approval is up: the
     * 1 s heartbeat republishes the payload and some pushes omit `ask`. */
    if (json_int(body, "aid", &v) && v == 0) {
        g_panel.ask[0] = '\0';
        g_panel.ask_page = 0;
    }
    {
        static char ask_in[sizeof(g_panel.ask)];
        if (json_str(body, "ask", ask_in, sizeof(ask_in)) && strcmp(ask_in, g_panel.ask) != 0) {
            snprintf(g_panel.ask, sizeof(g_panel.ask), "%s", ask_in);
            g_panel.ask_page = 0; /* a different approval starts on page 1 */
        }
    }
    /* A pending ask_user_question. `q` is UTF-8 (newlines escaped in JSON);
     * `qi` is the session row it belongs to. The answer stays on the PC, so
     * this is a notification + preview, paged like `ask`. */
    {
        static char q_in[sizeof(g_panel.q)];
        int32_t qi = -1;
        const bool have_q = json_str(body, "q", q_in, sizeof(q_in));
        const bool have_qi = json_int(body, "qi", &qi);
        const uint8_t next_qi =
            (qi < 0 || qi >= PANEL_MAX_SESSIONS) ? 255u : (uint8_t)qi;
        if (have_q && strcmp(q_in, g_panel.q) != 0) {
            snprintf(g_panel.q, sizeof(g_panel.q), "%s", q_in);
            g_panel.q_page = 0;
            if (g_panel.q[0] != '\0') {
                question_changed = true;
                audio_play(CUE_QUESTION);
            }
        }
        if (have_qi && next_qi != g_panel.qi) {
            g_panel.qi = next_qi;
            g_panel.q_page = 0;
        }
    }

    /* ---- v2: session list, focus, approval id --------------------- */
    {
        char rec[120];
        char key[12];
        int32_t n = 0;
        if (json_int(body, "n", &n)) {
            if (n < 0) {
                n = 0;
            }
            if (n > PANEL_MAX_SESSIONS) {
                n = PANEL_MAX_SESSIONS;
            }
            for (int i = 0; i < n; i++) {
                snprintf(key, sizeof(key), "s%d", i);
                if (json_str(body, key, rec, sizeof(rec))) {
                    parse_session(rec, &g_panel.sess[i]);
                } else {
                    memset(&g_panel.sess[i], 0, sizeof(g_panel.sess[i]));
                }
            }
            for (int i = n; i < PANEL_MAX_SESSIONS; i++) {
                memset(&g_panel.sess[i], 0, sizeof(g_panel.sess[i]));
            }
            g_panel.n_sess = (uint8_t)n;
        }
    }

    if (json_int(body, "f", &v)) {
        if (!g_panel.user_picked && g_panel.n_sess > 0) {
            int idx = (int)v;
            if (idx < 0) {
                idx = 0;
            }
            if (idx >= g_panel.n_sess) {
                idx = g_panel.n_sess - 1;
            }
            g_panel.focus = (uint8_t)idx;
        }
    }

    if (json_int(body, "aid", &v)) {
        const uint16_t next = (uint16_t)(v < 0 ? 0 : v);
        if (next != g_panel.aid) {
            g_panel.aid = next;
            if (next != 0) {
                /* A decision is waiting: jump straight to it, even if the
                 * user was browsing the list. The APPROVAL cue itself is
                 * played by the top-level `st` transition above. */
                for (int i = 0; i < g_panel.n_sess; i++) {
                    if (g_panel.sess[i].st == PANEL_APPROVAL) {
                        g_panel.focus = (uint8_t)i;
                        break;
                    }
                }
                g_panel.view = 1;
                g_panel.user_picked = false;
            }
            ESP_LOGI(TAG, "approval id %u", (unsigned)next);
        }
    }

    /* Only one session -> there is nothing to list, go straight to detail. */
    if (g_panel.n_sess <= 1) {
        g_panel.view = 1;
        g_panel.focus = 0;
    } else if (g_panel.focus >= g_panel.n_sess) {
        g_panel.focus = 0;
    }

    /* A new question brings its session on screen, the same way an approval
     * does; the user can still browse away afterwards. An approval already on
     * screen keeps priority. */
    if (question_changed && g_panel.aid == 0 && g_panel.qi < g_panel.n_sess) {
        g_panel.focus = g_panel.qi;
        g_panel.view = 1;
        g_panel.user_picked = false;
    }

    g_panel.link_alive = true;
    g_panel.last_rx_us = esp_timer_get_time();
}

/* ------------------------------------------------------------------ */
/* io                                                                  */
/* ------------------------------------------------------------------ */

bool link_send_event(const char *json_body)
{
    const int n = snprintf(s_tx, sizeof(s_tx), "@H1|%s\n", json_body);
    if (n <= 0) {
        return false;
    }
    const int w = usb_serial_jtag_write_bytes(s_tx, (size_t)n, 0);
    return w == n;
}

void link_send_ack(int idx)
{
    char body[64];
    snprintf(body, sizeof(body), "{\"v\":2,\"ev\":\"ack\",\"i\":%d}", idx);
    link_send_event(body);
}

static void handle_line(char *line)
{
    if (strncmp(line, "@D1|", 4) == 0) {
        apply_payload(line + 4);
    }
}

static void rx_task(void *arg)
{
    static char acc[BOX_LINE_MAX];
    static char chunk[RX_CHUNK];
    size_t acc_len = 0;

    for (;;) {
        const int n = usb_serial_jtag_read_bytes(chunk, sizeof(chunk), pdMS_TO_TICKS(100));
        if (n <= 0) {
            continue;
        }
        for (int i = 0; i < n; i++) {
            const char c = chunk[i];
            if (c == '\r') {
                continue;
            }
            if (c == '\n') {
                acc[acc_len] = '\0';
                handle_line(acc);
                acc_len = 0;
                continue;
            }
            if (acc_len < sizeof(acc) - 1) {
                acc[acc_len++] = c;
            } else {
                acc_len = 0; /* overflow: drop the line */
            }
        }
    }
}

void link_tick(void)
{
    if (!g_panel.link_alive) {
        return;
    }
    if (esp_timer_get_time() - g_panel.last_rx_us > STALE_US) {
        g_panel.link_alive = false;
        if (g_panel.st != PANEL_OFFLINE) {
            ESP_LOGW(TAG, "link stale -> OFFLINE");
            g_panel.st = PANEL_OFFLINE;
        }
    }
}

void link_init(void)
{
    /* Not const: the driver API does not take a const pointer. */
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 2048,
        .rx_buffer_size = 2048,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));

    memset(&g_panel, 0, sizeof(g_panel));
    g_panel.st = PANEL_OFFLINE;
    g_panel.orient = (uint8_t)PANEL_DEFAULT_ORIENT;
    g_panel.color_mode = (uint8_t)PANEL_DEFAULT_COLOR;
    g_panel.touch_transform = (uint8_t)PANEL_TOUCH_TRANSFORM;
    g_panel.qi = 255u; /* no question row */

    xTaskCreate(rx_task, "rx", 4096, NULL, 6, NULL);
}
