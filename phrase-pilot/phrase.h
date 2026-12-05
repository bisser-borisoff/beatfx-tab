/* SPDX-License-Identifier: GPL-3.0-only
 *
 * phrase: pure phrase math. Phrase colours and families, phrases, the playhead's
 * fractional beat and the beats to the next phrase.
 */
#ifndef PHRASE_PHRASE_H
#define PHRASE_PHRASE_H

#include <stdint.h>

#include "anlz.h"

#define PHRASE_BAD_RGB 0xFFFFFFFFu

/* FAM_CHORUS is the high mood's chorus (named Drop); FAM_SONG_CHORUS the mid and low moods' (named Chorus, as rekordbox) */
enum { FAM_INTRO, FAM_UP, FAM_DOWN, FAM_CHORUS, FAM_OUTRO, FAM_VERSE, FAM_BRIDGE, FAM_SONG_CHORUS };

/* The colour of one phrase (design 4.5), 0xRRGGBB; PHRASE_BAD_RGB for a kind that does not
 * exist in the mood (mood 1 high, 2 mid, 3 low). */
uint32_t phrase_rgb(int mood, const pssi_entry *e);

/* The family of a kind (FAM_*), -1 for a kind that does not exist in the mood. */
int phrase_family(int mood, int kind);

/* One phrase (one PSSI entry): its first beat and its colour. The name "run" is from 0.1.0, when
 * neighbours of one family were merged. */
typedef struct {
    int start;
    uint32_t rgb;
    int fam; /* FAM_* */
} phrase_run;

/* The name of a family: Intro Build Break Drop Outro Verse Bridge Chorus; "" for anything else. */
const char *phrase_name(int fam);

/* The n PSSI entries as phrases, one run per entry (no family merge). Returns n, or -1 on any
 * invalid kind or when n > cap. */
int phrase_runs(int mood, const pssi_entry *e, int n, phrase_run *out, int cap);

/* The 1-based fractional beat of pos_ms on the grid ms[0..n-1] (n >= 2), extrapolated with the
 * first interval before the first beat and with the last interval after the last. */
double beat_pos(const uint32_t *ms, int n, double pos_ms);

/* p rounded to the nearest whole beat when it is within SNAP_BEATS of it. */
double beat_snap(double p);

#define PHRASE_END_RGB 0x505050 /* the colour of "the track's end" as a target (0xRRGGBB) */

/* Beats from p to the start of the first run after p: f = S - p. After the last run
 * S = end_beat + 1, *is_end = 1 and *rgb = PHRASE_END_RGB. Otherwise *rgb is the target run's colour. */
double beats_to_target(const phrase_run *r, int nr, int end_beat, double p, uint32_t *rgb,
                       int *is_end);

/* Beats from the start of the run that contains p (the last run with start <= p) to p;
 * INFINITY when nr == 0 or p is before the first run's start (or p is not a number). */
double beats_since_start(const phrase_run *r, int nr, double p);

/* The phrases around a position. */
typedef struct {
    int cur, next;                /* run indexes; cur -1 before the first run, next -1 after the last */
    double cur_start, next_start; /* beats; next_start is end_beat when next is -1; cur_start is 1.0
                                     when cur is -1 */
    double prev_start;            /* start of the run before cur; equals cur_start when there is none */
    int in_range;                 /* 0 when p is at/after end_beat (or not a number); before beat 1 is in range */
} phrase_view;

/* The current (last run with start <= p), next and previous phrase at the 1-based beat p. */
void phrase_at(const phrase_run *r, int nr, int end_beat, double p, phrase_view *v);

/* The beat's number in its bar (1..4) of the beat that contains p; 0 when unknown (p outside
 * bar[0..nbeats-1] or a stored number outside 1..4). */
int beat_in_bar(const uint8_t *bar, int nbeats, double p);

#define COUNT_MAX_BEATS 10000

/* ceil(f), at least 1; 0 (show no number) when f is not finite or above COUNT_MAX_BEATS. */
int count_beats(double f);

#endif
