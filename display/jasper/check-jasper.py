"""check-jasper.py -- check the packaged ATI Jasper Display Driver before it is staged.

Usage: python3 -I check-jasper.py <ATI Jasper Display Driver.bin> <carved ATY,Jasper PEF> [<vers 1 long-string text>]
       python3 -I check-jasper.py <ATI Jasper Display Driver.bin> <patched PEF> --release 1.0

The VBL fix's build (jasper-vbl/build-extension.sh) passes its patched PEF and the fix's stamp as the third
argument: 'vers' 1's long string must then contain it (Get Info shows that string), and the cfrg spans the patched
PEF's length, as for the carved one. For a release it passes --release and the version instead: 'vers' 1 must then
say exactly that and nothing else, in both strings and in its number, and there must be no 'vers' 2.

Reads the MacBinary file and checks, failing loudly on any difference:
  - the file's name is "ATI Jasper Display Driver" (its name since 2026-12-20);
  - the Finder type is 'ndrv' (what OS 9's Driver Loader looks for in Extensions);
  - the data fork is the carved PEF byte for byte;
  - the resource fork holds exactly one 'cfrg' (0) with one member: pwpc, import library, data fork,
    offset 0, length = the PEF's length, name "ATY,Jasper";
  - 'vers' (1) and (2) say 1.0.0b226, the driver's own DriverDescription version (a release: see above);
  - nothing else is in the resource fork but the Finder icon family at -16455 (ATI MPP Manager's, from
    2026-12-20) and, in the VBL fix's builds from 2026-12-26, the description 'hfdr' -5696 (its text:
    scripts/check-desc.py); and the hasCustomIcon flag is set (the icon's bytes:
    ../../scripts/check-icon.py);
  - the PEF itself exports TheDriverDescription naming ATY,Jasper 1.0.0b226 (through ndrv_scan.py).
Read-only.
"""
import hashlib
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import ndrv_scan  # noqa: E402  (our own scanner; decodes PEF + DriverDescription)

failures = []


def check(cond, what):
    print(("ok    " if cond else "FAIL  ") + what)
    if not cond:
        failures.append(what)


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


def check_present(res, vid):
    check((b"vers", vid) in res, f"vers {vid} present")
    return (b"vers", vid) in res


def main():
    args, release = sys.argv[1:], None
    if "--release" in args:
        at = args.index("--release")
        release = args[at + 1]
        del args[at:at + 2]
    binpath, pefpath = args[0], args[1]
    want_long = args[2] if len(args) > 2 else None
    blob = open(binpath, "rb").read()
    pef = open(pefpath, "rb").read()
    name, ftype, creator, flags_hi, dfork, rfork = macbinary(blob)
    print(f"file   name {name!r}  type {ftype!r}  creator {creator!r}  data {len(dfork)}  rsrc {len(rfork)}")
    check(name == "ATI Jasper Display Driver", "file name 'ATI Jasper Display Driver'")
    check(ftype == b"ndrv", "Finder type is 'ndrv'")
    check(flags_hi & 0x04 != 0, "Finder flags have hasCustomIcon (0x0400)")
    check(dfork == pef, f"data fork = carved PEF (md5 {hashlib.md5(dfork).hexdigest()})")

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
            check(mb["usage"] == 0, "member usage = import library (as sil3512.r)")
            check(mb["where"] == 1, "member lives in the data fork")
            check(mb["offset"] == 0 and mb["length"] == len(pef), f"member spans the PEF: 0 + {len(pef)}")
            check(mb["name"] == "ATY,Jasper", "member name ATY,Jasper")
            check(mb["size"] % 4 == 0, "member size is a multiple of 4")
    ids = {1} if release is not None else {1, 2}
    if release is not None:
        m = re.fullmatch(r"(\d)\.(\d)(?:\.(\d))?", release)
        check(m is not None, f"the release {release!r} is written like 1.0")
        want_nums = (int(m[1]), int(m[2]) << 4 | int(m[3] or 0), 0x80, 0x00)
        if check_present(res, 1):
            nums, short, long_ = vers(res[(b"vers", 1)])
            print(f"vers 1 {nums} {short!r} {long_!r}")
            check(nums[:4] == want_nums, f"vers 1's number is {release}, final")
            check(short == release and long_ == release, f"vers 1's two strings say {release!r} and nothing else")
    for vid in () if release is not None else (1, 2):
        if (b"vers", vid) in res:
            nums, short, long_ = vers(res[(b"vers", vid)])
            print(f"vers {vid} {nums} {short!r} {long_!r}")
            check(nums[:4] == (0x01, 0x00, 0x60, 0xE2) and short == "1.0.0b226", f"vers {vid} = 1.0.0b226")
            if want_long is not None and vid == 1:
                check(want_long in long_, f"vers 1's long string carries {want_long!r}")
        else:
            check(False, f"vers {vid} present")
    icon = {(t.encode("mac_roman"), -16455) for t in ("ICN#", "icl4", "icl8", "ics#", "ics4", "ics8")}
    desc = {(b"hfdr", -5696)} if release is not None or want_long is not None else set()
    check(set(res) == {(b"cfrg", 0)} | {(b"vers", i) for i in ids} | icon | desc,
          f"resources: cfrg 0, vers {' and '.join(map(str, sorted(ids)))}, the six-member icon family at -16455, "
          + ("the description 'hfdr' -5696, " if desc else "") + "and nothing else")

    report = "\n".join(scan_lines(pefpath))
    check("driverType.name     'ATY,Jasper'" in report and "1.0.0b226" in report,
          "PEF's TheDriverDescription names ATY,Jasper 1.0.0b226")
    check("'.Display_DualHead'" in report and "b'vido'" in report, "driver is a video ndrv (.Display_DualHead)")

    print()
    print("ALL CHECKS PASS" if not failures else f"{len(failures)} CHECK(S) FAILED")
    sys.exit(1 if failures else 0)


def scan_lines(path):
    """Run ndrv_scan's own scan_file on one file and return its printed lines."""
    import contextlib
    import io
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        ndrv_scan.scan_file(path)
    return buf.getvalue().splitlines()


if __name__ == "__main__":
    main()
