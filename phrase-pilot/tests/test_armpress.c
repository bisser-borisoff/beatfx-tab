/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for armpress.c: the SHIFT + pad classifier of one side, the hold count, the blink phase and the
 * ring packing. Pure: no fake core. */
#include <stdio.h>
#include <string.h>

#include "armpress.h"
#include "tunables.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

static ap_side S;
static ap_ctx X;
static ap_ev E[4];
static int feed(uint8_t pads, int shift, uint32_t t) { return ap_feed(&S, pads, shift, &X, t, E); }
static void setup(void)
{
    ap_init(&S);
    X = (ap_ctx){ 1, 1, 0, 0x05 /* pads 1 and 3 lit */, -1 };
    memset(E, 0, sizeof E);
}

static void test_ap_short_press_arms(void) {
    feed(0x00, 0, 0);                     /* primes */
    CHECK(feed(0x04, 1, 10) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, 1, 810) == 1 && E[0].kind == AP_ARM && E[0].pad == 2 && E[0].alt == 0 && S.hide == 0);
}
static void test_ap_shift_empty_pad_stock(void) {   /* P2: SHIFT + an empty pad records a cue */
    feed(0x00, 0, 0);
    CHECK(feed(0x02, 1, 10) == 0 && S.hide == 0 && feed(0x00, 1, 300) == 0);
}
static void test_ap_hold_passes_to_firmware(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    CHECK(feed(0x04, 1, 3009) == 0 && S.hide == 0x04 && ap_hold_pub(&S) != 0);
    CHECK(feed(0x04, 1, 3010) == 1 && E[0].kind == AP_DELETE && E[0].pad == 2 && S.hide == 0 && ap_hold_pub(&S) == 0);
    CHECK(feed(0x00, 1, 3500) == 0);
}
/* deck test 2026-12-05: the real deck sends ERP_IN frames on a change, so a still hold has no frame at 3 s. The release
 * frame ends the hold all the same: with the own SHIFT still down the firmware gets the delete in that frame (the pad set
 * for one frame: it sees SHIFT + pad), never an arm */
static void test_ap_hold_no_frame_release_deletes(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    CHECK(feed(0x00, 1, 3600) == 1 && E[0].kind == AP_DELETE && E[0].pad == 2 && S.force == 0x04 && S.hide == 0);
    CHECK(feed(0x00, 1, 3700) == 0 && S.force == 0);   /* the next frame: the release */
}
static void test_ap_hold_no_frame_other_shift_voids(void) {
    feed(0, 0, 0); feed(0x04, 2, 10);
    CHECK(feed(0x00, 2, 3600) == 1 && E[0].kind == AP_VOID && S.force == 0);
}
static void test_ap_hold_no_frame_both_up_voids(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    CHECK(feed(0x00, 0, 3600) == 1 && E[0].kind == AP_VOID && S.force == 0);
}
static void test_ap_hold_no_frame_deck_switched_voids(void) {   /* the press would land on the other deck */
    feed(0, 0, 0); feed(0x04, 1, 10);
    X.alt = 1;                                          /* a quick DECK tap: its frames came before the LED frame named the deck */
    CHECK(feed(0x00, 1, 3600) == 1 && E[0].kind == AP_VOID && S.force == 0);
}
static void test_ap_hold_no_frame_mode_switched_voids(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    X.cue_mode = 0;
    CHECK(feed(0x00, 1, 3600) == 1 && E[0].kind == AP_VOID && S.force == 0);
}
static void test_ap_hold_no_frame_setting_off_nothing(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    X.on = 0;
    CHECK(feed(0x00, 1, 3600) == 0 && S.force == 0);
}
static void test_ap_shift_up_first_voids(void) {    /* Review Focus 4 */
    feed(0, 0, 0); feed(0x04, 1, 10);
    CHECK(feed(0x04, 0, 500) == 0 && S.hide == 0x04);
    CHECK(feed(0x04, 0, 3010) == 1 && E[0].kind == AP_VOID && S.hide == 0x04);
    CHECK(feed(0x04, 0, 4000) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, 0, 4100) == 0 && S.hide == 0);
}
static void test_ap_shift_up_first_short_arms(void) {
    feed(0, 0, 0); feed(0x04, 1, 10); feed(0x04, 0, 300);
    CHECK(feed(0x00, 0, 900) == 1 && E[0].kind == AP_ARM);
}
static void test_ap_plain_press_on_armed_pad(void) {
    X.armed_pad = 2; feed(0, 0, 0);
    CHECK(feed(0x04, 0, 10) == 1 && E[0].kind == AP_PLAIN && E[0].pad == 2 && S.hide == 0x04);
    CHECK(feed(0x00, 0, 200) == 0 && S.hide == 0);
    CHECK(feed(0x01, 0, 300) == 0 && S.hide == 0);  /* another pad: stock */
}
/* 2026-12-05, b.sr: either SHIFT arms (the left SHIFT with a right pad); only the pad's own SHIFT lets the firmware delete */
static void test_ap_other_shift_arms(void) {
    feed(0x00, 0, 0);
    CHECK(feed(0x04, AP_SHIFT_OTHER, 10) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, AP_SHIFT_OTHER, 810) == 1 && E[0].kind == AP_ARM && E[0].pad == 2 && E[0].alt == 0 && S.hide == 0);
}
static void test_ap_other_shift_hold_never_deletes(void) {   /* unhidden, the firmware would see a plain press: a hot cue jump */
    feed(0, 0, 0); feed(0x04, AP_SHIFT_OTHER, 10);
    CHECK(feed(0x04, AP_SHIFT_OTHER, 1500) == 0 && S.hide == 0x04 && ap_hold_pub(&S) == 0);   /* no delete count */
    CHECK(feed(0x04, AP_SHIFT_OTHER, 3010) == 1 && E[0].kind == AP_VOID && S.hide == 0x04);
    CHECK(feed(0x04, AP_SHIFT_OTHER, 4000) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, AP_SHIFT_OTHER, 4100) == 0 && S.hide == 0);
}
static void test_ap_own_shift_joins_hold_deletes(void) {
    feed(0, 0, 0); feed(0x04, AP_SHIFT_OTHER, 10);
    CHECK(feed(0x04, AP_SHIFT_OTHER | AP_SHIFT_OWN, 1000) == 0 && ap_hold_pub(&S) != 0);
    CHECK(feed(0x04, AP_SHIFT_OWN, 3010) == 1 && E[0].kind == AP_DELETE && S.hide == 0);
}
static void test_ap_other_shift_on_armed_pad_times(void) {   /* like the own SHIFT: no plain press */
    X.armed_pad = 2; feed(0, 0, 0);
    CHECK(feed(0x04, AP_SHIFT_OTHER, 10) == 0 && S.pad == 2 && S.hide == 0x04);
}
static void test_ap_other_shift_empty_pad_stock(void) {
    feed(0, 0, 0);
    CHECK(feed(0x02, AP_SHIFT_OTHER, 10) == 0 && S.hide == 0 && feed(0x00, AP_SHIFT_OTHER, 300) == 0);
}
static void test_ap_other_shift_hides_second_pad(void) {
    feed(0, 0, 0); feed(0x04, AP_SHIFT_OTHER, 10);
    CHECK(feed(0x05, AP_SHIFT_OTHER, 100) == 0 && S.hide == 0x05 && S.pad == 2);
}
static void test_ap_stock_when_not_ready(void) {
    X.on = 0; feed(0, 0, 0); CHECK(feed(0x04, 1, 10) == 0 && S.hide == 0); feed(0, 1, 20);
    X.on = 1; X.cue_mode = 0; CHECK(feed(0x04, 1, 30) == 0 && S.hide == 0); feed(0, 1, 40);
    X.cue_mode = 1; X.alt = -1; CHECK(feed(0x04, 1, 50) == 0 && S.hide == 0);
}
static void test_ap_second_pad_while_timing(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    CHECK(feed(0x05, 1, 100) == 0 && S.hide == 0x05);
    CHECK(feed(0x04, 1, 200) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, 1, 300) == 1 && E[0].kind == AP_ARM && E[0].pad == 2);
}
/* Gemini F1: SHIFT let go first with the pad held 1 s or more (the delete count shows from 1 s): nothing is armed or
 * deleted, the press is void (README "Delete"); a quick SHIFT-first tap under 1 s still arms */
static void test_ap_shift_up_during_count_voids(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    CHECK(feed(0x04, 0, 2500) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, 0, 2600) == 1 && E[0].kind == AP_VOID && E[0].pad == 2 && S.hide == 0);
    setup(); feed(0, 0, 0); feed(0x04, 1, 10); feed(0x04, 0, 300);
    CHECK(feed(0x00, 0, 1500) == 1 && E[0].kind == AP_VOID);
}
/* Gemini F1: the own SHIFT let go and pressed again before 3 s: no delete (once down it must stay down) */
static void test_ap_own_shift_regrip_never_deletes(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    feed(0x04, 0, 500);
    feed(0x04, 1, 2950);
    CHECK(feed(0x04, 1, 3010) == 1 && E[0].kind == AP_VOID && S.hide == 0x04);
    CHECK(feed(0x00, 1, 3100) == 0 && S.hide == 0);
}
/* Gemini F2: the side switched to another deck mid-hold: the press ends void at once, its bit stays hidden until the
 * release and never reaches the firmware (it would delete the other deck's cue) */
static void test_ap_deck_switch_mid_hold_voids(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    X.alt = 1;
    CHECK(feed(0x04, 1, 1000) == 1 && E[0].kind == AP_VOID && E[0].alt == 0 && S.hide == 0x04 && ap_hold_pub(&S) == 0);
    CHECK(feed(0x04, 1, 3010) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, 1, 3100) == 0 && S.hide == 0);
}
/* Gemini F2: the pads switched to another mode mid-hold (BEAT LOOP, BEAT JUMP...): void, never handed on, never armed */
static void test_ap_pad_mode_switch_mid_hold_voids(void) {
    feed(0, 0, 0); feed(0x04, 1, 10);
    X.cue_mode = 0;
    CHECK(feed(0x04, 1, 1000) == 1 && E[0].kind == AP_VOID && S.hide == 0x04);
    CHECK(feed(0x04, 1, 3010) == 0 && S.hide == 0x04);
    CHECK(feed(0x00, 1, 3100) == 0 && S.hide == 0);
    setup(); feed(0, 0, 0); feed(0x04, 1, 10); X.cue_mode = 0; feed(0x04, 1, 500);
    CHECK(feed(0x00, 1, 800) == 0);
}
static void test_ap_setting_off_mid_hold(void) {
    feed(0, 0, 0); feed(0x04, 1, 10); X.on = 0;
    CHECK(feed(0x04, 1, 100) == 0 && S.hide == 0x04 && feed(0x00, 1, 200) == 0 && S.hide == 0);
}
static void test_ap_first_frame_primes(void) { CHECK(feed(0x04, 1, 0) == 0 && S.hide == 0 && feed(0x00, 1, 50) == 0); }
static void test_ap_hold_count_and_blink(void) {
    CHECK(ap_hold_count(999) == 0 && ap_hold_count(1000) == 2 && ap_hold_count(1999) == 2);
    CHECK(ap_hold_count(2000) == 1 && ap_hold_count(2999) == 1 && ap_hold_count(3000) == 0);
    CHECK(ap_blink_dark(500, 500) == 1 && ap_blink_dark(699, 500) == 1 && ap_blink_dark(700, 500) == 0 && ap_blink_dark(900, 500) == 1);
}
static void test_ap_ev_pack(void) {
    ap_ev e = { AP_VOID, 7, 1 }, r;
    CHECK(ap_ev_unpack(ap_ev_pack(&e), &r) == 1 && r.kind == AP_VOID && r.pad == 7 && r.alt == 1);
    CHECK(ap_ev_unpack(EV_PAD3, &r) == 0 && ap_ev_unpack(EV_PAD_UP8, &r) == 0);
}

typedef void (*test_fn)(void);
int main(int argc, char **argv)
{
    static const struct { const char *name; test_fn fn; } tests[] = {
        { "test_ap_short_press_arms", test_ap_short_press_arms },
        { "test_ap_shift_empty_pad_stock", test_ap_shift_empty_pad_stock },
        { "test_ap_hold_passes_to_firmware", test_ap_hold_passes_to_firmware },
        { "test_ap_hold_no_frame_release_deletes", test_ap_hold_no_frame_release_deletes },
        { "test_ap_hold_no_frame_other_shift_voids", test_ap_hold_no_frame_other_shift_voids },
        { "test_ap_hold_no_frame_both_up_voids", test_ap_hold_no_frame_both_up_voids },
        { "test_ap_hold_no_frame_deck_switched_voids", test_ap_hold_no_frame_deck_switched_voids },
        { "test_ap_hold_no_frame_mode_switched_voids", test_ap_hold_no_frame_mode_switched_voids },
        { "test_ap_hold_no_frame_setting_off_nothing", test_ap_hold_no_frame_setting_off_nothing },
        { "test_ap_shift_up_first_voids", test_ap_shift_up_first_voids },
        { "test_ap_shift_up_first_short_arms", test_ap_shift_up_first_short_arms },
        { "test_ap_plain_press_on_armed_pad", test_ap_plain_press_on_armed_pad },
        { "test_ap_stock_when_not_ready", test_ap_stock_when_not_ready },
        { "test_ap_second_pad_while_timing", test_ap_second_pad_while_timing },
        { "test_ap_setting_off_mid_hold", test_ap_setting_off_mid_hold },
        { "test_ap_shift_up_during_count_voids", test_ap_shift_up_during_count_voids },
        { "test_ap_own_shift_regrip_never_deletes", test_ap_own_shift_regrip_never_deletes },
        { "test_ap_deck_switch_mid_hold_voids", test_ap_deck_switch_mid_hold_voids },
        { "test_ap_pad_mode_switch_mid_hold_voids", test_ap_pad_mode_switch_mid_hold_voids },
        { "test_ap_first_frame_primes", test_ap_first_frame_primes },
        { "test_ap_hold_count_and_blink", test_ap_hold_count_and_blink },
        { "test_ap_ev_pack", test_ap_ev_pack },
        { "test_ap_other_shift_arms", test_ap_other_shift_arms },
        { "test_ap_other_shift_hold_never_deletes", test_ap_other_shift_hold_never_deletes },
        { "test_ap_own_shift_joins_hold_deletes", test_ap_own_shift_joins_hold_deletes },
        { "test_ap_other_shift_on_armed_pad_times", test_ap_other_shift_on_armed_pad_times },
        { "test_ap_other_shift_empty_pad_stock", test_ap_other_shift_empty_pad_stock },
        { "test_ap_other_shift_hides_second_pad", test_ap_other_shift_hides_second_pad },
    };
    const int n = (int)(sizeof tests / sizeof tests[0]);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        int before = fails;
        setup();
        tests[i].fn();
        if (fails != before) {
            fprintf(stderr, "FAIL: %s\n", tests[i].name);
            bad++;
        }
    }
    printf("test_armpress: %d tests, %d checks, %d failed\n", n, checks, bad);
    return bad ? 1 : 0;
}
