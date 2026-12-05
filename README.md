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
| 2 waveforms with 4 decks below | yes |
| 4 DECK | not yet: the stock tab shows |

## Safe by design

- **Display only.** It reads the mixer's Beat FX report (which effect, which beat, on or off,
  which CH SELECT button) and where you touch the screen. Every frame and every touch goes on to the deck unchanged.
- **No hooks**, so it does not depend on a firmware version. No files, no network, no threads of
  its own.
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

## Tested

- XDJ-AZ firmware 2.01 with AZ-MODS 1.2.7 and 1.2.8.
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

**The label stays on top of TRACK INFO.** TRACK INFO (the **i** at the top right of the
WAVEFORM screen) opens over the waveforms, and the label keeps showing on top of it. Close
TRACK INFO and everything is as before.

Why: a mod learns which screen is showing from AZ-MODS, and AZ-MODS reports the deck screen
while TRACK INFO is open. Knowing that the panel is up takes reading the deck software's own
screen objects, which is how AZ-MODS' Phase Meter steps aside. Beat FX Tab only uses the
services AZ-MODS offers and never reads the deck software's memory, so it stays this way until
AZ-MODS reports TRACK INFO itself. Guessing it from where you tap was left out on purpose: the
same button opens and closes it, and a guess that falls out of step would hide the label on the
waveforms instead.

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
