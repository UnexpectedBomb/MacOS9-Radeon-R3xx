#!/usr/bin/env python3
"""
patch-pef-initterm.py <file.pef> <initSymbol> <termSymbol>

Retro68's MakePEF writes no init or term routine (initSection = termSection = -1). This points a fragment's init and
term routines at two already-EXPORTED functions, by rewriting the loader info header's initSection/initOffset and
termSection/termOffset to each export's (section, offset), exactly as patch-pef-main.py does
for main. An exported function's value is its transition vector, which is what the loader header names.

Writes a temp file and renames it, so a failed write can never leave a truncated PEF behind.
PEF layout authority: PEFBinaryFormat.h. All fields big-endian.
"""
import os
import struct
import sys

MAGIC = b"Joy!peff"


def exports(blob, ldr):
    (_ms, _mo, _is, _io, _ts, _to, _il, _isym, _rs, _ro, strs_off, hash_off, hash_pow, exp_count) = \
        struct.unpack_from(">iIiIiIIIIIIIII", blob, ldr)
    strs_base = ldr + strs_off
    keys_base = ldr + hash_off + (1 << hash_pow) * 4
    syms_base = keys_base + exp_count * 4
    out = {}
    for n in range(exp_count):
        keylen = struct.unpack_from(">I", blob, keys_base + n * 4)[0] >> 16
        class_and_name, value, sec_idx = struct.unpack_from(">IIh", blob, syms_base + n * 10)
        noff = class_and_name & 0x00FFFFFF
        name = blob[strs_base + noff: strs_base + noff + keylen].decode("mac_roman", "replace")
        out[name] = (sec_idx, value)
    return out


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: patch-pef-initterm.py <file.pef> <initSymbol> <termSymbol>")
    path, init_sym, term_sym = sys.argv[1:4]
    blob = bytearray(open(path, "rb").read())
    base = blob.find(MAGIC)
    if base < 0:
        sys.exit("patch-pef-initterm: no PEF 'Joy!peff' magic found")
    sec_count = struct.unpack_from(">H", blob, base + 32)[0]
    loader_off = None
    for n in range(sec_count):
        (_no, _da, _tl, _ul, _clen, coff, kind, _s, _a, _r) = struct.unpack_from(">iIIIIIBBBB", blob, base + 40 + n * 28)
        if kind == 4:
            loader_off = coff
    if loader_off is None:
        sys.exit("patch-pef-initterm: no loader section")
    ldr = base + loader_off
    ex = exports(blob, ldr)
    for sym in (init_sym, term_sym):
        if sym not in ex:
            sys.exit("patch-pef-initterm: exported symbol '%s' not found" % sym)
    struct.pack_into(">iI", blob, ldr + 8, *ex[init_sym])     # initSection, initOffset
    struct.pack_into(">iI", blob, ldr + 16, *ex[term_sym])    # termSection, termOffset
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(blob)
    os.replace(tmp, path)
    print("patch-pef-initterm: init -> %s (sec %d, off 0x%x), term -> %s (sec %d, off 0x%x)"
          % (init_sym, ex[init_sym][0], ex[init_sym][1], term_sym, ex[term_sym][0], ex[term_sym][1]))


main()
