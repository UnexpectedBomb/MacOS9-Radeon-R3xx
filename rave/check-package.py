#!/usr/bin/env python3
"""check-package.py BIN PEF NAME -- refuse an R3xx RAVE package that is not what the source says.
(QD Accel 1.0b2's checker, for a shared library.)

Checks, from the MacBinary file itself (not from build flags):
  * MacBinary II header: CRC, the Mac file name, type 'shlb', creator 'tnsl' (NV34's and ATI's RAVE engines);
  * the data fork is exactly the PEF (rv.pef after pef-setinit), starts with the PEF magic, and its loader header names
    an init routine (the engine registers from it) and a termination routine;
  * 'cfrg' 0: one member, PowerPC, an import library in the data fork from offset 0 to the end, named NAME.
The version is scripts/check-vers.py's to check.
Exit status 0 = good; anything else prints why and exits 1.
"""
import struct
import sys


def crc16_xmodem(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def fail(msg):
    print("check-package: FAIL: " + msg)
    sys.exit(1)


def resources(rf):
    data_off, map_off, data_len, map_len = struct.unpack(">IIII", rf[:16])
    m = rf[map_off:map_off + map_len]
    type_off, name_off = struct.unpack(">HH", m[24:28])
    tl = m[type_off:]
    ntypes = struct.unpack(">H", tl[:2])[0] + 1
    out = {}
    for t in range(ntypes):
        rtype, count, ref_off = struct.unpack(">4sHH", tl[2 + 8 * t:10 + 8 * t])
        for r in range(count + 1):
            e = tl[ref_off + 12 * r:ref_off + 12 * r + 12]
            rid, noff = struct.unpack(">hh", e[:4])
            attrs = e[4]
            doff = int.from_bytes(e[5:8], "big")
            dlen = struct.unpack(">I", rf[data_off + doff:data_off + doff + 4])[0]
            body = rf[data_off + doff + 4:data_off + doff + 4 + dlen]
            name = None
            if noff != -1:
                nl = m[name_off + noff]
                name = m[name_off + noff + 1:name_off + noff + 1 + nl].decode("mac_roman")
            out[(rtype.decode("mac_roman"), rid)] = (attrs, body, name)
    return out


def pef_init_term(pef):
    nsec = struct.unpack_from(">H", pef, 32)[0]
    for i in range(nsec):
        o = 40 + 28 * i
        if pef[o + 24] == 4:
            lo = struct.unpack_from(">I", pef, o + 20)[0]
            return struct.unpack_from(">iIiI", pef, lo + 8)
    fail("the PEF has no loader section")


def main():
    if len(sys.argv) != 4:
        fail("usage: check-package.py BIN PEF NAME")
    bin_path, pef_path, name = sys.argv[1:]
    raw = open(bin_path, "rb").read()
    pef = open(pef_path, "rb").read()
    h = raw[:128]
    if len(raw) < 128 or h[0] != 0 or h[74] != 0:
        fail("not a MacBinary file")
    crc = struct.unpack(">H", h[124:126])[0]
    if crc != crc16_xmodem(h[:124]):
        fail("MacBinary header CRC 0x%04X, computed 0x%04X" % (crc, crc16_xmodem(h[:124])))
    mac_name = h[2:2 + h[1]].decode("mac_roman")
    ftype, creator = h[65:69].decode("mac_roman"), h[69:73].decode("mac_roman")
    dlen, rlen = struct.unpack(">II", h[83:91])
    if mac_name != name:
        fail("Mac file name %r, expected %r" % (mac_name, name))
    if (ftype, creator) != ("shlb", "tnsl"):
        fail("type/creator %r/%r, expected 'shlb'/'tnsl'" % (ftype, creator))
    data = raw[128:128 + dlen]
    if data != pef:
        fail("the data fork (%d bytes) is not the PEF (%d bytes)" % (len(data), len(pef)))
    if data[:12] != b"Joy!peffpwpc":
        fail("the data fork does not start with the PEF magic Joy!peffpwpc")
    isec, ioff, tsec, toff = pef_init_term(data)
    if isec < 0 or tsec < 0:
        fail("the PEF's init (section %d) or termination (section %d) routine is not set" % (isec, tsec))
    roff = 128 + ((dlen + 127) // 128) * 128
    rf = raw[roff:roff + rlen]
    if len(rf) != rlen:
        fail("resource fork truncated")
    res = resources(rf)

    if ("cfrg", 0) not in res:
        fail("no 'cfrg' 0")
    cb = res[("cfrg", 0)][1]
    count = struct.unpack_from(">I", cb, 28)[0]
    if count != 1:
        fail("'cfrg' 0 has %d members, expected 1" % count)
    m = cb[32:]
    # CodeFragments.r: arch 0, update 4, versions 8/12, stack 16, subfolder 20, usage 22, where 23, offset 24,
    # length 28, two reserved longs 32/36, member size 40, the name's Pascal string at 42
    arch, upd, cur, old, stack, sub, usage, where, off, ln = struct.unpack_from(">4sIIIIhBBII", m, 0)
    member = m[43:43 + m[42]].decode("mac_roman")
    if arch != b"pwpc" or usage != 0 or where != 1 or off != 0 or ln != 0:
        fail("'cfrg' 0 member: arch %r usage %d where %d offset %d length %d; expected pwpc, import library (0), data "
             "fork (1), 0, to the end (0)" % (arch, usage, where, off, ln))
    if member != name:
        fail("'cfrg' 0 member name %r, expected %r" % (member, name))

    print("check-package: OK: %r type shlb/tnsl, CRC 0x%04X; data fork = the PEF (%d bytes), init section %d +0x%X, "
          "term section %d +0x%X; 'cfrg' 0 = %r (import library, data fork)" %
          (mac_name, crc, len(data), isec, ioff, tsec, toff, member))


main()
