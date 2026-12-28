"""Scan files for PEF containers and ndrv DriverDescriptions, decoding them properly.

Usage:
  python3 -I ndrv_scan.py desc <hex>            decode one DriverDescription given as hex
  python3 -I ndrv_scan.py scan <file-or-dir>... find every PEF container, unpack its sections
                                                 (pattern-initialised data included), resolve the
                                                 exported symbol TheDriverDescription through the
                                                 loader section, and decode it

Read-only: never writes anything.  Treat inputs as untrusted data.
"""
import os
import struct
import sys
import datetime

MAC_EPOCH = datetime.datetime(1904, 1, 1)
STAGE = {0x20: "d", 0x40: "a", 0x60: "b", 0x80: "f"}


def numversion(b):
    """NumVersion: BCD major, BCD minor.bug, stage, nonRelRev (decimal), e.g. 1.0.1f88."""
    major, minbug, stage, nonrel = b[0], b[1], b[2], b[3]
    s = f"{major:x}.{minbug >> 4:x}.{minbug & 0xF:x}"
    if stage or nonrel:
        s += f"{STAGE.get(stage, '?%02x' % stage)}{nonrel}"
    return f"{s} (0x{b.hex()})"


def pstr(b):
    n = b[0]
    return b[1:1 + n].decode("mac_roman", "replace")


def decode_desc(d):
    """Decode a DriverDescription (Devices.h). Returns lines."""
    out = []
    sig, dver = d[0:4], struct.unpack(">I", d[4:8])[0]
    out.append(f"signature           {sig!r}  descVersion {dver}")
    out.append(f"driverType.name     {pstr(d[8:40])!r}")
    out.append(f"driverType.version  {numversion(d[40:44])}")
    rt = struct.unpack(">I", d[44:48])[0]
    flags = []
    for bit, nm in ((0x1, "kDriverIsLoadedUponDiscovery"), (0x2, "kDriverIsOpenedUponLoad"),
                    (0x4, "kDriverIsUnderExpertControl"), (0x8, "kDriverIsConcurrent"),
                    (0x10, "kDriverQueuesIOPB"), (0x20, "kDriverIsLoadedAtBoot"),
                    (0x40, "kDriverIsForVirtualDevice"), (0x80, "kDriverSupportDMSuspendAndResume")):
        if rt & bit:
            flags.append(nm)
    out.append(f"driverRuntime       0x{rt:08x} {' | '.join(flags)}")
    out.append(f"driverName          {pstr(d[48:80])!r}")
    if len(d) >= 116:
        n = struct.unpack(">I", d[112:116])[0]
        out.append(f"nServices           {n}")
        for i in range(min(n, 8)):
            o = 116 + 12 * i
            if o + 12 > len(d):
                break
            cat, typ, ver = d[o:o + 4], d[o + 4:o + 8], d[o + 8:o + 12]
            out.append(f"  service[{i}]        category {cat!r} type {typ!r} version {numversion(ver)}")
    return out


def unpack_pidata(src, unpacked_len):
    """PEF pattern-initialised data decoder (Mac OS Runtime Architectures, ch. 8)."""
    out = bytearray()
    i = 0

    def arg():
        nonlocal i
        v = 0
        while True:
            b = src[i]
            i += 1
            v = (v << 7) | (b & 0x7F)
            if not (b & 0x80):
                return v

    while i < len(src) and len(out) < unpacked_len:
        b = src[i]
        i += 1
        op, cnt = b >> 5, b & 0x1F
        if cnt == 0:
            cnt = arg()
        if op == 0:            # Zero
            out += bytes(cnt)
        elif op == 1:          # blockCopy
            out += src[i:i + cnt]
            i += cnt
        elif op == 2:          # repeatedBlock
            rep = arg() + 1
            blk = src[i:i + cnt]
            i += cnt
            out += blk * rep
        elif op == 3:          # interleaveRepeatBlockWithBlockCopy
            common = cnt
            custom = arg()
            rep = arg()
            cb = src[i:i + common]
            i += common
            for _ in range(rep):
                out += cb
                out += src[i:i + custom]
                i += custom
            out += cb
        elif op == 4:          # interleaveRepeatBlockWithZero
            common = cnt
            custom = arg()
            rep = arg()
            for _ in range(rep):
                out += bytes(common)
                out += src[i:i + custom]
                i += custom
            out += bytes(common)
        else:
            raise ValueError(f"bad pidata opcode {op} at {i - 1}")
    return bytes(out)


def parse_pef(buf, base):
    hdr = buf[base:base + 40]
    tag1, tag2, arch, fmt, stamp, olddef, oldimp, cur, nsec, ninst = struct.unpack(">4s4s4sIIIIIHH", hdr[:36])
    info = {"offset": base, "arch": arch, "fmt": fmt, "stamp": stamp, "olddef": olddef,
            "oldimp": oldimp, "cur": cur, "nsec": nsec}
    secs = []
    end = base + 40 + 28 * nsec
    for s in range(nsec):
        o = base + 40 + 28 * s
        name_off, defaddr, total, unpacked, clen, coff, kind, share, align, _ = struct.unpack(">iIIIIIBBBB", buf[o:o + 28])
        secs.append({"kind": kind, "total": total, "unpacked": unpacked, "clen": clen, "coff": coff})
        end = max(end, base + coff + clen)
    info["sections"] = secs
    info["length"] = end - base
    # unpack instantiated sections
    images = {}
    loader = None
    for idx, s in enumerate(secs):
        raw = buf[base + s["coff"]: base + s["coff"] + s["clen"]]
        if s["kind"] == 2:      # pattern-initialised data
            img = unpack_pidata(raw, s["unpacked"])
            img = img + bytes(max(0, s["total"] - len(img)))
            images[idx] = img
        elif s["kind"] in (0, 1, 3, 6):  # code, unpacked data, constant, executable data
            images[idx] = raw + bytes(max(0, s["total"] - len(raw)))
        elif s["kind"] == 4:
            loader = raw
    info["images"] = images
    info["loader"] = loader
    return info


def loader_exports(loader):
    """Return {name: (sectionIndex, offset)} from a PEF loader section."""
    (mainSec, mainOff, initSec, initOff, termSec, termOff, nImpLib, nImpSym, nRelocSec,
     relocInstrOff, loaderStrOff, exportHashOff, exportHashPow, nExport) = struct.unpack(
        ">iIiIiIIIIIIIII", loader[:56])
    # exported symbols follow the hash table and key table
    hashcount = 1 << exportHashPow
    keytab = exportHashOff + 4 * hashcount
    symtab = keytab + 4 * nExport
    exports = {}
    for k in range(nExport):
        key = struct.unpack(">I", loader[keytab + 4 * k: keytab + 4 * k + 4])[0]
        namelen = key >> 16
        cls_name, value, sec = struct.unpack(">IIh", loader[symtab + 10 * k: symtab + 10 * k + 10])
        name_off = cls_name & 0x00FFFFFF
        nm = loader[loaderStrOff + name_off: loaderStrOff + name_off + namelen].decode("mac_roman", "replace")
        exports[nm] = (sec, value, cls_name >> 24)
    return exports


def scan_file(path):
    with open(path, "rb") as f:
        buf = f.read()
    hits = []
    p = buf.find(b"Joy!peff")
    while p >= 0:
        hits.append(p)
        p = buf.find(b"Joy!peff", p + 8)
    names = sorted({m for m in set(_aty_names(buf))})
    print(f"\n### {path}  ({len(buf):,} bytes)  PEF containers: {len(hits)}  'mtej' raw hits: {buf.count(b'mtej')}")
    if names:
        print(f"    ATY,* strings (raw bytes): {', '.join(names)}")
    for base in hits:
        try:
            info = parse_pef(buf, base)
        except Exception as e:  # noqa: BLE001
            print(f"  PEF @0x{base:x}: parse failed: {e}")
            continue
        when = MAC_EPOCH + datetime.timedelta(seconds=info["stamp"])
        print(f"  PEF @0x{base:x} len {info['length']:,} arch {info['arch']!r} stamp {when:%Y-%m-%d %H:%M:%S} "
              f"cur 0x{info['cur']:08x} sections {[s['kind'] for s in info['sections']]}")
        if info["loader"] is None:
            print("    no loader section")
            continue
        try:
            exps = loader_exports(info["loader"])
        except Exception as e:  # noqa: BLE001
            print(f"    loader parse failed: {e}")
            continue
        print(f"    exports: {', '.join(sorted(exps))}")
        if "TheDriverDescription" in exps:
            sec, off, cls = exps["TheDriverDescription"]
            img = info["images"].get(sec)
            if img is None:
                print(f"    TheDriverDescription in section {sec}, not instantiated")
                continue
            d = img[off:off + 116 + 12 * 8]
            for line in decode_desc(d):
                print("    " + line)
        # every ATY string in the unpacked data images, which raw scanning can miss
        un = set()
        for img in info["images"].values():
            un |= set(_aty_names(img))
        if un:
            print(f"    ATY,* strings (unpacked images): {', '.join(sorted(un))}")


def _aty_names(buf):
    i = buf.find(b"ATY,")
    while i >= 0:
        j = i + 4
        while j < len(buf) and 0x21 <= buf[j] < 0x7F and buf[j] not in (0x22,):
            j += 1
        yield buf[i:j].decode("ascii", "replace")
        i = buf.find(b"ATY,", i + 4)


def loader_imports(loader):
    """Return [(libname, options, oldImp, cur, [(sym, class, weak)])] from a PEF loader section."""
    (mainSec, mainOff, initSec, initOff, termSec, termOff, nImpLib, nImpSym, nRelocSec,
     relocInstrOff, loaderStrOff, exportHashOff, exportHashPow, nExport) = struct.unpack(
        ">iIiIiIIIIIIIII", loader[:56])
    libs = []
    symtab = 56 + 24 * nImpLib

    def cstr(off):
        e = loader.index(b"\0", loaderStrOff + off)
        return loader[loaderStrOff + off:e].decode("mac_roman", "replace")

    for i in range(nImpLib):
        o = 56 + 24 * i
        name_off, oldimp, cur, nsym, first, opts = struct.unpack(">IIIIIB", loader[o:o + 21])
        syms = []
        for k in range(first, first + nsym):
            v = struct.unpack(">I", loader[symtab + 4 * k: symtab + 4 * k + 4])[0]
            cls = v >> 24
            syms.append((cstr(v & 0xFFFFFF), cls & 0x0F, bool(cls & 0x80)))
        libs.append((cstr(name_off), opts, oldimp, cur, syms))
    return libs, (initSec, termSec, mainSec)


def show_imports(path, off):
    with open(path, "rb") as f:
        buf = f.read()
    info = parse_pef(buf, off)
    when = MAC_EPOCH + datetime.timedelta(seconds=info["stamp"])
    print(f"PEF @0x{off:x} len {info['length']:,} stamp {when:%Y-%m-%d %H:%M:%S} sections "
          f"{[(s['kind'], s['total']) for s in info['sections']]}")
    libs, (init, term, main_) = loader_imports(info["loader"])
    print(f"init section {init}, term section {term}, main section {main_}")
    print(f"exports: {', '.join(sorted(loader_exports(info['loader'])))}")
    for name, opts, oldimp, cur, syms in libs:
        weak = " WEAK-LIB" if opts & 0x40 else ""
        print(f"\nimport library {name!r}{weak} (oldImp 0x{oldimp:x} cur 0x{cur:x}) {len(syms)} symbols:")
        print("  " + ", ".join(s + (" (weak)" if w else "") + ("" if c == 2 else f" [class {c}]")
                               for s, c, w in syms))


def carve(path, off, outpath):
    with open(path, "rb") as f:
        buf = f.read()
    info = parse_pef(buf, off)
    data = buf[off:off + info["length"]]
    # refuse to overwrite: write to a new file only
    with open(outpath, "xb") as f:
        f.write(data)
    print(f"wrote {outpath} ({len(data):,} bytes)")


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == "imports":
        show_imports(sys.argv[2], int(sys.argv[3], 0))
        return
    if len(sys.argv) >= 5 and sys.argv[1] == "carve":
        carve(sys.argv[2], int(sys.argv[3], 0), sys.argv[4])
        return
    if len(sys.argv) >= 3 and sys.argv[1] == "desc":
        for line in decode_desc(bytes.fromhex(sys.argv[2])):
            print(line)
        return
    if len(sys.argv) >= 3 and sys.argv[1] == "scan":
        for top in sys.argv[2:]:
            if os.path.isdir(top):
                for dp, dn, fn in os.walk(top):
                    dn.sort()
                    for n in sorted(fn):
                        p = os.path.join(dp, n)
                        if os.path.isfile(p) and not os.path.islink(p):
                            scan_file(p)
            else:
                scan_file(top)
        return
    print(__doc__)


if __name__ == "__main__":
    main()
