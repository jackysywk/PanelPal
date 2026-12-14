#pragma once

#include <stdint.h>

#include "panel.h"

/* Top-right hot corner on the touch panel: tap it to toggle sound.
 * The drawn pill is 66 px wide; the hit box is deliberately wider than the
 * drawing so a finger that lands slightly outside still hits it. */
#define UI_MUTE_W 80
#define UI_MUTE_H 24

/* What a tap landed on. main.c turns this into an action; the UI owns the
 * geometry so there is only one place to change a layout. */
typedef enum {
    UI_HIT_NONE = 0,
    UI_HIT_MUTE,
    UI_HIT_BACK,
    UI_HIT_ROW,
    UI_HIT_APPROVE,
    UI_HIT_DENY,
    UI_HIT_ACK,
    UI_HIT_ASK, /* the approval text: tap to page a long command */
    UI_HIT_QUESTION, /* the question text: tap to page the question */
} ui_hit_t;

typedef struct {
    ui_hit_t what;
    int idx; /* session index for UI_HIT_ROW, else -1 */
} ui_target_t;

ui_target_t ui_hit_test(const panel_t *p, int x, int y);

/* How many pages the pending approval's `ask` text needs (0 when empty). */
int ui_ask_page_count(const panel_t *p);

/* How many pages the pending question's `q` text needs (0 when empty). */
int ui_question_page_count(const panel_t *p);

/* Navigate the two-screen UI. Both mark the choice as user-made so the host's
 * focus hint stops overriding it. */
void ui_nav_home(panel_t *p);
void ui_nav_detail(panel_t *p, int idx);

void ui_init(void);

/* Screen orientation, 0..3. bit0 = flip left/right, bit1 = flip up/down.
 * The ILI9341 MADCTL mirror bits turn out to be unreliable on this panel
 * (flipping y has no visible effect), so the framebuffer is transformed in
 * software instead: whatever the panel does natively, flipping both axes
 * gives us all four orientations. */
void ui_set_orient(unsigned mode);

/* Redraw the whole frame from the current panel state and push it. */
void ui_render(const panel_t *p, uint32_t ms);

/* Small overlay used at boot before the first payload arrives. */
void ui_boot_screen(void);
