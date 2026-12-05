/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for phrase.c: colours, runs, beat position, counting. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "phrase.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)


static uint32_t rgb1(int mood, int kind, int k1, int k2, int k3)
{
    pssi_entry e = { 1, (uint8_t)kind, (uint8_t)k1, (uint8_t)k2, (uint8_t)k3 };
    return phrase_rgb(mood, &e);
}

static void test_colours(void)
{
    CHECK(rgb1(1, 1, 1, 0, 0) == 0xC80000); CHECK(rgb1(1, 1, 0, 0, 0) == 0xC83200);
    CHECK(rgb1(1, 2, 0, 0, 0) == 0x8C32FF); CHECK(rgb1(1, 2, 0, 0, 1) == 0x6932FF);
    CHECK(rgb1(1, 2, 0, 1, 0) == 0x5A32FF); CHECK(rgb1(1, 2, 0, 1, 1) == 0x5A32FF);
    CHECK(rgb1(1, 3, 0, 0, 0) == 0x9B732D);
    CHECK(rgb1(1, 5, 1, 0, 0) == 0x0FAA00); CHECK(rgb1(1, 5, 0, 0, 0) == 0x00AA7D);
    CHECK(rgb1(1, 6, 1, 0, 0) == 0x5087C3); CHECK(rgb1(1, 6, 0, 0, 0) == 0x5F87AF);
    CHECK(rgb1(1, 4, 0, 0, 0) == PHRASE_BAD_RGB); CHECK(rgb1(1, 7, 0, 0, 0) == PHRASE_BAD_RGB);
    CHECK(rgb1(1, 0, 0, 0, 0) == PHRASE_BAD_RGB);
    CHECK(rgb1(2, 1, 0, 0, 0) == 0xE14646);
    static const uint32_t verse[6] = { 0x506EFF, 0x5055FF, 0x6450FF, 0x7850FF, 0x8C50FF, 0xA050FF };
    for (int k = 2; k <= 7; k++) CHECK(rgb1(2, k, 0, 0, 0) == verse[k - 2]);
    CHECK(rgb1(2, 8, 0, 0, 0) == 0xE1D741); CHECK(rgb1(2, 9, 0, 0, 0) == 0x78C37D);
    CHECK(rgb1(2, 10, 0, 0, 0) == 0x738296); CHECK(rgb1(2, 11, 0, 0, 0) == PHRASE_BAD_RGB);
    CHECK(rgb1(3, 1, 0, 0, 0) == 0xFFAAB4);
    for (int k = 2; k <= 4; k++) CHECK(rgb1(3, k, 0, 0, 0) == 0xA5A0FF);
    for (int k = 5; k <= 7; k++) CHECK(rgb1(3, k, 0, 0, 0) == 0xBEA0FF);
    CHECK(rgb1(3, 8, 0, 0, 0) == 0xFFFAA5); CHECK(rgb1(3, 9, 0, 0, 0) == 0xB9E1B9);
    CHECK(rgb1(3, 10, 0, 0, 0) == 0x91A0B4); CHECK(rgb1(3, 0, 0, 0, 0) == PHRASE_BAD_RGB);
    CHECK(rgb1(0, 1, 0, 0, 0) == PHRASE_BAD_RGB); CHECK(rgb1(4, 1, 0, 0, 0) == PHRASE_BAD_RGB);
    CHECK(phrase_family(1, 5) == FAM_CHORUS && phrase_family(1, 4) == -1);
    CHECK(phrase_family(3, 2) == FAM_VERSE && phrase_family(3, 6) == FAM_VERSE);
    /* 1.1.0: the mid and low moods' chorus keeps rekordbox's name (open format, rap); only the high mood's is a Drop */
    CHECK(phrase_family(2, 9) == FAM_SONG_CHORUS && phrase_family(3, 9) == FAM_SONG_CHORUS);
}

static const pssi_entry GIVEMETHAT[17] = {
    { 1, 1, 0, 0, 0 },   { 65, 5, 1, 0, 0 },  { 97, 5, 1, 0, 0 },  { 129, 3, 0, 0, 0 },
    { 161, 2, 0, 0, 0 }, { 193, 5, 1, 0, 0 }, { 225, 5, 1, 0, 0 }, { 257, 2, 0, 0, 0 },
    { 321, 5, 1, 0, 0 }, { 353, 3, 0, 0, 0 }, { 385, 2, 0, 1, 0 }, { 417, 5, 1, 0, 0 },
    { 449, 5, 1, 0, 0 }, { 481, 5, 1, 0, 0 }, { 513, 5, 1, 0, 0 }, { 545, 3, 0, 0, 0 },
    { 609, 6, 0, 0, 0 },
};

static void test_runs_givemethat(void)
{
    /* 0.3.0: a phrase is one PSSI entry, no family merge */
    phrase_run r[64];
    int nr = phrase_runs(1, GIVEMETHAT, 17, r, 64);
    CHECK(nr == 17);
    for (int i = 0; i < 17 && i < nr; i++) {
        CHECK(r[i].start == GIVEMETHAT[i].beat);
        CHECK(r[i].rgb == phrase_rgb(1, &GIVEMETHAT[i]));
    }
    CHECK(phrase_runs(1, GIVEMETHAT, 17, r, 16) == -1); /* does not fit */
    CHECK(phrase_runs(1, GIVEMETHAT, 17, r, 17) == 17);
    pssi_entry bad[2] = { { 1, 1, 0, 0, 0 }, { 33, 4, 0, 0, 0 } };
    CHECK(phrase_runs(1, bad, 2, r, 64) == -1);
}

static void test_runs_digital_animal(void)
{
    static const pssi_entry e[15] = {
        { 1, 1, 1, 0, 0 },   { 65, 5, 1, 0, 0 },  { 97, 5, 1, 0, 0 },  { 129, 2, 0, 0, 0 },
        { 161, 5, 1, 0, 0 }, { 193, 5, 1, 0, 0 }, { 225, 2, 0, 0, 0 }, { 257, 5, 1, 0, 0 },
        { 321, 2, 0, 0, 1 }, { 385, 2, 0, 1, 0 }, { 417, 5, 1, 0, 0 }, { 449, 5, 1, 0, 0 },
        { 481, 5, 1, 0, 0 }, { 577, 5, 1, 0, 0 }, { 609, 6, 1, 0, 0 },
    };
    phrase_run r[64];
    int nr = phrase_runs(1, e, 15, r, 64);
    CHECK(nr == 15);
    for (int i = 0; i < 15 && i < nr; i++) CHECK(r[i].start == e[i].beat);
    CHECK(nr == 15 && r[8].rgb == 0x6932FF && r[9].rgb == 0x5A32FF);
}

/* Givemethat's grid: 633 beats, ms[0] = 51, then +469 ms each. */
static uint32_t g_ms[633];
static void init_grid(void)
{
    for (int i = 0; i < 633; i++) g_ms[i] = 51u + 469u * (uint32_t)i;
}


static void test_target_counts(void)
{
    phrase_run r[64];
    uint32_t rgb = 0;
    int is_end = 9;
    init_grid();
    int nr = phrase_runs(1, GIVEMETHAT, 17, r, 64);
    CHECK(nr == 17);

    double p = beat_snap(beat_pos(g_ms, 633, 0.0));
    CHECK(p == 1.0);
    double f = beats_to_target(r, nr, 632, p, &rgb, &is_end);
    CHECK(count_beats(f) == 64 && !is_end && rgb == 0x0FAA00);

    f = beats_to_target(r, nr, 632, 417.0, &rgb, &is_end);
    CHECK(count_beats(f) == 32 && !is_end && rgb == 0x0FAA00); /* Chorus 1 -> Chorus 2 is a target now */
    CHECK(1);

    f = beats_to_target(r, nr, 632, 543.0, &rgb, &is_end);
    CHECK(count_beats(f) == 2);

    f = beats_to_target(r, nr, 632, 609.5, &rgb, &is_end);
    CHECK(count_beats(f) == 24 && is_end == 1 && rgb == 0x505050);

    CHECK(count_beats(0.2) == 1 && count_beats(-3.0) == 1 && count_beats(2.0) == 2);
}

static void test_target_digital_animal(void)
{
    static const pssi_entry e[3] = { { 1, 1, 1, 0, 0 }, { 65, 5, 1, 0, 0 }, { 97, 5, 1, 0, 0 } };
    phrase_run r[8];
    uint32_t rgb;
    int is_end;
    int nr = phrase_runs(1, e, 3, r, 8);
    double f = beats_to_target(r, nr, 200, 52.0, &rgb, &is_end);
    CHECK(count_beats(f) == 13);
}

static void test_beat_pos_past_grid(void)
{
    init_grid();
    double p = beat_pos(g_ms, 633, g_ms[632] + 10000.0);
    CHECK(p > 633.0 + 21.3 && p < 633.0 + 21.4); /* 10000 / 469 */
    CHECK(beat_pos(g_ms, 633, g_ms[0]) == 1.0);
    CHECK(beat_pos(g_ms, 633, g_ms[100] + 234.5) > 101.49 && beat_pos(g_ms, 633, g_ms[100] + 234.5) < 101.51);
    CHECK(beat_pos(g_ms, 633, 0.0) < 1.0);
    CHECK(beat_pos(g_ms, 633, g_ms[632]) == 633.0);
    uint32_t two[2] = { 100, 600 };
    CHECK(beat_pos(two, 2, 100.0) == 1.0);
    CHECK(beat_pos(two, 2, 350.0) == 1.5);
    CHECK(beat_pos(two, 2, 600.0) == 2.0);
    CHECK(beat_pos(two, 2, 1600.0) == 4.0);
    CHECK(beat_pos(two, 2, 0.0) == 0.8);
    CHECK(beat_snap(1.1) == 1.0 && beat_snap(1.2) == 1.2 && beat_snap(0.89) == 1.0);
}

/* a hostile f (a grid gone wrong) gives no number at all, never an out-of-range int */
static void test_count_hostile(void)
{
    CHECK(count_beats(1e9) == 0);
    CHECK(count_beats(10001.0) == 0);
    CHECK(count_beats(10000.0) == 10000);
    CHECK(count_beats(NAN) == 0 && count_beats(INFINITY) == 0 && count_beats(-INFINITY) == 0);
    CHECK(count_beats(-1e15) == 1); /* F10: no int overflow far below 0 */
    CHECK(count_beats(1e300) == 0);
}


static void test_beats_since_start(void)
{
    const phrase_run r[3] = { { 1, 0x111111, FAM_INTRO }, { 33, 0x222222, FAM_UP }, { 65, 0x333333, FAM_CHORUS } };
    CHECK(beats_since_start(r, 3, 10.5) == 9.5);          /* inside the first run */
    CHECK(beats_since_start(r, 3, 40.0) == 7.0);          /* inside the second */
    CHECK(beats_since_start(r, 3, 33.0) == 0.0);          /* exactly on a start: the new run */
    CHECK(beats_since_start(r, 3, 32.9) == 32.9 - 1.0);   /* just before it: the old run */
    CHECK(beats_since_start(r, 3, 1.0) == 0.0);           /* exactly on the first start */
    CHECK(isinf(beats_since_start(r, 3, 0.9)));           /* before the first run */
    CHECK(beats_since_start(r, 3, 65.25) == 0.25);        /* just after the last start */
    CHECK(beats_since_start(r, 3, 500.0) == 435.0);       /* after the last run: since the last start */
    CHECK(isinf(beats_since_start(r, 0, 10.0)));          /* no runs */
    CHECK(isinf(beats_since_start(NULL, 0, 10.0)));
    CHECK(isinf(beats_since_start(r, 3, NAN)));           /* hostile p: never a number */
    CHECK(beats_since_start(r, 1, 7.0) == 6.0);           /* one run */
}

static void test_phrase_name(void)
{
    CHECK(strcmp(phrase_name(FAM_UP), "Build") == 0);
    CHECK(strcmp(phrase_name(FAM_DOWN), "Break") == 0);
    CHECK(strcmp(phrase_name(FAM_CHORUS), "Drop") == 0);
    CHECK(strcmp(phrase_name(FAM_INTRO), "Intro") == 0);
    CHECK(strcmp(phrase_name(FAM_OUTRO), "Outro") == 0);
    CHECK(strcmp(phrase_name(FAM_VERSE), "Verse") == 0);
    CHECK(strcmp(phrase_name(FAM_BRIDGE), "Bridge") == 0);
    CHECK(strcmp(phrase_name(FAM_SONG_CHORUS), "Chorus") == 0);
    CHECK(strcmp(phrase_name(99), "") == 0);
    CHECK(strcmp(phrase_name(-1), "") == 0);
}

static void test_runs_fam(void)
{
    phrase_run r[64];
    int nr = phrase_runs(1, GIVEMETHAT, 17, r, 64);
    CHECK(nr == 17);
    CHECK(r[0].fam == FAM_INTRO && r[1].fam == FAM_CHORUS && r[3].fam == FAM_DOWN &&
          r[4].fam == FAM_UP && r[16].fam == FAM_OUTRO);
    for (int i = 0; i < nr; i++) CHECK(r[i].fam == phrase_family(1, GIVEMETHAT[i].kind));
}

static void test_phrase_at(void)
{
    const phrase_run r[3] = { { 1, 0x111111, FAM_INTRO }, { 33, 0x222222, FAM_UP },
                              { 65, 0x333333, FAM_CHORUS } };
    phrase_view v;
    phrase_at(r, 3, 97, 40.3, &v);
    CHECK(v.cur == 1 && v.next == 2 && v.cur_start == 33 && v.next_start == 65 &&
          v.prev_start == 1 && v.in_range == 1);
    phrase_at(r, 3, 97, 70.0, &v);
    CHECK(v.cur == 2 && v.next == -1 && v.next_start == 97 && v.cur_start == 65 &&
          v.prev_start == 33 && v.in_range == 1);
    phrase_at(r, 3, 97, 5.0, &v);
    CHECK(v.cur == 0 && v.next == 1 && v.prev_start == 1 && v.cur_start == 1);
    phrase_at(r, 3, 97, 33.0, &v); /* exactly on a start: the new phrase */
    CHECK(v.cur == 1 && v.next == 2);
    phrase_at(r, 3, 97, 0.5, &v); /* 1.0.1: before beat 1 is in range, before the first phrase */
    CHECK(v.in_range == 1 && v.cur == -1 && v.next == 0 && v.next_start == 1);
    phrase_at(r, 3, 97, 97.0, &v);
    CHECK(v.in_range == 0);
    phrase_at(r, 3, 97, 96.9, &v);
    CHECK(v.in_range == 1);
    const phrase_run late[1] = { { 9, 0x111111, FAM_INTRO } };
    phrase_at(late, 1, 97, 4.0, &v);
    CHECK(v.cur == -1 && v.next == 0 && v.next_start == 9 && v.in_range == 1);
    phrase_at(r, 0, 97, 4.0, &v);
    CHECK(v.cur == -1 && v.next == -1 && v.next_start == 97);
    phrase_at(r, 3, 97, NAN, &v);
    CHECK(v.in_range == 0);
}

static void test_beat_in_bar(void)
{
    const uint8_t bar[5] = { 1, 2, 3, 4, 1 };
    CHECK(beat_in_bar(bar, 5, 1.0) == 1);
    CHECK(beat_in_bar(bar, 5, 3.9) == 3);
    CHECK(beat_in_bar(bar, 5, 5.2) == 1);
    CHECK(beat_in_bar(bar, 5, 6.5) == 0);
    CHECK(beat_in_bar(bar, 5, 0.9) == 0);
    CHECK(beat_in_bar(bar, 5, NAN) == 0);
    CHECK(beat_in_bar(NULL, 0, 2.0) == 0);
    const uint8_t odd[2] = { 0, 9 };
    CHECK(beat_in_bar(odd, 2, 1.5) == 0 && beat_in_bar(odd, 2, 2.5) == 0);
}

int main(void)
{
    test_colours();
    test_runs_givemethat();
    test_runs_digital_animal();
    test_target_counts();
    test_target_digital_animal();
    test_beat_pos_past_grid();
    test_count_hostile();
    test_beats_since_start();
    test_phrase_name();
    test_runs_fam();
    test_phrase_at();
    test_beat_in_bar();
    if (fails) {
        fprintf(stderr, "test_phrase: %d check(s) failed\n", fails);
        return 1;
    }
    puts("test_phrase: ok");
    return 0;
}
