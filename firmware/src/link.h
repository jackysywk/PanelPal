/* USB-Serial/JTAG link: protocol framing, state and device events. */
#pragma once

#include <stdbool.h>

void link_init(void);

/* Send a pre-formed event object, e.g. {"ev":"hb","up":12}.
 * The @H1| framing and the newline are added here. */
bool link_send_event(const char *json_body);

/* Called from the main loop: handles the link watchdog. */
void link_tick(void);

/* Ask the bridge to acknowledge / clear the "done" state of one session.
 * `idx` is the session index the user is looking at (`p->focus`), so the PC
 * clears exactly that record and not whatever it happened to have focused. */
void link_send_ack(int idx);
