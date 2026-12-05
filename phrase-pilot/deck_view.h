/* SPDX-License-Identifier: GPL-3.0-only
 *
 * deck_view: one deck as the last tick saw it (plain data, no logic). Filled by calc_deck in
 * phrase-jump.c; the Status page and the host tests read it.
 */
#ifndef PJ_DECK_VIEW_H
#define PJ_DECK_VIEW_H

typedef struct {
    int valid;       /* loaded, found, valid phrases, a number exists */
    int playing;     /* deck_info.playing; 1 for a slip loop's running shadow while the deck plays; 0 in a short (< 4 beat) loop */
    int looping;     /* any loop: normal of any length, or slip */
    int loop_mod;    /* a normal loop of 4 beats or more: g and loop_len are meaningful */
    double f;        /* beats to the phrase target */
    double since;    /* beats since the current run's start (beats_since_start), INFINITY before the first */
    double g;        /* beats to the end of this loop turn (loop_mod) */
    double loop_len; /* loop length in beats (loop_mod) */
    double phase;    /* fractional part of the beat position */
    double p;        /* the beat position the phrase math uses (1-based; snapped to a beat when stopped) */
} deck_view;

#endif
