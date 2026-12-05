/* SPDX-License-Identifier: GPL-3.0-only
 *
 * deckjump: holds the deck objects (facades) captured by the hook, makes the firmware beat-jump
 * calls and checks afterwards that the right deck really moved.
 *
 * Threads: dj_captured runs on the deck program's own thread (inside the hook), dj_request
 * and dj_rearm on the UI thread, dj_state on any thread (atomics, and a read of the facade's first word), dj_work on the mod's
 * worker thread. They share state through C11 atomics only; nothing here takes a lock the hook could wait on.
 */
#ifndef PJ_DECKJUMP_H
#define PJ_DECKJUMP_H

#include <stdint.h>

#include "jump.h"
#include "tunables.h"

#define FW_BEATJUMP   0x144ad30u
#define FW_FACADE_VT  0x2bcf8d0u
#define FW_SET_BUILD  0x1565b88u
#define FW_SET_FACADE 0x50

typedef void (*dj_call_fn)(void *self, uint32_t beat, int dir, int pause);
enum { DJ_OFF_NONE = 0, DJ_OFF_NOT_CAPTURED, DJ_OFF_FAILED }; /* why jumping is unavailable */
/* A deck's verdict on its request in one dj_work call (dj_work's ev[d]). DROP: the request ended without a
 * verdict (track load or eject, a start or stop after the hold, a bad tempo or position, the facade gone before
 * the first call, or another deck failed while it was open). LATE: a timed request whose window passed without a
 * call (no call was made). */
enum { DJ_EV_NONE = 0, DJ_EV_PASS, DJ_EV_MISS, DJ_EV_FAIL, DJ_EV_DROP, DJ_EV_LATE };

/* Resets all state. The real call is (dj_call_fn)FW_BEATJUMP; tests pass a fake. */
void dj_init(dj_call_fn call);
/* From the hook: deck_id 0..3 is the deck number the builder was given; anything else is ignored.
 * Every capture replaces that id's slot. */
void dj_captured(int deck_id, void *facade);
/* DJ_OFF_* for deck 0..3 (anything else reads as not captured). A captured object counts only while its first word is still the facade vtable (a
 * read-only look at EP147's memory, as dj_request does): else it reads as not captured. */
int dj_state(int deck);
/* The clock that stamps a request in dj_request, in ms (wraps like the now_ms arguments). The default, set by
 * dj_init, is the kernel's CLOCK_MONOTONIC, the clock the worker passes to dj_work; tests install their own after
 * dj_init. A request older than REQ_MAX_AGE_MS when the worker comes to it is dropped (DJ_EV_DROP) without a call:
 * the position it was made at is no longer the position the deck is at. */
void dj_set_clock(uint32_t (*now)(void));
/* Clears DJ_OFF_FAILED (the mod's row was toggled). */
void dj_rearm(void);
/* Queues a jump and returns its request number (1, 2, ... per deck; 0 = refused: bad arguments, not captured,
 * failed, vtable mismatch, a request still pending or being checked on that deck, or less than JUMP_GAP_MS since
 * the last one). The verdict on it comes back from dj_work tagged with this number (dj_ev_seq). */
int dj_request(int deck, const jump_req *r, uint32_t now_ms);
/* A timed request (r->timed, from jump_at_bar) is held until the deck's position is in [at_s, last_s], then called
 * by the worker (see dj_work). It ignores JUMP_GAP_MS and REQ_MAX_AGE_MS (both are for immediate requests) and is
 * refused when the deck has a request queued, firing or being checked, or when at_s, last_s or spb0_s are bad. */
/* UI thread: withdraws deck's queued request number seq. The answer is decided from the request's state:
 *   DJ_CXL_WITHDRAWN (1): it was queued and is idle now: no call will be made and no verdict is given.
 *   DJ_CXL_CLAIMED (0): the worker has it (firing or being checked), or its call was made: a verdict follows.
 *   DJ_CXL_GONE (-1): it ended with no call, or it is not a request of this deck: nothing is in flight.
 * A caller that only asks "was it withdrawn" tests == 1. */
enum { DJ_CXL_GONE = -1, DJ_CXL_CLAIMED = 0, DJ_CXL_WITHDRAWN = 1 };
int dj_cancel(int deck, uint32_t seq);
/* Any thread: when (the clock the worker passes to dj_work, in ms) deck last got a firmware call, from any request.
 * 1 = there was one and *ms is set, 0 = none yet (D20). */
int dj_last_call(int deck, uint32_t *ms);
/* The request number of the last request of deck whose call was started (set before the call; 0 = none). Any thread. */
uint32_t dj_fired_seq(int deck);
/* Worker thread (about every ms): makes queued calls (a timed one when its position is in the window) and runs the self-check. pos_s, bpm, playing
 * and content_id are the four decks' current values. ev (may be NULL) gets each deck's verdict on its request
 * in this call, DJ_EV_*; a request ends with at most one. Returns 0 nothing, 1 a check failed (jumping is
 * now off; exactly once per failure), 2 a jump did not happen (jumping stays on; DJ_MISS_LIMIT
 * misses in a row, with no pass between, count as a failure and return 1). */
int dj_work(const double pos_s[PJ_DECKS], const double bpm[PJ_DECKS], const int playing[PJ_DECKS],
            const uint32_t content_id[PJ_DECKS], uint32_t now_ms, int ev[PJ_DECKS]);
/* Worker thread, after dj_work: the request number of the verdict dj_work just gave in ev[deck] (meaningless
 * when that was DJ_EV_NONE). */
uint32_t dj_ev_seq(int deck);

#ifdef PC_TEST
/* Test hook: called by the worker (on its thread) right before it claims a queued request, so a test can run the UI
 * side (dj_cancel, dj_request) deterministically between the worker's look and its claim. */
extern void (*dj_test_before_claim)(int deck);
/* Test hook: called by the worker after it claimed a request (state FIRING) and before it stores dj_fired_seq and makes
 * the call, so a test can hold the worker inside that window. */
extern void (*dj_test_after_claim)(int deck);
#endif

#endif
