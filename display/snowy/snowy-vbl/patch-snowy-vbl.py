#!/usr/bin/env python3
"""patch-snowy-vbl.py -- build ATI's Snowy b188 display driver with the VBL fix (vblk.c) spliced in.

Usage: patch-snowy-vbl.py SNOWY_PEF OUT_PEF [--build N] [--stamp YYYYMMDDHHMMSS] [--work DIR]

From the Jasper fix's patcher (../../jasper/jasper-vbl/patch-jasper-vbl.py): the numbers below are Snowy's, and the four
patches around Jasper's register bracket are gone, because Snowy's mode path has none.
SNOWY_PEF must be ATY,Snowy 1.0.0b188 as build-snowy.sh carves it (md5 d9116278...). The steps, each checked:
  1. cfmtool (Elliot Nunn, MIT) dumps the PEF: code, data, loader.
  2. Retro68's PowerPC gcc compiles vblk.c to XCOFF. Its .text may only hold R_BR relocations, to Snowy's own
     code (J_xxxx = code offset 0xxxxx) or to the imports this script knows; anything else stops the build.
  3. The appended code, at the first 16-byte boundary after Snowy's: glue for the two new imports, the detours
     for the enabler and disabler, then vblk.c's .text. Every branch is resolved here; the nop after a call to an
     import becomes "lwz r2,20(r1)", as CFM's cross-TOC glue needs.
  4. Snowy's own words are patched, each one checked against its original value first, and every wrapped
     function is checked to have exactly the callers this script expects.
  5. The fix's block goes into the data section at VK_BASE (vblk_layout.h): the build stamp, the import slots,
     the timer's TVector, the code section's address and size, the Name Registry property's name.
  6. The loader section is rebuilt with one more import library (DriverServicesLib: SetInterruptTimer,
     CancelTimer) and the relocations for the block. Everything else in it is copied unchanged.
  7. cfmtool builds the PEF, and dumps it again: the imports, exports and relocations must be the original ones
     plus exactly the additions, and the code and data the original bytes except where this script patched them.

Nothing here edits a source file; outputs go to OUT_PEF and the work directory.
"""
import argparse
import datetime
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))
import cfmtool  # noqa: E402

TOOLBIN = os.path.expanduser('~/Retro68-build/toolchain/bin')
GCC = os.path.join(TOOLBIN, 'powerpc-apple-macos-gcc')
CFLAGS = ['-Os', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-mtraceback=no', '-fno-jump-tables',
          '-ffreestanding', '-fno-builtin', '-fno-tree-loop-distribute-patterns', '-fno-common',
          '-fno-stack-protector', '-fno-inline-small-functions']

SNOWY_MD5 = 'd9116278cd915fba514fb3e9e8788614'
CODE_SIZE = 125836
DATA_TOTAL = 0x2BEC
DATA_INIT = 0x2BC5                                           # the initialised part; zero-filled globals after it
GLUE_START = 0x1D000                                         # Snowy's import glue is at 0x1D35C..0x1D80C
NOP = 0x60000000
LWZ_R2_20 = 0x80410014

# Imports vblk.c may call through Snowy's own glue (found by reading the glue's TOC slot, never assumed).
OLD_IMPORTS = ['UpTime', 'DurationToAbsolute', 'PoolAllocateResident', 'RegistryCStrEntryToName',
               'RegistryPropertyGet', 'RegistryPropertyCreate', 'RegistryPropertySet']
NEW_IMPORTS = ['SetInterruptTimer', 'CancelTimer']           # added: library DriverServicesLib, indices 51 and 52

# Snowy functions vblk.c calls, and how many direct callers each must have in the original (all of them wrapped
# below, so after patching no direct call to any of them is left except from the fix itself).
WRAPPED = {0xA6C: 2, 0x12E0: 2, 0x738C: 1, 0x7E70: 1, 0x6DBC: 1, 0x6E48: 1}
CALLED_ONLY = {0xB138}                                       # called by the fix, detoured at its entry

# (offset, original word, replacement, why). A replacement is a word, or ('bl'|'b', symbol in the appended code).
def bl(frm, to):
    return 0x48000001 | ((to - frm) & 0x03FFFFFC)

def b(frm, to):
    return 0x48000000 | ((to - frm) & 0x03FFFFFC)

PATCHES = [
    (0x73AC, 0xA8030000, 0x88030000, 'F1: SetInterrupt reads csMode as a byte (lha -> lbz)'),
    (0x95D0, 0x38000001, 0x38000100, 'F1: GetInterrupt answers {csMode 1, filler 0} for "disabled"'),
    (0x1598, bl(0x1598, 0xA6C), ('bl', 'vk_init_wrap'), 'Initialize -> A6C'),
    (0x15D4, bl(0x15D4, 0xA6C), ('bl', 'vk_init_wrap'), 'Replace -> A6C'),
    (0x1610, bl(0x1610, 0x12E0), ('bl', 'vk_fini_wrap'), 'Finalize -> 12E0'),
    (0x164C, bl(0x164C, 0x12E0), ('bl', 'vk_fini_wrap'), 'Superseded -> 12E0'),
    (0x15F10, bl(0x15F10, 0x738C), ('bl', 'vk_setint_wrap'), 'Control 7 SetInterrupt -> 738C'),
    (0x15F90, bl(0x15F90, 0x7E70), ('bl', 'vk_power_wrap'), 'Control 0x19 SetPowerState -> 7E70'),
    (0x15EC0, bl(0x15EC0, 0x6DBC), ('bl', 'vk_setmode_wrap'), 'Control 2 SetMode -> 6DBC'),
    (0x15F40, bl(0x15F40, 0x6E48), ('bl', 'vk_switchmode_wrap'), 'Control 10 SwitchMode -> 6E48'),
    (0xB138, 0x7C0802A6, ('b', 'stub_B138'), 'the enabler: detour to vk_note_endis(0, ...)'),
    (0xB1B4, 0x7C0802A6, ('b', 'stub_B1B4'), 'the disabler: detour to vk_note_endis(1, ...)'),
]

EXPORTED_FN = ['vk_init_wrap', 'vk_fini_wrap', 'vk_setint_wrap', 'vk_power_wrap', 'vk_setmode_wrap',
               'vk_switchmode_wrap', 'vk_note_endis', 'vk_timer',
               # the hooks the QEMU harness calls directly
               'vkh_attach', 'vkh_init_pre', 'vkh_init_post', 'vkh_fini_pre', 'vkh_fini_post', 'vkh_setint_post',
               'vkh_power_pre', 'vkh_power_post', 'vkh_mode_post']


def die(msg):
    sys.stderr.write('patch-snowy-vbl: ' + msg + '\n')
    sys.exit(1)


def md5(data):
    return hashlib.md5(data).hexdigest()


def layout():
    """The #defines of vblk_layout.h, as integers."""
    out = {}
    with open(os.path.join(HERE, 'vblk_layout.h'), encoding='utf-8') as f:
        for line in f:
            m = re.match(r'#define\s+(VK_\w+)\s+(0x[0-9A-Fa-f]+|\d+)\b', line)
            if m:
                out[m.group(1)] = int(m.group(2), 0)
    for k in ('VK_BASE', 'VK_OFF_MAGIC', 'VK_OFF_BUILD', 'VK_OFF_DATE', 'VK_OFF_TIME', 'VK_OFF_IMP_SIT',
              'VK_OFF_IMP_CT', 'VK_OFF_TVEC', 'VK_OFF_CODE', 'VK_OFF_CODESZ', 'VK_OFF_PROP', 'VK_PROP_LEN',
              'VK_OFF_INST', 'VK_INST_SIZE', 'VK_SIZE', 'VK_FIX_VERSION'):
        if k not in out:
            die('vblk_layout.h has no ' + k)
    return out


def prop_name():
    with open(os.path.join(HERE, 'vblk_shared.h'), encoding='utf-8') as f:
        m = re.search(r'#define\s+VBLK_PROP\s+"([^"]+)"', f.read())
    if not m:
        die('vblk_shared.h has no VBLK_PROP')
    return m.group(1).encode('ascii')


# ---- XCOFF (the object gcc writes) ----------------------------------------------------------------------------

def read_xcoff(path):
    x = open(path, 'rb').read()
    magic, nscns, _, symptr, nsyms, opthdr, _ = struct.unpack_from('>HHLLLHH', x, 0)
    if magic != 0x01DF:
        die('%s is not XCOFF32 (magic %#x)' % (path, magic))
    strtab = x[symptr + 18 * nsyms:]
    def name_at(raw):
        if raw[:4] == b'\0\0\0\0':
            off, = struct.unpack('>L', raw[4:8])
            return strtab[off:].split(b'\0', 1)[0].decode('ascii')
        return raw.split(b'\0', 1)[0].decode('ascii')
    secs = []
    for i in range(nscns):
        o = 20 + opthdr + 40 * i
        sname, paddr, vaddr, size, scnptr, relptr, lnnoptr, nreloc, nlnno, flags = \
            struct.unpack_from('>8sLLLLLLHHL', x, o)
        secs.append(dict(name=sname.split(b'\0')[0].decode(), vaddr=vaddr, size=size, scnptr=scnptr,
                         relptr=relptr, nreloc=nreloc, index=i + 1))
    syms = {}
    i = 0
    while i < nsyms:
        o = symptr + 18 * i
        raw = x[o:o + 8]
        value, scnum, typ, sclass, numaux = struct.unpack_from('>LhHBB', x, o + 8)
        syms[i] = dict(name=name_at(raw), value=value, scnum=scnum, sclass=sclass)
        i += 1 + numaux
    text = [s for s in secs if s['name'] == '.text']
    if len(text) != 1:
        die('no single .text section')
    text = text[0]
    code = bytearray(x[text['scnptr']:text['scnptr'] + text['size']])
    relocs = []
    for k in range(text['nreloc']):
        o = text['relptr'] + 10 * k
        vaddr, symndx, rsize, rtype = struct.unpack_from('>LLBB', x, o)
        relocs.append(dict(off=vaddr - text['vaddr'], sym=syms[symndx], rsize=rsize, rtype=rtype))
    defined = {s['name']: s['value'] - text['vaddr'] for s in syms.values()
               if s['scnum'] == text['index'] and s['name'].startswith('.') and s['sclass'] in (2, 107)}
    return code, relocs, defined, secs


# ---- the PEF loader section -----------------------------------------------------------------------------------

def parse_loader(ld):
    hdr = struct.unpack_from('>lLlLlL8L', ld, 0)
    (mainSec, mainOff, initSec, initOff, termSec, termOff, nlib, nsym, nrelsec, relInstrOff, strOff, hashOff,
     hashPow, nexp) = hdr
    libs = [list(struct.unpack_from('>5LBBH', ld, 56 + 24 * i)) for i in range(nlib)]
    symo = 56 + 24 * nlib
    syms = [struct.unpack_from('>L', ld, symo + 4 * i)[0] for i in range(nsym)]
    relo = symo + 4 * nsym
    relhdrs = [list(struct.unpack_from('>HHLL', ld, relo + 12 * i)) for i in range(nrelsec)]
    relinstr = [ld[relInstrOff + h[3]: relInstrOff + h[3] + 2 * h[2]] for h in relhdrs]
    strings = ld[strOff:hashOff]
    tail = ld[hashOff:]                     # export hash, keys, symbols: copied unchanged
    exp_len = 4 * (1 << hashPow) + 4 * nexp + 10 * nexp
    if len(tail) < exp_len:
        die('loader: export tables run past the section')
    return dict(hdr=list(hdr), libs=libs, syms=syms, relhdrs=relhdrs, relinstr=relinstr, strings=strings,
                tail=tail[:exp_len], tail_pad=tail[exp_len:])


def loader_string(L, off):
    return L['strings'][off:].split(b'\0', 1)[0].decode('mac_roman')


def build_loader(L):
    out = bytearray(56)
    for lib in L['libs']:
        out += struct.pack('>5LBBH', *lib)
    for s in L['syms']:
        out += struct.pack('>L', s)
    rel_hdr_at = len(out)
    out += bytes(12 * len(L['relhdrs']))
    while len(out) % 4:
        out.append(0)
    relInstrOff = len(out)
    blob = bytearray()
    for i, h in enumerate(L['relhdrs']):
        h[3] = len(blob)
        h[2] = len(L['relinstr'][i]) // 2
        blob += L['relinstr'][i]
    out += blob
    for i, h in enumerate(L['relhdrs']):
        struct.pack_into('>HHLL', out, rel_hdr_at + 12 * i, *h)
    while len(out) % 4:
        out.append(0)
    strOff = len(out)
    out += L['strings']
    while len(out) % 4:
        out.append(0)
    hashOff = len(out)
    out += L['tail'] + L['tail_pad']
    h = L['hdr']
    h[6], h[7], h[8] = len(L['libs']), len(L['syms']), len(L['relhdrs'])
    h[9], h[10], h[11] = relInstrOff, strOff, hashOff
    struct.pack_into('>lLlLlL8L', out, 0, *h)
    return bytes(out)


# ---- PowerPC words --------------------------------------------------------------------------------------------

def w(buf, off):
    return struct.unpack_from('>L', buf, off)[0]


def put(buf, off, val):
    struct.pack_into('>L', buf, off, val & 0xFFFFFFFF)


def bl_target(word, at):
    if (word & 0xFC000003) not in (0x48000001, 0x48000000):
        return None
    d = word & 0x03FFFFFC
    if d & 0x02000000:
        d -= 0x04000000
    return at + d


def glue_map(code, L):
    """Import name -> the address of Snowy's glue that calls it (lwz r12,N(r2); stw r2,20(r1); ...)."""
    names = []
    for lib in L['libs']:
        for k in range(lib[3]):
            names.append(loader_string(L, L['syms'][lib[4] + k] & 0xFFFFFF))
    m = {}
    for at in range(GLUE_START, len(code) - 20, 4):
        a, b_ = w(code, at), w(code, at + 4)
        if (a & 0xFFFF0000) == 0x81820000 and b_ == 0x90410014 and w(code, at + 8) == 0x800C0000 and \
                w(code, at + 12) == 0x804C0004 and w(code, at + 16) == 0x7C0903A6 and w(code, at + 20) == 0x4E800420:
            slot = (a & 0xFFFF) // 4
            if slot < len(names):
                m.setdefault(names[slot], at)
    return m, names


# Below task level the fix may reach only these imports (run this audit again after moving any work).
INTERRUPT_SAFE = {'UpTime', 'DurationToAbsolute', 'SetInterruptTimer', 'SynchronizeIO', 'EndianSwap32Bit',
                  'EndianSwap16Bit'}
INTERRUPT_ENTRIES = ['vk_timer', 'stub_B138', 'stub_B1B4']


def audit_levels(code, sym, glue_at):
    """Follow every path from the entries that run below task level (the timer's handler at secondary interrupt
    level; the enabler and disabler at any level), through the fix's code and Snowy's, by direct branches and
    calls. Every import reached must be interrupt-safe, and no indirect call or jump may be reached."""
    seen_fn, reached, problems = set(), {}, []
    work = [(sym[e], e) for e in INTERRUPT_ENTRIES]
    while work:
        fn, why = work.pop()
        if fn in seen_fn:
            continue
        seen_fn.add(fn)
        todo, seen = [fn], set()
        while todo:
            at = todo.pop()
            while at not in seen:
                if at < 0 or at + 4 > len(code):
                    problems.append('%s: runs off the code at %#x' % (why, at))
                    break
                seen.add(at)
                word = w(code, at)
                op = word >> 26
                if op == 18:
                    d = word & 0x03FFFFFC
                    if d & 0x02000000:
                        d -= 0x04000000
                    if word & 2:
                        problems.append('%s: absolute branch at %#x' % (why, at))
                        break
                    t = at + d
                    if word & 1:
                        if t in glue_at:
                            reached.setdefault(glue_at[t], set()).add(why)
                        else:
                            work.append((t, '%s > %X' % (why, t)))
                        at += 4
                        continue
                    if t in glue_at:                  # a tail call into glue
                        reached.setdefault(glue_at[t], set()).add(why)
                        break
                    todo.append(t)
                    break
                if op == 16:
                    bd = word & 0xFFFC
                    if bd & 0x8000:
                        bd -= 0x10000
                    if word & 3:
                        problems.append('%s: bcl/bca at %#x' % (why, at))
                        break
                    todo.append(at + bd)
                    if ((word >> 21) & 0x14) == 0x14:     # branch always
                        break
                    at += 4
                    continue
                if op == 19 and ((word >> 1) & 0x3FF) in (16, 528):
                    if ((word >> 1) & 0x3FF) == 528:
                        problems.append('%s: indirect branch (bcctr) at %#x' % (why, at))
                        break
                    if word & 1:
                        problems.append('%s: bclrl at %#x' % (why, at))
                        break
                    if ((word >> 21) & 0x14) == 0x14:     # blr: this path returns
                        break
                    at += 4
                    continue
                at += 4
    for imp, whys in sorted(reached.items()):
        if imp not in INTERRUPT_SAFE:
            problems.append('%s is reached below task level, from %s' % (imp, sorted(whys)[0]))
    if problems:
        die('level audit:\n  ' + '\n  '.join(problems))
    return sorted(reached), len(seen_fn)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('snowy')
    ap.add_argument('out')
    ap.add_argument('--build', type=int, default=1)
    ap.add_argument('--stamp', help='YYYYMMDDHHMMSS (default: now)')
    ap.add_argument('--work', help='keep the work directory here')
    ap.add_argument('--syms', help='also write a C header of the code offsets (for the QEMU harness)')
    a = ap.parse_args()

    lay = layout()
    pef = open(a.snowy, 'rb').read()
    if md5(pef) != SNOWY_MD5:
        die('%s md5 %s, expected Snowy b188 %s' % (a.snowy, md5(pef), SNOWY_MD5))
    work = a.work or tempfile.mkdtemp(prefix='snowy-vbl-')
    if os.path.exists(work):                  # emptied, but only when it is empty or this script's own from last time
        if not os.path.isdir(work) or (os.listdir(work) and not os.path.isdir(os.path.join(work, 'orig', 'ldump'))):
            die('%s exists and is not a work directory of this script' % work)
        shutil.rmtree(work)
    os.makedirs(work)
    orig = os.path.join(work, 'orig')
    cfmtool.dump(pef, orig)
    code = bytearray(open(os.path.join(orig, 'code'), 'rb').read())
    data = bytearray(open(os.path.join(orig, 'pidata'), 'rb').read())
    ld = open(os.path.join(orig, 'loader'), 'rb').read()
    if len(code) != CODE_SIZE or len(data) != DATA_TOTAL:
        die('unexpected section sizes: code %d, data %#x' % (len(code), len(data)))
    if any(data[DATA_INIT:]):
        die('the zero-filled globals (data %#x..%#x) are not zero' % (DATA_INIT, DATA_TOTAL))
    if lay['VK_BASE'] < DATA_TOTAL or lay['VK_BASE'] % 16:
        die('VK_BASE %#x is inside Snowy\'s own data (up to %#x) or not on a 16-byte boundary' % (lay['VK_BASE'], DATA_TOTAL))
    L = parse_loader(ld)
    if build_loader(parse_loader(ld)) != ld:
        die('the loader section does not survive a parse and rebuild unchanged')
    glue, import_names = glue_map(code, L)
    if len(import_names) != 51:
        die('expected 51 imports, found %d' % len(import_names))
    for n in OLD_IMPORTS:
        if n not in glue:
            die('no glue found for import ' + n)

    # 2. compile
    obj = os.path.join(work, 'vblk.o')
    r = subprocess.run([GCC] + CFLAGS + ['-I', HERE, '-c', os.path.join(HERE, 'vblk.c'), '-o', obj])
    if r.returncode != 0:
        die('gcc failed (%d)' % r.returncode)
    text, relocs, defined, secs = read_xcoff(obj)
    for s in secs:
        if s['name'] == '.bss' and s['size']:
            die('vblk.c has zero-filled globals (.bss %d bytes)' % s['size'])
    for n in EXPORTED_FN:
        if '.' + n not in defined:
            die('vblk.c does not define ' + n)

    # 3. lay out the appended code
    base = (CODE_SIZE + 15) & ~15
    add = bytearray()
    sym = {}
    def emit(words):
        for x in words:
            add.extend(struct.pack('>L', x & 0xFFFFFFFF))
    vk = lay['VK_BASE']
    for n, slot in (('SetInterruptTimer', lay['VK_OFF_IMP_SIT']), ('CancelTimer', lay['VK_OFF_IMP_CT'])):
        sym['glue_' + n] = base + len(add)
        emit([0x81820000 | (vk + slot), 0x90410014, 0x800C0000, 0x804C0004, 0x7C0903A6, 0x4E800420])
    stubs = {}
    for name, target, kind in (('stub_B138', 0xB138, 0), ('stub_B1B4', 0xB1B4, 1)):
        sym[name] = base + len(add)
        stubs[name] = (base + len(add), target)
        emit([0x7C0802A6,            # mflr  r0
              0x90010008,            # stw   r0,8(r1)
              0x9421FFB0,            # stwu  r1,-80(r1)
              0x90610038,            # stw   r3,56(r1)
              0x9081003C,            # stw   r4,60(r1)
              0x90A10040,            # stw   r5,64(r1)
              0x7C661B78,            # mr    r6,r3          4th argument: the caller's r3
              0x7C050378,            # mr    r5,r0          3rd: the caller (LR)
              0x38600000 | kind,     # li    r3,kind        1st: 0 enabler, 1 disabler; r4 (member) is the 2nd
              0x48000001,            # bl    vk_note_endis  (resolved below)
              0x80610038,            # lwz   r3,56(r1)
              0x8081003C,            # lwz   r4,60(r1)
              0x80A10040,            # lwz   r5,64(r1)
              0x38210050,            # addi  r1,r1,80
              0x80010008,            # lwz   r0,8(r1)
              0x7C0803A6,            # mtlr  r0
              0x7C0802A6,            # mflr  r0            the displaced first instruction
              0x48000000])           # b     target+4      (resolved below)
    while len(add) % 16:
        emit([NOP])
    text_at = base + len(add)
    add += text
    for n, off in defined.items():
        sym[n[1:]] = text_at + off
    code_total = base + len(add)

    # resolve the stubs' two branches
    for name, (at, target) in stubs.items():
        call = at + 9 * 4
        put(add, call - base, bl(call, sym['vk_note_endis']))
        jmp = at + 17 * 4
        put(add, jmp - base, b(jmp, target + 4))

    # resolve vblk.c's relocations
    for rl in relocs:
        if rl['rtype'] != 0x0A:
            die('relocation type %#x at .text+%#x (only R_BR is allowed)' % (rl['rtype'], rl['off']))
        n = rl['sym']['name']
        at = text_at + rl['off']
        word = w(add, at - base)
        link = word & 1
        if (word & 0xFC000002) != 0x48000000:
            die('R_BR at .text+%#x is not on a relative branch (%08X)' % (rl['off'], word))
        m = re.fullmatch(r'\.J_([0-9A-F]+)', n)
        if m:
            target = int(m.group(1), 16)
            if target not in WRAPPED and target not in CALLED_ONLY:
                die('vblk.c calls Snowy at %#x, which this script does not know' % target)
            put(add, at - base, (word & 0xFC000003) | ((target - at) & 0x03FFFFFC))
            continue
        if n[1:] in OLD_IMPORTS or n[1:] in NEW_IMPORTS:
            target = glue[n[1:]] if n[1:] in OLD_IMPORTS else sym['glue_' + n[1:]]
            if not link:
                die('a tail call to import %s at .text+%#x (it needs a TOC restore)' % (n, rl['off']))
            put(add, at - base, (word & 0xFC000003) | ((target - at) & 0x03FFFFFC))
            if w(add, at - base + 4) != NOP:
                die('no nop after the call to %s at .text+%#x' % (n, rl['off']))
            put(add, at - base + 4, LWZ_R2_20)
            continue
        if n.startswith('.') and n in defined:
            target = text_at + defined[n]
            put(add, at - base, (word & 0xFC000003) | ((target - at) & 0x03FFFFFC))
            continue
        die('vblk.c refers to %s, which this script does not know' % n)

    # 4. patch Snowy's words, after checking every wrapped function's callers
    callers = {t: [] for t in list(WRAPPED) + list(CALLED_ONLY)}
    for at in range(0, CODE_SIZE, 4):
        t = bl_target(w(code, at), at)
        if t in callers and (w(code, at) & 1):
            callers[t].append(at)
        elif t in WRAPPED:
            die('a jump (not a call) to func_%X at %#x would bypass its wrapper' % (t, at))
    for t, n in WRAPPED.items():
        if len(callers[t]) != n:
            die('func_%X has %d direct callers, expected %d: %s' % (t, len(callers[t]), n,
                                                                     [hex(c) for c in callers[t]]))
    patched = {}
    for off, old, new, why in PATCHES:
        if w(code, off) != old:
            die('code %#x is %08X, expected %08X (%s)' % (off, w(code, off), old, why))
        if isinstance(new, tuple):
            kind, s = new
            new = bl(off, sym[s]) if kind == 'bl' else b(off, sym[s])
        put(code, off, new)
        patched[off] = (old, new, why)
    for t, cs in callers.items():
        for c in cs:
            if t in WRAPPED and c not in patched:
                die('a direct call to func_%X at %#x was left unwrapped' % (t, c))
    newcode = code + bytes(base - CODE_SIZE) + add
    glue_at = {addr: n for n, addr in glue.items()}
    for at in range(GLUE_START, CODE_SIZE - 20, 4):              # every glue stub, not just the ones vblk.c uses
        a_ = w(code, at)
        if (a_ & 0xFFFF0000) == 0x81820000 and w(code, at + 4) == 0x90410014:
            slot = (a_ & 0xFFFF) // 4
            if slot < len(import_names):
                glue_at.setdefault(at, import_names[slot])
    for n in NEW_IMPORTS:
        glue_at[sym['glue_' + n]] = n
    level_imports, level_fns = audit_levels(newcode, sym, glue_at)

    # 5. the data block
    stamp = a.stamp or datetime.datetime.now().strftime('%Y%m%d%H%M%S')
    if not re.fullmatch(r'\d{14}', stamp):
        die('--stamp must be YYYYMMDDHHMMSS')
    blk = bytearray(lay['VK_SIZE'])
    put(blk, lay['VK_OFF_MAGIC'], 0x56424C4B)                       # 'VBLK'
    put(blk, lay['VK_OFF_BUILD'], (lay['VK_FIX_VERSION'] << 16) | (a.build & 0xFFFF))
    put(blk, lay['VK_OFF_DATE'], int(stamp[:8], 16))                # 0x20261221
    put(blk, lay['VK_OFF_TIME'], int(stamp[8:], 16))                # 0x00HHMMSS
    put(blk, lay['VK_OFF_TVEC'], sym['vk_timer'])                   # + code base (RelocTVector8)
    put(blk, lay['VK_OFF_TVEC'] + 4, 0)                             # + data base: the TOC
    put(blk, lay['VK_OFF_CODESZ'], code_total)
    pn = prop_name()
    if len(pn) >= lay['VK_PROP_LEN']:
        die('the property name is too long')
    blk[lay['VK_OFF_PROP']:lay['VK_OFF_PROP'] + len(pn)] = pn
    if lay['VK_OFF_INST'] + lay['VK_INST_SIZE'] > lay['VK_SIZE'] or any(blk[lay['VK_OFF_INST']:]):
        die('the block layout is inconsistent')
    newdata = data + bytes(vk - DATA_TOTAL) + blk

    # 6. the loader: one library, two symbols, eight relocation halfwords
    dsl_name = L['libs'][0][0]
    if loader_string(L, dsl_name) != 'DriverServicesLib':
        die('import library 0 is not DriverServicesLib')
    first = len(L['syms'])
    strings = bytearray(L['strings'].rstrip(b'\0') + b'\0')
    sym_off = {}
    for n in NEW_IMPORTS:
        sym_off[n] = len(strings)
        strings += n.encode('ascii') + b'\0'
    L['strings'] = bytes(strings)
    L['libs'].append([dsl_name, 0, 0, len(NEW_IMPORTS), first, 0, 0, 0])
    for n in NEW_IMPORTS:
        L['syms'].append((2 << 24) | sym_off[n])                    # class 2: a TVector, like the others
    dsec = [i for i, h in enumerate(L['relhdrs']) if h[0] == 1]
    if len(dsec) != 1:
        die('expected one relocation header for the data section')
    pos = vk + lay['VK_OFF_IMP_SIT']
    if (lay['VK_OFF_IMP_CT'] != lay['VK_OFF_IMP_SIT'] + 4 or lay['VK_OFF_TVEC'] != lay['VK_OFF_IMP_CT'] + 4 or
            lay['VK_OFF_CODE'] != lay['VK_OFF_TVEC'] + 8):
        die('the relocated words of the block are not consecutive')
    extra = [0x6200,                                  # RelocSmSetSectC 0
             0x6401,                                  # RelocSmSetSectD 1
             0xA000 | (pos >> 16), pos & 0xFFFF,      # RelocSetPosition
             0x6000 | first,                          # RelocSmByImport 51: SetInterruptTimer
             0x6000 | (first + 1),                    # RelocSmByImport 52: CancelTimer
             0x4600,                                  # RelocTVector8 x1: the timer's TVector
             0x4000]                                  # RelocBySectC x1: the code section's address
    L['relinstr'][dsec[0]] = L['relinstr'][dsec[0]] + b''.join(struct.pack('>H', x) for x in extra)
    newld = build_loader(L)

    # 7. build, then check the result by dumping it again
    newdir = os.path.join(work, 'new')
    shutil.copytree(orig, newdir)
    for name, blob in (('code', newcode), ('pidata', newdata), ('loader', newld)):
        tmp = os.path.join(newdir, name + '.tmp')
        with open(tmp, 'wb') as f:
            f.write(blob)
        os.replace(tmp, os.path.join(newdir, name))
    # The data section can no longer be pattern-initialised from Snowy's packed bytes: make it plain data.
    secs = cfmtool.read_python(newdir, 'sections.txt')
    for s in secs:
        if s['sectionKind'] == 'pidata':
            s['sectionKind'] = 'data'
    tmp = os.path.join(newdir, 'sections.txt.tmp')
    with open(tmp, 'w', encoding='utf-8') as f:
        f.write(cfmtool.repr(secs) + '\n')
    os.replace(tmp, os.path.join(newdir, 'sections.txt'))
    os.remove(os.path.join(newdir, 'packed-pidata'))
    outbin = cfmtool.build(newdir)
    check = os.path.join(work, 'check')
    cfmtool.dump(outbin, check)
    verify(orig, check, newcode, newdata, lay, sym, patched, first)
    tmp = a.out + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(outbin)
    os.replace(tmp, a.out)
    if a.syms:
        lines = ['/* Generated by patch-snowy-vbl.py for the PEF of md5 %s: code-section offsets. */' % md5(outbin),
                 '#define VKS_MD5 "%s"' % md5(outbin), '#define VKS_CODE_TOTAL 0x%X' % code_total]
        for n in sorted(sym, key=sym.get):
            if re.fullmatch(r'[A-Za-z_]\w*', n):
                lines.append('#define VKS_%s 0x%X' % (n, sym[n]))
        tmp = a.syms + '.tmp'
        with open(tmp, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')
        os.replace(tmp, a.syms)

    print('Snowy b188 + VBL fix %d build %d (%s): %d bytes, md5 %s' % (lay['VK_FIX_VERSION'], a.build, stamp,
                                                                       len(outbin), md5(outbin)))
    print('  code %d -> %d bytes (the fix at %#x..%#x, vblk.c .text at %#x)' % (CODE_SIZE, code_total, base,
                                                                              code_total, text_at))
    print('  data %#x -> %#x bytes (the block at %#x)' % (DATA_TOTAL, len(newdata), vk))
    print('  level audit: %d functions below task level reach only %s' % (level_fns, ', '.join(level_imports)))
    for off in sorted(patched):
        old, new, why = patched[off]
        print('  %06X  %08X -> %08X  %s' % (off, old, new, why))
    for n in sorted(sym, key=sym.get):
        print('  %06X  %s' % (sym[n], n))
    print('  work: ' + work)


def verify(orig, check, newcode, newdata, lay, sym, patched, first):
    def rd(d, n):
        return open(os.path.join(d, n), 'rb').read()
    def txt(d, n):
        return cfmtool.read_python(os.path.join(d, 'ldump'), n)
    c = rd(check, 'code')
    if c != bytes(newcode):
        die('verify: the rebuilt code section differs from the one assembled')
    o = rd(orig, 'code')
    for off in range(0, len(o), 4):
        if o[off:off + 4] != c[off:off + 4] and off not in patched:
            die('verify: code %#x changed but is not a listed patch' % off)
    dname = 'data' if os.path.exists(os.path.join(check, 'data')) else 'pidata'
    d = rd(check, dname)
    if d[:len(newdata)] != bytes(newdata) or any(d[len(newdata):]):
        die('verify: the rebuilt data section differs')
    if d[:DATA_TOTAL] != rd(orig, 'pidata'):
        die('verify: Snowy\'s own data changed')
    oi, ni = txt(orig, 'imports.txt'), txt(check, 'imports.txt')
    if ni[:len(oi)] != oi or len(ni) != len(oi) + 1:
        die('verify: the original import libraries changed')
    lib = ni[-1]
    if lib['name'] != 'DriverServicesLib' or [s['name'] for s in lib['symbols']] != NEW_IMPORTS or \
            any(s['kind'] != 'tvector' or s['weakFlag'] for s in lib['symbols']):
        die('verify: the new import library is wrong: %r' % lib)
    oe, ne = txt(orig, 'exports.txt'), txt(check, 'exports.txt')
    for e_ in oe + ne:                            # the data section was 'pidata' and is now 'data'
        if e_['section'] == 'pidata':
            e_['section'] = 'data'
    if oe != ne:
        die('verify: the exports changed: %r -> %r' % (oe, ne))
    orl, nrl = txt(orig, 'relocations.txt'), txt(check, 'relocations.txt')
    for r_ in orl + nrl:                          # the data section was 'pidata' and is now 'data'
        r_['section'] = 'data'
        if r_['to'] == ('section', 'pidata'):
            r_['to'] = ('section', 'data')
    if nrl[:len(orl)] != orl:
        die('verify: the original relocations changed')
    vk = lay['VK_BASE']
    want = [{'section': 'data', 'offset': vk + lay['VK_OFF_IMP_SIT'], 'to': ('import', first)},
            {'section': 'data', 'offset': vk + lay['VK_OFF_IMP_CT'], 'to': ('import', first + 1)},
            {'section': 'data', 'offset': vk + lay['VK_OFF_TVEC'], 'to': ('section', 'code'), 'likelytv': 1},
            {'section': 'data', 'offset': vk + lay['VK_OFF_TVEC'] + 4, 'to': ('section', 'data')},
            {'section': 'data', 'offset': vk + lay['VK_OFF_CODE'], 'to': ('section', 'code')}]
    got = nrl[len(orl):]
    if got != want:
        die('verify: the added relocations are %r, expected %r' % (got, want))


if __name__ == '__main__':
    main()
