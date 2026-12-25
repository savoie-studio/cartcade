#!/usr/bin/env python3
"""Writes cores/nes/src/vrc7_tables.h: the two tables in the VRC7's sound chip.
It multiplies by adding logarithms: a quarter of a sine wave as attenuation,
256 units to a halving, and the way back from attenuation to a level. Both
follow from their formulas, which were found on photographs of related chips:
https://www.smspower.org/Development/YM2413ReverseEngineeringNotes2015-04-09"""
import math, os

quarter = [round(-256 * math.log2(math.sin((i + 0.5) * math.pi / 512))) for i in range(256)]
level = [round(1024 * 2 ** ((255 - i) / 256)) for i in range(256)]

def table(name, values, note):
    """A table as C, under a comment."""
    rows = '\n'.join('    ' + ', '.join('%4d' % v for v in values[i:i + 12]) + ','
                     for i in range(0, 256, 12))
    return f'/* {note} */\nstatic const u16 {name}[256] = {{\n{rows}\n}};\n'

path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                    '..', 'cores', 'nes', 'src', 'vrc7_tables.h')
with open(path, 'w') as f:
    f.write('/* Written by tools/make_vrc7_tables.py; change them there. */\n'
            + table('fm_sine', quarter, 'A quarter wave as attenuation, from its zero to its top.')
            + table('fm_level', level,
                    'What is left after 0 to 255 units of attenuation, of 2048.'))
