/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The Task 12 e2e anomaly through the whole mod: ERP_IN frames through the captured filter, the
 * loop light through on_frame (quantize on, D0a bit 7 low in every other 300 ms while the deck
 * loops), deck_info positions and tick(). Deck 1 plays Givemethat (469 ms beats); 4 BEAT makes a
 * 4-beat loop on beat 148; a second 4 BEAT halves it to 2 beats, under 1 bar, so the count must
 * show the phrase count frozen at the loop start (beat 148 -> phrase at 161 -> 13, design 4.6).
 * The loop state is read through the per-deck view; the loop detection is what is tested.
 *
 * The deck model for a press with the head behind the new end is the one measured in the
 * emulator (probe-capture.txt 2496952): no jump at the press, the head plays on to the OLD end,
 * wraps by the OLD length, then loops at the new length.
 */
#include "mod_fake.h"
#include "tunables.h"

static void start(void)
{
    fake_core(&g_core, 0, 0);
    M = az_mod_v1_entry();
    CHECK(M && M->init && M->tick);
    CHECK(M->init(&g_core) == 0);
    led_send_base();
}

#define BEAT 469.0
static double g_lo, g_hi;   /* the fake deck's loop [g_lo, g_hi) while g_looping */
static double g_next_hi;    /* > 0: the loop end the deck takes at its next wrap */
static int g_looping, g_wraps;
static unsigned char g_led[120];

static void led_send(void)
{
    long t = atomic_load(&g_sim_ms);
    int low = g_looping && (t / 300) % 2;
    g_led[0x0a] = (unsigned char)(0x08 | (low ? 0x00 : 0x80));
    M->on_frame(AZ_BUS_ERP_LED, g_led, 120);
}

/* one 33 ms deck period (the head plays and wraps in the deck's loop), the LED frame, the tick */
static void deck_step(void)
{
    double p = deck_pos_ms(0) + 33.0;
    if (g_looping && p >= g_hi) {
        p -= g_hi - g_lo;
        g_wraps++;
        if (g_next_hi > 0) {
            g_hi = g_next_hi;
            g_next_hi = 0;
        }
    }
    deck_pos(0, p);
    led_send();
    step();
}

/* the 4-beat loop from the first press, then about 3.5 s of it (the six screenshots) */
static void first_press(void)
{
    std_sticks(1, 1);
    deck_give(0, 1, GIVE_MS(148.2));
    deck_da(1, 0, DA_MS(52));
    start();
    CHECK(until(both_valid));
    memset(g_led, 0, sizeof g_led);
    led_send();
    in_send(); /* the first ERP_IN frame is the baseline */
    step();
    in_press(0, B_LOOP, 2); /* 4 BEAT, quantize on: the loop starts on beat 148 */
    g_looping = 1;
    g_lo = GIVE_MS(148.0);
    g_hi = GIVE_MS(152.0);
    deck_step();
    deck_view v;
    view_of(0, &v);
    CHECK(v.looping == 1 && v.loop_mod == 1 && vbeats(&v) == 4);
    for (int i = 0; i < 3500 / 33; i++) deck_step();
}

/* the second 4 BEAT at `phase` beats into the turn; the deck halves at once (head before the new
 * end) or at its old end (head behind it). Returns the ticks over 5 s, from the deck's first
 * wrap at the new length on, where the count was not the frozen 13. */
static int second_press(double phase)
{
    double at = g_lo + phase * BEAT;
    while (!(deck_pos_ms(0) >= at && deck_pos_ms(0) < at + 33.0)) deck_step();
    in_press(0, B_LOOP, 2);
    if (phase < 2.0) g_hi = GIVE_MS(150.0);
    else g_next_hi = GIVE_MS(150.0);
    deck_view v;
    int w0 = g_wraps, need = phase < 2.0 ? 1 : 2, gone = 0;
    for (int i = 0; i < 200 && g_wraps - w0 < need; i++) { /* until the first 2-beat wrap */
        deck_step();
        view_of(0, &v);
        if (v.looping != 1) gone++;
    }
    CHECK(g_wraps - w0 == need);
    CHECK(gone == 0); /* the loop never leaves */
    int bad = 0, seen[70] = { 0 };
    for (int i = 0; i < 5000 / 33; i++) {
        deck_step();
        view_of(0, &v);
        int beats = v.valid ? vbeats(&v) : -1;
        if (beats >= 0 && beats < 70) seen[beats]++;
        if (!(v.looping == 1 && beats == 13)) bad++;
    }
    if (bad) {
        printf("  press at %.2f beats: %d of %d ticks not the frozen 13; beats:", phase, bad, 5000 / 33);
        for (int k = 0; k < 70; k++)
            if (seen[k]) printf(" %d x%d", k, seen[k]);
        printf("\n");
    }
    return bad;
}

/* control: the head in the first half, the deck halves at once */
static void test_mod_halving_first_half(void)
{
    first_press();
    CHECK(second_press(0.7) == 0);
    media_drop();
}

/* the anomaly: the head in the last beat of the 4-beat loop (about 3.5 beats, one screenshot
 * after the sixth); the deck plays on to the old end and then loops 2 beats */
static void test_mod_halving_last_beat_frozen(void)
{
    first_press();
    CHECK(second_press(3.5) == 0);
    media_drop();
}

/* the head between the new end and the last beat: the old-end wrap comes after PEND_MS */
static void test_mod_halving_third_beat_frozen(void)
{
    first_press();
    CHECK(second_press(2.3) == 0);
    media_drop();
}

int main(int argc, char **argv)
{
    static const struct test_entry tests[] = {
        { "test_mod_halving_first_half", test_mod_halving_first_half },
        { "test_mod_halving_last_beat_frozen", test_mod_halving_last_beat_frozen },
        { "test_mod_halving_third_beat_frozen", test_mod_halving_third_beat_frozen },
    };
    return run_tests(argc, argv, tests, (int)(sizeof tests / sizeof tests[0]), "test_mod_loop_halving");
}
