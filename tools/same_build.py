#!/usr/bin/env python3
"""same_build.py A.bin B.bin -- are two MacBinary files the same build but for when they were built?

A file built again from the same source with the same tools differs in the build's date and time alone. For the two
engines and the DVD decoder those are:
  * the two strings the C compiler puts in for __TIME__ and __DATE__ ("23:47:23", "Dec 27 2026"): in the data fork of the
    3D engine, and in the resource fork of the 2D one, whose program is a resource; in the DVD decoder's data fork both
    stand in one sentence ("built Dec 20 2026 18:21:33");
  * in the MacBinary header the created and modified dates (bytes 91-98) and the header's CRC (bytes 124-125).
This masks exactly those, where both files have such a string at the same place, and compares the rest byte for byte.

Exit 0: the same (or identical); 1: they differ in something else; 2: not two MacBinary files. Read-only.
"""
import re
import struct
import sys

STAMPS = re.compile(rb"(?<=built )[A-Z][a-z]{2} [ 0-3][0-9] 20[0-9]{2} [0-2][0-9]:[0-5][0-9]:[0-5][0-9]"
                    rb"|[0-2][0-9]:[0-5][0-9]:[0-5][0-9]\x00|[A-Z][a-z]{2} [ 0-3][0-9] 20[0-9]{2}\x00")


def forks(path):
    raw = open(path, "rb").read()
    if len(raw) < 128 or raw[0] != 0 or not 1 <= raw[1] <= 63:
        print("not a MacBinary file:", path)
        sys.exit(2)
    data_len, rsrc_len = struct.unpack(">II", raw[83:91])
    start = 128 + (data_len + 127) // 128 * 128
    return bytearray(raw[:128]), bytearray(raw[128:128 + data_len]), bytearray(raw[start:start + rsrc_len])


def differences(a, b):
    """[(offset, length)] of the places where two equally long byte strings differ"""
    out, i = [], 0
    while i < len(a):
        if a[i] != b[i]:
            j = i
            while j < len(a) and a[j] != b[j]:
                j += 1
            out.append((i, j - i))
            i = j
        else:
            i += 1
    return out


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    a, b = forks(argv[1]), forks(argv[2])
    if a == b:
        print("identical: header and both forks")
        return 0
    for i, fork_name in ((1, "data fork"), (2, "resource fork")):
        stamps_b = {(m.start(), len(m.group())): bytes(m.group()) for m in STAMPS.finditer(bytes(b[i]))}
        for m in STAMPS.finditer(bytes(a[i])):
            other = stamps_b.get((m.start(), len(m.group())))
            if other is not None and other != m.group():
                print("a date or time at 0x%X of the %s: %s, %s"
                      % (m.start(), fork_name, m.group().rstrip(b"\0").decode(), other.rstrip(b"\0").decode()))
                for fork in (a[i], b[i]):
                    fork[m.start():m.end()] = bytes(len(m.group()))
    for header in (a[0], b[0]):
        header[91:99] = bytes(8)
        header[124:126] = bytes(2)
    same = True
    for name, x, y in zip(("header", "data fork", "resource fork"), a, b):
        if len(x) != len(y):
            print("%s: %d and %d bytes" % (name, len(x), len(y)))
            same = False
            continue
        d = differences(x, y)
        if d:
            print("%s: differs in %d place(s): %s%s" % (name, len(d), ", ".join("0x%X (%d)" % p for p in d[:8]),
                                                        ", ..." if len(d) > 8 else ""))
            same = False
    print("the same build but for its date" if same else "NOT the same build")
    return 0 if same else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
