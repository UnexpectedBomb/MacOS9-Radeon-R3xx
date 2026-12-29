"""check-apollo.py -- check the packaged ATI Apollo Display Driver before it is staged.

Usage: python3 -I check-apollo.py <ATI Apollo Display Driver.bin> <patched PEF> <icon .r>

From the Piton fix's check-piton.py. Reads the MacBinary file and checks, failing loudly on any difference:
  - the file's name is "ATI Apollo Display Driver" and its Finder type 'ndrv' (what OS 9's display expert looks for);
  - the data fork is the patched PEF byte for byte;
  - the resource fork holds exactly one 'cfrg' (0) with one member: pwpc, import library, data fork, offset 0, length =
    the PEF's length, name "ATY,Apollo";
  - nothing else is in the resource fork but 'vers' (1), whose text is scripts/check-vers.py's to check, the description 'hfdr'
    (-5696), scripts/check-desc.py's to check, and the icon family at -16455; the hasCustomIcon flag is set (the icon's bytes:
    ../../scripts/check-icon.py);
  - the PEF itself exports TheDriverDescription naming ATY,Apollo 1.0.1f90, a video driver that is opened when it is loaded.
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

NAME = "ATI Apollo Display Driver"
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
            out[(rtype.decode("mac_roman"), rid)] = fork[dpos + 4:dpos + 4 + size]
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


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    binpath, pefpath, iconpath = sys.argv[1:4]
    blob = open(binpath, "rb").read()
    pef = open(pefpath, "rb").read()
    name, ftype, creator, flags_hi, dfork, rfork = macbinary(blob)
    print(f"file   name {name!r}  type {ftype!r}  creator {creator!r}  data {len(dfork)}  rsrc {len(rfork)}")
    check(name == NAME and len(name) <= 31, f"file name {NAME!r}")
    check(ftype == b"ndrv", "Finder type is 'ndrv'")
    check(flags_hi & 0x04 != 0, "Finder flags have hasCustomIcon (0x0400)")
    check(dfork == pef, f"data fork = the patched PEF (md5 {hashlib.md5(dfork).hexdigest()})")

    res = resources(rfork)
    print("rsrc   " + ", ".join(f"{t} {i} ({len(d)} bytes)" for (t, i), d in sorted(res.items())))
    if ("cfrg", 0) in res:
        version, members = cfrg_members(res[("cfrg", 0)])
        check(version == 1 and len(members) == 1, f"cfrg version {version}, {len(members)} member(s)")
        if members:
            mb = members[0]
            print(f"cfrg   {mb}")
            check(mb["arch"] == b"pwpc", "member architecture pwpc")
            check(mb["update"] == 0, "member is a complete fragment")
            check(mb["usage"] == 0, "member usage = import library")
            check(mb["where"] == 1, "member lives in the data fork")
            check(mb["offset"] == 0 and mb["length"] == len(pef), f"member spans the PEF: 0 + {len(pef)}")
            check(mb["name"] == "ATY,Apollo", "member name ATY,Apollo")
            check(mb["size"] % 4 == 0, "member size is a multiple of 4")
    else:
        check(False, "cfrg 0 present")
    icon = {(t, -16455) for t in re.findall(r"data '(.{4})' \(-16455\)", open(iconpath, encoding="utf-8").read())}
    check(len(icon) >= 6 and set(res) == {("cfrg", 0), ("vers", 1), ("hfdr", -5696)} | icon,
          f"resources: cfrg 0, vers 1, hfdr -5696, the icon family at -16455 ({len(icon)} members), and nothing else")

    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        ndrv_scan.scan_file(pefpath)
    report = buf.getvalue()
    check("driverType.name     'ATY,Apollo'" in report and "driverType.version  1.0.1f90 (0x0101805a)" in report,
          "PEF's TheDriverDescription names ATY,Apollo 1.0.1f90")
    check("'.Display_DualHead'" in report and "b'vido'" in report, "driver is a video ndrv (.Display_DualHead)")
    check("0x00000006 kDriverIsOpenedUponLoad | kDriverIsUnderExpertControl" in report,
          "it is opened when it is loaded (its Open switches the interrupts on)")

    print()
    print("ALL CHECKS PASS" if not failures else f"{len(failures)} CHECK(S) FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
