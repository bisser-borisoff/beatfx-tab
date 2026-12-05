/* SPDX-License-Identifier: GPL-3.0-only
 *
 * deckstart: see deckstart.h.
 *
 * Per deck, a request slot moves through an atomic state, the design of deckjump.c:
 *   IDLE -> WRITING (UI thread, CAS) -> QUEUED (UI thread, release) -> FIRING (worker, CAS) -> CHECKING (worker, after
 *   the call) -> IDLE (worker). The UI thread's ds_cancel is a CAS QUEUED -> IDLE: of it and the worker's FIRING CAS
 *   exactly one wins. The state and the request number are ONE atomic, (seq << 8) | state, and every transition is a CAS
 *   on the whole value: a worker that looked at request 5 can only claim request 5. The request body is written in
 *   WRITING and read only by the worker that won the claim; the numbers the worker needs to decide when to call are
 *   published as atomics with the QUEUED store (no seqlock: a value read for a request that was withdrawn meanwhile is
 *   harmless, the claim then fails). The check data is touched by the worker alone.
 */
#include "deckstart.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "motion.h"
#include "deckjump.h" /* dj_last_call: another deck's playing flag flips for a while after a beat jump */
#include "hotcue.h"
#include "tunables.h"

#define MOVE_EPS_S 0.0002 /* the deck has moved when its position differs from the one at the call by more than this */

enum { RQ_IDLE = 0, RQ_WRITING, RQ_QUEUED, RQ_FIRING, RQ_CHECKING };

typedef struct {
    uint32_t seq;                /* the request this check belongs to */
    uint32_t call_ms;            /* when the call was made */
    double base;                 /* this deck's pos_s just before the call */
    unsigned other_seq[PJ_DECKS];/* each other deck's request number when our call was made */
    int other_busy[PJ_DECKS];    /* that deck had a request in flight at some time since our call (sticky) */
    int other_playing[PJ_DECKS];
    uint32_t other_cid[PJ_DECKS];
    int hot;                     /* a pad start: judged by a forward move from where it landed, its sample in the pad's ring */
    double from;
    int landed;                  /* review I2: the first position after the call that differed from base (the firmware's cue) */
    double land;
} check_t;

static ds_call_fn g_call;
static atomic_uintptr_t g_facade[PJ_DECKS];
static atomic_int g_failed;

static atomic_uint_least64_t g_rq[PJ_DECKS];
#define RQV(seq, st) (((uint64_t)(uint32_t)(seq) << 8) | (uint64_t)(st))
#define RQ_ST(v)     ((int)((v) & 0xffu))
#define RQ_SEQ(v)    ((uint32_t)((v) >> 8))

/* what the worker needs to know about a queued request before it claims it (the bits of the doubles) */
static atomic_int g_pub_ref[PJ_DECKS];
static atomic_uint_least64_t g_pub_ref_at[PJ_DECKS], g_pub_ref_spb[PJ_DECKS], g_pub_tgt_at[PJ_DECKS], g_pub_tgt_spb[PJ_DECKS];
static atomic_int g_pub_hot[PJ_DECKS];
static atomic_uint_least64_t g_pub_from[PJ_DECKS];
static uint64_t dbits(double x) { uint64_t u; memcpy(&u, &x, sizeof u); return u; }
static double bitsd(uint64_t u) { double x; memcpy(&x, &u, sizeof x); return x; }

static ds_req g_req[PJ_DECKS];            /* written in WRITING, read by the claim winner */
static atomic_uint g_seq[PJ_DECKS];       /* the last request number given (UI thread writes) */
static atomic_uint g_fired[PJ_DECKS];     /* the last request number whose call was started (worker writes) */
static atomic_uint g_call_pub[PJ_DECKS];  /* when this deck last got a call, published to the UI thread (D20) */
static atomic_int g_has_pub[PJ_DECKS];

static check_t g_ck[PJ_DECKS];            /* worker only */
static uint32_t g_cid[PJ_DECKS];          /* worker only: last content id seen */
static int g_cid_valid[PJ_DECKS];
static mv_w g_mv[PJ_DECKS];              /* worker only: whether each deck's position is moving (F1) */
static int g_ev[PJ_DECKS];                /* worker only: the verdicts of this ds_work call */
static uint32_t g_evseq[PJ_DECKS];

/* the measured call-to-first-move times: a ring written by the worker, read by any thread; one for PLAY, one for the pad */
typedef struct {
    atomic_uint_least64_t v[START_LAT_N];
    atomic_uint n;                        /* samples written so far */
    atomic_uint_least64_t last;           /* the bits of the last sample */
    atomic_int has;
} lat_ring;
static lat_ring g_lat, g_hlat;

#ifdef PC_TEST
void (*ds_test_before_claim)(int deck);
void (*ds_test_after_claim)(int deck);
#endif

void ds_init(ds_call_fn call)
{
    g_call = call;
    for (int d = 0; d < PJ_DECKS; d++) {
        atomic_store(&g_facade[d], 0);
        atomic_store(&g_rq[d], RQV(0, RQ_IDLE));
        atomic_store(&g_pub_ref[d], 0);
        atomic_store(&g_pub_ref_at[d], 0);
        atomic_store(&g_pub_ref_spb[d], 0);
        atomic_store(&g_pub_tgt_at[d], 0);
        atomic_store(&g_pub_tgt_spb[d], 0);
        atomic_store(&g_pub_hot[d], 0);
        atomic_store(&g_pub_from[d], 0);
        g_req[d] = (ds_req){ 0 };
        atomic_store(&g_seq[d], 0);
        atomic_store(&g_fired[d], 0);
        atomic_store(&g_call_pub[d], 0);
        atomic_store(&g_has_pub[d], 0);
        g_ck[d] = (check_t){ 0 };
        g_cid[d] = 0;
        g_cid_valid[d] = 0;
        g_mv[d] = (mv_w){ 0 };
        g_ev[d] = DS_EV_NONE;
        g_evseq[d] = 0;
    }
    atomic_store(&g_failed, 0);
    lat_ring *rings[2] = { &g_lat, &g_hlat };
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < START_LAT_N; i++) atomic_store(&rings[k]->v[i], 0);
        atomic_store(&rings[k]->n, 0);
        atomic_store(&rings[k]->last, 0);
        atomic_store(&rings[k]->has, 0);
    }
}

void ds_captured(int deck, void *facade)
{
    if (deck < 0 || deck >= PJ_DECKS) return;
    atomic_store(&g_facade[deck], (uintptr_t)facade);
}

/* A facade is valid when it is non-NULL and its first machine word is the play/pause vtable. */
static int facade_ok(uintptr_t f)
{
    if (!f) return 0;
    return *(const volatile uintptr_t *)f == (uintptr_t)FW_PLAYPAUSE_VT;
}

int ds_state(int deck)
{
    if (atomic_load(&g_failed)) return DS_OFF_FAILED;
    if (deck < 0 || deck >= PJ_DECKS || !facade_ok(atomic_load(&g_facade[deck]))) return DS_OFF_NOT_CAPTURED;
    return DS_OFF_NONE;
}

void ds_rearm(void) { atomic_store(&g_failed, 0); }

int ds_request(int deck, const ds_req *r)
{
    if (deck < 0 || deck >= PJ_DECKS || !r || r->ref < 0 || r->ref >= PJ_DECKS || r->ref == deck) return 0;
    if (!isfinite(r->ref_at_s) || !isfinite(r->tgt_at_s) || !(r->ref_spb_s > 0.0) || !isfinite(r->ref_spb_s) ||
        !(r->tgt_spb_s > 0.0) || !isfinite(r->tgt_spb_s))
        return 0;
    if (atomic_load(&g_failed)) return 0;
    if (r->hot) { /* a pad start (design §3.11): the cue facade instead of the play/pause one */
        if (r->hot < HC_KIND_MIN || r->hot > HC_KIND_MAX || !isfinite(r->from_s) || r->from_s < 0.0 ||
            hc_state(deck) != HC_OFF_NONE)
            return 0;
    } else if (!facade_ok(atomic_load(&g_facade[deck]))) {
        return 0;
    }
    uint64_t expect = atomic_load(&g_rq[deck]);
    if (RQ_ST(expect) != RQ_IDLE) return 0;
    uint32_t seq = atomic_load(&g_seq[deck]) + 1;
    if (seq == 0) seq = 1;
    if (!atomic_compare_exchange_strong(&g_rq[deck], &expect, RQV(seq, RQ_WRITING))) return 0;
    atomic_store(&g_seq[deck], seq);
    g_req[deck] = *r;
    g_req[deck].seq = seq;
    atomic_store(&g_pub_ref[deck], r->ref);
    atomic_store(&g_pub_ref_at[deck], dbits(r->ref_at_s));
    atomic_store(&g_pub_ref_spb[deck], dbits(r->ref_spb_s));
    atomic_store(&g_pub_tgt_at[deck], dbits(r->tgt_at_s));
    atomic_store(&g_pub_tgt_spb[deck], dbits(r->tgt_spb_s));
    atomic_store(&g_pub_hot[deck], r->hot);
    atomic_store(&g_pub_from[deck], dbits(r->hot ? r->from_s : 0.0));
    atomic_store(&g_rq[deck], RQV(seq, RQ_QUEUED));
    return (int)seq;
}

int ds_cancel(int deck, uint32_t seq)
{
    if (deck < 0 || deck >= PJ_DECKS || seq == 0) return DS_CXL_GONE;
    uint64_t expect = RQV(seq, RQ_QUEUED);
    if (atomic_compare_exchange_strong(&g_rq[deck], &expect, RQV(seq, RQ_IDLE))) return DS_CXL_WITHDRAWN;
    /* expect now holds what the slot was: decided from that, never from g_fired alone (the worker stores it later) */
    uint32_t s = RQ_SEQ(expect);
    int st = RQ_ST(expect);
    if (s == seq && (st == RQ_FIRING || st == RQ_CHECKING)) return DS_CXL_CLAIMED;
    if (s == seq && st == RQ_IDLE && atomic_load(&g_fired[deck]) == seq) return DS_CXL_CLAIMED; /* the call was made, the check ended */
    return DS_CXL_GONE;
}

int ds_last_call(int deck, uint32_t *ms)
{
    if (deck < 0 || deck >= PJ_DECKS || !atomic_load(&g_has_pub[deck])) return 0;
    if (ms) *ms = atomic_load(&g_call_pub[deck]);
    return 1;
}

uint32_t ds_fired_seq(int deck) { return deck >= 0 && deck < PJ_DECKS ? atomic_load(&g_fired[deck]) : 0; }
uint32_t ds_ev_seq(int deck) { return deck >= 0 && deck < PJ_DECKS ? g_evseq[deck] : 0; }

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
static double ring_median(lat_ring *r, double prior)
{
    unsigned n = atomic_load(&r->n);
    if (n < START_LAT_MIN_N) return prior; /* F3: one or two starts are no basis to replace the prior */
    int m = n < START_LAT_N ? (int)n : START_LAT_N;
    double v[START_LAT_N];
    for (int i = 0; i < m; i++) v[i] = bitsd(atomic_load(&r->v[i]));
    qsort(v, (size_t)m, sizeof v[0], cmp_d);
    return m % 2 ? v[m / 2] : 0.5 * (v[m / 2 - 1] + v[m / 2]);
}
static double ring_last(lat_ring *r)
{
    return atomic_load(&r->n) >= START_LAT_MIN_N && atomic_load(&r->has) ? bitsd(atomic_load(&r->last)) : -1.0;
}
double ds_latency_ms(void) { return ring_median(&g_lat, START_LATENCY_MS); }
double ds_last_latency_ms(void) { return ring_last(&g_lat); }
double ds_hot_latency_ms(void) { return ring_median(&g_hlat, HC_START_LATENCY_MS); }
double ds_hot_last_latency_ms(void) { return ring_last(&g_hlat); }

/* One measured start: call to first move, in ms. Taken only when plausible ([min_ms, START_LAT_MAX_MS]); the ramp from the
 * first move to the effective start is added, as the prior (the effective start) is that. */
static void ring_add(lat_ring *r, double raw_ms, double min_ms, double ramp_ms)
{
    if (!(raw_ms >= min_ms && raw_ms <= START_LAT_MAX_MS)) return;
    double ms = raw_ms + ramp_ms;
    unsigned n = atomic_load(&r->n);
    atomic_store(&r->v[n % START_LAT_N], dbits(ms));
    atomic_store(&r->last, dbits(ms));
    atomic_store(&r->has, 1);
    atomic_store(&r->n, n + 1);
}

/* The worker's own transitions: it owns the slot in FIRING and CHECKING. */
static void set_state(int d, int st) { atomic_store(&g_rq[d], RQV(RQ_SEQ(atomic_load(&g_rq[d])), st)); }

static void note_call(int d, uint32_t now_ms)
{
    atomic_store(&g_call_pub[d], now_ms);
    atomic_store(&g_has_pub[d], 1);
}

/* Ends deck d's claimed request seq (FIRING or CHECKING) with the verdict ev. */
static void drop(int d, uint32_t seq, int ev)
{
    if (ev != DS_EV_NONE) {
        g_ev[d] = ev;
        g_evseq[d] = seq;
    }
    g_ck[d] = (check_t){ 0 };
    set_state(d, RQ_IDLE);
}

/* The worker's claim on deck d's request number seq0, the one it looked at: (QUEUED, seq0) -> (FIRING, seq0). 0 = lost:
 * ds_cancel got it first (and maybe another request is queued by now: it is left alone). Only the winner reads the body. */
static int claim(int d, uint32_t seq0)
{
#ifdef PC_TEST
    if (ds_test_before_claim) ds_test_before_claim(d);
#endif
    uint64_t expect = RQV(seq0, RQ_QUEUED);
    return atomic_compare_exchange_strong(&g_rq[d], &expect, RQV(seq0, RQ_FIRING));
}

static void drop_queued(int d, uint32_t seq0, int ev)
{
    if (claim(d, seq0)) drop(d, seq0, ev);
}

/* The claimed request of deck d: the call, then the baseline for the check. */
static void execute(int d, uint32_t seq0, const double pos_s[PJ_DECKS], const int playing[PJ_DECKS],
                    const uint32_t cid[PJ_DECKS], uint32_t now_ms)
{
    ds_req req = g_req[d];
#ifdef PC_TEST
    if (ds_test_after_claim) ds_test_after_claim(d);
#endif
    if (req.seq != seq0) {
        drop(d, seq0, DS_EV_DROP);
        return;
    }
    if (req.hot) { /* the pad call (design §3.11) */
        void *fac = hc_take(d); /* one look (review M3): the call goes through this very pointer */
        if (!fac) {
            drop(d, seq0, DS_EV_DROP);
            return;
        }
        atomic_store(&g_fired[d], seq0); /* before the call: whoever sees the call sees the number */
        if (!hc_call(fac, req.hot)) { /* cannot happen: the kind was checked at the request */
            drop(d, seq0, DS_EV_DROP);
            return;
        }
    } else {
        uintptr_t f = atomic_load(&g_facade[d]);
        if (!g_call || !facade_ok(f)) {
            drop(d, seq0, DS_EV_DROP);
            return;
        }
        atomic_store(&g_fired[d], seq0); /* before the call: whoever sees the call sees the number */
        g_call((void *)f, PLAY_ARG1, PLAY_ARG2);
    }
    note_call(d, now_ms);
    check_t *c = &g_ck[d];
    memset(c, 0, sizeof *c);
    c->seq = seq0;
    c->call_ms = now_ms;
    c->base = pos_s[d];
    c->hot = req.hot;
    c->from = req.from_s;
    for (int o = 0; o < PJ_DECKS; o++) {
        if (o == d) continue;
        c->other_seq[o] = atomic_load(&g_seq[o]);
        c->other_busy[o] = RQ_ST(atomic_load(&g_rq[o])) != RQ_IDLE;
        c->other_playing[o] = playing[o] != 0;
        c->other_cid[o] = cid[o];
    }
    set_state(d, RQ_CHECKING);
}

/* One look at a checking deck. */
static void evaluate(int d, const double pos_s[PJ_DECKS], const int playing[PJ_DECKS], const uint32_t cid[PJ_DECKS],
                     int cid_changed, uint32_t now_ms, int *wrong)
{
    check_t *c = &g_ck[d];
    uint32_t seq = c->seq;
    if (cid_changed || !isfinite(pos_s[d])) { /* a track load or eject: no basis to judge */
        drop(d, seq, DS_EV_DROP);
        return;
    }
    if (c->hot) {
        /* A pad start: the deck lands on the firmware's cue first (report H6), then moves on from it. review I2: the
         * landing is the first position that differs from base, wherever the firmware's cue lies against the mod's; only
         * a forward move from it is the start. Parked on the mod's cue itself there is no landing to see: the first
         * forward move from base is the start. */
        int moved = fabs(pos_s[d] - c->base) > MOVE_EPS_S;
        if (moved && !c->landed && fabs(c->from - c->base) > MOVE_EPS_S) {
            c->landed = 1;
            c->land = pos_s[d];
        } else if (moved) {
            double ref = c->landed ? c->land : c->base;
            double ahead = pos_s[d] - ref;
            if (ahead > MOVE_EPS_S && ahead <= HC_MOVE_MAX_S && fabs(ref - c->from) <= HC_MOVE_MAX_S) {
                ring_add(&g_hlat, (double)(uint32_t)(now_ms - c->call_ms), HC_LAT_MIN_MS, HC_START_RAMP_MS);
                drop(d, seq, DS_EV_PASS);
                return;
            }
        }
    } else if (fabs(pos_s[d] - c->base) > MOVE_EPS_S) { /* the deck moved: the start happened */
        ring_add(&g_lat, (double)(uint32_t)(now_ms - c->call_ms), START_LAT_MIN_MS, START_RAMP_MS);
        drop(d, seq, DS_EV_PASS);
        return;
    }
    /* Not moved. Another deck that went 0 -> 1 since the call started instead (the call went to the wrong object). A
     * deck with a request of its own in flight (sticky) is skipped, and one that got a beat jump lately (its playing
     * flag flips 0 to 42 ms after a paused forward jump); so is one whose track changed. */
    /* 1.0.2 (review F2): judged only from START_LAT_MAX_MS after the call on, when ours had its chance to move (another
       deck nudged a few ms after our call is no evidence); the busy marks are kept up all along */
    int judging = (uint32_t)(now_ms - c->call_ms) >= START_LAT_MAX_MS;
    /* review M1: a pad start that moved at all went to the right deck, wherever it landed */
    if (c->hot && fabs(pos_s[d] - c->base) > MOVE_EPS_S) judging = 0;
    for (int o = 0; o < PJ_DECKS; o++) {
        if (o == d) continue;
        int busy = c->other_busy[o] || RQ_ST(atomic_load(&g_rq[o])) != RQ_IDLE || atomic_load(&g_seq[o]) != c->other_seq[o];
        c->other_busy[o] = busy;
        if (busy || cid[o] != c->other_cid[o]) continue;
        uint32_t jm;
        if (dj_last_call(o, &jm) && (uint32_t)(now_ms - jm) < PLAYFLAG_HOLD_MS) continue;
        if (judging && playing[o] && !c->other_playing[o]) {
            drop(d, seq, DS_EV_WRONG);
            *wrong = 1;
            return;
        }
    }
    if ((uint32_t)(now_ms - c->call_ms) >= START_CHECK_MS) drop(d, seq, DS_EV_MISS);
}

int ds_work(const double pos_s[PJ_DECKS], const double bpm[PJ_DECKS], const int playing[PJ_DECKS],
            const uint32_t cid[PJ_DECKS], uint32_t now_ms, int ev[PJ_DECKS])
{
    int wrong = 0;
    int changed[PJ_DECKS];
    double jmp[PJ_DECKS]; /* each deck's jump since the last pass, track s (0: none) */
    for (int d = 0; d < PJ_DECKS; d++) {
        g_ev[d] = DS_EV_NONE;
        g_evseq[d] = 0;
        jmp[d] = mv_w_look(&g_mv[d], pos_s[d], now_ms);
        changed[d] = g_cid_valid[d] && g_cid[d] != cid[d];
        g_cid[d] = cid[d];
        g_cid_valid[d] = 1;
    }
    for (int d = 0; d < PJ_DECKS; d++) {
        uint64_t v = atomic_load(&g_rq[d]); /* acquire: pairs with the release of QUEUED */
        int st = RQ_ST(v);
        uint32_t seq0 = RQ_SEQ(v);
        if (st == RQ_QUEUED) {
            if (atomic_load(&g_failed)) {
                drop_queued(d, seq0, DS_EV_DROP);
                continue;
            }
            int ref = atomic_load(&g_pub_ref[d]);
            double ref_at = bitsd(atomic_load(&g_pub_ref_at[d])), ref_spb = bitsd(atomic_load(&g_pub_ref_spb[d]));
            double tgt_at = bitsd(atomic_load(&g_pub_tgt_at[d])), tgt_spb = bitsd(atomic_load(&g_pub_tgt_spb[d]));
            const int hot = atomic_load(&g_pub_hot[d]) != 0;
            const double from = hot ? bitsd(atomic_load(&g_pub_from[d])) : pos_s[d]; /* where the deck starts from */
            if (ref < 0 || ref >= PJ_DECKS || ref == d || changed[d] || changed[ref]) { /* a track load on either deck */
                drop_queued(d, seq0, DS_EV_DROP);
                continue;
            }
            double rate_ref = bpm[ref] * ref_spb / 60.0, rate_d = bpm[d] * tgt_spb / 60.0;
            if (!isfinite(pos_s[d]) || !isfinite(pos_s[ref]) || !(rate_ref > 0.0) || !isfinite(rate_ref) || !(rate_d > 0.0) ||
                !isfinite(rate_d) || !isfinite(ref_at) || !isfinite(tgt_at)) {
                drop_queued(d, seq0, DS_EV_DROP);
                continue;
            }
            /* 1.0.2 (review F1): a jump of more than PA_DEV_BEATS beats on either deck (a hot cue, a memory cue, a BEAT
               JUMP) ends the start at once, as the UI's deviation rule would at its next tick: the timing below would
               otherwise follow the new positions and could start the deck a block after the DJ moved one of them */
            if (fabs(jmp[d]) > PA_DEV_BEATS * tgt_spb || fabs(jmp[ref]) > PA_DEV_BEATS * ref_spb) {
                drop_queued(d, seq0, DS_EV_DROP);
                continue;
            }
            /* the paused deck was started by something else (its flag is 1 and its position moves: the flag alone reads 1 for
               250 ms after it stopped), or the playing one stopped */
            if ((playing[d] && mv_w_moving(&g_mv[d], now_ms)) || !playing[ref]) {
                drop_queued(d, seq0, DS_EV_DROP);
                continue;
            }
            /* the wall time from now to the change, less the deck's own lead and the start latency: the call is due at 0 */
            double x = (ref_at - pos_s[ref]) / rate_ref - (tgt_at - from) / rate_d -
                       (hot ? ds_hot_latency_ms() : ds_latency_ms()) / 1000.0;
            if (x < -(double)START_LATE_MS / 1000.0) {
                drop_queued(d, seq0, DS_EV_LATE);
            } else if (x <= 0.0 && mv_w_moving(&g_mv[ref], now_ms)) { /* F1: a reference that stands still (or just jumped) is not one to follow */
                if (claim(d, seq0)) execute(d, seq0, pos_s, playing, cid, now_ms);
            }
        } else if (st == RQ_CHECKING) {
            evaluate(d, pos_s, playing, cid, changed[d], now_ms, &wrong);
        }
    }
    if (wrong) { /* starting is off for every deck: nothing more to check or send */
        atomic_store(&g_failed, 1);
        for (int d = 0; d < PJ_DECKS; d++) {
            uint64_t v = atomic_load(&g_rq[d]);
            int st = RQ_ST(v);
            if (st == RQ_QUEUED) drop_queued(d, RQ_SEQ(v), DS_EV_DROP);
            else if (st == RQ_CHECKING) drop(d, g_ck[d].seq, DS_EV_DROP);
        }
    }
    if (ev)
        for (int d = 0; d < PJ_DECKS; d++) ev[d] = g_ev[d];
    return wrong;
}
