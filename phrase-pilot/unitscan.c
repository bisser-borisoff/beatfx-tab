/* SPDX-License-Identifier: GPL-3.0-only
 * See unitscan.h. */
#include "unitscan.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "deckjump.h"
#include "deckstart.h"
#include "hotcue.h"

#define BLOCK       ((size_t)64 << 10)
#define MAX_RANGE   ((uint64_t)1 << 30)   /* larger ranges are not a heap */
#define NAP_BYTES   ((uint64_t)16 << 20)  /* sleep 1 ms after this much scanning */
#define MAPS_MAX    ((size_t)1 << 20)
#define MAPS_CAP    8192
/* Looks like a thread stack, as the deck program's threads make them (measured, run 3: 276 of them, 8 MiB
 * each, 2208 MiB of the 4150 MiB of anonymous rw memory): an anonymous rw range of STACK_MIN..STACK_MAX
 * right after an anonymous ---p guard of at most GUARD_MAX bytes. Such a range is kept but marked, and
 * scanned after every other range: on a real deck the units' own range could look the same. */
#define GUARD_MAX   ((uint64_t)64 << 10)
#define STACK_MIN   ((uint64_t)4 << 20)
#define STACK_MAX   ((uint64_t)8 << 20)

int us_parse_maps(const char *text, us_range *out, int cap)
{
    int n = 0;
    unsigned long long guard_hi = 0; /* end of the anonymous ---p guard on the line before, else 0 */
    const char *p = text;
    while (*p && n < cap) {
        const char *eol = strchr(p, '\n');
        if (!eol) break; /* cut line */
        size_t len = (size_t)(eol - p);
        char line[1024];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p = eol + 1;

        char *e;
        unsigned long long lo = strtoull(line, &e, 16);
        if (e == line || *e != '-') continue;
        char *e2;
        unsigned long long hi = strtoull(e + 1, &e2, 16);
        if (e2 == e + 1 || *e2 != ' ') continue;
        const char *perm = e2 + 1;
        unsigned long long was_guard = guard_hi;
        guard_hi = 0;
        if (strlen(perm) >= 5 && strncmp(perm, "---p ", 5) == 0 && hi > lo && hi - lo <= GUARD_MAX) {
            const char *g = perm + 5; /* a guard has no path either */
            for (int k = 0; k < 3 && *g; k++) {
                while (*g && *g != ' ') g++;
                while (*g == ' ') g++;
            }
            if (!*g) guard_hi = hi;
        }
        if (strlen(perm) < 5 || perm[0] != 'r' || perm[1] != 'w' || perm[3] != 'p' || perm[4] != ' ') continue;
        /* skip offset, device, inode; what is left is the path, if any */
        const char *q = perm + 5;
        int skip = 0;
        while (skip < 3 && *q) {
            while (*q && *q != ' ') q++;
            while (*q == ' ') q++;
            skip++;
        }
        if (skip < 3) continue;
        if (*q && strcmp(q, "[heap]") != 0) continue;
        if (hi <= lo) continue;
        out[n].lo = (uintptr_t)lo;
        out[n].hi = (uintptr_t)hi;
        out[n].stack = was_guard == lo && hi - lo >= STACK_MIN && hi - lo <= STACK_MAX;
        n++;
    }
    return n;
}

/* Reads n bytes at base + off (base comes from memory, so 64 bits). An address that does not fit
 * or whose end would wrap past the top is refused without a read. */
static int rd_at(us_read_fn rd, void *ctx, uint64_t base, size_t off, void *buf, size_t n)
{
    if (base > UINTPTR_MAX || base + off < base || base + off > UINTPTR_MAX - n) return -1;
    return rd(ctx, (uintptr_t)(base + off), buf, n);
}

/* Is there a valid unit at U? Returns its deck id 0..3 and the facade, or -1. *play is the unit's play/pause facade and
 * *cue its cue facade (design §3.11), each 0 when it has none that looks right (that does not make the unit invalid). */
static int check_unit(us_read_fn rd, void *ctx, uintptr_t u, uintptr_t *facade, uintptr_t *play, int want_play,
                      uintptr_t *cue, int want_cue)
{
    uint64_t set, fac, vt, proc;
    uint32_t id;
    if (rd_at(rd, ctx, u, FW_UNIT_SET, &set, sizeof set) != 0 || set == 0) return -1;
    if (rd_at(rd, ctx, set, FW_SET_FACADE, &fac, sizeof fac) != 0 || fac == 0) return -1;
    if (rd_at(rd, ctx, fac, 0, &vt, sizeof vt) != 0 || vt != FW_FACADE_VT) return -1;
    if (rd_at(rd, ctx, u, FW_UNIT_PROC, &proc, sizeof proc) != 0 || proc == 0) return -1;
    if (rd_at(rd, ctx, proc, FW_PROC_DECK, &id, sizeof id) != 0 || id > 3) return -1;
    *facade = (uintptr_t)fac;
    uint64_t pf = 0, pvt = 0;
    *play = 0;
    if (want_play && rd_at(rd, ctx, set, FW_SET_PLAYPAUSE, &pf, sizeof pf) == 0 && pf != 0 && rd_at(rd, ctx, pf, 0, &pvt, sizeof pvt) == 0 &&
        pvt == FW_PLAYPAUSE_VT)
        *play = (uintptr_t)pf;
    uint64_t cf = 0, cvt = 0;
    *cue = 0;
    if (want_cue && rd_at(rd, ctx, set, FW_SET_CUECTL, &cf, sizeof cf) == 0 && cf != 0 && rd_at(rd, ctx, cf, 0, &cvt, sizeof cvt) == 0 &&
        cvt == FW_CUECTL_VT)
        *cue = (uintptr_t)cf;
    return (int)id;
}

/* The scan walks the plain ranges smallest first, then the stack-like ones smallest first (ties in list
 * order in both groups): the unit objects were found in 3 to 5 MiB ranges, behind about 25-90 MiB of
 * smaller ones, while the ranges over 100 MiB (8 of them, about 1750 MiB) hold the rest of the bytes.
 * Whatever the cap cuts off is then the biggest ranges. */
static const us_range *g_ord_r;
static int ord_cmp(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    uint64_t lx = g_ord_r[x].hi - g_ord_r[x].lo, ly = g_ord_r[y].hi - g_ord_r[y].lo;
    if (g_ord_r[x].hi <= g_ord_r[x].lo) lx = 0; /* empty or backwards: skipped later, first here */
    if (g_ord_r[y].hi <= g_ord_r[y].lo) ly = 0;
    if (g_ord_r[x].stack != g_ord_r[y].stack) return g_ord_r[x].stack ? 1 : -1;
    if (lx != ly) return lx < ly ? -1 : 1;
    return x < y ? -1 : x > y;
}

static void nap(void)
{
    struct timespec ts = { 0, 1000000 };
    nanosleep(&ts, NULL);
}

int us_scan(us_read_fn rd, void *ctx, const us_range *r, int nr, void *out[4], us_stats *st)
{
    return us_scan_cap(rd, ctx, r, nr, out, st, US_TOTAL_CAP);
}

/* The shared walk (see unitscan.h): visits every aligned word equal to v1 or v2 in the ranges, in the
 * scan order, under the total cap. */
int us_walk(us_read_fn rd, void *ctx, const us_range *r, int nr, uint64_t cap, uint64_t v1, uint64_t v2,
            us_hit_fn hit, void *user, us_stats *st)
{
    us_stats s = { 0, 0, 0, 0 };
    uint64_t since_nap = 0;
    static uint64_t blk[BLOCK / 8]; /* not re-entrant, see the header */
    static uint32_t ord[MAPS_CAP];  /* ditto */

    if (nr < 0) nr = 0;
    if (nr > MAPS_CAP) nr = MAPS_CAP;
    for (int i = 0; i < nr; i++) ord[i] = (uint32_t)i;
    g_ord_r = r;
    qsort(ord, (size_t)nr, sizeof ord[0], ord_cmp);
    for (int k = 0; k < nr && !s.capped; k++) {
        int i = (int)ord[k];
        /* the walk is by remaining length, so no address arithmetic can wrap */
        if (r[i].lo > UINTPTR_MAX - 7 || r[i].hi <= r[i].lo || r[i].hi - r[i].lo > MAX_RANGE) continue;
        uintptr_t a = (r[i].lo + 7) & ~(uintptr_t)7, hi = r[i].hi & ~(uintptr_t)7;
        if (hi <= a) continue;
        uint64_t left = hi - a;
        s.ranges++;
        while (left > 0) {
            size_t n = left < BLOCK ? (size_t)left : BLOCK;
            if (s.bytes + n > cap) {
                s.capped = 1;
                break;
            }
            s.bytes += n;
            since_nap += n;
            if (since_nap >= NAP_BYTES) {
                since_nap = 0;
                nap();
            }
            if (rd(ctx, a, blk, n) == 0) {
                for (size_t w = 0; w < n / 8; w++) {
                    if (blk[w] != v1 && blk[w] != v2) continue;
                    s.candidates++;
                    hit(user, a + w * 8, blk[w]);
                }
            }
            left -= n;
            a += n; /* wraps only after the last block, when it is no longer used */
        }
    }
    /* the last block read may hold an object with its vtable word, and blk is writable memory a later walk could reach */
    for (volatile uint64_t *v = blk; v < blk + BLOCK / 8; v++) *v = 0;
    if (st) *st = s;
    return 0;
}

typedef struct {
    us_read_fn rd;
    void *ctx;
    uintptr_t fac[4], play[4], cue[4];
    int count[4];
    int want_play;                /* read each unit's play/pause facade too (us_scan_play with a play array) */
    int want_cue;                 /* and its cue facade (us_scan_full with a cue array) */
} unit_acc;

static void unit_hit(void *user, uintptr_t addr, uint64_t word)
{
    unit_acc *u = user;
    uintptr_t f, p, c;
    (void)word;
    int id = check_unit(u->rd, u->ctx, addr, &f, &p, u->want_play, &c, u->want_cue);
    if (id < 0) return;
    u->fac[id] = f;
    u->play[id] = p;
    u->cue[id] = c;
    u->count[id]++;
}

int us_scan_full(us_read_fn rd, void *ctx, const us_range *r, int nr, void *jump[4], void *play[4], void *cue[4],
                 us_stats *st, uint64_t cap)
{
    unit_acc u;
    memset(&u, 0, sizeof u);
    u.rd = rd;
    u.ctx = ctx;
    u.want_play = play != NULL;
    u.want_cue = cue != NULL;
    for (int i = 0; i < 4; i++) {
        jump[i] = NULL;
        if (play) play[i] = NULL;
        if (cue) cue[i] = NULL;
    }
    us_walk(rd, ctx, r, nr, cap, FW_UNIT_VT, FW_UNIT_VT, unit_hit, &u, st);
    int found = 0;
    for (int id = 0; id < 4; id++) {
        if (u.count[id] == 1) {
            jump[id] = (void *)u.fac[id];
            if (play) play[id] = (void *)u.play[id];
            if (cue) cue[id] = (void *)u.cue[id];
            found++;
        }
    }
    return found;
}

int us_scan_play(us_read_fn rd, void *ctx, const us_range *r, int nr, void *jump[4], void *play[4], us_stats *st, uint64_t cap)
{
    return us_scan_full(rd, ctx, r, nr, jump, play, NULL, st, cap);
}

int us_scan_cap(us_read_fn rd, void *ctx, const us_range *r, int nr, void *out[4], us_stats *st,
                uint64_t cap)
{
    return us_scan_play(rd, ctx, r, nr, out, NULL, st, cap);
}

static int mem_read(void *ctx, uintptr_t addr, void *buf, size_t n)
{
    int fd = *(int *)ctx;
    size_t got = 0;
    while (got < n) {
        ssize_t k = pread(fd, (char *)buf + got, n - got, (off_t)(addr + got));
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        got += (size_t)k;
    }
    return 0;
}

int us_real_ranges(us_range *rg, int cap)
{
    int mfd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (mfd < 0) return 0;
    size_t tcap = 64 << 10, len = 0;
    char *text = malloc(tcap + 1);
    while (text) {
        if (len == tcap) {
            if (tcap >= MAPS_MAX) break;
            tcap *= 2;
            char *t = realloc(text, tcap + 1);
            if (!t) { free(text); text = NULL; break; }
            text = t;
        }
        ssize_t k = read(mfd, text + len, tcap - len);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        len += (size_t)k;
    }
    close(mfd);
    if (!text) return 0;
    text[len] = 0;
    int nr = us_parse_maps(text, rg, cap);
    free(text);
    return nr;
}

int us_mem_read(void *ctx, uintptr_t addr, void *buf, size_t n)
{
    return mem_read(ctx, addr, buf, n);
}

int unit_scan(void *out[4], void *play[4], void *cue[4], us_stats *st)
{
    for (int i = 0; i < 4; i++) {
        out[i] = NULL;
        if (play) play[i] = NULL;
        if (cue) cue[i] = NULL;
    }
    if (st) memset(st, 0, sizeof *st);
    us_range *rg = malloc(MAPS_CAP * sizeof *rg);
    if (!rg) return 0;
    int nr = us_real_ranges(rg, MAPS_CAP);
    int fd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    int found = 0;
    if (nr > 0 && fd >= 0) found = us_scan_full(mem_read, &fd, rg, nr, out, play, cue, st, US_TOTAL_CAP);
    if (fd >= 0) close(fd);
    free(rg);
    return found;
}
