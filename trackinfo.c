/* SPDX-License-Identifier: GPL-3.0-only
 * trackinfo: is the TRACK INFO panel up? See trackinfo.h. */
#define _GNU_SOURCE
#include "trackinfo.h"

#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HDR 0xc8 /* one read covers a component's vtable, parent, children and flags */
enum { GONE = -2 };

static int ptr_ok(uint64_t p) { return p >= 0x10000 && !(p & 7) && p < ((uint64_t)1 << 48); }

static uint64_t w64(const unsigned char *h, size_t off)
{
    uint64_t v;
    memcpy(&v, h + off, 8);
    return v;
}
static uint32_t w32(const unsigned char *h, size_t off)
{
    uint32_t v;
    memcpy(&v, h + off, 4);
    return v;
}

int ti_fw_ok(const char *tag) { return tag && strcmp(tag, TI_FW_TAG) == 0; }

void ti_init(ti_state *s, ti_read_fn rd, void *ctx)
{
    memset(s, 0, sizeof *s);
    s->rd = rd;
    s->ctx = ctx;
}

/* the panel's state from the widget at w: on screen only when it and every ancestor are visible up to a top with a peer */
static int check(ti_state *s, uintptr_t w)
{
    unsigned char h[HDR];
    if (s->rd(s->ctx, w, h, HDR) || w64(h, 0) != TI_LINKINFO_VT) return GONE;
    uint32_t flags = w32(h, TI_C_FLAGS);
    for (int depth = 0; depth < 16; depth++) {
        if (!(flags & TI_F_VISIBLE)) return TI_CLOSED;
        uint64_t parent = w64(h, TI_C_PARENT);
        if (!parent) return (flags & TI_F_PEER) ? TI_OPEN : TI_CLOSED; /* a top: on the desktop, or detached */
        if (!ptr_ok(parent) || s->rd(s->ctx, (uintptr_t)parent, h, HDR)) return TI_UNKNOWN;
        flags = w32(h, TI_C_FLAGS);
    }
    return TI_UNKNOWN;
}

/* depth-first under c, at most TI_FIND_DEPTH levels and *budget components; the widget or 0 */
static uintptr_t find_in(ti_state *s, uintptr_t c, int depth, int *budget)
{
    if (*budget <= 0) return 0;
    (*budget)--;
    unsigned char h[TI_C_NKIDS + 4];
    if (s->rd(s->ctx, c, h, sizeof h)) return 0;
    if (w64(h, 0) == TI_LINKINFO_VT) return c;
    if (depth >= TI_FIND_DEPTH) return 0;
    uint64_t kids = w64(h, TI_C_KIDS);
    int n = (int)w32(h, TI_C_NKIDS);
    if (!ptr_ok(kids) || n <= 0) return 0;
    if (n > TI_FIND_KIDS) n = TI_FIND_KIDS;
    uint64_t k[TI_FIND_KIDS];
    if (s->rd(s->ctx, (uintptr_t)kids, k, (size_t)n * 8)) return 0;
    for (int i = 0; i < n && *budget > 0; i++) {
        if (!ptr_ok(k[i])) continue;
        uintptr_t r = find_in(s, (uintptr_t)k[i], depth + 1, budget);
        if (r) return r;
    }
    return 0;
}

static uintptr_t find(ti_state *s)
{
    uint64_t desk, arr[3], tops[TI_FIND_TOPS];
    if (s->rd(s->ctx, TI_DESKTOP_PTR, &desk, 8) || !ptr_ok(desk)) return 0;
    if (s->rd(s->ctx, (uintptr_t)desk + TI_DESK_COMPS, arr, sizeof arr)) return 0;
    int n = (int)(uint32_t)arr[2]; /* the count, at +0x10 */
    if (!ptr_ok(arr[0]) || n <= 0) return 0;
    if (n > TI_FIND_TOPS) n = TI_FIND_TOPS;
    if (s->rd(s->ctx, (uintptr_t)arr[0], tops, (size_t)n * 8)) return 0;
    int budget = TI_FIND_NODES;
    for (int i = 0; i < n && budget > 0; i++) {
        if (!ptr_ok(tops[i])) continue;
        uintptr_t w = find_in(s, (uintptr_t)tops[i], 0, &budget);
        if (w) return w;
    }
    return 0;
}

int ti_poll(ti_state *s, long now_ms)
{
    if (!s->rd) return TI_UNKNOWN;
    if (s->w) {
        int r = check(s, s->w);
        if (r != GONE) return r;
        s->w = 0;
        s->next_find = now_ms; /* the widget went away: look again at once */
    }
    if (now_ms < s->next_find) return TI_UNKNOWN;
    s->next_find = now_ms + TI_FIND_EVERY_MS;
    s->finds++;
    uintptr_t w = find(s);
    if (!w) return TI_UNKNOWN;
    s->w = w;
    int r = check(s, w);
    return r == GONE ? TI_UNKNOWN : r;
}

int ti_open_mem(void) { return open("/proc/self/mem", O_RDONLY | O_CLOEXEC); }

int ti_mem_read(void *ctx, uintptr_t addr, void *buf, size_t n)
{
    int fd = ctx ? *(const int *)ctx : -1;
    if (fd < 0 || addr > ((uint64_t)1 << 48)) return -1;
    return pread(fd, buf, n, (off_t)addr) == (ssize_t)n ? 0 : -1;
}

void ti_watch_init(ti_watch *w, ti_read_fn rd, void *ctx)
{
    memset(w, 0, sizeof *w);
    w->fd = -1;
    ti_init(&w->s, rd, ctx);
    __atomic_store_n(&w->state, TI_UNKNOWN, __ATOMIC_SEQ_CST);
}

int ti_watch_open(ti_watch *w)
{
    ti_watch_init(w, NULL, NULL);
    w->fd = ti_open_mem();
    if (w->fd < 0) return -1;
    ti_init(&w->s, ti_mem_read, &w->fd);
    return 0;
}

int ti_watch_step(ti_watch *w, long now_ms)
{
    int r = ti_poll(&w->s, now_ms);
    int was = __atomic_load_n(&w->state, __ATOMIC_RELAXED); /* only this thread writes it */
    if ((r == TI_OPEN) != (was == TI_OPEN)) {
        /* since and the answer before the count: a reader that sees the new count sees them */
        __atomic_store_n(&w->since, __atomic_load_n(&w->last, __ATOMIC_RELAXED), __ATOMIC_SEQ_CST);
        __atomic_store_n(&w->state, r, __ATOMIC_SEQ_CST);
        __atomic_store_n(&w->changes, w->changes + 1, __ATOMIC_SEQ_CST);
    }
    __atomic_store_n(&w->last, now_ms, __ATOMIC_SEQ_CST);
    __atomic_store_n(&w->finds, w->s.finds, __ATOMIC_RELAXED);
    __atomic_store_n(&w->state, r, __ATOMIC_SEQ_CST);
    return r;
}

static long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void *ti_watch_run(void *arg)
{
    ti_watch *w = arg;
    const struct timespec nap = { 0, TI_WATCH_MS * 1000L * 1000L };
    while (!__atomic_load_n(&w->stop, __ATOMIC_ACQUIRE)) {
        ti_watch_step(w, mono_ms());
        nanosleep(&nap, NULL);
    }
    return NULL;
}

void ti_watch_stop(ti_watch *w) { __atomic_store_n(&w->stop, 1, __ATOMIC_RELEASE); }

int ti_watch_get(const ti_watch *w) { return __atomic_load_n(&w->state, __ATOMIC_SEQ_CST); }

long ti_watch_since(const ti_watch *w) { return __atomic_load_n(&w->since, __ATOMIC_SEQ_CST); }

unsigned ti_watch_changes(const ti_watch *w) { return __atomic_load_n(&w->changes, __ATOMIC_SEQ_CST); }

long ti_watch_last(const ti_watch *w) { return __atomic_load_n(&w->last, __ATOMIC_SEQ_CST); }

int ti_watch_finds(const ti_watch *w) { return __atomic_load_n(&w->finds, __ATOMIC_RELAXED); }
