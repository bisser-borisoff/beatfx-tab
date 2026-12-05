/* SPDX-License-Identifier: GPL-3.0-only
 *
 * motion: is a deck really moving? az_deck_info.playing means "the playhead moved forward in the last 250 ms"
 * (azmod-mod.h), so for about 250 ms after a pause, a forward jog, a hot cue or a paused jump it reads 1 while the deck
 * stands still. Two small trackers, both pure (no globals, no core calls), each owned by one thread:
 *
 *   mv_ui:  the UI tick's. Used ONLY for the press-time choice between the paused and the playing branch.
 *   mv_w:   the worker's. Gates the calls the worker makes at a precise time (a timed jump, a timed start).
 *
 * A step between two looks is classified by its size: |d| < MOTION_EPS_S the deck stands; 0 < d <= MOVE_MAX_S playback;
 * anything else a jump (forward by more, or backward).
 */
#ifndef PJ_MOTION_H
#define PJ_MOTION_H

#include <math.h>
#include <stdint.h>

#include "tunables.h"

typedef struct { double last; int have; int moving; } mv_ui;

/* One look per UI tick. flag is az_deck_info.playing == 1, loaded says a track is there and pos_s is its position.
 * Returns the new moving state:
 *   flag != 1: 0; the deck stands (|d| < eps): 0; a playback step: 1; a jump: the previous state, so the tick after a
 *   jump of a playing deck stays "playing" and the tick after a paused jump stays "paused". With no previous look
 *   (the first tick, a load) the flag decides. */
static inline int mv_ui_step(mv_ui *m, int flag, int loaded, double pos_s)
{
    if (!loaded || !isfinite(pos_s)) {
        m->have = 0;
        m->moving = flag != 0;
        return m->moving;
    }
    if (!m->have) {
        m->have = 1;
        m->moving = flag != 0;
    } else if (!flag) {
        m->moving = 0;
    } else {
        double d = pos_s - m->last;
        if (fabs(d) < MOTION_EPS_S) m->moving = 0;
        else if (d > 0.0 && d <= MOVE_MAX_S) m->moving = 1;
        /* else a jump: unchanged */
    }
    m->last = pos_s;
    return m->moving;
}

typedef struct {
    double last;        /* the position at the previous look */
    int have;
    int step;           /* the last observed change: 1 a playback step, 0 a jump, -1 none yet */
    uint32_t step_ms;   /* when the last playback step was seen */
    uint32_t look_ms;   /* when the previous look was */
} mv_w;

/* One look per worker pass, for every deck (pos_s as the worker has it, now_ms its clock). Returns the signed size of
 * the change since the previous look when it was a cue (track seconds), else 0 (playback, standing, no previous look).
 * 1.0.2 (review M1): a forward change the deck could have played since the previous look (MAX_RATE times the gap: a
 * pass that came late) still counts as a jump for mv_w_moving, but is returned as 0, no cue. */
static inline double mv_w_look(mv_w *m, double pos_s, uint32_t now_ms)
{
    if (!isfinite(pos_s)) {
        m->have = 0;
        m->step = -1;
        return 0.0;
    }
    if (!m->have) {
        m->have = 1;
        m->step = -1;
        m->last = pos_s;
        m->look_ms = now_ms;
        return 0.0;
    }
    double d = pos_s - m->last, gap_s = (uint32_t)(now_ms - m->look_ms) / 1000.0;
    m->last = pos_s;
    m->look_ms = now_ms;
    if (fabs(d) < MOTION_EPS_S) return 0.0; /* no change: the last change stays the last */
    if (d > 0.0 && d <= MOVE_MAX_S) {
        m->step = 1;
        m->step_ms = now_ms;
        return 0.0;
    }
    m->step = 0;
    if (d > 0.0 && d <= MAX_RATE * gap_s + MOVE_MAX_S) return 0.0;
    return d;
}

/* 1 when the deck made a playback step within WORKER_MOVE_MS and its last observed change was not a jump. */
static inline int mv_w_moving(const mv_w *m, uint32_t now_ms)
{
    return m->step == 1 && (uint32_t)(now_ms - m->step_ms) <= WORKER_MOVE_MS;
}

#endif
