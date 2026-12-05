/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for unitscan.c against a fake memory (arrays mapped at chosen addresses). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deckjump.h"
#include "deckstart.h"
#include "unitscan.h"
#include "hotcue.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

#define BLK 0x10000u

typedef struct { uintptr_t base; size_t size; unsigned char *mem; } region;
static region reg[16];
static int nreg;
static int nreads;
static int budget = -1; /* rd calls allowed in the current test; -1 = unlimited */
static uint64_t bytes_read;

static unsigned char *map(uintptr_t base, size_t size)
{
    reg[nreg].base = base;
    reg[nreg].size = size;
    reg[nreg].mem = calloc(1, size);
    return reg[nreg++].mem;
}
static void reset(void)
{
    for (int i = 0; i < nreg; i++) free(reg[i].mem);
    nreg = 0;
    nreads = 0;
    budget = -1;
    bytes_read = 0;
}
static int fake_rd(void *ctx, uintptr_t addr, void *buf, size_t n)
{
    (void)ctx;
    nreads++;
    bytes_read += n;
    if (budget >= 0 && nreads > budget) {
        fprintf(stderr, "rd call budget %d exceeded: the scan spins\n", budget);
        exit(1);
    }
    for (int i = 0; i < nreg; i++)
        if (addr >= reg[i].base && addr - reg[i].base < reg[i].size && n <= reg[i].base + reg[i].size - addr) {
            memcpy(buf, reg[i].mem + (addr - reg[i].base), n);
            return 0;
        }
    return -1;
}
static unsigned char *at(uintptr_t addr)
{
    for (int i = 0; i < nreg; i++)
        if (addr >= reg[i].base && addr - reg[i].base < reg[i].size) return reg[i].mem + (addr - reg[i].base);
    abort();
}
static void put64(uintptr_t addr, uint64_t v) { memcpy(at(addr), &v, 8); }
static void put32(uintptr_t addr, uint32_t v) { memcpy(at(addr), &v, 4); }

/* the objects a unit points at live in "other" memory */
#define OTHER 0x70000000u
static uintptr_t next_obj;
/* a well-formed unit at U with deck id id; the facade is returned */
static uintptr_t make_unit(uintptr_t u, uint32_t id)
{
    uintptr_t set = next_obj, fac = next_obj + 0x100, proc = next_obj + 0x200;
    next_obj += 0x2000;
    put64(u, FW_UNIT_VT);
    put64(u + FW_UNIT_SET, set);
    put64(u + FW_UNIT_PROC, proc);
    put64(set + FW_SET_FACADE, fac);
    put64(fac, FW_FACADE_VT);
    put32(proc + FW_PROC_DECK, id);
    return fac;
}
static void setup(void)
{
    reset();
    map(OTHER, 0x40000);
    next_obj = OTHER + 0x1000;
}

static void test_parse(void)
{
    const char *t =
        "00400000-00500000 r-xp 00000000 08:01 100 /usr/bin/deck\n"
        "00600000-00700000 rw-p 00100000 08:01 100 /usr/bin/deck\n"
        "01000000-01100000 rw-p 00000000 00:00 0                                  [heap]\n"
        "7f000000-7f100000 rw-p 00000000 00:00 0 \n"
        "7f200000-7f300000 r--p 00000000 00:00 0 \n"
        "7ff00000-7ff80000 rw-p 00000000 00:00 0                                  [stack]\n"
        "7ffa0000-7ffa4000 rw-p 00000000 00:00 0                                  [vvar]\n"
        "7ffb0000-7ffb4000 rw-s 00000000 00:00 0 \n"
        "7ffc0000-7ffc4000 rwxp 00000000 00:00 0 \n";
    us_range r[8];
    int n = us_parse_maps(t, r, 8);
    CHECK(n == 3);
    if (n == 3) {
        CHECK(r[0].lo == 0x01000000 && r[0].hi == 0x01100000);
        CHECK(r[1].lo == 0x7f000000 && r[1].hi == 0x7f100000);
        CHECK(r[2].lo == 0x7ffc0000 && r[2].hi == 0x7ffc4000);
    }
    CHECK(us_parse_maps(t, r, 1) == 1);
    CHECK(us_parse_maps("", r, 8) == 0);
    /* text cut at the buffer's end: a last line without its newline is dropped */
    const char *cut =
        "7f000000-7f100000 rw-p 00000000 00:00 0 \n"
        "7f200000-7f300000 rw-p 00000000 00:00 0 ";
    CHECK(us_parse_maps(cut, r, 8) == 1);
    CHECK(us_parse_maps("7f000000-7f100000 rw-p 00000000 00:00 0 \n7f20", r, 8) == 1);
    CHECK(us_parse_maps("7f000000-7f100000 rw-p 00000000 00:00 0", r, 8) == 0);
    /* a named anonymous mapping is not scanned */
    CHECK(us_parse_maps("7f000000-7f100000 rw-p 00000000 00:00 0 [anon:scudo]\n", r, 8) == 0);
}

static void test_two_units(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, 2 * BLK);
    uintptr_t f0 = make_unit(base + 0x1000, 0), f1 = make_unit(base + 0x5008, 1);
    us_range r = { base, base + 2 * BLK, 0 };
    void *out[4];
    us_stats st;
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, &st) == 2);
    CHECK(out[0] == (void *)f0 && out[1] == (void *)f1 && !out[2] && !out[3]);
    CHECK(st.ranges == 1 && st.bytes == 2 * BLK && st.candidates == 2);
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, NULL) == 2); /* stats are optional */
}

static void test_rejects(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, BLK);
    /* set pointer 0 */
    uintptr_t u = base + 0x100;
    make_unit(u, 0);
    put64(u + FW_UNIT_SET, 0);
    /* facade with another first word */
    u = base + 0x1000;
    uintptr_t f = make_unit(u, 1);
    put64(f, 0x1234);
    /* deck id 7 */
    u = base + 0x2000;
    make_unit(u, 7);
    /* unreadable processor pointer */
    u = base + 0x3000;
    make_unit(u, 2);
    put64(u + FW_UNIT_PROC, 0x5000000000ull);
    /* null processor pointer */
    u = base + 0x4000;
    make_unit(u, 3);
    put64(u + FW_UNIT_PROC, 0);
    /* null facade */
    u = base + 0x5000;
    make_unit(u, 3);
    put64(u + FW_UNIT_SET, next_obj + 0x800); /* a set whose facade pointer is 0 */
    /* unreadable set pointer */
    u = base + 0x6000;
    make_unit(u, 0);
    put64(u + FW_UNIT_SET, 0x6000000000ull);
    us_range r = { base, base + BLK, 0 };
    void *out[4];
    us_stats st;
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, &st) == 0);
    CHECK(!out[0] && !out[1] && !out[2] && !out[3]);
    CHECK(st.candidates == 7);
}

static void test_duplicate(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, BLK);
    make_unit(base + 0x1000, 0);
    make_unit(base + 0x2000, 0);
    uintptr_t f1 = make_unit(base + 0x3000, 1);
    us_range r = { base, base + BLK, 0 };
    void *out[4];
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, NULL) == 1);
    CHECK(!out[0] && out[1] == (void *)f1);
}

static void test_blocks(void)
{
    setup();
    uintptr_t base = 0x10000000;
    /* blocks 0 and 1 contiguous, block 2 missing, block 3 present */
    map(base, 2 * BLK);
    map(base + 3 * BLK, BLK);
    /* unit whose vtable word is the last word of block 0; its fields are in block 1 */
    uintptr_t f0 = make_unit(base + BLK - 8, 0);
    uintptr_t f1 = make_unit(base + 3 * BLK + 0x40, 1);
    us_range r = { base, base + 4 * BLK, 0 };
    void *out[4];
    us_stats st;
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, &st) == 2);
    CHECK(out[0] == (void *)f0 && out[1] == (void *)f1);
    CHECK(st.bytes == 4 * BLK);
}

static void test_alignment(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, BLK);
    uintptr_t u = base + 0x1004; /* vtable word at a non-multiple of 8 */
    make_unit(u, 0);
    us_range r = { base, base + BLK, 0 };
    void *out[4];
    us_stats st;
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, &st) == 0 && !out[0]);
    CHECK(st.candidates == 0);
}

static void test_skips_huge_and_linear(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, 8 * BLK);
    make_unit(base + 0x100, 2);
    us_range r[2] = { { 0x200000000ull, 0x200000000ull + (2ull << 30), 0 }, { base, base + 8 * BLK, 0 } };
    void *out[4];
    us_stats st;
    nreads = 0;
    CHECK(us_scan(fake_rd, NULL, r, 2, out, &st) == 1 && out[2]);
    CHECK(st.ranges == 1 && st.bytes == 8 * BLK);
    CHECK(nreads == 8 + 5); /* 8 blocks once each, then the 5 reads of the one candidate */
    CHECK(us_scan(fake_rd, NULL, r, 0, out, &st) == 0 && st.ranges == 0);
}

static void test_wrap(void)
{
    void *out[4];
    us_stats st;
    /* a range ending at the top of the address space */
    setup();
    budget = 10;
    us_range r1 = { UINTPTR_MAX - 2 * BLK + 1, UINTPTR_MAX, 0 };
    CHECK(us_scan(fake_rd, NULL, &r1, 1, out, &st) == 0);
    CHECK(nreads <= 3 && st.ranges == 1 && st.bytes <= 2 * BLK);
    /* lo so near the top that rounding up would wrap to 0 */
    setup();
    budget = 10;
    us_range r2 = { UINTPTR_MAX - 3, UINTPTR_MAX, 0 };
    CHECK(us_scan(fake_rd, NULL, &r2, 1, out, &st) == 0);
    CHECK(nreads == 0 && st.ranges == 0);
    /* unaligned lo and hi: the scan covers only the aligned words inside */
    setup();
    budget = 10;
    uintptr_t base = 0x10000000;
    map(base, BLK);
    uintptr_t f = make_unit(base + 8, 1);
    us_range r3 = { base + 3, base + 0x1000 + 5, 0 };
    CHECK(us_scan(fake_rd, NULL, &r3, 1, out, &st) == 1 && out[1] == (void *)f);
    CHECK(st.bytes == 0x1000 - 8 && nreads == 1 + 5);
    /* a real mapping at the very top: the last candidate's field addresses would wrap */
    setup();
    budget = 10;
    map(UINTPTR_MAX - BLK + 1, BLK);
    put64(UINTPTR_MAX - 0xf, FW_UNIT_VT);
    us_range r4 = { UINTPTR_MAX - BLK + 1, UINTPTR_MAX, 0 };
    CHECK(us_scan(fake_rd, NULL, &r4, 1, out, &st) == 0);
    CHECK(st.candidates == 1 && nreads == 1);
    /* a set pointer whose facade slot would wrap, then a processor pointer whose id slot would */
    setup();
    budget = 20;
    map(base, BLK);
    uintptr_t u = base + 0x100;
    make_unit(u, 0);
    put64(u + FW_UNIT_SET, UINTPTR_MAX - 0x10);
    CHECK(us_scan(fake_rd, NULL, &(us_range){ base, base + BLK, 0 }, 1, out, &st) == 0);
    CHECK(st.candidates == 1 && nreads == 1 + 1);
    setup();
    budget = 20;
    map(base, BLK);
    make_unit(base + 0x100, 0);
    put64(base + 0x100 + FW_UNIT_PROC, UINTPTR_MAX - 4);
    CHECK(us_scan(fake_rd, NULL, &(us_range){ base, base + BLK, 0 }, 1, out, &st) == 0);
    CHECK(st.candidates == 1 && nreads == 1 + 4);
}

static void test_total_cap(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, 8 * BLK);
    uintptr_t f1 = make_unit(base + BLK + 0x40, 1);
    make_unit(base + 5 * BLK + 0x40, 2);
    us_range r = { base, base + 8 * BLK, 0 };
    void *out[4];
    us_stats st;
    budget = 60;
    CHECK(us_scan_cap(fake_rd, NULL, &r, 1, out, &st, 3 * BLK) == 1);
    CHECK(out[1] == (void *)f1 && !out[2]);
    CHECK(st.capped == 1 && st.bytes == 3 * BLK);
    /* no cap hit: capped stays 0 */
    CHECK(us_scan(fake_rd, NULL, &r, 1, out, &st) == 2);
    CHECK(st.capped == 0 && st.bytes == 8 * BLK);
    /* a cap exactly the size of the scan is not "capped" */
    CHECK(us_scan_cap(fake_rd, NULL, &r, 1, out, &st, 8 * BLK) == 2 && st.capped == 0);
}

/* D-A (run 2): the deck's 276 thread stacks (8 MiB each, a 4 KiB guard before) are over half of the
 * 4150 MiB of anonymous rw memory and cannot hold the unit objects; the units were in a 3 or 5 MiB range
 * after ~4 GiB of other ranges, so the 2 GiB cap stopped the scan before them. Ranges that look like a
 * stack are kept (a real deck's unit range could look like one) and marked, to be scanned last. */
static void test_parse_marks_thread_stacks(void)
{
    const char *t =
        "7f000000-7f001000 ---p 00000000 00:00 0 \n"
        "7f001000-7f801000 rw-p 00000000 00:00 0 \n"           /* guard + 8 MiB: stack-like, marked */
        "7f801000-7fb01000 rw-p 00000000 00:00 0 \n"           /* right after a stack, no guard: plain */
        "7fc00000-7fc01000 ---p 00000000 00:00 0 \n"
        "7fc01000-7fd01000 rw-p 00000000 00:00 0 \n"           /* guard + 1 MiB: not 4..8 MiB, plain */
        "7fe00000-7fe01000 ---p 00000000 00:00 0 \n"
        "7fe01000-8fe01000 rw-p 00000000 00:00 0 \n"           /* guard + 256 MiB: plain */
        "90000000-90010000 ---p 00000000 00:00 0 \n"
        "90010000-90810000 rw-p 00000000 00:00 0 \n"           /* 64 KiB guard + 8 MiB: stack-like */
        "91000000-91020000 ---p 00000000 00:00 0 \n"
        "91020000-91820000 rw-p 00000000 00:00 0 \n"           /* 128 KiB is not a guard: plain */
        "92000000-92001000 ---p 00000000 00:00 0 /lib/x.so\n"
        "92001000-92801000 rw-p 00000000 00:00 0 \n"           /* the guard is a file mapping: plain */
        "93000000-93001000 ---p 00000000 00:00 0 \n"
        "93100000-93900000 rw-p 00000000 00:00 0 \n"           /* a gap after the guard: plain */
        "94001000-94801000 rw-p 00000000 00:00 0 \n";          /* 8 MiB without a guard: plain */
    us_range r[16];
    int n = us_parse_maps(t, r, 16);
    CHECK(n == 9);
    if (n == 9) {
        static const uintptr_t lo[9] = { 0x7f001000, 0x7f801000, 0x7fc01000, 0x7fe01000, 0x90010000,
                                         0x91020000, 0x92001000, 0x93100000, 0x94001000 };
        static const int stack[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 0 };
        for (int i = 0; i < 9; i++) CHECK(r[i].lo == lo[i] && r[i].stack == stack[i]);
    }
}

/* a unit in a stack-like range is found when the cap allows */
static void test_unit_in_stack_like_range(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, 4 * BLK);
    uintptr_t f2 = make_unit(base + 0x40, 2);
    us_range r = { base, base + 4 * BLK, 1 };
    void *out[4];
    us_stats st;
    CHECK(us_scan_cap(fake_rd, NULL, &r, 1, out, &st, 100 * BLK) == 1 && out[2] == (void *)f2);
    CHECK(st.capped == 0 && st.ranges == 1);
}

/* stack-like ranges go after every plain range, however small they are: here they would take the whole cap */
static void test_stack_like_ranges_last(void)
{
    setup();
    uintptr_t plain = 0x30000000, stk = 0x10000000;
    us_range r[6];
    for (int i = 0; i < 5; i++) { /* stack-like, one block each, first in the list */
        map(stk + (uintptr_t)i * 0x100000, BLK);
        r[i] = (us_range){ stk + (uintptr_t)i * 0x100000, stk + (uintptr_t)i * 0x100000 + BLK, 1 };
    }
    map(plain, 4 * BLK);
    uintptr_t f1 = make_unit(plain + 3 * BLK + 0x40, 1);
    r[5] = (us_range){ plain, plain + 4 * BLK, 0 };
    void *out[4];
    us_stats st;
    CHECK(us_scan_cap(fake_rd, NULL, r, 6, out, &st, 4 * BLK) == 1 && out[1] == (void *)f1);
    CHECK(st.capped == 1 && st.bytes == 4 * BLK && st.ranges == 2);
    /* with room for all of them the stack-like ones are walked too, smallest first among themselves */
    CHECK(us_scan_cap(fake_rd, NULL, r, 6, out, &st, 100 * BLK) == 1);
    CHECK(st.capped == 0 && st.ranges == 6 && st.bytes == 9 * BLK);
}

static void test_negative_nr(void)
{
    setup();
    uintptr_t base = 0x10000000;
    map(base, BLK);
    make_unit(base + 0x40, 0);
    us_range r = { base, base + BLK, 0 };
    void *out[4] = { (void *)1, (void *)1, (void *)1, (void *)1 };
    us_stats st;
    budget = 0;
    nreads = 0;
    CHECK(us_scan_cap(fake_rd, NULL, &r, -1, out, &st, 100 * BLK) == 0);
    CHECK(!out[0] && !out[1] && !out[2] && !out[3]);
    CHECK(nreads == 0 && st.ranges == 0 && st.bytes == 0 && st.capped == 0);
    CHECK(us_scan(fake_rd, NULL, &r, -5, out, NULL) == 0);
}

static void test_small_ranges_first(void)
{
    setup();
    /* 12 big ranges of 8 blocks without units, then a one-block range with the units: the cap (4 blocks)
     * is spent long before the units' range if the scan keeps the list's order */
    uintptr_t big = 0x10000000, small = 0x30000000;
    us_range r[13];
    for (int i = 0; i < 12; i++) {
        map(big + (uintptr_t)i * 0x100000, 8 * BLK);
        r[i] = (us_range){ big + (uintptr_t)i * 0x100000, big + (uintptr_t)i * 0x100000 + 8 * BLK, 0 };
    }
    map(small, BLK);
    uintptr_t f0 = make_unit(small + 0x40, 0), f3 = make_unit(small + 0x4000, 3);
    r[12] = (us_range){ small, small + BLK, 0 };
    void *out[4];
    us_stats st;
    CHECK(us_scan_cap(fake_rd, NULL, r, 13, out, &st, 4 * BLK) == 2);
    CHECK(out[0] == (void *)f0 && out[3] == (void *)f3 && !out[1] && !out[2]);
    CHECK(st.candidates == 2 && st.capped == 1 && st.bytes == 4 * BLK);
    /* the same ranges in the opposite order give the same answer */
    us_range q[13];
    for (int i = 0; i < 13; i++) q[i] = r[12 - i];
    CHECK(us_scan_cap(fake_rd, NULL, q, 13, out, &st, 4 * BLK) == 2 && out[0] == (void *)f0 && out[3] == (void *)f3);
    /* with room for everything the scan walks everything and is not capped */
    CHECK(us_scan_cap(fake_rd, NULL, r, 13, out, &st, 100 * BLK) == 2);
    CHECK(st.capped == 0 && st.bytes == 12 * 8 * BLK + BLK && st.ranges == 13);
    /* a unit inside a big range is still found when there is room (the biggest ranges go last) */
    uintptr_t f1 = make_unit(big + 3 * 0x100000 + 5 * BLK + 0x40, 1);
    CHECK(us_scan_cap(fake_rd, NULL, r, 13, out, &st, 100 * BLK) == 3 && out[1] == (void *)f1);
}

/* the play/pause facade of a unit: [set + 0x38], its first word the PlayPauseControlFacade vtable */
static uintptr_t add_play(uintptr_t u, uint32_t vt_ok)
{
    uint64_t set;
    memcpy(&set, at(u + FW_UNIT_SET), 8);
    uintptr_t pf = (uintptr_t)(set + 0x400);
    put64(set + FW_SET_PLAYPAUSE, pf);
    put64(pf, vt_ok ? FW_PLAYPAUSE_VT : 0x1234);
    return pf;
}
static void test_unit_scan_play_facades(void)
{
    setup();
    CHECK(FW_SET_PLAYPAUSE == 0x38 && FW_PLAYPAUSE_VT == 0x2bce368u);
    uintptr_t base = 0x10000000;
    map(base, 2 * BLK);
    uintptr_t u0 = base + 0x1000, u1 = base + 0x5008, u2 = base + 0x9000;
    uintptr_t f0 = make_unit(u0, 0), f1 = make_unit(u1, 1), f2 = make_unit(u2, 2);
    uintptr_t p0 = add_play(u0, 1), p2 = add_play(u2, 0); /* deck 2's play facade has the wrong vtable; deck 1 has none */
    us_range r = { base, base + 2 * BLK, 0 };
    void *jump[4], *play[4];
    us_stats st;
    CHECK(us_scan_play(fake_rd, NULL, &r, 1, jump, play, &st, US_TOTAL_CAP) == 3);
    CHECK(jump[0] == (void *)f0 && jump[1] == (void *)f1 && jump[2] == (void *)f2 && !jump[3]);
    CHECK(play[0] == (void *)p0); /* play[i] == [set + 0x38] */
    CHECK(!play[1] && !play[2] && !play[3]); /* none; a vtable that is not the play/pause one; no unit */
    (void)p2;
    /* the play pointer is optional, and us_scan is the same without it */
    CHECK(us_scan_play(fake_rd, NULL, &r, 1, jump, NULL, NULL, US_TOTAL_CAP) == 3 && jump[0] == (void *)f0);
    /* a deck claimed by two units: no jump and no play facade for it */
    uintptr_t u0b = base + 0x7000;
    make_unit(u0b, 0);
    add_play(u0b, 1);
    CHECK(us_scan_play(fake_rd, NULL, &r, 1, jump, play, &st, US_TOTAL_CAP) == 2 && !jump[0] && !play[0] && jump[1] && jump[2]);
}

/* design 3.11: the cue facade of a unit: [set + 0x40], its first word the CueLoopControlFacade vtable */
static uintptr_t add_cue(uintptr_t u, uint32_t vt_ok)
{
    uint64_t set;
    memcpy(&set, at(u + FW_UNIT_SET), 8);
    uintptr_t cf = (uintptr_t)(set + 0x500);
    put64(set + FW_SET_CUECTL, cf);
    put64(cf, vt_ok ? FW_CUECTL_VT : 0x1234);
    return cf;
}
static void test_unit_scan_cue_facades(void)
{
    setup();
    CHECK(FW_SET_CUECTL == 0x40 && FW_CUECTL_VT == 0x2bc8128u);
    uintptr_t base = 0x10000000;
    map(base, 2 * BLK);
    uintptr_t u0 = base + 0x1000, u1 = base + 0x5008, u2 = base + 0x9000;
    uintptr_t f0 = make_unit(u0, 0);
    make_unit(u1, 1);
    make_unit(u2, 2);
    uintptr_t p0 = add_play(u0, 1), c0 = add_cue(u0, 1);
    add_cue(u2, 0); /* deck 2's cue facade has the wrong vtable; deck 1 has none */
    us_range r = { base, base + 2 * BLK, 0 };
    void *jump[4], *play[4], *cue[4];
    us_stats st;
    CHECK(us_scan_full(fake_rd, NULL, &r, 1, jump, play, cue, &st, US_TOTAL_CAP) == 3);
    CHECK(jump[0] == (void *)f0 && play[0] == (void *)p0 && cue[0] == (void *)c0);
    CHECK(!cue[1] && !cue[2] && !cue[3]);
    /* a deck claimed by two units: no facade of any kind for it */
    uintptr_t u0b = base + 0x7000;
    make_unit(u0b, 0);
    add_cue(u0b, 1);
    CHECK(us_scan_full(fake_rd, NULL, &r, 1, jump, play, cue, &st, US_TOTAL_CAP) == 2 && !jump[0] && !play[0] && !cue[0]);
}

static void test_real(void)
{
    void *out[4], *play[4], *cue[4];
    us_stats st;
    int n = unit_scan(out, play, cue, &st);
    CHECK(n == 0 && !out[0] && !out[1] && !out[2] && !out[3]); /* no unit in a test process */
    CHECK(!play[0] && !play[1] && !play[2] && !play[3]);
    CHECK(!cue[0] && !cue[1] && !cue[2] && !cue[3]);
}

int main(void)
{
    test_parse();
    test_two_units();
    test_rejects();
    test_duplicate();
    test_blocks();
    test_alignment();
    test_skips_huge_and_linear();
    test_wrap();
    test_total_cap();
    test_parse_marks_thread_stacks();
    test_unit_in_stack_like_range();
    test_stack_like_ranges_last();
    test_negative_nr();
    test_small_ranges_first();
    test_unit_scan_play_facades();
    test_unit_scan_cue_facades();
    test_real();
    reset();
    if (fails) {
        fprintf(stderr, "%d check(s) failed\n", fails);
        return 1;
    }
    printf("test_unitscan: ok\n");
    return 0;
}
