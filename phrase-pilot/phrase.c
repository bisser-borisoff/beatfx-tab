/* SPDX-License-Identifier: GPL-3.0-only
 * phrase: see phrase.h. */
#include "phrase.h"

#include <math.h>

#include "tunables.h"

int phrase_family(int mood, int kind)
{
    switch (mood) {
    case 1:
        switch (kind) {
        case 1: return FAM_INTRO;
        case 2: return FAM_UP;
        case 3: return FAM_DOWN;
        case 5: return FAM_CHORUS;
        case 6: return FAM_OUTRO;
        }
        return -1;
    case 2:
        if (kind == 1) return FAM_INTRO;
        if (kind >= 2 && kind <= 7) return FAM_VERSE;
        if (kind == 8) return FAM_BRIDGE;
        if (kind == 9) return FAM_SONG_CHORUS;
        if (kind == 10) return FAM_OUTRO;
        return -1;
    case 3:
        if (kind == 1) return FAM_INTRO;
        if (kind >= 2 && kind <= 7) return FAM_VERSE;
        if (kind == 8) return FAM_BRIDGE;
        if (kind == 9) return FAM_SONG_CHORUS;
        if (kind == 10) return FAM_OUTRO;
        return -1;
    }
    return -1;
}

uint32_t phrase_rgb(int mood, const pssi_entry *e)
{
    static const uint32_t mid_verse[6] = { 0x506EFF, 0x5055FF, 0x6450FF, 0x7850FF, 0x8C50FF, 0xA050FF };
    if (phrase_family(mood, e->kind) < 0) return PHRASE_BAD_RGB;
    int k = e->kind;
    if (mood == 1) {
        switch (k) {
        case 1: return e->k1 == 1 ? 0xC80000 : 0xC83200;
        case 2: return e->k2 != 0 ? 0x5A32FF : e->k3 != 0 ? 0x6932FF : 0x8C32FF;
        case 3: return 0x9B732D;
        case 5: return e->k1 == 1 ? 0x0FAA00 : 0x00AA7D;
        default: return e->k1 == 1 ? 0x5087C3 : 0x5F87AF; /* 6 */
        }
    }
    if (mood == 2) {
        if (k == 1) return 0xE14646;
        if (k <= 7) return mid_verse[k - 2];
        if (k == 8) return 0xE1D741;
        if (k == 9) return 0x78C37D;
        return 0x738296;
    }
    if (k == 1) return 0xFFAAB4;
    if (k <= 4) return 0xA5A0FF;
    if (k <= 7) return 0xBEA0FF;
    if (k == 8) return 0xFFFAA5;
    if (k == 9) return 0xB9E1B9;
    return 0x91A0B4;
}

int phrase_runs(int mood, const pssi_entry *e, int n, phrase_run *out, int cap)
{
    /* 0.3.0: a phrase is one PSSI entry, as the deck draws it; neighbours of one family are NOT merged */
    if (n > cap) return -1;
    for (int i = 0; i < n; i++) {
        if (phrase_family(mood, e[i].kind) < 0) return -1;
        out[i].start = e[i].beat;
        out[i].rgb = phrase_rgb(mood, &e[i]);
        out[i].fam = phrase_family(mood, e[i].kind);
    }
    return n;
}

const char *phrase_name(int fam)
{
    switch (fam) {
    case FAM_INTRO: return "Intro";
    case FAM_UP: return "Build";
    case FAM_DOWN: return "Break";
    case FAM_CHORUS: return "Drop";
    case FAM_OUTRO: return "Outro";
    case FAM_VERSE: return "Verse";
    case FAM_BRIDGE: return "Bridge";
    case FAM_SONG_CHORUS: return "Chorus";
    default: return "";
    }
}

void phrase_at(const phrase_run *r, int nr, int end_beat, double p, phrase_view *v)
{
    int cur = -1;
    v->in_range = p < (double)end_beat ? 1 : 0; /* false for NaN; 1.0.1: before beat 1 is in range (cur -1, next 0) */
    if (nr > 0 && p == p) {
        /* the last run with start <= p */
        int lo = 0, hi = nr; /* answer in [lo-1, hi-1] */
        while (lo < hi) {
            int mid = lo + (hi - lo) / 2;
            if ((double)r[mid].start <= p) lo = mid + 1; else hi = mid;
        }
        cur = lo - 1;
    }
    v->cur = cur;
    v->next = (cur + 1 < nr) ? cur + 1 : -1;
    v->cur_start = cur >= 0 ? (double)r[cur].start : 1.0;
    v->next_start = v->next >= 0 ? (double)r[v->next].start : (double)end_beat;
    v->prev_start = cur >= 1 ? (double)r[cur - 1].start : v->cur_start;
}

int beat_in_bar(const uint8_t *bar, int nbeats, double p)
{
    if (!bar || !(p >= 1.0) || p >= (double)nbeats + 1.0) return 0;
    int b = bar[(int)p - 1];
    return b >= 1 && b <= 4 ? b : 0;
}

double beat_pos(const uint32_t *ms, int n, double pos_ms)
{
    if (n < 2) return 1.0;
    if (pos_ms < (double)ms[0]) return 1.0 + (pos_ms - ms[0]) / ((double)ms[1] - ms[0]);
    if (pos_ms >= (double)ms[n - 1])
        return n + (pos_ms - ms[n - 1]) / ((double)ms[n - 1] - ms[n - 2]);
    /* the last i with ms[i] <= pos_ms, i in 0..n-2 */
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        int mid = lo + (hi - lo) / 2;
        if ((double)ms[mid] <= pos_ms) lo = mid; else hi = mid;
    }
    return (lo + 1) + (pos_ms - ms[lo]) / ((double)ms[lo + 1] - ms[lo]);
}

double beat_snap(double p)
{
    double r = floor(p + 0.5);
    return fabs(p - r) < SNAP_BEATS ? r : p;
}

double beats_to_target(const phrase_run *r, int nr, int end_beat, double p, uint32_t *rgb,
                       int *is_end)
{
    for (int i = 0; i < nr; i++)
        if ((double)r[i].start > p) {
            *rgb = r[i].rgb;
            *is_end = 0;
            return r[i].start - p;
        }
    *rgb = PHRASE_END_RGB;
    *is_end = 1;
    return (end_beat + 1) - p;
}

double beats_since_start(const phrase_run *r, int nr, double p)
{
    for (int i = nr - 1; i >= 0; i--)
        if ((double)r[i].start <= p) return p - r[i].start;
    return INFINITY; /* no run, p before the first, or p not a number */
}

int count_beats(double f)
{
    if (!isfinite(f) || f > COUNT_MAX_BEATS) return 0; /* no number: never an out-of-range int */
    if (f <= 0.0) return 1;                            /* 1.0.2 (review F10): nor far below 0 */
    int n = (int)ceil(f);
    return n < 1 ? 1 : n;
}
