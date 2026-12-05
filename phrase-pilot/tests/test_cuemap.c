/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests of cuemap.c: the hot cue positions of a deck. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../cuemap.h"
#include "../tunables.h"

static int checks, fails;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); } } while (0)

static cue_map M;
static uint32_t G[100];

static void setup(void)
{
    cm_reset(&M);
    for (int i = 0; i < 100; i++) G[i] = 40u + 500u * (uint32_t)i;
}

static void test_cm_file(void)
{
    uint32_t ms[8] = { 6040, 0, 10040 }; cm_load_file(&M, 0x05, ms); double p;
    CHECK(cm_pos(&M, 0, &p) == 1 && p == 6040.0 && cm_pos(&M, 1, &p) == 0 && cm_pos(&M, 2, &p) == 1);
}
static void test_cm_led_learn_and_forget(void)
{
    CHECK(cm_led(&M, 0x00) == 0);                      /* baseline */
    CHECK(cm_led(&M, 0x02) == 0x02);                   /* pad 2 went lit */
    cm_learn(&M, 1, 8000.0); double p; CHECK(cm_pos(&M, 1, &p) == 1 && p == 8000.0);
    CHECK(cm_led(&M, 0x00) == (0x02 << 8) && cm_pos(&M, 1, &p) == 0); /* dark: forgotten */
}
static void test_cm_baseline_after_lost(void)
{
    cm_led(&M, 0x00); cm_led_lost(&M);
    CHECK(cm_led(&M, 0xff) == 0);                      /* another deck's pads came into view: no learning */
}
static void test_cm_file_wins_over_live(void)
{
    cm_led(&M, 0); cm_led(&M, 0x01); cm_learn(&M, 0, 6100.0);
    uint32_t ms[8] = { 6040 }; cm_load_file(&M, 0x01, ms); double p;
    CHECK(cm_pos(&M, 0, &p) == 1 && p == 6040.0);
    cm_forget(&M, 0); CHECK(cm_pos(&M, 0, &p) == 0);
}
static void test_cm_file_replaced(void)       /* final review E: a re-read replaces the file part */
{
    uint32_t ms[8] = { 6040, 7040 }; cm_load_file(&M, 0x03, ms); double p;
    cm_load_file(&M, 0x01, ms);
    CHECK(cm_pos(&M, 0, &p) == 1 && cm_pos(&M, 1, &p) == 0);
}
static void test_cm_file_drops_live(void)     /* final review E: a pad in the file is the file's; its live entry goes */
{
    cm_led(&M, 0); cm_led(&M, 0x02); cm_learn(&M, 1, 7100.0);
    uint32_t ms[8] = { 0, 7040 }; cm_load_file(&M, 0x02, ms); double p;
    CHECK(cm_pos(&M, 1, &p) == 1 && p == 7040.0);
    cm_load_file(&M, 0x00, ms);                        /* a later read no longer has it: nothing is left of it */
    CHECK(cm_pos(&M, 1, &p) == 0);
}
static void test_cm_live_pos(void)            /* grid 40 + 500 ms per beat */
{
    CHECK(cm_live_pos(8030.0, 1, 1.0, 1030, 1000, 0, G, 100) == 8000.0);
    CHECK(cm_live_pos(8030.0, 1, 1.5, 1020, 1000, 0, G, 100) == 8000.0);   /* final review E: 20 ms at 1.5 times */
    CHECK(cm_live_pos(8030.0, 0, 1.0, 1030, 1000, 0, G, 100) == 8030.0);
    CHECK(cm_live_pos(8030.0, 1, 1.0, 1030, 1000, 1, G, 100) == 8040.0);   /* nearest beat (beat 17) */
    CHECK(isnan(cm_live_pos(8030.0, 1, 1.0, 1600, 1000, 0, G, 100)));       /* the press is older than CM_LEARN_MS */
}

typedef void (*test_fn)(void);
int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_cm_file", test_cm_file },
        { "test_cm_led_learn_and_forget", test_cm_led_learn_and_forget },
        { "test_cm_baseline_after_lost", test_cm_baseline_after_lost },
        { "test_cm_file_wins_over_live", test_cm_file_wins_over_live },
        { "test_cm_file_replaced", test_cm_file_replaced },
        { "test_cm_file_drops_live", test_cm_file_drops_live },
        { "test_cm_live_pos", test_cm_live_pos },
    };
    const int n = (int)(sizeof tests / sizeof tests[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        int before = fails;
        setup();
        tests[i].fn();
        if (fails != before) { fprintf(stderr, "FAIL: %s\n", tests[i].name); bad++; }
    }
    printf("test_cuemap: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
