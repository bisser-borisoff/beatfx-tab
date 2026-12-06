# Phrase Pilot

**TRACK SEARCH jumps by phrase, on the bar. Hot cues wait for the phrase.**

> One of b.sr's mods for the XDJ-AZ, with [Beat FX Tab](../) and [Nudge Indicator](../nudge-indicator/).

An [AZ-MODS](https://github.com/Kyle-Hosman/xdj-az-mods) community mod for the XDJ-AZ.

Your TRACK SEARCH buttons become **phrase buttons**. One press takes the deck to the next phrase, or back to the start
of this one, and a playing deck lands exactly on the next bar line: the mix never leaves the beat or the bar. Skip a
long breakdown, run the drop again, bring the vocal in now instead of in 32 bars. With the SEARCH buttons you can
repeat a phrase the floor loves, skip the next one, or start the next track right on the other deck's phrase change,
in phase as if you had pressed SYNC, with SYNC off. And with **SHIFT + a hot cue pad** you arm the cue: the pad
blinks, and on the master deck's next phrase change the deck starts from it, or jumps to it on the beat. A small label
on the waveform shows what a press did, or counts down to it.

It turns rekordbox's phrase analysis from something you look at into something you play with.

![TRACK SEARCH pressed on a playing deck: the label waits for the bar, with the target phrase](shots/1-jump.png)

## Try this: the phrase swap

Two tracks playing with their phrases lined up, each with its own vocal. Press SEARCH **▶▶** on one deck (skip the
next phrase) and SEARCH **◀◀** on the other (repeat this one). Both wait for the end of the phrase and jump on the
same downbeat: one track plays its phrase again while the other skips ahead, the vocals trade places in one instant,
and you get a live mashup that no pair of hands could time. Then try it with a breakdown on one side and a drop on the
other.

(The phrases must end together. A track started with **Start with the phrase** below is lined up from its first
beat.)

![The phrase swap: Repeat waits on deck 1, Skip on deck 2, both for the same downbeat](shots/2-swap.png)

## Arm a hot cue (SHIFT + pad)

It is on from the start (**SHIFT + pad arms cue** under Mod Menu > Phrase Pilot). With the pads in HOT CUE or GATE CUE:

- **SHIFT + a hot cue pad** arms that cue. The pad blinks, and the label counts down: `▶ Cue C with deck 1`.
  Either SHIFT works: the left SHIFT with a right pad is often the easier reach.
- **Paused deck:** it goes to the cue at once (it is silent, and you see on the waveform where it will start), then
  starts from it by itself on the master deck's next phrase change, in phase, as with Start with the phrase below.
  Bring the next track in on its drop, its vocal or its first beat, hands off PLAY.
- **Playing deck:** nothing moves at the press. On the master deck's phrase change the deck jumps to the cue, on the
  beat, as if you had pressed the pad right then.
- **A hot cue loop** starts its loop, as the pad does: the mod fires the cue through the deck's own pad function.
- **Master deck in a loop:** the deck goes at the end of the loop instead.
- **Press the blinking pad again** (with or without SHIFT) to disarm. A hot cue press, CUE, PLAY, the jog, a loop on
  the deck, a new track or a side switch also cancels it, like every waiting action.
- **Delete a hot cue:** hold SHIFT + pad for 3 seconds, with the SHIFT on the pad's side; the label counts down
  `Delete Cue C 2`, `1`. Then let go of the pad, SHIFT still down, and the cue is gone. A short press never deletes: the mod keeps the press from the deck until you let go, or for
  3 s. Held with the other side's SHIFT, nothing is deleted and no hot cue fires. Changed your mind? Let go of SHIFT
  first (after 1 s or more): the label says `Cancelled`, and nothing is armed or deleted. Switching the side to its
  other deck or the pads to another mode during the hold cancels it the same way.
- **SHIFT + an empty pad** still records a new hot cue, as the deck does. You can arm it right away.

The deck it waits for is the same as for Start with the phrase: the only other deck that plays, or the one with
MASTER. A playing deck with no other deck playing waits for the end of its own phrase.

### Try this: the cue swap

Two tracks playing in time, their phrases lined up. Arm the drop on one deck and the vocal on the other: on the
phrase change both jump at once, each to its own cue. One press per deck, and the two tracks change places on the
downbeat.

![An armed hot cue: deck 2 waits for deck 1's phrase change to start from cue C](shots/3-cue.png)

**Firmware 2.01 only** (firmware tag `ep147-9e9454e357389ece`). Phrase Pilot calls the deck program's own jump
and play functions, so it is tied to that exact build: on any other firmware the deck shows
`Not made for this firmware` and nothing of the mod runs. Your deck's tag is at the bottom of
**Mod Menu > Community Mods > Repositories**.

It needs the tracks' rekordbox **phrase analysis** (and a beat grid). Tracks without it get a short
`No phrase analysis` label and are not moved.

## TRACK SEARCH: jump by phrase

- **Forward (▶▶|)** goes to the start of the next phrase. Pressed in the last bar of a phrase, that phrase
  comes anyway, so it goes to the one after it.
- **Back (|◀◀)** goes to the start of the current phrase. Pressed in its first bar, it goes to the previous one.
- **Paused deck:** the jump happens at once and lands exactly on the phrase start.
- **Playing deck:** the jump waits for the next bar line, whatever QUANTIZE says, then skips a whole number of
  beats. Beat and bar stay in step with the other track. A press less than about 60 ms before a bar line goes to
  the bar after.
- **Press again while it waits:** each forward moves the target one phrase on, each back one phrase back (the
  label adds `2 phrases`, and so on). Back to "no jump" cancels it.
- **SHIFT + TRACK SEARCH** stays stock.

A waiting jump is cancelled by anything else that moves or changes the deck: a cue, a hot cue or BEAT JUMP (at the
press, before it runs), the jog, a loop, stopping, a new track, or the side switching to another deck. Nothing
happens after a cancel. No jump is made while the deck is in a loop.

## The SEARCH buttons

Setting **SEARCH buttons**: **Phrase** (the default, below), **Stock** (the deck's own scan) or **Off** (a press
does nothing, handy against an accidental scan on air). With Phrase:

| Deck | Back (◀◀) | Forward (▶▶) |
|---|---|---|
| playing | **Repeat this phrase**: at its end the deck jumps back to its start, once | **Skip the next phrase**: at the end of this one the deck jumps over the next |
| paused | cancels a waiting action | **Start with the phrase** (below) |

Repeat and Skip wait for the end of the current phrase; a press in its last beat means the next phrase end. A
second press of either SEARCH button on the same side cancels. SHIFT + SEARCH stays stock.

### Start with the phrase

Forward on a paused deck starts it by itself, so that its phrase begins exactly on the next phrase change of the
deck that plays (the only other playing deck, or the one with MASTER).

**In phase, without SYNC.** With the tempos matched, the new track starts on the phrase and on the beat, as if you
had pressed BEAT SYNC, though SYNC is off on both decks. The mod times PLAY to the millisecond: in our tests the
first beat landed typically within a millisecond or two of the other deck's phrase change.

- The paused deck starts from where it is parked, rounded to a beat; if it is parked inside a phrase, its start
  is the next phrase start.
- The mod presses PLAY a few milliseconds early, by the start latency it measures on your deck, and follows a
  tempo change while it waits.
- Moving the paused deck's jog re-times the start from the new place. The start is cancelled when the playing
  deck stops, jumps or enters a loop, or when the paused deck is moved by more than a beat at once.
- It does not touch the tempo: match the tempos first (the [Nudge Indicator](../nudge-indicator/)'s tempo sign
  turns green when they match). Once they match, the decks stay together; if not, they drift as they would anyway.

## The label

A small rounded label on the deck's big waveform, just left of the playhead, so it never covers the part of the
waveform that is still to come.

- **Waiting:** an orange frame, the button's icon, the target phrase's colour and name and the beats left. The names
  follow rekordbox's phrase moods: house and techno (high mood) read `Intro`, `Build`, `Break`, `Drop`, `Outro`; pop,
  rap and open format (mid and low mood) keep rekordbox's `Intro`, `Verse`, `Bridge`, `Chorus`, `Outro`.
- **Done:** the same without the frame, for about a second.
- **Refused:** grey words with a "no entry" sign, for about a second: `First phrase`, `Last phrase`,
  `In a loop`, `No phrase analysis`, `No track`, `Not ready`, `SEARCH is off`, `No playing deck`,
  `No master deck`, `Cancelled`, and the self-check's `Jump missed`, `Jumping is off`, `Start missed`,
  `Not available`.

It shows on the DECK views (2 DECK, 2/4 DECK, 4 DECK) with themes off, and moves out of the way of the
core's Phase Meter. The buttons work everywhere, also in BROWSE and with a theme; there is just no label.
While TRACK INFO (the **i** at the top right) is open the label steps aside, and it comes back within about
50 ms of the panel closing. If the mod cannot find the panel (the log says so), the label stays on top of it, as
in 1.1.0.

## Decks 1 to 4

TRACK SEARCH and SEARCH act on the deck the side shows (DECK 1/3 on the left, 2/4 on the right). Each deck keeps
its own waiting action and loop state. Switching a side to its other deck cancels what the old one waited for.

## Safety

A mod that moves a deck on air has to be careful. Phrase Pilot:

- **checks every jump:** it compares how far the deck moved with what it asked for. A jump that did not happen
  shows `Jump missed` (three in a row switch jumping off); a jump of the wrong size switches jumping off at once,
  with a banner. A press then only shows `Jumping is off`, and nothing moves, until you turn the `Phrase Pilot`
  setting off and on. An armed hot cue that lands off its cue only shows `Jump missed` and never switches jumping
  off;
- never acts on an unknown state: a press before it knows which deck a side shows says `Not ready` and does
  nothing (never the stock "next track" by mistake);
- never lets a short SHIFT + pad delete a hot cue: the press reaches the deck only after a 3 s hold;
- writes no file, uses no network and never writes the deck program's memory. It reads the tracks' analysis files
  on the USB and the deck program's memory read-only (also the TRACK INFO panel's visible flag), and uses one hook (on the builder of a deck's object set).
  A hot cue is deleted by the deck itself, as with the stock SHIFT + pad.

## Settings (Mod Menu > Phrase Pilot)

**Phrase Pilot** in the Mod Menu has its own switch. Pick it and every setting shows at once on the right; tap one to
change it.

- **Phrase Pilot**: the whole mod (on).
- **TRACK SEARCH jumps phrases** (on).
- **SEARCH buttons**: Phrase, Stock or Off (Phrase).
- **SHIFT + pad arms cue** (on). On, deleting a hot cue takes a 3 s SHIFT + pad hold; off, SHIFT + pad deletes it at
  once, as the deck does.
- **Jump label** (on).

The last row, **Status >**, opens the Status page (also under Community Mods > Installed > Phrase Pilot). It shows
what the mod sees, per deck: an armed cue and what it waits for, the last jump and its check,
the live position, the label layout, the measured start latencies and the track index.

## Known limits

- **2/4 DECK and 4 DECK.** With four decks loaded the deck reports four decks in both views, so the mod learns
  the view from your last tap on the view buttons at the top. Until you tap one there is no label (the buttons
  work). A tap there while TRACK INFO is open is on the panel, so it does not count.
- **No label with a theme** (Day or dark). The jumps work.
- **Phrases that start off the downbeat.** About one track in ten has a phrase start that is not on a bar's first
  beat (mostly a pickup). A playing deck always jumps whole bars, so on such a track it lands on the first bar
  line at or after the phrase start.
- **Start with the phrase** and an armed cue on a paused deck need the master deck shown on one of the sides.
- **Off-grid hot cues** (recorded with QUANTIZE off) move the phase as the stock pad does: a playing deck lands on
  the cue itself. On a paused deck against a master in a loop, a cue more than about 10 ms after its beat can end
  as `Cancelled` instead of starting (it never starts at a wrong moment). Cues recorded with QUANTIZE on are not
  affected.
- No jump on streaming tracks, tracks without phrase analysis, or tracks with more than 1400 beats in the grid:
  the label says why.

## Build and test

    make unit                                     # host unit tests (clang, ASan + UBSan)
    make unit-tsan                                # the mod tests under ThreadSanitizer
    ../../az-mods-sdk/tools/azmod-pack build .    # deck build; must print "validate OK"
    ../../az-mods-sdk/tools/azmod-pack package . --out dist

`package` does not rebuild, so build first. `make test` (the SDK harness) fails on two checks that are expected
for a hook mod bound to one firmware. The SDK is expected beside this repository (`../../az-mods-sdk`), or pass
`AZ_SDK=` and `AZ_SDK_INCLUDE=`.

## Versions

- **1.1.1**: the label steps aside while TRACK INFO is open.
- **1.1.0**: the first release.

License: GPL-3.0-only.
