/* SPDX-License-Identifier: GPL-3.0-only
 *
 * jump: pure maths that turns "next / previous phrase" into one or two firmware beat-jump
 * calls. No state, no I/O.
 */
#ifndef PJ_JUMP_H
#define PJ_JUMP_H

#include <stdint.h>

#include "phrase.h"

#define PJ_DECKS 4 /* decks 1..4: ids 0..3 everywhere */

#define JUMP_FWD 0
#define JUMP_REV 1

typedef struct {
    int n;                /* number of beatJump calls, 0 = do nothing */
    int dir;              /* JUMP_FWD / JUMP_REV */
    uint32_t beat[2];     /* numerator | denominator << 16, in call order: whole beats first, then the
                             fraction; a part that is zero is left out; unused entries are 0 */
    double delta_beats;   /* the signed position change the self-check expects, in beats */
    /* What the self-check compares, in TRACK seconds (pos_s is track time, the firmware moves grid beats,
     * deck_info.bpm is the pitched tempo). The UI thread fills them from the track's grid (apply_out). */
    double delta_s;       /* the change the calls make, signed: from the PQTZ grid, never the live BPM */
    double spb_s;         /* grid seconds per beat at the landing */
    double rate;          /* playback rate of the deck: live BPM * grid seconds per beat at the start / 60 */
    double other_rate[PJ_DECKS];  /* the same for each other deck, indexed by deck; NAN when not known; the own deck's entry is NAN */
    double other_spb_s[PJ_DECKS]; /* grid seconds per beat of each other deck at its position, NAN (or 0) when not known */
    /* A timed request (jump_at_bar): the worker calls it when this deck's position is in [at_s, last_s], and
     * computes the rates then from the live bpm (rate = bpm * spb0_s / 60; the others' from their other_spb_s). */
    int timed;            /* 1: call when this deck's position is in [at_s, last_s]; 0: at once */
    double at_s, last_s;  /* this deck's track seconds */
    double spb0_s;        /* grid seconds per beat at the call point */
    int paused;           /* 1: a paused deck's jump (jump_next / jump_prev, PR_NOW): checked as a paused deck's whatever the
                             playing flag says (1.0.2, review F5: the flag reads 1 for 250 ms after a stop) */
    double bar_s;         /* the bar the call is timed to (track s): where the deck lands (1.0.2, the self-check's other-deck rule waits for it) */
    int hot;              /* 0: beat-jump calls (n, dir, beat); 1..8: one pad call of that kind instead (hotcue.h, design §3.11) */
    uint32_t seq;         /* the request number: set by dj_request, ignored on input */
} jump_req;

/* The time in ms of the 1-based fractional beat p on the grid ms[0..n-1] (n >= 2): the exact inverse of
 * beat_pos (same interpolation, same extrapolation with the first / last interval). NAN when n < 2. */
double beat_to_ms(const uint32_t *ms, int n, double p);

/* num | den << 16, both truncated to 16 bits. */
uint32_t jump_beat(unsigned num, unsigned den);

/* A paused deck's jump to the next or the previous phrase, from the exact position p: the whole beats, then the
 * fraction. For "back" the first-beat test uses beat_snap(p), as the phrase count of a stopped deck does.
 * 1 = a jump is possible and *out is filled, 0 = unavailable (*out is zeroed). A playing deck jumps through
 * pending.c (jump_at_bar). */
int jump_next(const phrase_view *v, double p, jump_req *out);
int jump_prev(const phrase_view *v, double p, jump_req *out);

/* A paused deck's jump from p to target (whole beats, then the fraction, as jump_next). 0 when |target - p| < 1e-6
 * or impossible. paused = 1. */
int jump_paused_to(double p, double target, jump_req *out);

/* A timed jump from the start of beat `from` to the start of beat `to` (whole 1-based beats on the grid, from != to).
 * Fills *out as a timed request: one call, the call window of QUANTIZE on (quantize != 0) or off. 1 = filled, 0 =
 * not possible (*out is zeroed): a beat outside the grid, a beat that is not whole, from == to. The caller fills
 * other_spb_s. */
int jump_at_bar(const uint32_t *ms, int nbeats, double from, double to, int quantize, jump_req *out);

/* The armed cue's pad call on a playing deck (design §3.11): timed to the start of the deck's own beat `from` (whole,
 * 1-based), where the firmware moves the deck to the cue at cue_s (track s, exact: the firmware's own cue, not a grid
 * beat). hot = kind (1..8), n = 1 (one call). The window: QUANTIZE on (quantize != 0) [bar - HC_QON_EARLY_MS,
 * bar - HC_QON_LATE_MS], off [bar, bar + BAR_OFF_LATE_MS]. delta_s = cue_s - bar_s (may be 0: the call still goes, it starts
 * a stored loop), delta_beats the same in beats, spb_s at the cue, spb0_s of the beat before `from`. 1 = filled, 0 = not
 * possible (*out is zeroed): kind outside 1..8, `from` not whole or outside the grid, cue_s not finite or negative, and
 * with QUANTIZE on a beat before `from` shorter than HC_MIN_BEAT_MS. The caller fills other_spb_s. */
int jump_hot_at(const uint32_t *ms, int nbeats, double from, double cue_s, int quantize, int kind, jump_req *out);

#endif
