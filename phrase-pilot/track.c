/* SPDX-License-Identifier: GPL-3.0-only
 *
 * track: one track's data from its .DAT and .EXT (see track.h).
 */
#include "track.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GRID_MAX_FIRST_MS 3600000u
#define CUE_SCAN 256 /* cues read from one file before the loops are picked out */

static int fd_read(void *ctx, uint64_t off, void *buf, size_t n)
{
    int fd = *(const int *)ctx;
    size_t k = 0;
    while (k < n) {
        ssize_t r = pread(fd, (char *)buf + k, n - k, (off_t)(off + k));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        k += (size_t)r;
    }
    return 0;
}

static int open_file(const anlz_index *x, const idx_entry *e, const char *ext, uint64_t *size)
{
    char path[IDX_ROOT_MAX + 64];
    struct stat st;
    if (idx_file(x, e, ext, path, sizeof path) != 0) return -1;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1; /* a FIFO or device would block */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }
    *size = (uint64_t)st.st_size;
    return fd;
}

/* Adds the loops of one file's cues to t. In the .DAT only memory loops count; hot cue loops
 * come from the .EXT. A loop already held (the same in both files) is not added twice. */
static void take_loops(track_data *t, const cue_entry *c, int n, int hot_too)
{
    for (int i = 0; i < n; i++) {
        const cue_entry *q = &c[i];
        if (q->type != 2 || (q->list != 0 && !(q->list == 1 && hot_too))) continue;
        if (q->end_ms == 0xFFFFFFFFu || q->end_ms <= q->start_ms) continue;
        int dup = 0;
        for (int j = 0; j < t->ncue && !dup; j++) {
            const cue_entry *h = &t->cue[j];
            dup = h->list == q->list && h->hot == q->hot && h->start_ms == q->start_ms &&
                  h->end_ms == q->end_ms;
        }
        if (dup || t->ncue == TRACK_MAX_CUES) continue;
        t->cue[t->ncue++] = *q;
    }
}

/* Notes the hot cue slots 1..8 one source stores (points and loops: a press of their pad moves the deck). Called in the order
 * DAT PCOB, EXT PCOB, EXT PCO2: a later source replaces an earlier one's slot (Gemini F6: the deck writes a live edit to the
 * .EXT, probe P4; a .DAT it may not rewrite never wins). Within one source the first entry of a slot counts. */
static void take_hot(track_data *t, const cue_entry *c, int n)
{
    uint8_t seen = 0;
    for (int i = 0; i < n; i++) {
        if (c[i].list != 1 || c[i].hot < 1 || c[i].hot > 8) continue;
        uint8_t bit = (uint8_t)(1u << (c[i].hot - 1));
        if (!(seen & bit)) t->hot_ms[c[i].hot - 1] = c[i].start_ms; /* a loop by its start */
        seen |= bit;
        t->hot |= bit;
    }
}

static int kind_ok(int mood, int kind)
{
    if (mood == 1) return kind == 1 || kind == 2 || kind == 3 || kind == 5 || kind == 6;
    return kind >= 1 && kind <= 10;
}

int track_load(const anlz_index *x, const idx_entry *e, track_data *t)
{
    cue_entry cues[CUE_SCAN];
    uint64_t size;

    t->ncue = 0;
    t->hot = 0;
    memset(t->hot_ms, 0, sizeof t->hot_ms);
    int fd = open_file(x, e, "DAT", &size);
    if (fd < 0) return -1;
    int n = anlz_ppth(fd_read, &fd, size, t->ppth, sizeof t->ppth);
    if (n <= 0 || anlz_hash(t->ppth, (size_t)n) != e->path_hash) {
        close(fd);
        return -1;
    }
    n = anlz_pqtz_bars(fd_read, &fd, size, t->ms, t->bar, TRACK_MAX_BEATS);
    if (n < 2) {
        close(fd);
        return -2;
    }
    /* a hostile grid shows nothing: the first beat within an hour. The spacing rule (100..3000 ms) is
     * NOT here: 11 real tracks of the stick backup hold a 2 ms step, see the final-fix report. */
    if (t->ms[0] > GRID_MAX_FIRST_MS) {
        close(fd);
        return -2;
    }
    t->nbeats = n;
    n = anlz_cues(fd_read, &fd, size, cues, CUE_SCAN); /* -1: no PCOB, or too many: no loops */
    if (n > 0) take_loops(t, cues, n, 0);
    if (n > 0) take_hot(t, cues, n);
    close(fd);

    fd = open_file(x, e, "EXT", &size);
    if (fd < 0) return -3;
    int mood = 0, end = 0;
    n = anlz_pssi(fd_read, &fd, size, &mood, &end, t->phr, TRACK_MAX_PHRASES);
    if (n < 1 || mood < 1 || mood > 3) {
        close(fd);
        return -3;
    }
    int last = 0;
    for (int i = 0; i < n; i++) {
        int b = t->phr[i].beat;
        if (b < 1 || b > t->nbeats || b <= last || !kind_ok(mood, t->phr[i].kind)) {
            close(fd);
            return -3;
        }
        last = b;
    }
    if (end < last) {
        close(fd);
        return -3;
    }
    t->mood = mood;
    t->end_beat = end;
    t->nphr = n;
    n = anlz_cues(fd_read, &fd, size, cues, CUE_SCAN);
    if (n > 0) take_loops(t, cues, n, 1);
    if (n > 0) take_hot(t, cues, n);
    n = anlz_cues2(fd_read, &fd, size, cues, CUE_SCAN); /* the live cues too (probe P4) */
    if (n > 0) take_hot(t, cues, n);
    close(fd);
    return 0;
}
