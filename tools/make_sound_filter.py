#!/usr/bin/env python3
"""Writes cores/common/sound_filter.h: the low-pass filter that turns a
core's sound, averaged over 8 steps to a sample, into samples (emu_sound.h, and
the NES core's own). A sinc cut off at half the sample rate under a Kaiser
window: at 44,100 samples a second, level to 17 kHz, and 60 dB down where
tones would fold back below 18 kHz. The filter is symmetric, so
only its first half is kept; its whole adds up to 1."""
import math, os
STEPS, TAPS, BETA = 8, 160, 5.65

def bessel(x):
    """The function a Kaiser window is made with."""
    total = term = 1.0
    k = 1
    while term > 1e-12 * total:
        term *= (x / 2 / k) ** 2
        total += term
        k += 1
    return total

half = []
for i in range(TAPS // 2):
    x = i - (TAPS - 1) / 2
    ideal = math.sin(math.pi * x / STEPS) / (math.pi * x)
    half.append(ideal * bessel(BETA * math.sqrt(1 - (2 * x / (TAPS - 1)) ** 2)))
total = 2 * sum(half)
lines = [', '.join('%.9ef' % (c / total) for c in half[i:i + 5]) for i in range(0, len(half), 5)]
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../cores/common/sound_filter.h')
with open(path, 'w') as f:
    f.write('/* Written by tools/make_sound_filter.py. Don\'t edit. */\n'
            '#define SOUND_STEPS %d\n#define SOUND_TAPS %d\n' % (STEPS, TAPS) +
            'static const float sound_filter[SOUND_TAPS / 2] = {\n    '
             + ',\n    '.join(lines) + '\n};\n')
