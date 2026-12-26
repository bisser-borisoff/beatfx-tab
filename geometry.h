/* SPDX-License-Identifier: GPL-3.0-only
 *
 * geometry: every value to calibrate on the deck, in one place. Screen pixels (1280x800)
 * and 0xRRGGBB colours. First values: measured from photos and recorded touches
 * (2026-11-04), then calibrated on the deck in v0.1.1 to v0.1.4.
 */
#ifndef BEATFX_GEOMETRY_H
#define BEATFX_GEOMETRY_H

#include "panel_track.h"

/* The mod's label, right-aligned and opaque. It covers the stock tab, which photos on the
 * deck (2026-11-04, v0.1.0) put at about x 1197-1280, y 237-282, with a few pixels to spare.
 * v0.1.3: 24 px wider to the left, so the name has its room left of the tab's touch zone. */
#define LABEL_X 1106
#define LABEL_Y 233
#define LABEL_W 174
#define LABEL_H 52

/* 1.2: two 1 px notches on the label's left edge, NOTCH_H high, at rows NOTCH_H..2*NOTCH_H and 3*NOTCH_H..4*NOTCH_H of
 * the label. They keep the waveforms smooth. The label covers the end of deck 1's lane, so X updates what is left of
 * the lane as separate boxes, one per band of rows. The deck's X driver (modesetting_drv.so, read and measured
 * 2026-12-26) rotates up to 4 boxes one by one, and any box longer than 16 times its height on the CPU: on 4 DECK the
 * lane (1220x84 at 40,211) became 1220x60 and 1066x24, both on the CPU, some 99,000 pixels a frame, X at 55 % of a core
 * and a stuttering waveform. With 5 boxes or more it copies one box around them all in hardware (X at 5 %). The
 * notches make the lane 5 boxes on its own. Each band stays over 4096 pixels (below that the upload goes to the CPU
 * too). tests/test_lane_boxes.c checks this for the measured lanes. */
#define NOTCHES 2
#define NOTCH_H 6
#define COL_NOTCH 0x000000 /* the waveform's background */

/* Only the stock tab's own zone opens the panel, from TAB_X0 (its left edge on the photos) to
 * the right edge: on the deck a tap on the name, left of it, did not, and a tap in the grey
 * just left of the value box did (b.sr, 2026-11-04). The arrow and the value box are drawn
 * inside it and the name left of it, ZONE_MARGIN pixels clear of the edge either side. */
#define TAB_X0 1197
#define TAB_Y0 215
#define TAB_Y1 295
#define ZONE_MARGIN 6
/* 1.2: where a landing counts as a tap on the tab. The xwd of 2026-12-12 draws the tab from
 * x 1196, so the zone starts a few pixels left of it: a wrong "open" only shows the stock tab,
 * a missed one puts the label over the open panel. The drawing still goes by TAB_X0. */
#define TAB_TOUCH_X0 1190

/* A touch here is a tap on the open panel's handle: the panel closes. 1.2: exactly the drawn
 * handle (xwd, 2026-12-12: x 1054-1079, y 237-284 on 2 DECK), no margin (1.1 took 1047-1088,
 * 235-290): a wrong "closed" puts the label over the open panel, a missed one only shows the
 * stock tab. [assumption] the deck's hit box is at least the drawn handle. */
#define HANDLE_X0 1054
#define HANDLE_X1 1079
#define HANDLE_Y0 237
#define HANDLE_Y1 284

/* 4 DECK (xwd of the deck, 2026-12-12): the stock tab and the open panel's handle sit DECK4_DY
 * pixels lower than on 2 DECK and 2/4 DECK (both at y 275-322 instead of 237-284, same size, same
 * x); the open panel itself (x 1090-1269, y 89-479) does not move, and it stays open or closed
 * across a view change. The label and both touch zones move down with the tab. */
#define DECK4_DY 38

/* The layout buttons at the top of WAVEFORM (xwd, 2026-12-12): 2 DECK, 2/4 DECK and 4 DECK
 * drawn in one box, x 180-375, y 16-49, split at x 242 and 313. The core passes a mod only the
 * moment a finger lands, so the mod cannot see when the finger lifts (when the deck acts, below)
 * or whether a touch on a button's edge switches anything. A landing at least LAYOUT_SURE px inside a
 * drawn button is a press of that button; anywhere else in the box with a wide margin
 * (LAYOUT_X0..X1, LAYOUT_Y0..Y1: the header between the title and SINGLE / CONTINUE) it may or
 * may not switch. */
#define LAYOUT_X0 160
#define LAYOUT_X1 392
#define LAYOUT_Y0 0
#define LAYOUT_Y1 72
#define LB_Y0 17 /* the drawn buttons, inside the box's lines */
#define LB_Y1 48
#define LB2_X0 181
#define LB2_X1 241
#define LB24_X0 243
#define LB24_X1 312
#define LB4_X0 314
#define LB4_X1 374
#define LAYOUT_SURE 8

/* The deck acts on these buttons, on the tab and on the handle when the finger lifts (b.sr's
 * deck, 2026-12-12: held 10 s, nothing changed until the lift). After a landing on the layout
 * buttons the label waits until the core's deck count can be trusted. The core (AZ-MODS 1.2.9)
 * re-reads the layout every 30th overlay tick while WAVEFORM is up, and a mod's tick runs at
 * most once per overlay tick and at most every 33 ms. One finger: a change of the count after
 * the only landing in the wait shows that finger has lifted and the deck has acted, so a sure
 * press ends the wait when the count changes to its layout, an unsure touch when the count
 * changes at all. Otherwise the wait lasts LAYOUT_TICKS mod ticks on WAVEFORM: four seconds or
 * more, enough for a finger held some three seconds and two re-reads after it lifts. */
#define LAYOUT_TICKS 121

/* TRACK INFO's button, the "i" at the top right, which is also its X while it is open (xwd,
 * 2026-12-12: the glyph at x 1236-1259, y 23-46, right of a separator at x 1214). It acts when
 * the finger lifts, and the watcher sees the panel up to TI_WATCH_MS later: after a landing in
 * this zone (wider than the button) the label stays hidden until the watcher sees the panel
 * open or close, or TI_BUTTON_MS pass. */
#define TI_BUTTON_X0 1205
#define TI_BUTTON_Y1 72
#define TI_BUTTON_MS 3000

/* A tap on the tab or the handle may have met another screen or TRACK INFO when it landed
 * within this long before the core showed the mod the change: the core sees WAVEFORM go up to
 * about 65 ms late (AZ-MODS 1.2.9: WAVE_SEEN_MS), plus an overlay tick or two. */
#define SCREEN_AMBIG_MS 250
/* and how long after a landing the deck may still act on it (press-acting controls: EP147
 * reads the touch after the core) */
#define TOUCH_LAG_MS 50
/* A gap between the mod's ticks longer than this (they come every 33 to about 70 ms) means the
 * overlay thread was held up: BROWSE and back to WAVEFORM may have come and gone unseen (a
 * person needs more than a quarter of a second for that). */
#define STALL_MS 150

/* After a tap on the handle closes the panel (as far as the mod knows), the label waits
 * HANDLE_HOLD_TICKS mod ticks (half a second or more): the panel closes when the finger lifts,
 * and until then the label would sit on the open panel. A finger held on the handle longer than
 * that still sees the label over the panel until it lifts. */
#define HANDLE_HOLD_TICKS 15

/* Background: grey while the effect is off, the effect's X-PAD colour while it sounds.
 * v0.1.1: the grey darkened to the stock tab's look on the deck (white text was hard to read
 * on 0x8d939a). v0.1.7: the group colours matched by eye to the stock panel's X-PAD bar, on
 * the deck, against swatches beside the open panel (b.sr, two rounds); the purple is the
 * closest swatch made a little brighter. v1.1 (b.sr, 2026-11-06), from a screenshot of the
 * deck (xwd over SSH) instead of photos: the grey is the deck UI's card colour (the track title
 * strip, the deck panels, X-PAD PARAMETER), the blue the stock X-PAD bar's exact blue (the
 * earlier tries 0x00b4f0 and 0x0096d2 were matched by eye; 0x28a0ff was the Phase Meter's). */
#define COL_OFF 0x232323
#define COL_BLUE 0x009be1
#define COL_ORANGE 0xf07828
#define COL_LIME 0x98d02c /* FLANGER, PHASER, FILTER, TRIPLET FILTER, TRANS */
#define COL_GREEN 0x3c9820 /* ROLL, TRIPLET ROLL */
#define COL_PURPLE 0xc050ff

#define COL_TEXT_OFF 0xffffff /* name and arrow on grey */
#define COL_TEXT_ON 0x111111  /* name and arrow on a colour */
#define COL_BOX 0xf2f2f2      /* the beat value's box */
#define COL_BOX_TEXT 0x222222
#define COL_BOX_UNSURE 0xa0a0a0 /* v1.1: the box while the beat is not confirmed (TIME in ms),
                                 * as the stock panel greys its beat box when TIME is off a beat */
/* v1.2 (b.sr, 2026-12-14, docs/beatfx-tab/border variant 2 on a deck capture): the tab takes the deck title bar's edge,
 * a 1 px line EDGE_LIFT levels over its background (the bar: (50,50,50) over (35,35,35)) on the left, top and bottom;
 * the value's box looks pressed in, lit from above. Inside the box: its top 2 rows and left 2 columns shaded to
 * BOX_TOPn / BOX_LEFTn out of COL_BOX's 242 (a grey box in proportion), its bottom row BOX_BOTTOM_LIFT and its right
 * column BOX_RIGHT_LIFT levels lighter. Outside: the tab's row above the box LIP_ABOVE / 35 of the background, the row
 * below it LIP_BELOW_LIFT levels lighter. */
#define EDGE_LIFT 15
#define BOX_TOP0 178
#define BOX_TOP1 218
#define BOX_LEFT0 200
#define BOX_LEFT1 228
#define BOX_SHADE_OF 242
#define BOX_BOTTOM_LIFT 13
#define BOX_RIGHT_LIFT 8
#define LIP_ABOVE 22
#define LIP_OF 35
#define LIP_BELOW_LIFT 23

/* While the effect is off, a line in its group's colour under the name (v0.1.2, b.sr's
 * pick from the mockup: 3 px), UNDERLINE_GAP pixels below the letters. */
#define UNDERLINE_H 3
#define UNDERLINE_GAP 3

/* v1.1: the channel row under the name (b.sr's picks from the mockups and the deck,
 * 2026-11-06): four slots in the order of the CH SELECT buttons (3 1 2 4), the first one on
 * the name's left edge. DOT_SLOT0_CX is the first slot's centre, DOT_PITCH the step. The
 * selected channel shows its digit, the others a DOT_DIM_PX dot in COL_DOT_DIM (effect off)
 * or the group colour at 70% (effect on). MST and MIC show the word over all four, CF.A an A
 * over the left pair, CF.B a B over the right pair. With the row on, the name moves up. */
#define NAME_RAISE 9
#define DOT_ROW_CY 38 /* the row's centre, from the label's top; with NAME_RAISE, the name and
                       * the row sit in the label's middle (9 px of ground above and below,
                       * measured on a screenshot of the deck, 2026-11-06; was 4 and 43) */
#define NAME_X 10 /* the name's inset, as the arrow's room on the right (b.sr, 1.0.98; was 6) */
#define DOT_SLOT0_CX (NAME_X + 4)
#define DOT_PITCH 13
#define DOT_DIM_PX 4
#define DOT_TEXT_PX 12 /* the digits, MST, MIC, A and B */
#define COL_DOT_DIM 0x868b91

/* What the mod assumes about the panel when the deck starts (PT_UNKNOWN keeps the label
 * hidden until a tap on the tab or the handle tells). */
#define PANEL_BOOT_STATE PT_UNKNOWN

#endif
