/* SPDX-License-Identifier: GPL-3.0-only */
/* phrase-jump: all tunables in one place. */
#ifndef PJ_TUNABLES_H
#define PJ_TUNABLES_H

#define SNAP_BEATS      0.15
#define WRAP_TOL_MS     60
#define JUMP_MS         50
#define LOAD_HOLD_MS    1000
#define JUMP_GAP_MS     300
#define CHECK_MS        500
#define CHECK_BEATS     2
#define CHECK_TOL_BEATS 1.0
#define CHECK_TOL_MS    5
#define FRAC_DEN        1000
#define DJ_MISS_LIMIT   3
#define PLAYFLAG_HOLD_MS 400 /* after a call the deck's playing flag is not trusted: it flips 0 to 42 ms after a paused forward jump and clears 285 to 328 ms after it */
#define REQ_MAX_AGE_MS  30   /* a queued request older than this when the worker reaches it is dropped without a call */
#define LABEL_HOLD_MS   1000 /* a label stays this long after an action (design 7) */
#define MOTION_EPS_S    1e-6 /* a deck whose position differs by less than this between two looks stands still */
#define MOVE_MAX_S      0.15 /* a forward step of at most this between two looks is playback (the fastest pitch with a slow UI tick still fits); more is a jump */
#define WORKER_MOVE_MS  40   /* the worker fires a timed call only when the deck's position made a playback step within this long */
#define MAX_RATE        2.0  /* the fastest a deck plays (tempo range WIDE, +100 %): a forward change within this times the gap is no cue (1.0.2) */
#define QWIN_BEATS      0.06 /* QUANTIZE: a playing call this soon after a beat may run at once instead of at the next beat */

/* A timed bar jump (D16). With QUANTIZE on the firmware takes the call at the next beat boundary (within 1.9 ms), and
 * a call made 50, 26, 11.5 and 2.6 ms before that boundary landed within 1.3 ms of it (pre-trigger-emu/report.md,
 * section 4), so the call is made QBAR_LEAD_MS before the bar: a cancel stays possible, and a hot cue or a second press
 * before it still reaches the engine, up to the last moment (a hot cue or BEAT JUMP press ends the wait at the press,
 * as the firmware runs it only at the next beat, which may be the bar itself: 1.0.2, review I1). QWIN_BEATS keeps the call out of the zone just after a beat
 * (a call there may run at once), at very fast tempos where 80 ms is more than a beat. */
#define QBAR_LEAD_MS    80         /* Q on: the call is made this long before beat 1 of the bar (later than beat 4 + QWIN_BEATS) */
#define QBAR_LAST_MS    20         /* Q on: the latest call, before beat 1 of the bar */
#define BAR_OFF_LEAD_MS 3          /* from pre-trigger-emu/report.md, section 4 (Q off: call-to-cut 2.85 ms) */
#define BAR_OFF_LATE_MS 15         /* Q off: how long after the call point a call is still made */

/* The armed cue's pad call on a playing deck (design §3.11; armed-cue/hotcue-call/report.md, H2). With QUANTIZE on the
 * firmware waits for the next line of the Quantize Beat Value and lands on it within ~0.1 ms, for 1, 1/2, 1/4 and 1/8; a
 * call up to ~14 ms after a BEAT line runs at once on that line (a call just after the start of the last beat would land
 * a beat early), after a finer line up to a few ms. So the call is made 18 to 2 ms before the beat: past every finer
 * line's grace, before the beat itself. With QUANTIZE off the jump happens at the call: it is made at the beat, up to
 * BAR_OFF_LATE_MS after. */
#define HC_QON_EARLY_MS 18
#define HC_QON_LATE_MS  2
#define HC_MIN_BEAT_MS  40  /* Q on: a beat shorter than this before the line (corrupt data) leaves no window: refused */
#define HC_TOL_MIN_S    0.03 /* a pad call's landing passes within max(this, half its change) of the cue, at most a beat */

/* 1.0.2 (review F2): the self-check's other-deck rule ("another deck made our jump while ours stood") judges only from
 * this long after the target's landing time on: the bar of a timed jump, the call of an immediate one. Before that a
 * loop wrap of the same length on another deck is no evidence (a Q-on call waits up to QBAR_LEAD_MS for the bar). The
 * same for a start: its wrong-deck rule waits START_LAT_MAX_MS after the call. */
#define OTHER_JUDGE_MS  15

/* 1.0.2 (review F4): after a DECK 1/2/3/4 press that changes a side's deck, the side is between two decks until the LED
 * frame names the new one (about 40 ms, jump-probe-report.md section 6): a TRACK SEARCH or SEARCH press there is answered
 * "Not ready", for at most this long. */
#define DSEL_WAIT_MS    150

#define BAR_MIN_LEAD_MS 60  /* a bar jump is aimed at a bar start at least this far ahead of the press */
#define PA_DEV_BEATS    1.0 /* a waiting action is cancelled when the deck is this many beats off where it should be */

/* Start with the phrase: a PLAY on a paused deck, timed to the playing deck's phrase change. */
#define START_LATENCY_MS 6  /* from pre-trigger-emu/report.md, section 3 (best lead 5.8-6.8 ms); replaced by the median of the measured starts */
#define START_MARGIN_MS  20 /* the playing deck's change is chosen at least this far beyond lead + latency (report, section 3: a start is skipped closer than lead + 20 ms) */
#define START_CHECK_MS   500 /* the paused deck must have moved within this long after the call */
#define START_LATE_MS    10  /* a call is made when it is at most this late; later, the start is cancelled */
#define START_LAT_N      7   /* the measured starts the latency's median is taken over */
#define START_LAT_MIN_MS 1   /* a measured start (call to first position change) is taken only when it is within [MIN, MAX] ms ... */
#define START_LAT_MAX_MS 20  /* ... (report section 3: 1.2 to 5.9 ms): a slower one is a hiccup or another cause, not the deck's latency */
#define START_RAMP_MS    3   /* effective start minus first change, added to each taken sample (report section 3: first change 3.5 to 4.1 ms, effective start 6.6 to 7.0 ms) */
#define START_LAT_MIN_N  3   /* START_LATENCY_MS stays the latency until this many starts were taken */
/* The armed cue's pad call on a paused deck (report H2): the deck starts 9.1-11.0 ms after the call when it was paused with
 * PLAY/PAUSE, 3.3-5.0 ms when it sits on its cue point (a fresh load, CUE, a GATE release); its first forward move comes
 * about 0.5 ms before the effective start. Its own ring of samples, the same rules as START_LAT_*. */
#define HC_START_LATENCY_MS 10
#define HC_START_RAMP_MS    0.5
#define HC_LAT_MIN_MS       2   /* a measured pad start (call to the first forward move from the cue) is taken within [MIN, START_LAT_MAX_MS] */
#define HC_MOVE_MAX_S       0.5 /* a pad start passes when the deck is ahead of the cue by more than MOVE_EPS and at most this */


/* armed-cue/probe/report.md, P1, P4c: a pad's cell (R, G, B) holds a cue when its brightest byte is above this. The
 * measured empty pad is 08 0b 04 (max 0x0b); every cue colour measured has a byte >= 0x75. */
#define LED_PAD_DARK_MAX 0x10

/* armed-cue/probe/report.md, P3, P5: SHIFT + a cue pad. Held ARM_HOLD_MS the press goes on to the firmware (it deletes
 * the cue, 3 of 3 measured); the hold is counted on the pad from ARM_COUNT_FROM_MS; the armed pad blinks with
 * ARM_BLINK_MS halves (the LED frames come about 20 a second, gap <= 64 ms). */
#define ARM_HOLD_MS 3000
#define ARM_COUNT_FROM_MS 1000
#define ARM_BLINK_MS 200
#define ARM_HOLD_LABEL_MS 250 /* the "Delete Cue" label is set again every tick while the pad is held, and goes this long after */

/* armed-cue/probe/report.md, P4: a live cue lands in the .EXT within 0.2 s of the press, and its LED lights 36 ms after
 * it. The press must be at most CM_LEARN_MS old for the position to be read from it; the files are read again
 * CM_REREAD_MS after a pad cell changed. */
#define CM_LEARN_MS 500
#define CM_REREAD_MS 500

/* cueplan.c: the own beat of a waiting deck is kept while the new estimate is within CP_KEEP_BEATS of it (no flipping
 * between two beats on every tick); a looping reference is followed through at most CP_LOOP_MAX_TURNS wraps. */
#define CP_KEEP_BEATS 0.6
#define CP_LOOP_MAX_TURNS 64

/* pending.c, PA_CUE: a paused deck is parked on its cue when it is within this many beats of it. */
#define CUE_PARK_TOL_BEATS 0.1
/* pending.c, PA_CUE (final review G): a paused deck's start is not queued in the tick that first sees its looping reference
 * wrap: the worker may not have looked at the wrap yet, and deckstart drops a start queued before it has (a jump of more
 * than a beat). It waits a tick, when the wrap's end is still the lead plus this far ahead (a UI tick and some). */
#define CUE_WRAP_WAIT_MS 40

#endif
