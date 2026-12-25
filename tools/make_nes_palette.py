#!/usr/bin/env python3
"""Writes cores/nes/src/palette.h: the NES's colors, worked out from its video
signal. The console has no red, green and blue; for each color it sends a wave
that switches between two voltages, 12 steps to a turn of the color wheel, and
the TV makes the color from the wave's average, height and position.

The voltages were measured by the NESdev community, as were which steps a tint
bit lowers and that brighter colors come out turned a little:
https://www.nesdev.org/wiki/NTSC_video and .../PAL_video"""
import math, os

# Millivolts for the four brightness rows: the wave's low and high side, then
# the same while a tint bit lowers them.
LOW, HIGH = (228, 312, 552, 880), (616, 840, 1100, 1100)
LOW_TINTED, HIGH_TINTED = (192, 256, 448, 712), (500, 676, 896, 896)
BLACK, WHITE = 312, 1100
TINT_STEPS = (0, 4, 8)      # where the red, green and blue bits' six lowered steps start
TURN = -5                   # degrees for each brighter row (2C02G). A PAL TV evens this out.
PAL_TURN = -15              # degrees: the PAL color reference is at hue 7, meaning 135 degrees
# how far a color beyond a screen's range is made paler (1: until it fits)
# before it is cut off
PALER = 0.3

def wave(color, tint):
    """The 12 voltages of one turn of the wave the console sends for a color."""
    row, hue = color >> 4, color & 15
    if hue >= 14:
        return [float(BLACK)] * 12
    steps = []
    for step in range(12):
        high = hue == 0 or (hue < 13 and (hue + step) % 12 < 6)
        lowered = any(tint >> bit & 1 and (start + step) % 12 < 6
                      for bit, start in enumerate(TINT_STEPS))
        volts = (HIGH_TINTED if high else LOW_TINTED) if lowered else (HIGH if high else LOW)
        steps.append(float(volts[row]))
    return steps

def rgb(color, tint, pal):
    """What a television makes of that wave: red, green and blue, 0 to 255."""
    w = wave(color, tint)
    average = sum(w) / 12
    # U and V, measured against hue 8, which is in step with the reference
    # burst: 180 degrees on the color wheel.
    u = v = 0.0
    for step in range(12):
        angle = 2 * math.pi * (step + 5.5) / 12
        u -= (w[step] - average) * math.cos(angle) / 6
        v += (w[step] - average) * math.sin(angle) / 6
    turn = math.radians(PAL_TURN if pal else TURN * (color >> 4))
    u, v = u * math.cos(turn) - v * math.sin(turn), u * math.sin(turn) + v * math.cos(turn)
    y, u, v = ((x / (WHITE - BLACK)) for x in (average - BLACK, u, v))
    y = max(0.0, min(1.0, y))
    offsets = (1.140 * v, -0.395 * u - 0.581 * v, 2.032 * u)
    fits = 1.0
    for d in offsets:
        if y + d > 1: fits = min(fits, (1 - y) / d)
        if y + d < 0: fits = min(fits, -y / d)
    strength = 1 - PALER * (1 - fits)
    return [round(255 * max(0.0, min(1.0, y + strength * d))) for d in offsets]

lines = []
for pal in (0, 1):
    words = ['0xff%02x%02x%02xu' % tuple(reversed(rgb(i & 63, i >> 6, pal))) for i in range(512)]
    rows = ('    ' + ', '.join(words[i:i + 8]) + ',' for i in range(0, 512, 8))
    lines.append('  {\n' + '\n'.join(rows) + '\n  },')
path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                    '..', 'cores', 'nes', 'src', 'palette.h')
with open(path, 'w') as f:
    f.write('/* Written by tools/make_nes_palette.py; change it there. The NES\'s colors as\n'
            '   0xAABBGGRR, [European console][tint bits << 6 | color]. */\n'
            'static const u32 nes_palette[2][512] = {\n' + '\n'.join(lines) + '\n};\n')
