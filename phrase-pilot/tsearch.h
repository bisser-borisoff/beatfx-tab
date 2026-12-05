/* SPDX-License-Identifier: GPL-3.0-only
 *
 * tsearch: takes the hardware TRACK SEARCH button presses out of an ERP_IN frame and reports them
 * as events. Runs on the deck's bus thread: no calls, no allocation, no logging.
 * Side 0 is the left side (deck 1): TRACK SEARCH byte 0x0b, SHIFT byte 0x09. Side 1 is 8 bytes
 * later: 0x13 and 0x11. In the TRACK SEARCH byte bit 2 is forward, bit 3 is back; SHIFT is bit 7.
 */
#ifndef PHRASE_TSEARCH_H
#define PHRASE_TSEARCH_H

#include <stdint.h>

enum { TS_NONE = 0, TS_NEXT = 1, TS_PREV = 2 };

/* The bits of the 0x0b / 0x13 byte. One filter code runs both button pairs, each with its own ts_state: the
 * TRACK SEARCH pair, and the SEARCH pair (the scan buttons). The mask of an instance is fwd_bit | back_bit. */
#define TS_FWD_BIT 0x04
#define TS_BACK_BIT 0x08
#define SR_FWD_BIT 0x01 /* from pre-trigger-emu/report.md, section "SEARCH bits" */
#define SR_REV_BIT 0x02 /* from pre-trigger-emu/report.md, section "SEARCH bits" */

/* per side: the raw button bits (the instance's mask) of the last frame, also while inactive or SHIFT */
typedef struct {
    uint8_t last[2];
    uint8_t taken[2]; /* the bits of presses the filter took and whose button is still held */
    uint8_t fwd_bit, back_bit;
} ts_state;

/* Zeroes the state for the button pair (forward event TS_NEXT, back event TS_PREV). */
void ts_init(ts_state *s, uint8_t fwd_bit, uint8_t back_bit);

/* Edits an ERP_IN frame in place. active[side] is 1 when the option is on (whatever deck the side shows,
 * or whether that is known yet). Returns the press edge per side in ev[2].
 * For an active side without SHIFT the instance's bits are cleared in the frame, so the deck never
 * sees them; with SHIFT held or the side inactive the frame is left unchanged (and ev is TS_NONE), except
 * that a press taken earlier stays cleared until its button is released, whatever SHIFT, the side or the
 * option do meanwhile.
 * Both bits rising in one frame give no event. A frame shorter than 0x14 bytes is not read or
 * written, the state is left as it was and ev is TS_NONE. */
void ts_filter(ts_state *s, uint8_t *frame, int len, const int active[2], int ev[2]);

#endif
