/* SPDX-License-Identifier: GPL-3.0-only
 *
 * erp: decoding of the ERP_IN button frames and the ERP_LED light frames of one XDJ-AZ (design
 * 6.6), plus a lock-free ring that carries button events from the bus thread to the UI thread.
 * Side 0 is the left side (deck 1), side 1 the right side (deck 2); side 1 sits 8 bytes later in
 * ERP_IN and 0x38 bytes later in ERP_LED. Nothing here hard-codes a frame length: every offset
 * is checked against len.
 */
#ifndef PHRASE_ERP_H
#define PHRASE_ERP_H

#include <stdint.h>

/* Button events. EV_PAD1..EV_PAD8 are consecutive. */
enum {
    EV_LOOP4 = 1, EV_LOOP8, EV_IN, EV_OUT, EV_RELOOP,
    EV_PAD1, EV_PAD2, EV_PAD3, EV_PAD4, EV_PAD5, EV_PAD6, EV_PAD7, EV_PAD8,
    EV_MODE_HOTCUE, EV_MODE_BEATLOOP, EV_MODE_SLIPLOOP, EV_MODE_BEATJUMP,
    EV_JUMP_PLUS, EV_JUMP_MINUS,
    /* the release of pad k (falling edge of its bit), also reported when SHIFT is held */
    EV_PAD_UP1, EV_PAD_UP2, EV_PAD_UP3, EV_PAD_UP4, EV_PAD_UP5, EV_PAD_UP6, EV_PAD_UP7, EV_PAD_UP8
};

/* The previous ERP_IN frame of one side (bytes 0x08..0x0e of the side, kept at their own index). */
typedef struct {
    uint8_t last[32];
    uint8_t primed; /* 0 until the first frame was seen: it only sets the baseline */
} erp_side;

/* Rising edges of the loop buttons, pad-mode buttons, BEAT JUMP buttons and pads between the
 * previous frame of this side and frame (len bytes). Presses while SHIFT is held (byte 0x09/0x11
 * bit 7) are dropped (releases are not). Writes at most cap events and returns how many. A frame too short to hold
 * the side's bytes gives 0 and changes nothing. The first frame only primes the baseline. */
int erp_edges(erp_side *s, const uint8_t *frame, int len, int side, int *events, int cap);

/* BEAT LOOP page from the pad lights: 1 on page 2 (pad-cell R byte 0xb3 on a pad that is not
 * blinking, else byte 0x10 is 0x00), 0 on page 1 (0xc1, else byte 0x10 is 0x07), -1 if the frame
 * cannot tell. */
int erp_led_page2(const uint8_t *led, int len, int side);

/* The hot cue pads (armed-cue/probe/report.md, P1). Side B sits 0x38 bytes later, as for every LED byte. */
enum { PADM_UNKNOWN = -1, PADM_OTHER = 0, PADM_HOTCUE = 1, PADM_GATECUE = 2 };
#define LED_CELL_HOTCUE  0x0e /* P1: the HOT CUE button's cell */
#define LED_CUEPADS_BYTE 0x0f /* P1: 0xff in HOT CUE and GATE CUE, 0x0c in every other mode */
#define LED_CUEPADS_ON   0xff
#define LED_HOTCUE_ON    0x98 /* P1: byte 0x0e in HOT CUE */
#define LED_GATECUE_ON   0x9b /* P1: byte 0x0e in GATE CUE */
#define LED_CELL_PAD0    0x1e /* P1: pad k's cell at 0x1e + 4k: R, G, B, 0 */
/* PADM_*: HOT CUE or GATE CUE (the pads are cue pads), another mode, or unknown (no frame, a short frame, a bad side) */
int erp_led_cue_mode(const uint8_t *led, int len, int side);
/* a pad's light 0xRRGGBB; 0 for a short frame or bad arguments */
uint32_t erp_led_pad_rgb(const uint8_t *led, int len, int side, int pad);
/* 1 the pad holds a cue (max(R,G,B) > LED_PAD_DARK_MAX), 0 empty, -1 short frame or bad arguments */
int erp_led_pad_lit(const uint8_t *led, int len, int side, int pad);
/* the pad's R, G, B = 0 in place; nothing else (a short frame or bad arguments change nothing) */
void erp_led_pad_dark(uint8_t *led, int len, int side, int pad);

/* Quantize (byte 0x0a bit 3, shared by both decks): 1 on, 0 off, -1 for a short frame. */
int erp_led_quantize(const uint8_t *led, int len);

/* Which deck a side shows, from the deck-select lights in the low nibble of byte 0x0c (side 0) / 0x44 (side 1):
 * 0x6 = deck 1 / 2 (returns 0), 0x9 = deck 3 / 4 (returns 1); anything else, no frame, a frame too short for the
 * byte or a bad side is unknown (-1) and counts as "not ours". Not bytes 0x09 / 0x41: those are the KEY SYNC
 * button's light (it follows MASTER and the keys), not a deck indicator. */
int erp_led_side_alt(const uint8_t *led, int len, int side);

/* MASTER: 1 when the deck a side shows is the tempo master, from bits 4..5 of byte 0x08 (side 0) / 0x40 (side 1):
 * level 2 = master, 1 = not. Any other level, a frame too short for the byte or a bad side is 0 (not master). The
 * levels were measured in the emulator only. The caller checks which deck the side shows. */
int erp_led_master(const uint8_t *led, int len, int side);

/* The loop light blinks (byte 0x0a bit 7 goes low about every 300 ms) while a loop is active.
 * One erp_led_loop per side. */
typedef struct {
    int seen;
    uint32_t low_ms;
} erp_led_loop;

void erp_led_loop_feed(erp_led_loop *s, const uint8_t *led, int len, int side, uint32_t now_ms);

/* 1 while bit 7 was seen low within the last 600 ms. */
int erp_led_loop_active(const erp_led_loop *s, uint32_t now_ms);

/* One single-producer (bus thread) single-consumer (UI thread) ring per side. A full ring drops
 * the new event. ev_pop gives 0 when empty. */
void ev_push(int side, int ev);
int ev_pop(int side);

#endif
