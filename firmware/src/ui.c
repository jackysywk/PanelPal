/* Hand-rolled UI: a 320x240 RGB565 framebuffer plus ASCII and CJK bitmap fonts.
 *
 * No LVGL: the panel only ever shows one screen, so a few hundred lines of
 * primitives are simpler, faster to boot and impossible to version-conflict.
 */
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "lcd.h"
#include "panel.h"

#include "font_16x32.h"
#include "font_8x16.h"
#include "font_cjk.h"

/* The ILI9341 wants each 16-bit pixel high byte first, but esp_lcd's SPI panel
 * IO DMA-s any buffer in memory order -- i.e. little endian, low byte first.
 * Without this swap every pixel arrives byte-reversed, which does not look like
 * an R/B mix but like the channels rotating: sending red (0xF800) lands as
 * 0x00F8 (blue), green (0x07E0) as 0xE007 (red), blue (0x001F) as 0x1F00
 * (green). Found with tools/color-wizard.py; keep the swap here so every colour
 * in this file stays "normal" RGB565. */
#define RGB565(r, g, b) \
    ((uint16_t)__builtin_bswap16((uint16_t)((((r) & 0xF8) << 8) | \
                                            (((g) & 0xFC) << 3) | \
                                            (((b) & 0xF8) >> 3))))

/* Tap targets for the calibration wizard, in screen pixels. tools/touch-cal.py
 * carries the same list in the same order. */
static const struct {
    int16_t x;
    int16_t y;
} s_cal_points[PANEL_CAL_POINTS] = {
    {24, 24},
    {LCD_H_RES - 24, 24},
    {24, LCD_V_RES - 24},
    {LCD_H_RES - 24, LCD_V_RES - 24},
    {LCD_H_RES / 2, LCD_V_RES / 2},
};

static uint16_t s_bg;
static uint16_t s_fg;
static uint16_t s_dim;
static unsigned s_orient = PANEL_DEFAULT_ORIENT; /* bit0 = flip x, bit1 = flip y */

void ui_set_orient(unsigned mode)
{
    s_orient = mode & 3u;
}

static inline bool flip_x(void)
{
    return (s_orient & 1u) != 0;
}

static inline bool flip_y(void)
{
    return (s_orient & 2u) != 0;
}

static inline void put_pixel(int x, int y, uint16_t color)
{
    if (x < 0 || y < 0 || x >= LCD_H_RES || y >= LCD_V_RES) {
        return;
    }
    if (flip_x()) {
        x = LCD_H_RES - 1 - x;
    }
    if (flip_y()) {
        y = LCD_V_RES - 1 - y;
    }
    lcd_framebuffer()[y * LCD_H_RES + x] = color;
}

static void fill_rect(int x, int y, int w, int h, uint16_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    /* The colour is uniform, so mirroring the span is just a new start x. */
    if (flip_x()) {
        x = LCD_H_RES - x - w;
    }
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > LCD_H_RES ? LCD_H_RES : x + w;
    for (int row = 0; row < h; row++) {
        int yy = flip_y() ? (LCD_V_RES - 1 - (y + row)) : (y + row);
        if (yy < 0 || yy >= LCD_V_RES) {
            continue;
        }
        uint16_t *dst = lcd_framebuffer() + yy * LCD_H_RES;
        for (int col = x0; col < x1; col++) {
            dst[col] = color;
        }
    }
}

/* Integer square root: rounded corners need `sqrt(r*r - dy*dy)` and pulling in
 * libm for a handful of corner rows on a 240 MHz part is not worth it. */
static int isqrt_i(int v)
{
    if (v <= 0) {
        return 0;
    }
    int x = v;
    int y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + v / x) / 2;
    }
    return x;
}

/* Rounded rectangle, drawn as one span per row. Same maths as
 * tools/design_mock.py:_row_inset, so the mock and the panel cannot drift. */
static void fill_round_rect(int x, int y, int w, int h, int r, uint16_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    if (r > w / 2) {
        r = w / 2;
    }
    if (r > h / 2) {
        r = h / 2;
    }
    for (int row = 0; row < h; row++) {
        int inset = 0;
        if (r > 0 && (row < r || row >= h - r)) {
            const int from_edge = row < r ? row : (h - 1 - row);
            const int dy = r - from_edge - 1;
            inset = r - isqrt_i(r * r - dy * dy);
        }
        fill_rect(x + inset, y + row, w - 2 * inset, 1, color);
    }
}

static void fill_circle(int cx, int cy, int r, uint16_t color)
{
    if (r <= 0) {
        return;
    }
    for (int dy = -r; dy <= r; dy++) {
        const int dx = isqrt_i(r * r - dy * dy);
        fill_rect(cx - dx, cy + dy, 2 * dx + 1, 1, color);
    }
}

static void draw_line(int x0, int y0, int x1, int y1, int thickness, uint16_t color)
{
    const int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    const int steps = dx > dy ? dx : dy;
    const int half = thickness > 1 ? thickness / 2 : 0;
    if (steps == 0) {
        fill_rect(x0 - half, y0 - half, thickness, thickness, color);
        return;
    }
    for (int i = 0; i <= steps; i++) {
        const int x = x0 + (x1 - x0) * i / steps;
        const int y = y0 + (y1 - y0) * i / steps;
        fill_rect(x - half, y - half, thickness, thickness, color);
    }
}

/* Barycentric triangle fill -- used for the mascot's ears and nose. */
static void fill_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color)
{
    int minx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    int maxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    int miny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    int maxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    const int d = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2);
    const int step = d < 0 ? -1 : 1;
    for (int py = miny; py <= maxy; py++) {
        for (int px = minx; px <= maxx; px++) {
            const int a = ((y1 - y2) * (px - x2) + (x2 - x1) * (py - y2)) * step;
            const int b = ((y2 - y0) * (px - x2) + (x0 - x2) * (py - y2)) * step;
            if (a >= 0 && b >= 0 && (a + b) <= (d * step)) {
                put_pixel(px, py, color);
            }
        }
    }
}

static void draw_glyph(int x, int y, const uint8_t *glyph, int cell_w, int cell_h, uint16_t color)
{
    const int bytes_per_row = cell_w / 8;
    for (int row = 0; row < cell_h; row++) {
        for (int byte_index = 0; byte_index < bytes_per_row; byte_index++) {
            const uint8_t bits = glyph[row * bytes_per_row + byte_index];
            if (bits == 0) {
                continue;
            }
            for (int bit = 0; bit < 8; bit++) {
                if (bits & (1 << (7 - bit))) {
                    put_pixel(x + byte_index * 8 + bit, y + row, color);
                }
            }
        }
    }
}

static int text_width(const char *s, int cell_w)
{
    return (int)strlen(s) * cell_w;
}

static void draw_text(int x, int y, const char *s, uint16_t color, int big)
{
    const uint8_t *font = big ? (const uint8_t *)font16x32 : (const uint8_t *)font8x16;
    const int cell_w = big ? FONT16X32_W : FONT8X16_W;
    const int cell_h = big ? FONT16X32_H : FONT8X16_H;
    const int first = big ? FONT16X32_FIRST : FONT8X16_FIRST;
    const int count = big ? FONT16X32_COUNT : FONT8X16_COUNT;

    for (const char *p = s; *p; p++) {
        int code = (unsigned char)*p;
        if (code < first || code >= first + count) {
            code = '?';
        }
        const uint8_t *glyph = font + (size_t)(code - first) * (cell_w / 8) * cell_h;
        draw_glyph(x, y, glyph, cell_w, cell_h, color);
        x += cell_w;
    }
}

static void draw_text_centered(int y, const char *s, uint16_t color, int big)
{
    const int cell_w = big ? FONT16X32_W : FONT8X16_W;
    draw_text((LCD_H_RES - text_width(s, cell_w)) / 2, y, s, color, big);
}

/* ---- UTF-8 / CJK text (the question screen) ------------------------- */

/* Decode one UTF-8 code point. Invalid or truncated sequences become '?' and
 * consume one byte, so a bad byte can never stall a drawing loop. */
static size_t utf8_decode(const char *s, uint32_t *out)
{
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) {
        *out = p[0];
        return 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1] != 0 && (p[1] & 0xC0) == 0x80) {
        *out = ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] != 0 && p[2] != 0
        && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *out = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6)
            | (uint32_t)(p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] != 0 && p[2] != 0 && p[3] != 0
        && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80
        && (p[3] & 0xC0) == 0x80) {
        *out = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12)
            | ((uint32_t)(p[2] & 0x3F) << 6) | (uint32_t)(p[3] & 0x3F);
        return 4;
    }
    *out = '?';
    return 1;
}

static const uint8_t *cjk_glyph(uint32_t cp)
{
    if (cp >= FONT_CJK_URO_FIRST && cp - FONT_CJK_URO_FIRST < FONT_CJK_URO_COUNT) {
        return font_cjk_uro[cp - FONT_CJK_URO_FIRST];
    }
    int lo = 0;
    int hi = FONT_CJK_EXTRA_COUNT - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const uint32_t code = font_cjk_extra_codes[mid];
        if (code == cp) {
            return font_cjk_extra_glyphs[mid];
        }
        if (code < cp) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return NULL;
}

static int utf8_cell_width(uint32_t cp)
{
    if (cp < 0x80) {
        return FONT8X16_W;
    }
    return cjk_glyph(cp) != NULL ? FONT_CJK_W : FONT8X16_W;
}

/* ASCII keeps the 8x16 font, covered CJK uses 16x16, and anything unknown
 * becomes a '?' so no byte is ever silently lost. */
static int draw_char_utf8(int x, int y, const char *s, uint16_t color)
{
    uint32_t cp = 0;
    (void)utf8_decode(s, &cp);
    if (cp >= 0x80) {
        const uint8_t *glyph = cjk_glyph(cp);
        if (glyph != NULL) {
            draw_glyph(x, y, glyph, FONT_CJK_W, FONT_CJK_H, color);
            return FONT_CJK_W;
        }
        cp = '?';
    }
    int code = (int)cp;
    if (code < FONT8X16_FIRST || code >= FONT8X16_FIRST + FONT8X16_COUNT) {
        code = '?';
    }
    const uint8_t *glyph = (const uint8_t *)font8x16
        + (size_t)(code - FONT8X16_FIRST) * FONT8X16_H;
    draw_glyph(x, y, glyph, FONT8X16_W, FONT8X16_H, color);
    return FONT8X16_W;
}

static void draw_text_utf8_n(int x, int y, const char *s, size_t nbytes, uint16_t color)
{
    size_t i = 0;
    while (i < nbytes) {
        uint32_t cp = 0;
        const size_t adv = utf8_decode(s + i, &cp);
        x += draw_char_utf8(x, y, s + i, color);
        i += adv;
    }
}

static uint16_t from_rgb888(uint32_t rgb)
{
    return RGB565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

/* Test card for finding the screen orientation.
 *
 * The status screen is almost symmetric, so a flipped copy of it is hard to
 * judge from across a desk. This one is deliberately lopsided: yellow block
 * top-left, red bar along the bottom, "TOP" tucked in the top-right corner.
 * If any of that is in the wrong place, the orientation is wrong.
 */
static void render_calib(const panel_t *p)
{
    const uint16_t white = RGB565(0xFF, 0xFF, 0xFF);
    const uint16_t yellow = RGB565(0xFF, 0xC8, 0x00);
    const uint16_t red = RGB565(0xD0, 0x10, 0x10);
    const uint16_t green = RGB565(0x30, 0xE0, 0x30);

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, RGB565(0x10, 0x10, 0x14));

    fill_rect(0, 0, 120, 70, yellow);                                  /* top-left block */
    fill_rect(0, LCD_V_RES - 24, LCD_H_RES, 24, red);                  /* bottom bar */
    draw_text(LCD_H_RES - 4 * FONT8X16_W - 6, 4, "TOP", white, 0);     /* top-right tag */

    draw_text_centered(92, "ORIENT", white, 1);

    char buf[8];
    snprintf(buf, sizeof(buf), "%u", (unsigned)(p->orient & 3u));
    draw_text_centered(140, buf, green, 1);

    lcd_flush();
}

/* Colour test card: six labelled patches plus the current mode number.
 *
 * If the panel has the red/blue element order backwards, the patch above "RED"
 * comes out blue; if it needs INVON, everything looks like a photo negative.
 * Either way the mismatch is obvious against the labels.
 */
static void calib_patch(int x, int y, int w, int h, uint16_t color, const char *label)
{
    fill_rect(x, y, w, h, color);
    const int tw = text_width(label, FONT8X16_W);
    draw_text(x + (w - tw) / 2, y + h + 4, label, RGB565(0xFF, 0xFF, 0xFF), 0);
}

static void render_color(const panel_t *p)
{
    const unsigned mode = p->color_mode & 3u;

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, RGB565(0x00, 0x00, 0x00));

    calib_patch(16, 8, 88, 56, RGB565(0xFF, 0x00, 0x00), "RED");
    calib_patch(116, 8, 88, 56, RGB565(0x00, 0xFF, 0x00), "GREEN");
    calib_patch(216, 8, 88, 56, RGB565(0x00, 0x00, 0xFF), "BLUE");

    calib_patch(16, 100, 88, 56, RGB565(0xFF, 0xFF, 0xFF), "WHITE");
    calib_patch(116, 100, 88, 56, RGB565(0x80, 0x80, 0x80), "GRAY");
    calib_patch(216, 100, 88, 56, RGB565(0x08, 0x08, 0x08), "BLACK");

    char buf[32];
    snprintf(buf, sizeof(buf), "mode %u  bgr=%u inv=%u",
             mode, mode & 1u, (mode >> 1) & 1u);
    draw_text_centered(LCD_V_RES - 20, buf, RGB565(0xFF, 0xFF, 0x00), 0);

    lcd_flush();
}

/* Touch test card: follows the finger, prints the mapped coordinates, and
 * outlines the mute hot corner so the hit box is visible while testing. */
static void render_touch_test(const panel_t *p)
{
    const uint16_t white = RGB565(0xFF, 0xFF, 0xFF);
    const uint16_t cyan = RGB565(0x40, 0xD0, 0xE0);
    const uint16_t dim = RGB565(0x50, 0x58, 0x60);

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, RGB565(0x0C, 0x12, 0x18));

    /* hit box for mute, same numbers main.c uses */
    fill_rect(LCD_H_RES - UI_MUTE_W, 0, UI_MUTE_W, UI_MUTE_H, RGB565(0x20, 0x28, 0x30));
    draw_text(LCD_H_RES - UI_MUTE_W + 12, 3, "MUTE", cyan, 0);
    draw_text(8, 3, "TOUCH TEST", white, 0);

    if (!p->touch_present) {
        draw_text_centered(108, "no controller found", RGB565(0xC0, 0x60, 0x60), 0);
        lcd_flush();
        return;
    }

    char buf[32];
    snprintf(buf, sizeof(buf), "x %3d  y %3d", p->tx, p->ty);
    draw_text_centered(190, buf, p->touching ? cyan : dim, 1);

    /* crosshair at the last point */
    if (p->tx > 0 || p->ty > 0) {
        fill_rect(p->tx - 12, p->ty, 25, 2, white);
        fill_rect(p->tx, p->ty - 12, 2, 25, white);
        fill_rect(p->tx - 3, p->ty - 3, 7, 7, p->touching ? cyan : dim);
    }

    lcd_flush();
}

/* One target at a time for the calibration wizard. tools/touch-cal.py asks for
 * target N, waits for the tap, then asks for N+1 -- so every raw reading is
 * paired with the pixel it was supposed to hit. */
static void render_cal_target(const panel_t *p)
{
    const unsigned idx = (unsigned)(p->ct % PANEL_CAL_POINTS);
    const int cx = s_cal_points[idx].x;
    const int cy = s_cal_points[idx].y;
    const uint16_t cyan = RGB565(0x40, 0xD0, 0xE0);
    const uint16_t white = RGB565(0xFF, 0xFF, 0xFF);
    const int r = 22;

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, RGB565(0x08, 0x0A, 0x0E));

    /* arms + square ring around the target */
    fill_rect(cx - 40, cy - 1, 81, 2, cyan);
    fill_rect(cx - 1, cy - 40, 2, 81, cyan);
    fill_rect(cx - r, cy - r, 2 * r, 2, cyan);
    fill_rect(cx - r, cy + r - 2, 2 * r, 2, cyan);
    fill_rect(cx - r, cy - r, 2, 2 * r, cyan);
    fill_rect(cx + r - 2, cy - r, 2, 2 * r, cyan);
    fill_rect(cx - 3, cy - 3, 7, 7, white);

    /* live marker so the user can see their finger being tracked */
    if (p->touching) {
        fill_rect(p->tx - 6, p->ty - 6, 13, 2, RGB565(0xFF, 0x60, 0x60));
        fill_rect(p->tx - 6, p->ty + 5, 13, 2, RGB565(0xFF, 0x60, 0x60));
    }

    char buf[24];
    snprintf(buf, sizeof(buf), "TAP %u/%u", idx + 1, (unsigned)PANEL_CAL_POINTS);
    draw_text(6, 4, buf, white, 0);
    draw_text_centered(LCD_V_RES - 20, "aim at the cross", RGB565(0x80, 0x88, 0x90), 0);

    lcd_flush();
}

/* Six labelled patches at once: no mode cycling, no memory test. Whatever the
 * panel does to the colours, the labels stay put, so "RED shows up blue" is
 * something you can just read off the screen. */
static void render_color6(const panel_t *p)
{
    static const struct {
        uint8_t r, g, b;
        const char *label;
    } patches[6] = {
        {0xFF, 0x00, 0x00, "RED"},
        {0x00, 0xFF, 0x00, "GREEN"},
        {0x00, 0x00, 0xFF, "BLUE"},
        {0xFF, 0xFF, 0x00, "YELLOW"},
        {0x00, 0xFF, 0xFF, "CYAN"},
        {0xFF, 0x00, 0xFF, "MAGENTA"},
    };

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, RGB565(0x08, 0x08, 0x0A));

    for (int i = 0; i < 6; i++) {
        const int col = i % 3;
        const int row = i / 3;
        const int px = 8 + col * 104;
        const int py = 8 + row * 112;

        fill_rect(px, py, 96, 76, RGB565(patches[i].r, patches[i].g, patches[i].b));
        const int tw = text_width(patches[i].label, FONT8X16_W);
        draw_text(px + (96 - tw) / 2, py + 80, patches[i].label,
                  RGB565(0xFF, 0xFF, 0xFF), 0);
    }

    char buf[24];
    snprintf(buf, sizeof(buf), "colour mode %u", (unsigned)(p->color_mode & 3u));
    draw_text_centered(LCD_V_RES - 14, buf, RGB565(0x80, 0x88, 0x90), 0);

    lcd_flush();
}

/* "PLEASE CHOOSE RED": six swatches, tap the one that looks like the colour
 * being asked for. Reads the channel mapping straight off the human instead of
 * asking them to remember what four timed modes looked like.
 *
 * Swatch order (tools/color-wizard.py uses the same geometry):
 *   1 red      2 green    3 blue
 *   4 cyan     5 magenta  6 yellow
 */
static const uint8_t s_choose_swatches[6][3] = {
    {0xFF, 0x00, 0x00},
    {0x00, 0xFF, 0x00},
    {0x00, 0x00, 0xFF},
    {0x00, 0xFF, 0xFF},
    {0xFF, 0x00, 0xFF},
    {0xFF, 0xFF, 0x00},
};

#define CHOOSE_COL_X(i) (8 + ((i) % 3) * 104)
#define CHOOSE_ROW_Y(i) (44 + ((i) / 3) * 84)
#define CHOOSE_W        96
#define CHOOSE_H        60

static void render_choose_colour(const panel_t *p)
{
    static const char *prompts[3] = {
        "PLEASE CHOOSE RED",
        "PLEASE CHOOSE GREEN",
        "PLEASE CHOOSE BLUE",
    };
    const unsigned which = (unsigned)(p->ch % 3u);

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, RGB565(0x08, 0x08, 0x0A));
    draw_text_centered(12, prompts[which], RGB565(0xFF, 0xFF, 0xFF), 0);

    for (int i = 0; i < 6; i++) {
        const int px = CHOOSE_COL_X(i);
        const int py = CHOOSE_ROW_Y(i);
        fill_rect(px, py, CHOOSE_W, CHOOSE_H,
                  RGB565(s_choose_swatches[i][0], s_choose_swatches[i][1],
                         s_choose_swatches[i][2]));

        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        const int tw = text_width(num, FONT8X16_W);
        draw_text(px + (CHOOSE_W - tw) / 2, py + CHOOSE_H + 4, num,
                  RGB565(0xD0, 0xD8, 0xE0), 0);
    }

    /* live finger marker so the tap is obviously registered */
    if (p->touching) {
        fill_rect(p->tx - 7, p->ty - 7, 15, 2, RGB565(0xFF, 0xFF, 0xFF));
        fill_rect(p->tx - 7, p->ty + 6, 15, 2, RGB565(0xFF, 0xFF, 0xFF));
    }

    lcd_flush();
}

/* ================================================================== */
/* M4 screen: mascot, buttons, home list / detail                      */
/* ================================================================== */

#define UI_TOPBAR_H 24
#define UI_ROW_TOP  30
#define UI_ROW_H    54
#define UI_ROW_GAP  58
#define UI_FOOTER_H 26
#define UI_BTN_Y    168
#define UI_BTN_H    56

typedef enum {
    UI_ICON_NONE = 0,
    UI_ICON_CHECK,
    UI_ICON_CROSS,
    UI_ICON_BACK,
    UI_ICON_SPEAKER,
    UI_ICON_SPEAKER_MUTED,
} ui_icon_t;

/* Move every channel by `delta` (clamped). Used to derive row and strip
 * colours from the state background without keeping a second palette. */
static uint32_t shift_rgb(uint32_t rgb, int delta)
{
    int r = (int)((rgb >> 16) & 0xFF) + delta;
    int g = (int)((rgb >> 8) & 0xFF) + delta;
    int b = (int)(rgb & 0xFF) + delta;
    if (r < 0) {
        r = 0;
    } else if (r > 255) {
        r = 255;
    }
    if (g < 0) {
        g = 0;
    } else if (g > 255) {
        g = 255;
    }
    if (b < 0) {
        b = 0;
    } else if (b > 255) {
        b = 255;
    }
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Which colour the whole screen should be: the most urgent session wins, so a
 * glance from across the room still tells you whether anything needs you. */
static panel_state_t summary_state(const panel_t *p)
{
    static const panel_state_t order[] = {
        PANEL_APPROVAL, PANEL_QUESTION, PANEL_ERROR, PANEL_WORKING,
        PANEL_DONE, PANEL_IDLE,
    };
    if (p->n_sess == 0) {
        return p->st;
    }
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
        for (int i = 0; i < p->n_sess; i++) {
            if (p->sess[i].st == order[k]) {
                return order[k];
            }
        }
    }
    return PANEL_IDLE;
}

/* One ear with a blunted tip: a trapezoid plus a disc on its top edge. Barry's
 * ears were rounded, never sharp spikes, and that is most of his silhouette. */
static void draw_ear(int ex, int base, int tipx, int tipy, int hb, int ht, uint16_t color)
{
    fill_tri(ex - hb, base, ex + hb, base, tipx + ht, tipy + ht, color);
    fill_tri(ex - hb, base, tipx + ht, tipy + ht, tipx - ht, tipy + ht, color);
    fill_circle(tipx, tipy + ht, ht, color);
}

/* Barry: the panel's mascot -- a sandy dog with big erect ears, a cream muzzle
 * and the orange collar he always wore. The collar and the open grin are what
 * make him readable down at 46 px, so both survive every size.
 *
 * Geometry is kept in step with tools/design_mock.py:barry, which renders the
 * same primitives at 1:1: if the mock and the panel disagree, the mock is right
 * and this function is the bug.
 *
 * Expressions: idle/offline half-closed eyes, working/approval round eyes plus
 * the grin, done a happy squint, error crossed eyes and drooping ears. */
static void draw_mascot(int x, int y, int s, panel_state_t st, uint32_t ms)
{
    const bool grey = (st == PANEL_OFFLINE);
    const bool droop = (st == PANEL_ERROR || st == PANEL_OFFLINE);
    /* He is a smiling dog in every state but the error one; the eyes are what
     * carry the difference between idle, working, waiting and finished. */
    const bool grin = (st != PANEL_ERROR);

    const uint16_t fur = grey ? RGB565(120, 120, 124) : RGB565(216, 168, 106);
    const uint16_t fur_d = grey ? RGB565(92, 92, 96) : RGB565(166, 122, 72);
    const uint16_t cream = grey ? RGB565(170, 170, 172) : RGB565(247, 234, 211);
    const uint16_t ear_in = grey ? RGB565(110, 110, 114) : RGB565(232, 190, 158);
    const uint16_t dark = grey ? RGB565(60, 60, 62) : RGB565(34, 24, 18);
    const uint16_t collar = grey ? RGB565(110, 110, 114) : RGB565(240, 122, 34);

    int top = y;
    if (st == PANEL_WORKING) {
        static const int8_t bob[10] = {0, 1, 2, 2, 1, 0, -1, -2, -2, -1};
        top += bob[(ms / 120) % 10];
    }

    const int cx = x + s / 2;
    const int hw = s * 72 / 100;
    const int hh = s * 58 / 100;
    const int bx = cx - hw / 2;
    const int by = top + s * 31 / 100;

    /* Ears first: the head covers their base, which is what keeps them attached.
     * Asymmetric on purpose -- his left ear (screen left) sat lower and leaned
     * out, the right one stood taller. That difference is what makes a drawing
     * say "this dog" instead of "a dog", so it is baked in, not randomised. */
    for (int sign = -1; sign <= 1; sign += 2) {
        const int ex = cx + sign * (hw * 34 / 100);
        const int base = by + s * 22 / 100;
        int apex;
        int tilt;
        if (droop) {
            apex = base + s * 4 / 100;
            tilt = 0;
        } else if (sign < 0) {
            apex = top + s * 75 / 1000;
            tilt = -s * 40 / 1000;
        } else {
            apex = top + s * 5 / 1000;
            tilt = s * 20 / 1000;
        }
        const int tipx = ex + tilt;
        int ht = s * 45 / 1000;
        if (ht < 3) {
            ht = 3;
        }
        draw_ear(ex, base, tipx, apex, s * 16 / 100, ht, fur_d);
        int ht_in = s * 25 / 1000;
        if (ht_in < 2) {
            ht_in = 2;
        }
        draw_ear(ex, base + s * 2 / 100, tipx + sign * (s / 100),
                 apex + s * 12 / 100, s * 9 / 100, ht_in, ear_in);
    }

    fill_round_rect(bx, by, hw, hh, hh * 42 / 100, fur);

    /* muzzle: the pale snout is half of what makes him a dog */
    const int mw = hw * 70 / 100;
    const int mh = hh * 40 / 100;
    const int mx = cx - mw / 2;
    const int my = by + hh * 40 / 100;
    fill_round_rect(mx, my, mw, mh, mh * 45 / 100, cream);

    /* eyes */
    const int gx = hw * 26 / 100;
    const int ey = by + hh * 33 / 100;
    int er = s * 45 / 1000;
    if (er < 2) {
        er = 2;
    }
    for (int sign = -1; sign <= 1; sign += 2) {
        const int ex = cx + sign * gx;
        if (st == PANEL_DONE) {
            draw_line(ex - er - 1, ey + 1, ex, ey - er, 2, dark);
            draw_line(ex, ey - er, ex + er + 1, ey + 1, 2, dark);
        } else if (st == PANEL_ERROR) {
            draw_line(ex - er, ey - er, ex + er, ey + er, 2, dark);
            draw_line(ex + er, ey - er, ex - er, ey + er, 2, dark);
        } else if (st == PANEL_IDLE || st == PANEL_OFFLINE) {
            const int bar = er / 2 < 2 ? 2 : er / 2;
            fill_rect(ex - er, ey - 1, 2 * er + 1, bar, dark);
        } else {
            fill_circle(ex, ey, er, dark);
            if (er >= 3) {
                const int glint = er / 3 < 1 ? 1 : er / 3;
                fill_circle(ex - 1, ey - 1, glint, RGB565(255, 255, 255));
            }
        }
    }

    /* nose */
    int nw = s * 10 / 100;
    if (nw < 4) {
        nw = 4;
    }
    const int ny = my + mh * 8 / 100;
    int nh = nw * 72 / 100;
    if (nh < 3) {
        nh = 3;
    }
    fill_round_rect(cx - nw / 2, ny, nw, nh, nw * 30 / 100, dark);

    /* mouth: Barry's grin. The tongue sits INSIDE the dark opening with a rim of
     * lip showing round it -- that reads as an open mouth; two stacked bars do
     * not, which is why the tongue is inset instead of drawn underneath. */
    const int mouth_y = ny + nw * 8 / 10;
    if (grin) {
        const int mwid = mw * 82 / 100;
        int mh2 = mh * 55 / 100;
        if (mh2 < 5) {
            mh2 = 5;
        }
        const int mx2 = cx - mwid / 2;
        fill_round_rect(mx2, mouth_y, mwid, mh2, mh2 / 2, dark);
        if (mh2 >= 7) {
            const int tw = mwid - (mwid / 6 < 4 ? 4 : mwid / 6);
            const int th = mh2 - mh2 / 5 - 1 < 5 ? 5 : mh2 - mh2 / 5 - 1;
            fill_round_rect(cx - tw / 2, mouth_y + mh2 - th - 2, tw, th, th / 2,
                            grey ? RGB565(200, 200, 204) : RGB565(231, 126, 140));
        }
    } else if (st == PANEL_ERROR) {
        fill_rect(cx - 5, mouth_y + 1, 11, 2, dark);
    } else {
        draw_line(cx - 4, mouth_y + 1, cx + 1, mouth_y + 3, 2, dark);
        draw_line(cx + 1, mouth_y + 3, cx + 5, mouth_y, 2, dark);
    }

    /* collar: sits across the bottom of the head, the way it did on him */
    int coll_h = hh * 16 / 100;
    if (coll_h < 4) {
        coll_h = 4;
    }
    const int cy2 = by + hh - coll_h;
    fill_round_rect(bx + 1, cy2, hw - 2, coll_h, 3, collar);
    if (coll_h >= 6 && !grey) {
        fill_rect(bx + 4, cy2 + 1, hw - 8, 1, RGB565(255, 168, 96));
    }

    /* the printed bandana that hung from the collar; small enough that it only
     * reads above ~70 px, so it is skipped in the list rows */
    if (s >= 70) {
        const int bw2 = hw * 16 / 100;
        const int btop = cy2 + coll_h;
        const uint16_t band = grey ? RGB565(176, 176, 180) : RGB565(246, 244, 238);
        fill_tri(cx - bw2, btop, cx + bw2, btop, cx, btop + s * 8 / 100, band);
        if (!grey) {
            int r1 = s * 14 / 1000;
            int r2 = s * 11 / 1000;
            fill_circle(cx - bw2 / 2, btop + s * 3 / 100, r1 < 1 ? 1 : r1,
                        RGB565(198, 72, 60));
            fill_circle(cx + bw2 / 3, btop + s * 45 / 1000, r2 < 1 ? 1 : r2,
                        RGB565(58, 96, 168));
        }
    }
}

static void draw_button(int x, int y, int w, int h, const char *label, ui_icon_t icon,
                        uint32_t fill_rgb, uint32_t edge_rgb, bool pressed)
{
    if (pressed) {
        y += 3;
        h -= 3;
        fill_rgb = shift_rgb(fill_rgb, -40);
    }
    const uint16_t white = RGB565(255, 255, 255);

    fill_round_rect(x + 2, y + 3, w, h, 12, RGB565(10, 10, 12));
    fill_round_rect(x, y, w, h, 12, from_rgb888(edge_rgb));
    fill_round_rect(x + 2, y + 2, w - 4, h - 4, 10, from_rgb888(fill_rgb));
    fill_rect(x + 6, y + 3, w - 12, 2, white); /* gloss line */

    const int icx = x + 20;
    const int icy = y + h / 2;
    if (icon == UI_ICON_CHECK) {
        draw_line(icx - 8, icy, icx - 2, icy + 7, 4, white);
        draw_line(icx - 2, icy + 7, icx + 9, icy - 8, 4, white);
    } else if (icon == UI_ICON_CROSS) {
        draw_line(icx - 8, icy - 8, icx + 8, icy + 8, 4, white);
        draw_line(icx + 8, icy - 8, icx - 8, icy + 8, 4, white);
    } else if (icon == UI_ICON_BACK) {
        draw_line(icx + 5, icy - 8, icx - 3, icy, 4, white);
        draw_line(icx - 3, icy, icx + 5, icy + 8, 4, white);
    } else if (icon == UI_ICON_SPEAKER || icon == UI_ICON_SPEAKER_MUTED) {
        fill_rect(icx - 9, icy - 3, 4, 7, white);
        fill_tri(icx - 5, icy - 4, icx + 2, icy - 9, icx + 2, icy + 9, white);
        fill_tri(icx - 5, icy + 4, icx + 2, icy + 9, icx - 5, icy - 4, white);
        if (icon == UI_ICON_SPEAKER_MUTED) {
            draw_line(icx - 2, icy - 9, icx + 10, icy + 9, 3, RGB565(255, 120, 120));
        }
    }
    if (label != NULL && label[0] != '\0') {
        const int tw = text_width(label, FONT8X16_W);
        int tx = x + 34 + ((w - 34) - tw) / 2;
        if (tx < x + 34) {
            tx = x + 34;
        }
        draw_text(tx, y + (h - FONT8X16_H) / 2, label, white, 0);
    }
}

/* Top strip. `back` turns the leading "DSH" into a "<" that returns to the
 * list; the mute pill keeps the top-right corner in every view. */
static void draw_top_bar(const panel_t *p, panel_state_t st, const char *title,
                         int count, bool back)
{
    const uint16_t strip = from_rgb888(shift_rgb(panel_state_color(st), -12));
    const uint16_t acc = from_rgb888(panel_state_accent(st));
    const uint16_t fg = RGB565(232, 236, 240);

    fill_rect(0, 0, LCD_H_RES, UI_TOPBAR_H, strip);
    fill_rect(0, UI_TOPBAR_H - 1, LCD_H_RES, 1, RGB565(0, 0, 0));

    int x = 8;
    if (back) {
        draw_line(x + 9, 7, x + 3, 12, 3, fg);
        draw_line(x + 3, 12, x + 9, 17, 3, fg);
        x += 18;
    }
    if (title != NULL && title[0] != '\0') {
        draw_text(x, 4, title, fg, 0);
    }
    if (!back && count > 1) {
        char buf[20];
        snprintf(buf, sizeof(buf), "%d SESSIONS", count);
        draw_text(x + 40, 4, buf, acc, 0);
    }

    (void)p; /* the top strip is informational: every control lives at the bottom */
}

static void draw_home(const panel_t *p, uint32_t ms)
{
    const panel_state_t ss = summary_state(p);
    const uint32_t bg_rgb = panel_state_color(ss);
    const uint16_t fg = RGB565(238, 242, 246);
    const uint16_t dim = RGB565(158, 166, 176);

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, from_rgb888(bg_rgb));
    draw_top_bar(p, ss, "DSH", p->n_sess, false);

    for (int i = 0; i < p->n_sess && i < PANEL_MAX_SESSIONS; i++) {
        const panel_session_t *sess = &p->sess[i];
        const int y = UI_ROW_TOP + i * UI_ROW_GAP;
        const uint32_t row_rgb = shift_rgb(bg_rgb, 14);
        const uint16_t acc = from_rgb888(panel_state_accent(sess->st));

        if (i == p->focus) {
            fill_round_rect(6, y, LCD_H_RES - 12, UI_ROW_H, 12, acc);
            fill_round_rect(7, y + 1, LCD_H_RES - 14, UI_ROW_H - 2, 11, from_rgb888(row_rgb));
        } else {
            fill_round_rect(6, y, LCD_H_RES - 12, UI_ROW_H, 12, from_rgb888(row_rgb));
        }

        draw_mascot(12, y + 4, 46, sess->st, ms);
        draw_text(66, y + 9, sess->proj[0] ? sess->proj : "session", fg, 0);
        if (sess->tool[0]) {
            draw_text(66, y + 29, sess->tool, dim, 0);
        }

        const char *label = panel_state_name(sess->st);
        draw_text(LCD_H_RES - 16 - text_width(label, FONT8X16_W), y + 9, label, acc, 0);

        char tm[16];
        snprintf(tm, sizeof(tm), "%02u:%02u",
                 (unsigned)(sess->elapsed / 60), (unsigned)(sess->elapsed % 60));
        draw_text(LCD_H_RES - 16 - text_width(tm, FONT8X16_W), y + 29, tm, dim, 0);
    }

    fill_rect(0, LCD_V_RES - UI_FOOTER_H, LCD_H_RES, UI_FOOTER_H,
              from_rgb888(shift_rgb(panel_state_color(PANEL_IDLE), -10)));
    draw_text(8, LCD_V_RES - UI_FOOTER_H + 5, "tap a row to open", RGB565(150, 158, 168), 0);

    lcd_flush();
}

/* State the detail page is actually showing.
 *
 * The host's `f` only steers the focus until the user picks a row; after that
 * the device keeps its own selection, so the session on screen and `p->st` (the
 * host's focused state) can disagree. The painter and the hit test have to read
 * the same one, or a finished session shows an OK button that cannot be hit. */
static panel_state_t detail_state(const panel_t *p)
{
    if (p->n_sess > 0 && p->focus < p->n_sess) {
        return p->sess[p->focus].st;
    }
    return p->st;
}

/* Whether the bottom band is the approval keypad. Used by both the painter and
 * the hit test: a stale `aid` (approval already resolved on the PC) must not
 * turn the normal buttons into a dead strip. */
static bool approval_shown(const panel_t *p)
{
    return p->aid != 0 && (detail_state(p) == PANEL_APPROVAL || p->st == PANEL_APPROVAL);
}

/* Whether the event on the detail page is a pending question (`ask_user_question`)
 * whose text belongs to the row on screen. The host sends one `q`/`qi` pair;
 * `qi` is that row's index, so browsing another row must not print it. */
static bool question_shown(const panel_t *p)
{
    return detail_state(p) == PANEL_QUESTION && p->q[0] != '\0'
        && p->qi < p->n_sess && (int)p->qi == (int)p->focus;
}

/* Approval text paging.
 *
 * Page 1 keeps Barry and the two 25-column lines beside him. From page 2 the
 * mascot steps aside so the text can use the full 320 px: four 38-column lines.
 * That is what makes a long command readable without a smaller font. */
#define UI_ASK_COLS        25
#define UI_ASK_LINES       2
#define UI_ASK_WIDE_COLS   38
#define UI_ASK_WIDE_LINES  4
#define UI_ASK_PAGE0_CHARS (UI_ASK_COLS * UI_ASK_LINES)
#define UI_ASK_PAGE_CHARS  (UI_ASK_WIDE_COLS * UI_ASK_WIDE_LINES)

/* How much of `text` fits in `limit` characters without splitting a word. */
static size_t cut_at_word(const char *text, size_t limit)
{
    size_t n = 0;
    while (text[n] != '\0' && n < limit) {
        n++;
    }
    if (text[n] == '\0') {
        return n;
    }
    size_t back = n;
    while (back > 0 && text[back] != ' ') {
        back--;
    }
    return back > 0 ? back : n; /* no space to break on: hard cut */
}

/** Byte offset in `ask` where `page` starts. */
static size_t ask_page_offset(const char *ask, int page)
{
    size_t offset = 0;
    size_t capacity = UI_ASK_PAGE0_CHARS;
    for (int i = 0; i < page && ask[offset] != '\0'; i++) {
        offset += cut_at_word(ask + offset, capacity);
        while (ask[offset] == ' ') {
            offset++;
        }
        capacity = UI_ASK_PAGE_CHARS;
    }
    return offset;
}

int ui_ask_page_count(const panel_t *p)
{
    if (p->ask[0] == '\0') {
        return 0;
    }
    const char *ask = p->ask;
    int pages = 1;
    size_t offset = 0;
    size_t capacity = UI_ASK_PAGE0_CHARS;
    while (ask[offset] != '\0' && pages < 9) {
        offset += cut_at_word(ask + offset, capacity);
        while (ask[offset] == ' ') {
            offset++;
        }
        capacity = UI_ASK_PAGE_CHARS;
        if (ask[offset] != '\0') {
            pages++;
        }
    }
    return pages;
}

/** Current page of `ask`, clamped to the last page (0 when there is no text). */
static int ask_page_index(const panel_t *p)
{
    const int pages = ui_ask_page_count(p);
    if (pages <= 0) {
        return 0;
    }
    const int page = (int)p->ask_page;
    return page < pages ? page : pages - 1;
}

/* Question text paging (a pending ask_user_question).
 *
 * Page 1 keeps Barry and uses his 200 px column; later pages give the text the
 * full 296 px. Four 16 px lines per page. Mixing fonts is width-aware: an
 * ASCII cell is 8 px and a CJK cell is 16 px, and a line breaks at a space
 * when the next character is ASCII (CJK has no spaces, so it may break
 * anywhere). */
#define UI_Q_X0      112
#define UI_Q_W0      (LCD_H_RES - UI_Q_X0 - 8)
#define UI_Q_X1      12
#define UI_Q_W1      (LCD_H_RES - UI_Q_X1 * 2)
#define UI_Q_Y       62
#define UI_Q_LINE_H  20
#define UI_Q_LINES   4

/* Skip spaces/newlines at the start of a line. Formatting newlines separate
 * the prompt from its option labels; they also let a wrapped line start clean. */
static const char *q_line_start(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\n') {
        s++;
    }
    return s;
}

/* Bytes one rendered line takes: never past '\n', never wider than max_w.
 * Falls back to one character when even that cannot fit (no progress = hang). */
static size_t q_line_len(const char *s, int max_w)
{
    size_t i = 0;
    int w = 0;
    while (s[i] != '\0' && s[i] != '\n') {
        uint32_t cp = 0;
        const size_t adv = utf8_decode(s + i, &cp);
        const int cw = utf8_cell_width(cp);
        if (w + cw > max_w) {
            break;
        }
        w += cw;
        i += adv;
    }
    if (i == 0 && s[0] != '\0' && s[0] != '\n') {
        uint32_t cp = 0;
        return utf8_decode(s, &cp);
    }
    if (s[i] != '\0' && s[i] != '\n') {
        const unsigned char next = (unsigned char)s[i];
        if (next < 0x80 && next != ' ' && next != '\t') {
            size_t j = i;
            while (j > 0 && s[j - 1] != ' ' && s[j - 1] != '\t' && s[j - 1] != '\n') {
                j--;
            }
            if (j > 0) {
                i = j;
            }
        }
    }
    return i;
}

/** Byte offset in `q` where `page` starts. */
static size_t q_page_offset(const char *text, int page)
{
    const char *s = text;
    int width = UI_Q_W0;
    for (int pg = 0; pg < page; pg++) {
        for (int line = 0; line < UI_Q_LINES; line++) {
            s = q_line_start(s);
            if (*s == '\0') {
                break;
            }
            s += q_line_len(s, width);
        }
        width = UI_Q_W1;
    }
    return (size_t)(q_line_start(s) - text);
}

int ui_question_page_count(const panel_t *p)
{
    if (p->q[0] == '\0') {
        return 0;
    }
    const char *s = p->q;
    int pages = 0;
    int width = UI_Q_W0;
    while (pages < 9) {
        s = q_line_start(s);
        if (*s == '\0') {
            break;
        }
        pages++;
        for (int line = 0; line < UI_Q_LINES; line++) {
            s = q_line_start(s);
            if (*s == '\0') {
                break;
            }
            s += q_line_len(s, width);
        }
        width = UI_Q_W1;
    }
    return pages;
}

/** Current page of `q`, clamped to the last page (0 when there is no text). */
static int question_page_index(const panel_t *p)
{
    const int pages = ui_question_page_count(p);
    if (pages <= 0) {
        return 0;
    }
    const int page = (int)p->q_page;
    return page < pages ? page : pages - 1;
}

/* Paint one page of the question: up to four mixed-width lines, plus the
 * "tap for more" hint when it does not fit on one page. */
static void draw_question_text(const panel_t *p)
{
    const int pages = ui_question_page_count(p);
    const int page = question_page_index(p);
    const int width = page == 0 ? UI_Q_W0 : UI_Q_W1;
    const int x = page == 0 ? UI_Q_X0 : UI_Q_X1;
    const uint16_t fg = RGB565(238, 242, 246);
    const uint16_t dim = RGB565(166, 174, 184);

    const char *s = p->q + q_page_offset(p->q, page);
    for (int line = 0; line < UI_Q_LINES; line++) {
        s = q_line_start(s);
        if (*s == '\0') {
            break;
        }
        const size_t len = q_line_len(s, width);
        size_t draw_len = len;
        while (draw_len > 0 && (s[draw_len - 1] == ' ' || s[draw_len - 1] == '\t')) {
            draw_len--;
        }
        if (draw_len > 0) {
            draw_text_utf8_n(x, UI_Q_Y + line * UI_Q_LINE_H, s, draw_len, fg);
        }
        s += len;
    }
    if (pages > 1) {
        char buf[40];
        snprintf(buf, sizeof(buf), "%d/%d  tap for more", page + 1, pages);
        draw_text(LCD_H_RES - 12 - text_width(buf, FONT8X16_W), 150, buf, dim, 0);
    }
    draw_text(12, 150, "answer on PC", dim, 0);
}

/* Word-wrap `text` into at most `max_lines` lines of `cols` characters.
 * The approval screen has room for two lines, so a long command is clipped
 * rather than allowed to run under the keypad (which would be unreadable and
 * would hide the answer). */
static void draw_wrapped(int x, int y, const char *text, int cols, int max_lines, uint16_t color)
{
    const char *line = text;
    char buf[40];
    for (int l = 0; l < max_lines && *line != '\0'; l++) {
        const char *p = line;
        const char *last_space = NULL;
        int n = 0;
        while (*p != '\0' && n < cols) {
            if (*p == ' ') last_space = p;
            p++;
            n++;
        }
        if (*p != '\0' && l < max_lines - 1 && last_space != NULL && last_space > line) {
            p = last_space; /* break on the word boundary, not mid-word */
        }
        int take = (int)(p - line);
        if (take > (int)sizeof(buf) - 1) take = (int)sizeof(buf) - 1;
        if (take < 0) take = 0;
        memcpy(buf, line, (size_t)take);
        buf[take] = '\0';
        while (take > 0 && buf[take - 1] == ' ') buf[--take] = '\0';
        if (take > 0) {
            draw_text(x, y + l * 20, buf, color, 0);
        }
        line = p;
        while (*line == ' ') line++;
    }
}

static void draw_detail(const panel_t *p, uint32_t ms)
{
    const bool have = (p->n_sess > 0 && p->focus < p->n_sess);
    const panel_session_t *sess = have ? &p->sess[p->focus] : NULL;

    const panel_state_t st = detail_state(p);
    const uint32_t elapsed = sess ? sess->elapsed : p->elapsed;
    const uint32_t tools = sess ? sess->tool_calls : p->tool_calls;
    const uint32_t files = sess ? sess->acts : p->acts;
    const char *proj = sess ? sess->proj : p->proj;
    const char *tool = sess ? sess->tool : p->tool;

    const uint32_t bg_rgb = panel_state_color(st);
    const uint16_t accent = from_rgb888(panel_state_accent(st));
    const uint16_t fg = RGB565(238, 242, 246);
    const uint16_t dim = RGB565(166, 174, 184);

    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, from_rgb888(bg_rgb));
    draw_top_bar(p, st, (proj != NULL && proj[0]) ? proj : "DSH", p->n_sess, p->n_sess >= 2);

    if (p->n_sess > 1) {
        char pos[12];
        snprintf(pos, sizeof(pos), "%d/%d", (int)p->focus + 1, (int)p->n_sess);
        draw_text(LCD_H_RES - 78 - text_width(pos, FONT8X16_W), 4, pos, dim, 0);
    }

    /* Page 2+ of a long approval or question gives Barry's half of the screen
     * to the text, so it can use the full width. Page 1 keeps him. */
    const bool ask_text = approval_shown(p) && p->ask[0] != '\0';
    const bool q_text = question_shown(p);
    const bool full_width = (ask_text && ask_page_index(p) > 0)
        || (q_text && question_page_index(p) > 0);
    if (!full_width) {
        draw_mascot(14, 34, 88, st, ms);
    }

    draw_text(full_width ? 12 : 112, 30, panel_state_name(st), accent, 1);

    if (st == PANEL_OFFLINE) {
        draw_text(112, 76, "no USB link", dim, 0);
        draw_text(112, 96, "plug the cable", RGB565(140, 144, 152), 0);
        lcd_flush();
        return;
    }

    char buf[40];
    if (ask_text) {
        /* The decision itself: what ALLOW would let through. The tool name
         * alone ("pwsh") told the user nothing about what they were approving. */
        const int pages = ui_ask_page_count(p);
        const int page = ask_page_index(p);
        char page_text[UI_ASK_PAGE_CHARS + 1];
        const int chunk = page == 0 ? UI_ASK_PAGE0_CHARS : UI_ASK_PAGE_CHARS;
        snprintf(page_text, sizeof(page_text), "%.*s", chunk, p->ask + ask_page_offset(p->ask, page));

        if (page == 0) {
            draw_wrapped(112, 70, page_text, UI_ASK_COLS, UI_ASK_LINES, fg);
            /* `ask` normally opens with the tool name, so do not print it twice. */
            const char *tool_line = (tool != NULL && tool[0]) ? tool : "";
            const size_t tool_len = strlen(tool_line);
            if (tool_len == 0 || strncmp(p->ask, tool_line, tool_len) != 0) {
                draw_text(112, 116, tool_len == 0 ? "-" : tool_line, dim, 0);
            }
        } else {
            /* Barry steps aside: four full-width lines of the same font. */
            draw_wrapped(12, 70, page_text, UI_ASK_WIDE_COLS, UI_ASK_WIDE_LINES, fg);
        }
        if (pages > 1) {
            snprintf(buf, sizeof(buf), "%d/%d  tap for more", page + 1, pages);
            draw_text(LCD_H_RES - 12 - text_width(buf, FONT8X16_W), 150, buf, dim, 0);
        }
    } else if (q_text) {
        /* A read-only preview: the question card on the PC takes the answer. */
        draw_question_text(p);
    } else if (st == PANEL_IDLE) {
        draw_text(112, 76, "no active turn", RGB565(196, 202, 210), 0);
        /* Only promise a list when there is one: with a single session there is
         * no BACK button and no rows, so "tap for sessions" invited taps that
         * could only ever do nothing (the panel looked dead). */
        if (p->n_sess >= 2) {
            draw_text(112, 96, "BACK for the list", dim, 0);
        }
    } else {
        const char *title = (tool != NULL && tool[0])
                                ? tool
                                : (st == PANEL_APPROVAL ? "waiting for you"
                                    : (st == PANEL_QUESTION ? "question on PC" : "-"));
        draw_text(112, 72, title, fg, 0);
        snprintf(buf, sizeof(buf), "%02u:%02u  %u tools",
                 (unsigned)(elapsed / 60), (unsigned)(elapsed % 60), (unsigned)tools);
        draw_text(112, 92, buf, RGB565(206, 212, 220), 0);
        snprintf(buf, sizeof(buf), "%u files changed", (unsigned)files);
        draw_text(112, 112, buf, dim, 0);
    }

    /* Bottom row: real keys, at the bottom, where a finger lands. Left is
     * always "go back", right is always "sound"; during an approval the middle
     * two take over but mute stays put so it never moves out from under you. */
    const bool ask = approval_shown(p);
    const ui_icon_t mut_icon = p->muted ? UI_ICON_SPEAKER_MUTED : UI_ICON_SPEAKER;
    const uint32_t mut_fill = p->muted ? 0x8C2828 : 0x2E323A;
    const uint32_t mut_edge = p->muted ? 0xFA7878 : 0x787F8C;
    const bool flash = (uint32_t)ms < p->press_until_ms;
    const uint8_t hit = p->press_hit;

    if (ask) {
        draw_button(8, 168, 116, 56, "ALLOW", UI_ICON_CHECK, 0x1E824E, 0x56EBA0,
                    flash && hit == UI_HIT_APPROVE);
        draw_button(132, 168, 96, 56, "DENY", UI_ICON_CROSS, 0x8C2828, 0xFA7878,
                    flash && hit == UI_HIT_DENY);
        draw_button(236, 168, 76, 56, "MUTE", mut_icon, mut_fill, mut_edge,
                    flash && hit == UI_HIT_MUTE);
    } else {
        if (p->n_sess >= 2) {
            draw_button(14, 176, 96, 48, "BACK", UI_ICON_BACK, 0x2E323A, 0x787F8C,
                        flash && hit == UI_HIT_BACK);
        }
        if (st == PANEL_DONE) {
            draw_button(118, 176, 84, 48, "OK", UI_ICON_CHECK, 0x1C6C42, 0x56EBA0,
                        flash && hit == UI_HIT_ACK);
        } else if (st == PANEL_ERROR) {
            draw_button(118, 176, 84, 48, "OK", UI_ICON_CHECK, 0x6C2424, 0xFA7878,
                        flash && hit == UI_HIT_ACK);
        }
        draw_button(210, 176, 96, 48, "MUTE", mut_icon, mut_fill, mut_edge,
                    flash && hit == UI_HIT_MUTE);
    }

    lcd_flush();
}

ui_target_t ui_hit_test(const panel_t *p, int x, int y)
{
    ui_target_t t = {UI_HIT_NONE, -1};
    if (p->cal != 0) {
        return t;
    }

    /* The bottom band is where fingers actually land, so it is tested first and
     * the boxes are generous: a tap that is 10 px off still does the right
     * thing, which matters because the touch affine is good to ~12 px. */
    const panel_state_t st = detail_state(p);
    if (approval_shown(p) && y >= 160 && y <= 232) {
        t.what = (x < 128) ? UI_HIT_APPROVE : (x < 232 ? UI_HIT_DENY : UI_HIT_MUTE);
        return t;
    }
    if (!approval_shown(p) && y >= 168 && y <= 232) {
        if (x >= 206) {
            t.what = UI_HIT_MUTE;
            return t;
        }
        if (p->view == 1 && p->n_sess >= 2 && x < 114) {
            t.what = UI_HIT_BACK;
            return t;
        }
        /* OK owns everything left of MUTE, not just the drawn box: with no BACK
         * button (a single session) the left third of the band used to be dead,
         * and a tap 6 px left of the label did nothing. */
        if ((st == PANEL_DONE || st == PANEL_ERROR) && x < 206) {
            t.what = UI_HIT_ACK;
            return t;
        }
    }

    if (p->view == 0 && p->n_sess >= 2) {
        for (int i = 0; i < p->n_sess; i++) {
            const int ry = UI_ROW_TOP + i * UI_ROW_GAP;
            if (y >= ry && y < ry + UI_ROW_H && x >= 6 && x < LCD_H_RES - 6) {
                t.what = UI_HIT_ROW;
                t.idx = i;
                return t;
            }
        }
        return t;
    }

    /* Approvals whose text runs past one page: tapping the text (or Barry)
     * turns the page, because a command you cannot read is not a decision. */
    if (approval_shown(p) && y >= 46 && y <= 158 && ui_ask_page_count(p) > 1) {
        t.what = UI_HIT_ASK;
        return t;
    }

    /* Long question text pages the same way. The answer itself is on the PC. */
    if (question_shown(p) && y >= 46 && y <= 158 && ui_question_page_count(p) > 1) {
        t.what = UI_HIT_QUESTION;
        return t;
    }

    /* Forgiving corners: eyes go to the top edge even when fingers should go
     * to the bottom, so both still work. */
    if (p->n_sess >= 2 && x < 100 && y < 44) {
        t.what = UI_HIT_BACK;
        return t;
    }
    if (x >= 240 && y < 44) {
        t.what = UI_HIT_MUTE;
        return t;
    }
    return t;
}

void ui_nav_home(panel_t *p)
{
    if (p->n_sess >= 2) {
        p->view = 0;
        p->user_picked = true;
    }
}

void ui_nav_detail(panel_t *p, int idx)
{
    if (idx >= 0 && idx < p->n_sess) {
        p->focus = (uint8_t)idx;
    }
    p->view = 1;
    p->user_picked = true;
}

void ui_init(void)
{
    /* nothing to allocate: lcd.c owns the framebuffer */
}

void ui_boot_screen(void)
{
    s_bg = RGB565(0x14, 0x14, 0x18);
    s_fg = RGB565(0xE0, 0xE0, 0xE8);
    s_dim = RGB565(0x70, 0x70, 0x78);
    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, s_bg);
    draw_mascot(116, 40, 88, PANEL_IDLE, 0);
    draw_text_centered(150, "BOOTING", s_fg, 1);
    lcd_flush();
}

void ui_render(const panel_t *p, uint32_t ms)
{
    if (p->cal == 1) {
        render_calib(p);
        return;
    }
    if (p->cal == 2) {
        render_color(p);
        return;
    }
    if (p->cal == 3) {
        render_touch_test(p);
        return;
    }
    if (p->cal == 4) {
        render_cal_target(p);
        return;
    }
    if (p->cal == 5) {
        render_color6(p);
        return;
    }
    if (p->cal == 6) {
        render_choose_colour(p);
        return;
    }

    /* Keep the calibration cards' shared colours in step with the new palette. */
    s_bg = from_rgb888(panel_state_color(p->st));
    s_fg = RGB565(0xFF, 0xFF, 0xFF);

    if (p->n_sess >= 2 && p->view == 0) {
        draw_home(p, ms);
    } else {
        draw_detail(p, ms);
    }
}
