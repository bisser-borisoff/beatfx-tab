/* SPDX-License-Identifier: GPL-3.0-only
 * Host tests for panel_track: the touch positions are the ones recorded on the deck
 * (stock tab at 1250,268; the open panel's handle at 1067,266). On 4 DECK both sit DECK4_DY lower
 * (xwd of the deck, 2026-12-12: tab and handle at y 275-322 instead of 237-284). */
#include <stdio.h>

#include "geometry.h"
#include "panel_track.h"

static int g_fail, g_checks;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        g_checks++;                                                                      \
        if (!(cond)) {                                                                   \
            g_fail++;                                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                       \
        }                                                                                \
    } while (0)

static void test_tab_opens_and_handle_closes(void)
{
    CHECK(pt_on_touch(PT_CLOSED, 1250, 268, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1067, 266, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_UNKNOWN, 1250, 268, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_UNKNOWN, 1067, 266, 0) == PT_CLOSED);
}

static void test_assignment_is_absolute(void)
{
    CHECK(pt_on_touch(PT_OPEN, 1250, 268, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1067, 266, 0) == PT_CLOSED);
}

/* On the deck only the stock tab's own zone (drawn from x 1196 on) opens the panel: a tap on
 * the name further left did not, yet v0.1.2 counted it and hid the label (b.sr, 2026-11-04). A
 * tap in the grey just left of the value box did open it. 1.2 counts from 6 px left of the
 * drawn edge. */
static void test_only_the_stock_tab_zone_opens(void)
{
    CHECK(pt_on_touch(PT_CLOSED, 1150, 250, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_UNKNOWN, 1150, 250, 0) == PT_UNKNOWN);
    CHECK(pt_on_touch(PT_CLOSED, 1189, 260, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_CLOSED, 1190, 260, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1196, 260, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1197, 260, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1215, 260, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1266, 259, 0) == PT_OPEN);
}

static void test_other_touches_change_nothing(void)
{
    const int states[] = { PT_UNKNOWN, PT_CLOSED, PT_OPEN };
    for (int i = 0; i < 3; i++) CHECK(pt_on_touch(states[i], 600, 400, 0) == states[i]);
}

/* Final review, Important 3: wrongly recording "closed" puts the label over the open panel,
 * so the handle zone is the drawn handle and no more (1.2: x 1054-1079, y 237-284; 1.1 took
 * 7 px more either side, which the review of 2026-12-12 flagged). */
static void test_open_panel_content_near_the_handle_does_not_close(void)
{
    CHECK(pt_on_touch(PT_OPEN, 1095, 310, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1040, 250, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1068, 255, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_OPEN, 1054, 237, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_OPEN, 1079, 284, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_OPEN, 1053, 260, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1080, 260, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1067, 236, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1067, 285, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1050, 288, 0) == PT_OPEN);
}

static void test_region_edges(void)
{
    CHECK(pt_on_touch(PT_CLOSED, 1200, 215, 0) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1129, 268, 0) == PT_CLOSED);
    CHECK(pt_on_touch(PT_CLOSED, 1250, 296, 0) == PT_CLOSED);
}

/* 4 DECK (b.sr's deck, 2026-12-12): the same tab and handle, 38 px lower; the open panel
 * itself stays where it is on 2 DECK. */
static void test_four_deck_zones_are_lower(void)
{
    CHECK(DECK4_DY == 38);
    CHECK(pt_on_touch(PT_CLOSED, 1250, 268 + 38, DECK4_DY) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1067, 266 + 38, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_UNKNOWN, 1250, 300, DECK4_DY) == PT_OPEN);  /* the tab's middle, y 275-322 */
    CHECK(pt_on_touch(PT_UNKNOWN, 1066, 300, DECK4_DY) == PT_CLOSED); /* the handle's middle */
    /* the edges, moved with it */
    CHECK(pt_on_touch(PT_CLOSED, 1200, 215 + 38, DECK4_DY) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1200, 214 + 38, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_CLOSED, 1250, 295 + 38, DECK4_DY) == PT_OPEN);
    CHECK(pt_on_touch(PT_CLOSED, 1250, 296 + 38, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_CLOSED, 1189, 300, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_CLOSED, 1190, 300, DECK4_DY) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1067, 237 + 38, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_OPEN, 1067, 236 + 38, DECK4_DY) == PT_OPEN);
    CHECK(pt_on_touch(PT_OPEN, 1067, 284 + 38, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_OPEN, 1067, 285 + 38, DECK4_DY) == PT_OPEN);
    /* 2 DECK's spots mean nothing there: lane 1's waveform under a closed panel, the panel's
     * beat buttons over an open one */
    CHECK(pt_on_touch(PT_CLOSED, 1250, 230, DECK4_DY) == PT_CLOSED);
    CHECK(pt_on_touch(PT_OPEN, 1067, 245, DECK4_DY) == PT_OPEN);
    /* and on 2 DECK, 4 DECK's handle spot is below the handle */
    CHECK(pt_on_touch(PT_OPEN, 1067, 315, 0) == PT_OPEN);
}

/* The layout buttons (xwd, 2026-12-12): 2 DECK x 181-241, 2/4 DECK 243-312, 4 DECK 314-374,
 * y 17-48; both left ones are two decks. Sure only 8 px or more inside a button. */
static void test_layout_touch(void)
{
    CHECK(pt_layout_touch(212, 33) == 2);
    CHECK(pt_layout_touch(277, 33) == 2);
    CHECK(pt_layout_touch(343, 33) == 4);
    CHECK(pt_layout_touch(189, 25) == 2 && pt_layout_touch(233, 40) == 2);
    CHECK(pt_layout_touch(251, 33) == 2 && pt_layout_touch(304, 33) == 2);
    CHECK(pt_layout_touch(322, 33) == 4 && pt_layout_touch(366, 33) == 4);
    /* edges, separators and the margin: unsure */
    CHECK(pt_layout_touch(188, 33) == PT_LAYOUT_UNSURE && pt_layout_touch(234, 33) == PT_LAYOUT_UNSURE);
    CHECK(pt_layout_touch(242, 33) == PT_LAYOUT_UNSURE);
    CHECK(pt_layout_touch(305, 33) == PT_LAYOUT_UNSURE && pt_layout_touch(313, 33) == PT_LAYOUT_UNSURE);
    CHECK(pt_layout_touch(321, 33) == PT_LAYOUT_UNSURE && pt_layout_touch(367, 33) == PT_LAYOUT_UNSURE);
    CHECK(pt_layout_touch(343, 24) == PT_LAYOUT_UNSURE && pt_layout_touch(343, 41) == PT_LAYOUT_UNSURE);
    CHECK(pt_layout_touch(343, 55) == PT_LAYOUT_UNSURE && pt_layout_touch(343, 0) == PT_LAYOUT_UNSURE);
    CHECK(pt_layout_touch(160, 33) == PT_LAYOUT_UNSURE && pt_layout_touch(392, 72) == PT_LAYOUT_UNSURE);
    /* elsewhere: nothing */
    CHECK(pt_layout_touch(159, 33) == 0 && pt_layout_touch(393, 33) == 0);
    CHECK(pt_layout_touch(343, 73) == 0);
    CHECK(pt_layout_touch(480, 33) == 0); /* SINGLE / CONTINUE */
    CHECK(pt_layout_touch(1250, 300) == 0 && pt_layout_touch(1067, 266) == 0);
}

int main(void)
{
    test_tab_opens_and_handle_closes();
    test_assignment_is_absolute();
    test_only_the_stock_tab_zone_opens();
    test_other_touches_change_nothing();
    test_open_panel_content_near_the_handle_does_not_close();
    test_region_edges();
    test_four_deck_zones_are_lower();
    test_layout_touch();
    printf("test_panel_track: %d/%d checks passed\n", g_checks - g_fail, g_checks);
    return g_fail ? 1 : 0;
}
