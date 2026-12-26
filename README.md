# Beat FX Tab

> b.sr's mods for the XDJ-AZ live in this repository: **Beat FX Tab** (this page), **[Nudge Indicator](nudge-indicator/)**, a sign for beatmatching by hand, and **[Phrase Pilot](phrase-pilot/)**: TRACK SEARCH jumps by phrase, on the bar, and hot cues wait for the phrase.

**Reclaim your screen. Keep your Beat FX in sight.**

An [AZ-MODS](https://github.com/Kyle-Hosman/xdj-az-mods) community mod for the XDJ-AZ.

If you want your screen space back for beat and phrase matching, and outstanding situational
awareness of your Beat FX, this is your mod.

![The WAVEFORM 2 DECK screen with REVERB on: the collapsed tab lit in orange, LENGTH 50%, MST in the channel row](shots/1-on.png)

The BEAT FX panel takes a big part of the waveform screen while it is open. Collapsed, its tab
shows only an arrow. Beat FX Tab turns that collapsed tab into a live display:

![Left: the stock BEAT FX panel open. Right: the panel closed and the effect on the tab](shots/3-before-after.png)

- the selected effect, as on the knob: DELAY, ECHO, PING PONG, SPIRAL, REVERB, ...
- its beat value in a white box: 1/16 to 64 beats, LENGTH % for REVERB
- where the effect goes, in a row under the name (since 1.1)
- **X-PAD** in the box while your finger plays the effect on the X-PAD
- **off:** grey, with the name underlined in the effect group's color
- **on:** the whole tab in that color

| Off | Played on the X-PAD |
|---|---|
| ![ECHO off: a grey tab, the name underlined in blue, beat 3/4, CH 1 in the channel row](shots/2-off.png) | ![ECHO played on the X-PAD: X-PAD in the box](docs/images/xpad.png) |

The pictures are photos of the deck's screen, straightened; their colors are close, not exact.

| Color | Effects |
|---|---|
| blue | DELAY, ECHO, PING PONG, SPIRAL, HELIX |
| orange | REVERB |
| lime | FLANGER, PHASER, FILTER, TRIPLET FILTER, TRANS |
| green | ROLL, TRIPLET ROLL |
| purple | MOBIUS |

### Where the effect goes (1.1)

The row under the name follows the **CH SELECT** buttons. Its four places are the channels in
the order of the mixer's faders, **3 1 2 4**:

| CH SELECT | The row |
|---|---|
| 1, 2, 3 or 4 | the channel's number in its place, small dots in the other three |
| MST | **MST** |
| MIC | **MIC** |
| CF.A | **A** in place of the left two dots |
| CF.B | **B** in place of the right two dots |

**Mod Menu > Beat FX channel row** turns the row off; the name then sits in the middle of the
tab.

To open the stock panel, tap the tab as always (its white box or arrow). The label steps aside
while the panel is open and comes back when you close it.

## Where it shows

| View | |
|---|---|
| WAVEFORM 2 DECK | yes |
| 2/4 DECK (2 waveforms with 4 decks below) | yes |
| 4 DECK | yes, since 1.2: the label sits 38 px lower, where the stock tab is there |

The BEAT FX panel stays open or closed when you change the layout, and the mod follows your taps
on the tab and its handle in every layout. 1.1 did not see taps on 4 DECK, so a panel opened
there came back under the label on 2 DECK.

The deck switches the layout when you lift your finger from **2 DECK**, **2/4 DECK** or
**4 DECK**. The stock tab shows until AZ-MODS confirms the new layout, usually within half a
second; then the label is back in its new place. After a tap on the edge of a button or between
two, or several taps in a row, the label waits up to about 4 seconds, as it cannot tell which
layout the deck took until then. A tap on the button already lit, or between 2 DECK and
2/4 DECK (the tab is in the same place), changes nothing.

## Safe by design

- **Display only.** It reads the mixer's Beat FX report (which effect, which beat, on or off,
  which CH SELECT button) and where you touch the screen. Every frame and every touch goes on to the deck unchanged.
- **No hooks**, so it does not depend on a firmware version. It writes no file and uses no network.
- On firmware 2.00 and 2.01 only, one thread of its own reads (never writes) one flag in the deck
  software's memory: whether TRACK INFO is open. On any other firmware it does not.
- It repaints at most 10 times a second, and only when what it shows changes.
- It shows a beat only when the mixer's TIME and BPM confirm it. When they do not, for example
  while you turn the TIME knob, the box turns grey and shows TIME instead, as the stock panel
  greys its beat box: in ms, as plain digits from 1000 ms up, or "--" without a TIME. A CH
  SELECT value it does not know shows four dim dots, never a wrong channel.
- A CH SELECT press makes the mixer report the new channel's BPM while TIME stays as it was
  for the old one. The label then keeps the beat it last confirmed, as long as the effect, the
  beat and TIME stay the same. Beats of 16, 32 and 64 are not kept this way and show TIME in
  grey until the mixer works TIME out again.
- The stock tab shows instead while the panel is open, after a start or Reload until you tap
  the tab or its handle once (the mod cannot see whether the panel is open before that), and
  for a knob position it does not know.
- Right after a layout tap the tab and the handle may be in either layout's place. A tap that
  would mean different things in the two counts for neither: the stock tab shows until your
  next tap on the handle. The same goes for a tap on the tab or the handle within about a
  quarter of a second of a screen change (WAVEFORM and BROWSE) or of TRACK INFO opening or
  closing, as AZ-MODS and the mod learn of those a moment late.
- A touch on TRACK INFO's **i** hides the label at once, before TRACK INFO opens (it opens when
  you lift your finger), so the label never shows over it. If TRACK INFO does not open, the
  label is back after 3 seconds (and after a very quick tap on TRACK INFO's X it may take those
  3 seconds too). A finger held on the **i** for more than 3 seconds may let the label show over
  TRACK INFO for an instant as it opens.
- Every build runs a model of the deck on the computer: random layouts, taps, long presses,
  BROWSE visits and TRACK INFO, with the timings measured on a deck (each control acts when the
  finger lifts). In about 60 hours of modelled play per build the label must never show over
  the open panel, over TRACK INFO or off the stock tab, and must come back after one tap on the
  handle. The limits it cannot cover are under Known issues.

## Tested

- XDJ-AZ firmware 2.01 with AZ-MODS 1.2.7, 1.2.8 and 1.2.9.
- Together with AZ-MODS' Phase Meter, 60 FPS Waveforms, 60 FPS UI, Stems and Drum Roll. A
  Drum Roll played on the X-PAD also sounds the selected Beat FX, so the tab lights up and shows
  **X-PAD** while you roll.
- **Not tested** with community mods that use the X-PAD or the Beat FX section. If you use one,
  try it at home before a gig, and tell us what you see in an issue or on Discord. Reports and
  pull requests are welcome.

## Known issues

**16, 32 and 64 can be mixed up after a CH SELECT press.** If you press CH SELECT between two
channels where one plays at double the other's tempo (for example 87 and 174 BPM) while a beat of
16, 32 or 64 is selected, the box can show the next one up or down until the mixer works TIME
out again (press BEAT or play a deck). 1.0.0 does the same. The other beat values are not
affected. It goes away once the mixer's codes for these three beats are measured on a deck.

**A finger held on the handle.** The deck closes the panel when you lift your finger, and the
mod only sees where a finger lands. After a tap on the handle the label waits half a second. If
your finger stays on the handle longer, the label shows over the closing panel until you lift
it. Likewise, if your finger slides off the handle before you lift it, or you press BROWSE while
it is still on the handle, and the deck keeps the panel open, the label shows over it: tap the
handle again. A tap on the very edge of the handle may close the panel without the mod counting
it (it only counts the handle as drawn): then the stock tab shows until you open and close the
panel once more.

**TRACK INFO.** TRACK INFO (the **i** at the top right of the WAVEFORM screen) opens over the
waveforms. On firmware 2.00 and 2.01 the label steps aside while it is open and comes back when
it closes, within about 50 ms, and taps on the panel are not taken as taps on the tab. The mod
reads the panel's visible flag in the deck software's memory (read-only), as AZ-MODS' Phase Meter
does. On other firmware, or if it cannot find the panel (the log says which), the label stays on
top of TRACK INFO as in 1.1.0: close TRACK INFO and everything is as before.

## Install

On the deck: **Mod Menu > Community Mods > Repositories > Add**, enter
`bisser-borisoff/beatfx-tab`, then **Browse > Beat FX Tab > Install**.

## Build

With the [AZ-MODS SDK](https://github.com/Kyle-Hosman/az-mods-sdk) checked out next to this
folder:

```sh
../az-mods-sdk/tools/azmod-pack build .   # build in the SDK container, then validate
make unit                                  # host unit tests (clang, ASan + UBSan, TSan)
make test AZ_SDK=../az-mods-sdk            # the SDK's test harness: plain, ASan + UBSan, TSan
```

Builds are reproducible: the `.so` in a release has the same SHA-256 as one you build from the
same tag with the same SDK commit (`SDK_REF` in `.github/workflows/release.yml`).

| File | |
|---|---|
| `beatfx-tab.c` | the mod: filters, visibility, paced repaints |
| `fx_decode.c` | the mixer's Beat FX report: which bytes mean what |
| `panel_track.c` | follows the stock panel (open or closed) from the taps |
| `label_draw.c` | paints the label |
| `geometry.h` | every position and color, calibrated on the deck |

## License

GPL-3.0-only. See [LICENSE](LICENSE).

Not affiliated with AlphaTheta, Pioneer DJ or rekordbox; trademarks belong to their owners.
