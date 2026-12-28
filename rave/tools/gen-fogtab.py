#!/usr/bin/env python3
"""gen-fogtab.py -- write rv_fogtab.h, R200_3D's exponential fog table, for R3xx RAVE's fog (P1d).

ATI's R200_3D fills a 2048-entry float table at engine registration (func_4DA50, before QARegisterEngine):
E[i] = (float)exp(-x_i), x_0 = 0, x_{i+1} = x_i + 0.00390625 in float (MathLib's exp; the step at code+0x71738).
Every x_i is exactly i/256 (11 + 8 bits fit a float's 24), so E[i] = (float)exp(-i/256)
(as read in R200_3D's code). The engine is built without libm (-nostdlib), so the table is a
constant: each float as its IEEE bits, so the compiler cannot round it differently. hosttest/main.c recomputes every
entry with the host's libm and compares the bits.

The file is written to a temporary name beside it and renamed (never open the original for writing).
Usage: gen-fogtab.py [OUT]   (default: ../rv_fogtab.h next to this script's directory)
"""
import math
import os
import struct
import sys
import tempfile


def f32(x):
    return struct.unpack('>f', struct.pack('>f', x))[0]


def bits(x):
    return struct.unpack('>I', struct.pack('>f', x))[0]


def table():
    out, x = [], 0.0
    for i in range(2048):
        assert x == i / 256.0, (i, x)          # the float accumulation is exact
        out.append(bits(f32(math.exp(-x))))
        x = f32(x + 0.00390625)
    return out


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    dst = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, '..', 'rv_fogtab.h')
    t = table()
    assert t[0] == 0x3F800000                   # E[0] = 1.0
    lines = [
        '/* rv_fogtab.h -- written by tools/gen-fogtab.py; do not edit. R200_3D\'s exponential fog table (P1d): entry i',
        ' * is the IEEE bits of (float)exp(-i/256), i = 0..2047, as ATI fills it at registration (r200_fog.md, section 4).',
        ' * hosttest/main.c checks every entry against the host\'s libm. */',
        '#ifndef RV_FOGTAB_H',
        '#define RV_FOGTAB_H',
        'static const UInt32 kRvFogExp[2048] = {',
    ]
    for i in range(0, 2048, 8):
        lines.append('    ' + ', '.join('0x%08XUL' % v for v in t[i:i + 8]) + ',')
    lines[-1] = lines[-1].rstrip(',')
    lines += ['};', '#endif', '']
    text = '\n'.join(lines)
    d = os.path.dirname(os.path.abspath(dst))
    fd, tmp = tempfile.mkstemp(prefix='.rv_fogtab.', dir=d)
    try:
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            f.write(text)
        os.replace(tmp, dst)
    except BaseException:
        os.unlink(tmp)
        raise
    print('gen-fogtab: wrote %s (2048 entries; E[255] = %.6f, E[2047] = %.6g)' %
          (dst, struct.unpack('>f', struct.pack('>I', t[255]))[0], struct.unpack('>f', struct.pack('>I', t[2047]))[0]))


if __name__ == '__main__':
    main()
