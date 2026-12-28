/*
 * init68k.c -- ATI R3xx 2D Accelerator (R3xx QD Accel until 2026-12-26): the 68K INIT that loads the PowerPC fragment
 * (r3qa.c) at startup and calls R3QA_Install(mode). See DESIGN.md.
 *
 * Adapted from NV34 QD Accel's nv34qd/init68k.c (matrasoriginal/macos9-nv34-driver@4f5866d, MIT License,
 * Copyright (c) 2026 Martin Stedron), with this project's rules for this vehicle (each paid for
 * with a crash):
 *   - the PEF is COPIED into NewPtrSys memory with BlockMove (the cache-coherent variant) and never released: a
 *     resource handle goes back to the heap when the extension's resource file closes (AirPort k104 crashed on it);
 *   - the system heap is current while CFM prepares the fragment, so its data section lives there too;
 *   - NewRoutineDescriptorTrap, never plain NewRoutineDescriptor, which Retro68's 68K MixedMode.h turns into a
 *     no-op that hands back the PPC transition vector (jumping to it runs PPC data as 68K code);
 *   - CFM's presence is checked with Gestalt before any CFM call.
 * Keys held at startup choose the mode (Option: measure only; Control: off). The fragment logs everything once it
 * runs; anything that stops the loader before that is written to the same log here, so every startup leaves a line.
 *
 * No globals: an INIT runs without an A5 world, and this code is done when it returns.
 */
#include <MacTypes.h>
#include <MacMemory.h>
#include <Resources.h>
#include <Events.h>
#include <Files.h>
#include <Folders.h>
#include <Script.h>
#include <Gestalt.h>
#include <LowMem.h>
#include <MixedMode.h>
#include <CodeFragments.h>
#include "Retro68Runtime.h"

/* r3qa.c has the same three; build.sh checks they agree, QA_VER also with the 'vers' resource */
#define QA_NAME  "ATI R3xx 2D Accelerator"
#define QA_VER   "1.0"
#define QA_LOG   "ATI R3xx 2D Log"
#define kLogFileCap 5242880L                /* the log's HARD CAP: r3qa.c's kLogFileCap (build.sh checks they agree) */

#ifndef kPrivateCFragCopy
#define kPrivateCFragCopy 5
#endif

/* long R3QA_Install(long mode): C convention, one 4-byte argument, 4-byte result.
 * kCStackBased (1) | RESULT_SIZE(kFourByteCode) (3 << 4) | STACK_ROUTINE_PARAMETER(1, kFourByteCode) (3 << 6) */
#define kInstallProcInfo 0x000000F1UL

enum { kModeAccel = 0, kModeMeasure = 1, kModeOff = 2 };

static void ToPascal(const char *c, unsigned char *p)
{
    int n = 0;
    while (c[n] && n < 255) { p[n + 1] = (unsigned char)c[n]; n++; }
    p[0] = (unsigned char)n;
}

static int PutStr(char *o, int k, int cap, const char *s)
{
    while (*s && k < cap) o[k++] = *s++;
    return k;
}

static int PutNum(char *o, int k, int cap, long v)
{
    char t[12];
    int n = 0;
    unsigned long u;
    if (v < 0) { if (k < cap) o[k++] = '-'; u = (unsigned long)(-(v + 1)) + 1; } else u = (unsigned long)v;
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 12);
    while (n && k < cap) o[k++] = t[--n];
    return k;
}

/* One line to the fragment's log, for the failures that happen before the fragment can log anything; never past the
 * log's hard cap (then the line is not written). */
static void LoaderLog(const char *msg, long err)
{
    short vref, ref;
    long dir, n, eof = 0;
    FSSpec sp;
    Str255 name;
    char line[160];
    int k = 0;
    OSErr e;

    if (FindFolder(kOnSystemDisk, kSystemFolderType, kDontCreateFolder, &vref, &dir) != noErr) return;
    ToPascal(QA_LOG, name);
    e = FSMakeFSSpec(vref, dir, name, &sp);
    if (e == fnfErr) e = FSpCreate(&sp, 'ttxt', 'TEXT', smSystemScript);
    if (e != noErr) return;
    if (FSpOpenDF(&sp, fsRdWrPerm, &ref) != noErr) return;
    k = PutStr(line, k, (int)sizeof(line) - 2, QA_NAME " " QA_VER " loader: ");
    k = PutStr(line, k, (int)sizeof(line) - 2, msg);
    k = PutStr(line, k, (int)sizeof(line) - 2, " (");
    k = PutNum(line, k, (int)sizeof(line) - 2, err);
    k = PutStr(line, k, (int)sizeof(line) - 2, "); nothing installed");
    line[k++] = '\r';
    n = k;
    if (GetEOF(ref, &eof) == noErr && eof + n <= kLogFileCap && SetFPos(ref, fsFromLEOF, 0) == noErr)
        (void)FSWrite(ref, &n, line);
    (void)FSClose(ref);
    (void)FlushVol(NULL, vref);
}

static Boolean KeyDown(const KeyMap km, int code)
{
    return (((const unsigned char *)km)[code >> 3] >> (code & 7)) & 1;
}

static void Load(void)
{
    Handle h;
    Ptr img, mainAddr = NULL, sym = NULL;
    long size, resp = 0, mode = kModeAccel, result;
    CFragConnectionID conn;
    CFragSymbolClass cls;
    Str255 errName, fragName, symName;
    UniversalProcPtr upp;
    THz oldZone;
    KeyMap km;
    OSErr e;

    GetKeys(km);
    if (KeyDown(km, 0x3B)) mode = kModeOff;            /* Control */
    else if (KeyDown(km, 0x3A)) mode = kModeMeasure;   /* Option */

    if (Gestalt(gestaltCFMAttr, &resp) != noErr || !(resp & (1L << gestaltCFMPresent))) {
        LoaderLog("the Code Fragment Manager is not present", 0);
        return;
    }
    h = Get1Resource('R3qa', 128);
    if (h == NULL) { LoaderLog("resource 'R3qa' 128 (the PowerPC code) is missing", (long)ResError()); return; }
    size = GetHandleSize(h);
    img = NewPtrSys(size);                             /* never disposed: it IS the fragment's code from now on */
    if (img == NULL) { LoaderLog("no system-heap memory for the PowerPC code", size); return; }
    HLock(h);
    BlockMove(*h, img, size);                          /* BlockMove, not BlockMoveData: also flushes the caches */
    HUnlock(h);
    ReleaseResource(h);

    oldZone = GetZone();
    SetZone(LMGetSysZone());                            /* SystemZone() has no 68K inline */
    ToPascal(QA_NAME, fragName);                       /* a label only: what a debugger calls the fragment */
    e = GetMemFragment(img, size, fragName, kPrivateCFragCopy, &conn, &mainAddr, errName);
    if (e == noErr) {
        ToPascal("R3QA_Install", symName);
        e = FindSymbol(conn, symName, &sym, &cls);
        if (e == noErr) {
            upp = NewRoutineDescriptorTrap((ProcPtr)sym, kInstallProcInfo, kPowerPCISA);
            if (upp != NULL) {
                result = ((long (*)(long))upp)(mode);  /* Mixed Mode: 68K -> PPC; the fragment logs its own result */
                (void)result;
            } else {
                LoaderLog("NewRoutineDescriptorTrap failed", 0);
            }
        } else {
            LoaderLog("FindSymbol R3QA_Install failed", (long)e);
        }
    } else {
        LoaderLog("GetMemFragment failed", (long)e);
    }
    SetZone(oldZone);
    /* neither the fragment, its connection nor the code block is released: the patch lives in them */
}

void _start(void)
{
    RETRO68_RELOCATE();
    Retro68CallConstructors();
    Load();
    Retro68FreeGlobals();
}
