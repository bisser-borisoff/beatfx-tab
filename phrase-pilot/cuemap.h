/* SPDX-License-Identifier: GPL-3.0-only
 *
 * cuemap: the hot cue positions of one deck. The file part comes from the track's analysis
 * files; the live part is learned when a pad's LED goes lit (a cue set on the deck after
 * the analysis was written). Pure code.
 */
#ifndef PHRASE_CUEMAP_H
#define PHRASE_CUEMAP_H

#include <stdint.h>

typedef struct {
    uint8_t file, live;   /* pads known from the files / learned from the LED */
    double pos_ms[8];
    uint8_t lit;          /* the pad cells as last seen */
    int have_led;         /* 0: the next look only sets the baseline */
} cue_map;

void cm_reset(cue_map *m);
void cm_load_file(cue_map *m, uint8_t hot, const uint32_t hot_ms[8]); /* replaces the file part; a pad in the file drops its live entry */
int cm_led(cue_map *m, uint8_t lit);   /* returns went-lit pads | went-dark pads << 8; a went-dark pad is forgotten (file and live) */
void cm_led_lost(cue_map *m);          /* the deck is no longer shown with cue pads: the next look is a baseline */
void cm_learn(cue_map *m, int pad, double pos_ms);
void cm_forget(cue_map *m, int pad);
int cm_pos(const cue_map *m, int pad, double *pos_ms); /* 1 = known */
/* P4: the live cue's position. Q off: the playhead at the press edge (pos_now - (now - t_press) * rate when playing, pos_now
 * when paused); Q on: that, snapped to the nearest grid beat. NAN when t_press is older than CM_LEARN_MS. */
double cm_live_pos(double pos_now_ms, int playing, double rate, uint32_t now_ms, uint32_t t_press_ms, int quantize,
                   const uint32_t *grid_ms, int nbeats);

#endif
