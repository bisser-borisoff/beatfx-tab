/* SPDX-License-Identifier: GPL-3.0-only
 *
 * deckjump: see deckjump.h.
 *
 * Per deck, a request slot moves through an atomic state:
 *   IDLE -> WRITING (UI thread, CAS) -> QUEUED (UI thread, release) -> FIRING (worker, CAS) -> CHECKING
 *   (worker, after the calls) -> IDLE (worker). The UI thread's dj_cancel is a CAS QUEUED -> IDLE: of it and the
 *   worker's FIRING CAS exactly one wins. The UI thread only ever enters from IDLE, so a request while one
 *   is queued or being checked is refused. The request body is written in WRITING and read only by
 *   the worker that won the claim (a few fields the worker needs to decide are published as atomics); the check data is touched by the worker alone.
 */
#include "deckjump.h"
#include "hotcue.h"
#include "motion.h"

#include <math.h>
#include <string.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "tunables.h"

enum { RQ_IDLE = 0, RQ_WRITING, RQ_QUEUED, RQ_FIRING, RQ_CHECKING };

typedef struct {
    uint32_t seq;         /* the request this check belongs to */
    int stage;            /* 0 = first window, 1 = after the corrective call */
    uint32_t call_ms;     /* when the calls were made */
    uint32_t stage_ms;    /* when the current window started */
    uint32_t window_ms;   /* length of the current window */
    double base;          /* this deck's pos_s just before the calls */
    double other_base[PJ_DECKS];  /* each other deck's pos_s at the same time */
    double bpm;
    double delta_s;       /* the change the calls make, track seconds (from the grid) */
    double spb_s;         /* grid seconds per beat at the landing */
    double rate;          /* the deck's playback rate at the request */
    double other_rate[PJ_DECKS];  /* each other deck's, NAN when not known */
    double other_spb_s[PJ_DECKS]; /* each other deck's grid seconds per beat; our own spb_s when not known */
    double delta_beats;   /* the request's signed change in beats */
    unsigned other_seq[PJ_DECKS]; /* each other deck's request number when our calls were made */
    int other_busy[PJ_DECKS];     /* that deck had a request in flight at some time since our calls (sticky) */
    int playing;
    int other_playing[PJ_DECKS];
    uint32_t hold_ms;     /* when the last call was made: the playing flags are not trusted for PLAYFLAG_HOLD_MS after */
    int hold_playing;     /* this deck's playing flag as of the last call (it stands in for the live flag during the hold) */
    uint32_t other_cid[PJ_DECKS]; /* each other deck's content_id at the call */
    uint32_t judge_ms;    /* the other-deck rule judges from this long after call_ms on: the landing + OTHER_JUDGE_MS (F2) */
    int hot;              /* the request was a pad call (design §3.11): its landing is the firmware's cue, a wrong one is a miss */
} check_t;

/* The kernel's clock, read directly (the SDK's harness replaces clock_gettime with a simulated clock for the UI
 * thread; on the deck both are the same monotonic clock the worker's reader_ms reads). */
static uint32_t kernel_ms(void)
{
#if defined(__linux__)
    struct timespec ts;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
#elif defined(__APPLE__)
    return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000u);
#else
#error "kernel_ms: no clock for this system"
#endif
}

static dj_call_fn g_call;
static uint32_t (*g_clock)(void) = kernel_ms; /* UI thread (dj_request); set before the threads run */
static uint32_t g_stamp[PJ_DECKS];         /* written in WRITING with g_req: the clock at the request */
static atomic_uintptr_t g_facade[PJ_DECKS];
static atomic_int g_failed;
static atomic_int g_miss;           /* consecutive misses, all decks; worker writes, rearm resets */

/* The slot's state and the request number it belongs to, in ONE atomic: (seq << 8) | state. Every transition is a
 * CAS on the whole value, so a worker that looked at request 5 can only claim request 5, never a request 6 that was
 * queued over it after a cancel. */
static atomic_uint_least64_t g_rq[PJ_DECKS];
#define RQV(seq, st) (((uint64_t)(uint32_t)(seq) << 8) | (uint64_t)(st))
#define RQ_ST(v)     ((int)((v) & 0xffu))
#define RQ_SEQ(v)    ((uint32_t)((v) >> 8))
/* What the worker needs to know about a queued request before it claims it, published as atomics with the QUEUED
 * store (the body g_req is read only by whoever won the claim). A value read for a request that was withdrawn
 * meanwhile is harmless: the claim, bound to the request number, then fails. */
static atomic_int g_win_timed[PJ_DECKS];
static atomic_uint_least64_t g_win_at[PJ_DECKS], g_win_last[PJ_DECKS]; /* the bits of a double */
static atomic_uint_least64_t g_win_dev[PJ_DECKS]; /* the bits of PA_DEV_BEATS * spb0_s: a bigger jump ends the request (F1) */
static uint64_t dbits(double x) { uint64_t u; memcpy(&u, &x, sizeof u); return u; }
static double bitsd(uint64_t u) { double x; memcpy(&x, &u, sizeof x); return x; }
static jump_req g_req[PJ_DECKS];           /* written in WRITING, read after QUEUED */
static uint32_t g_last_ms[PJ_DECKS];       /* UI thread only */
static int g_has_last[PJ_DECKS];           /* UI thread only */
static atomic_uint g_seq[PJ_DECKS];        /* the last request number given (UI thread writes) */
static atomic_uint g_fired[PJ_DECKS];      /* the last request number whose call was started (worker writes) */
#ifdef PC_TEST
void (*dj_test_after_claim)(int deck); /* the worker, claimed, before it stores g_fired and calls */
#endif
static uint32_t g_call_ms[PJ_DECKS];       /* worker only: when this deck last got a firmware call (D20) */
static int g_has_call[PJ_DECKS];           /* worker only */
static atomic_uint g_call_pub[PJ_DECKS];   /* the same two, published to the UI thread (dj_last_call) */
static atomic_int g_has_pub[PJ_DECKS];

static check_t g_ck[PJ_DECKS];             /* worker only */
static uint32_t g_cid[PJ_DECKS];           /* worker only: last content_id seen */
static int g_cid_valid[PJ_DECKS];          /* worker only */
static mv_w g_mv[PJ_DECKS];                /* worker only: whether each deck's position is moving (F1) */
static int g_ev[PJ_DECKS];                 /* worker only: the verdicts of this dj_work call */
static uint32_t g_evseq[PJ_DECKS];

void dj_init(dj_call_fn call)
{
    g_call = call;
    g_clock = kernel_ms;
    for (int i = 0; i < PJ_DECKS; i++)
        atomic_store(&g_facade[i], 0);
    atomic_store(&g_failed, 0);
    atomic_store(&g_miss, 0);
    for (int d = 0; d < PJ_DECKS; d++) {
        atomic_store(&g_rq[d], RQV(0, RQ_IDLE));
        atomic_store(&g_win_timed[d], 0);
        atomic_store(&g_win_at[d], 0);
        atomic_store(&g_win_last[d], 0);
        atomic_store(&g_win_dev[d], 0);
        g_req[d] = (jump_req){ 0 };
        g_stamp[d] = 0;
        g_last_ms[d] = 0;
        g_has_last[d] = 0;
        atomic_store(&g_seq[d], 0);
        atomic_store(&g_fired[d], 0);
        g_call_ms[d] = 0;
        g_has_call[d] = 0;
        atomic_store(&g_call_pub[d], 0);
        atomic_store(&g_has_pub[d], 0);
        g_ev[d] = DJ_EV_NONE;
        g_evseq[d] = 0;
        g_ck[d] = (check_t){ 0 };
        g_cid[d] = 0;
        g_cid_valid[d] = 0;
        g_mv[d] = (mv_w){ 0 };
    }
}

void dj_set_clock(uint32_t (*now)(void))
{
    g_clock = now ? now : kernel_ms;
}

void dj_captured(int deck_id, void *facade)
{
    if (deck_id < 0 || deck_id >= PJ_DECKS)
        return;
    atomic_store(&g_facade[deck_id], (uintptr_t)facade);
}

/* A facade is valid when it is non-NULL and its first machine word is the facade vtable. */
static int facade_ok(uintptr_t f)
{
    if (!f)
        return 0;
    return *(const volatile uintptr_t *)f == (uintptr_t)FW_FACADE_VT;
}

int dj_state(int deck)
{
    if (atomic_load(&g_failed))
        return DJ_OFF_FAILED;
    if (deck < 0 || deck >= PJ_DECKS || !facade_ok(atomic_load(&g_facade[deck])))
        return DJ_OFF_NOT_CAPTURED; /* never captured, or the object no longer looks like a facade (read-only check) */
    return DJ_OFF_NONE;
}

void dj_rearm(void)
{
    atomic_store(&g_failed, 0);
    atomic_store(&g_miss, 0);
}

int dj_request(int deck, const jump_req *r, uint32_t now_ms)
{
    if (deck < 0 || deck >= PJ_DECKS || !r || r->n < 1 || r->n > 2 || (r->dir != 0 && r->dir != 1))
        return 0;
    if (atomic_load(&g_failed))
        return 0;
    if (r->hot) { /* a pad call (design §3.11): timed only, kind 1..8, and the cue facade instead of the beat-jump one */
        if (r->hot < HC_KIND_MIN || r->hot > HC_KIND_MAX || !r->timed || hc_state(deck) != HC_OFF_NONE)
            return 0;
    } else if (!facade_ok(atomic_load(&g_facade[deck]))) {
        return 0;
    }
    if (r->timed) {
        if (!isfinite(r->at_s) || !isfinite(r->last_s) || r->last_s < r->at_s || !(r->spb0_s > 0.0) ||
            !isfinite(r->spb0_s))
            return 0;
    } else if (g_has_last[deck] && (uint32_t)(now_ms - g_last_ms[deck]) < JUMP_GAP_MS) {
        return 0;
    }
    uint64_t expect = atomic_load(&g_rq[deck]);
    if (RQ_ST(expect) != RQ_IDLE)
        return 0;
    uint32_t seq = atomic_load(&g_seq[deck]) + 1;
    if (seq == 0) seq = 1;
    if (!atomic_compare_exchange_strong(&g_rq[deck], &expect, RQV(seq, RQ_WRITING)))
        return 0;
    atomic_store(&g_seq[deck], seq);
    g_req[deck] = *r;
    g_req[deck].seq = seq;
    g_stamp[deck] = g_clock();
    if (!r->timed) { /* the gap guards immediate requests only (D15) */
        g_last_ms[deck] = now_ms;
        g_has_last[deck] = 1;
    }
    atomic_store(&g_win_timed[deck], r->timed != 0);
    atomic_store(&g_win_at[deck], dbits(r->timed ? r->at_s : 0.0));
    atomic_store(&g_win_last[deck], dbits(r->timed ? r->last_s : 0.0));
    atomic_store(&g_win_dev[deck], dbits(r->timed ? PA_DEV_BEATS * r->spb0_s : 0.0));
    atomic_store(&g_rq[deck], RQV(seq, RQ_QUEUED));
    return (int)seq;
}

int dj_cancel(int deck, uint32_t seq)
{
    if (deck < 0 || deck >= PJ_DECKS || seq == 0)
        return DJ_CXL_GONE;
    uint64_t expect = RQV(seq, RQ_QUEUED);
    if (atomic_compare_exchange_strong(&g_rq[deck], &expect, RQV(seq, RQ_IDLE)))
        return DJ_CXL_WITHDRAWN;
    /* expect now holds what the slot was: decided from that, never from g_fired (which the worker stores later) */
    uint32_t s = RQ_SEQ(expect);
    int st = RQ_ST(expect);
    if (s == seq && (st == RQ_FIRING || st == RQ_CHECKING)) return DJ_CXL_CLAIMED;
    if (s == seq && st == RQ_IDLE && atomic_load(&g_fired[deck]) == seq) return DJ_CXL_CLAIMED; /* the call was made, the check ended */
    return DJ_CXL_GONE;
}

int dj_last_call(int deck, uint32_t *ms)
{
    if (deck < 0 || deck >= PJ_DECKS || !atomic_load(&g_has_pub[deck])) return 0;
    if (ms) *ms = atomic_load(&g_call_pub[deck]);
    return 1;
}

uint32_t dj_fired_seq(int deck)
{
    return deck >= 0 && deck < PJ_DECKS ? atomic_load(&g_fired[deck]) : 0;
}

uint32_t dj_ev_seq(int deck)
{
    return deck >= 0 && deck < PJ_DECKS ? g_evseq[deck] : 0;
}

/* Ends deck d's request (queued or being checked), with the verdict ev (DJ_EV_NONE: none to report). */
/* The worker's own transitions (it owns the slot in FIRING and CHECKING): the request number stays. */
static void set_state(int d, int st)
{
    atomic_store(&g_rq[d], RQV(RQ_SEQ(atomic_load(&g_rq[d])), st));
}

/* The worker made a firmware call for deck d: remembered for the check's hold (D20) and published for the UI. */
static void note_call(int d, uint32_t now_ms)
{
    g_call_ms[d] = now_ms;
    g_has_call[d] = 1;
    atomic_store(&g_call_pub[d], now_ms);
    atomic_store(&g_has_pub[d], 1);
}

static void drop(int d, int ev)
{
    if (ev != DJ_EV_NONE) {
        g_ev[d] = ev;
        g_evseq[d] = RQ_ST(atomic_load(&g_rq[d])) == RQ_CHECKING ? g_ck[d].seq : g_req[d].seq;
    }
    g_ck[d] = (check_t){ 0 };
    set_state(d, RQ_IDLE);
}

/* The request of deck d, claimed by the worker (state FIRING): all calls in order, then the baseline for the check. Returns 1
 * when the facade stopped validating after the first call went out (a failure). */
static int execute(int d, const double pos_s[PJ_DECKS], const double bpm[PJ_DECKS], const int playing[PJ_DECKS],
                   const uint32_t content_id[PJ_DECKS], uint32_t now_ms)
{
    jump_req req = g_req[d];
#ifdef PC_TEST
    if (dj_test_after_claim) dj_test_after_claim(d);
#endif
    /* A timed request takes its rates from the live tempo now, at the call (D14); the request-time rates are for
       immediate requests. */
    if (req.timed) {
        req.rate = bpm[d] * req.spb0_s / 60.0;
        for (int o = 0; o < PJ_DECKS; o++) {
            double r = bpm[o] * req.other_spb_s[o] / 60.0;
            req.other_rate[o] = o != d && bpm[o] > 0.0 && req.other_spb_s[o] > 0.0 && isfinite(r) ? r : NAN;
        }
    }
    /* A request that waited too long is for a position the deck has left (the beat counts in it are from the
       moment of the press): no call. The worker is normally a millisecond behind. A timed request is made to
       wait for its window. */
    if (!req.timed && (int32_t)(now_ms - g_stamp[d]) > REQ_MAX_AGE_MS) { /* signed: a stamp a ms after the worker's own sample is not old */
        drop(d, DJ_EV_DROP);
        return 0;
    }
    int pos_ok = 1;
    for (int o = 0; o < PJ_DECKS; o++)
        pos_ok &= isfinite(pos_s[o]) != 0;
    if (!(bpm[d] > 0.0) || !isfinite(bpm[d]) || !pos_ok ||
        !isfinite(req.delta_s) || !(req.spb_s > 0.0) || !isfinite(req.spb_s) || !(req.rate > 0.0) ||
        !isfinite(req.rate)) {
        drop(d, DJ_EV_DROP);
        return 0;
    }
    if (req.hot) { /* one pad call; the firmware times it itself with QUANTIZE on */
        void *fac = hc_take(d); /* one look (review M3): the call goes through this very pointer */
        if (!fac) {
            drop(d, DJ_EV_DROP);
            return 0;
        }
        atomic_store(&g_fired[d], req.seq); /* before the call: whoever sees the call sees the number */
        if (!hc_call(fac, req.hot)) { /* cannot happen: the kind was checked at the request */
            drop(d, DJ_EV_FAIL);
            return 1;
        }
        note_call(d, now_ms);
        req.n = 0; /* no beat-jump calls */
    }
    for (int i = 0; i < req.n; i++) {
        uintptr_t f = atomic_load(&g_facade[d]);
        if (!g_call || !facade_ok(f)) {
            drop(d, i > 0 ? DJ_EV_FAIL : DJ_EV_DROP);
            return i > 0; /* a pointer that changed between two calls is not what we think it is */
        }
        atomic_store(&g_fired[d], req.seq); /* before the call: whoever sees the call sees the number */
        g_call((void *)f, req.beat[i], req.dir, 0);
        note_call(d, now_ms);
    }
    check_t *c = &g_ck[d];
    c->seq = req.seq;
    c->stage = 0;
    c->call_ms = now_ms;
    c->stage_ms = now_ms;
    c->base = pos_s[d];
    c->bpm = bpm[d];
    c->delta_s = req.delta_s;
    c->spb_s = req.spb_s;
    c->rate = req.rate;
    c->delta_beats = req.delta_beats;
    c->hot = req.hot;
    for (int o = 0; o < PJ_DECKS; o++) {
        if (o == d) continue;
        c->other_base[o] = pos_s[o];
        c->other_rate[o] = req.other_rate[o];
        c->other_spb_s[o] = req.other_spb_s[o] > 0.0 && isfinite(req.other_spb_s[o]) ? req.other_spb_s[o] : req.spb_s;
        c->other_seq[o] = atomic_load(&g_seq[o]);
        c->other_busy[o] = RQ_ST(atomic_load(&g_rq[o])) != RQ_IDLE;
        c->other_playing[o] = playing[o] != 0;
        c->other_cid[o] = content_id[o];
    }
    /* 1.0.2 (review F2): the target lands at the bar of a timed request (a Q-on call waits for it), at once otherwise */
    double lead_s = req.timed && isfinite(req.bar_s) ? (req.bar_s - pos_s[d]) / req.rate : 0.0;
    c->judge_ms = (uint32_t)(lead_s > 0.0 ? lround(fmin(lead_s, 5.0) * 1000.0) : 0) + OTHER_JUDGE_MS;
    c->playing = !req.paused && playing[d] != 0; /* 1.0.2 (review F5): a paused deck's jump is checked as one, whatever the flag */
    c->hold_ms = now_ms;
    c->hold_playing = c->playing;
    if (c->playing) {
        double w = CHECK_BEATS * 60000.0 / bpm[d];
        c->window_ms = w > 5000.0 ? 5000 : w > CHECK_MS ? (uint32_t)ceil(w) : CHECK_MS;
    } else {
        c->window_ms = CHECK_MS;
    }
    set_state(d, RQ_CHECKING);
    return 0;
}

/* One look at a pending check. Returns EV_NONE (still open or finished quietly), EV_PASS, EV_MISS
 * (the window ended and nothing moved but normal playback) or EV_FAIL.
 *
 * Everything is in TRACK seconds: pos_s is track time, the firmware moves grid beats whatever the
 * pitch, deck_info.bpm is the pitched tempo. So the expected change is the request's delta_s (from
 * the grid) plus rate * elapsed while the deck played, and the tolerance one grid beat (spb_s). */
enum { EV_NONE = 0, EV_PASS, EV_MISS, EV_FAIL };
static int evaluate(int d, const double pos_s[PJ_DECKS], const int playing[PJ_DECKS],
                    const uint32_t content_id[PJ_DECKS], uint32_t now_ms)
{
    check_t *c = &g_ck[d];
    for (int o = 0; o < PJ_DECKS; o++)
        if (!isfinite(pos_s[o])) {
            drop(d, DJ_EV_DROP);
            return EV_NONE;
        }
    /* The playing flag of the deck that got the call reads wrong for a while after it (it is set 0 to 42 ms
       after a paused forward jump and clears 285 to 328 ms after it): in that time the state recorded at the
       call stands in for the live flag. The other deck's flag is read live. */
    int hold = (uint32_t)(now_ms - c->hold_ms) < PLAYFLAG_HOLD_MS;
    int self_playing = hold ? c->hold_playing : playing[d] != 0;
    if (self_playing != c->playing) { /* the deck started or stopped: no basis to judge */
        drop(d, DJ_EV_DROP);
        return EV_NONE;
    }
    double elapsed_s = (uint32_t)(now_ms - c->call_ms) / 1000.0;
    double adv_s = c->playing ? c->rate * elapsed_s : 0.0; /* the deck's own playback since the call */
    double err = (pos_s[d] - c->base) - (c->delta_s + adv_s);
    /* Rule 1: while our window is open our own pass test comes first. The pass tolerance is one grid beat, and
       for a short jump at most half of it (a 1-beat jump must not pass before it has moved). A paused deck is
       exact to CHECK_TOL_MS. tol_miss is the width of "has not moved" for the end of the window. */
    double tol_miss = c->playing ? CHECK_TOL_BEATS * c->spb_s : CHECK_TOL_MS / 1000.0;
    double tol = c->playing ? fmin(CHECK_TOL_BEATS, 0.5 * fabs(c->delta_beats)) * c->spb_s : CHECK_TOL_MS / 1000.0;
    if (c->hot) /* a pad call may change nothing (the cue on its own beat): half the change, at least HC_TOL_MIN_S, at most a beat */
        tol = fmin(CHECK_TOL_BEATS * c->spb_s, fmax(HC_TOL_MIN_S, 0.5 * fabs(c->delta_s)));
    if (fabs(err) <= tol) {
        drop(d, DJ_EV_PASS);
        return EV_PASS;
    }
    /* Rules 2 to 4: the only thing that fails a deck before its window ends, apart from its own movement, is
       another deck having made OUR jump (the same direction and size in beats, within half a beat of that deck's
       grid) while our deck did not move: any of the other three. Everything else another deck does (a loop wrap,
       a hot cue, a scratch, its own jump) is ignored here. While a deck has a request of its own in flight
       (queued, being checked, or one that ended since our calls: other_busy is sticky) its moves are its own. A
       track load, eject or play/pause toggle on it also explains any movement: the test is skipped then. */
    int unmoved = fabs((pos_s[d] - c->base) - adv_s) <= fmin(tol_miss, 0.5 * fabs(c->delta_s));
    /* 1.0.2 (review F2): only once the target had its chance to land (judge_ms): before that a loop wrap of our jump's
       length on another deck while ours still waits for its bar is no evidence. The busy marks are kept up all along. */
    int judging = (uint32_t)(now_ms - c->call_ms) >= c->judge_ms;
    /* review M2: not for a pad call. Another deck's pad call lands on its own cue, never on our change, and a pad call
       that changed nothing is a miss (below), never a failure */
    for (int o = 0; o < PJ_DECKS && !c->hot; o++) {
        if (o == d) continue;
        int other_playing = playing[o] != 0;
        int busy = c->other_busy[o] || RQ_ST(atomic_load(&g_rq[o])) != RQ_IDLE || atomic_load(&g_seq[o]) != c->other_seq[o];
        c->other_busy[o] = busy;
        if (busy || content_id[o] != c->other_cid[o]) continue;
        int known = isfinite(c->other_rate[o]) && c->other_rate[o] > 0.0;
        double adv = (known ? c->other_rate[o] : 1.0) * elapsed_s;
        double moved = pos_s[o] - c->other_base[o];
        double thr;
        double extra; /* signed: what it moved beyond its normal advance */
        int judge = 1;
        if (other_playing == c->other_playing[o]) {
            double allowed = c->other_playing[o] ? adv : 0.0;
            thr = 0.5 * fabs(c->delta_s) + ((allowed > 0.0 && !known) ? 0.1 * elapsed_s + 0.02 : 0.02);
            extra = moved - allowed;
        } else if (hold) {
            /* its flag flipped within the hold: that is a PLAY / PAUSE press or the jump landing on it (the
               flag of a deck that was moved flips like this too). Either way it moved by 0 .. its normal
               advance; anything beyond is a jump. */
            thr = 0.5 * fabs(c->delta_s) + (known ? 0.02 : 0.1 * elapsed_s + 0.02);
            extra = moved > adv ? moved - adv : moved < 0.0 ? moved : 0.0;
        } else {
            thr = 0.0; /* a toggle after the hold explains any movement: the test is skipped */
            extra = 0.0;
            judge = 0;
        }
        double want = c->delta_beats * c->other_spb_s[o]; /* our jump, in that deck's seconds */
        if (judging && judge && fabs(extra) > thr && fabs(extra - want) <= 0.5 * c->other_spb_s[o] && unmoved)
            return EV_FAIL;
    }
    if ((uint32_t)(now_ms - c->stage_ms) < c->window_ms)
        return EV_NONE;
    /* the window ended without a pass */
    if (c->hot)
        return EV_MISS; /* the firmware jumps to its own cue: a landing elsewhere is no evidence of a wrong call */
    double moved = pos_s[d] - c->base;
    if (c->stage == 0 && fabs(moved - adv_s) <= tol_miss)
        return EV_MISS; /* the jump did not happen: no correction */
    if (c->playing || c->stage != 0)
        return EV_FAIL;
    double rem = -err / c->spb_s; /* grid beats still to move, signed */
    if (fabs(rem) >= 0.5)
        return EV_FAIL;
    long num = lround(fabs(rem) * FRAC_DEN);
    if (num <= 0) {
        drop(d, DJ_EV_PASS);
        return EV_PASS;
    }
    uintptr_t f = atomic_load(&g_facade[d]);
    if (atomic_load(&g_failed) || !g_call || !facade_ok(f)) {
        drop(d, DJ_EV_DROP);
        return EV_NONE;
    }
    g_call((void *)f, jump_beat((unsigned)num, FRAC_DEN), rem > 0 ? JUMP_FWD : JUMP_REV, 0);
    note_call(d, now_ms);
    c->stage = 1;
    c->stage_ms = now_ms;
    c->window_ms = CHECK_MS;
    c->hold_ms = now_ms;
    c->hold_playing = playing[d] != 0;
    return EV_NONE;
}

#ifdef PC_TEST
void (*dj_test_before_claim)(int deck);
#endif
/* The worker's claim on deck d's request number seq0, the one it looked at: (QUEUED, seq0) -> (FIRING, seq0). 0 =
 * lost: dj_cancel got it first (and maybe another request is queued by now: it is left alone). Only the winner reads
 * the body g_req. A claimed request is always ended (dropped or called); it is never put back. */
static int claim(int d, uint32_t seq0)
{
#ifdef PC_TEST
    if (dj_test_before_claim) dj_test_before_claim(d);
#endif
    uint64_t expect = RQV(seq0, RQ_QUEUED);
    return atomic_compare_exchange_strong(&g_rq[d], &expect, RQV(seq0, RQ_FIRING));
}

/* Ends the queued request seq0 that the worker decided not to call, unless it was withdrawn meanwhile. */
static void drop_queued(int d, uint32_t seq0, int ev)
{
    if (claim(d, seq0))
        drop(d, ev);
}

/* Claims the queued request seq0, runs it, and counts a failed call. Returns 1 for a failure. */
static int fire(int d, uint32_t seq0, const double pos_s[PJ_DECKS], const double bpm[PJ_DECKS],
                const int playing[PJ_DECKS], const uint32_t content_id[PJ_DECKS], uint32_t now_ms)
{
    if (!claim(d, seq0))
        return 0;
    return execute(d, pos_s, bpm, playing, content_id, now_ms);
}

int dj_work(const double pos_s[PJ_DECKS], const double bpm[PJ_DECKS], const int playing[PJ_DECKS],
            const uint32_t content_id[PJ_DECKS], uint32_t now_ms, int ev[PJ_DECKS])
{
    int failed = 0, missed = 0;
    double jmp[PJ_DECKS]; /* each deck's jump since the last pass, track s (0: none) */
    for (int d = 0; d < PJ_DECKS; d++) {
        g_ev[d] = DJ_EV_NONE;
        g_evseq[d] = 0;
        jmp[d] = mv_w_look(&g_mv[d], pos_s[d], now_ms);
    }
    for (int d = 0; d < PJ_DECKS; d++) {
        uint64_t v = atomic_load(&g_rq[d]); /* acquire: pairs with the release of QUEUED */
        int st = RQ_ST(v);
        uint32_t seq0 = RQ_SEQ(v);
        if (g_cid_valid[d] && g_cid[d] != content_id[d] &&
            (st == RQ_QUEUED || st == RQ_CHECKING)) {
            if (st == RQ_QUEUED) {
                drop_queued(d, seq0, DJ_EV_DROP); /* a track load or eject: the position moved for another reason */
            } else {
                drop(d, DJ_EV_DROP);
            }
            v = atomic_load(&g_rq[d]);
            st = RQ_ST(v);
            seq0 = RQ_SEQ(v);
        }
        g_cid[d] = content_id[d];
        g_cid_valid[d] = 1;

        if (st == RQ_QUEUED) {
            int bad;
            if (atomic_load(&g_failed)) {
                drop_queued(d, seq0, DJ_EV_DROP);
                bad = 0;
            } else if (!atomic_load(&g_win_timed[d])) {
                bad = fire(d, seq0, pos_s, bpm, playing, content_id, now_ms);
            } else {
                /* A timed request waits for its window in this deck's track seconds. The playing flag is not
                   trusted for PLAYFLAG_HOLD_MS after a call of this deck (D20). */
                int hold = g_has_call[d] && (uint32_t)(now_ms - g_call_ms[d]) < PLAYFLAG_HOLD_MS;
                bad = 0;
                double at_s = bitsd(atomic_load(&g_win_at[d])), last_s = bitsd(atomic_load(&g_win_last[d]));
                double dev = bitsd(atomic_load(&g_win_dev[d]));
                /* 1.0.2 (review F1): a jump of more than PA_DEV_BEATS beats (a hot cue, a memory cue, a BEAT JUMP) ends
                   the request at once, as the UI's deviation rule would at its next tick: the deck plays on from the
                   cue a block later, and a call then would move it away from where the DJ just put it */
                if (!isfinite(pos_s[d]) || (!playing[d] && !hold) || fabs(jmp[d]) > dev)
                    drop_queued(d, seq0, DJ_EV_DROP);
                else if (pos_s[d] > last_s)
                    drop_queued(d, seq0, DJ_EV_LATE);
                else if (pos_s[d] >= at_s && mv_w_moving(&g_mv[d], now_ms)) /* F1: a standing deck inside the window never fires */
                    bad = fire(d, seq0, pos_s, bpm, playing, content_id, now_ms);
            }
            if (bad) {
                atomic_store(&g_failed, 1);
                failed = 1;
            }
        } else if (st == RQ_CHECKING) {
            int hot = g_ck[d].hot; /* read first: a verdict clears the check */
            int e = evaluate(d, pos_s, playing, content_id, now_ms);
            /* review C1: a pad call's verdict neither counts toward DJ_MISS_LIMIT nor clears the count. The firmware
               lands on its own cue: a landing elsewhere says nothing about the beat-jump path the limit guards */
            if (e == EV_PASS) {
                if (!hot) atomic_store(&g_miss, 0);
            } else if (e == EV_MISS && hot) {
                drop(d, DJ_EV_MISS);
                missed = 1;
            } else if (e == EV_MISS) {
                drop(d, DJ_EV_MISS);
                if (atomic_fetch_add(&g_miss, 1) + 1 >= DJ_MISS_LIMIT) {
                    atomic_store(&g_failed, 1);
                    failed = 1;
                } else {
                    missed = 1;
                }
            } else if (e == EV_FAIL) {
                atomic_store(&g_failed, 1);
                failed = 1;
                drop(d, DJ_EV_FAIL);
            }
        }
    }
    if (failed) { /* jumping is off for every deck: nothing more to check or send */
        for (int d = 0; d < PJ_DECKS; d++) {
            uint64_t v = atomic_load(&g_rq[d]);
            int st = RQ_ST(v);
            if (st == RQ_QUEUED)
                drop_queued(d, RQ_SEQ(v), DJ_EV_DROP);
            else if (st == RQ_CHECKING)
                drop(d, DJ_EV_DROP);
        }
    }
    if (ev)
        for (int d = 0; d < PJ_DECKS; d++)
            ev[d] = g_ev[d];
    return failed ? 1 : missed ? 2 : 0;
}
