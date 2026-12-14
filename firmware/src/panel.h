/* Shared panel state between the USB link and the user interface. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PANEL_IDLE = 0,
    PANEL_WORKING,
    PANEL_APPROVAL,
    PANEL_QUESTION,
    PANEL_DONE,
    PANEL_ERROR,
    PANEL_OFFLINE,
    PANEL_STATE_COUNT
} panel_state_t;

/* Screen orientation this unit needs: bit0 = flip x, bit1 = flip y.
 * Found with tools/orient-scan.py -- the BOX-3 panel comes up upside down
 * relative to the MADCTL setting the vendor init table uses. */
#define PANEL_DEFAULT_ORIENT 2u

/* Reported in the `boot` and `hb` events so the PC trace proves which build is
 * actually flashed (there is no visual version marker on the panel). */
#define PANEL_FW_VERSION "m4.9"

/* Colour space this unit needs: bit0 = BGR element order, bit1 = invert.
 * Found with tools/color-scan.py. 1 == the vendor init table's 0x36=0x08. */
#define PANEL_DEFAULT_COLOR 1u

/* Touch mapping, measured with tools/touch-cal.py.
 *
 * The GT911 is configured for a 240x320 portrait panel while the LCD is used in
 * landscape, so the axes are SWAPPED as well as flipped -- no combination of
 * plain x/y flips can land this right. Affine, Q8 fixed point:
 *
 *     screen_x = ((raw_y) * AX) >> 8) + BX
 *     screen_y = ((raw_x) * AY) >> 8) + BY
 *
 * Measured 2026-12-14: five targets, rms 5 px, verified at 11.8 px average.
 * Re-run tools/touch-cal.py if the panel or the controller config ever changes.
 */
#define PANEL_TOUCH_AX    258
#define PANEL_TOUCH_BX    5
#define PANEL_TOUCH_AY    (-260)
#define PANEL_TOUCH_BY    240
#define PANEL_TOUCH_SWAP  1u

/* Plain flip bits, kept for the runtime `tf` knob; the calibrated affine above
 * is what the firmware actually boots with. */
#define PANEL_TOUCH_TRANSFORM PANEL_DEFAULT_ORIENT

/* The five tap targets of the touch calibration wizard, in screen pixels. The
 * host tool (tools/touch-cal.py) must use the same list. */
#define PANEL_CAL_POINTS 5

/* M4: the home screen lists sessions. Four rows is what fits in 240 px at a
 * finger-sized 54 px each; the host sorts by priority before sending. */
#define PANEL_MAX_SESSIONS 4

typedef struct {
    panel_state_t st;
    uint32_t elapsed;
    uint32_t tool_calls;
    uint32_t acts;
    char proj[17];
    char tool[17];
} panel_session_t;

typedef struct {
    panel_state_t st;
    uint32_t seq;
    uint32_t elapsed;     /* seconds */
    uint32_t tool_calls;
    uint32_t acts;
    char tool[25];
    char proj[25];
    char note[49];
    bool link_alive;
    bool muted;
    uint8_t orient;       /* 0..3, bit0 = flip x, bit1 = flip y */
    uint8_t color_mode;   /* 0..3, bit0 = BGR, bit1 = invert */
    uint8_t cal;          /* 0 = status, 1 = orientation, 2 = colour, 3 = touch */
    uint8_t ct;           /* calibration target index, when cal == 4 */
    uint8_t ch;           /* colour being chosen, when cal == 6: 0 red, 1 green, 2 blue */
    uint8_t touch_transform;
    bool touch_present;
    bool touching;
    int16_t tx;           /* last touch position, screen coordinates */
    int16_t ty;
    uint8_t diag;         /* set by the host to dump touch registers once */
    int64_t last_rx_us;

    /* ---- M4 multi-session ---- */
    panel_session_t sess[PANEL_MAX_SESSIONS];
    uint8_t n_sess;       /* sessions in `sess`, 0..PANEL_MAX_SESSIONS */
    uint8_t focus;        /* index of the session the detail view shows */
    uint16_t aid;         /* approval request id, 0 = nothing pending */
    uint8_t view;         /* 0 = home (list), 1 = detail */
    bool user_picked;     /* the user navigated: stop following the host's `f` */
    /* What the pending approval is actually about ("pwsh: pio run -t upload").
     * The host derives it from the tool call the approval belongs to; without
     * it the panel can only show the tool name, which says nothing about what
     * you are allowing. Long text is paged: page 1 keeps Barry and two short
     * lines, later pages drop him for four full-width lines. */
    char ask[201];
    uint8_t ask_page;     /* which page of `ask` is on screen, 0-based */
    /* A pending `ask_user_question`: the question, header and option labels,
     * UTF-8, newline separated, paged on the panel. The answer is given on the
     * PC; this screen is a notification + preview. `qi` is the session row the
     * text belongs to (255 = none), so browsing another row never shows the
     * wrong question. */
    char q[2001];
    uint8_t q_page;
    uint8_t qi;
    /* Press feedback. With sound muted a tap is otherwise completely silent, so
     * the button the finger landed on is drawn "pressed" for a moment. */
    uint8_t press_hit;    /* ui_hit_t value of the last tap */
    uint32_t press_until_ms;
} panel_t;

/* Owned by link.c, read by the UI and audio tasks. */
extern panel_t g_panel;

const char *panel_state_name(panel_state_t st);
uint32_t panel_state_color(panel_state_t st);
uint32_t panel_state_accent(panel_state_t st);
/* `i`/`w`/`a`/`d`/`e` -- the compact letter a session record carries. */
char panel_state_letter(panel_state_t st);
panel_state_t panel_state_from_letter(char c);
