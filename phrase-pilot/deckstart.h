/* SPDX-License-Identifier: GPL-3.0-only
 *
 * deckstart: holds the play/pause facades (PlayPauseControlFacade) captured by the hook, makes the timed PLAY call
 * that starts a paused deck in time with another deck's phrase change, and checks afterwards that the right deck
 * started and how long the start took (the latency that times the next start).
 *
 * The request slot is the design of deckjump.c: a packed atomic (seq << 8) | state per deck, a claim CAS bound to the
 * request number, the request body read only by the claim winner, the fired number stored just before the call.
 *
 * Threads: ds_captured runs on the deck program's own thread (inside the hook), ds_request, ds_cancel and ds_rearm on
 * the UI thread, ds_state, ds_last_call, ds_fired_seq, ds_latency_ms and ds_last_latency_ms on any thread (atomics, and a
 * read of the facade's first word), ds_work on the mod's worker thread (the only caller of the firmware's play).
 */
#ifndef PJ_DECKSTART_H
#define PJ_DECKSTART_H

#include <stdint.h>

#include "jump.h" /* PJ_DECKS */
#include "tunables.h"

#define FW_SET_PLAYPAUSE 0x38
#define FW_PLAYPAUSE_VT  0x2bce368u
#define FW_PLAY          0x14415a8u /* from pre-trigger-emu/report.md, section 3 (slot 2 of the vtable: play(this, w1, w2)) */
#define PLAY_ARG1        1          /* from pre-trigger-emu/report.md, section 3 (stock w1) */
#define PLAY_ARG2        0          /* from pre-trigger-emu/report.md, section 3 (stock w2) */

typedef void (*ds_call_fn)(void *self, uint32_t a1, uint32_t a2);
enum { DS_OFF_NONE, DS_OFF_NOT_CAPTURED, DS_OFF_FAILED }; /* why starting is unavailable */
/* A deck's verdict on its request in one ds_work call. PASS: the deck moved. MISS: it did not move within
 * START_CHECK_MS. WRONG: another deck started instead (starting is off now). LATE: the window passed without a call.
 * DROP: the request ended without a call or a verdict (a track load, a start or stop of the deck, the facade gone,
 * starting off, bad numbers). */
enum { DS_EV_NONE, DS_EV_PASS, DS_EV_MISS, DS_EV_WRONG, DS_EV_LATE, DS_EV_DROP };

typedef struct {
    int ref;                    /* the playing deck */
    double ref_at_s, ref_spb_s; /* its phrase change (track s) and grid s/beat there */
    double tgt_at_s, tgt_spb_s; /* the paused deck's target (track s) and grid s/beat there */
    int hot;                    /* 0: the PLAY call; 1..8: the pad call of that kind instead (hotcue.h, design §3.11) */
    double from_s;              /* hot: where the deck starts from (the cue, track s); the start is timed from it */
    uint32_t seq;               /* set by ds_request */
} ds_req;

/* Resets all state. The real call is (ds_call_fn)FW_PLAY; tests pass a fake. */
void ds_init(ds_call_fn call);
/* From the hook: deck_id 0..3 is the deck number the builder was given; anything else is ignored. */
void ds_captured(int deck, void *facade);
/* DS_OFF_*. A captured object counts only while its first word is still the play/pause vtable (a read-only look at EP147's
 * memory): else it reads as not captured. */
int ds_state(int deck);
/* Queues a start and returns its request number (1, 2, ... per deck; 0 = refused: bad arguments, not captured, vtable,
 * failed, or a request still queued or being checked on that deck). A hot request needs the deck's cue facade
 * (hc_state), not the play/pause one, a kind 1..8 and a finite from_s >= 0; it passes when the deck moves forward from
 * from_s (not merely when its position changes: it lands on the cue first). The verdict on it comes back from ds_work, tagged
 * with this number (ds_ev_seq). */
int ds_request(int deck, const ds_req *r);
/* UI thread: withdraws deck's queued request number seq, decided from the packed state:
 *   DS_CXL_WITHDRAWN (1): it was queued and is idle now: no call will be made and no verdict is given.
 *   DS_CXL_CLAIMED (0): the worker has it (firing or being checked), or its call was made: a verdict follows.
 *   DS_CXL_GONE (-1): it ended with no call, or it is not a request of this deck: nothing is in flight. */
enum { DS_CXL_GONE = -1, DS_CXL_CLAIMED = 0, DS_CXL_WITHDRAWN = 1 };
int ds_cancel(int deck, uint32_t seq);
/* Any thread: when (the clock passed to ds_work) the deck last got a PLAY call. 1 = there was one and *ms is set (D20). */
int ds_last_call(int deck, uint32_t *ms);
/* Worker thread (about every ms). pos_s, bpm, playing and cid are the four decks' values; ev (may be NULL) gets each
 * deck's verdict on its request in this call. Returns 1 for a WRONG start (starting is off now), else 0. */
int ds_work(const double pos_s[PJ_DECKS], const double bpm[PJ_DECKS], const int playing[PJ_DECKS],
            const uint32_t cid[PJ_DECKS], uint32_t now_ms, int ev[PJ_DECKS]);
/* The request number of the verdict ds_work just gave in ev[deck] (meaningless when that was DS_EV_NONE). Worker thread. */
uint32_t ds_ev_seq(int deck);
/* The request number of the last request of deck whose call was started (set before the call; 0 = none). Any thread. */
uint32_t ds_fired_seq(int deck);
/* The latency a start is timed with, ms: START_LATENCY_MS until START_LAT_MIN_N starts were taken, then the median of the
 * last START_LAT_N taken ones. A start is taken when its call-to-first-move time is within [START_LAT_MIN_MS,
 * START_LAT_MAX_MS]; START_RAMP_MS is added to it (first change to effective start). Any thread. */
double ds_latency_ms(void);
/* The last taken sample (with the ramp), -1 until START_LAT_MIN_N starts were taken. Any thread. */
double ds_last_latency_ms(void);
/* The same for the pad starts (hot requests): HC_START_LATENCY_MS until START_LAT_MIN_N were taken, then the median of
 * the last START_LAT_N; a sample is the call to the first forward move from where the deck landed (the cue), within [HC_LAT_MIN_MS,
 * START_LAT_MAX_MS], plus HC_START_RAMP_MS. Any thread. */
double ds_hot_latency_ms(void);
double ds_hot_last_latency_ms(void);
/* Clears DS_OFF_FAILED (the mod's row was toggled). */
void ds_rearm(void);

#ifdef PC_TEST
/* Test hooks, run on the worker thread: before it claims a queued request (to run the UI side between its look and its
 * claim), and after the claim, before the fired number and the call (to hold the worker inside that window). */
extern void (*ds_test_before_claim)(int deck);
extern void (*ds_test_after_claim)(int deck);
#endif

#endif
