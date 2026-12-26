/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for trackinfo.c: finding the TRACK INFO panel's widget and reading whether it is on screen, over a
 * fake memory (a bump-allocated heap plus the Desktop::instance slot; any other address is unreadable). The tree
 * is the one seen in the emulator: Desktop > main window (peer) > view manager > waveform view > 13 widgets and
 * the LinkInfoWidget last. */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "trackinfo.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

/* ---- fake memory ---- */
#define HEAP_BASE 0x10000000u
#define HEAP_SIZE (4u << 20)
static unsigned char g_heap[HEAP_SIZE];
static size_t g_top;
static uint64_t g_desk_slot; /* what TI_DESKTOP_PTR holds */
static int g_desk_slot_ok;   /* 0 = that address is unreadable */
static long g_reads;

static int f_read(void *ctx, uintptr_t a, void *buf, size_t n)
{
    (void)ctx;
    g_reads++;
    if (g_desk_slot_ok && a == TI_DESKTOP_PTR && n == 8) { memcpy(buf, &g_desk_slot, 8); return 0; }
    if (a >= HEAP_BASE && a + n <= HEAP_BASE + g_top && a + n >= a) { memcpy(buf, g_heap + (a - HEAP_BASE), n); return 0; }
    return -1;
}

static uintptr_t alloc(size_t n)
{
    n = (n + 15) & ~(size_t)15;
    if (g_top + n > HEAP_SIZE) { fprintf(stderr, "fake heap full\n"); exit(2); }
    uintptr_t a = HEAP_BASE + g_top;
    memset(g_heap + g_top, 0, n);
    g_top += n;
    return a;
}
static void put64(uintptr_t a, uint64_t v) { memcpy(g_heap + (a - HEAP_BASE), &v, 8); }
static void put32(uintptr_t a, uint32_t v) { memcpy(g_heap + (a - HEAP_BASE), &v, 4); }

#define VT(n) (0x3000000u + 0x100u * (n))
static uintptr_t comp(uint64_t vt, uint32_t flags, uintptr_t parent)
{
    uintptr_t c = alloc(0x100);
    put64(c, vt);
    put64(c + TI_C_PARENT, parent);
    put32(c + TI_C_FLAGS, flags);
    return c;
}
static void kids(uintptr_t c, const uintptr_t *k, int n)
{
    uintptr_t arr = alloc((size_t)(n > 0 ? n : 1) * 8);
    for (int i = 0; i < n; i++) put64(arr + 8 * (uintptr_t)i, k[i]);
    put64(c + TI_C_KIDS, arr);
    put32(c + TI_C_NKIDS, (uint32_t)n);
}

/* the emulator's tree; returns the widget and sets the view and the view manager */
static uintptr_t g_main, g_vtm, g_view, g_w;
static uintptr_t build(int with_widget)
{
    g_top = 0;
    g_reads = 0;
    uintptr_t desk = alloc(0x158);
    g_desk_slot = desk;
    g_desk_slot_ok = 1;
    g_main = comp(VT(1), 0x2427, 0); /* visible, has a peer */
    uintptr_t tops = alloc(8);
    put64(tops, g_main);
    put64(desk + TI_DESK_COMPS, tops);
    put32(desk + TI_DESK_COMPS + 0x10, 1);
    g_vtm = comp(VT(2), 0x22, g_main);
    kids(g_main, &g_vtm, 1);
    g_view = comp(VT(3), 0x2002, g_vtm);
    kids(g_vtm, &g_view, 1);
    uintptr_t k[14];
    for (int i = 0; i < 13; i++) k[i] = comp(VT(10 + i), 0x2, g_view);
    g_w = with_widget ? comp(TI_LINKINFO_VT, 0x18, g_view) : comp(VT(30), 0x18, g_view);
    k[13] = g_w;
    kids(g_view, k, 14);
    return g_w;
}
static void set_flags(uintptr_t c, uint32_t f) { put32(c + TI_C_FLAGS, f); }

static ti_state S;
static void fresh(void) { ti_init(&S, f_read, NULL); }

/* ---- tests ---- */
static void test_fw_tag(void)
{
    CHECK(ti_fw_ok("ep147-9e9454e357389ece") == 1);
    CHECK(ti_fw_ok("ep147-0000000000000000") == 0);
    CHECK(ti_fw_ok("any") == 0);
    CHECK(ti_fw_ok("") == 0);
    CHECK(ti_fw_ok(NULL) == 0);
}

static void test_closed_then_open_then_closed(void)
{
    uintptr_t w = build(1);
    fresh();
    CHECK(ti_poll(&S, 0) == TI_CLOSED); /* found, flag 0x18: not visible */
    CHECK(S.w == w);
    CHECK(S.finds == 1);
    set_flags(w, 0x1a); /* "i" pressed */
    CHECK(ti_poll(&S, 20) == TI_OPEN);
    set_flags(w, 0x18); /* X */
    CHECK(ti_poll(&S, 40) == TI_CLOSED);
    CHECK(S.finds == 1); /* the widget was kept */
}

static void test_a_kept_widget_costs_a_few_reads(void)
{
    build(1);
    fresh();
    ti_poll(&S, 0);
    g_reads = 0;
    ti_poll(&S, 20);
    CHECK(g_reads > 0 && g_reads <= 12);
}

static void test_a_find_reads_a_bounded_number(void)
{
    build(1);
    fresh();
    ti_poll(&S, 0);
    CHECK(g_reads <= 2 * TI_FIND_NODES + 8);
}

static void test_detached_view_is_closed(void)
{
    uintptr_t w = build(1);
    fresh();
    ti_poll(&S, 0);
    set_flags(w, 0x1a);
    put64(g_view + TI_C_PARENT, 0); /* BROWSE: the waveform view hangs off nothing, no peer */
    CHECK(ti_poll(&S, 20) == TI_CLOSED);
}

static void test_hidden_ancestor_is_closed(void)
{
    uintptr_t w = build(1);
    fresh();
    ti_poll(&S, 0);
    set_flags(w, 0x1a);
    set_flags(g_vtm, 0x20); /* visible bit off on the way up */
    CHECK(ti_poll(&S, 20) == TI_CLOSED);
}

static void test_top_without_peer_is_closed(void)
{
    uintptr_t w = build(1);
    fresh();
    ti_poll(&S, 0);
    set_flags(w, 0x1a);
    set_flags(g_main, 0x2426); /* visible, but not on the desktop */
    CHECK(ti_poll(&S, 20) == TI_CLOSED);
}

static void test_unreadable_parent_is_unknown(void)
{
    uintptr_t w = build(1);
    fresh();
    ti_poll(&S, 0);
    set_flags(w, 0x1a);
    put64(g_view + TI_C_PARENT, 0x8); /* not readable */
    CHECK(ti_poll(&S, 20) == TI_UNKNOWN);
}

static void test_not_found_is_unknown_and_waits(void)
{
    build(0);
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    CHECK(S.finds == 1);
    g_reads = 0;
    CHECK(ti_poll(&S, 500) == TI_UNKNOWN);
    CHECK(g_reads == 0); /* no second find within TI_FIND_EVERY_MS */
    CHECK(S.finds == 1);
    CHECK(ti_poll(&S, TI_FIND_EVERY_MS) == TI_UNKNOWN);
    CHECK(S.finds == 2);
}

static void test_found_later_when_the_view_comes(void)
{
    build(1);
    put64(g_vtm + TI_C_KIDS, 0); /* another screen: the view manager holds no waveform view */
    put32(g_vtm + TI_C_NKIDS, 0);
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    kids(g_vtm, &g_view, 1); /* WAVEFORM */
    CHECK(ti_poll(&S, 300) == TI_UNKNOWN); /* still waiting */
    CHECK(ti_poll(&S, 1000) == TI_CLOSED);
}

static void test_widget_gone_finds_again_at_once(void)
{
    uintptr_t w = build(1);
    fresh();
    ti_poll(&S, 0);
    put64(w, VT(40)); /* freed and reused */
    uintptr_t w2 = comp(TI_LINKINFO_VT, 0x1a, g_view); /* a new panel, open */
    uintptr_t k[14];
    for (int i = 0; i < 13; i++) k[i] = comp(VT(10 + i), 0x2, g_view);
    k[13] = w2;
    kids(g_view, k, 14);
    CHECK(ti_poll(&S, 10) == TI_OPEN); /* found again without waiting */
    CHECK(S.w == w2);
    CHECK(S.finds == 2);
}

static void test_widget_gone_and_not_found_is_unknown(void)
{
    uintptr_t w = build(1);
    fresh();
    ti_poll(&S, 0);
    put64(w, VT(40));
    CHECK(ti_poll(&S, 10) == TI_UNKNOWN);
    CHECK(S.w == 0);
}

static void test_no_desktop_is_unknown(void)
{
    build(1);
    g_desk_slot_ok = 0;
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    build(1);
    g_desk_slot = 0; /* Desktop not made yet */
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    build(1);
    g_desk_slot = HEAP_BASE + 4; /* misaligned */
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
}

static void test_too_deep_is_not_found(void)
{
    build(1);
    uintptr_t mid = comp(VT(50), 0x2, g_view); /* the widget one level deeper than TI_FIND_DEPTH */
    put64(g_w + TI_C_PARENT, mid);
    kids(mid, &g_w, 1);
    kids(g_view, &mid, 1);
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
}

static void test_absurd_counts_are_bounded(void)
{
    build(1);
    uintptr_t desk = g_desk_slot;
    put32(desk + TI_DESK_COMPS + 0x10, 100000); /* tops */
    fresh();
    g_reads = 0;
    ti_poll(&S, 0); /* the first top still holds the widget */
    CHECK(S.w == g_w);
    CHECK(g_reads <= 2 * TI_FIND_NODES + 8 + TI_FIND_TOPS);
    build(1);
    put32(g_view + TI_C_NKIDS, 0xffffffffu); /* -1 children */
    fresh();
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    build(1);
    put32(g_view + TI_C_NKIDS, 1u << 30);
    fresh();
    g_reads = 0;
    ti_poll(&S, 0);
    CHECK(g_reads <= 2 * TI_FIND_NODES + 8 + TI_FIND_TOPS);
}

static void test_wide_tree_stops_at_the_node_budget(void)
{
    build(1);
    /* 300 children before the view manager's real one: the find gives up before reaching the widget */
    uintptr_t *k = calloc(TI_FIND_KIDS, sizeof *k);
    for (int i = 0; i < TI_FIND_KIDS - 1; i++) {
        k[i] = comp(VT(60), 0x2, g_main);
        uintptr_t kk[TI_FIND_KIDS];
        for (int j = 0; j < TI_FIND_KIDS; j++) kk[j] = comp(VT(61), 0x2, k[i]);
        kids(k[i], kk, TI_FIND_KIDS);
    }
    k[TI_FIND_KIDS - 1] = g_vtm;
    kids(g_main, k, TI_FIND_KIDS);
    free(k);
    fresh();
    g_reads = 0;
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    CHECK(g_reads <= 2 * TI_FIND_NODES + 8 + TI_FIND_TOPS);
}

static void test_bad_kid_pointers_are_skipped(void)
{
    build(1);
    uintptr_t k[16];
    k[0] = 0;
    k[1] = 0x8;
    k[2] = HEAP_BASE + 3;          /* misaligned */
    k[3] = 0xdead0000beef0000ull;  /* not readable */
    for (int i = 4; i < 15; i++) k[i] = comp(VT(10 + i), 0x2, g_view);
    k[15] = g_w;
    kids(g_view, k, 16);
    fresh();
    CHECK(ti_poll(&S, 0) == TI_CLOSED);
    CHECK(S.w == g_w);
}

static void test_no_reader_is_unknown(void)
{
    build(1);
    ti_init(&S, NULL, NULL);
    CHECK(ti_poll(&S, 0) == TI_UNKNOWN);
    CHECK(ti_poll(&S, 5000) == TI_UNKNOWN);
}

static void test_real_reader(void)
{
    int fd = ti_open_mem();
    if (fd < 0) { /* no /proc/self/mem here (the Mac): the reader says unreadable */
        unsigned char b[8];
        int bad = -1;
        CHECK(ti_mem_read(&bad, (uintptr_t)b, b, sizeof b) == -1);
        return;
    }
    uint64_t v = 0x1122334455667788ull, got = 0;
    CHECK(ti_mem_read(&fd, (uintptr_t)&v, &got, 8) == 0);
    CHECK(got == v);
    CHECK(ti_mem_read(&fd, 0x8, &got, 8) == -1); /* page zero: an error, not a fault */
    close(fd);
}

/* ---- the watcher: the thread that polls, and the word tick reads ---- */
static ti_watch W;

static void test_watch_publishes_each_step(void)
{
    uintptr_t w = build(1);
    ti_watch_init(&W, f_read, NULL);
    CHECK(ti_watch_get(&W) == TI_UNKNOWN); /* nothing read yet */
    CHECK(ti_watch_finds(&W) == 0);
    CHECK(ti_watch_step(&W, 0) == TI_CLOSED);
    CHECK(ti_watch_get(&W) == TI_CLOSED);
    CHECK(ti_watch_finds(&W) == 1);
    CHECK(ti_watch_since(&W) == 0);
    CHECK(ti_watch_changes(&W) == 0);
    ti_watch_step(&W, 30); /* still closed */
    CHECK(ti_watch_last(&W) == 30);
    set_flags(w, 0x1a);
    CHECK(ti_watch_step(&W, 80) == TI_OPEN);
    CHECK(ti_watch_get(&W) == TI_OPEN);
    CHECK(ti_watch_since(&W) == 30); /* the last look that still saw it closed */
    CHECK(ti_watch_changes(&W) == 1);
    ti_watch_step(&W, 130);
    CHECK(ti_watch_since(&W) == 30); /* no change, no new time */
    CHECK(ti_watch_changes(&W) == 1);
    set_flags(w, 0x18);
    ti_watch_step(&W, 500); /* a late look (the thread was held up) */
    CHECK(ti_watch_get(&W) == TI_CLOSED);
    CHECK(ti_watch_since(&W) == 130);
    CHECK(ti_watch_changes(&W) == 2);
    CHECK(ti_watch_last(&W) == 500);
    CHECK(ti_watch_finds(&W) == 1);
}

static void test_watch_unknown_without_a_reader(void)
{
    build(1);
    ti_watch_init(&W, NULL, NULL);
    CHECK(ti_watch_step(&W, 0) == TI_UNKNOWN);
    CHECK(ti_watch_get(&W) == TI_UNKNOWN);
}

static void test_watch_thread_runs_and_stops(void)
{
    uintptr_t w = build(1);
    set_flags(w, 0x1a); /* open before the thread starts: nothing changes while it runs */
    ti_watch_init(&W, f_read, NULL);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, ti_watch_run, &W) == 0);
    const struct timespec ms = { 0, 1000 * 1000 };
    for (int i = 0; i < 2000 && ti_watch_get(&W) == TI_UNKNOWN; i++) nanosleep(&ms, NULL);
    CHECK(ti_watch_get(&W) == TI_OPEN);
    ti_watch_stop(&W);
    CHECK(pthread_join(th, NULL) == 0); /* it ends at its next turn */
}

static void test_watch_open_real(void)
{
    ti_watch rw;
    if (ti_watch_open(&rw) != 0) { /* no /proc/self/mem (the Mac) */
        CHECK(rw.fd == -1);
        CHECK(ti_watch_get(&rw) == TI_UNKNOWN);
        return;
    }
    CHECK(rw.fd >= 0);
    CHECK(ti_watch_step(&rw, 0) == TI_UNKNOWN); /* this test program has no Desktop at that address */
    close(rw.fd);
}

int main(void)
{
    test_fw_tag();
    test_closed_then_open_then_closed();
    test_a_kept_widget_costs_a_few_reads();
    test_a_find_reads_a_bounded_number();
    test_detached_view_is_closed();
    test_hidden_ancestor_is_closed();
    test_top_without_peer_is_closed();
    test_unreadable_parent_is_unknown();
    test_not_found_is_unknown_and_waits();
    test_found_later_when_the_view_comes();
    test_widget_gone_finds_again_at_once();
    test_widget_gone_and_not_found_is_unknown();
    test_no_desktop_is_unknown();
    test_too_deep_is_not_found();
    test_absurd_counts_are_bounded();
    test_wide_tree_stops_at_the_node_budget();
    test_bad_kid_pointers_are_skipped();
    test_no_reader_is_unknown();
    test_real_reader();
    test_watch_publishes_each_step();
    test_watch_unknown_without_a_reader();
    test_watch_thread_runs_and_stops();
    test_watch_open_real();
    printf("test_trackinfo: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
