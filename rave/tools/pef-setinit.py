#!/usr/bin/env python3
"""pef-setinit.py PEF INIT [TERM] -- set a PEF container's CFM init (and termination) routine to the named exports.

The job NV34's tools/pef.py setinit does (matrasoriginal/macos9-nv34-driver, MIT License): MakePEF leaves them unset,
and a RAVE engine registers itself from its init routine (QARegisterEngine). Written here from Apple's PEF format (Mac
OS Runtime Architectures, chapter 8):

  container header (40 bytes) 'Joy!' 'peff', sectionCount at +32; section headers (28 bytes each) after it:
    containerLength +16, containerOffset +20, sectionKind +24 (4 = loader);
  loader header: mainSection/mainOffset +0/+4, initSection/initOffset +8/+12, termSection/termOffset +16/+20,
    loaderStringsOffset +40, exportHashOffset +44, exportHashTablePower +48, exportedSymbolCount +52;
  exports: the hash table (2^power words), the key table (count words: name length << 16 | hash), the symbol table
    (count x 10 bytes: class << 24 | name offset, value, section index).

An export is found by SCANNING the symbol table, never through the hash table (MakePEF may write it out of order: the
bug that scripts/check-pef-exports.py describes). It must be a transition vector (class 2) in a real section. Only the init
and termination fields change (main stays as MakePEF wrote it); the result is parsed again and checked. The file is
rewritten through a temporary file and a rename (never open the original for writing).
"""
import os
import struct
import sys
import tempfile


def u16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def u32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def s32(b, o):
    return struct.unpack_from(">i", b, o)[0]


def fail(msg):
    print("pef-setinit: FAIL: " + msg)
    sys.exit(1)


def loader(data):
    if data[0:8] != b"Joy!peff":
        fail("not a PEF container")
    n = u16(data, 32)
    secs = []
    for i in range(n):
        o = 40 + 28 * i
        secs.append({"kind": data[o + 24], "off": u32(data, o + 20), "len": u32(data, o + 16)})
    ld = [s for s in secs if s["kind"] == 4]
    if len(ld) != 1:
        fail("%d loader sections" % len(ld))
    return secs, ld[0]["off"]


def exports(data, lo):
    strs, hash_off, power, count = u32(data, lo + 40), u32(data, lo + 44), u32(data, lo + 48), u32(data, lo + 52)
    key_off = lo + hash_off + 4 * (1 << power)
    sym_off = key_off + 4 * count
    out = {}
    for i in range(count):
        key = u32(data, key_off + 4 * i)
        cn = u32(data, sym_off + 10 * i)
        value = u32(data, sym_off + 10 * i + 4)
        sec = struct.unpack_from(">h", data, sym_off + 10 * i + 8)[0]
        name = bytes(data[lo + strs + (cn & 0xFFFFFF):lo + strs + (cn & 0xFFFFFF) + (key >> 16)]).decode("latin-1")
        out[name] = {"cls": (cn >> 24) & 0x0F, "value": value, "sec": sec}
    return out


def tvector(exps, secs, name):
    e = exps.get(name)
    if e is None:
        fail("%s: no such export (exports: %s)" % (name, ", ".join(sorted(exps))))
    if e["cls"] != 2:
        fail("%s: class %d, not a transition vector (2)" % (name, e["cls"]))
    if not 0 <= e["sec"] < len(secs):
        fail("%s: section %d does not exist" % (name, e["sec"]))
    return e["sec"], e["value"]


def main():
    if len(sys.argv) not in (3, 4):
        print(__doc__)
        sys.exit(2)
    path, init = sys.argv[1], sys.argv[2]
    term = sys.argv[3] if len(sys.argv) == 4 else None
    with open(path, "rb") as f:
        data = bytearray(f.read())
    secs, lo = loader(data)
    exps = exports(data, lo)
    isec, ioff = tvector(exps, secs, init)
    tsec, toff = tvector(exps, secs, term) if term else (-1, 0)
    struct.pack_into(">iIiI", data, lo + 8, isec, ioff, tsec, toff)
    # parse the result again: the fields read back, the exports unchanged
    secs2, lo2 = loader(data)
    if lo2 != lo or exports(data, lo2) != exps:
        fail("the rewritten container does not parse to the same exports")
    if (s32(data, lo + 8), u32(data, lo + 12), s32(data, lo + 16), u32(data, lo + 20)) != (isec, ioff, tsec, toff):
        fail("the loader header did not take the values")
    d = os.path.dirname(os.path.abspath(path))
    mode = os.stat(path).st_mode & 0o7777
    fd, tmp = tempfile.mkstemp(prefix=".pef-setinit-", dir=d)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        os.chmod(tmp, mode)                     # mkstemp makes 0600; keep the original's mode
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise
    print("pef-setinit: %s: init %s (section %d +0x%X)%s" % (os.path.basename(path), init, isec, ioff,
          (", term %s (section %d +0x%X)" % (term, tsec, toff)) if term else ""))


if __name__ == "__main__":
    main()
