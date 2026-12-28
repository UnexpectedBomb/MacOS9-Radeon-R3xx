#!/usr/bin/env python3
"""check-package.py BIN FLT PEF NAME -- refuse an ATI R3xx 2D Accelerator package that is not what the source says.
(The R3xx Gamma Fix's checker, extended for the PowerPC resource.)

Checks, from the MacBinary file itself (not from build flags):
  * MacBinary II header: CRC, the Mac file name, type 'INIT', creator 'RSED', an empty data fork;
  * 'INIT' 128 exists, its attributes are sysheap + locked and NOT purgeable/preload, and its bytes are exactly the
    compiled loader .flt (dontBreakAtEntry adds nothing), starting with Retro68's entry trampoline;
  * 'R3qa' 128 exists and its bytes are exactly the MakePEF'd fragment, which starts with the PEF magic.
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


def main():
    if len(sys.argv) != 5:
        fail("usage: check-package.py BIN FLT PEF NAME")
    bin_path, flt_path, pef_path, name = sys.argv[1:]
    raw = open(bin_path, "rb").read()
    flt = open(flt_path, "rb").read()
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
    if (ftype, creator) != ("INIT", "RSED"):
        fail("type/creator %r/%r, expected 'INIT'/'RSED'" % (ftype, creator))
    if dlen != 0:
        fail("data fork is %d bytes, expected none" % dlen)
    rf = raw[128:128 + rlen]
    if len(rf) != rlen:
        fail("resource fork truncated")
    res = resources(rf)

    if ("INIT", 128) not in res:
        fail("no 'INIT' 128")
    attrs, body, rname = res[("INIT", 128)]
    want, banned = 0x40 | 0x10, 0x20 | 0x04
    if attrs & want != want or attrs & banned:
        fail("'INIT' 128 attributes 0x%02X: need sysheap (0x40) + locked (0x10), no purgeable/preload" % attrs)
    if body != flt:
        fail("'INIT' 128 (%d bytes) is not the compiled .flt (%d bytes)" % (len(body), len(flt)))
    if body[:2] != b"\x4e\x71" or body[2:6] != b"\x61\x00\x00\x02":
        fail("'INIT' 128 does not start with Retro68's entry trampoline (nop; bsr *+2)")
    if ("R3qa", 128) not in res:
        fail("no 'R3qa' 128 (the PowerPC fragment)")
    pbody = res[("R3qa", 128)][1]
    if pbody != pef:
        fail("'R3qa' 128 (%d bytes) is not the MakePEF'd fragment (%d bytes)" % (len(pbody), len(pef)))
    if pbody[:12] != b"Joy!peffpwpc":
        fail("'R3qa' 128 does not start with the PEF magic Joy!peffpwpc")

    print("check-package: OK: %r type INIT/RSED, CRC 0x%04X; 'INIT' 128 attrs 0x%02X (sysheap+locked), %d bytes = .flt; "
          "'R3qa' 128 %d bytes = .pef" % (mac_name, crc, attrs, len(body), len(pbody)))


main()
