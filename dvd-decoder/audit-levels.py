#!/usr/bin/env python3
"""
audit-levels.py [ati_idct.c] -- the stand-in's static execution-level audit (run it again after moving any work
between execution levels). Written 2026-12-18.

Every export but LIBRARY_Init / LIBRARY_Close may be called below task level (run 44 measured the per-picture and
subpicture calls at hardware interrupt level 6; nothing promises the others will not be), and DrawSIH and RedrawTimer
run at secondary interrupt level. From each of those roots this walks the call graph (comments and string literals
stripped first, so names inside them make no phantom edges). Two checks:

1. TASK LEVEL ONLY: every path that reaches the File Manager, the Memory Manager's allocators and handle calls,
   HoldMemory / UnholdMemory, the Driver Services timer calls, or this file's own task-level work (ReadGDevice
   dereferences handles; the log and capture writers).
2. NOT AT HARDWARE INTERRUPT LEVEL: every path from an export (which may run at level 6) to the slow screen work:
   Draw (~10 ms of stores to the screen), BuildMask (~300,000 pixels of VRAM read: ~50 ms on the AlBook) and Watch.
   Since 0.2d1's watch, BuildMask runs at secondary interrupt level too, which is allowed; at level 6 it must not.

A path is GUARDED when it passes through a function listed in the check's guards: one that refuses the level before it
reaches the primitive (each entry says how; the audit cannot see that, so a person checks each one when this changes).
Every other path is UNGUARDED, and the exit status is 1.

2026-12-19 (0.2d2): the drawing moved to draw_core.h, which ati_idct.c includes: its local includes are read too, so
DcDraw and DcSpuRuns (the slow screen work now) are in the graph. SpuTimer (D) is a third secondary interrupt handler;
ArmSpu and DisarmSpu set and cancel its timer at task level only.
"""
import os
import re
import sys

SRC = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "ati_idct.c"))
EXP = os.path.join(os.path.dirname(SRC), "ati_idct.exp")

TASK_ONLY = {
    # File Manager
    "FSMakeFSSpec", "FSpCreate", "FSpOpenDF", "FSWrite", "FSClose", "FlushVol", "GetEOF", "SetEOF", "SetFPos",
    "FindFolder", "PBGetCatInfoSync",
    # Memory Manager
    "NewPtr", "NewPtrSys", "NewPtrClear", "NewPtrSysClear", "NewHandle", "TempNewHandle", "DisposePtr",
    "DisposeHandle", "HLock", "HoldMemory", "UnholdMemory",
    # Driver Services timers: armed and cancelled at task level only (ArmRedraw / DisarmRedraw)
    "SetInterruptTimer", "CancelTimer",
    # this file's task-level-only work
    "ReadGDevice", "WriteOut", "LogFolder", "LogGadgetFile", "CapWrite",
}

GUARDS = {
    "Flush": "returns at once unless CurrentExecutionLevel() == kTaskLevel",
    "ReadRect": "returns false below task level, and its callers do nothing more when it does",
    "MCAM_SetupOverlay": "reaches Geometry/BuildMask only inside if (ReadRect(...) && ReadRect(...))",
    "MCAM_SetCropRect": "reaches Geometry only inside if (ReadRect(...) && ...)",
    "TakeGDevice": "returns at once unless CurrentExecutionLevel() == kTaskLevel",
    "MCAM_InitBufPtrs": "allocates only inside if (!g.sub && CurrentExecutionLevel() == kTaskLevel)",
    "CapWrite": "returns at once unless CurrentExecutionLevel() == kTaskLevel",
    "ArmRedraw": "returns at once unless CurrentExecutionLevel() == kTaskLevel",
    "DisarmRedraw": "returns at once unless CurrentExecutionLevel() == kTaskLevel",
    "ArmSpu": "returns false at once unless CurrentExecutionLevel() == kTaskLevel",
    "DisarmSpu": "returns at once unless CurrentExecutionLevel() == kTaskLevel",
}
HW_SLOW = {"Draw", "DcDraw", "DcSpuRuns", "BuildMask", "Watch"}
HW_GUARDS = dict(GUARDS, Show="at kHardwareInterruptLevel only queues DrawSIH and returns; DrawNow only below it")
ROOT_EXCLUDE = {"LIBRARY_Init", "LIBRARY_Close"}
SIH_ROOTS = ["DrawSIH", "RedrawTimer", "SpuTimer"]   # secondary interrupt handlers: never at hardware level


def strip(src):
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            out.append(" " * ((j if j >= 0 else n) + 2 - i)); i = (j if j >= 0 else n) + 2
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = j if j >= 0 else n
        elif c in "\"'":
            j = i + 1
            while j < n and src[j] != c:
                j += 2 if src[j] == "\\" else 1
            out.append(c + " " * (j - i - 1) + c); i = j + 1
        else:
            out.append(c); i += 1
    return "".join(out)


def functions(code):
    """name -> body, for every function definition at file scope"""
    defs, depth, i = {}, 0, 0
    head = re.compile(r"(?:^|\n)[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)\s*\(([^;{}]*)\)\s*\{")
    while True:
        m = head.search(code, i)
        if not m:
            break
        start = m.end() - 1
        d, j = 0, start
        while j < len(code):
            if code[j] == "{":
                d += 1
            elif code[j] == "}":
                d -= 1
                if d == 0:
                    break
            j += 1
        name = m.group(1)
        if name not in ("if", "for", "while", "switch", "return", "sizeof"):
            defs[name] = code[start:j + 1]
        i = j + 1
    return defs


def main():
    src = open(SRC, encoding="utf-8").read()
    for inc in re.findall(r'^#include "([^"]+\.h)"', src, re.M):        # local headers that hold code: draw_core.h
        p = os.path.join(os.path.dirname(SRC), inc)
        if os.path.exists(p):
            src += "\n" + open(p, encoding="utf-8").read()
            print("(read %s too)" % inc)
    code = strip(src)
    code = re.sub(r"#define ARGS[^\n]*", "", code).replace("ARGS", "long a3")
    defs = functions(code)
    exports = open(EXP, encoding="utf-8").read().split()
    missing = [e for e in exports if e not in defs]
    if missing:
        print("!! exports with no definition found:", missing)
        return 1
    calls = {f: set(re.findall(r"\b([A-Za-z_]\w*)\s*\(", body)) for f, body in defs.items()}
    missing = [r for r in SIH_ROOTS if r not in defs]
    if missing:
        print("!! secondary interrupt handlers with no definition found:", missing)
        return 1
    exp_roots = [e for e in exports if e not in ROOT_EXCLUDE]

    def walk(roots, targets, guards):
        bad, guarded = [], []
        for root in roots:
            seen, stack = {root}, [(root, [root])]
            while stack:
                f, path = stack.pop()
                for c in sorted(calls.get(f, ())):
                    if c in targets:
                        g = [p for p in path if p in guards]
                        (guarded if g else bad).append((path + [c], g))
                    if c in defs and c not in seen and c not in targets:
                        seen.add(c)
                        stack.append((c, path + [c]))
        return bad, guarded

    def report(title, bad, guarded, guards, what):
        print(title)
        shown = set()
        for path, g in guarded:
            key = (g[-1], path[-1])                     # the guard nearest the primitive is the one that stops it
            if key in shown:
                continue
            shown.add(key)
            print("  guarded by %-18s %s" % (g[-1], " -> ".join(path)))
        for path, _ in bad:
            print("  UNGUARDED: " + " -> ".join(path))
        used = sorted({g[-1] for _, g in guarded})
        print("  guards relied on (each must still do what it says):")
        for k in used:
            print("    %-18s %s" % (k, guards[k]))
        print("=== %s" % ("UNGUARDED paths: %d" % len(bad) if bad else "no unguarded path to " + what))

    bad1, g1 = walk(exp_roots + SIH_ROOTS, TASK_ONLY, GUARDS)
    report("1. task level only: %d roots (the %d exports other than %s, and %s)"
           % (len(exp_roots) + len(SIH_ROOTS), len(exp_roots), " and ".join(sorted(ROOT_EXCLUDE)), ", ".join(SIH_ROOTS)),
           bad1, g1, GUARDS, "a task-level-only primitive")
    bad2, g2 = walk(exp_roots, HW_SLOW, HW_GUARDS)
    report("2. not at hardware interrupt level: the %d exports, to %s" % (len(exp_roots), ", ".join(sorted(HW_SLOW))),
           bad2, g2, HW_GUARDS, "the slow screen work")
    return 1 if bad1 or bad2 else 0


sys.exit(main())
