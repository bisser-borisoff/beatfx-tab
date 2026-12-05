# SPDX-License-Identifier: GPL-3.0-only
"""Draw icon.png (256x256, what azmod-pack validate demands), in the look of the Beat FX Tab icon: the dark
screen colour, a grey waveform above and below, and the mod's own label across the middle as the deck draws
it while an armed hot cue waits for the phrase change: the orange frame, the pad's colour, the PLAY sign, the
cue and the beats left (1.1.0, Phrase Pilot; 1.0.x showed a TRACK SEARCH jump to a Drop).

    /usr/bin/python3 tools/make-icon.py icon.png      (Pillow is needed)
"""
import math
import sys

from PIL import Image, ImageDraw, ImageFont

SIZE = 256
BG = (22, 24, 27)          # the Beat FX Tab icon's background
WAVE = (52, 58, 66)        # and its waveform
FILL = (35, 35, 35)        # LB_FILL
ORANGE = (255, 115, 35)    # LB_ORANGE
WHITE = (255, 255, 255)
CHIP = (240, 60, 150)      # the pad's colour (an example: the label takes the pad's LED colour)
FONT = '/System/Library/Fonts/HelveticaNeue.ttc'

S = 4  # drawn 4x larger, then scaled down: smooth edges like the other icons
img = Image.new('RGB', (SIZE * S, SIZE * S), BG)
d = ImageDraw.Draw(img)


def bars(cy, half, seed):
    """A waveform of 3 px bars every 5 px, heights from a fixed sum of sines (the same picture every run)."""
    for i, x in enumerate(range(4, SIZE - 4, 5)):
        a = 0.55 + 0.25 * math.sin(i * 0.9 + seed) + 0.2 * math.sin(i * 0.37 + 2 * seed)
        h = max(3, int(half * a))
        d.rectangle([x * S, (cy - h) * S, (x + 3) * S - 1, (cy + h) * S - 1], fill=WAVE)


bars(44, 26, 0.3)
bars(212, 26, 1.7)

# the label: a pill across the middle (rows 84..172, like the Beat FX Tab band), framed while it waits
x0, y0, x1, y1 = 6, 84, 250, 172
d.rounded_rectangle([x0 * S, y0 * S, x1 * S, y1 * S], radius=14 * S, fill=FILL, outline=ORANGE, width=6 * S)
cy = (y0 + y1) // 2
d.rectangle([22 * S, (cy - 24) * S, 31 * S, (cy + 24) * S], fill=CHIP)  # the pad's colour
h, w, x = 38, 28, 42  # the PLAY sign
d.polygon([(x * S, (cy - h // 2) * S), ((x + w) * S, cy * S), (x * S, (cy + h // 2) * S)], fill=WHITE)
f = ImageFont.truetype(FONT, 40 * S, index=1)
d.text((84 * S, cy * S), 'Cue C', font=f, fill=WHITE, anchor='lm')
d.text((236 * S, cy * S), '4', font=f, fill=ORANGE, anchor='rm')

img.resize((SIZE, SIZE), Image.LANCZOS).save(sys.argv[1] if len(sys.argv) > 1 else 'icon.png')
