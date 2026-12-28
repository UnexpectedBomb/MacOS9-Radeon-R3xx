"""check-snowy.py -- check the packaged ATI Snowy Display Driver before it is staged.

Usage: python3 -I check-snowy.py <the .bin> <the PEF it was built around> <number, e.g. 1.0d1>

For both packages: ../snowy/build-snowy.sh's around Apple's PEF as carved (1.0d1), and snowy-vbl/build-extension.sh's around
the patched one (1.0d2 on). The model is ../jasper/check-jasper.py (the AlBook's Jasper package). Reads the MacBinary file and
checks, failing loudly on any difference:
  - the file's name is "ATI Snowy Display Driver", named as the AlBook's "ATI Jasper Display Driver";
  - the Finder type is 'ndrv' (what OS 9's Driver Loader looks for in Extensions), and hasCustomIcon is set;
  - the data fork is that PEF byte for byte;
  - the resource fork holds exactly one 'cfrg' (0) with one member: pwpc, import library, data fork,
    offset 0, length = the PEF's length, name "ATY,Snowy";
  - 'vers' (1) says the number and nothing else, in its numeric bytes and both strings, and there is no 'vers' 2
    (scripts/check-vers.py checks it again from the windows' side);
  - nothing else is in the resource fork but the Finder icon family at -16455 and, since 2026-12-26, the description
    ('hfdr' -5696; scripts/check-desc.py reads it);
  - the PEF itself exports TheDriverDescription naming ATY,Snowy 1.0.0b188, a '.Display_DualHead' video ndrv
    (through ndrv_scan.py).
Read-only.
"""
import contextlib
import hashlib
import io
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import ndrv_scan  # noqa: E402  (our own scanner; decodes PEF + DriverDescription)

NAME = "ATI Snowy Display Driver"
MEMBER = "ATY,Snowy"
DRIVER_VERSION = "1.0.0b188"
STAGES = {"d": 0x20, "a": 0x40, "b": 0x60, "f": 0x80}

failures = []


def check(cond, what):
    print(("ok    " if cond else "FAIL  ") + what)
    if not cond:
        failures.append(what)
    return cond


def macbinary(blob):
    check(len(blob) >= 128 and blob[0] == 0 and blob[74] == 0, "MacBinary header shape")
    nlen = blob[1]
    name = blob[2:2 + nlen].decode("mac_roman")
    ftype, creator = blob[65:69], blob[69:73]
    dlen, rlen = struct.unpack(">II", blob[83:91])
    dstart = 128
    rstart = dstart + ((dlen + 127) // 128) * 128
    return name, ftype, creator, blob[73], blob[dstart:dstart + dlen], blob[rstart:rstart + rlen]


def resources(fork):
    doff, moff, dlen, mlen = struct.unpack(">IIII", fork[:16])
    m = fork[moff:moff + mlen]
    tl_off, nl_off = struct.unpack(">HH", m[24:28])
    tl = m[tl_off:]
    ntypes = struct.unpack(">h", tl[:2])[0] + 1
    out = {}
    for i in range(ntypes):
        rtype, cnt, roff = struct.unpack(">4shH", tl[2 + 8 * i:10 + 8 * i])
        for j in range(cnt + 1):
            rid, noff, attr_off, _h = struct.unpack(">hHII", tl[roff + 12 * j:roff + 12 * j + 12])
            dpos = doff + (attr_off & 0xFFFFFF)
            size = struct.unpack(">I", fork[dpos:dpos + 4])[0]
            out[(rtype, rid)] = fork[dpos + 4:dpos + 4 + size]
    return out


def cfrg_members(data):
    version, count = struct.unpack(">I", data[8:12])[0], struct.unpack(">I", data[28:32])[0]
    members, pos = [], 32
    for _ in range(count):
        (arch, _ra, _rb, upd, cur, olddef, stack, subdir, usage, where, off, length,
         _w1, _w2, _ext, msize) = struct.unpack(">4sHBBIIIHBBIIIHHH", data[pos:pos + 42])
        nlen = data[pos + 42]
        name = data[pos + 43:pos + 43 + nlen].decode("mac_roman")
        members.append(dict(arch=arch, update=upd, cur=cur, olddef=olddef, usage=usage, where=where,
                            offset=off, length=length, name=name, size=msize))
        pos += msize
    return version, members


def vers(data):
    major, minor, stage, rev, region = struct.unpack(">BBBBh", data[:6])
    s = data[6:]
    short = s[1:1 + s[0]].decode("mac_roman")
    s = s[1 + s[0]:]
    long_ = s[1:1 + s[0]].decode("mac_roman")
    return (major, minor, stage, rev, region), short, long_


def want_numbers(number):
    """'1.0d1' -> (0x01, 0x00, 0x20, 0x01); '1.0' -> (0x01, 0x00, 0x80, 0x00); '1.2.3b4' -> (0x01, 0x23, 0x60, 0x04)."""
    m = re.fullmatch(r"(\d+)\.(\d)(?:\.(\d))?(?:([dabf])(\d+))?", number)
    if not check(m is not None, f"the number {number!r} is written like 1.0d1 or 1.0"):
        return None
    stage = STAGES[m[4]] if m[4] else 0x80
    return (int(m[1]), int(m[2]) << 4 | int(m[3] or 0), stage, int(m[5] or 0))


def scan_lines(path):
    """Run ndrv_scan's own scan_file on one file and return its printed lines."""
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        ndrv_scan.scan_file(path)
    return buf.getvalue().splitlines()


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        sys.exit(2)
    binpath, pefpath, number = sys.argv[1:]
    blob = open(binpath, "rb").read()
    pef = open(pefpath, "rb").read()
    name, ftype, creator, flags_hi, dfork, rfork = macbinary(blob)
    print(f"file   name {name!r}  type {ftype!r}  creator {creator!r}  data {len(dfork)}  rsrc {len(rfork)}")
    check(name == NAME, f"file name {NAME!r}")
    check(ftype == b"ndrv", "Finder type is 'ndrv'")
    check(flags_hi & 0x04 != 0, "Finder flags have hasCustomIcon (0x0400)")
    check(dfork == pef, f"data fork = the PEF (md5 {hashlib.md5(dfork).hexdigest()})")

    res = resources(rfork)
    print("rsrc   " + ", ".join(f"{t.decode('mac_roman')} {i} ({len(d)} bytes)" for (t, i), d in sorted(res.items())))
    cfrgs = [k for k in res if k[0] == b"cfrg"]
    check(cfrgs == [(b"cfrg", 0)], "exactly one cfrg, ID 0")
    if (b"cfrg", 0) in res:
        version, members = cfrg_members(res[(b"cfrg", 0)])
        check(version == 1 and len(members) == 1, f"cfrg version {version}, {len(members)} member(s)")
        if members:
            mb = members[0]
            print(f"cfrg   {mb}")
            check(mb["arch"] == b"pwpc", "member architecture pwpc")
            check(mb["update"] == 0, "member is a complete fragment")
            check(mb["usage"] == 0, "member usage = import library (as jasper.r)")
            check(mb["where"] == 1, "member lives in the data fork")
            check(mb["offset"] == 0 and mb["length"] == len(pef), f"member spans the PEF: 0 + {len(pef)}")
            check(mb["name"] == MEMBER, f"member name {MEMBER}")
            check(mb["size"] % 4 == 0, "member size is a multiple of 4")

    nums = want_numbers(number)
    if check((b"vers", 1) in res, "vers 1 present") and nums is not None:
        got, short, long_ = vers(res[(b"vers", 1)])
        print(f"vers 1 {got} {short!r} {long_!r}")
        check(got[:4] == nums, f"vers 1's numeric bytes say {number}")
        check(short == number and long_ == number, f"vers 1's two strings say {number!r} and nothing else")
    check((b"vers", 2) not in res, "no vers 2")
    icon = {(t.encode("mac_roman"), -16455) for t in ("ICN#", "icl4", "icl8", "ics#", "ics4", "ics8")}
    desc = {(b"hfdr", -5696)} & set(res)
    check(set(res) == {(b"cfrg", 0), (b"vers", 1)} | icon | desc,
          "resources: cfrg 0, vers 1, the six-member icon family at -16455, "
          + ("the description (hfdr -5696), " if desc else "") + "and nothing else")

    report = "\n".join(scan_lines(pefpath))
    check(f"driverType.name     '{MEMBER}'" in report and DRIVER_VERSION in report,
          f"PEF's TheDriverDescription names {MEMBER} {DRIVER_VERSION}")
    check("'.Display_DualHead'" in report and "b'vido'" in report, "driver is a video ndrv (.Display_DualHead)")

    print()
    print("ALL CHECKS PASS" if not failures else f"{len(failures)} CHECK(S) FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
