/* SPDX-License-Identifier: GPL-3.0-only
 *
 * unitscan: finds the per-deck player objects (dj_player::DjPlayerUnit) by reading the deck
 * program's own memory, for when the start-up hook missed them. Read-only: it never writes
 * memory, never dereferences a scanned address (every read goes through a read function:
 * pread on /proc/self/mem in the real thing) and installs no signal handler.
 */
#ifndef PJ_UNITSCAN_H
#define PJ_UNITSCAN_H

#include <stddef.h>
#include <stdint.h>

#define FW_UNIT_VT       0x2bf2348u   /* dj_player::DjPlayerUnit primary vtable, firmware 2.00 */
#define FW_UNIT_SET      0x190        /* [unit + 0x190] = the facade set */
#define FW_UNIT_PROC     0x1a0        /* [unit + 0x1a0] = the processor object */
#define FW_PROC_DECK     0x1f18       /* u32 at [proc + 0x1f18] = deck id 0..3 */
#define US_TOTAL_CAP     ((uint64_t)2 << 30) /* the most bytes one scan walks */

/* reads n bytes at addr of this process; 0 = ok, -1 = unreadable. Tests pass a fake. */
typedef int (*us_read_fn)(void *ctx, uintptr_t addr, void *buf, size_t n);
/* stack = 1: the range looks like a thread stack (see us_parse_maps); the scan walks those last. */
typedef struct { uintptr_t lo, hi; int stack; } us_range;
/* What a scan looked at, for the caller's log. Any of the pointers to it may be NULL. */
typedef struct {
    int ranges;       /* ranges the walk reached: one the cap stopped at counts too; ranges over 1 GiB and
                       * ranges with no aligned word are skipped and not counted */
    uint64_t bytes;   /* bytes walked (readable or not); at most the total cap */
    int candidates;   /* words equal to FW_UNIT_VT found, valid or not */
    int capped;       /* 1 when the total-size cap stopped the scan early */
} us_stats;

/* Parses /proc/self/maps text: private, readable and writable ranges that are anonymous or [heap]
 * (no file path, not [stack], not [vdso]/[vvar]; named anonymous mappings such as [anon:x] are
 * deliberately not scanned). A range that looks like a thread stack (an anonymous rw range of 4..8 MiB
 * right after an anonymous ---p guard of at most 64 KiB: over half of the scanned bytes on the deck,
 * and unlikely to hold the unit objects) is kept but marked (stack = 1) and scanned after all the
 * others, since a real deck's unit range could look like one. A last line without its newline (text
 * cut at a buffer end) is ignored. Returns the count, at most cap. */
int us_parse_maps(const char *text, us_range *out, int cap);
/* Scans the ranges at 8-byte steps for words equal to FW_UNIT_VT and validates each candidate: plain ranges
 * smallest first, then the stack-like ones smallest first.
 * out[id] is the facade of deck id, or NULL when no unit or more than one unit claims that id.
 * Returns the number of ids with exactly one unit (0 for nr <= 0). Reads memory only through rd. */
int us_scan(us_read_fn rd, void *ctx, const us_range *r, int nr, void *out[4], us_stats *st);
/* The same with the total cap given (us_scan uses US_TOTAL_CAP): when the next block would take
 * the walked bytes over cap, the scan stops there, sets st->capped and returns what it has. */
int us_scan_cap(us_read_fn rd, void *ctx, const us_range *r, int nr, void *out[4], us_stats *st,
                uint64_t cap);
/* The walk the scans share: visits every aligned word equal to v1 or v2 (v2 may equal v1) in the ranges,
 * in the scan order, under the total cap, calling hit(user, address, word) for each and counting it in
 * st->candidates. hit may read through rd. Fills st (may be NULL); returns 0. Not re-entrant. */
typedef void (*us_hit_fn)(void *user, uintptr_t addr, uint64_t word);
int us_walk(us_read_fn rd, void *ctx, const us_range *r, int nr, uint64_t cap, uint64_t v1, uint64_t v2,
            us_hit_fn hit, void *user, us_stats *st);
/* /proc/self/maps parsed with us_parse_maps; 0 when it cannot be read. us_mem_read is the read function
 * over a file descriptor of /proc/self/mem passed as ctx (an int *). Both are for the scans' real wrappers. */
int us_real_ranges(us_range *rg, int cap);
int us_mem_read(void *ctx, uintptr_t addr, void *buf, size_t n);

/* The same, and play[id] is the deck's PlayPauseControlFacade, read from [set + FW_SET_PLAYPAUSE] of the unit's facade set
 * when its first word is FW_PLAYPAUSE_VT (else NULL; a deck claimed by no unit or by more than one has NULL in both).
 * play and st may be NULL. The count is of the ids with a jump facade. */
int us_scan_play(us_read_fn rd, void *ctx, const us_range *r, int nr, void *jump[4], void *play[4], us_stats *st, uint64_t cap);
/* The same, and cue[id] is the deck's CueLoopControlFacade, read from [set + FW_SET_CUECTL] when its first word is
 * FW_CUECTL_VT (else NULL, and NULL for a deck claimed by no unit or by more than one). play, cue and st may be NULL. */
int us_scan_full(us_read_fn rd, void *ctx, const us_range *r, int nr, void *jump[4], void *play[4], void *cue[4],
                 us_stats *st, uint64_t cap);

/* The real thing: /proc/self/maps and /proc/self/mem, opened read-only. Same result as us_scan (jump[] = us_scan's out,
 * play[] and cue[] as us_scan_full; either may be NULL). Returns 0 with all NULL when /proc/self/maps cannot be opened (not on the deck).
 * us_walk, us_scan, us_scan_cap and unit_scan are not re-entrant (one shared block buffer): one caller at
 * a time, the mod's worker thread. */
int unit_scan(void *jump[4], void *play[4], void *cue[4], us_stats *st);

#endif
