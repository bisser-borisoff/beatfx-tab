/* SPDX-License-Identifier: GPL-3.0-only
 *
 * anlz: the sections of a rekordbox analysis file this mod reads.
 *
 *   PPTH  (.DAT/.EXT/.2EX) the track's path on the stick, UTF-16BE
 *   PQTZ  (.DAT) the beat grid: beat in bar, tempo*100 and time in ms per beat
 *   PSSI  (.EXT) the phrase analysis: mood, end beat and the phrase list; on a USB export
 *         the bytes from 0x12 to the end of the tag are XORed with a fixed 19-byte key,
 *         each byte plus the entry count
 *   PCOB  (.DAT/.EXT) memory and hot cues (PCPT entries), loops included
 *
 * Pure code: the file is read through a callback, so the tests run on byte buffers. Every
 * length read from the file is checked against the file's size and its section before use.
 */
#ifndef PHRASE_ANLZ_H
#define PHRASE_ANLZ_H

#include <stddef.h>
#include <stdint.h>

/* Reads n bytes at off into buf. 0 = all n bytes read, anything else = failed. */
typedef int (*anlz_read_fn)(void *ctx, uint64_t off, void *buf, size_t n);

/* The PPTH path as UTF-8, NUL-terminated. Returns its length in bytes, or -1 when the file
 * has no readable PPTH or the path does not fit in cap (a cut path never matches its track). */
int anlz_ppth(anlz_read_fn rd, void *ctx, uint64_t file_size, char *out, size_t cap);

/* The beat times in ms (PQTZ). Returns the count, or -1 when there is no PQTZ, it is
 * malformed, has fewer than 2 beats, more than cap, or the times do not strictly increase. */
int anlz_pqtz(anlz_read_fn rd, void *ctx, uint64_t size, uint32_t *ms, int cap);

/* Like anlz_pqtz, and also each beat's number in its bar (1..4, as stored) in bar[0..count-1].
 * bar must hold cap bytes; NULL gives -1. */
int anlz_pqtz_bars(anlz_read_fn rd, void *ctx, uint64_t size, uint32_t *ms, uint8_t *bar, int cap);

/* One phrase of the PSSI list: its first beat (1-based), kind (1..6, meaning depends on the
 * mood) and the sub-kind bytes k1, k2, k3 (entry bytes 7, 9 and 19). */
typedef struct {
    uint16_t beat;
    uint8_t kind, k1, k2, k3;
} pssi_entry;

/* The PSSI phrases, unmasked. mood is 1 high, 2 mid, 3 low; end_beat the beat the last
 * phrase ends. Returns the count, or -1 when there is no PSSI, it is malformed, the mood is
 * not 1..3, the count is 0 or above cap, or the beats do not strictly increase. */
int anlz_pssi(anlz_read_fn rd, void *ctx, uint64_t size, int *mood, int *end_beat,
              pssi_entry *out, int cap);

/* One cue of a PCOB list: list 1 = hot cues (hot 1..8 = A..H), 0 = memory cues (hot 0);
 * type 1 point, 2 loop; status as stored (4 = Active Loop); times in ms (end_ms is the loop end;
 * for a point it is 0xFFFFFFFF as stored). */
typedef struct {
    uint8_t list, hot, type;
    uint32_t status, start_ms, end_ms;
} cue_entry;

/* Every point and loop cue of every PCOB tag. Returns the count (0 = PCOB without cues), or
 * -1 when there is no PCOB, the file is malformed or the cues do not fit in cap. */
int anlz_cues(anlz_read_fn rd, void *ctx, uint64_t size, cue_entry *out, int cap);

/* The PCO2 lists (in .EXT): header list type u32 at +0x0c, count u16 at +0x10; PCP2 entries: hot u32 at +0x0c,
 * type u8 at +0x10, time ms u32 at +0x14, loop end ms u32 at +0x18 (cue-probe/tools/anlzcues.py). Same contract as anlz_cues
 * (status is 0; a point's end_ms is as stored). */
int anlz_cues2(anlz_read_fn rd, void *ctx, uint64_t size, cue_entry *out, int cap);

/* The file name without its extension: the part of path after the last '/' and before the
 * last '.' that follows it. */
void anlz_stem(const char *path, const char **stem, size_t *len);

/* 64-bit FNV-1a of n bytes. */
uint64_t anlz_hash(const void *p, size_t n);

#endif
