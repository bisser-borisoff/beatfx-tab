/* SPDX-License-Identifier: GPL-3.0-only
 * On a real stick (mounted on the computer, read-only use): index every .DAT, run the mod's own
 * track_load and phrase_runs on every track, and print one line per track for
 * tests/stick_check.py to compare with its own decoder.
 *
 *   stick_check <stick root>
 *   out: "<rel>\t<track_load code>\t<mood>\t<nphrases: one per PSSI entry, no merge>\t<first 3 phrase starts, comma separated or ->
 *         \t<hot cue loops>\t<memory loops>\t<memory loops with status 4>\t<beat in bar of every beat as digits, or ->" per track
 *        (a track that does not load prints mood 0, no runs and no loops),
 *        then "# ..." summary lines on stderr. */
#include <stdio.h>
#include <string.h>

#include "anlz_index.h"
#include "phrase.h"
#include "track.h"

int main(int argc, char **argv)
{
    static anlz_index x;
    static track_data t;
    static phrase_run runs[TRACK_MAX_PHRASES];
    char usb[IDX_ROOT_MAX + 24];
    int bycode[4] = {0, 0, 0, 0}; /* 0, -1, -2, -3 */
    int hot_total = 0, hot_tracks = 0, mem_total = 0, mem4_total = 0, dups = 0, other = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: stick_check <stick root>\n");
        return 2;
    }
    if (idx_usbanlz(argv[1], usb, sizeof usb) != 0) {
        fprintf(stderr, "no USBANLZ under %s\n", argv[1]);
        return 1;
    }
    int slot = idx_scan_root(&x, argv[1], NULL);
    if (slot < 0) {
        fprintf(stderr, "index failed (%d)\n", slot);
        return 1;
    }
    fprintf(stderr, "# index: %d files, %d without PPTH, %d entries\n", x.files, x.unreadable, x.n);

    for (int i = 0; i < x.n; i++) {
        const idx_entry *e = &x.v[i], *hit = NULL;
        if (idx_find_hash(&x, slot, e->path_hash, &hit) < 1 || !hit) other++; /* must find itself */
        else if (hit != e) dups++; /* two folders for one path: the first wins in the mod */
        int code = track_load(&x, e, &t);
        if (code < -3 || code > 0) other++;
        else bycode[-code]++;
        if (code != 0) {
            printf("%s\t%d\t0\t0\t-\t0\t0\t0\t-\n", e->rel, code);
            continue;
        }
        int nr = phrase_runs(t.mood, t.phr, t.nphr, runs, TRACK_MAX_PHRASES);
        if (nr < 0) {
            printf("%s\t%d\t%d\tERR\n", e->rel, code, t.mood);
            other++;
            continue;
        }
        int hot = 0, mem = 0, mem4 = 0;
        for (int k = 0; k < t.ncue; k++) {
            if (t.cue[k].list == 1) hot++;
            else {
                mem++;
                if (t.cue[k].status == 4) mem4++;
            }
        }
        printf("%s\t%d\t%d\t%d\t", e->rel, code, t.mood, nr);
        for (int k = 0; k < nr && k < 3; k++) printf(k ? ",%d" : "%d", runs[k].start);
        printf("\t%d\t%d\t%d\t", hot, mem, mem4);
        for (int k = 0; k < t.nbeats; k++) putchar('0' + t.bar[k] % 10);
        putchar('\n');
        hot_total += hot;
        hot_tracks += hot > 0;
        mem_total += mem;
        mem4_total += mem4;
    }
    fprintf(stderr, "# tracks %d: ok %d, -1 %d, -2 %d, -3 %d, other %d; duplicate paths %d\n", x.n,
            bycode[0], bycode[1], bycode[2], bycode[3], other, dups);
    fprintf(stderr, "# hot cue loops %d in %d tracks; memory loops %d, status 4: %d\n", hot_total,
            hot_tracks, mem_total, mem4_total);
    idx_free(&x);
    return 0;
}
