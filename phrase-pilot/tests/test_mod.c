/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Host test for phrase-jump.c: a fake core (mod_fake.h) with two fake decks, a fake stick
 * built with anlz_writer.h, a simulated UI clock and ERP frames sent through the captured filter.
 * Each test runs in a process of its own (the mod keeps state in statics). Built with ASan +
 * UBSan (make unit) and with TSan (make unit-tsan, where the feeder test calls the filter and
 * on_frame from two threads while ticks run).
 */
#include "mod_fake.h"
#include "status_page.h"
#include "tunables.h"

static void page_draw(void);
static int g_norows; /* start() with a core that has no register_row: the settings stay on the page */

static void start(void)
{
    fake_core(&g_core, 0, g_norows);
    M = az_mod_v1_entry();
    CHECK(M && M->init && M->tick);
    CHECK(M->init(&g_core) == 0);
    led_send_base();
}

/* the usual start: both decks loaded and playing at beat 1 of their tracks (Givemethat and Digital
 * Animal, both 64 beats from their next change): both decks have their count once the reader has answered */
static void start_both(int lib)
{
    std_sticks(lib, 1);
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 1, DA_MS(1.0));
    start();
    CHECK(until(both_valid));
}

/* the same, but the decks are loaded and stopped: the reader has answered for both (a stopped deck shows its count too) */
static void start_valid(void)
{
    std_sticks(1, 1);
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
}

/* one deck loaded and stopped, the other empty: that deck has its own count */
static void test_single_deck_shows(void)
{
    std_sticks(1, 1);
    deck_give(0, 0, GIVE_MS(1.0)); /* stopped at beat 1 */
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", ""); /* nothing on deck 2 */
    start();
    CHECK(until(first_valid));
    deck_view v0;
    CHECK(view_of(0, &v0) == 1 && vbeats(&v0) == 64 && !v0.looping);
    CHECK(valid_of(0) && !valid_of(1));
    media_drop();
}

static void test_mod_shows_counts_by_name(void)
{
    std_sticks(0, 1); /* no library (as on an HFS+ stick): found by file name */
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 1, DA_MS(1.0));
    start();
    CHECK(until(both_valid));
    deck_view v0, v1;
    CHECK(view_of(0, &v0) && view_of(1, &v1));
    CHECK(vbeats(&v0) == 64 && vbeats(&v1) == 64);
    CHECK(log_count("deck 1: state 2 via 2") == 1 && log_count("deck 2: state 2 via 2") == 1);
    media_drop();
}


/* Loop detection is tested through the per-deck view. */
static void test_mod_loop4_icon(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(1.0)); /* playing at beat 1 */
    deck_still(0); /* F1: the fake playing decks creep; this test asserts exact loop lengths, so the deck stands (flag 1) */
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    in_send(); /* the first frame is the baseline */
    step();
    deck_view v, vo;
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 64 && !v.looping && !v.loop_mod);
    in_press(0, B_LOOP, 2); /* 4 BEAT */
    step();
    view_of(0, &v);
    CHECK(v.looping == 1 && v.valid && vbeats(&v) == 4); /* to the end of the 4-beat turn */
    CHECK(v.looping && v.loop_mod && fabs(v.loop_len - 4.0) < 1e-3 && v.g > 3.99 && v.g <= 4.0 + 1e-6);
    CHECK(v.playing == 1);
    view_of(1, &vo);
    CHECK(!vo.looping); /* the other deck is not touched */
    CHECK(valid_of(0) && valid_of(1)); /* deck 2 stands: its own count shows too */
    deck_pos(0, GIVE_MS(2.0));
    step();
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 3);
    /* RELOOP/EXIT ends it */
    in_press(0, B_RELOOP, 3);
    step();
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 63 && !v.looping);
    media_drop();
}

static void test_mod_loop_side_b(void)
{
    std_sticks(1, 1);
    deck_give(0, 0, 0.0);
    deck_da(1, 1, DA_MS(52));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    in_press(1, B_LOOP, 3); /* 8 BEAT on side B = deck 2 */
    step();
    deck_view va, vb;
    view_of(0, &va);
    view_of(1, &vb);
    CHECK(vbeats(&vb) == 8);
    CHECK(!va.looping && vb.looping && vb.loop_mod && fabs(vb.loop_len - 8.0) < 1e-3);
    media_drop();
}

static void test_mod_short_loop_frozen(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(100.75));
    deck_still(0); /* F1: exact loop positions below, so the deck stands (flag 1) instead of creeping */
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    unsigned char led[120];
    memset(led, 0, sizeof led);
    led[0x0a] = 0x80; /* quantize off: the loop starts where the head is, not on a beat */
    M->on_frame(AZ_BUS_ERP_LED, led, 120);
    in_send();
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 29 && !v.looping && v.playing == 1);
    in_press(0, B_MODE, 1); /* BEAT LOOP */
    step();
    in_press(0, B_PAD, 1);  /* pad 2: 1/2 beat, from beat 100.75 to 101.25: it crosses a beat line */
    step();
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 29);
    /* a short loop is a loop that counts as a stopped deck, with the count frozen at its start */
    CHECK(v.looping && !v.loop_mod && v.playing == 0 && fabs(v.since - 3.75) < 0.01);
    int bad = 0, crossed = 0;
    double t = 0;
    for (int i = 0; i < 61; i++) { /* two seconds: the head runs round the loop */
        t += 33.0;
        double ph = fmod(t, 234.5), ms = GIVE_MS(100.75) + ph;
        deck_pos(0, ms);
        step();
        view_of(0, &v);
        if (!(v.looping == 1 && vbeats(&v) == 29 && v.looping && !v.playing && fabs(v.since - 3.75) < 0.01)) bad++;
        if (ms > GIVE_MS(101.0) + 20.0) crossed++; /* the head is past beat 101: unfrozen it would read 28 */
    }
    CHECK(bad == 0 && crossed > 10);
    in_release(0, B_PAD, 1);
    in_press(0, B_PAD, 1); /* the lit pad again: out */
    deck_pos(0, GIVE_MS(105.0));
    step();
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 24 && !v.looping && v.playing == 1);
    media_drop();
}

static void test_mod_slip_loop_running(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(100.0));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    in_press(0, B_MODE, 2); /* SLIP LOOP */
    step();
    in_hold(0, B_PAD, 3);   /* pad 4 held */
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 29);
    /* the slip loop counts as a playing deck on its shadow */
    CHECK(v.looping && !v.loop_mod && v.playing == 1);
    atomic_fetch_add(&g_sim_ms, 2344 - 33); /* 5 beats at 128 BPM, less the step */
    step();
    view_of(0, &v);
    CHECK(v.looping == 1 && v.valid && vbeats(&v) == 24); /* to beat 129 from the shadow at 105 */
    CHECK(fabs(v.since - 8.0) < 0.05 && fabs(v.f - 24.0) < 0.05); /* the shadow's own phrase (from 97) and target */
    atomic_fetch_add(&g_sim_ms, 469 - 33);
    step();
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 23);
    /* the pad is released: the head jumps to the shadow, the count carries on */
    in_release(0, B_PAD, 3);
    deck_pos(0, GIVE_MS(106.0));
    step();
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 23 && !v.looping);
    media_drop();
}

static void test_mod_loop_counts_to_loop_end(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    in_press(0, B_MODE, 1); /* BEAT LOOP */
    step();
    in_press(0, B_PAD, 7);  /* pad 8: 32 beats, page 1 */
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 32);
    while (deck_pos_ms(0) + 33.0 < GIVE_MS(9.0)) { /* the deck plays on */
        deck_pos(0, deck_pos_ms(0) + 33.0);
        step();
    }
    deck_pos(0, GIVE_MS(9.0));
    step();
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 24);
    CHECK(v.looping && v.loop_mod && fabs(v.loop_len - 32.0) < 1e-3);
    in_press(0, B_RELOOP, 3); /* EXIT */
    step();
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 56);
    media_drop();
}

static void test_mod_loop_page2_from_led(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    unsigned char led[120], copy[120];
    memset(led, 0, sizeof led);
    led[0x1e] = 0xb3; /* the BEAT LOOP pads show page 2 (pad 8 = 9 beats) */
    memcpy(copy, led, sizeof led);
    CHECK(M->on_frame(AZ_BUS_ERP_LED, led, 120) == AZ_FRAME_OK);
    CHECK(memcmp(led, copy, sizeof led) == 0);
    CHECK(M->on_frame(AZ_BUS_MIXER_LED, led, 120) == AZ_FRAME_OK);
    in_send();
    step();
    in_press(0, B_MODE, 1);
    step();
    in_press(0, B_PAD, 7);
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1 && vbeats(&v) == 9);
    media_drop();
}

static void test_mod_loop_light_ends_loop(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    unsigned char led[120];
    memset(led, 0, sizeof led);
    led[0x0a] = 0x80; /* loop light high, quantize off */
    M->on_frame(AZ_BUS_ERP_LED, led, 120);
    in_send();
    step();
    in_press(0, B_LOOP, 2);
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1);
    led[0x0a] = 0x00; /* the light blinks low: a loop runs (and is high again before the next tick) */
    M->on_frame(AZ_BUS_ERP_LED, led, 120);
    led[0x0a] = 0x80;
    M->on_frame(AZ_BUS_ERP_LED, led, 120);
    steps(5);
    view_of(0, &v);
    CHECK(v.looping == 1); /* the light was low a moment ago */
    steps(25);          /* high for good: the loop ended without a press we saw */
    view_of(0, &v);
    CHECK(!v.looping && !v.looping);
    media_drop();
}

/* ---- the counter: each deck shows its own count ---- */












static void test_mod_loop_reset_on_load(void)
{
    std_sticks(1, 1);
    deck_give(0, 0, GIVE_MS(10.0)); /* stopped: only a press can end its loop */
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    in_press(0, B_LOOP, 2);
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1);
    deck_da(0, 0, DA_MS(52)); /* another track on deck 1 */
    CHECK(until(both_valid));
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 13 && !v.looping);
    in_press(0, B_LOOP, 2);
    step();
    view_of(0, &v);
    CHECK(v.looping == 1);
    deck_set(0, 0, 0, 0, 0.0, 0.0, "", ""); /* ejected, and the same track loaded again */
    g_deck_fn(0, AZ_DECK_EJECTED, NULL);
    step();
    CHECK(!first_valid());
    deck_da(0, 0, DA_MS(52));
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
    CHECK(until(both_valid));
    view_of(0, &v);
    CHECK(!v.looping && vbeats(&v) == 13 && !v.looping);
    media_drop();
}

static void test_mod_loop_head_before_start(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(10.0));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    in_press(0, B_LOOP, 2); /* 4 beats from beat 10 */
    step();
    deck_pos(0, GIVE_MS(9.8)); /* the head a little behind the start: g is the true distance to the loop's end, past L */
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1 && fabs(v.g - 4.2) < 1e-3 && v.g > v.loop_len);
    media_drop();
}

/* a loop pressed with quantize a moment before the beat: the loop starts on the next grid beat, ahead of
 * the head, so g runs past L. The count is that true g, and stays valid while the head runs on into
 * the loop (design 4.6, finding 5). */
static void test_mod_loop_pressed_early(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(56.0));
    deck_da(1, 1, DA_MS(56.0));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    double pa = 56.55;
    at_beats(pa, pa);
    step();
    CHECK(valid_of(0) && valid_of(1));
    in_press(1, B_LOOP, 3); /* 8 BEAT on deck 2: quantized to beat 57, so the loop is 57..65 and ends on the shared change */
    int shown_ticks = 0;
    for (int i = 0; i < 40; i++) { /* the head runs on into the loop at 57 and well inside it */
        pa += 33.0 / 469.0;
        at_beats(pa, pa);
        step();
        deck_view v1;
        view_of(1, &v1);
        CHECK(v1.loop_mod && fabs(v1.loop_len - 8.0) < 1e-3);
        CHECK(fabs(v1.g - (65.0 - pa)) < 1e-3); /* the true distance to the loop's end, 8.38 on the first tick */
        if (i == 0) CHECK(v1.g > v1.loop_len + 0.3);
        deck_view v0;
        CHECK(view_of(0, &v0) && v1.valid && !v0.looping);
        CHECK(v1.looping == 1 && vbeats(&v1) == (int)ceil(v1.g));
        shown_ticks++;
    }
    CHECK(shown_ticks == 40);
    media_drop();
}





/* a slip loop on a deck that is then paused does not count as playing: both counters stay */
static void test_mod_slip_paused_stays(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(20.0));
    deck_da(1, 1, DA_MS(20.0));
    start();
    CHECK(until(both_valid));
    in_send();
    step();
    in_press(0, B_MODE, 2); /* SLIP LOOP */
    step();
    in_hold(0, B_PAD, 3);   /* pad 4 held */
    step();
    deck_view v0;
    view_of(0, &v0);
    CHECK(v0.looping && v0.playing == 1 && valid_of(0) && valid_of(1));
    deck_playing(0, 0); /* deck 1 pauses with the pad still held */
    step();
    view_of(0, &v0);
    CHECK(v0.looping && v0.playing == 0);
    CHECK(valid_of(0) && valid_of(1)); /* a stopped deck keeps its count */
    for (int i = 0; i < 30; i++) { /* a second: deck 2 plays on, both counts stay */
        deck_pos(1, DA_MS(20.0 + (i + 1) * 33.0 / 500.0));
        step();
        CHECK(valid_of(0) && valid_of(1));
    }
    media_drop();
}

static void test_mod_end_of_track(void)
{
    start_valid();
    deck_view v;
    deck_set(0, 1, 1, 101, 128.0, GIVE_MS(609.5) / 1000.0, "Givemethat", "Givemethat");
    step();
    view_of(0, &v);
    CHECK(v.valid && vbeats(&v) == 24); /* to the end of the last phrase */
    page_draw();
    CHECK(text_has("track end in 23.5"));
    CHECK(fabs(v.since - 0.5) < 0.01); /* the last run began at 609 */
    deck_pos(0, GIVE_MS(632.5));
    step();
    view_of(0, &v);
    CHECK(v.valid && vbeats(&v) == 1);
    page_draw();
    CHECK(text_has("track end in 0.5"));
    deck_pos(0, GIVE_MS(640.0)); /* past the last phrase: nothing to count to */
    step();
    view_of(0, &v);
    CHECK(!v.valid && !valid_of(0));
    deck_pos(0, GIVE_MS(100.0));
    step();
    view_of(0, &v);
    CHECK(v.valid && vbeats(&v) == 29);
    page_draw();
    CHECK(text_has("next phrase in") && !text_has("track end in"));
    media_drop();
}

static int nofile2(void) { return log_count("deck 1: state 3") >= 2 && log_count("deck 2: state 3") >= 2; }

static void test_mod_rescan_result_adopted(void)
{
    media_make(); /* the sticks are not there yet */
    g_lib_on = 0;
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(nofile2)); /* the library lookup, then the name's, both without a stick */
    steps(5);
    CHECK(!valid_of(0) && !valid_of(1));
    track_write(stick_root(), "P000/00000001", GIVE_PATH, 633, 51, 469, 1, 632, GIVE, 17, 1);
    track_write(stick_root(), "P000/00000002", DA_PATH, 300, 40, 500, 1, 200, DANIMAL, 3, 1);
    az_event click = { AZ_EV_CLICK, 0, 0, 0 };
    CHECK(g_page.on_input(&click, g_page.user) == 1); /* the page: read the sticks again */
    CHECK(until(both_valid));
    deck_view v0, v1;
    view_of(0, &v0);
    view_of(1, &v1);
    CHECK(vbeats(&v0) == 64 && vbeats(&v1) == 13);
    media_drop();
}

static void test_mod_bad_numbers_hidden(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(100.0));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    deck_view v;
    double bad[3] = { NAN, -5.0, INFINITY };
    for (int i = 0; i < 3; i++) {
        deck_pos(0, bad[i]);
        step();
        view_of(0, &v);
        CHECK(!v.valid && second_valid());
        deck_pos(0, GIVE_MS(100.0));
        step();
        CHECK(first_valid());
    }
    /* a slip loop needs a usable tempo: +inf, NaN, 0 and a negative one hide it, never a wrong number */
    double bpm[4] = { INFINITY, NAN, 0.0, -128.0 };
    in_send();
    step();
    in_press(0, B_MODE, 2);
    step();
    for (int i = 0; i < 4; i++) {
        deck_set(0, 1, 1, 101, bpm[i], GIVE_MS(100.0) / 1000.0, "Givemethat", "Givemethat");
        step();
        in_hold(0, B_PAD, 3);
        step();
        step();
        view_of(0, &v);
        CHECK(!v.valid);
        in_release(0, B_PAD, 3);
        step();
    }
    CHECK(first_valid()); /* the pad is up: the plain count is back */
    media_drop();
}

static void test_mod_loops_past_the_end_hidden(void)
{
    start_valid();
    deck_set(0, 1, 1, 101, 128.0, GIVE_MS(630.0) / 1000.0, "Givemethat", "Givemethat");
    step();
    in_send();
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.valid && vbeats(&v) == 3);
    page_draw();
    CHECK(text_has("track end in 3.0"));
    /* a slip loop whose shadow runs past the end of the last phrase */
    in_press(0, B_MODE, 2);
    step();
    in_hold(0, B_PAD, 3);
    step();
    view_of(0, &v);
    CHECK(v.valid && v.looping == 1 && vbeats(&v) == 3);
    atomic_fetch_add(&g_sim_ms, 5 * 469 - 33); /* the shadow is at beat 635 */
    step();
    view_of(0, &v);
    CHECK(!v.valid && !valid_of(0));
    in_release(0, B_PAD, 3);
    deck_pos(0, GIVE_MS(100.0));
    step();
    view_of(0, &v);
    CHECK(v.valid && !v.looping && vbeats(&v) == 29);
    /* a short loop started past the end */
    deck_pos(0, GIVE_MS(640.0));
    step();
    view_of(0, &v);
    CHECK(!v.valid);
    in_press(0, B_MODE, 1);
    step();
    in_press(0, B_PAD, 1);
    step();
    view_of(0, &v);
    CHECK(!v.valid && !valid_of(0));
    media_drop();
}

static void test_mod_reader_calls_core_while_held(void)
{
    std_sticks(1, 1);
    start();
    usleep(300000);
    deck_give(0, 0, 0.0);
    atomic_store(&g_rd_gap_max, 0);
    step(); /* a load: the reader now waits for the hold, which only ticks of the UI clock end */
    usleep(1500000);
    CHECK(until(first_valid)); /* the hold ends, the reader goes on */
    usleep(400000);            /* its next round makes the call that ends the gap */
    long gap = atomic_load(&g_rd_gap_max);
    CHECK(gap > 0 && gap < 400); /* never 2 s without a core call */
    media_drop();
}

/* LOAD_HOLD_MS: after a deck load the reader opens no stick file for 1000 ms of UI time */
static void test_mod_load_hold(void)
{
    start_both(1);
    usleep(300000);
    deck_da(0, 0, DA_MS(52));
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
    int base = atomic_load(&g_anlz_opens);
    for (int i = 0; i < 27; i++) { /* 891 ms of UI time, 540 ms of real time */
        step();
        usleep(20000);
        CHECK(atomic_load(&g_anlz_opens) == base);
    }
    CHECK(LOAD_HOLD_MS == 1000);
    for (int i = 0; i < 100 && atomic_load(&g_anlz_opens) == base; i++) { /* the hold ends, the reader reads */
        step();
        usleep(20000);
    }
    CHECK(atomic_load(&g_anlz_opens) > base);
    media_drop();
}

/* Deck 1's tracks, loaded as the core would announce them */
static void load_da(void)
{
    deck_da(0, 0, DA_MS(52));
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
}
static void load_give(void)
{
    deck_give(0, 0, 0.0);
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
}
/* Real-paced ticks until deck 1 has its number (the decks here stand, so deck 1's own
 * view is what is looked at): it must never carry `bad` beats (another track's count) and must carry
 * `want`. Returns the UI time it took, -1 if it never came in 20 s. */
static long wait_shown(int bad, int want, long max_ms)
{
    long from = (long)atomic_load(&g_sim_ms), t0 = real_ms(), took = -1;
    deck_view v;
    while (real_ms() - t0 < 20000) {
        step();
        usleep(33000);
        view_of(0, &v);
        CHECK(!(v.valid && vbeats(&v) == bad));
        if (v.valid) {
            CHECK(vbeats(&v) == want);
            took = (long)atomic_load(&g_sim_ms) - from;
            break;
        }
    }
    CHECK(took >= 0 && took <= max_ms);
    return took;
}
static void stale_name(const char *name, long ms)
{
    snprintf(g_title_stale_name, sizeof g_title_stale_name, "%s", name);
    g_title_stale_until = (long)atomic_load(&g_sim_ms) + 33 + ms;
}

/* A, then B (the core still names A for a while), then A again: A's own count comes back */
static void test_mod_title_a_b_a(void)
{
    std_sticks(0, 1); /* no library: only file names */
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    stale_name("Givemethat", 500);
    load_da();
    wait_shown(64, 13, LOAD_HOLD_MS + 1100);
    load_give(); /* the core names it right this time */
    wait_shown(13, 64, LOAD_HOLD_MS + 1100);
    media_drop();
}

/* a track the library resolved after a stale first read, then one found by file name only */
static void test_mod_title_after_library_track(void)
{
    std_sticks(1, 1);
    g_nlt = 1; /* the library knows Givemethat only */
    deck_da(0, 0, DA_MS(52));
    deck_give(1, 0, 0.0);
    start();
    CHECK(until(both_valid)); /* deck 1: Digital Animal by name; deck 2: Givemethat by library */
    stale_name("Digital Animal", 400);
    load_give();
    wait_shown(13, 64, LOAD_HOLD_MS + 1100);
    stale_name("Givemethat", 500);
    load_da();
    wait_shown(64, 13, LOAD_HOLD_MS + 1100);
    media_drop();
}

/* two loads 300 ms apart: the second is A again, the first (B) never got an answer */
static void test_mod_title_two_loads_300ms(void)
{
    std_sticks(0, 1);
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    stale_name("Givemethat", 300);
    load_da();
    steps(9);
    load_give();
    wait_shown(13, 64, LOAD_HOLD_MS + 1100);
    media_drop();
}

static void stale_title_case(long stale_ms, long max_ms)
{
    std_sticks(0, 1); /* no library: only the file name finds a track */
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    deck_view v;
    view_of(0, &v);
    CHECK(vbeats(&v) == 64);
    /* Digital Animal is loaded on deck 1, but the core still names Givemethat for stale_ms */
    snprintf(g_title_stale_name, sizeof g_title_stale_name, "Givemethat");
    g_title_stale_until = (long)atomic_load(&g_sim_ms) + 33 + stale_ms;
    long load_at = (long)atomic_load(&g_sim_ms) + 33;
    deck_da(0, 0, DA_MS(52));
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
    long t0 = real_ms(), shown_after = -1;
    while (real_ms() - t0 < 20000) {
        step();
        usleep(33000); /* the UI clock and the reader's real time run together here */
        view_of(0, &v);
        CHECK(!(v.valid && vbeats(&v) == 64)); /* never the old track's count */
        if (v.valid) {
            CHECK(vbeats(&v) == 13);
            shown_after = (long)atomic_load(&g_sim_ms) - load_at;
            break;
        }
    }
    CHECK(shown_after >= 0 && shown_after <= max_ms);
    media_drop();
}

static void test_mod_stale_deck_title(void) { stale_title_case(500, LOAD_HOLD_MS + 1100); }

static void test_mod_stale_deck_title_900(void) { stale_title_case(900, LOAD_HOLD_MS + 1100); }

/* stale past the second read (at LOAD_HOLD_MS): the stale name must not agree with itself; the third
 * read, one more LOAD_HOLD_MS on, sees the new name */
static void test_mod_stale_deck_title_1300(void) { stale_title_case(1300, 2 * LOAD_HOLD_MS + 400); }

static void test_mod_stopped_snaps(void)
{
    start_valid(); /* both stopped: Givemethat at pos 0, Digital Animal at beat 52 */
    deck_view v;
    view_of(0, &v);
    CHECK(vbeats(&v) == 64 && v.playing == 0); /* stopped at pos 0: snapped to beat 1 */
    CHECK(v.since == 0.0 && v.phase == 0.0);
    deck_playing(0, 1);
    step();
    view_of(0, &v);
    CHECK(vbeats(&v) == 1 && v.playing == 1); /* playing at pos 0: counts to the intro's first beat */
    CHECK(isinf(v.since)); /* before the first run's start */
    deck_playing(0, 0);
    step();
    view_of(0, &v);
    CHECK(vbeats(&v) == 64 && v.since == 0.0);
    CHECK(valid_of(0)); /* a stopped deck shows its count */
    media_drop();
}


static int in_lib(void) { return atomic_load(&g_in_lib); }

static void test_mod_stale_result_hidden(void)
{
    std_sticks(1, 1);
    start();
    atomic_store(&g_lib_block, 1); /* the reader stops inside its lookup of the first track */
    deck_give(0, 0, 0.0);          /* X: 64 beats */
    CHECK(until(in_lib));
    deck_da(0, 0, DA_MS(52));      /* Y: 13 beats, before the reader answered for X */
    step();
    deck_view v;
    view_of(0, &v);
    CHECK(!v.valid);
    atomic_store(&g_lib_block, 0);
    long t0 = real_ms();
    int ok = 0;
    while (real_ms() - t0 < 20000) {
        step();
        usleep(2000);
        view_of(0, &v);
        CHECK(!(v.valid && vbeats(&v) == 64)); /* never X's count while Y is loaded */
        if (v.valid) {
            CHECK(vbeats(&v) == 13);
            ok = 1;
            break;
        }
    }
    CHECK(ok);
    /* and back: Y's count is gone at once, X's comes when the reader has it */
    deck_give(0, 0, 0.0);
    step();
    view_of(0, &v);
    CHECK(!v.valid);
    ok = 0;
    t0 = real_ms();
    while (real_ms() - t0 < 20000) {
        step();
        usleep(2000);
        view_of(0, &v);
        CHECK(!(v.valid && vbeats(&v) == 13));
        if (v.valid) {
            CHECK(vbeats(&v) == 64);
            ok = 1;
            break;
        }
    }
    CHECK(ok);
    media_drop();
}

static int got_nofile(void) { return log_count("deck 1: state 3") > 0; }

static void test_mod_eject_hides(void)
{
    std_sticks(0, 1);
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 1, DA_MS(1.0));
    start();
    CHECK(until(both_valid));
    rm_tree(stick_root()); /* the stick is gone */
    deck_set(0, 0, 0, 0, 0.0, 0.0, "", "");
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    g_deck_fn(0, AZ_DECK_EJECTED, NULL);
    g_deck_fn(1, AZ_DECK_EJECTED, NULL);
    step();
    CHECK(!valid_of(0) && !valid_of(1));
    steps(40);
    CHECK(!valid_of(0) && !valid_of(1));
    /* a track loaded now has no stick under it */
    deck_give(0, 0, 0.0);
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
    CHECK(until(got_nofile));
    steps(10);
    CHECK(!valid_of(0) && !valid_of(1));
    media_drop();
}


static void test_mod_no_phrases_hidden(void)
{
    std_sticks(1, 2); /* Givemethat's .EXT has no PSSI */
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(second_valid));
    steps(10);
    deck_view v0, v1;
    view_of(0, &v0);
    view_of(1, &v1);
    CHECK(!v0.valid && v1.valid && vbeats(&v1) == 13);
    CHECK(!valid_of(0) && valid_of(1)); /* deck 2 has its own count alone */
    CHECK(log_count("deck 1: state 6") == 1);
    media_drop();
}

static void test_mod_bad_grid_hidden(void)
{
    std_sticks(1, 1);
    track_write(stick_root(), "P000/00000001", GIVE_PATH, 1, 51, 469, 1, 632, GIVE, 17, 1); /* one beat only */
    deck_give(0, 0, 0.0);
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(second_valid));
    steps(10);
    CHECK(!first_valid() && second_valid());
    CHECK(!valid_of(0) && valid_of(1));
    CHECK(log_count("deck 1: state 5") == 1);
    media_drop();
}

static int deck2_answered(void) { return log_count("deck 2:") > 0; }

static void test_mod_streaming_hidden(void)
{
    std_sticks(1, 1);
    deck_give(0, 0, 0.0);
    deck_set(1, 1, 0, 999, 120.0, 0.0, "Some Streaming Song", ""); /* nothing on any stick has this name */
    start();
    CHECK(until(first_valid));
    CHECK(until(deck2_answered));
    for (int i = 0; i < 1900; i++) { /* a minute of ticks */
        step();
        usleep(500);
    }
    CHECK(first_valid() && !second_valid() && valid_of(0) && !valid_of(1));
    CHECK(log_count("deck 2: state 3") == 2); /* by library, then by the verified name; never asked again */
    CHECK(log_count("index:") == 1);          /* no rescan: the stick did not change */
    CHECK(atomic_load(&g_lib_calls[0]) == 1);
    CHECK(atomic_load(&g_lib_calls[1]) == 1); /* a library that failed is tried again after 30 s, not before */
    media_drop();
}

static void test_mod_streaming_name_varies(void)
{
    std_sticks(1, 1);
    deck_give(0, 0, 0.0);
    deck_set(1, 1, 0, 999, 120.0, 0.0, "Some Streaming Song", "");
    g_title_vary = 1; /* the core names a new file every time it is asked */
    start();
    CHECK(until(first_valid));
    for (int i = 0; i < 1900; i++) {
        step();
        usleep(2000);
    }
    CHECK(!second_valid() && !valid_of(1));
    CHECK(log_count("deck 2: state 3") == 1); /* the library's look only: no two reads of the name ever agree */
    CHECK(log_count("index:") == 1);
    media_drop();
}

static void test_mod_log_ui_thread_only(void)
{
    start_both(1);
    steps(30);
    /* the reader's lines came through the queue: they were logged, by the main thread (the fake
     * log counts a call from any other thread, and the driver checks the count is 0) */
    CHECK(log_count("index:") >= 1 && log_count("deck 1:") >= 1 && log_count("deck 2:") >= 1);
    CHECK(log_count("loaded on ep147-9e9454e357389ece") == 1);
    CHECK(g_log_bad == 0);
    media_drop();
}

static void test_mod_status_page(void)
{
    start_both(1);
    steps(5);
    page_draw();
    CHECK(text_has("Phrase Pilot") && text_has("Index: 2 tracks on 1 stick"));
    CHECK(text_has("Deck 1: found, 633 beats, 17 phrases") && text_has("Deck 2: found, 300 beats, 3 phrases"));
    CHECK(text_has("by library") && text_has("Library USB 1: 2 tracks"));
    CHECK(!text_has("Tab:") && !text_has("Beat jump"));
    CHECK(!text_has("format"));
    az_event click = { AZ_EV_CLICK, 0, 0, 0 };
    CHECK(g_page.on_input(&click, g_page.user) == 1);
    az_event back = { AZ_EV_BACK, 0, 0, 0 };
    CHECK(g_page.on_input(&back, g_page.user) == 0);
    media_drop();
}

/* ---- 0.3.0: the Status page's live lines (what each deck sees) ---- */

static const az_rect PAGE_AREA = { 37, 91, 800, 1200 }; /* tall: every Status line fits (the deck's real areas are tested separately) */

static void page_draw_in(az_rect area)
{
    struct az_draw d = { 0 };
    draw_reset();
    CHECK(g_page_set);
    g_page.on_draw(&d, area, g_page.user);
}
static void page_draw(void) { page_draw_in(PAGE_AREA); }

/* every text the page drew starts and ends inside the area (x and y), and the page drew at most 256 */
static int texts_inside(az_rect a)
{
    if (g_ntext > 256) return 0;
    for (int i = 0; i < g_ntext; i++) {
        if (g_text[i].x == 0 && g_text[i].y == 0) continue; /* the header: the core places it */
        if (g_text[i].x < a.x || g_text[i].y < a.y) return 0;
        if (g_text[i].x + f_text_width(g_text[i].s, g_text[i].px) > a.x + a.w) return 0;
        if (g_text[i].y + g_text[i].px * 3 / 2 > a.y + a.h) return 0;
    }
    return 1;
}

/* both decks 32 beats from the next phrase (Givemethat 65 -> 97, Digital Animal 65 -> 97), shown */
static void start_aligned(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(65.0));
    deck_da(1, 1, DA_MS(65.0));
    start();
    CHECK(until(both_valid));
}






static void test_mod_page_live_loops(void)
{
    start_aligned();
    g_view = AZ_VIEW_MENU;
    /* a beat loop of 32 beats on deck 1 (BEAT LOOP mode, pad 8), as the other loop tests press it */
    in_send();
    step();
    in_press(0, B_MODE, 1);
    step();
    in_press(0, B_PAD, 7);
    steps(3);
    page_draw();
    CHECK(text_has("Deck 1: plays, 128.0 BPM, next phrase in 32.0, loop 32 beats"));
    CHECK(text_has("Deck 2: plays, 128.0 BPM, next phrase in 32.0, no loop"));
    CHECK(texts_inside(PAGE_AREA));
    media_drop();
}

/* the page asks for a repaint about 4 times a second while it is being drawn, and not at all once it
 * is no longer drawn */
static void test_mod_page_live_redraw(void)
{
    start_aligned();
    g_view = AZ_VIEW_MENU;
    steps(20);
    /* open: on_enter, then draws */
    CHECK(g_page_set && g_page.on_enter);
    if (g_page.on_enter) g_page.on_enter(g_page.user);
    page_draw();
    int r0 = atomic_load(&g_redraw_req);
    for (int i = 0; i < 60; i++) { /* about 2 s of ticks, each followed by the repaint the core would do */
        int before = atomic_load(&g_redraw_req);
        step();
        if (atomic_load(&g_redraw_req) != before) page_draw();
    }
    int n = atomic_load(&g_redraw_req) - r0;
    CHECK(n >= 6 && n <= 9); /* 1980 ms / 250 ms = 7.9 */
    /* closed: nothing draws it any more; a second later the requests have stopped */
    steps(40);
    int r1 = atomic_load(&g_redraw_req);
    steps(60);
    CHECK(atomic_load(&g_redraw_req) == r1);
    media_drop();
}

/* the page in a narrow area: lines are cut, nothing is drawn outside it */
static void test_mod_page_live_narrow(void)
{
    start_aligned();
    g_view = AZ_VIEW_MENU;
    deck_da(1, 1, DA_MS(80.0));
    steps(3);
    az_rect narrow = { 10, 20, 420, 300 };
    page_draw_in(narrow);
    CHECK(texts_inside(narrow));
    az_rect tiny = { 10, 20, 420, 150 };
    page_draw_in(tiny);
    CHECK(texts_inside(tiny));
    media_drop();
}

/* the areas the core 1.2.8 gives on a 1280x800 screen (read from its source, not measured in the emulator):
 * the page opened from Mod Menu > Status, and the Community Mods split view. The row height there is 50.
 * All five settings are drawn in both; Status takes what is left. */
static void test_mod_page_live_deck_areas(void)
{
    g_norows = 1; /* the page with the settings: a core without rows */
    start_aligned();
    capture_both(); /* so that the jump lines say "ready" */
    g_view = AZ_VIEW_MENU;
    steps(3);
    g_row_h = 50;
    az_rect full = { 32, 292, 1216, 395 }, split = { 656, 368, 592, 319 };
    page_draw_in(full);
    for (int i = 0; i < MS_N; i++) CHECK(text_has(MP_SETTINGS[i].label));
    CHECK(text_has("Deck 1: plays") && text_has("Deck 2: plays"));
    CHECK(texts_inside(full));
    page_draw_in(split);
    for (int i = 0; i < MS_N; i++) CHECK(text_has(MP_SETTINGS[i].label));
    CHECK(text_has("Deck 1  Jump: ready"));
    CHECK(texts_inside(split)); /* Status shrinks first */
    g_row_h = 48;
    media_drop();
}

/* a track that is loaded and found, but the deck is past its last phrase: no count, not "no track data" */
static void test_mod_page_live_no_count(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(65.0));
    deck_da(1, 1, DA_MS(65.0));
    start();
    CHECK(until(both_valid));
    g_view = AZ_VIEW_MENU;
    deck_give(0, 1, GIVE_MS(5000.0)); /* far past the end of the track */
    steps(3);
    page_draw();
    CHECK(text_has("Deck 1: found")); /* the track is there */
    CHECK(text_has("Deck 1: no count here"));
    CHECK(!text_has("no track data"));
    /* a track that is not loaded is still "no track data" */
    deck_set(0, 0, 0, 0, 0.0, 0.0, "", "");
    steps(3);
    page_draw();
    CHECK(text_has("Deck 1: no track data"));
    media_drop();
}

static void test_mod_frames_are_read_only(void)
{
    start_both(1);
    unsigned char f[128], copy[128];
    memset(f, 0xa5, sizeof f);
    memcpy(copy, f, sizeof f);
    CHECK(g_ffn(AZ_BUS_MIXER_IN, f, FLEN, NULL) == AZ_FRAME_OK && memcmp(f, copy, sizeof f) == 0);
    CHECK(g_ffn(AZ_BUS_ERP_IN, f, 4, NULL) == AZ_FRAME_OK); /* a short frame */
    CHECK(g_ffn(AZ_BUS_ERP_IN, f, FLEN, NULL) == AZ_FRAME_OK && memcmp(f, copy, sizeof f) == 0);
    CHECK(M->on_frame(AZ_BUS_ERP_LED, f, 3) == AZ_FRAME_OK && memcmp(f, copy, sizeof f) == 0);
    CHECK(M->on_frame(AZ_BUS_ERP_LED, f, 128) == AZ_FRAME_OK && memcmp(f, copy, sizeof f) == 0);
    CHECK(M->on_frame(AZ_BUS_ERP_LED, f, 200) == AZ_FRAME_OK); /* longer than the buffer the mod keeps */
    CHECK(M->on_frame(AZ_BUS_ERP_IN, f, FLEN) == AZ_FRAME_OK);
    led_send_base(); /* the 0xa5 frames said both sides show deck 3 or 4 */
    steps(10);
    CHECK(valid_of(0) && valid_of(1));
    media_drop();
}

/* ---- TSan: the bus threads feed frames while the UI thread ticks ---- */
static atomic_int g_feeders_done, g_feed_bad;

static void *feeder_in(void *arg)
{
    (void)arg;
    unsigned char f[FLEN];
    memset(f, 0, sizeof f);
    for (int i = 0; i < 2000; i++) {
        f[0x0c] = (unsigned char)(i & 1 ? 0x0c : 0x00);
        f[0x0d] = (unsigned char)(1u << (i % 4));
        f[0x0e] = (unsigned char)(i * 37);
        f[0x09] = (unsigned char)(i % 7 == 0 ? 0x88 : 0x08);
        f[0x14] = (unsigned char)(i & 2 ? 0x04 : 0x00);
        f[0x16] = (unsigned char)(i * 11);
        f[0x0b] = (unsigned char)(i & 8 ? 0x04 : i & 16 ? 0x08 : 0x00); /* TRACK SEARCH, both sides */
        f[0x13] = f[0x0b];
        if (g_ffn(AZ_BUS_ERP_IN, f, FLEN, NULL) != AZ_FRAME_OK) atomic_fetch_add(&g_feed_bad, 1);
        if (g_ffn2(AZ_BUS_ERP_IN, f, FLEN, NULL) != AZ_FRAME_OK) atomic_fetch_add(&g_feed_bad, 1);
        if (i % 50 == 0) usleep(1000);
    }
    atomic_fetch_add(&g_feeders_done, 1);
    return NULL;
}

static void *feeder_led(void *arg)
{
    (void)arg;
    unsigned char led[120];
    for (int i = 0; i < 2000; i++) {
        memset(led, (i % 3) * 0x40, sizeof led);
        led[0x0a] = (unsigned char)(i & 1 ? 0x80 : 0x00);
        led[0x1e] = (unsigned char)(i & 4 ? 0xb3 : 0xc1);
        if (M->on_frame(AZ_BUS_ERP_LED, led, 120) != AZ_FRAME_OK) atomic_fetch_add(&g_feed_bad, 1);
        if (i % 50 == 0) usleep(1000);
    }
    atomic_fetch_add(&g_feeders_done, 1);
    return NULL;
}

static void test_mod_feeders_while_ticking(void)
{
    start_both(1);
    capture_both();
    pj_test_set("track-search", 1); /* the TRACK SEARCH edges reach tick, and the jumps the worker */
    deck_give(0, 1, GIVE_MS(1.0));
    deck_da(1, 1, DA_MS(52));
    pthread_t a, b;
    CHECK(pthread_create(&a, NULL, feeder_in, NULL) == 0);
    CHECK(pthread_create(&b, NULL, feeder_led, NULL) == 0);
    long t0 = real_ms();
    while (atomic_load(&g_feeders_done) < 2 && real_ms() - t0 < 30000) {
        deck_pos(0, deck_pos_ms(0) + 33.0);
        step();
        usleep(300);
    }
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    steps(20);
    CHECK(atomic_load(&g_feeders_done) == 2 && atomic_load(&g_feed_bad) == 0);
    media_drop();
}


/* ---- Phrase Pilot: the phrase counts, the jumps and TRACK SEARCH ---- */

/* Downer: 100 beats from 40 ms, +500 (120 BPM); phrases at 1 (Intro), 33 (a Down: Break), 65 (a Chorus: Drop) */
static const pssi_entry DOWNER[3] = { { 1, 1, 1, 0, 0 }, { 33, 3, 0, 0, 0 }, { 65, 5, 1, 0, 0 } };
#define DOWN_PATH "/Contents/Downer.mp3"
#define DOWN_MS(p) (40.0 + 500.0 * ((p)-1.0))

static void add_downer(void)
{
    track_write(stick_root(), "P000/00000003", DOWN_PATH, 100, 40, 500, 1, 96, DOWNER, 3, 1);
    g_nlt = 3;
    g_lt[2].id = 103;
    snprintf(g_lt[2].title, sizeof g_lt[2].title, "Downer");
    snprintf(g_lt[2].path, sizeof g_lt[2].path, "%s%s", stick_root(), DOWN_PATH);
}
static void deck_down(int deck, int playing, double pos_ms)
{
    deck_set(deck, 1, playing, 103, 120.0, pos_ms / 1000.0, "Downer", "Downer");
}

/* deck 1 on Downer (playing or stopped at beat p), deck 2 empty; both deck objects captured; the counter shows */
static void start_downer(int playing, double p)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, playing, DOWN_MS(p));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    capture_both();
    CHECK(until(first_valid));
}

/* a short real-time wait, for a call that must NOT come */
static void settle(void) { usleep(80 * 1000); }

/* A TRACK SEARCH press on a playing deck waits for the next bar. This carries deck into the QUANTIZE-on call window
 * before beat `bar` (a bar start of Downer: [bar - 80 ms, bar - 20 ms]) with no tick in between: a jump of more than a
 * beat between two ticks reads as a hot cue and cancels the action. */
static void to_call(int deck, double bar) { deck_walk(deck, DOWN_MS(bar - 0.15)); } /* 75 ms before the bar: the call point is bar - QBAR_LEAD_MS (F2) */

/* A TRACK SEARCH press on a side (forward = 1, back = 0) with the mod's rows as they are (the option is on by default),
 * through the two filters as the bus thread would deliver it, its release, then one tick that takes the press edge. The
 * press must be taken (cleared in the frame): a press that reaches the deck is a failure of the test's set-up. */
static void ts_press(int side, int fwd)
{
    const unsigned char bit = fwd ? 0x04 : 0x08;
    g_in[0x0b + 8 * side] |= bit;
    in_send_edit();
    CHECK((g_in[0x0b + 8 * side] & bit) == 0);
    g_in[0x0b + 8 * side] = 0;
    in_send_edit();
    step();
}

/* the same, with no tick after the release: the press edge waits for the next tick */
static void ts_press_notick(int side, int fwd)
{
    const unsigned char bit = fwd ? 0x04 : 0x08;
    g_in[0x0b + 8 * side] |= bit;
    in_send_edit();
    CHECK((g_in[0x0b + 8 * side] & bit) == 0);
    g_in[0x0b + 8 * side] = 0;
    in_send_edit();
}

/* the fake deck object: a jump of n beats moves its deck by that many (a deck that plays on makes no
 * difference to the check here: the fake decks stand) */
static void fake_moves_deck(void *self, uint32_t beat, int dir)
{
    int d = fac_deck(self);
    if (d < 0) return;
    deck_pos(d, deck_pos_ms(d) + (dir ? -1.0 : 1.0) * (double)(beat & 0xffff) / (double)(beat >> 16) * 500.0);
}
/* ... and one that moves the OTHER deck instead */
static void fake_moves_other(void *self, uint32_t beat, int dir)
{
    int d = fac_deck(self);
    if (d < 0 || d > 1) return;
    deck_pos(1 - d, deck_pos_ms(1 - d) + (dir ? -1.0 : 1.0) * (double)(beat & 0xffff) / (double)(beat >> 16) * 500.0);
}

static void test_ts_next_calls_jump(void)
{
    start_downer(1, 42.6); /* playing: the next bar is beat 45, the Drop (65) is 20 beats on */
    ts_press(0, 1);
    to_call(0, 45);
    CHECK(wait_calls(1));
    settle();
    CHECK(pj_test_jump_calls() == 1);
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    media_drop();
}

static void test_ts_prev_calls_jump(void)
{
    start_downer(1, 42.6); /* playing: the next bar is beat 45, the start of the Break (33) is 12 beats back */
    ts_press(0, 0);
    to_call(0, 45);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x0001000cu && dir == 1);
    media_drop();
}

static int lj0_ok(void) { return pj_test_last_jump(0) == LJ_OK; }

/* D2: a deck at +6 % (live 127.2 BPM on a 120 BPM grid), stopped at a phrase start, goes to the previous phrase.
 * The firmware moves exactly 32 grid beats (16.000 s of track time): the check must expect that, not 32 beats
 * at the live tempo (15.09 s, which 0.1.0 expected: a false failure, banner and jumping off). */
static void test_pitched_paused_jump_checks_in_track_seconds(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_set(0, 1, 0, 103, 127.2, DOWN_MS(33.0) / 1000.0, "Downer", "Downer");
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    capture_both();
    CHECK(until(first_valid));
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 0);
    CHECK(wait_calls(1));
    CHECK(until(lj0_ok)); /* the check passed ... */
    usleep(700 * 1000);   /* ... and no corrective call follows, nor a failure, in the time a wrong one would take */
    step();
    CHECK(pj_test_jump_calls() == 1);
    CHECK(fabs(deck_pos_ms(0) - DOWN_MS(1.0)) < 0.5);
    CHECK(banner_total() == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    page_draw();
    CHECK(text_has("s ago, ok") && !text_has("FAILED"));
    media_drop();
}

/* the LED frame with QUANTIZE on or off */
static void send_quantize_led(int on)
{
    unsigned char led[120];
    memcpy(led, g_led_base, sizeof led);
    led[0x0a] = on ? 0xa8 : 0x80;
    led[0x10] = led[0x48] = 0x07;
    M->on_frame(AZ_BUS_ERP_LED, led, 120);
}

/* a stopped deck lands exactly: the whole beats, then the fraction, from the position as it is */
static void test_ts_next_stopped_fraction(void)
{
    start_downer(0, 20.25);
    ts_press(0, 1);
    CHECK(wait_calls(2));
    int deck = -1, dir = -1;
    uint32_t b0 = 0, b1 = 0;
    CHECK(call_at(0, &deck, &b0, &dir) && deck == 0 && dir == 0 && b0 == 0x0001000cu); /* 12 beats */
    CHECK(call_at(1, &deck, &b1, &dir) && b1 == (750u | (1000u << 16)));               /* 0.75 */
    media_drop();
}

static void test_not_captured_no_call(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 1, DOWN_MS(42.6));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start(); /* the hook never ran: nothing captured */
    CHECK(until(first_valid));
    ts_press(0, 1);
    steps(12);
    ts_press(0, 0);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    page_draw();
    CHECK(text_has("Deck 1") && text_has("not found (row off/on)") && !text_has("Reload needed") && !text_has("Jump: ready"));
    /* TRACK SEARCH with the option on: swallowed and nothing is called (design 5.6) */
    pj_test_set("track-search", 1);
    in_send();
    g_in[0x0b] |= 0x04;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static void test_track_search_option(void)
{
    start_downer(1, 42.6);
    pj_test_call_hook(fake_moves_deck);
    CHECK(pj_test_get("track-search") == 1); /* the default */
    in_send(); /* the baseline frame */
    /* option off: forward is left alone, no call */
    pj_test_set("track-search", 0);
    g_in[0x0b] |= 0x04;
    in_send(); /* checks the frame is unchanged */
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    g_in[0x0b] &= (unsigned char)~0x04;
    in_send();
    /* option on: the bit is cleared and one call follows */
    pj_test_set("track-search", 1);
    g_in[0x0b] |= 0x04;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    steps(2);
    to_call(0, 45);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    /* back (bit 3) after the gap, with the position where the jump put the deck: beat 64.85, the next bar is 65 (75 ms
     * ahead, the call window is open at once), the Break began at 33 */
    g_in[0x0b] = 0;
    in_send_edit();
    steps(12);
    usleep(30 * 1000);
    g_in[0x0b] |= 0x08;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x08) == 0);
    steps(2);
    CHECK(wait_calls(2));
    CHECK(call_at(1, &deck, &beat, &dir) && deck == 0 && dir == 1 && beat == 0x00010020u); /* 32 beats back to 33 */
    /* SHIFT held: the frame is left as it is, no call */
    g_in[0x0b] = 0;
    in_send_edit();
    steps(12);
    usleep(30 * 1000);
    g_in[0x09] |= 0x80;
    g_in[0x0b] |= 0x04;
    unsigned char copy[FLEN];
    memcpy(copy, g_in, sizeof copy);
    in_send_edit();
    CHECK(memcmp(copy, g_in, sizeof copy) == 0);
    steps(2);
    settle();
    CHECK(pj_test_jump_calls() == 2);
    g_in[0x09] &= 0x7f;
    g_in[0x0b] = 0;
    in_send_edit();
    /* F12: the 4 DECK view: the press is taken (the bit is cleared, EP147 never sees it) and carried out: the deck is at
     * beat 32.85, the next bar is 33 and the Drop 32 beats on (0.2.2 found under a beat to the Break and made no call) */
    g_decks = 4;
    step();
    steps(12);
    g_in[0x0b] |= 0x04;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    steps(2);
    CHECK(wait_calls(3));
    settle();
    CHECK(pj_test_jump_calls() == 3);
    CHECK(call_at(2, &deck, &beat, &dir) && deck == 0 && dir == 0 && beat == 0x00010020u);
    g_in[0x0b] = 0;
    in_send();
    g_decks = 2;
    step();
    /* the mod's own row off: unchanged at once, without a tick in between */
    pj_test_set("enabled", 0);
    g_in[0x0b] |= 0x04;
    in_send();
    media_drop();
}

/* 0.2.0: with the default configuration (no row touched) TRACK SEARCH jumps phrases, SHIFT + TRACK SEARCH is stock */
static void test_track_search_default_on(void)
{
    start_downer(1, 42.6);
    pj_test_call_hook(fake_moves_deck);
    CHECK(pj_test_get("track-search") == 1 && pj_test_get("enabled") == 1); /* nothing was changed */
    in_send();
    g_in[0x0b] |= 0x04; /* forward */
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0); /* taken: EP147 never sees it */
    steps(2);
    to_call(0, 45);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    g_in[0x0b] = 0;
    in_send_edit();
    steps(12);
    usleep(30 * 1000);
    g_in[0x09] |= 0x80; /* SHIFT held: stock */
    g_in[0x0b] |= 0x04;
    unsigned char copy[FLEN];
    memcpy(copy, g_in, sizeof copy);
    in_send_edit();
    CHECK(memcmp(copy, g_in, sizeof copy) == 0);
    steps(2);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}

/* D1: the KEY SYNC light (bytes 0x09 / 0x41) is not the deck indicator. Deck 2 master with different keys sets
 * 0x09 to 0x04 and used to hide deck 1; deck 3 shown and master clears it and used to read as deck 1. */
static void test_side_from_deck_select_bits_not_key_sync(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 1, DOWN_MS(42.6));
    deck_down(1, 1, DOWN_MS(42.6));
    start();
    capture_both();
    CHECK(until(first_valid));
    CHECK(until(both_valid));
    pj_test_set("track-search", 1);
    g_led_base[0x09] = 0x04; /* KEY SYNC dim on side A, lit on B */
    g_led_base[0x41] = 0x08;
    g_led_base[0x0c] = g_led_base[0x44] = 0x26;
    led_send_base();
    step();
    CHECK(valid_of(0)); /* deck 1 has its count with 0x09 = 0x04 */
    CHECK(valid_of(1));
    in_send();
    pj_test_call_hook(fake_moves_deck);
    g_in[0x0b] |= 0x04;
    g_in[0x13] |= 0x04;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0 && (g_in[0x13] & 0x04) == 0); /* TRACK SEARCH taken on both sides */
    steps(2);
    to_call(0, 45);
    to_call(1, 45);
    CHECK(wait_calls(2));
    /* side A now shows deck 3, which is the master: 0x09 reads 0 */
    g_in[0x0b] = 0;
    g_in[0x13] = 0;
    in_send_edit();
    steps(12);
    usleep(30 * 1000);
    g_led_base[0x09] = 0x00;
    g_led_base[0x0c] = 0x29;
    led_send_base();
    step();
    CHECK(valid_of(1)); /* side B unaffected; side A shows deck 3 (no track there: its press is taken, nothing happens) */
    in_send();
    g_in[0x0b] |= 0x04; /* side A: deck 3 */
    g_in[0x13] |= 0x08; /* side B: previous phrase, still taken */
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0); /* taken: the stock action never happens */
    CHECK((g_in[0x13] & 0x08) == 0);
    steps(2);
    CHECK(wait_calls(3));
    settle();
    CHECK(pj_test_jump_calls() == 3); /* no request for deck 1 (side A shows deck 3, which has no track) */
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(2, &deck, &beat, &dir) && deck == 1 && dir == 1);
    media_drop();
}

static void test_loop_blocks_jump(void)
{
    start_downer(1, 42.6);
    in_send(); /* the baseline frame */
    step();
    in_press(0, B_LOOP, 2); /* 4 BEAT */
    step();
    deck_view lv;
    CHECK(view_of(0, &lv) && lv.looping == 1 && lv.loop_mod == 1); /* a 4-beat loop is a loop of the deck */
    /* TRACK SEARCH with the option on: swallowed, no call */
    pj_test_set("track-search", 1);
    g_in[0x0b] = 0;
    in_send_edit();
    g_in[0x0b] |= 0x04;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    /* the loop ends: TRACK SEARCH jumps again */
    in_press(0, B_RELOOP, 3);
    step();
    CHECK(view_of(0, &lv) && !lv.looping);
    steps(12);
    ts_press(0, 1);
    to_call(0, 45);
    CHECK(wait_calls(1));
    media_drop();
}

static void test_jump_miss_banner(void)
{
    start_downer(0, 20.0); /* stopped: the check window is 500 ms */
    g_view = AZ_VIEW_BROWSE; /* no label can show here, so the miss is a banner (D10) */
    step();
    ts_press(0, 1);
    CHECK(wait_calls(1));
    long t0 = real_ms();
    while (banner_total() == 0 && real_ms() - t0 < 3000) usleep(2000);
    CHECK(banner_total() == 1 && banner_count("Phrase Pilot: jump did not happen") == 1);
    CHECK(banner_ms_of("jump did not happen") == 3000);
    CHECK(dj_state(0) == DJ_OFF_NONE); /* jumping stays on */
    steps(12); /* the gap since the last jump */
    ts_press(0, 1);
    CHECK(wait_calls(2));
    media_drop();
}

static void rearm_case(int guard)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(20.0));
    deck_down(1, 0, DOWN_MS(5.0));
    start();
    capture_both();
    CHECK(until(first_valid));
    if (guard) g_guardv[1] = 1; /* Key in Track Title on: the row is still available and toggles */
    if (guard) CHECK(g_rows[row_by_key("enabled")].available == NULL);
    pj_test_call_hook(fake_moves_other); /* the object of deck 1 moves deck 2: the check must fail */
    ts_press(0, 1);
    CHECK(wait_calls(1));
    long t0 = real_ms();
    while (banner_total() == 0 && real_ms() - t0 < 3000) usleep(2000);
    CHECK(banner_total() == 1 && banner_count("Phrase Pilot: jump failed, jumping is off") == 1);
    CHECK(banner_ms_of("jump failed") == 4000);
    CHECK(dj_state(0) == DJ_OFF_FAILED);
    steps(12);
    if (!guard) CHECK(valid_of(0)); /* jumping is off, the counter stays */
    ts_press(0, 1);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    page_draw();
    CHECK(text_has("off (failed)") && text_has("FAILED"));
    /* the row off and on makes jumping ready again */
    pj_test_set("enabled", 0);
    step();
    CHECK(dj_state(0) == DJ_OFF_FAILED);
    pj_test_set("enabled", 1);
    step();
    CHECK(dj_state(0) == DJ_OFF_NONE);
    if (!guard) CHECK(valid_of(0));
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    CHECK(wait_calls(2));
    media_drop();
}
static void test_jump_failure_banner_and_rearm(void) { rearm_case(0); }
static void test_jump_rearm_with_guard_row_on(void) { rearm_case(1); }

static void test_status_jump_lines(void)
{
    start_downer(0, 20.0);
    pj_test_call_hook(fake_moves_deck);
    page_draw();
    CHECK(text_has("Deck 1  Jump: ready") && text_has("Deck 2  Jump: ready") && !text_has("last:"));
    ts_press(0, 1);
    CHECK(wait_calls(1));
    /* F8: nothing has ticked since the call, so the worker's verdict (it reaches the Status line only in tick) is not
     * in yet: the page says "checking". wait_calls does not advance the clock. */
    page_draw();
    CHECK(text_has("last: next phrase +13.0 beats") && text_has(", checking") && !text_has(", ok"));
    /* a check that has lost its verdict says "not checked" after LJ_QUIET_MS (6 s of the UI clock) */
    atomic_fetch_add(&g_sim_ms, 6001);
    page_draw();
    CHECK(text_has(", not checked") && !text_has("checking"));
    /* then the verdict arrives on the next tick */
    CHECK(until(lj0_ok));
    page_draw();
    CHECK(text_has("last: next phrase +13.0 beats") && text_has(", ok") && !text_has("checking") && !text_has("not checked"));
    media_drop();
}

/* ---- D3: each deck's verdict is its own ---- */
static int g_mv[2]; /* what the fake deck objects do: 0 nothing, 1 move exactly, 2 move 0.6 beat too far */
static void fake_by_deck(void *self, uint32_t beat, int dir)
{
    int d = fac_deck(self);
    if (d < 0 || d > 1 || g_mv[d] == 0) return;
    double beats = (double)(beat & 0xffff) / (double)(beat >> 16) + (g_mv[d] == 2 ? 0.6 : 0.0);
    deck_pos(d, deck_pos_ms(d) + (dir ? -1.0 : 1.0) * beats * 500.0);
}
static int g_lj_side, g_lj_want;
static int lj_is(void) { return pj_test_last_jump(g_lj_side) == g_lj_want; }
static int wait_lj(int side, int want)
{
    g_lj_side = side;
    g_lj_want = want;
    return until(lj_is);
}
static void start_two_downers(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(20.0)); /* 13.0 beats to the next phrase */
    deck_down(1, 0, DOWN_MS(20.0));
    start();
    capture_both();
    CHECK(until(first_valid));
    CHECK(until(both_valid));
    pj_test_call_hook(fake_by_deck);
}
static void jump_next_on(int side) { ts_press(side, 1); }

/* M1: the other deck's rate comes from its own grid, not from the grid of the track that was on it before */
static void test_other_rate_needs_the_other_decks_own_grid(void)
{
    start_two_downers();
    g_mv[0] = g_mv[1] = 0;
    deck_set(1, 1, 1, 103, 126.0, DOWN_MS(20.0) / 1000.0, "Downer", "Downer"); /* playing at +5 % */
    ts_press(0, 1);
    CHECK(fabs(pj_test_last_other_rate(0, 1) - 1.05) < 1e-9);
    CHECK(fabs(pj_test_last_other_spb(0, 1) - 0.5) < 1e-6); /* F2: the request carries the other deck's seconds per beat (120 BPM grid) */
    steps(12);
    usleep(1000 * 1000); /* the first check ends (a miss: the fake does nothing) */
    steps(2);
    /* a track loaded on deck 2 since the last tick: its tempo says nothing about the old grid */
    deck_set(1, 1, 1, 777, 126.0, DOWN_MS(20.0) / 1000.0, "Other", "Other");
    ts_press(0, 1);
    CHECK(pj_test_last_jump(0) == LJ_CHECKING);
    CHECK(isnan(pj_test_last_other_rate(0, 1)));
    CHECK(isnan(pj_test_last_other_spb(0, 1)));
    media_drop();
}

/* deck 1's jump passes; deck 2's later one fails: deck 1 stays ok (0.1.0 wrote FAILED on it too) */
static void test_verdict_fail_stays_on_its_deck(void)
{
    start_two_downers();
    g_mv[0] = 1;
    g_mv[1] = 0;
    jump_next_on(0);
    CHECK(wait_lj(0, LJ_OK));
    g_mv[1] = 2;
    jump_next_on(1);
    CHECK(wait_lj(1, LJ_FAILED));
    CHECK(pj_test_last_jump(0) == LJ_OK && pj_test_last_jump(1) == LJ_FAILED);
    CHECK(dj_state(0) == DJ_OFF_FAILED && dj_state(1) == DJ_OFF_FAILED);
    page_draw();
    CHECK(text_has("s ago, ok") && text_has("s ago, FAILED"));
    media_drop();
}

/* deck 1's check is still open when deck 2's fails: it ended with no verdict, so it is not checked */
static void test_verdict_open_check_is_unchecked(void)
{
    start_two_downers();
    g_mv[0] = 0; /* deck 1's object does nothing: its check stays open */
    g_mv[1] = 2;
    jump_next_on(1);
    CHECK(wait_calls(1));
    usleep(300 * 1000);
    jump_next_on(0);
    CHECK(wait_calls(2));
    CHECK(wait_lj(1, LJ_FAILED));
    CHECK(wait_lj(0, LJ_UNCHECKED));
    CHECK(dj_state(0) == DJ_OFF_FAILED);
    page_draw();
    CHECK(text_has("s ago, not checked") && text_has("s ago, FAILED"));
    media_drop();
}

/* deck 2 misses after deck 1's passed jump: the miss is deck 2's, deck 1 stays ok, jumping stays on */
static void test_verdict_miss_stays_on_its_deck(void)
{
    start_two_downers();
    g_mv[0] = 1;
    g_mv[1] = 0;
    jump_next_on(0);
    CHECK(wait_lj(0, LJ_OK));
    jump_next_on(1);
    CHECK(wait_lj(1, LJ_MISSED));
    CHECK(pj_test_last_jump(0) == LJ_OK && pj_test_last_jump(1) == LJ_MISSED);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE);
    media_drop();
}

/* the hook's handler: the original first, then the facade under the deck id the builder was given */
static void test_hook_captures_by_id(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(9.0));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start(); /* nothing captured by anyone yet */
    CHECK(until(first_valid));
    g_fac[1][0] = FW_FACADE_VT;
    static unsigned char set[0x100], a1[0x20];
    *(void **)(set + FW_SET_FACADE) = g_fac[1];
    *(uint32_t *)(a1 + 8) = 1; /* the second deck */
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED && dj_state(1) == DJ_OFF_NOT_CAPTURED);
    int r = pj_test_hook(set, a1);
    CHECK((r & 1) && (r >> 1) == 0); /* the original ran, and nothing was captured yet when it did */
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED && dj_state(1) == DJ_OFF_NONE);
    /* an id past 3, an id we cannot read: ignored, but the original still runs */
    *(uint32_t *)(a1 + 8) = 4;
    r = pj_test_hook(set, a1);
    CHECK((r & 1) && dj_state(0) == DJ_OFF_NOT_CAPTURED);
    *(uint32_t *)(a1 + 8) = 0xffffffffu;
    r = pj_test_hook(set, a1);
    CHECK((r & 1) && dj_state(0) == DJ_OFF_NOT_CAPTURED);
    r = pj_test_hook(set, NULL);
    CHECK((r & 1) && dj_state(0) == DJ_OFF_NOT_CAPTURED);
    /* the wrapper returns what the original returned, and passes all eight arguments on, once */
    {
        void *args[8] = { set, a1, (void *)0x22, (void *)0x33, (void *)0x44, (void *)0x55, (void *)0x66, (void *)0x77 };
        void *seen[8] = { 0 };
        int calls = 0;
        *(uint32_t *)(a1 + 8) = 9; /* ignored id: only the pass-through is looked at */
        uintptr_t r = pj_test_hook_args(args, seen, &calls);
        CHECK(r == (uintptr_t)0x5eed1234u && calls == 1);
        CHECK(memcmp(args, seen, sizeof args) == 0);
    }
    /* deck 1 captured through the hook, then a jump goes to that object */
    *(uint32_t *)(a1 + 8) = 0;
    g_fac[0][0] = FW_FACADE_VT;
    *(void **)(set + FW_SET_FACADE) = g_fac[0];
    pj_test_hook(set, a1);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    ts_press(0, 1);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0);
    media_drop();
}

static atomic_int g_scans;
static int scan_finds_deck1(void *out[4], us_stats *st)
{
    atomic_fetch_add(&g_scans, 1);
    g_fac[0][0] = FW_FACADE_VT;
    out[0] = g_fac[0];
    st->ranges = 12;
    st->bytes = (uint64_t)40 << 20;
    st->candidates = 7;
    st->capped = 1;
    return 1;
}

/* the fallback: nothing captured by the hook, so the worker reads memory (the test's scan) after a delay */
static void test_fallback_scan(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(9.0));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    pj_test_set_scan(scan_finds_deck1, 150);
    start();
    CHECK(dj_state(0) == DJ_OFF_NOT_CAPTURED);
    CHECK(until(first_valid));
    long t0 = real_ms();
    while (dj_state(0) != DJ_OFF_NONE && real_ms() - t0 < 3000) usleep(2000);
    CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NOT_CAPTURED);
    CHECK(atomic_load(&g_scans) == 1);
    steps(3);
    CHECK(log_count("scan: 12 ranges, 40 MiB, ") == 1 && log_count(", cand 7 capped, decks 0") == 1);
    /* turning the row on again scans again, while a deck is still missing */
    pj_test_set("enabled", 0);
    step();
    pj_test_set("enabled", 1);
    step();
    t0 = real_ms();
    while (atomic_load(&g_scans) < 2 && real_ms() - t0 < 3000) usleep(2000);
    CHECK(atomic_load(&g_scans) == 2);
    media_drop();
}

static void test_no_scan_when_captured(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(9.0));
    pj_test_set_scan(scan_finds_deck1, 100);
    start();
    capture_all();
    long t0 = real_ms();
    while (real_ms() - t0 < 400) {
        step();
        usleep(5000);
    }
    CHECK(atomic_load(&g_scans) == 0 && log_count(", decks ") == 0); /* no deck scan (the tab scan logs its own line) */
    media_drop();
}

/* a deck 3 or 4 capture the hook missed starts the scan on its own, with decks 1 and 2 captured; the scan fills it */
static int scan_finds_deck3(void *out[4], us_stats *st)
{
    atomic_fetch_add(&g_scans, 1);
    g_fac[2][0] = FW_FACADE_VT;
    out[2] = g_fac[2];
    st->ranges = 1;
    return 1;
}
static void test_scan_for_missing_deck34(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(9.0));
    pj_test_set_scan(scan_finds_deck3, 100);
    start();
    capture(0);
    capture(1);
    capture(3); /* deck 3's object is the one missing */
    CHECK(dj_state(2) == DJ_OFF_NOT_CAPTURED);
    long t0 = real_ms();
    while (dj_state(2) != DJ_OFF_NONE && real_ms() - t0 < 3000) {
        step();
        usleep(2000);
    }
    CHECK(dj_state(2) == DJ_OFF_NONE && atomic_load(&g_scans) == 1);
    steps(3);
    CHECK(log_count(", decks 2") == 1);
    media_drop();
}


/* ---- fix round 1 ---- */

/* M2: a new track with the same content id (0 for a browser track) between two ticks: no jump on the old data */
static void test_ts_after_same_id_track_swap(void)
{
    start_downer(1, 42.6);
    g_deck_fn(0, AZ_DECK_LOADED, NULL); /* the core says deck 1 loaded; tick has not looked yet */
    ts_press(0, 1);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* M7 / F12: with the option on, a press on a side that shows deck 1 or 2 never reaches EP147 as the stock action:
 * with an official row on, a theme, the BROWSE screen or the 4 DECK view it is taken and the jump is made (since
 * 0.2.0 a jump does not depend on the display); with no LED frame yet it is taken and nothing happens. */
static void ts_taken_case(int what)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 1, DOWN_MS(42.6));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    fake_core(&g_core, 0, 0);
    M = az_mod_v1_entry();
    CHECK(M->init(&g_core) == 0);
    capture_both();
    pj_test_set("track-search", 1);
    if (what != 2) {
        led_send_base();
        CHECK(until(first_valid));
    } else {
        steps(10); /* no LED frame ever */
    }
    if (what == 0) g_guardv[0] = 1;
    if (what == 1) g_theme = 1;
    if (what == 3) g_view = AZ_VIEW_BROWSE;
    if (what == 4) g_decks = 4;
    step();
    in_send();
    g_in[0x0b] |= 0x04;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0); /* taken */
    steps(2);
    if (what == 2) {
        settle();
        CHECK(pj_test_jump_calls() == 0); /* the side is not known before the first LED frame: taken, nothing happens */
    } else {
        to_call(0, 45);
        CHECK(wait_calls(1)); /* a jump does not depend on the display: the press is taken and carried out */
        settle();
        CHECK(pj_test_jump_calls() == 1);
        int cd = -1, cdir = -1;
        uint32_t cb = 0;
        CHECK(call_at(0, &cd, &cb, &cdir) && cd == 0 && cb == 0x00010014u && cdir == 0);
    }
    /* held: still taken, also when the screen goes back to 2 DECK meanwhile (F5) */
    g_view = AZ_VIEW_DECK;
    g_decks = 2;
    g_theme = 0;
    g_guardv[0] = 0;
    step();
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    /* with SHIFT: stock, whatever the screen */
    g_in[0x0b] = 0;
    in_send_edit();
    if (what == 3) g_view = AZ_VIEW_BROWSE;
    g_in[0x09] |= 0x80;
    g_in[0x0b] |= 0x04;
    unsigned char copy[FLEN];
    memcpy(copy, g_in, sizeof copy);
    in_send_edit();
    CHECK(memcmp(copy, g_in, sizeof copy) == 0);
    media_drop();
}
static void test_track_search_taken_with_official_row(void) { ts_taken_case(0); }
static void test_track_search_taken_with_theme(void) { ts_taken_case(1); }
static void test_track_search_taken_before_led(void) { ts_taken_case(2); }
static void test_track_search_taken_in_browse(void) { ts_taken_case(3); }
static void test_track_search_taken_in_4_deck(void) { ts_taken_case(4); }

/* M5: the scan takes only decks that have no object, and not while the mod's row is off */
static int scan_finds_all(void *out[4], us_stats *st)
{
    atomic_fetch_add(&g_scans, 1);
    for (int i = 0; i < 4; i++) {
        g_fac[i + 0][0] = FW_FACADE_VT;
        out[i] = g_fac[(i + 1) & 3]; /* shifted: id 0 would get g_fac[1], id 1 g_fac[2], ... */
    }
    st->ranges = 1;
    return 4;
}
static void test_scan_keeps_captured_decks(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(20.0));
    deck_down(1, 0, DOWN_MS(20.0));
    pj_test_set_scan(scan_finds_all, 150);
    start();
    capture(0); /* deck 1's object from the hook; deck 2's is missing */
    CHECK(until(first_valid));
    long t0 = real_ms();
    while (dj_state(1) != DJ_OFF_NONE && real_ms() - t0 < 3000) usleep(2000);
    CHECK(dj_state(1) == DJ_OFF_NONE && atomic_load(&g_scans) == 1);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0); /* the hook's object kept */
    steps(12);
    ts_press(1, 1);
    CHECK(wait_calls(2));
    void *self = NULL;
    CHECK(pj_test_call(1, &self, &beat, &dir) && self == (void *)g_fac[2]); /* deck 2 got the scan's object for id 1 */
    media_drop();
}
static void test_no_scan_while_row_off(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(20.0));
    pj_test_set_scan(scan_finds_deck1, 150);
    start();
    pj_test_set("enabled", 0);
    long t0 = real_ms();
    while (real_ms() - t0 < 500) {
        step();
        usleep(5000);
    }
    CHECK(atomic_load(&g_scans) == 0 && dj_state(0) == DJ_OFF_NOT_CAPTURED);
    pj_test_set("enabled", 1); /* the row on again with a deck missing: the scan happens now */
    step();
    t0 = real_ms();
    while (atomic_load(&g_scans) < 1 && real_ms() - t0 < 3000) usleep(2000);
    CHECK(atomic_load(&g_scans) == 1);
    media_drop();
}

/* F1 (final review C1): the scan runs in a thread of its own. While it blocks (here 800 ms), a jump asked for on
 * the UI thread is made by the worker at once: it neither waits for the scan nor is dropped for its age. */
static atomic_int g_scan_in;
static int scan_slow(void *out[4], us_stats *st)
{
    atomic_store(&g_scan_in, 1);
    usleep(800 * 1000);
    g_fac[1][0] = FW_FACADE_VT;
    out[1] = g_fac[1];
    st->ranges = 1;
    return 1;
}
static void test_scan_does_not_delay_jumps(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_set(0, 1, 0, 103, 120.0, DOWN_MS(33.0) / 1000.0, "Downer", "Downer");
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    pj_test_set_scan(scan_slow, 100);
    start();
    capture(0); /* deck 2's object is missing: the scan runs */
    CHECK(until(first_valid));
    long t0 = real_ms();
    while (!atomic_load(&g_scan_in) && real_ms() - t0 < 3000) usleep(2000);
    CHECK(atomic_load(&g_scan_in) == 1);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 0);
    t0 = real_ms();
    int got = 0;
    while (real_ms() - t0 < 250 && !got) {
        got = pj_test_jump_calls() >= 1;
        usleep(1000);
    }
    CHECK(got);                                  /* the call came while the scan was still blocked ... */
    CHECK(dj_state(1) == DJ_OFF_NOT_CAPTURED);   /* ... (it has 800 ms) */
    CHECK(until(lj0_ok));                        /* and the jump was checked and passed, not dropped */
    t0 = real_ms();
    while (dj_state(1) != DJ_OFF_NONE && real_ms() - t0 < 3000) usleep(2000);
    CHECK(dj_state(1) == DJ_OFF_NONE);           /* the scan still did its work */
    media_drop();
}

/* F1: a refused scan thread (the third) leaves the mod loaded and working, with one log line and no scan. */
static void test_scan_thread_refused(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_set(0, 1, 0, 103, 120.0, DOWN_MS(33.0) / 1000.0, "Downer", "Downer");
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    pj_test_set_scan(scan_finds_deck1, 100);
    g_thread_refuse = 3;
    fake_core(&g_core, 0, 0);
    M = az_mod_v1_entry();
    CHECK(M->init(&g_core) == 0);
    led_send_base();
    capture(0);
    CHECK(until(first_valid));
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 0);
    CHECK(wait_calls(1)); /* jumping works */
    CHECK(until(lj0_ok));
    usleep(300 * 1000); /* the scan's delay (100 ms) is long past */
    steps(3);
    CHECK(atomic_load(&g_scans) == 0);
    CHECK(log_count("thread_start refused (scan)") == 1);
    media_drop();
}

/* F7 (final review M11): a refused worker thread must not leave the reader running: init returns 5 and the
 * reader ends. */
static void test_worker_thread_refused_stops_reader(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_set(0, 1, 0, 103, 120.0, DOWN_MS(33.0) / 1000.0, "Downer", "Downer");
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    g_thread_refuse = 2;
    g_thread_refuse_ms = 300; /* F12: the reader has long started when init is refused */
    fake_core(&g_core, 0, 0);
    M = az_mod_v1_entry();
    CHECK(M->init(&g_core) == 5);
    CHECK(log_count("thread_start refused (worker)") == 1);
    usleep(500 * 1000); /* the reader takes a while to start its first pass and may be mid-scan */
    int n1 = atomic_load(&g_thr_calls);
    usleep(500 * 1000);
    CHECK(atomic_load(&g_thr_calls) == n1); /* no thread of the mod still calls the core */
    CHECK(atomic_load(&g_thread_starts) == 2); /* the scan thread was never started */
    CHECK(pj_test_index_roots() == 0); /* F12: nor did the reader read a stick */
    media_drop();
}

/* ---- the TRACK SEARCH jump does not depend on the display (0.2.0) ------------------------------------------------- */

/* what: 0 Key in Track Title, 1 Hide Track Title, 2 the 4 DECK view, 3 BROWSE, 4 a theme, 5 right after returning
 * from BROWSE (no tick between the view change and the press). The four label surfaces exist in every case. */
static void jump_indep_case(int what)
{
    start_downer(1, 42.6);
    CHECK(g_nsurf == 4);
    if (what == 0) g_guardv[1] = 1;
    if (what == 1) g_guardv[0] = 1;
    if (what == 2) g_decks = 4;
    if (what == 3 || what == 5) g_view = AZ_VIEW_BROWSE;
    if (what == 4) g_theme = 1;
    steps(3);
    if (what == 5) {
        g_view = AZ_VIEW_DECK; /* back, and the press arrives before any tick looks */
        ts_press_notick(0, 1);
        step(); /* the first tick after the return takes the press */
    } else {
        ts_press(0, 1);
    }
    to_call(0, 45);
    CHECK(wait_calls(1));
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    int cd = -1, cdir = -1;
    uint32_t cb = 0;
    CHECK(call_at(0, &cd, &cb, &cdir) && cd == 0 && cb == 0x00010014u && cdir == 0);
    CHECK(g_nsurf == 4 && atomic_load(&g_guard_touched) == 0);
    media_drop();
}
static void test_jump_indep_key_in_title(void) { jump_indep_case(0); }
static void test_jump_indep_hide_title(void) { jump_indep_case(1); }
static void test_jump_indep_4deck(void) { jump_indep_case(2); }
static void test_jump_indep_browse(void) { jump_indep_case(3); }
static void test_jump_indep_theme(void) { jump_indep_case(4); }
static void test_jump_indep_after_return(void) { jump_indep_case(5); }

/* ... and the cases that still do not jump */
static void test_jump_indep_still_stock_or_none(void)
{
    /* with the option off and with the mod's row off: the press is stock (not taken), no call */
    start_downer(1, 42.6);
    in_send();
    pj_test_set("track-search", 0);
    steps(2);
    g_in[0x0b] |= 0x04;
    in_send();
    CHECK((g_in[0x0b] & 0x04) != 0);
    g_in[0x0b] = 0;
    in_send();
    pj_test_set("track-search", 1);
    pj_test_set("enabled", 0);
    steps(2);
    g_in[0x0b] |= 0x04;
    in_send();
    CHECK((g_in[0x0b] & 0x04) != 0);
    g_in[0x0b] = 0;
    in_send();
    pj_test_set("enabled", 1);
    steps(2);
    /* SHIFT: stock, no call */
    g_in[0x09] |= 0x80;
    g_in[0x0b] |= 0x04;
    in_send();
    CHECK((g_in[0x0b] & 0x04) != 0);
    g_in[0x09] &= (unsigned char)~0x80;
    g_in[0x0b] = 0;
    in_send();
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    /* a press after the call, before the check is done: nothing starts (the first one is made) */
    ts_press(0, 1);
    to_call(0, 45);
    CHECK(wait_calls(1));
    ts_press(0, 1);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}
static int deck3_valid(void)
{
    deck_view v;
    return pc_test_view(2, &v);
}
static int deck4_valid(void)
{
    deck_view v;
    return pc_test_view(3, &v);
}

/* a side that shows deck 3 acts on deck 3: TRACK SEARCH on side A jumps deck 3, whatever deck 1 does */
static void test_deck3_jumps_on_side_a(void)
{
    start_downer(1, 42.6);
    deck_down(2, 0, DOWN_MS(10.0)); /* deck 3 paused in the Intro */
    capture(2);
    g_decks = 4;
    g_led_base[0x0c] = 0x29; /* side A shows deck 3 */
    led_send_base();
    CHECK(until(deck3_valid));
    ts_press(0, 1); /* taken */
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 2 && dir == 0 && beat == 0x00010017u); /* 33 - 10 */
    settle();
    CHECK(pj_test_jump_calls() == 1); /* deck 1 got nothing */
    CHECK(pj_test_last_jump(2) == LJ_CHECKING && pj_test_last_jump(0) == -1);
    media_drop();
}

/* deck 4 paused at beat 40: TRACK SEARCH back on side B goes to the start of its phrase, beat 33 */
static void test_deck4_jumps_on_side_b(void)
{
    start_downer(1, 42.6);
    deck_down(3, 0, DOWN_MS(40.0));
    capture(3);
    g_decks = 4;
    g_led_base[0x44] = 0x29; /* side B shows deck 4 */
    led_send_base();
    CHECK(until(deck4_valid));
    ts_press(1, 0);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 3 && dir == 1 && beat == 0x00010007u);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    CHECK(pj_test_last_jump(3) == LJ_CHECKING);
    media_drop();
}

/* the side switches decks: the same press goes to whichever deck the LED says the side shows now */
/* 1.0.2 (review F3): a deck in a loop that its side does not show keeps its loop: the side's loop light is the other
 * deck's then, no evidence about this one. Back on the deck, TRACK SEARCH is refused "In a loop" and nothing is called,
 * after a short look away (700 ms) and a long one (3 s). */
static int label_words_is(int deck, int state, const char *words);
static void loop_light_blink(void)
{
    unsigned char f[120];
    memcpy(f, g_led_base, sizeof f);
    f[0x0a] = 0x28; /* bit 7 low: the loop light's low phase (quantize, bit 3, stays on) */
    M->on_frame(AZ_BUS_ERP_LED, f, 120);
    led_send_base();
}
static void hidden_loop(int ticks_away)
{
    start_downer(1, 42.6);
    deck_down(2, 0, DOWN_MS(10.0));
    capture(2);
    g_decks = 4;
    led_send_base();
    CHECK(until(deck3_valid));
    in_send();
    step();
    in_press(0, B_LOOP, 2); /* a 4-beat loop on deck 1 */
    step();
    for (int i = 0; i < 4; i++) { /* its light blinks while side A shows it */
        loop_light_blink();
        steps(9);
    }
    deck_view v;
    CHECK(view_of(0, &v) && v.looping == 1);
    g_led_base[0x0c] = 0x29; /* side A shows deck 3 (no loop: its light is steady) */
    led_send_base();
    steps(ticks_away);
    g_led_base[0x0c] = 0x26; /* back to deck 1 */
    led_send_base();
    step();
    CHECK(view_of(0, &v) && v.looping == 1);
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LOOP));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}
static void test_f3_hidden_loop_700ms(void) { hidden_loop(21); }
static void test_f3_hidden_loop_3s(void) { hidden_loop(91); }

/* 1.0.2 (review F4): a DECK 3 press and a TRACK SEARCH press within a frame or two of each other. The LED frame names the
 * new deck about 40 ms after the press, so until it does (at most DSEL_WAIT_MS) the side is between two decks: a press
 * there is answered "Not ready" and calls nothing, on neither deck. */
static void deck3_set_up(void)
{
    start_downer(0, 20.25); /* deck 1 paused: a press on it would jump at once */
    deck_down(2, 0, DOWN_MS(10.0));
    capture(2);
    g_decks = 4;
    led_send_base();
    CHECK(until(deck3_valid));
    in_send();
    step();
}
static void test_f4_deck_select_then_track_search(void)
{
    deck3_set_up();
    g_in[0x09] |= 0x01; /* DECK 3 (side A secondary) ... */
    in_send_edit();
    g_in[0x0b] |= 0x04; /* ... and TRACK SEARCH > in the next frame, before the LED frame shows deck 3 */
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    g_in[0x0b] = 0;
    g_in[0x09] = 0;
    in_send_edit();
    step();
    settle();
    CHECK(pj_test_jump_calls() == 0);
    CHECK(label_words_is(2, LB_REFUSED, LBT_NOTREADY));
    g_led_base[0x0c] = 0x29; /* the LED frame shows deck 3 */
    led_send_base();
    step();
    settle();
    CHECK(pj_test_jump_calls() == 0);
    ts_press(0, 1); /* the side shows deck 3 now: a press is deck 3's */
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 2);
    media_drop();
}
static void test_f4_track_search_then_deck_select(void)
{
    deck3_set_up();
    g_in[0x0b] |= 0x04; /* TRACK SEARCH > for deck 1 ... */
    in_send_edit();
    CHECK((g_in[0x0b] & 0x04) == 0);
    g_in[0x0b] = 0;
    g_in[0x09] |= 0x01; /* ... DECK 3 a frame later, and the LED frame shows deck 3 before the next tick */
    in_send_edit();
    g_in[0x09] = 0;
    in_send_edit();
    g_led_base[0x0c] = 0x29;
    led_send_base();
    step();
    settle();
    CHECK(pj_test_jump_calls() == 0); /* which deck it was for is not known: neither jumps */
    CHECK(label_words_is(2, LB_REFUSED, LBT_NOTREADY));
    media_drop();
}
static void test_f4_deck_select_times_out(void)
{
    deck3_set_up();
    g_in[0x09] |= 0x01; /* DECK 3 pressed, but the LED frame never shows deck 3 (deck 3 refused it) */
    in_send_edit();
    g_in[0x09] = 0;
    in_send_edit();
    step();
    ts_press(0, 1);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    steps(DSEL_WAIT_MS / 33 + 1); /* after DSEL_WAIT_MS the side is deck 1's again */
    ts_press(0, 1);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0);
    /* DECK 1 pressed while the side shows deck 1: no switch, the press is deck 1's at once */
    steps(12);
    g_in[0x08] |= 0x01;
    in_send_edit();
    g_in[0x08] = 0;
    in_send_edit();
    step();
    ts_press(0, 0);
    CHECK(wait_calls(2));
    CHECK(call_at(1, &deck, &beat, &dir) && deck == 0);
    media_drop();
}

static void test_side_switch_changes_the_deck(void)
{
    start_downer(0, 20.0);
    deck_down(2, 0, DOWN_MS(10.0));
    capture(2);
    g_decks = 4;
    led_send_base();
    CHECK(until(deck3_valid));
    g_led_base[0x0c] = 0x29;
    led_send_base();
    step();
    ts_press(0, 1);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 2 && beat == 0x00010017u);
    steps(12); /* the gap since the last jump */
    g_led_base[0x0c] = 0x26; /* back to deck 1 */
    led_send_base();
    step();
    ts_press(0, 1);
    CHECK(wait_calls(2));
    CHECK(call_at(1, &deck, &beat, &dir) && deck == 0 && beat == 0x0001000Du); /* 33 - 20 */
    media_drop();
}

/* a side's loop buttons go to the deck it shows; a loop on deck 3 blocks a jump of deck 3 and not of deck 1 */
static void test_loop_follows_the_shown_deck(void)
{
    start_downer(1, 42.6);
    deck_down(2, 1, DOWN_MS(20.6)); /* deck 3 plays */
    capture(2);
    g_decks = 4;
    g_led_base[0x0c] = 0x29; /* side A shows deck 3 */
    led_send_base();
    CHECK(until(deck3_valid));
    in_send(); /* the baseline */
    step();
    in_press(0, B_LOOP, 2); /* 4 BEAT */
    step();
    deck_view v3, v1;
    CHECK(pc_test_view(2, &v3) == 1 && v3.looping == 1 && v3.loop_mod == 1 && fabs(v3.loop_len - 4.0) < 1e-3);
    CHECK(pc_test_view(0, &v1) == 1 && v1.looping == 0 && v1.loop_mod == 0);
    ts_press(0, 1); /* side A: deck 3, which loops: taken, no call */
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    /* the loop ends on deck 3 (RELOOP/EXIT of side A), and the jump works there again */
    in_press(0, B_RELOOP, 3);
    step();
    CHECK(pc_test_view(2, &v3) == 1 && !v3.looping);
    steps(12);
    ts_press(0, 1); /* deck 3 is at 20.6: the bar is 21 */
    to_call(2, 21);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 2);
    media_drop();
}

/* a loop on deck 1 started while its side showed deck 1 stays on deck 1 when the side shows deck 3 */
static void test_loop_stays_on_its_deck(void)
{
    start_downer(1, 42.6);
    deck_down(2, 1, DOWN_MS(20.6));
    capture(2);
    g_decks = 4;
    led_send_base();
    CHECK(until(deck3_valid));
    in_send();
    step();
    in_press(0, B_LOOP, 2); /* side A shows deck 1: 4 BEAT on deck 1 */
    step();
    deck_view v;
    CHECK(pc_test_view(0, &v) == 1 && v.looping == 1);
    g_led_base[0x0c] = 0x29; /* side A now shows deck 3 */
    led_send_base();
    step();
    CHECK(pc_test_view(2, &v) == 1 && v.looping == 0);
    CHECK(pc_test_view(0, &v) == 1 && v.looping == 1);
    media_drop();
}

/* each of the other three decks is in the request, by its own grid and tempo; the deck's own entry is not known */
static void test_other_rates_of_three_decks(void)
{
    start_two_downers();
    g_mv[0] = g_mv[1] = 0;
    g_decks = 4;
    deck_set(1, 1, 1, 103, 126.0, DOWN_MS(20.0) / 1000.0, "Downer", "Downer"); /* +5 % */
    deck_set(2, 1, 1, 103, 114.0, DOWN_MS(20.0) / 1000.0, "Downer", "Downer"); /* -5 % */
    deck_set(3, 0, 0, 0, 0.0, 0.0, "", "");
    capture(2);
    CHECK(until(deck3_valid));
    ts_press(0, 1);
    CHECK(pj_test_last_jump(0) == LJ_CHECKING);
    CHECK(isnan(pj_test_last_other_rate(0, 0)) && isnan(pj_test_last_other_spb(0, 0)));
    CHECK(fabs(pj_test_last_other_rate(0, 1) - 1.05) < 1e-9);
    CHECK(fabs(pj_test_last_other_rate(0, 2) - 0.95) < 1e-9);
    CHECK(fabs(pj_test_last_other_spb(0, 2) - 0.5) < 1e-6);
    CHECK(isnan(pj_test_last_other_rate(0, 3)) && isnan(pj_test_last_other_spb(0, 3))); /* nothing loaded */
    media_drop();
}

/* the Status page lists all four decks */
static void test_status_four_decks(void)
{
    start_downer(1, 42.6);
    deck_down(1, 0, DOWN_MS(10.0));
    deck_down(2, 0, DOWN_MS(10.0));
    deck_down(3, 1, DOWN_MS(20.0));
    capture(2);
    capture(3);
    g_decks = 4;
    CHECK(until(deck4_valid));
    page_draw();
    CHECK(text_has("Deck 1  Jump: ready") && text_has("Deck 2  Jump: ready"));
    CHECK(text_has("Deck 3  Jump: ready") && text_has("Deck 4  Jump: ready"));
    CHECK(text_has("Deck 3: stopped") && text_has("Deck 4: plays"));
    CHECK(texts_inside(PAGE_AREA));
    CHECK(text_has("Deck 3: found") && text_has("Deck 4: found")); /* the found lines of all four decks come last */
    /* a deck that is not captured says so */
    g_fac[3][0] = 0;
    page_draw();
    CHECK(text_has("Deck 4  Jump: not found"));
    media_drop();
}

/* 1.0: jump-only: no tab row, four label surfaces that take no input, TRACK SEARCH still jumps */
static void test_jump_only_registration(void)
{
    start_downer(0, 10.0); /* paused in the Intro; start_downer waits with until(first_valid) */
    CHECK(g_nsurf == 4);
    CHECK(row_by_key("tab-panel") < 0);
    CHECK(row_by_key("enabled") == 0 && strcmp(g_rows[0].label, "Phrase Pilot") == 0 && g_page_set);
    deck_view v;
    CHECK(pc_test_view(0, &v) == 1 && v.playing == 0);
    CHECK(pc_test_view(1, &v) == 0);
    ts_press(0, 1);
    CHECK(wait_calls(1));
    media_drop();
}

/* 1.1.0 (b.sr, 2026-12-05: "no need to open the same screen twice"): the settings are Mod Menu rows under one
 * Phrase Pilot switch, so the right pane shows them as soon as the row is picked; Status is a row of its own */
static void test_rows_1_1(void) {
    static const char *const keys[6] = { "enabled", "track-search", "search-buttons", "arm-cue", "jump-label", "status" };
    static const char *const labels[6] = { "Phrase Pilot", "TRACK SEARCH jumps phrases", "SEARCH buttons",
                                           "SHIFT + pad arms cue", "Jump label", "Status" };
    static const int kinds[6] = { AZ_ROW_TOGGLE, AZ_ROW_TOGGLE, AZ_ROW_CHOICE, AZ_ROW_TOGGLE, AZ_ROW_TOGGLE, AZ_ROW_SCREEN };
    start_downer(0, 10.0);
    CHECK(g_nrows == 6);
    for (int i = 0; i < 6 && i < g_nrows; i++) {
        CHECK(strcmp(g_rows[i].key, keys[i]) == 0 && strcmp(g_rows[i].label, labels[i]) == 0 && g_rows[i].kind == kinds[i]);
        CHECK(i == 0 ? g_rows[i].parent == NULL : g_rows[i].parent && strcmp(g_rows[i].parent, "enabled") == 0);
        CHECK(i == 5 ? g_rows[i].on_change == NULL : g_rows[i].on_change != NULL);
        CHECK(g_rows[i].help && g_rows[i].help[0] && strlen(g_rows[i].label) <= 31);
        if (kinds[i] == AZ_ROW_TOGGLE) CHECK(g_rows[i].flags & AZ_ROW_DEFAULT_ON);
    }
    if (g_nrows == 6) {
        CHECK(g_rows[2].n_choices == 3 && g_rows[2].default_choice == 2 && strcmp(g_rows[2].choices[0], "Stock") == 0 &&
              strcmp(g_rows[2].choices[1], "Off") == 0 && strcmp(g_rows[2].choices[2], "Phrase") == 0);
        CHECK(g_rows[5].screen == NULL && g_page_set); /* Status opens the page */
    }
    CHECK(g_cfg_sets == 0 && g_row_sets == 0);
    media_drop();
}
static void test_row_change_applies_and_mirrors(void) { /* a tap on a row: kept for every thread, mirrored in the cfg */
    start_downer(1, 42.6);
    int r = row_by_key("track-search");
    CHECK(r >= 0);
    if (r < 0) return;
    g_rowv[r] = 0;
    g_rows[r].on_change(0, g_rows[r].user);
    CHECK(pj_test_get("track-search") == 0 && cfg_value("track-search") == 0);
    r = row_by_key("search-buttons");
    g_rowv[r] = 1;
    g_rows[r].on_change(1, g_rows[r].user);
    CHECK(pj_test_get("search-buttons") == 1 && cfg_value("search-buttons") == 1);
    r = row_by_key("enabled");
    g_rowv[r] = 0;
    g_rows[r].on_change(0, g_rows[r].user);
    CHECK(pj_test_get("enabled") == 0 && cfg_value("enabled") == 0 && pj_test_get("search-buttons") == 1);
    media_drop();
}
static void test_rows_take_the_cfg_values_as_defaults(void) { /* the 1.1.0 test builds kept the settings in the cfg */
    cfg_preset("arm-cue", 0);
    cfg_preset("search-buttons", 1);
    start_downer(0, 10.0);
    CHECK(!(g_rows[row_by_key("arm-cue")].flags & AZ_ROW_DEFAULT_ON) && g_rows[row_by_key("search-buttons")].default_choice == 1);
    CHECK(pj_test_get("arm-cue") == 0 && pj_test_get("search-buttons") == 1 && g_cfg_sets == 0);
    media_drop();
}
static void test_rows_saved_values_win(void) {
    row_preset("track-search", 0);
    row_preset("search-buttons", 0);
    start_downer(0, 10.0);
    CHECK(pj_test_get("track-search") == 0 && pj_test_get("search-buttons") == 0);
    media_drop();
}
static void test_rows_with_the_mod_off_at_start(void) { /* a child row reads 0 while Phrase Pilot is off: the cfg says what it is */
    row_preset("enabled", 0);
    row_preset("jump-label", 0);
    cfg_preset("arm-cue", 1);
    start();
    CHECK(pj_test_get("enabled") == 0 && pj_test_get("arm-cue") == 1 && pj_test_get("jump-label") == 1);
    int r = row_by_key("enabled");
    g_rowv[r] = 1;
    g_rows[r].on_change(1, g_rows[r].user);
    CHECK(pj_test_get("enabled") == 1 && pj_test_get("jump-label") == 0 && pj_test_get("arm-cue") == 1); /* the rows' own values */
    media_drop();
}
static void test_page_is_status_with_rows(void) { /* the settings are in the Mod Menu: the page is Status */
    start_downer(0, 10.0);
    page_draw();
    CHECK(g_ncheck == 0 && !text_has("TRACK SEARCH jumps phrases") && text_has("Settings: Mod Menu > Phrase Pilot"));
    CHECK(text_has("Deck 1") && texts_inside(PAGE_AREA));
    az_event tap = { AZ_EV_TAP, 0, 400, 200 }, k = { AZ_EV_KNOB, 1, 0, 0 }, c = { AZ_EV_CLICK, 0, 0, 0 };
    CHECK(g_page.on_input(&tap, g_page.user) == 0 && g_page.on_input(&k, g_page.user) == 0);
    CHECK(pj_test_get("track-search") == 1 && pj_test_get("enabled") == 1 && g_cfg_sets == 0 && g_row_sets == 0);
    CHECK(g_page.on_input(&c, g_page.user) == 1); /* reads the sticks again */
    media_drop();
}

/* 1.1: the settings page, now only for a core without Mod Menu rows */
static void test_settings_page_1_1(void) {
    g_norows = 1;
    start_downer(0, 10.0);
    CHECK(g_nrows == 0 && g_page_set);
    CHECK(pj_test_get("enabled") == 1 && pj_test_get("track-search") == 1 && pj_test_get("search-buttons") == 2); /* Phrase */
    CHECK(atomic_load(&g_id_seen) > 0 && atomic_load(&g_id_other) == 0); /* the row, the page, the settings and the banners use the id phrase-pilot */
    CHECK(pj_test_get("arm-cue") == 1 && pj_test_get("jump-label") == 1 && g_cfg_sets == 0); /* arming on by default (1.1.0); nothing written at start */
    page_draw();
    CHECK(text_has("TRACK SEARCH jumps phrases") && text_has("SHIFT + pad arms cue") && text_has("Phrase") && g_ncheck == 4);
    media_drop();
}
static void test_settings_from_cfg(void) {           /* stored values win; a bad one is the default */
    cfg_preset("search-buttons", 2); cfg_preset("jump-label", 7);
    start_downer(1, 42.6);
    CHECK(pj_test_get("search-buttons") == 2 && pj_test_get("jump-label") == 1);
    sr_press(0, 1);                                    /* Phrase: the press is taken */
    media_drop();
}
static void test_settings_tap_changes_and_saves(void) {
    g_norows = 1;
    start_downer(1, 42.6);
    az_rect a = { 32, 292, 1216, 395 };
    page_tap(a, MS_TRACK_SEARCH, -1);                  /* draws the page in a, taps the row's centre */
    CHECK(pj_test_get("track-search") == 0 && cfg_value("track-search") == 0);
    in_send();                                         /* the baseline */
    g_in[0x0b] |= 0x04; in_send(); g_in[0x0b] &= (unsigned char)~0x04; in_send(); /* stock: the frame is never edited */
    page_tap(a, MS_SEARCH, 2);
    CHECK(pj_test_get("search-buttons") == 2 && cfg_value("search-buttons") == 2);
    media_drop();
}
static void test_settings_knob_click_and_rescan(void) {
    g_norows = 1;
    start_downer(0, 10.0);
    g_page.on_enter(g_page.user);
    az_event k = { AZ_EV_KNOB, 1, 0, 0 }, c = { AZ_EV_CLICK, 0, 0, 0 }, b = { AZ_EV_BACK, 0, 0, 0 };
    CHECK(g_page.on_input(&k, g_page.user) == 1 && g_page.on_input(&k, g_page.user) == 1); /* focus 1 */
    CHECK(g_page.on_input(&c, g_page.user) == 1 && pj_test_get("track-search") == 0);
    g_page.on_enter(g_page.user);                      /* focus back to none */
    CHECK(g_page.on_input(&c, g_page.user) == 1 && pj_test_get("track-search") == 0); /* a rescan, no change */
    CHECK(g_page.on_input(&b, g_page.user) == 0);
    media_drop();
}
static void test_settings_without_cfg_service(void) {
    g_no_cfg = 1;
    g_norows = 1;
    start_downer(0, 10.0);
    CHECK(pj_test_get("arm-cue") == 1);
    page_tap((az_rect){ 32, 292, 1216, 395 }, MS_ARM_CUE, -1);
    CHECK(pj_test_get("arm-cue") == 0);                /* for the session */
    media_drop();
}

/* ---- 1.0: the label on the waveform (design 7) ---- */

static int label_words_is(int deck, int state, const char *words)
{
    pj_label l;
    return pj_test_label(deck, &l) && l.state == state && strcmp(l.words, words) == 0;
}

static void test_label_registration(void)
{
    start_downer(0, 10.0);
    CHECK(g_nsurf == 4);
    for (int i = 0; i < 4; i++) {
        CHECK(g_sdesc[i].views == AZ_VIEW_BIT(AZ_VIEW_DECK));
        CHECK(g_sdesc[i].on_input == NULL && g_sdesc[i].on_paint != NULL);
        CHECK(g_sdesc[i].layer == AZ_LAYER_OVER_EP147);
        CHECK(!g_sshown[i]);
    }
    CHECK(pj_test_get("jump-label") == 1);
    CHECK(g_ntouch_filters == 1);
    /* the touch filter passes every touch, also a tap on a view button, and takes none */
    for (int vb = VB_2; vb <= VB_4; vb++) view_tap(vb);
    az_touch t = { 0, 500, 300, 1 };
    CHECK(g_tfn(&t, NULL) == AZ_TOUCH_PASS);
    t = (az_touch){ 1, 278, 33, 1 };
    CHECK(g_tfn(&t, NULL) == AZ_TOUCH_PASS);
    media_drop();
}

static void test_label_after_paused_jump(void)
{
    start_downer(0, 10.0);
    pj_test_call_hook(fake_moves_deck); /* the deck moves, so the self-check passes and no "Jump missed" follows */
    ts_press(0, 1);
    CHECK(wait_calls(1));
    step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && l.icon == LI_TS_NEXT && strcmp(l.words, "Break") == 0);
    CHECK(l.chip == phrase_rgb(1, &DOWNER[1]) && l.count == -1 && l.suffix[0] == 0);
    CHECK(g_sshown[0] && g_splace[0].y == 106 && g_splace[0].x + g_splace[0].w == 387);
    CHECK(!g_sshown[1] && !g_sshown[2] && !g_sshown[3]);
    /* what the overlay thread paints is a copy of that label, inside the surface */
    struct az_draw d = { 0 };
    draw_reset();
    g_sdesc[0].on_paint(&d, g_splace[0], g_sdesc[0].user);
    CHECK(text_has("Break") && g_nfill > 10);
    steps(LABEL_HOLD_MS / 33 + 2);
    CHECK(!g_sshown[0]);
    CHECK(!pj_test_label(0, &l)); /* expired: cleared */
    media_drop();
}

/* a refusal: its label, the deck's row, and never a call. Deck 1 sits paused on Downer. */
static void test_label_refusals(void)
{
    start_downer(0, 1.0);
    ts_press(0, 0); /* back at the first beat of the first phrase */
    CHECK(label_words_is(0, LB_REFUSED, LBT_FIRST));
    CHECK(g_sshown[0] && g_splace[0].y == 106 && g_splace[0].x + g_splace[0].w == 387);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.icon == LI_NONE && l.chip == PHRASE_BAD_RGB && l.count == -1);
    deck_pos(0, DOWN_MS(70.0)); /* in the last phrase: forward has nothing */
    step();
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LAST));
    deck_playing(0, 1); /* a 4-beat loop is a loop of the deck */
    deck_pos(0, DOWN_MS(42.6));
    step();
    in_send();
    step();
    in_press(0, B_LOOP, 2);
    step();
    deck_view lv;
    CHECK(view_of(0, &lv) && lv.looping == 1 && lv.loop_mod == 1);
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LOOP));
    ts_press(0, 0);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LOOP));
    CHECK(g_sshown[0]);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    CHECK(pj_test_last_jump(0) == -1);
    media_drop();
}

static void test_label_refusal_no_track(void)
{
    std_sticks(1, 1);
    deck_set(0, 0, 0, 0, 0.0, 0.0, "", "");
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    capture_both();
    steps(5);
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOTRACK) && g_sshown[0] && g_splace[0].y == 106);
    ts_press(1, 0);
    CHECK(label_words_is(1, LB_REFUSED, LBT_NOTRACK) && g_sshown[1] && g_splace[1].y == 310);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* a press before the first LED frame: taken, and "Not ready" on the row of the deck its side would show */
static void test_label_refusal_not_ready(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(10.0));
    deck_down(1, 0, DOWN_MS(10.0));
    fake_core(&g_core, 0, 0);
    M = az_mod_v1_entry();
    CHECK(M->init(&g_core) == 0);
    capture_both();
    steps(10); /* no LED frame ever */
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOTREADY) && g_sshown[0] && g_splace[0].y == 106);
    ts_press(1, 1);
    CHECK(label_words_is(1, LB_REFUSED, LBT_NOTREADY) && g_sshown[1] && g_splace[1].y == 310);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* the deck's object is not captured: "Not ready" too */
static void test_label_refusal_not_captured(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(10.0));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start(); /* the hook never ran: nothing captured */
    CHECK(until(first_valid));
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOTREADY) && g_sshown[0]);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static int d0_no_analysis(void)
{
    page_draw();
    return text_has("Deck 1: no phrase analysis") || text_has("Deck 1: no analysis file") || text_has("Deck 1: no usable");
}

/* the track has no PSSI: "No phrase analysis" */
static void test_label_refusal_no_analysis(void)
{
    std_sticks(1, 0); /* Givemethat has no .EXT */
    deck_give(0, 0, GIVE_MS(10.0));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    capture_both();
    CHECK(until(d0_no_analysis)); /* the reader has answered */
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOANALYSIS) && g_sshown[0]);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* Review Focus 4: a layout the mod cannot identify shows no label anywhere, and the jump still works */
static void test_label_unknown_layout_hidden(void)
{
    start_downer(0, 10.0);
    pj_test_call_hook(fake_moves_deck);
    g_decks = 4;
    ts_press(0, 1);
    CHECK(wait_calls(1));                 /* the jump is made with no known layout */
    step();
    CHECK(pj_test_layout() == LV_NONE && !g_sshown[0] && !g_sshown[1] && !g_sshown[2] && !g_sshown[3]);
    view_tap(VB_24); step();              /* the same label, still inside its hold, now has a place */
    CHECK(pj_test_layout() == LV_TWO && g_sshown[0] && g_splace[0].y == 106);
    view_tap(VB_4); step();
    CHECK(pj_test_layout() == LV_FOUR && g_sshown[0] && g_splace[0].y == 224);
    CHECK(g_splace[0].x + g_splace[0].w == 387 && g_splace[0].h == 26);
    g_theme = 1; step(); CHECK(!g_sshown[0] && pj_test_layout() == LV_NONE);
    g_theme = 0; step(); CHECK(g_sshown[0]);
    g_view = AZ_VIEW_BROWSE; step(); CHECK(!g_sshown[0]);
    g_view = AZ_VIEW_DECK; step(); CHECK(g_sshown[0]);
    media_drop();
}

/* TRACK INFO (the "i" panel) up: the label steps aside, its hold still running; closed or unknown: as before */
static int g_ti_state = -1;
static int fake_trackinfo(long now_ms) { (void)now_ms; return g_ti_state; }
static void test_label_steps_aside_for_track_info(void)
{
    start_downer(0, 10.0);
    pj_test_call_hook(fake_moves_deck);
    pj_test_set_trackinfo(fake_trackinfo);
    g_ti_state = 1;                         /* TI_OPEN */
    ts_press(0, 1);
    CHECK(wait_calls(1));                   /* the jump is made with the panel up */
    step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    CHECK(!g_sshown[0]);                    /* not over TRACK INFO */
    g_ti_state = 0; step();                 /* TI_CLOSED: back, still inside its hold */
    CHECK(g_sshown[0] && g_splace[0].y == 106);
    g_ti_state = 1; step(); CHECK(!g_sshown[0]);
    g_ti_state = -1; step(); CHECK(g_sshown[0]); /* TI_UNKNOWN: as without the check */
    steps(LABEL_HOLD_MS / 33 + 2);
    CHECK(!g_sshown[0]);
    pj_test_set_trackinfo(NULL);
    media_drop();
}

/* With TRACK INFO up, the view buttons' places are under the panel's header: a tap there is not a view button */
static void test_view_tap_ignored_under_track_info(void)
{
    start_downer(0, 10.0);
    g_decks = 4;
    pj_test_set_trackinfo(fake_trackinfo);
    g_ti_state = 0; view_tap(VB_24); step();
    CHECK(pj_test_layout() == LV_TWO);
    g_ti_state = 1; view_tap(VB_4); step();   /* the panel's header, not the 4 DECK button */
    g_ti_state = 0; step();
    CHECK(pj_test_layout() == LV_TWO);
    view_tap(VB_4); step();                    /* closed: a view button again */
    CHECK(pj_test_layout() == LV_FOUR);
    g_ti_state = -1; view_tap(VB_24); step();  /* unknown: as before */
    CHECK(pj_test_layout() == LV_TWO);
    pj_test_set_trackinfo(NULL);
    media_drop();
}

static void test_label_phase_meter(void)   /* g_pmv = 1: the deck 1 label at y 153, deck 2 at 332 */
{
    start_downer(0, 10.0);
    pj_test_call_hook(fake_moves_deck);
    g_pmv = 1;
    ts_press(0, 1);
    CHECK(wait_calls(1));
    step();
    CHECK(label_words_is(0, LB_DONE, "Break"));
    CHECK(g_sshown[0] && g_splace[0].y == 153 && g_splace[0].x + g_splace[0].w == 387);
    ts_press(1, 1); /* deck 2 is empty: its refusal */
    CHECK(label_words_is(1, LB_REFUSED, LBT_NOTRACK));
    CHECK(g_sshown[1] && g_splace[1].y == 332);
    g_pmv = 0;
    step();
    CHECK(g_splace[0].y == 106 && g_splace[1].y == 310);
    g_pmv = 1;
    g_decks = 4;
    view_tap(VB_4);
    step();
    CHECK(pj_test_layout() == LV_FOUR && g_splace[0].y == 276 && g_splace[1].y == 380);
    media_drop();
}

static void test_label_row_off(void)       /* jump-label = 0: the jump is made, no surface shown */
{
    start_downer(0, 10.0);
    pj_test_call_hook(fake_moves_deck);
    pj_test_set("jump-label", 0);
    step();
    ts_press(0, 1);
    CHECK(wait_calls(1));
    steps(3);
    CHECK(!g_sshown[0] && !g_sshown[1] && !g_sshown[2] && !g_sshown[3]);
    CHECK(label_words_is(0, LB_DONE, "Break")); /* the label exists, it is not shown */
    ts_press(1, 1);
    CHECK(!g_sshown[1]);
    pj_test_set("jump-label", 1); /* back on, inside the hold */
    step();
    CHECK(g_sshown[0] && g_splace[0].y == 106);
    pj_test_set("jump-label", 0);
    step();
    CHECK(!g_sshown[0]);
    media_drop();
}

static int d0_missed(void) { return pj_test_last_jump(0) == LJ_MISSED; }

/* D10: a miss shows the label when a label can show, the banner when it cannot */
static void test_jump_missed_label_not_banner(void)
{
    start_downer(0, 20.0); /* stopped: the check window is 500 ms; the deck object does not move the deck */
    ts_press(0, 1);
    CHECK(wait_calls(1));
    CHECK(until(d0_missed));
    CHECK(label_words_is(0, LB_REFUSED, LBT_MISSED) && g_sshown[0] && g_splace[0].y == 106);
    settle();
    CHECK(banner_count("did not happen") == 0 && banner_total() == 0);
    CHECK(dj_state(0) == DJ_OFF_NONE);
    /* in BROWSE no label can show: the banner stays */
    g_view = AZ_VIEW_BROWSE;
    steps(12);
    ts_press(0, 1);
    CHECK(wait_calls(2));
    long t0 = real_ms();
    while (banner_total() == 0 && real_ms() - t0 < 3000) usleep(2000);
    CHECK(banner_total() == 1 && banner_count("Phrase Pilot: jump did not happen") == 1);
    CHECK(banner_ms_of("jump did not happen") == 3000);
    media_drop();
}

static int d0_failed(void) { return pj_test_last_jump(0) == LJ_FAILED; }

/* D10: a failure shows "Jumping is off" and keeps the banner */
static void test_jumping_off_label_and_banner(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(20.0));
    deck_down(1, 0, DOWN_MS(5.0));
    start();
    capture_both();
    CHECK(until(first_valid));
    pj_test_call_hook(fake_moves_other); /* the object of deck 1 moves deck 2: the check fails */
    ts_press(0, 1);
    CHECK(wait_calls(1));
    CHECK(until(d0_failed));
    CHECK(dj_state(0) == DJ_OFF_FAILED);
    CHECK(label_words_is(0, LB_REFUSED, LBT_OFF) && g_sshown[0] && g_splace[0].y == 106);
    long t0 = real_ms();
    while (banner_total() == 0 && real_ms() - t0 < 3000) usleep(2000);
    CHECK(banner_total() == 1 && banner_count("Phrase Pilot: jump failed, jumping is off") == 1);
    /* a press while jumping is off: the same label, and no call */
    steps(LABEL_HOLD_MS / 33 + 2);
    CHECK(!g_sshown[0]);
    ts_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_OFF) && g_sshown[0]);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}

/* the Status page's layout line (D19) */
static void test_status_layout_line(void)
{
    start_downer(0, 10.0);
    page_draw();
    CHECK(text_has("Label: two decks") && !text_has("Label: off"));
    g_decks = 4;
    page_draw();
    CHECK(text_has("Label: off: tap a view button"));
    view_tap(VB_4);
    page_draw();
    CHECK(text_has("Label: four decks"));
    view_tap(VB_24);
    page_draw();
    CHECK(text_has("Label: two decks"));
    g_theme = 1;
    page_draw();
    CHECK(text_has("Label: off: theme") && !text_has("Label: two decks"));
    g_theme = 0;
    pj_test_set("jump-label", 0);
    page_draw();
    CHECK(text_has("Label: off: row"));
    CHECK(texts_inside(PAGE_AREA));
    media_drop();
}

/* Key in Track Title / Hide Track Title: the mod does not look at them at all */
static void test_guard_rows_change_nothing(void)
{
    start_downer(1, 42.6);
    CHECK(valid_of(0));
    g_guardv[0] = 1;
    g_guardv[1] = 1;
    steps(10);
    CHECK(valid_of(0)); /* the count as without them */
    ts_press(0, 1);
    to_call(0, 45);
    CHECK(wait_calls(1));
    settle();
    CHECK(pj_test_jump_calls() == 1);
    CHECK(g_rows[row_by_key("enabled")].available == NULL);
    CHECK(atomic_load(&g_guard_touched) == 0); /* neither looked up nor read */
    media_drop();
}


/* ---- 1.0: TRACK SEARCH on a playing deck waits for the bar (pending.c wired in) ---- */

/* the name of a phrase of the fixtures (mood 1) */
static const char *pname(const pssi_entry *e) { return phrase_name(phrase_family(1, e->kind)); }

/* deck 1 on Givemethat (playing or stopped at beat p), deck 2 empty; both deck objects captured */
static void start_give(int playing, double p)
{
    std_sticks(1, 1);
    deck_give(0, playing, GIVE_MS(p));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    capture_both();
    CHECK(until(first_valid));
}

/* the deck is carried (in sub-beat hops, a tick each, as a playing deck is) from beat `from` to beat `to` of Downer:
 * a hop of more than a beat between two ticks reads as "moved by something else" and cancels the action. Within a hop
 * the worker sees the deck play (deck_walk), so its F1 jump rule does not fire either. */
static void walk_down(int deck, double from, double to)
{
    for (double p = from; p < to;) {
        p = p + 0.6 < to ? p + 0.6 : to;
        deck_walk(deck, DOWN_MS(p));
        step();
    }
}

/* F7: a loaded deck that reports an unknown position (-1 s) while its jump is checked is not judged on it: the check
 * ends with a drop, never "jump failed" (which would turn jumping off) */
static void test_f7_unknown_position_is_no_failure(void)
{
    start_downer(1, 42.6); /* the facade does nothing: the deck does not move */
    ts_press(0, 1);
    to_call(0, 45);
    CHECK(wait_calls(1));
    deck_pos(0, -1000.0);
    long t0 = real_ms();
    while (pj_test_verdict(0) == 0 && real_ms() - t0 < 3000) usleep(500);
    CHECK((pj_test_verdict(0) & 7) == DJ_EV_DROP);
    CHECK(banner_count("Phrase Pilot: jump failed, jumping is off") == 0 && dj_state(0) == DJ_OFF_NONE);
    media_drop();
}

/* F8: another track with the same content id (0 for browser tracks) and no load event while a jump is checked: the
 * tick sees the new title, so the worker must see a new track too and drop the check, not judge the new track's
 * position as the jump (a failure would turn jumping off). A waiting request is cancelled by the engine already. */
static void test_f8_silent_swap_drops_the_check(void)
{
    start_downer(1, 42.6); /* the facade does nothing: the deck does not move */
    ts_press(0, 1);
    to_call(0, 45);
    CHECK(wait_calls(1));
    deck_set(0, 1, 1, 103, 120.0, 100.0, "Other", "Other"); /* no g_deck_fn: the core said nothing */
    step();
    long t0 = real_ms();
    while (pj_test_verdict(0) == 0 && real_ms() - t0 < 3000) usleep(500);
    CHECK((pj_test_verdict(0) & 7) == DJ_EV_DROP);
    CHECK(banner_count("Phrase Pilot: jump failed, jumping is off") == 0 && dj_state(0) == DJ_OFF_NONE);
    media_drop();
}

/* I1 (1.0.2 review): with QUANTIZE on, a hot cue or a BEAT JUMP pressed in the last beat runs at the bar, where the
 * worker sees no move before its call. The press itself ends the deck's waiting action. */
#define B_JUMP 0x09 /* BEAT JUMP: bit 5 +, bit 6 - */
static void i1_waits(void)
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
}
static void i1_no_call(void)
{
    to_call(0, 45);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}
static void test_i1_beat_jump_pad_cancels_the_wait(void)
{
    i1_waits();
    in_press(0, B_MODE, 3); /* BEAT JUMP */
    in_press(0, B_PAD, 0);
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    i1_no_call();
}
static void test_i1_jump_button_cancels_the_wait(void)
{
    i1_waits();
    in_press(0, B_JUMP, 5);
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    i1_no_call();
}
static void test_i1_hot_cue_cancels_the_wait_an_empty_pad_does_not(void)
{
    g_tw_ncue = 1;
    g_tw_cue[0] = (cue_entry){ 1, 1, 1, 0, (uint32_t)DOWN_MS(13.0), 0 }; /* hot cue A at beat 13 */
    i1_waits();
    in_press(0, B_MODE, 0); /* HOT CUE */
    in_press(0, B_PAD, 1);  /* pad B is empty: it stores a cue, the deck does not move */
    step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    in_press(0, B_PAD, 0);  /* hot cue A */
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    i1_no_call();
}

/* I1: a pad that was empty stored a cue at its first press: its next press moves the deck */
static void test_i1_a_pad_that_stored_a_cue_cancels_next_time(void)
{
    i1_waits();
    in_press(0, B_MODE, 0); /* HOT CUE; the track has no hot cues */
    in_press(0, B_PAD, 2);  /* pad C stores one */
    step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    in_press(0, B_PAD, 2);  /* pad C again: the deck goes there */
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    i1_no_call();
}

static void test_bar_jump_waits_for_the_bar(void) /* Q on (the LED base) */
{
    start_downer(1, 42.6);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    settle();
    pj_label l;
    CHECK(pj_test_jump_calls() == 0 && pj_test_label(0, &l) && l.state == LB_WAITS && l.count == 3);
    deck_pos(0, DOWN_MS(43.5));
    step();
    settle();
    CHECK(pj_test_jump_calls() == 0 && pj_test_label(0, &l) && l.count == 2);
    deck_walk(0, DOWN_MS(44.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    step();
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    media_drop();
}

static void test_bar_jump_q_off_calls_on_beat_1(void)
{
    start_downer(1, 42.6);
    send_quantize_led(0);
    step();
    ts_press(0, 1);
    walk_down(0, 42.6, 44.9);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    deck_pos(0, DOWN_MS(45.0) + 1.0);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    media_drop();
}

static void test_bar_jump_retimed_on_quantize_change(void) /* Review Focus 1 */
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    send_quantize_led(0);
    step();
    walk_down(0, 42.6, 44.9);
    settle();
    CHECK(pj_test_jump_calls() == 0); /* with Q on the call point (44.84) is past: Q off waits for beat 1 */
    deck_pos(0, DOWN_MS(45.0) + 1.0);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    media_drop();
}

static void test_bar_jump_late_cancelled(void)
{
    start_downer(1, 42.6);
    send_quantize_led(0);
    step();
    ts_press(0, 1);
    walk_down(0, 42.6, 44.9);
    deck_pos(0, DOWN_MS(45.2)); /* past the Q-off window, with no tick in between */
    usleep(20 * 1000);
    step();
    CHECK(pj_test_jump_calls() == 0);
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    media_drop();
}

static void test_bar_jump_extra_presses(void) /* Givemethat: 1, 65, 97, 129 ... */
{
    start_give(1, 70.3);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.count == 3 && l.suffix[0] == 0);
    CHECK(l.chip == phrase_rgb(1, &GIVE[2]));
    ts_press(0, 1);
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.count == 3 && strcmp(l.suffix, "2 phrases") == 0);
    CHECK(strcmp(l.words, pname(&GIVE[3])) == 0);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    deck_walk(0, GIVE_MS(72.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010038u && dir == 0);
    media_drop();
}

static void test_bar_jump_extra_back_cancels(void)
{
    start_give(1, 70.3);
    ts_press(0, 1);
    ts_press(0, 0); /* back to "no jump" */
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    deck_pos(0, GIVE_MS(72.9));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static void test_ts_first_bar_goes_back(void)
{
    start_give(1, 66.0);
    ts_press(0, 0);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_TS_PREV);
    deck_walk(0, GIVE_MS(68.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010044u && dir == 1);
    media_drop();
}

static void cancel_case(int what) /* Review Focus 2 */
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    switch (what) {
    case 0: deck_pos(0, DOWN_MS(20.0)); break;                 /* hot cue */
    case 1: in_press(0, B_LOOP, 2); break;                     /* 4-beat loop */
    case 2: deck_playing(0, 0); break;                         /* stopped */
    case 3: deck_give(0, 1, GIVE_MS(42.6)); break;             /* another track */
    case 4: pj_test_set("enabled", 0); break;          /* mod off */
    }
    steps(2);
    pj_label l;
    CHECK(what == 4 ? !g_sshown[0] : (pj_test_label(0, &l) && l.state == LB_CANCELLED));
    deck_pos(0, DOWN_MS(44.9));
    settle();
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}
static void test_bar_jump_cancel_hot_cue(void) { cancel_case(0); }
static void test_bar_jump_cancel_loop(void) { cancel_case(1); }
static void test_bar_jump_cancel_stop(void) { cancel_case(2); }
static void test_bar_jump_cancel_load(void) { cancel_case(3); }
static void test_bar_jump_cancel_mod_off(void) { cancel_case(4); }

static void test_bar_jump_cancel_on_side_switch(void) /* Review Focus 3 */
{
    start_downer(1, 42.6);
    deck_down(2, 1, DOWN_MS(10.0));
    capture_all();
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    g_led_base[0x0c] = 0x29; /* side A shows deck 3 */
    led_send_base();
    step();
    CHECK(!g_sshown[0]);
    CHECK(pj_test_label(0, &l) && l.state == LB_CANCELLED);
    deck_pos(0, DOWN_MS(44.9));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static void test_press_after_call_ignored(void) /* Review Focus 5 */
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    deck_walk(0, DOWN_MS(44.9));
    CHECK(wait_calls(1));
    ts_press(0, 1);
    steps(3);
    settle();
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}

/* a press that is refused while an action waits (a step past the last phrase) shows its refusal for a while and keeps
 * the pending action: its label comes back with the count it has by then */
static void test_refused_step_keeps_pending_and_restores_label(void)
{
    start_downer(1, 41.2); /* the bar is beat 45 */
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.words, pname(&DOWNER[2])) == 0 && l.count == 4);
    ts_press(0, 1); /* Drop is the last phrase: nothing follows */
    CHECK(label_words_is(0, LB_REFUSED, LBT_LAST));
    double p = 41.2;
    for (int i = 0; i < 15; i++) { /* half a second, the count changes in between: the refusal stays */
        p += 33.0 / 500.0;
        deck_walk(0, DOWN_MS(p));
        step();
    }
    CHECK(label_words_is(0, LB_REFUSED, LBT_LAST));
    for (int i = 0; i < LABEL_HOLD_MS / 33 - 14; i++) { /* the refusal has been shown for 31 ticks, 1023 ms */
        p += 33.0 / 500.0;
        deck_walk(0, DOWN_MS(p));
        step();
    }
    CHECK(p < 44.0 && pj_test_jump_calls() == 0);
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.words, pname(&DOWNER[2])) == 0);
    CHECK(l.count == count_beats(45.0 - p));
    deck_walk(0, DOWN_MS(44.9)); /* it is still pending: it goes out on the bar */
    CHECK(wait_calls(1));
    media_drop();
}


static int d0_label_gone(void) { pj_label l; return !pj_test_label(0, &l); }

/* ---- the engine's answer races the worker (apply_out): a hook runs first in apply_out, on the UI thread ---- */

/* the worker makes the call while the UI's cancel of that request is on its way: dj_cancel finds it started */
static void hook_call_before_cancel(int deck, const pa_out *o)
{
    (void)deck;
    if (!o->cancel_seq) return;
    deck_walk(0, DOWN_MS(44.9));
    CHECK(wait_calls(1));
    long t0 = real_ms();
    while (dj_fired_seq(0) == 0 && real_ms() - t0 < 1000) usleep(500);
}

static void test_cancel_races_the_call(void) /* ruling 3: the jump already started */
{
    start_downer(1, 42.6);
    /* the deck object does nothing until the test moves the deck: the press below lands in the check */
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    pj_test_apply_hook(hook_call_before_cancel);
    ts_press(0, 0); /* back to "no jump": the cancel arrives after the call started */
    pj_test_apply_hook(NULL);
    CHECK(pj_test_jump_calls() == 1);
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && l.state != LB_CANCELLED && l.icon == LI_TS_NEXT);
    ts_press(0, 1); /* D22: the slot is fired, nothing starts */
    steps(2);
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    deck_pos(0, DOWN_MS(64.5)); /* the jump takes effect */
    CHECK(until(lj0_ok)); /* the verdict (a pass) frees the slot ... */
    steps(2);
    ts_press(0, 0); /* ... so a press works again: the deck is at beat 44.9 */
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_TS_PREV);
    media_drop();
}

/* The request ends with no call: the deck stops for a moment, the worker drops the queued request (a stop), and the
 * hook waits for its verdict to be stored (no sleep), then the deck plays on. dj_cancel then finds nothing in flight
 * (DJ_CXL_GONE). The engine's world is the tick's snapshot, so it still sees the deck playing. */
static void request_ends_with_no_call(void)
{
    deck_playing(0, 0);
    long t0 = real_ms();
    while (pj_test_verdict(0) == 0 && real_ms() - t0 < 2000) usleep(500);
    CHECK(pj_test_verdict(0) != 0);
    deck_playing(0, 1);
}
static void hook_request_dropped(int deck, const pa_out *o)
{
    (void)deck;
    if (o->cancel_seq) request_ends_with_no_call();
}

static void test_cancel_of_a_vanished_request_frees_the_slot(void)
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    pj_test_apply_hook(hook_request_dropped);
    ts_press(0, 0); /* back to "no jump": the DJ asked for a cancel of a request that is already gone */
    pj_test_apply_hook(NULL);
    CHECK(pj_test_jump_calls() == 0 && dj_fired_seq(0) == 0);
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    steps(3); /* the verdict of the dropped request arrives and changes nothing */
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    ts_press(0, 1); /* the slot is free */
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_TS_NEXT);
    to_call(0, 45);
    CHECK(wait_calls(1));
    media_drop();
}

/* a replacement press whose old request is gone: the new target's request is made, the press is not lost */
static void test_replacement_of_a_vanished_request_is_made(void)
{
    start_give(1, 70.3);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1); /* Drop at 97 */
    pj_test_apply_hook(hook_request_dropped);
    ts_press(0, 1); /* "2 phrases": 129 */
    pj_test_apply_hook(NULL);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.suffix, "2 phrases") == 0);
    CHECK(pj_test_last_jump(0) == LJ_CHECKING);
    steps(3);
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.suffix, "2 phrases") == 0); /* the old verdict is ignored */
    deck_walk(0, GIVE_MS(72.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010038u && dir == 0);
    media_drop();
}

/* the worker claims the request (FIRING) and is held before it stores dj_fired_seq and calls: the UI's cancel finds it
 * claimed, so the jump stands (no Cancelled, the slot is fired); released, the call is made, its verdict frees the slot */
static atomic_int g_ac_held, g_ac_release;
static void hook_after_claim(int deck)
{
    if (deck != 0 || atomic_load(&g_ac_held)) return; /* once */
    atomic_store(&g_ac_held, 1);
    long t0 = real_ms();
    while (!atomic_load(&g_ac_release) && real_ms() - t0 < 5000) usleep(200);
}

static void test_cancel_races_the_claim(void)
{
    start_downer(1, 42.6);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    dj_test_after_claim = hook_after_claim;
    deck_walk(0, DOWN_MS(44.9)); /* the window opens: the worker claims and stops in the hook */
    long t0 = real_ms();
    while (!atomic_load(&g_ac_held) && real_ms() - t0 < 2000) usleep(200);
    CHECK(atomic_load(&g_ac_held));
    CHECK(dj_fired_seq(0) == 0 && pj_test_jump_calls() == 0); /* the window apply_out used to read wrongly */
    ts_press(0, 0); /* back to "no jump": dj_cancel finds the request FIRING */
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && l.icon == LI_TS_NEXT); /* the jump, not Cancelled */
    atomic_store(&g_ac_release, 1);
    CHECK(wait_calls(1)); /* the call is made after all */
    dj_test_after_claim = NULL;
    /* (a press on a fired slot is ignored, D22: test_pending; here the verdict can free the slot at any moment, so a press
     * would race it: 4 runs in 30 failed) */
    CHECK(until(lj0_ok)); /* the verdict frees the slot ... */
    steps(2);
    ts_press(0, 0); /* ... so a press works again: the deck is at beat 64.1 */
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_TS_PREV);
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}

/* a request the deck program refuses after the engine took the press (here the facade's vtable is clobbered for the
 * moment): the pending action ends, Cancelled replaces the waiting label, no call is made later */
static void hook_clobber_facade(int deck, const pa_out *o)
{
    (void)deck;
    if (o->req == PR_AT) g_fac[0][0] = 0;
}

static void test_refused_timed_request_cancels(void)
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    pj_test_apply_hook(hook_clobber_facade);
    send_quantize_led(0); /* QUANTIZE changes: the call is re-timed, the old request is withdrawn, the new one is refused */
    step();
    pj_test_apply_hook(NULL);
    g_fac[0][0] = FW_FACADE_VT;
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    CHECK(pj_test_last_jump(0) == LJ_CHECKING); /* the first request's line stays; the refused one made none */
    deck_pos(0, DOWN_MS(45.0) + 1.0);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    ts_press(0, 1); /* the slot is free */
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    media_drop();
}

/* a timed request carries the other decks' seconds per beat (their rates are the worker's at the call) */
static void test_timed_request_carries_other_spb(void)
{
    start_downer(1, 42.6);
    deck_set(1, 1, 1, 103, 126.0, DOWN_MS(20.0) / 1000.0, "Downer", "Downer");
    CHECK(until(both_valid));
    ts_press(0, 1);
    CHECK(pj_test_last_jump(0) == LJ_CHECKING);
    CHECK(isnan(pj_test_last_other_spb(0, 0)) && fabs(pj_test_last_other_spb(0, 1) - 0.5) < 1e-6);
    CHECK(isnan(pj_test_last_other_spb(0, 2)) && isnan(pj_test_last_other_spb(0, 3)));
    CHECK(isnan(pj_test_last_other_rate(0, 1))); /* the worker works it out at the call */
    media_drop();
}


/* a fired jump whose deck then unloads still ends: the slot is freed by the verdict (a drop), so a press after the
 * next load works */
static void test_fired_jump_then_unload_frees_the_slot(void)
{
    start_downer(1, 42.6);
    ts_press(0, 1);
    deck_walk(0, DOWN_MS(44.9));
    CHECK(wait_calls(1)); /* the call is out, the check is open */
    deck_set(0, 0, 0, 0, 0.0, 0.0, "", "");
    g_deck_fn(0, AZ_DECK_EJECTED, NULL);
    steps(4);
    settle();
    steps(4);
    deck_down(0, 1, DOWN_MS(42.6));
    g_deck_fn(0, AZ_DECK_LOADED, NULL);
    CHECK(until(first_valid));
    steps(LABEL_HOLD_MS / 33 + 2);
    CHECK(until(d0_label_gone));
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS); /* not swallowed */
    deck_walk(0, DOWN_MS(44.9));
    CHECK(wait_calls(2));
    media_drop();
}

/* a paused back press in the first beat of a phrase goes to the previous phrase (0.2.2's rule): the label names the
 * phrase the deck lands on */
static void test_paused_back_label_names_the_landing(void)
{
    start_downer(0, 33.3); /* 0.3 beat into the Break (starts at 33): back lands on the Intro, beat 1 */
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 0);
    CHECK(wait_calls(2));
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && l.icon == LI_TS_PREV);
    CHECK(strcmp(l.words, pname(&DOWNER[0])) == 0 && l.chip == phrase_rgb(1, &DOWNER[0]));
    int deck = -1, dir = -1;
    uint32_t b0 = 0, b1 = 0;
    CHECK(call_at(0, &deck, &b0, &dir) && dir == 1 && b0 == 0x00010020u); /* 32 beats back */
    CHECK(call_at(1, &deck, &b1, &dir) && dir == 1 && b1 == (300u | (1000u << 16)));
    settle();
    CHECK(fabs(deck_pos_ms(0) - DOWN_MS(1.0)) < 1.0);
    media_drop();
}

/* 1.0.1 (b.sr's deck test: "it only fails on the track's first beat"): a paused deck parked on the first beat that reads
 * a hair before beat 1 (39.5 ms, beat 0.999) jumps to the Break like anywhere else, no "Not ready" */
static void test_paused_jump_from_the_first_beat(void)
{
    start_downer(0, 0.999);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    CHECK(wait_calls(2));
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, pname(&DOWNER[1])) == 0);
    int deck = -1, dir = -1;
    uint32_t b0 = 0, b1 = 0;
    CHECK(call_at(0, &deck, &b0, &dir) && deck == 0 && dir == 0 && b0 == 0x00010020u); /* 32 beats */
    CHECK(call_at(1, &deck, &b1, &dir) && dir == 0 && b1 == (1u | (1000u << 16)));
    settle();
    CHECK(fabs(deck_pos_ms(0) - DOWN_MS(33.0)) < 1.0);
    media_drop();
}

/* ---- Task 7: the SEARCH buttons row (Stock / Off / Phrase) ---- */

#define SRCH_STOCK 0
#define SRCH_OFF 1
#define SRCH_PHRASE 2
static void set_search_row(int v) { pj_test_set("search-buttons", v); }
/* a call's beat count is whole bars: a multiple of 4 */
static int whole_bars(uint32_t beat) { return (beat & 0xffff) % 4 == 0 && (beat & 0xffff) > 0; }

/* 1.1.0: SEARCH buttons is Phrase by default: a press is taken without touching the setting. Stock passes them on */
static void test_search_phrase_default(void)
{
    start_downer(1, 42.6);
    CHECK(pj_test_get("search-buttons") == 2 && cfg_value("search-buttons") == -1);
    sr_press(0, 1); /* taken: the frame is edited */
    media_drop();
}
static void test_search_stock_passes(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_STOCK);
    sr_press_stock(0, 1);
    sr_press_stock(0, 0);
    sr_press_stock(1, 1);
    settle();
    pj_label l;
    CHECK(!pj_test_label(0, &l) && !pj_test_label(1, &l));
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static void test_search_off_eats(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_OFF);
    /* SHIFT held: the press passes, no label */
    g_in[0x09] |= 0x80;
    sr_press_stock(0, 1);
    g_in[0x09] &= (unsigned char)~0x80;
    pj_label l;
    CHECK(!pj_test_label(0, &l));
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_SEARCHOFF) && g_sshown[0]);
    sr_press(0, 0);
    CHECK(label_words_is(0, LB_REFUSED, LBT_SEARCHOFF));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static void test_search_hold_until_release(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_OFF);
    g_in[0x0b] |= 0x02;
    for (int i = 0; i < 3; i++) {
        in_send_edit();
        CHECK((g_in[0x0b] & 0x02) == 0);
        g_in[0x0b] |= 0x02; /* the bus delivers the held button again */
    }
    set_search_row(SRCH_STOCK); /* the row changes while the button is held: still ours until release */
    in_send_edit();
    CHECK((g_in[0x0b] & 0x02) == 0);
    g_in[0x0b] |= 0x02;
    in_send_edit();
    CHECK((g_in[0x0b] & 0x02) == 0);
    g_in[0x0b] = 0;
    in_send_edit();
    step();
    sr_press_stock(0, 0); /* a new press is stock */
    media_drop();
}

static void test_search_repeat(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_PHRASE);
    pj_test_call_hook(fake_moves_deck);
    sr_press(0, 0);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_S_BACK && l.count == 23 &&
          strcmp(l.words, "Repeat Intro") == 0);
    deck_walk(0, DOWN_MS(32.9)); /* walked with no tick in between: to a tick, a move of more than a beat is a hot cue */
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010020u && dir == 1 && whole_bars(beat));
    step();
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    media_drop();
}

static void test_search_skip(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_PHRASE);
    pj_test_call_hook(fake_moves_deck);
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_S_FWD && strcmp(l.words, "Skip Break") == 0);
    deck_walk(0, DOWN_MS(32.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010020u && dir == 0 && whole_bars(beat));
    step();
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    media_drop();
}

static void test_search_last_beat_next_phrase(void)
{
    start_downer(1, 32.3);
    set_search_row(SRCH_PHRASE);
    pj_test_call_hook(fake_moves_deck);
    sr_press(0, 0); /* in the last beat of the Intro: the next phrase, the Break, is repeated */
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.count == 33 && strcmp(l.words, "Repeat Break") == 0);
    deck_pos(0, DOWN_MS(32.4));
    step();
    settle();
    CHECK(pj_test_jump_calls() == 0);
    deck_walk(0, DOWN_MS(64.9)); /* walked with no tick in between: the worker sees it play, the engine does not cancel */
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010020u && dir == 1 && whole_bars(beat));
    media_drop();
}

static void test_search_second_press_cancels(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_PHRASE);
    sr_press(0, 0);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    deck_pos(0, DOWN_MS(32.9));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

static void test_search_replaces_ts(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_PHRASE);
    ts_press(0, 1); /* the bar at 13 */
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    sr_press(0, 0);
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.words, "Repeat Intro") == 0);
    deck_walk(0, DOWN_MS(12.1)); /* the TRACK SEARCH call point: nothing must be called */
    settle();
    CHECK(pj_test_jump_calls() == 0);
    deck_walk(0, DOWN_MS(32.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010020u && dir == 1 && whole_bars(beat));
    settle();
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}

static void test_search_paused(void)
{
    start_downer(0, 10.0);
    set_search_row(SRCH_PHRASE);
    sr_press(0, 0); /* D6: nothing pending, nothing happens */
    pj_label l;
    CHECK(!pj_test_label(0, &l));
    sr_press(0, 1); /* the start with the phrase: no other deck plays */
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOPLAYING));
    settle();
    CHECK(pj_test_jump_calls() == 0 && pj_test_play_calls() == 0);
    media_drop();
}

/* ---- Start with the phrase: deck 1 (index 0) Downer paused, deck 2 (index 1) Givemethat playing ---- */

/* the fake play facade: the deck starts (its flag flips and it moves a little) */
static void fake_play_moves(void *self, uint32_t a1, uint32_t a2)
{
    (void)a1;
    (void)a2;
    int d = pfac_deck(self);
    if (d < 0) return;
    deck_playing(d, 1);
    deck_pos(d, deck_pos_ms(d) + 3.0);
}
/* ... one that starts ANOTHER deck instead (deck 3, index 2) and leaves its own */
static void fake_play_wrong(void *self, uint32_t a1, uint32_t a2)
{
    (void)a1;
    (void)a2;
    if (pfac_deck(self) == 0) deck_playing(2, 1);
}

static void start_start(double p_paused, double p_ref)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(p_paused));
    deck_give(1, 1, GIVE_MS(p_ref));
    start();
    capture_both();
    CHECK(until(both_valid));
    set_search_row(SRCH_PHRASE);
}
/* the playing deck (index 1) is carried in half-beat hops, a tick each, as a playing deck is, up to beat `to`: a hop of
 * more than a beat between two ticks reads as "moved by something else" and cancels the action */
static void creep_ref(double from, double to)
{
    for (double b = from + 0.5; b <= to + 1e-9; b += 0.5) {
        deck_walk(1, GIVE_MS(b));
        step();
    }
}
/* the playing deck into the call window of a start whose paused deck is parked on its target (lead 0), without a
 * tick: the change is beat `at`; the call is due START_LATENCY_MS before it */
static void into_window(double at) { deck_pos(1, GIVE_MS(at) - START_LATENCY_MS + 0.5); }
static int ds_verdict_is(int deck, int ev) { return (int)(pj_test_ds_verdict(deck) & 7) == ev; }
static int ds_pass0(void) { return ds_verdict_is(0, DS_EV_PASS); }

static void test_start_with_phrase(void)
{
    start_start(33.0, 53.0);
    pj_test_play_hook(fake_play_moves);
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_PLAY && strcmp(l.words, "Start with deck 2") == 0);
    CHECK(l.count == 12 && l.chip == phrase_rgb(1, &DOWNER[1]) && l.suffix[0] == 0);
    creep_ref(53.0, 64.0);
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.count == 1);
    CHECK(pj_test_play_calls() == 0 && pj_test_jump_calls() == 0);
    into_window(65.0); /* no step: the worker sees it */
    CHECK(wait_play_calls(1));
    void *self = NULL;
    uint32_t a1 = 99, a2 = 99;
    CHECK(pj_test_play_call(0, &self, &a1, &a2) && pfac_deck(self) == 0 && a1 == PLAY_ARG1 && a2 == PLAY_ARG2);
    step(); /* the fired number reaches the engine */
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && l.icon == LI_PLAY && strcmp(l.words, "Start with deck 2") == 0);
    CHECK(until(ds_pass0)); /* the deck moved: a pass */
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    settle();
    CHECK(pj_test_play_calls() == 1 && pj_test_jump_calls() == 0);
    page_draw();
    CHECK(text_has("Start: latency not measured yet")); /* F3: one start is no basis for the median: the line says so until three starts were taken */
    media_drop();
}

static void test_start_refusals(void)
{
    start_start(33.0, 53.0);
    deck_playing(1, 0);
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOPLAYING));
    deck_playing(1, 1);
    deck_pos(0, DOWN_MS(100.0)); /* no phrase start at or after it */
    step();
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LAST));
    settle();
    CHECK(pj_test_play_calls() == 0);
    media_drop();
}

/* D13: MASTER is known only for the decks the sides show. Deck 1 (index 0) is paused, decks 2 and 3 play. */
static void four_decks_start(void)
{
    start_start(33.0, 53.0);
    deck_down(2, 1, DOWN_MS(20.0));
    capture(2);
    g_decks = 4;
    led_send_base();
    CHECK(until(deck3_valid));
}
static void test_start_refusals_master(void)
{
    four_decks_start();
    sr_press(0, 1); /* decks 2 and 3 play, neither is master */
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOMASTER));
    g_led_base[0x40] = 0x20; /* side B (deck 2) is MASTER */
    led_send_base();
    step();
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.words, "Start with deck 2") == 0 && l.count == 12);
    media_drop();
}
static void test_start_master_must_be_shown(void)
{
    four_decks_start();
    g_led_base[0x08] = 0x20; /* side A is MASTER: it shows deck 1, the paused one */
    led_send_base();
    step();
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOMASTER)); /* deck 3 is not shown: it cannot be the master */
    /* side A shows deck 3 and is MASTER: deck 3 is the one; the paused deck 1 is on no side now, deck 2 (side B) is the
     * paused one */
    g_led_base[0x0c] = 0x29;
    led_send_base();
    step();
    deck_down(1, 0, DOWN_MS(33.0)); /* deck 2: Downer, paused */
    deck_give(0, 1, GIVE_MS(53.0)); /* deck 1 plays now (hidden) */
    step();
    CHECK(until(both_valid)); /* the two tracks are swapped: the reader answers again */
    steps(3);
    sr_press(1, 1);
    pj_label l;
    CHECK(pj_test_label(1, &l) && l.state == LB_WAITS && strcmp(l.words, "Start with deck 3") == 0 && l.count == 13);
    media_drop();
}

static void test_start_cancel_when_ref_stops(void)
{
    start_start(33.0, 53.0);
    pj_test_play_hook(fake_play_moves);
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    creep_ref(53.0, 60.0);
    deck_playing(1, 0);
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    deck_playing(1, 1);
    into_window(65.0);
    settle();
    CHECK(pj_test_play_calls() == 0);
    media_drop();
}

static void test_start_second_press_cancels(void)
{
    start_start(33.0, 53.0);
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    into_window(65.0);
    settle();
    CHECK(pj_test_play_calls() == 0);
    sr_press(0, 1); /* the slot is free */
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    sr_press(0, 0); /* ◀◀ cancels too */
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    media_drop();
}

static void test_start_late_cancels(void)
{
    start_start(33.0, 53.0);
    pj_test_play_hook(fake_play_moves);
    sr_press(0, 1);
    creep_ref(53.0, 64.5);
    deck_pos(1, GIVE_MS(65.0) + 50.0); /* the window passed (more than START_LATE_MS late) before the worker looked; a
                                        * move of less than a beat (F1: a longer one would read as a cue) */
    long t0 = real_ms();
    while (pj_test_ds_verdict(0) == 0 && real_ms() - t0 < 2000) usleep(500);
    CHECK(ds_verdict_is(0, DS_EV_LATE));
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    settle();
    CHECK(pj_test_play_calls() == 0);
    media_drop();
}

/* I1: a BEAT JUMP pressed on the playing deck while a start waits for its phrase change ends the start */
static void test_i1_cue_on_the_playing_deck_cancels_a_start(void)
{
    start_start(33.0, 53.0);
    pj_test_play_hook(fake_play_moves);
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    in_press(1, B_MODE, 3); /* side B (deck 2, the playing one): BEAT JUMP */
    in_press(1, B_PAD, 0);
    step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    creep_ref(53.0, 64.0);
    into_window(65.0);
    settle();
    CHECK(pj_test_play_calls() == 0);
    media_drop();
}

static int d0_start_missed(void) { return label_words_is(0, LB_REFUSED, LBT_STARTMISSED); }
static void test_start_missed(void)
{
    start_start(33.0, 53.0); /* the facade does nothing: the deck does not move */
    sr_press(0, 1);
    creep_ref(53.0, 64.0);
    into_window(65.0);
    CHECK(wait_play_calls(1));
    CHECK(until(d0_start_missed)); /* START_CHECK_MS later */
    CHECK(pj_test_play_calls() == 1 && ds_verdict_is(0, DS_EV_MISS));
    deck_pos(1, GIVE_MS(53.0));
    steps(3);
    sr_press(0, 1); /* the slot is free: the next start waits */
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    media_drop();
}

static int d0_not_available(void) { return label_words_is(0, LB_REFUSED, LBT_NA); }
static void test_start_wrong_deck_turns_start_off(void)
{
    start_start(33.0, 53.0);
    deck_down(2, 0, DOWN_MS(10.0)); /* deck 3 paused: it will be the one that starts */
    capture(2);
    g_decks = 4;
    led_send_base();
    CHECK(until(deck3_valid));
    pj_test_play_hook(fake_play_wrong);
    sr_press(0, 1);
    creep_ref(53.0, 64.0);
    into_window(65.0);
    CHECK(wait_play_calls(1));
    CHECK(until(d0_not_available));
    CHECK(ds_verdict_is(0, DS_EV_WRONG));
    CHECK(banner_count("Phrase Pilot: a start moved another deck; Start with the phrase is off") == 1);
    CHECK(ds_state(0) == DS_OFF_FAILED && dj_state(0) == DJ_OFF_NONE); /* only starting is off */
    page_draw();
    CHECK(text_has("Start: off (a start moved another deck)"));
    deck_playing(2, 0);
    deck_pos(1, GIVE_MS(53.0));
    steps(40); /* the refusal's hold ends */
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NA)); /* off until the Phrase Pilot row is toggled (D4) */
    pj_test_set("enabled", 0);
    step();
    pj_test_set("enabled", 1);
    step();
    CHECK(ds_state(0) == DS_OFF_NONE);
    steps(40);
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_PLAY);
    media_drop();
}

/* the worker claims the start (FIRING) and is held before it stores ds_fired_seq and calls: the UI's cancel finds it
 * claimed, so the start stands (no Cancelled, the slot is fired); released, the call is made, its verdict frees the slot */
static atomic_int g_ds_held, g_ds_release;
static void hook_ds_after_claim(int deck)
{
    if (deck != 0 || atomic_load(&g_ds_held)) return; /* once */
    atomic_store(&g_ds_held, 1);
    long t0 = real_ms();
    while (!atomic_load(&g_ds_release) && real_ms() - t0 < 5000) usleep(200);
}
static void test_start_cancel_races_the_claim(void)
{
    start_start(33.0, 53.0);
    pj_test_play_hook(fake_play_moves);
    sr_press(0, 1);
    creep_ref(53.0, 64.0);
    ds_test_after_claim = hook_ds_after_claim;
    into_window(65.0); /* the window opens: the worker claims and stops in the hook */
    long t0 = real_ms();
    while (!atomic_load(&g_ds_held) && real_ms() - t0 < 2000) usleep(200);
    CHECK(atomic_load(&g_ds_held));
    CHECK(ds_fired_seq(0) == 0 && pj_test_play_calls() == 0);
    sr_press(0, 1); /* the second ▶▶: ds_cancel finds the request FIRING */
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && l.icon == LI_PLAY && strcmp(l.words, "Start with deck 2") == 0); /* not Cancelled */
    atomic_store(&g_ds_release, 1);
    CHECK(wait_play_calls(1)); /* the call is made after all */
    ds_test_after_claim = NULL;
    /* (a press on a fired slot is ignored, D22: test_pending; here the verdict can free the slot at any moment, so a press
     * would race it) */
    CHECK(until(ds_pass0)); /* the verdict frees the slot ... */
    steps(2);
    deck_playing(0, 0); /* ... so a press works again */
    deck_pos(0, DOWN_MS(33.0));
    deck_pos(1, GIVE_MS(53.0));
    steps(3);
    sr_press(0, 1);
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_PLAY);
    CHECK(pj_test_play_calls() == 1);
    media_drop();
}

/* the hook's handler also notes the play/pause facade of the set: [set + 0x38] */
static void test_hook_captures_play_facade(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(9.0));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    CHECK(until(first_valid));
    g_pfac[1][0] = FW_PLAYPAUSE_VT;
    static unsigned char set[0x100], a1[0x20];
    *(void **)(set + FW_SET_PLAYPAUSE) = g_pfac[1];
    *(uint32_t *)(a1 + 8) = 1;
    CHECK(ds_state(0) == DS_OFF_NOT_CAPTURED && ds_state(1) == DS_OFF_NOT_CAPTURED);
    int r = pj_test_hook(set, a1);
    CHECK(r & 1);
    CHECK(ds_state(0) == DS_OFF_NOT_CAPTURED && ds_state(1) == DS_OFF_NONE);
    *(uint32_t *)(a1 + 8) = 4; /* an id past 3 is ignored */
    pj_test_hook(set, a1);
    CHECK(ds_state(0) == DS_OFF_NOT_CAPTURED);
    media_drop();
}

/* design 3.11: the hook's handler also notes the cue facade of the set: [set + 0x40] */
static void test_hook_captures_cue_facade(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 0, DOWN_MS(9.0));
    deck_set(1, 0, 0, 0, 0.0, 0.0, "", "");
    start();
    CHECK(until(first_valid));
    g_cfac[1][0] = FW_CUECTL_VT;
    static unsigned char set[0x100], a1[0x20];
    *(void **)(set + FW_SET_CUECTL) = g_cfac[1];
    *(uint32_t *)(a1 + 8) = 1;
    CHECK(hc_state(0) == HC_OFF_NOT_CAPTURED && hc_state(1) == HC_OFF_NOT_CAPTURED);
    int r = pj_test_hook(set, a1);
    CHECK(r & 1);
    CHECK(hc_state(0) == HC_OFF_NOT_CAPTURED && hc_state(1) == HC_OFF_NONE);
    *(uint32_t *)(a1 + 8) = 4; /* an id past 3 is ignored */
    pj_test_hook(set, a1);
    CHECK(hc_state(0) == HC_OFF_NOT_CAPTURED);
    g_cfac[2][0] = 0x2bce368u; /* another object's vtable: not taken as a cue facade */
    *(void **)(set + FW_SET_CUECTL) = g_cfac[2];
    *(uint32_t *)(a1 + 8) = 2;
    pj_test_hook(set, a1);
    CHECK(hc_state(2) == HC_OFF_NOT_CAPTURED);
    media_drop();
}

static void test_status_start_line(void)
{
    start_downer(0, 20.0);
    page_draw();
    CHECK(text_has("Start: latency"));
    CHECK(text_has("Cue start: latency not measured yet")); /* the armed cue is on by default (1.1.0) */
    pj_test_set("arm-cue", 0);
    page_draw();
    CHECK(!text_has("Cue start"));                     /* off: no line for its starts */
    media_drop();
}

static void test_search_side_b_deck4(void)
{
    start_downer(1, 42.6);
    deck_down(3, 1, DOWN_MS(10.0));
    capture(3);
    g_decks = 4;
    g_led_base[0x44] = 0x29; /* side B shows deck 4 */
    led_send_base();
    CHECK(until(deck4_valid));
    set_search_row(SRCH_PHRASE);
    pj_test_call_hook(fake_moves_deck);
    sr_press(1, 0);
    pj_label l;
    CHECK(pj_test_label(3, &l) && l.state == LB_WAITS && strcmp(l.words, "Repeat Intro") == 0);
    deck_walk(3, DOWN_MS(32.9));
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 3 && beat == 0x00010020u && dir == 1 && whole_bars(beat));
    settle();
    CHECK(pj_test_jump_calls() == 1 && pj_test_last_jump(0) == -1);
    media_drop();
}

static void test_search_in_loop(void)
{
    start_downer(1, 42.6);
    set_search_row(SRCH_PHRASE);
    in_send();
    step();
    in_press(0, B_LOOP, 2); /* a 4-beat loop */
    step();
    deck_view lv;
    CHECK(view_of(0, &lv) && lv.looping == 1);
    sr_press(0, 0);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LOOP));
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_LOOP));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* a SEARCH press before the first LED frame: taken, "Not ready" on the side's first deck (D12) */
static void test_search_not_ready(void)
{
    std_sticks(1, 1);
    add_downer();
    deck_down(0, 1, DOWN_MS(10.0));
    deck_down(1, 1, DOWN_MS(10.0));
    fake_core(&g_core, 0, 0);
    M = az_mod_v1_entry();
    CHECK(M->init(&g_core) == 0);
    capture_both();
    steps(10); /* no LED frame ever */
    set_search_row(SRCH_PHRASE);
    sr_press(0, 1);
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOTREADY));
    sr_press(1, 0);
    CHECK(label_words_is(1, LB_REFUSED, LBT_NOTREADY));
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* the mod's own row off: SEARCH presses pass whatever the SEARCH row says */
static void test_search_mod_off_passes(void)
{
    start_downer(1, 10.0);
    set_search_row(SRCH_OFF);
    pj_test_set("enabled", 0);
    sr_press_stock(0, 1);
    sr_press_stock(0, 0);
    pj_label l;
    CHECK(!pj_test_label(0, &l));
    media_drop();
}


/* ---- F1: the flag says "moved in the last 250 ms"; a deck that stands still reads 1 for a while ---- */

/* a stopped deck (flag 1, no motion) parked inside the Q-on window of the next bar: TRACK SEARCH forward is a PAUSED jump
 * to the phrase start, beat-exact (a whole-beat call and the fraction), never a timed call from the next bar */
static void test_f1_standing_deck_in_window_jumps_paused(void)
{
    start_downer(1, 44.9); /* the Q-on call point of the bar at 45 is 80 ms (0.16 beat) before it: 44.84 */
    deck_still(0);
    step();
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    CHECK(wait_calls(2));
    int deck = -1, dir = -1;
    uint32_t b0 = 0, b1 = 0;
    CHECK(call_at(0, &deck, &b0, &dir) && deck == 0 && dir == 0 && b0 == 0x00010014u); /* 20 beats */
    CHECK(call_at(1, &deck, &b1, &dir) && (b1 >> 16) == 1000u && (b1 & 0xffffu) < 200u); /* the fraction (the deck crept a little) */
    settle();
    CHECK(pj_test_jump_calls() == 2);
    CHECK(fabs(deck_pos_ms(0) - DOWN_MS(65.0)) < 0.5);
    step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE);
    media_drop();
}

/* a paused TS forward twice: the second press, while the flag of the first jump's landing still reads 1, is a second
 * paused jump, not a timed request that is then cancelled */
static void test_f1_paused_double_tap(void)
{
    start_downer(0, 10.0);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1); /* the Break (33): 23 beats */
    CHECK(wait_calls(1));
    CHECK(until(lj0_ok));
    deck_still(0); /* the firmware's flag flips to 1 after the jump and stays for ~300 ms while the deck stands */
    steps(10);     /* JUMP_GAP_MS (UI clock) since the first request */
    ts_press(0, 1); /* the Drop (65): 32 beats */
    CHECK(wait_calls(2));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(1, &deck, &beat, &dir) && deck == 0 && dir == 0 && beat == 0x00010020u);
    step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, "Drop") == 0);
    settle();
    steps(12);
    CHECK(pj_test_jump_calls() == 2 && !label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    CHECK(fabs(deck_pos_ms(0) - DOWN_MS(65.0)) < 0.5);
    media_drop();
}

/* a paused TS forward, then >> within 250 ms (the flag still 1): "Start with deck 2", not Skip / Cancelled */
static void test_f1_start_right_after_paused_jump(void)
{
    start_start(20.0, 53.0);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1); /* the Break (33): 13 beats */
    CHECK(wait_calls(1));
    CHECK(until(lj0_ok));
    deck_still(0);
    step();
    sr_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_PLAY && strcmp(l.words, "Start with deck 2") == 0);
    steps(12); /* the flag is still 1 and the deck stands: the start is not cancelled by it */
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_PLAY);
    media_drop();
}

/* the same with <<: nothing (D6), not "Repeat" */
static void test_f1_back_search_right_after_paused_jump(void)
{
    start_start(20.0, 53.0);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    CHECK(wait_calls(1));
    CHECK(until(lj0_ok));
    deck_still(0);
    step();
    sr_press(0, 0);
    pj_label l;
    int has = pj_test_label(0, &l); /* the label of the paused jump may still show: it is not a Repeat and nothing waits */
    CHECK(!has || (l.state != LB_WAITS && strncmp(l.words, "Repeat", 6) != 0));
    settle();
    CHECK(pj_test_jump_calls() == 1);
    media_drop();
}

/* a playing deck that jumped (a hot cue) one tick ago is still "playing" at the press: a timed request */
static void test_f1_jumped_playing_deck_stays_playing(void)
{
    start_downer(1, 42.6);
    deck_pos(0, DOWN_MS(35.2)); /* a jump of 7.4 beats back, the next bar is 37 */
    step();
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS);
    settle();
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}

/* ---- F2: the Q-on call is made 80 ms before the bar, not at the start of the last beat ---- */

/* no call before bar - QBAR_LEAD_MS: 100 ms before the bar (0.2 beat) nothing happens, 50 ms before it the call is made */
static void test_f2_qon_call_not_before_the_lead(void)
{
    start_downer(1, 42.6);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    walk_down(0, 42.6, 44.5);
    deck_pos(0, DOWN_MS(44.8)); /* 100 ms before beat 45 */
    settle();
    CHECK(pj_test_jump_calls() == 0);
    deck_pos(0, DOWN_MS(44.9)); /* 50 ms before it: inside [bar - 80 ms, bar - 20 ms] */
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    media_drop();
}

/* a cancel 200 ms before the bar withdraws the request: no call, "Cancelled" (README: it can be cancelled until the last 80 ms) */
static void test_f2_cancel_200ms_before_the_bar_withdraws(void)
{
    start_downer(1, 42.6);
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    walk_down(0, 42.6, 44.6); /* 200 ms before beat 45 */
    settle();
    CHECK(pj_test_jump_calls() == 0);
    ts_press(0, 0); /* back to "no jump": the withdrawal */
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    deck_pos(0, DOWN_MS(44.9));
    settle();
    steps(3);
    CHECK(pj_test_jump_calls() == 0 && dj_fired_seq(0) == 0 && label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    media_drop();
}

/* ---- F4: a core that refuses surface_create (other mods used the 16 surfaces up): the mod loads without labels ---- */
static void test_f4_surface_create_fails(void)
{
    g_surface_refuse = 1;
    start_downer(1, 42.6); /* start() checks that init returns 0 */
    CHECK(g_nsurf == 0);
    CHECK(g_ffn != NULL && g_ffn2 != NULL); /* the filters are registered: TRACK SEARCH is the mod's */
    CHECK(log_count("label") >= 1);
    CHECK(log_count("no label surface") == 1); /* once, not once a deck */
    pj_test_call_hook(fake_moves_deck);
    ts_press(0, 1);
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS); /* the engine works; there is just nowhere to draw it */
    to_call(0, 45);
    CHECK(wait_calls(1));
    int deck = -1, dir = -1;
    uint32_t beat = 0;
    CHECK(call_at(0, &deck, &beat, &dir) && deck == 0 && beat == 0x00010014u && dir == 0);
    for (int d = 0; d < 4; d++) CHECK(g_sshown[d] == 0 && g_sshow_calls[d] == 0 && g_sredraws[d] == 0);
    steps(5);
    /* a paused jump too, and a refusal text goes nowhere but is harmless */
    usleep(50 * 1000);
    deck_playing(0, 0);
    deck_pos(0, DOWN_MS(10.0));
    steps(12);
    ts_press(0, 1);
    CHECK(wait_calls(2));
    ts_press(0, 0);
    steps(3);
    media_drop();
}

/* ---- Armed hot cue (1.1.0): arm, park, start or jump, labels, Status cue lines ---- */

/* hot cue A at beat 13 on every track; deck 1 (Downer) paused at p_paused, deck 2 (Givemethat) playing at p_ref; the setting
 * on; side A shows deck 1 with pad A lit */
static void start_cue(double p_paused, double p_ref)
{
    g_tw_ncue = 1;
    g_tw_cue[0] = (cue_entry){ 1, 1, 1, 0, (uint32_t)DOWN_MS(13.0), 0 };
    start_start(p_paused, p_ref);
    pj_test_set("arm-cue", 1);
    led_cue(0, PADM_HOTCUE, 0x01);
    step();
}

/* design 3.11: the fake cue facade: the pad call puts the deck on its cue (pad A: beat 13 of Downer, the only cue these
 * tests fire); a paused deck starts from there (its flag flips and it moves a little) */
static void fake_hot_moves(void *self, uint32_t kind)
{
    int d = cfac_deck(self);
    if (d < 0 || kind != 1) return;
    pthread_mutex_lock(&g_fd_mu);
    int playing = g_fd[d].playing;
    pthread_mutex_unlock(&g_fd_mu);
    if (playing) {
        deck_pos(d, DOWN_MS(13.0));
    } else {
        deck_playing(d, 1);
        deck_pos(d, DOWN_MS(13.0) + 3.0);
    }
}
/* the pad call on a playing deck with QUANTIZE on is due in [bar - 18 ms, bar - 2 ms]: 10 ms before the bar */
static void to_hot_call(int deck, double bar) { deck_walk(deck, DOWN_MS(bar - 0.02)); }
/* the playing deck into the call window of a pad start from a parked deck: due HC_START_LATENCY_MS before the change */
static void into_window_hot(double at) { deck_pos(1, GIVE_MS(at) - HC_START_LATENCY_MS + 0.5); }
static int pass0_jump(void) { return (int)(pj_test_verdict(0) & 7) == DJ_EV_PASS; }
static int hot_call_is(int i, int deck, uint32_t kind)
{
    void *self = NULL;
    uint32_t k = 0;
    return pj_test_hot_call(i, &self, &k) && cfac_deck(self) == deck && k == kind;
}

static void test_cue_paused_start(void)
{
    start_cue(33.0, 53.0);
    pj_test_call_hook(fake_moves_deck); pj_test_play_hook(fake_play_moves); pj_test_hot_hook(fake_hot_moves);
    pj_test_cue_event(0, AP_ARM, 0, 0); step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && l.icon == LI_PLAY && strcmp(l.words, "Cue A with deck 2") == 0);
    CHECK(l.count == 12 && l.chip == 0x10ff00u);
    CHECK(wait_calls(1)); void *self; uint32_t beat; int dir;
    CHECK(pj_test_call(0, &self, &beat, &dir) && fac_deck(self) == 0 && beat == jump_beat(20, 1) && dir == JUMP_REV);
    steps(2);                                          /* parked once the park's verdict is in (no wait: final review D), then the start is queued */
    creep_ref(53.0, 64.0);
    into_window_hot(65.0);
    CHECK(wait_hot_calls(1)); step();
    CHECK(hot_call_is(0, 0, 1));                       /* the pad's own function, pad A, on deck 1 */
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, "Cue A") == 0);
    CHECK(until(ds_pass0)); settle();
    CHECK(pj_test_hot_calls() == 1 && pj_test_play_calls() == 0 && pj_test_jump_calls() == 1);
    media_drop();
}
/* design 3.11: a paused start is timed with the pad latency, not the PLAY one: in the PLAY window (6 ms before the change)
 * the pad call is already late, and nothing goes out before the pad window opens */
static void test_cue_paused_start_uses_pad_latency(void)
{
    start_cue(33.0, 53.0);
    pj_test_call_hook(fake_moves_deck); pj_test_hot_hook(fake_hot_moves);
    pj_test_cue_event(0, AP_ARM, 0, 0); step();
    CHECK(wait_calls(1));
    steps(2);
    creep_ref(53.0, 64.0);
    deck_pos(1, GIVE_MS(65.0) - HC_START_LATENCY_MS - 3.0); /* 3 ms before the pad window */
    settle();
    CHECK(pj_test_hot_calls() == 0);
    into_window_hot(65.0);
    CHECK(wait_hot_calls(1) && hot_call_is(0, 0, 1));
    media_drop();
}
/* final review D: the park/start race made certain. The fake deck object moves the deck, then holds the worker inside the
 * call while the UI ticks: the UI sees the deck on its target before the worker's next look. A start queued then is dropped
 * by deckstart at that look (a jump of 20 beats). It must wait for the park's verdict. */
static atomic_int g_park_hold; /* 1 armed, 2 the deck moved and the worker waits, 3 go on */
static void fake_moves_deck_holds(void *self, uint32_t beat, int dir)
{
    fake_moves_deck(self, beat, dir);
    int armed = 1;
    if (!atomic_compare_exchange_strong(&g_park_hold, &armed, 2)) return;
    long t0 = real_ms();
    while (atomic_load(&g_park_hold) != 3 && real_ms() - t0 < 2000) usleep(500);
}
static int park_held(void) { return atomic_load(&g_park_hold) == 2; }
static void test_cue_paused_start_waits_for_park_verdict(void)
{
    start_cue(33.0, 53.0);
    atomic_store(&g_park_hold, 1);
    pj_test_call_hook(fake_moves_deck_holds); pj_test_hot_hook(fake_hot_moves);
    pj_test_cue_event(0, AP_ARM, 0, 0); step();
    long t0 = real_ms();
    while (!park_held() && real_ms() - t0 < 3000) usleep(500);
    CHECK(park_held());
    steps(2);                                          /* the UI sees deck 1 parked; the worker has not looked yet */
    atomic_store(&g_park_hold, 3);
    t0 = real_ms();
    while ((pj_test_verdict(0) & 7) != DJ_EV_PASS && real_ms() - t0 < 3000) usleep(500);
    settle(); steps(2);                                /* the verdict in: the start is queued */
    creep_ref(53.0, 64.0);
    into_window_hot(65.0);
    CHECK(wait_hot_calls(1)); step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, "Cue A") == 0);
    media_drop();
}
/* ... and inside one worker pass: the park's PASS comes from the pass whose snapshot first shows the jump. Held between
 * dj_work and ds_work, the UI must not see that verdict yet: ds_work has still to look at the same snapshot. */
static atomic_int g_mid_hold; /* 1 armed, 2 holding after deck 1's PASS, 3 go on */
static void mid_holds_on_pass(const int *ev)
{
    if (ev[0] != DJ_EV_PASS) return;
    int armed = 1;
    if (!atomic_compare_exchange_strong(&g_mid_hold, &armed, 2)) return;
    long t0 = real_ms();
    while (atomic_load(&g_mid_hold) != 3 && real_ms() - t0 < 2000) usleep(500);
}
static void test_cue_park_verdict_after_worker_look(void)
{
    start_cue(33.0, 53.0);
    atomic_store(&g_mid_hold, 1);
    pj_test_worker_mid_hook(mid_holds_on_pass);
    pj_test_call_hook(fake_moves_deck); pj_test_hot_hook(fake_hot_moves);
    pj_test_cue_event(0, AP_ARM, 0, 0); step();
    long t0 = real_ms();
    while (atomic_load(&g_mid_hold) != 2 && real_ms() - t0 < 3000) usleep(500);
    CHECK(atomic_load(&g_mid_hold) == 2);
    steps(2);                                          /* a verdict seen now would queue the start before ds_work looks */
    atomic_store(&g_mid_hold, 3);
    t0 = real_ms();
    while ((pj_test_verdict(0) & 7) != DJ_EV_PASS && real_ms() - t0 < 3000) usleep(500);
    settle(); steps(2);
    creep_ref(53.0, 64.0);
    into_window_hot(65.0);
    CHECK(wait_hot_calls(1)); step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, "Cue A") == 0);
    pj_test_worker_mid_hook(NULL);
    media_drop();
}
static void test_cue_playing_jump_own_phrase(void)
{
    start_cue(20.0, 0.0); deck_down(0, 1, DOWN_MS(20.0)); deck_set(1, 0, 0, 0, 0.0, 0.0, "", ""); steps(2);
    pj_test_call_hook(fake_moves_deck); pj_test_hot_hook(fake_hot_moves);
    pj_test_cue_event(0, AP_ARM, 0, 0); step();
    pj_label l; CHECK(pj_test_label(0, &l) && strcmp(l.words, "Cue A") == 0 && l.count == 13);
    deck_walk(0, DOWN_MS(33.0 - 0.15)); settle();      /* 75 ms before the bar: the beat jump's window, not the pad's */
    CHECK(pj_test_hot_calls() == 0);
    to_hot_call(0, 33); CHECK(wait_hot_calls(1));
    CHECK(hot_call_is(0, 0, 1));
    step(); CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, "Cue A") == 0);
    CHECK(until(pass0_jump)); settle(); CHECK(pj_test_jump_calls() == 0 && pj_test_hot_calls() == 1);
    media_drop();
}
static void test_cue_swap_both_jump(void)
{
    start_cue(20.0, 0.0); deck_down(0, 1, DOWN_MS(20.0)); deck_down(1, 1, DOWN_MS(20.0));
    led_cue(1, PADM_HOTCUE, 0x01); CHECK(until(both_valid));
    pj_test_call_hook(fake_moves_deck); pj_test_hot_hook(fake_hot_moves);
    pj_test_cue_event(0, AP_ARM, 0, 0); pj_test_cue_event(1, AP_ARM, 0, 0); step();
    pj_label a, b; CHECK(pj_test_label(0, &a) && pj_test_label(1, &b));
    CHECK(strcmp(a.words, "Cue A with deck 2") == 0 && strcmp(b.words, "Cue A with deck 1") == 0);
    to_hot_call(0, 33); to_hot_call(1, 33);            /* each deck walked into its window: a teleport of 13 beats would end its request (deckjump) */
    CHECK(wait_hot_calls(2)); step();
    CHECK(pj_test_jump_calls() == 0);
    CHECK((hot_call_is(0, 0, 1) && hot_call_is(1, 1, 1)) || (hot_call_is(0, 1, 1) && hot_call_is(1, 0, 1)));
    CHECK(pj_test_label(0, &a) && a.state == LB_DONE && pj_test_label(1, &b) && b.state == LB_DONE);
    settle(); CHECK(dj_state(0) == DJ_OFF_NONE && dj_state(1) == DJ_OFF_NONE && banner_total() == 0);
    media_drop();
}
static void test_cue_cancel_on_side_switch(void)      /* Review Focus 5 */
{
    start_cue(13.0, 53.0); pj_test_cue_event(0, AP_ARM, 0, 0); steps(2);
    g_led_base[0x0c] = 0x29; led_send_base(); step();    /* side A now shows deck 3 */
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    creep_ref(53.0, 64.0); into_window_hot(65.0); settle(); CHECK(pj_test_play_calls() == 0 && pj_test_hot_calls() == 0);
    media_drop();
}
static void test_cue_setting_off_drops_quietly(void)
{
    start_cue(13.0, 53.0); pj_test_cue_event(0, AP_ARM, 0, 0); steps(2);
    pj_test_set("arm-cue", 0); step();
    pj_label l; CHECK(!pj_test_label(0, &l) || l.state != LB_WAITS);
    creep_ref(53.0, 64.0); into_window_hot(65.0); settle(); CHECK(pj_test_play_calls() == 0 && pj_test_hot_calls() == 0);
    media_drop();
}
static void test_cue_not_known(void)
{
    start_cue(13.0, 53.0); led_cue(0, PADM_HOTCUE, 0x03);  /* pad B lit, no file cue */
    pj_test_cue_event(0, AP_ARM, 1, 0); step(); CHECK(label_words_is(0, LB_REFUSED, LBT_CUEUNKNOWN));
    media_drop();
}
static void test_cue_ref_hot_cue_cancels(void)
{
    start_cue(13.0, 53.0); pj_test_cue_event(0, AP_ARM, 0, 0); steps(2);
    in_press(1, B_MODE, 0); in_press(1, B_PAD, 0);      /* hot cue A on deck 2 (it has one) */
    step(); CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED));
    media_drop();
}
static void test_cue_status_lines(void)
{
    start_cue(13.0, 53.0); pj_test_cue_event(0, AP_ARM, 0, 0); steps(2);
    page_draw(); CHECK(text_has("Deck 1  Cue: A waits for deck 2, phrase change in 12 beats"));
    CHECK(text_has("Cue start: latency not measured yet (10.0 ms assumed)")); /* design 3.11: the pad starts' own latency */
    pj_test_cue_event(0, AP_PLAIN, 0, 0); step(); page_draw();
    CHECK(text_has("Deck 1  Cue: last: Cancelled"));
    media_drop();
}

/* ---- Armed hot cue (1.1.0): SHIFT + pad on the bus, blink, hold label, live cues, re-read ---- */

static void test_cue_shift_pad_short_arms(void)
{
    start_cue(33.0, 53.0); in_send();
    shift_set(0, 1); CHECK(pad_edge(0, 0, 1) == 0);    /* hidden */
    g_sim_ms += 500; pad_edge(0, 0, 0); shift_set(0, 0); step();
    pj_label l; CHECK(pj_test_label(0, &l) && strcmp(l.words, "Cue A with deck 2") == 0);
    media_drop();
}
static void test_cue_shift_empty_pad_stays_stock(void)   /* P2 ruling: it records a cue */
{
    start_cue(33.0, 53.0); in_send();
    shift_set(0, 1); CHECK(pad_edge(0, 1, 1) == 1); pad_edge(0, 1, 0); shift_set(0, 0); step();
    pj_label l; CHECK(!pj_test_label(0, &l) || l.state != LB_WAITS);
    media_drop();
}
static void test_cue_hold_three_seconds_deletes(void)
{
    start_cue(33.0, 53.0); in_send(); shift_set(0, 1); pad_edge(0, 0, 1);
    g_sim_ms += 1000; CHECK((held_send(0) & 0x01) == 0); step();
    pj_label l; CHECK(pj_test_label(0, &l) && strcmp(l.words, "Delete Cue A") == 0 && l.count == 2);
    g_sim_ms += 1000; held_send(0); step(); CHECK(pj_test_label(0, &l) && l.count == 1);
    g_sim_ms += 1000; CHECK((held_send(0) & 0x01) != 0);   /* now the firmware sees SHIFT + pad */
    step(); pad_edge(0, 0, 0); shift_set(0, 0);
    led_cue(0, PADM_HOTCUE, 0x00); step();             /* the firmware deleted it: the pad goes dim */
    pj_test_cue_event(0, AP_ARM, 0, 0); step(); CHECK(label_words_is(0, LB_REFUSED, LBT_CUEUNKNOWN));
    media_drop();
}
/* deck test 2026-12-05: the deck sends no ERP_IN frame while nothing changes. A still SHIFT + pad hold past 3 s is handed to
 * the firmware in the release frame (pad set: SHIFT + pad, it deletes), the frame after it carries the release, and the cue is
 * never armed */
static void test_cue_still_hold_deletes_at_release(void)
{
    start_cue(33.0, 53.0); in_send(); shift_set(0, 1); CHECK(pad_edge(0, 0, 1) == 0);
    for (int i = 0; i < 4; i++) { g_sim_ms += 1000; step(); } /* no frame for 4 s, the UI ticks on */
    CHECK(pad_edge(0, 0, 0) == 1);                      /* the release frame: the firmware sees SHIFT + pad */
    CHECK((held_send(0) & 0x01) == 0);                  /* the next frame: the pad up */
    step(); shift_set(0, 0); step();
    pj_label l; CHECK(!pj_test_label(0, &l) || l.state != LB_WAITS); /* not armed */
    CHECK(pj_test_jump_calls() == 0);
    media_drop();
}
static void test_cue_shift_up_then_hold_never_reaches_firmware(void)   /* Review Focus 4 */
{
    start_cue(33.0, 53.0); in_send(); shift_set(0, 1); CHECK(pad_edge(0, 0, 1) == 0);
    g_sim_ms += 200; shift_set(0, 0);
    int seen = 0;
    for (int i = 0; i < 40; i++) {                     /* 4 s more, the pad held all along */
        g_sim_ms += 100; CHECK((held_send(0) & 0x01) == 0); step();
        seen |= label_words_is(0, LB_CANCELLED, LBT_CANCELLED);
    }
    pad_edge(0, 0, 0); step(); settle();
    CHECK(seen && pj_test_jump_calls() == 0);
    pj_label l; CHECK(!pj_test_label(0, &l) || l.state != LB_WAITS);
    media_drop();
}
static void test_cue_other_side_shift_arms(void)     /* 2026-12-05, b.sr: SHIFT of side B + a pad of side A */
{
    start_cue(33.0, 53.0); in_send();
    shift_set(1, 1); CHECK(pad_edge(0, 0, 1) == 0);    /* hidden */
    g_sim_ms += 500; pad_edge(0, 0, 0); shift_set(1, 0); step();
    pj_label l; CHECK(pj_test_label(0, &l) && strcmp(l.words, "Cue A with deck 2") == 0);
    CHECK(!pj_test_label(1, &l) || l.state != LB_WAITS);   /* nothing on deck 2, the SHIFT's own side */
    media_drop();
}
static void test_cue_other_side_shift_hold_never_reaches_firmware(void)
{
    start_cue(33.0, 53.0); in_send(); shift_set(1, 1); CHECK(pad_edge(0, 0, 1) == 0);
    int seen = 0, counted = 0;
    for (int i = 0; i < 40; i++) {                     /* 4 s, the SHIFT of side B and the pad held all along */
        g_sim_ms += 100; CHECK((held_send(0) & 0x01) == 0); step();
        pj_label l;
        if (pj_test_label(0, &l) && strncmp(l.words, "Delete", 6) == 0) counted = 1;
        seen |= label_words_is(0, LB_CANCELLED, LBT_CANCELLED);
    }
    pad_edge(0, 0, 0); shift_set(1, 0); step(); settle();
    CHECK(seen && !counted && pj_test_jump_calls() == 0);
    media_drop();
}
static void test_cue_plain_press_on_armed_pad_cancels(void)
{
    start_cue(13.0, 53.0); in_send(); pj_test_cue_event(0, AP_ARM, 0, 0); steps(2);
    CHECK(pad_edge(0, 0, 1) == 0); pad_edge(0, 0, 0); step();
    CHECK(label_words_is(0, LB_CANCELLED, LBT_CANCELLED) && pj_test_jump_calls() == 0);
    media_drop();
}
static void test_cue_plain_press_after_fire_quiet(void)   /* Review Focus 1 */
{
    start_cue(20.0, 0.0); deck_down(0, 1, DOWN_MS(20.0)); deck_set(1, 0, 0, 0, 0.0, 0.0, "", ""); steps(2);
    pj_test_call_hook(fake_moves_deck); pj_test_hot_hook(fake_hot_moves); in_send();
    pj_test_cue_event(0, AP_ARM, 0, 0); step();
    to_hot_call(0, 33); CHECK(wait_hot_calls(1));
    CHECK(pad_edge(0, 0, 1) == 0); pad_edge(0, 0, 0);  /* the tick has not seen the fire yet: still hidden */
    step();
    pj_label l; CHECK(pj_test_label(0, &l) && l.state == LB_DONE && strcmp(l.words, "Cue A") == 0);
    settle(); CHECK(pj_test_hot_calls() == 1 && pj_test_jump_calls() == 0);
    media_drop();
}
static void test_cue_side_switch_during_hold(void)       /* Review Focus 5 */
{
    start_cue(33.0, 53.0); in_send(); shift_set(0, 1); pad_edge(0, 0, 1);
    g_led_base[0x0c] = 0x29; led_send_base();            /* side A shows deck 3 */
    g_sim_ms += 400; pad_edge(0, 0, 0); shift_set(0, 0); step();
    CHECK(label_words_is(0, LB_REFUSED, LBT_NOTREADY));
    pj_label l; CHECK(!pj_test_label(2, &l) || l.state != LB_WAITS); CHECK(pj_test_jump_calls() == 0);
    media_drop();
}
static void test_cue_arm_on_by_default(void)        /* b.sr 2026-12-05: no arm-cue in the cfg = SHIFT + pad arms */
{
    g_tw_ncue = 1;
    g_tw_cue[0] = (cue_entry){ 1, 1, 1, 0, (uint32_t)DOWN_MS(13.0), 0 };
    start_start(33.0, 53.0);
    pj_test_call_hook(fake_moves_deck); pj_test_play_hook(fake_play_moves); pj_test_hot_hook(fake_hot_moves);
    led_cue(0, PADM_HOTCUE, 0x01); step(); in_send();
    shift_set(0, 1); CHECK(pad_edge(0, 0, 1) == 0);    /* hidden from the deck */
    g_sim_ms += 150; pad_edge(0, 0, 0); shift_set(0, 0); step();
    pj_label l; CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.words, "Cue A with deck 2") == 0);
    media_drop();
}
static void test_cue_stock_when_off_or_other_mode(void)
{
    start_cue(33.0, 53.0); pj_test_set("arm-cue", 0); in_send();
    shift_set(0, 1); CHECK(pad_edge(0, 0, 1) == 1); pad_edge(0, 0, 0); shift_set(0, 0);
    pj_test_set("arm-cue", 1); led_cue(0, 0, 0x01);      /* BEAT LOOP etc.: not cue pads */
    shift_set(0, 1); CHECK(pad_edge(0, 0, 1) == 1); pad_edge(0, 0, 0); shift_set(0, 0);
    media_drop();
}
static void test_cue_blink(void)
{
    start_cue(13.0, 53.0); pj_test_cue_event(0, AP_ARM, 0, 0); steps(2);
    uint8_t f[120];
    led_frame_out(f); int d0 = f[0x1f] == 0;
    g_sim_ms += 200; led_frame_out(f); int d1 = f[0x1f] == 0;
    g_sim_ms += 200; led_frame_out(f); int d2 = f[0x1f] == 0;
    CHECK(d0 != d1 && d0 == d2 && f[0x1f + 4] == 0x0b); /* pad B untouched */
    pj_test_cue_event(0, AP_PLAIN, 0, 0); step();
    for (int i = 0; i < 4; i++) { g_sim_ms += 100; led_frame_out(f); CHECK(f[0x1f] == 0xff); }
    media_drop();
}
static void test_cue_learns_live_cue_then_file(void)
{
    start_cue(20.0, 53.0); in_send(); led_cue(0, PADM_HOTCUE, 0x01);
    deck_pos(0, DOWN_MS(20.0) + 30.0);                 /* paused, QUANTIZE on: the cue snaps to beat 20 */
    pad_edge(0, 1, 1); pad_edge(0, 1, 0);              /* pad B empty: stock, the firmware records a cue */
    g_sim_ms += 40; led_cue(0, PADM_HOTCUE, 0x03); step();
    pj_test_call_hook(fake_moves_deck);
    pj_test_cue_event(0, AP_ARM, 1, 0); step();
    pj_label l; CHECK(pj_test_label(0, &l) && strcmp(l.words, "Cue B with deck 2") == 0 && pj_test_jump_calls() == 0); /* already on it */
    media_drop();
}
static void test_cue_rereads_file_after_led_change(void)
{
    start_cue(33.0, 53.0); in_send(); unsigned a0 = pj_test_cue_asks(0);
    led_cue(0, PADM_HOTCUE, 0x03); step();
    g_sim_ms += CM_REREAD_MS; step();
    CHECK(pj_test_cue_asks(0) == a0 + 1);
    media_drop();
}
/* final review F (ledger, Task 9 note): the reader's answer is adopted. Cue B is set on the deck and the analysis files now
 * have it; its pad going lit with no press seen learns nothing live, so only the re-read can make it known */
static int cue_b_known(void)
{
    double ms;
    return pj_test_cue_pos(0, 1, &ms);
}
static void test_cue_reread_adopts_file_cue(void)
{
    start_cue(33.0, 53.0); in_send();
    double ms = 0.0;
    CHECK(!pj_test_cue_pos(0, 1, &ms));
    g_tw_ncue = 2;
    g_tw_cue[1] = (cue_entry){ 1, 2, 1, 0, (uint32_t)DOWN_MS(21.0), 0 };
    add_downer();
    led_cue(0, PADM_HOTCUE, 0x03); step();
    CHECK(!pj_test_cue_pos(0, 1, &ms));
    g_sim_ms += CM_REREAD_MS; step();
    CHECK(until(cue_b_known) && pj_test_cue_pos(0, 1, &ms) && ms == DOWN_MS(21.0));
    pj_test_call_hook(fake_moves_deck);
    pj_test_cue_event(0, AP_ARM, 1, 0); step();
    pj_label l;
    CHECK(pj_test_label(0, &l) && l.state == LB_WAITS && strcmp(l.words, "Cue B with deck 2") == 0);
    CHECK(wait_calls(1));
    void *self; uint32_t beat; int dir;
    CHECK(pj_test_call(0, &self, &beat, &dir) && fac_deck(self) == 0 && beat == jump_beat(12, 1) && dir == JUMP_REV);
    media_drop();
}

int main(int argc, char **argv)
{
    static const struct test_entry tests[] = {
        { "test_bar_jump_waits_for_the_bar", test_bar_jump_waits_for_the_bar },
        { "test_bar_jump_q_off_calls_on_beat_1", test_bar_jump_q_off_calls_on_beat_1 },
        { "test_bar_jump_retimed_on_quantize_change", test_bar_jump_retimed_on_quantize_change },
        { "test_bar_jump_late_cancelled", test_bar_jump_late_cancelled },
        { "test_bar_jump_extra_presses", test_bar_jump_extra_presses },
        { "test_bar_jump_extra_back_cancels", test_bar_jump_extra_back_cancels },
        { "test_ts_first_bar_goes_back", test_ts_first_bar_goes_back },
        { "test_bar_jump_cancel_hot_cue", test_bar_jump_cancel_hot_cue },
        { "test_bar_jump_cancel_loop", test_bar_jump_cancel_loop },
        { "test_bar_jump_cancel_stop", test_bar_jump_cancel_stop },
        { "test_bar_jump_cancel_load", test_bar_jump_cancel_load },
        { "test_bar_jump_cancel_mod_off", test_bar_jump_cancel_mod_off },
        { "test_bar_jump_cancel_on_side_switch", test_bar_jump_cancel_on_side_switch },
        { "test_press_after_call_ignored", test_press_after_call_ignored },
        { "test_refused_step_keeps_pending_and_restores_label", test_refused_step_keeps_pending_and_restores_label },
        { "test_fired_jump_then_unload_frees_the_slot", test_fired_jump_then_unload_frees_the_slot },
        { "test_cancel_races_the_call", test_cancel_races_the_call },
        { "test_cancel_of_a_vanished_request_frees_the_slot", test_cancel_of_a_vanished_request_frees_the_slot },
        { "test_replacement_of_a_vanished_request_is_made", test_replacement_of_a_vanished_request_is_made },
        { "test_cancel_races_the_claim", test_cancel_races_the_claim },
        { "test_refused_timed_request_cancels", test_refused_timed_request_cancels },
        { "test_timed_request_carries_other_spb", test_timed_request_carries_other_spb },
        { "test_paused_back_label_names_the_landing", test_paused_back_label_names_the_landing },
        { "test_paused_jump_from_the_first_beat", test_paused_jump_from_the_first_beat },
        { "test_jump_only_registration", test_jump_only_registration },
        { "test_rows_1_1", test_rows_1_1 },
        { "test_row_change_applies_and_mirrors", test_row_change_applies_and_mirrors },
        { "test_rows_take_the_cfg_values_as_defaults", test_rows_take_the_cfg_values_as_defaults },
        { "test_rows_saved_values_win", test_rows_saved_values_win },
        { "test_rows_with_the_mod_off_at_start", test_rows_with_the_mod_off_at_start },
        { "test_page_is_status_with_rows", test_page_is_status_with_rows },
        { "test_settings_page_1_1", test_settings_page_1_1 },
        { "test_settings_from_cfg", test_settings_from_cfg },
        { "test_settings_tap_changes_and_saves", test_settings_tap_changes_and_saves },
        { "test_settings_knob_click_and_rescan", test_settings_knob_click_and_rescan },
        { "test_settings_without_cfg_service", test_settings_without_cfg_service },
        { "test_label_registration", test_label_registration },
        { "test_label_after_paused_jump", test_label_after_paused_jump },
        { "test_label_refusals", test_label_refusals },
        { "test_label_refusal_no_track", test_label_refusal_no_track },
        { "test_label_refusal_not_ready", test_label_refusal_not_ready },
        { "test_label_refusal_not_captured", test_label_refusal_not_captured },
        { "test_label_refusal_no_analysis", test_label_refusal_no_analysis },
        { "test_label_unknown_layout_hidden", test_label_unknown_layout_hidden },
        { "test_label_steps_aside_for_track_info", test_label_steps_aside_for_track_info },
        { "test_view_tap_ignored_under_track_info", test_view_tap_ignored_under_track_info },
        { "test_label_phase_meter", test_label_phase_meter },
        { "test_label_row_off", test_label_row_off },
        { "test_jump_missed_label_not_banner", test_jump_missed_label_not_banner },
        { "test_jumping_off_label_and_banner", test_jumping_off_label_and_banner },
        { "test_status_layout_line", test_status_layout_line },
        { "test_ts_after_same_id_track_swap", test_ts_after_same_id_track_swap },
        { "test_track_search_taken_with_official_row", test_track_search_taken_with_official_row },
        { "test_track_search_taken_with_theme", test_track_search_taken_with_theme },
        { "test_track_search_taken_before_led", test_track_search_taken_before_led },
        { "test_track_search_taken_in_browse", test_track_search_taken_in_browse },
        { "test_track_search_taken_in_4_deck", test_track_search_taken_in_4_deck },
        { "test_jump_indep_key_in_title", test_jump_indep_key_in_title },
        { "test_jump_indep_hide_title", test_jump_indep_hide_title },
        { "test_jump_indep_4deck", test_jump_indep_4deck },
        { "test_jump_indep_browse", test_jump_indep_browse },
        { "test_jump_indep_theme", test_jump_indep_theme },
        { "test_jump_indep_after_return", test_jump_indep_after_return },
        { "test_jump_indep_still_stock_or_none", test_jump_indep_still_stock_or_none },
        { "test_deck3_jumps_on_side_a", test_deck3_jumps_on_side_a },
        { "test_deck4_jumps_on_side_b", test_deck4_jumps_on_side_b },
        { "test_side_switch_changes_the_deck", test_side_switch_changes_the_deck },
        { "test_f4_deck_select_then_track_search", test_f4_deck_select_then_track_search },
        { "test_f4_track_search_then_deck_select", test_f4_track_search_then_deck_select },
        { "test_f4_deck_select_times_out", test_f4_deck_select_times_out },
        { "test_f7_unknown_position_is_no_failure", test_f7_unknown_position_is_no_failure },
        { "test_f8_silent_swap_drops_the_check", test_f8_silent_swap_drops_the_check },
        { "test_i1_beat_jump_pad_cancels_the_wait", test_i1_beat_jump_pad_cancels_the_wait },
        { "test_i1_jump_button_cancels_the_wait", test_i1_jump_button_cancels_the_wait },
        { "test_i1_hot_cue_cancels_the_wait_an_empty_pad_does_not", test_i1_hot_cue_cancels_the_wait_an_empty_pad_does_not },
        { "test_i1_cue_on_the_playing_deck_cancels_a_start", test_i1_cue_on_the_playing_deck_cancels_a_start },
        { "test_i1_a_pad_that_stored_a_cue_cancels_next_time", test_i1_a_pad_that_stored_a_cue_cancels_next_time },
        { "test_f3_hidden_loop_700ms", test_f3_hidden_loop_700ms },
        { "test_f3_hidden_loop_3s", test_f3_hidden_loop_3s },
        { "test_loop_follows_the_shown_deck", test_loop_follows_the_shown_deck },
        { "test_loop_stays_on_its_deck", test_loop_stays_on_its_deck },
        { "test_other_rates_of_three_decks", test_other_rates_of_three_decks },
        { "test_status_four_decks", test_status_four_decks },
        { "test_guard_rows_change_nothing", test_guard_rows_change_nothing },
        { "test_scan_keeps_captured_decks", test_scan_keeps_captured_decks },
        { "test_no_scan_while_row_off", test_no_scan_while_row_off },
        { "test_scan_does_not_delay_jumps", test_scan_does_not_delay_jumps },
        { "test_scan_thread_refused", test_scan_thread_refused },
        { "test_worker_thread_refused_stops_reader", test_worker_thread_refused_stops_reader },
        { "test_ts_next_calls_jump", test_ts_next_calls_jump },
        { "test_ts_prev_calls_jump", test_ts_prev_calls_jump },
        { "test_pitched_paused_jump_checks_in_track_seconds", test_pitched_paused_jump_checks_in_track_seconds },
        { "test_ts_next_stopped_fraction", test_ts_next_stopped_fraction },
        { "test_not_captured_no_call", test_not_captured_no_call },
        { "test_track_search_option", test_track_search_option },
        { "test_track_search_default_on", test_track_search_default_on },
        { "test_side_from_deck_select_bits_not_key_sync", test_side_from_deck_select_bits_not_key_sync },
        { "test_loop_blocks_jump", test_loop_blocks_jump },
        { "test_jump_miss_banner", test_jump_miss_banner },
        { "test_jump_failure_banner_and_rearm", test_jump_failure_banner_and_rearm },
        { "test_jump_rearm_with_guard_row_on", test_jump_rearm_with_guard_row_on },
        { "test_status_jump_lines", test_status_jump_lines },
        { "test_verdict_fail_stays_on_its_deck", test_verdict_fail_stays_on_its_deck },
        { "test_verdict_open_check_is_unchecked", test_verdict_open_check_is_unchecked },
        { "test_verdict_miss_stays_on_its_deck", test_verdict_miss_stays_on_its_deck },
        { "test_other_rate_needs_the_other_decks_own_grid", test_other_rate_needs_the_other_decks_own_grid },
        { "test_hook_captures_by_id", test_hook_captures_by_id },
        { "test_fallback_scan", test_fallback_scan },
        { "test_no_scan_when_captured", test_no_scan_when_captured },
        { "test_scan_for_missing_deck34", test_scan_for_missing_deck34 },
        { "test_single_deck_shows", test_single_deck_shows },
        { "test_mod_shows_counts_by_name", test_mod_shows_counts_by_name },
        { "test_mod_loop4_icon", test_mod_loop4_icon },
        { "test_mod_loop_side_b", test_mod_loop_side_b },
        { "test_mod_short_loop_frozen", test_mod_short_loop_frozen },
        { "test_mod_slip_loop_running", test_mod_slip_loop_running },
        { "test_mod_loop_counts_to_loop_end", test_mod_loop_counts_to_loop_end },
        { "test_mod_loop_page2_from_led", test_mod_loop_page2_from_led },
        { "test_mod_loop_light_ends_loop", test_mod_loop_light_ends_loop },
        { "test_mod_loop_reset_on_load", test_mod_loop_reset_on_load },
        { "test_mod_loop_head_before_start", test_mod_loop_head_before_start },
        { "test_mod_loop_pressed_early", test_mod_loop_pressed_early },
        { "test_mod_slip_paused_stays", test_mod_slip_paused_stays },
        { "test_mod_end_of_track", test_mod_end_of_track },
        { "test_mod_rescan_result_adopted", test_mod_rescan_result_adopted },
        { "test_mod_bad_numbers_hidden", test_mod_bad_numbers_hidden },
        { "test_mod_loops_past_the_end_hidden", test_mod_loops_past_the_end_hidden },
        { "test_mod_reader_calls_core_while_held", test_mod_reader_calls_core_while_held },
        { "test_mod_load_hold", test_mod_load_hold },
        { "test_mod_title_a_b_a", test_mod_title_a_b_a },
        { "test_mod_title_after_library_track", test_mod_title_after_library_track },
        { "test_mod_title_two_loads_300ms", test_mod_title_two_loads_300ms },
        { "test_mod_stale_deck_title", test_mod_stale_deck_title },
        { "test_mod_stale_deck_title_900", test_mod_stale_deck_title_900 },
        { "test_mod_stale_deck_title_1300", test_mod_stale_deck_title_1300 },
        { "test_mod_stopped_snaps", test_mod_stopped_snaps },
        { "test_mod_stale_result_hidden", test_mod_stale_result_hidden },
        { "test_mod_eject_hides", test_mod_eject_hides },
        { "test_mod_no_phrases_hidden", test_mod_no_phrases_hidden },
        { "test_mod_bad_grid_hidden", test_mod_bad_grid_hidden },
        { "test_mod_streaming_hidden", test_mod_streaming_hidden },
        { "test_mod_streaming_name_varies", test_mod_streaming_name_varies },
        { "test_mod_log_ui_thread_only", test_mod_log_ui_thread_only },
        { "test_mod_status_page", test_mod_status_page },
        { "test_mod_page_live_loops", test_mod_page_live_loops },
        { "test_mod_page_live_redraw", test_mod_page_live_redraw },
        { "test_mod_page_live_narrow", test_mod_page_live_narrow },
        { "test_mod_page_live_deck_areas", test_mod_page_live_deck_areas },
        { "test_mod_page_live_no_count", test_mod_page_live_no_count },
        { "test_mod_frames_are_read_only", test_mod_frames_are_read_only },
        { "test_mod_feeders_while_ticking", test_mod_feeders_while_ticking },
        { "test_search_phrase_default", test_search_phrase_default },
        { "test_search_stock_passes", test_search_stock_passes },
        { "test_search_off_eats", test_search_off_eats },
        { "test_search_hold_until_release", test_search_hold_until_release },
        { "test_search_repeat", test_search_repeat },
        { "test_search_skip", test_search_skip },
        { "test_search_last_beat_next_phrase", test_search_last_beat_next_phrase },
        { "test_search_second_press_cancels", test_search_second_press_cancels },
        { "test_search_replaces_ts", test_search_replaces_ts },
        { "test_search_paused", test_search_paused },
        { "test_start_with_phrase", test_start_with_phrase },
        { "test_start_refusals", test_start_refusals },
        { "test_start_refusals_master", test_start_refusals_master },
        { "test_start_master_must_be_shown", test_start_master_must_be_shown },
        { "test_start_cancel_when_ref_stops", test_start_cancel_when_ref_stops },
        { "test_start_second_press_cancels", test_start_second_press_cancels },
        { "test_start_late_cancels", test_start_late_cancels },
        { "test_start_missed", test_start_missed },
        { "test_start_wrong_deck_turns_start_off", test_start_wrong_deck_turns_start_off },
        { "test_start_cancel_races_the_claim", test_start_cancel_races_the_claim },
        { "test_hook_captures_play_facade", test_hook_captures_play_facade },
        { "test_hook_captures_cue_facade", test_hook_captures_cue_facade },
        { "test_status_start_line", test_status_start_line },
        { "test_search_side_b_deck4", test_search_side_b_deck4 },
        { "test_search_in_loop", test_search_in_loop },
        { "test_search_not_ready", test_search_not_ready },
        { "test_search_mod_off_passes", test_search_mod_off_passes },
        { "test_f1_standing_deck_in_window_jumps_paused", test_f1_standing_deck_in_window_jumps_paused },
        { "test_f1_paused_double_tap", test_f1_paused_double_tap },
        { "test_f1_start_right_after_paused_jump", test_f1_start_right_after_paused_jump },
        { "test_f1_back_search_right_after_paused_jump", test_f1_back_search_right_after_paused_jump },
        { "test_f1_jumped_playing_deck_stays_playing", test_f1_jumped_playing_deck_stays_playing },
        { "test_f4_surface_create_fails", test_f4_surface_create_fails },
        { "test_f2_qon_call_not_before_the_lead", test_f2_qon_call_not_before_the_lead },
        { "test_f2_cancel_200ms_before_the_bar_withdraws", test_f2_cancel_200ms_before_the_bar_withdraws },
        { "test_cue_paused_start", test_cue_paused_start },
        { "test_cue_paused_start_uses_pad_latency", test_cue_paused_start_uses_pad_latency },
        { "test_cue_paused_start_waits_for_park_verdict", test_cue_paused_start_waits_for_park_verdict },
        { "test_cue_park_verdict_after_worker_look", test_cue_park_verdict_after_worker_look },
        { "test_cue_playing_jump_own_phrase", test_cue_playing_jump_own_phrase },
        { "test_cue_swap_both_jump", test_cue_swap_both_jump },
        { "test_cue_cancel_on_side_switch", test_cue_cancel_on_side_switch },
        { "test_cue_setting_off_drops_quietly", test_cue_setting_off_drops_quietly },
        { "test_cue_not_known", test_cue_not_known },
        { "test_cue_ref_hot_cue_cancels", test_cue_ref_hot_cue_cancels },
        { "test_cue_status_lines", test_cue_status_lines },
        { "test_cue_shift_pad_short_arms", test_cue_shift_pad_short_arms },
        { "test_cue_shift_empty_pad_stays_stock", test_cue_shift_empty_pad_stays_stock },
        { "test_cue_hold_three_seconds_deletes", test_cue_hold_three_seconds_deletes },
        { "test_cue_still_hold_deletes_at_release", test_cue_still_hold_deletes_at_release },
        { "test_cue_shift_up_then_hold_never_reaches_firmware", test_cue_shift_up_then_hold_never_reaches_firmware },
        { "test_cue_other_side_shift_arms", test_cue_other_side_shift_arms },
        { "test_cue_other_side_shift_hold_never_reaches_firmware", test_cue_other_side_shift_hold_never_reaches_firmware },
        { "test_cue_plain_press_on_armed_pad_cancels", test_cue_plain_press_on_armed_pad_cancels },
        { "test_cue_plain_press_after_fire_quiet", test_cue_plain_press_after_fire_quiet },
        { "test_cue_side_switch_during_hold", test_cue_side_switch_during_hold },
        { "test_cue_arm_on_by_default", test_cue_arm_on_by_default },
        { "test_cue_stock_when_off_or_other_mode", test_cue_stock_when_off_or_other_mode },
        { "test_cue_blink", test_cue_blink },
        { "test_cue_learns_live_cue_then_file", test_cue_learns_live_cue_then_file },
        { "test_cue_rereads_file_after_led_change", test_cue_rereads_file_after_led_change },
        { "test_cue_reread_adopts_file_cue", test_cue_reread_adopts_file_cue },
    };
    return run_tests(argc, argv, tests, (int)(sizeof tests / sizeof tests[0]), "test_mod");
}
