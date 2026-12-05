/* SPDX-License-Identifier: GPL-3.0-only
 *
 * armpress: the SHIFT + hot cue pad classifier of one side (design §3, armed-cue). It runs on the bus thread, once per
 * ERP_IN frame of the side, and decides which pad bits are hidden from the firmware (so that no hot cue jump or
 * delete reaches the deck by accident) and which events the UI tick must hear: arm, delete, void, plain press on the
 * armed pad. Also the hold count and the blink phase the pad LED shows, and the packing of an event into the
 * bus-to-UI ring. Pure: no core, no threads; the caller owns the state of each side.
 */
#ifndef PJ_ARMPRESS_H
#define PJ_ARMPRESS_H

#include <stdint.h>

#include "erp.h"

enum { AP_NONE, AP_ARM, AP_DELETE, AP_VOID, AP_PLAIN };
enum { AP_SHIFT_OWN = 1, AP_SHIFT_OTHER = 2 };   /* ap_feed shift: the SHIFT of the pad's side, the SHIFT of the other side */
typedef struct { int kind, pad, alt; } ap_ev;   /* alt: the side's deck (erp_led_side_alt) when the press began */
typedef struct {
    uint8_t last, hide;   /* the pad byte of the previous frame; the pads hidden from the firmware */
    uint8_t force;        /* the pads to set in this frame only: a delete handed over at the release (deck test 2026-12-05) */
    int primed;
    int pad, alt;         /* the timed SHIFT press: pad 0..7 (-1 none), the side's alt at its press */
    uint32_t t0;
    int passed;           /* ARM_HOLD_MS reached: handed to the firmware, or void */
    int own;              /* the SHIFT of this side was down in the last frame (only it lets the firmware delete) */
    int own_lost;         /* Gemini F1: the own SHIFT went up during the timed press: no delete for it any more */
} ap_side;
typedef struct {
    int on;               /* the setting, the mod and the edit filter */
    int cue_mode;         /* the side's pads are HOT CUE or GATE CUE pads (erp_led_cue_mode > 0) */
    int alt;              /* erp_led_side_alt of the side, -1 = not known */
    uint8_t lit;          /* the side's pad cells that show a cue */
    int armed_pad;        /* the armed pad of the deck the side shows, -1 none */
} ap_ctx;
void ap_init(ap_side *s);
/* One call per ERP_IN frame of the side; returns the number of events (at most 4) written to out. s->hide = the pad
 * bits to clear in the frame now. shift: AP_SHIFT_OWN and / or AP_SHIFT_OTHER. Either SHIFT arms; at ARM_HOLD_MS only
 * the own SHIFT hands the pad to the firmware (it sees SHIFT + pad and deletes); with the other SHIFT alone the firmware
 * would see a plain press, so the press is void and stays hidden. */
int ap_feed(ap_side *s, uint8_t pads, int shift, const ap_ctx *c, uint32_t now_ms, ap_ev out[4]);
uint64_t ap_hold_pub(const ap_side *s); /* ((uint64_t)t0 << 8) | (alt << 4) | (pad + 1) while timed, not passed and the own SHIFT down, else 0 */
int ap_hold_count(uint32_t held_ms);    /* 0 below ARM_COUNT_FROM_MS, 2 for 1000..1999, 1 for 2000..2999, 0 from ARM_HOLD_MS */
int ap_blink_dark(uint32_t now_ms, uint32_t t0_ms); /* 1 in the dark half: ((now - t0) / ARM_BLINK_MS) even */
#define AP_EV_TAG 0x10000
int ap_ev_pack(const ap_ev *e);         /* AP_EV_TAG | kind << 8 | alt << 4 | pad: never an EV_* value (alt -1 is stored as 15) */
int ap_ev_unpack(int v, ap_ev *e);      /* 1 = it was an arm event */

#endif
