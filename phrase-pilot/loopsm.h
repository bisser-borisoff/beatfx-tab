/* SPDX-License-Identifier: GPL-3.0-only
 *
 * loopsm: the loop state machine of one deck (design 4.6 and 6.6). It decides from button events
 * (erp.h), the playhead and the loop light whether the deck is looping, with which start and
 * length. Pure code, no threads: call it from one thread (the UI thread) per deck. One loop_sm
 * per deck; a zeroed struct is a valid initial state (pad mode unknown, which counts as HOT CUE).
 */
#ifndef PHRASE_LOOPSM_H
#define PHRASE_LOOPSM_H

#include <stdint.h>

#include "erp.h"
#include "track.h"

/* loop_kind() */
enum { LOOP_NONE = 0, LOOP_NORMAL = 1, LOOP_SLIP = 2 };

typedef struct {
    int active, confirmed, end_fixed;
    double start_ms, len_beats, end_ms; /* end_ms only counts while end_fixed (loop from the file) */
    int mem_ok, mem_end_fixed;
    double mem_start, mem_len, mem_end;
    int in_ok;
    double in_ms;
    int mode;               /* last EV_MODE_* (0 = unknown, counts as HOT CUE) */
    int page_cnt;           /* BEAT LOOP page counted from the presses: 0 page 1, 1 page 2 */
    int lit_pad, lit_page;  /* the pad (1..8) and page that made the active loop, 0 = none */
    int have_prev, prev_playing;
    double prev_pos;
    uint32_t prev_now;
    int w_ok;               /* one observed backward jump, waiting for its partner */
    double w_to, w_len;
    int slip, slip_pad;     /* a slip loop (SLIP LOOP pad held) and its pad (1..8) */
    double slip_p0;         /* pos and time at its press */
    uint32_t slip_t0;
    int w_count;            /* consecutive consistent wraps seen (playhead-only fallback) */
    uint32_t w_now;
    double rate;            /* playback speed estimate (pos ms per wall ms), 0 = 1.0 */
    int reloop_wait;        /* RELOOP from outside: the deck re-enters at the next beat */
    uint32_t reloop_deadline;
    int jump_armed;
    uint32_t jump_deadline;
    int pend_ok;            /* a halving the deck may have ignored, parked until a wrap shows it */
    double pend_len;
    uint32_t pend_deadline;
    int pend_old_wraps;     /* old-length wraps seen since it was parked */
    int led_ever;
    uint32_t led_last;      /* when the active loop started */
    int led_block;
    uint32_t led_block_until;
} loop_sm;

/* Forget the loop, the remembered loop and the observation; the pad mode and BEAT LOOP page
 * stay (they survive a track load on the deck). */
void loop_reset(loop_sm *s);

/* A button event. page2: the LED reading of the BEAT LOOP page (1, 0, or -1 = unknown: use the
 * counted page). quantize: 1 on, 0 off (-1 counts as on). pos_ms: the playhead at the press. */
void loop_event(loop_sm *s, int ev, int page2, int quantize, double pos_ms, uint32_t now_ms,
                const track_data *t);

/* One playhead sample (about 30 per second). led_active: erp_led_loop_active() of this deck. */
void loop_observe(loop_sm *s, double pos_ms, int playing, int led_active, uint32_t now_ms,
                  const track_data *t);

/* 1 while a loop is active, with its start (ms) and length (beats, may be fractional). */
int loop_get(const loop_sm *s, double *start_ms, double *len_beats);

/* LOOP_NONE, LOOP_NORMAL, or LOOP_SLIP (a SLIP LOOP pad is held: pos shows the heard loop, the
 * track runs on in the shadow and the head jumps there at the release). */
int loop_kind(const loop_sm *s);

/* 1 while a slip loop is active: the playhead and time at its press (the shadow position is
 * p0 + (now - t0) at speed 1). */
int loop_slip_origin(const loop_sm *s, double *p0_ms, uint32_t *t0_ms);

#endif
