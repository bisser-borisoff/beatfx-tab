/* SPDX-License-Identifier: GPL-3.0-only
 *
 * track: one track's beat grid, phrases and loops, loaded from its USBANLZ files.
 * Run it on the mod's reader thread only (it opens files on the stick, read-only).
 */
#ifndef PHRASE_TRACK_H
#define PHRASE_TRACK_H

#include <stdint.h>

#include "anlz.h"
#include "anlz_index.h"

#define TRACK_MAX_BEATS 1400
#define TRACK_MAX_PHRASES 64
#define TRACK_MAX_CUES 64

typedef struct {
    int mood, end_beat, nbeats, nphr, ncue;
    uint32_t ms[TRACK_MAX_BEATS];
    uint8_t bar[TRACK_MAX_BEATS]; /* each beat's number in its bar, 1..4 */
    pssi_entry phr[TRACK_MAX_PHRASES];
    cue_entry cue[TRACK_MAX_CUES]; /* loops only: memory loops (list 0), hot cue loops (list 1) */
    uint8_t hot;                   /* bit k: hot cue k + 1 (pad k + 1) is stored, a point or a loop, in either file (1.0.2) */
    uint32_t hot_ms[8];            /* hot cue k + 1's time when bit k of hot is set: DAT PCOB first, then EXT PCOB, then EXT PCO2; a loop by its start */
    char ppth[1024];
} track_data;

/* Loads the entry's .DAT (PPTH, PQTZ, cues) and .EXT (PSSI, cues). The PPTH must be the path
 * the index holds for the entry. Returns 0, -1 (no .DAT, no PPTH or a different one), -2 (no
 * usable beat grid), -3 (no .EXT or no usable phrase list). On an error t is not usable. */
int track_load(const anlz_index *x, const idx_entry *e, track_data *t);

#endif
