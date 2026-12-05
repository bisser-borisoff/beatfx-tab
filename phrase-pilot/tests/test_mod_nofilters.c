/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The mod on a core that lacks frame_filter and row_lookup (and, in the second test, the Mod Menu
 * rows as well: the SDK's harness is such a core). init must still return 0, the decks must still
 * have their counts, and nothing may crash when no loop event ever comes. */
#include "mod_fake.h"

static void start_with(int norows)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(1.0)); /* both play at beat 1: 64 beats to the change on both */
    deck_da(1, 1, DA_MS(1.0));
    fake_core(&g_core, 1, norows);
    M = az_mod_v1_entry();
    CHECK(M->init(&g_core) == 0);
    led_send_base();
    CHECK(g_ffn == NULL && g_fmask == 0 && g_ffn2 == NULL); /* nothing registered */
    CHECK(log_count("no frame filter") == 1);
}

static void test_mod_nofilters(void)
{
    start_with(0);
    CHECK(g_nrows == 6); /* the rows are still there: Phrase Pilot, its four settings and Status (1.1.0) */
    CHECK(g_nsurf == 4);
    CHECK(until(both_valid));
    deck_view v0, v1;
    CHECK(view_of(0, &v0) && view_of(1, &v1));
    CHECK(vbeats(&v0) == 64 && vbeats(&v1) == 64 && !v0.looping && !v1.looping);
    /* the toggle still works: the counts go on with the row off and on */
    pj_test_set("enabled", 0);
    step();
    pj_test_set("enabled", 1);
    step();
    CHECK(view_of(0, &v0) && vbeats(&v0) == 64);
    /* the decks play on with no loop events: counts, no loop */
    at_beats(9.0, 9.0);
    steps(5);
    CHECK(view_of(0, &v0) && vbeats(&v0) == 56 && !v0.looping);
    CHECK(M->on_frame(AZ_BUS_ERP_LED, (unsigned char[120]){ 0 }, 120) == AZ_FRAME_OK);
    steps(5);
    media_drop();
}

static void test_mod_nofilters_norows(void)
{
    start_with(1);
    CHECK(g_nrows == 0 && g_page_set); /* the page is registered the old way */
    CHECK(log_count("no Mod Menu rows") == 1);
    CHECK(until(both_valid));
    deck_view v0, v1;
    CHECK(view_of(0, &v0) && view_of(1, &v1));
    CHECK(vbeats(&v0) == 64 && vbeats(&v1) == 64);
    struct az_draw d = { 0 };
    draw_reset();
    g_page.on_draw(&d, (az_rect){ 37, 91, 800, 1200 }, g_page.user);
    CHECK(text_has("Deck 1: found") && text_has("Deck 2: found"));
    media_drop();
}

int main(int argc, char **argv)
{
    static const struct test_entry tests[] = {
        { "test_mod_nofilters", test_mod_nofilters },
        { "test_mod_nofilters_norows", test_mod_nofilters_norows },
    };
    return run_tests(argc, argv, tests, (int)(sizeof tests / sizeof tests[0]), "test_mod_nofilters");
}
