/* SPDX-License-Identifier: GPL-3.0-only */
#include "cuemap.h"

#include <math.h>
#include <string.h>

#include "tunables.h"

void cm_reset(cue_map *m) { memset(m, 0, sizeof *m); }

void cm_load_file(cue_map *m, uint8_t hot, const uint32_t hot_ms[8])
{
    for (int k = 0; k < 8; k++)
        if (hot & (1u << k)) m->pos_ms[k] = (double)hot_ms[k];
    m->file = hot;
    m->live = (uint8_t)(m->live & ~hot);
}

void cm_forget(cue_map *m, int pad)
{
    if (pad < 0 || pad > 7) return;
    m->file = (uint8_t)(m->file & ~(1u << pad));
    m->live = (uint8_t)(m->live & ~(1u << pad));
}

int cm_led(cue_map *m, uint8_t lit)
{
    if (!m->have_led) {
        m->have_led = 1;
        m->lit = lit;
        return 0;
    }
    uint8_t on = (uint8_t)(lit & ~m->lit), off = (uint8_t)(m->lit & ~lit);
    for (int k = 0; k < 8; k++)
        if (off & (1u << k)) cm_forget(m, k);
    m->lit = lit;
    return on | off << 8;
}

void cm_led_lost(cue_map *m) { m->have_led = 0; }

void cm_learn(cue_map *m, int pad, double pos_ms)
{
    if (pad < 0 || pad > 7) return;
    m->pos_ms[pad] = pos_ms;
    m->live = (uint8_t)(m->live | (1u << pad));
    m->file = (uint8_t)(m->file & ~(1u << pad));
}

int cm_pos(const cue_map *m, int pad, double *pos_ms)
{
    if (pad < 0 || pad > 7 || !((m->file | m->live) & (1u << pad))) return 0;
    *pos_ms = m->pos_ms[pad];
    return 1;
}

double cm_live_pos(double pos_now_ms, int playing, double rate, uint32_t now_ms, uint32_t t_press_ms, int quantize,
                   const uint32_t *grid_ms, int nbeats)
{
    uint32_t age = now_ms - t_press_ms;
    if (age > CM_LEARN_MS) return NAN;
    double p = playing ? pos_now_ms - (double)age * rate : pos_now_ms;
    if (quantize && grid_ms && nbeats > 0) {
        double best = (double)grid_ms[0];
        for (int i = 1; i < nbeats; i++)
            if (fabs((double)grid_ms[i] - p) < fabs(best - p)) best = (double)grid_ms[i];
        p = best;
    }
    return p;
}
