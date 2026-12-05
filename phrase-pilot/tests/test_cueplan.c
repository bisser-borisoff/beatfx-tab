/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for cueplan.c. The fixture is test_pending.c's track: 136 beats at 40 + 500 ms (120 BPM), runs 1/33/65/97,
 * end_beat 129, bar[i] = i % 4 + 1. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cueplan.h"
#include "tunables.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

static track_data T;
static phrase_run R[4] = { { 1, 0x111111, FAM_INTRO }, { 33, 0x222222, FAM_DOWN }, { 65, 0x333333, FAM_CHORUS },
                           { 97, 0x444444, FAM_OUTRO } };
static pa_world W;

static void setup(void)
{
    memset(&T, 0, sizeof T);
    T.end_beat = 129;
    T.nbeats = 136;
    for (int i = 0; i < T.nbeats; i++) {
        T.ms[i] = 40u + 500u * (unsigned)i;
        T.bar[i] = (uint8_t)(i % 4 + 1);
    }
}
static void deck(int i, double p, int playing)
{
    pa_deck *d = &W.d[i];
    memset(d, 0, sizeof *d);
    d->data = PD_OK;
    d->td = &T;
    d->runs = R;
    d->nruns = 4;
    d->p = p;
    d->bpm = 120.0;
    d->playing = playing;
    d->cid = 100u + (unsigned)i;
}
static void world2(double p0, int pl0, double p1, int pl1)
{
    memset(&W, 0, sizeof W);
    for (int i = 0; i < PJ_DECKS; i++) W.d[i].data = PD_EMPTY;
    deck(0, p0, pl0);
    deck(1, p1, pl1);
}

static void test_cp_pick_ref(void)
{
    world2(33.0, 0, 53.0, 1);  CHECK(cp_pick_ref(&W, 0) == 1);           /* paused, one other playing */
    world2(33.0, 0, 53.0, 0);  CHECK(cp_pick_ref(&W, 0) == -CP_NO_PLAYING);
    world2(20.0, 1, 53.0, 0);  CHECK(cp_pick_ref(&W, 0) == 0);           /* playing alone: its own ref */
    world2(20.0, 1, 53.0, 1); deck(2, 30.0, 1);                          /* two others, no master */
    CHECK(cp_pick_ref(&W, 0) == 0);                                      /* playing: falls back to itself */
    W.d[0].playing = 0;        CHECK(cp_pick_ref(&W, 0) == -CP_NO_MASTER);
    world2(20.0, 1, 53.0, 0); W.d[0].standing = 1;                       /* final review E: flag 1 but standing still */
    CHECK(cp_pick_ref(&W, 0) == -CP_NO_PLAYING);                         /* is not its own ref */
}
static void test_cp_event_phrase(void)
{
    world2(20.0, 1, 50.25, 1); cp_event e;
    CHECK(cp_event_make(&W, 1, 0.0, 0.06, &e) == CP_OK && e.kind == CE_PHRASE && e.ref_beat == 65.0 && e.count == 15);
    CHECK(fabs(e.wall_s - 7.375) < 1e-9 && fabs(e.ref_at_s - 32.04) < 1e-9 && fabs(e.ref_spb_s - 0.5) < 1e-9);
}
static void test_cp_event_min_beat_and_need(void)
{
    world2(20.0, 1, 64.2, 1); cp_event e;
    CHECK(cp_event_make(&W, 1, 65.2, 0.06, &e) == CP_OK && e.ref_beat == 97.0);  /* last beat: the next change */
    CHECK(cp_event_make(&W, 1, 0.0, 0.06, &e) == CP_OK && e.ref_beat == 65.0);
    W.d[1].p = 64.98; CHECK(cp_event_make(&W, 1, 0.0, 0.05, &e) == CP_OK && e.ref_beat == 97.0); /* 10 ms is too close */
}
static void test_cp_event_loop_turns(void)
{
    world2(20.0, 1, 62.0, 1); W.d[1].looping = 1; W.d[1].loop_start = 60.0; W.d[1].loop_len = 4.0; cp_event e;
    CHECK(cp_event_make(&W, 1, 0.0, 0.03, &e) == CP_OK && e.kind == CE_LOOP_END && e.ref_beat == 64.0 && e.turns == 0 && e.count == 2);
    W.d[1].loop_len = 2.0; W.d[1].p = 61.98;
    CHECK(cp_event_make(&W, 1, 0.0, 0.03, &e) == CP_OK && e.turns == 1 && e.count == 3 && fabs(e.wall_s - 1.01) < 1e-6);
    W.d[1].bpm = 132.0;                                /* final review E: 1.1 times the grid, a wrap is 0.909 s */
    CHECK(cp_event_make(&W, 1, 0.0, 0.03, &e) == CP_OK && e.turns == 1 && fabs(e.wall_s - 1.01 / 1.1) < 1e-6);
    W.d[1].bpm = 120.0;
    W.d[1].loop_len = 0.0; CHECK(cp_event_make(&W, 1, 0.0, 0.03, &e) == CP_REF_LOOP);
}
static void test_cp_event_last_and_nodata(void)
{
    world2(20.0, 1, 100.0, 1); cp_event e; CHECK(cp_event_make(&W, 1, 0.0, 0.03, &e) == CP_LAST);
    W.d[1].data = PD_NOANALYSIS; CHECK(cp_event_make(&W, 1, 0.0, 0.03, &e) == CP_REF_NODATA);
}
static void test_cp_cue_beat(void)
{
    CHECK(cp_cue_beat(&T, 6040.0 + 120.0) == 13.0 && cp_cue_beat(&T, 6040.0 + 260.0) == 14.0);
    CHECK(cp_cue_beat(&T, 0.0) == 1.0 && cp_cue_beat(&T, 1e9) == 136.0 && cp_cue_beat(&T, NAN) == 0.0);
}
static void test_cp_own_beat_hysteresis(void)   /* Review Focus 2 */
{
    world2(20.0, 1, 50.25, 1);
    CHECK(cp_own_beat(&W.d[0], 7.375, 0.0) == 35.0);       /* 20 + 14.75 = 34.75 */
    CHECK(cp_own_beat(&W.d[0], 7.375 * 120.0 / 121.0, 35.0) == 35.0); /* 34.63: kept */
    CHECK(cp_own_beat(&W.d[0], 7.375 * 120.0 / 126.0, 35.0) == 34.0); /* 34.05: moves */
    CHECK(cp_own_beat(&W.d[0], 7.225, 0.0) == 34.0);       /* final review E: 34.45 rounds down ... */
    CHECK(cp_own_beat(&W.d[0], 7.225, 35.0) == 35.0);      /* ... but 35 is kept (within CP_KEEP_BEATS) */
}
static void test_cp_own_beat_rate(void)          /* final review E: the deck's own tempo, not the grid's */
{
    world2(20.0, 1, 50.25, 1); W.d[0].bpm = 132.0;         /* 1.1 times the grid's 120 */
    CHECK(cp_own_beat(&W.d[0], 5.0, 0.0) == 31.0);         /* 20 + 5 s at 2.2 beats/s */
}
static void test_cp_make_ds(void)
{
    world2(13.0, 0, 53.0, 1); cp_event e; ds_req r;
    CHECK(cp_event_make(&W, 1, 0.0, 0.026, &e) == CP_OK && cp_make_ds(&W, 0, &e, 13.0, &r) == 1);
    CHECK(r.ref == 1 && fabs(r.ref_at_s - 32.04) < 1e-9 && fabs(r.tgt_at_s - 6.04) < 1e-9 && fabs(r.tgt_spb_s - 0.5) < 1e-9);
    e.ref_spb_s = 0.48; CHECK(cp_make_ds(&W, 0, &e, 13.0, &r) == 1 && r.ref_spb_s == 0.48); /* final review E: the event's */
    e.ref_spb_s = NAN; CHECK(cp_make_ds(&W, 0, &e, 13.0, &r) == 0);
}

/* final review A, C: a phrase event is followed by its beat, past its run's start and past the event itself */
static void test_cp_event_keep_phrase(void)
{
    static phrase_run RO[3] = { { 1, 0xA1A1A1, FAM_INTRO }, { 38, 0xB2B2B2, FAM_DOWN }, { 68, 0xC3C3C3, FAM_CHORUS } };
    for (int i = 0; i < T.nbeats; i++) T.bar[i] = (uint8_t)((i + 1) % 4 + 1); /* downbeats 4, 8, ... 40 */
    world2(20.0, 1, 38.5, 1); W.d[1].runs = RO; W.d[1].nruns = 3; cp_event e;
    CHECK(cp_event_make(&W, 1, 40.0, 0.0, &e) == CP_OK && e.ref_beat == 68.0);   /* looked for again: run 38 has started */
    CHECK(cp_event_keep(&W, 1, CE_PHRASE, 40.0, 0.75, &e) == CP_OK && e.kind == CE_PHRASE && e.ref_beat == 40.0);
    CHECK(fabs(e.wall_s - 0.75) < 1e-9 && e.count == 2 && fabs(e.ref_at_s - 19.54) < 1e-9 && fabs(e.ref_spb_s - 0.5) < 1e-9);
    W.d[1].p = 40.2;
    CHECK(cp_event_keep(&W, 1, CE_PHRASE, 40.0, -0.1, &e) == CP_OK && fabs(e.wall_s + 0.1) < 1e-9 && e.count == 1); /* passed on time */
    CHECK(cp_event_keep(&W, 1, CE_PHRASE, 40.0, 0.4, &e) == CP_OK);       /* due within a beat */
    CHECK(cp_event_keep(&W, 1, CE_PHRASE, 40.0, 0.6, &e) == CP_MOVED);    /* due more than a beat ahead: jumped over */
    W.d[1].looping = 1; W.d[1].loop_start = 36.0; W.d[1].loop_len = 8.0;
    CHECK(cp_event_keep(&W, 1, CE_PHRASE, 40.0, -0.1, &e) == CP_MOVED);   /* the ref went into a loop */
}
/* final review B: a loop end is followed by the wrap nearest its due time */
static void test_cp_event_keep_loop(void)
{
    world2(20.0, 1, 61.98, 1); W.d[1].looping = 1; W.d[1].loop_start = 60.0; W.d[1].loop_len = 2.0; cp_event e;
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 62.0, 1.01, &e) == CP_OK && e.kind == CE_LOOP_END && e.turns == 1 && e.count == 3);
    CHECK(fabs(e.wall_s - 1.01) < 1e-6 && fabs(e.ref_at_s - 30.54) < 1e-9);
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 62.0, 0.01, &e) == CP_OK && e.turns == 0 && e.count == 1);
    W.d[1].p = 60.04;                                                     /* wrapped 20 ms ago */
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 62.0, -0.03, &e) == CP_OK && e.turns == -1 && e.wall_s < 0.0 && e.count == 1);
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 62.0, 0.98, &e) == CP_OK && e.turns == 0 && e.count == 2);
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 64.0, 0.98, &e) == CP_MOVED);   /* the loop end changed */
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 62.0, 100.0, &e) == CP_REF_LOOP); /* more wraps than CP_LOOP_MAX_TURNS */
    W.d[1].looping = 0;
    CHECK(cp_event_keep(&W, 1, CE_LOOP_END, 62.0, 0.98, &e) == CP_MOVED);   /* it left the loop */
}

typedef void (*test_fn)(void);
int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_cp_pick_ref", test_cp_pick_ref },
        { "test_cp_event_phrase", test_cp_event_phrase },
        { "test_cp_event_min_beat_and_need", test_cp_event_min_beat_and_need },
        { "test_cp_event_loop_turns", test_cp_event_loop_turns },
        { "test_cp_event_last_and_nodata", test_cp_event_last_and_nodata },
        { "test_cp_cue_beat", test_cp_cue_beat },
        { "test_cp_own_beat_hysteresis", test_cp_own_beat_hysteresis },
        { "test_cp_own_beat_rate", test_cp_own_beat_rate },
        { "test_cp_make_ds", test_cp_make_ds },
        { "test_cp_event_keep_phrase", test_cp_event_keep_phrase },
        { "test_cp_event_keep_loop", test_cp_event_keep_loop },
    };
    const int n = (int)(sizeof tests / sizeof tests[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        int before = fails;
        setup();
        tests[i].fn();
        if (fails != before) { fprintf(stderr, "FAIL: %s\n", tests[i].name); bad++; }
    }
    printf("test_cueplan: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
