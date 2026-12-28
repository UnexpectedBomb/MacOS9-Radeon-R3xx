/* ati_idct.c -- ATI DVD Decoder (named "ATI IDCT Stand-in" through 0.2d2): a CFM import library named "ATI IDCT" that
 * does on the CPU what ATI's library did on a Rage 128 / Radeon, so Apple DVD Player 2.7's "DVD Navigation Manager
 * ATI" shows its pictures on a GPU ATI's library does not know (the AlBook's Mobility Radeon 9700). Written 2026-12-18
 * from ATI IDCT Probe 0.1d2, a test program, whose logging, call shapes and return values it keeps. 1.0 (2026-12-20)
 * is 0.2d2 with a new name, "ATI DVD Decoder", in the file's name, the log's name and the banner; the fragment's name
 * stays "ATI IDCT", the one the gadget imports.
 * SPDX-License-Identifier: MIT (but for the inverse transform in mpeg_core.c, which says where it is from)
 *
 * The contract (measured by the probe in QEMU and on the AlBook, run 44; read in ATI IDCT 3.0.2):
 *   set-up, at task level     Preflight, AllocVRAM, RegisterWithQS, InitBufPtrs, GetBufPtrs, ClearBuffers,
 *                             CloseOverlay, SetupOverlay(src, dest, clip, flag), SetCropRect, GetKeyColor, ...
 *   per picture, at hardware  StartList(structure, type, dest, fwd, bwd, alternate scan) returns the list; each
 *   interrupt level (6)       macroblock: an MList* call (this library's header, then where the gadget writes the
 *                             coefficients), the gadget's coefficients, MListBlockEnd(end); EndList; ShowBuffer(store,
 *                             2). The first pictures can come at task level. Stores rotate through 0-3.
 *   subpictures               SubPicNew / SubPicShow / SubPicSetPalette / SubPicButton / SetBtnHLI / SetSubPicDisplay,
 *                             at either level; the bitmap is in GetBufPtrs' buffers (read-subpictures.py).
 * What this does with it:
 *   reconstruction            mpeg_core.c, at MListBlockEnd: each macroblock straight into its store, in held RAM.
 *                             Field pictures are counted, not reconstructed (none seen yet).
 *   display (software)        at ShowBuffer: the store's crop rect, scaled (nearest) into the clip rect (or dest),
 *                             YUV to RGB, the subpicture blended in, written straight to the GDevice's frame buffer,
 *                             16 or 32 bits. Only where the app painted its key colour (a mask read back from the
 *                             screen at SetupOverlay, which the app calls after every repaint), and not while a menu
 *                             is pulled down. Every pixel written carries a signature in its low bits (red and blue
 *                             odd, green even: no grey has it), so the next mask knows the picture's own pixels too.
 *   still                     no R3xx overlay yet (the next step on the AlBook), no AltiVec, no deinterlacing.
 * A DIAG build (-DATI_IDCT_CAPTURE, QEMU only, never shipped) also records every picture call, macroblock and shown
 * picture's CRC into "ATI IDCT Capture", for host/replay.c to re-run through the same mpeg_core.c.
 *
 * Execution levels: nothing called below task level allocates, waits, or touches the File Manager. The log is a ring
 * (records at any level) written out only at task level (Flush), as the probe's. Every buffer touched below task level
 * is allocated and held at load (LIBRARY_Init) or at InitBufPtrs, and is never freed until LIBRARY_Close.
 *
 * 0.2d2 (2026-12-19, after run 45): the drawing is draw_core.h's, which says what changed: A, the subpicture over the
 * whole dest rect as ATI's (bars included; run 45's menu underlines landed 14-62 pixels too high), B, only its visible
 * runs blended, C, each source row converted once. And D, here: a subpicture change (a unit, a button, the highlight)
 * is not drawn inside the app's call any more. While pictures are flowing the next picture's draw shows it; while they
 * are not, a timer kSpuDrawMs later draws it, at secondary interrupt level. Run 45: each hover was two task-level draws,
 * ~57 ms on the menu, and the menu's sound broke up while hovering [inferred: the cause is not measured].
 */

#include <MacTypes.h>
#include <MacMemory.h>
#include <Files.h>
#include <Folders.h>
#include <Errors.h>
#include <Script.h>
#include <Quickdraw.h>
#include <Events.h>
#include <DriverServices.h>
#include <DriverSynchronization.h>
#include <string.h>
#include "mpeg_core.h"
#include "draw_core.h"                   /* the drawing and its tables: portable, so the host tests run it too */

#define kVers       "1.0"
#define kLogName    "ATI DVD Decoder Log"        /* through 0.2d2 "ATI IDCT Stand-in Log" */
#define kCapName    "ATI IDCT Capture"
#define kGadgetName "DVD Navigation Manager ATI"
#define kLogMax     10000000L
#define kRingSize   (128L * 1024)        /* two of them: records go to one while the other is written */
#define kListSize   (64L * 1024)         /* the coefficient list; it wraps (each macroblock is decoded at BlockEnd) */
#define kListGuard  (8L * 1024)          /* room for two whole macroblocks (1,592 bytes each at most) after a wrap */
#define kHdrBytes   32                   /* this library's macroblock header: 8 words */
#define kSubBytes   0x4C004L             /* ATI's NewPtrClear for the subpicture buffers */
#define kSubStride  0x1B000L             /* subpicture buffer 1 starts here */
#define kSubOut2    0x36000L             /* *out2 of MCAM_GetBufPtrs: the raw subpicture unit */
#define kSpuMax     0xD000L              /* a DVD subpicture unit is at most 53,220 bytes */
#define kHist       101                 /* histogram buckets: 0..99, then 100 = everything above */
#define kFullPic    30                   /* pictures logged in full; after that every 300th */
#define kFullOther  200                  /* other calls logged in full; after that every 100th */
#define kLowTheMenu 0x0A26               /* low memory: the highlighted menu's ID; nonzero while one is pulled down */
#define kMinSigRun  4                    /* a run of signature pixels alone shorter than this is not this library's */
#define kWatchStep  16                   /* the watch looks at 1 pixel in kWatchStep x kWatchStep of dest */
#define kRebuildGap 4                    /* after the watch reads the mask again, it waits this many draws */
#define kWatchLog   24                   /* the watch's re-reads logged in full; after that only counted */
#define kRedrawMs   250                  /* the second look after a geometry change, this long after it */
#define kFlowMs     150                  /* D: pictures are flowing while the last ShowBuffer is this recent */
#define kSpuDrawMs  20                   /* D: no pictures flowing: a subpicture change is drawn this long after it */
#define kSpuSafeMs  200                  /* D: pictures flowing: drawn this long after it if no picture has shown it */

#define ARGS long a3, long a4, long a5, long a6, long a7, long a8, long a9, long a10
#define LR() ((UInt32)__builtin_return_address(0))

/* ------------------------------------------------------------------------------------------------ the calls ---- */
enum {
    F_FrameIntra, F_FrameOneWayFieldMotion, F_FrameOneWayFrameMotion, F_FrameTwoWayFieldMotion,
    F_FrameTwoWayFrameMotion, F_FieldIntra, F_FieldOneWay16X8Motion, F_FieldOneWayFieldMotion,
    F_FieldTwoWay16X8Motion, F_FieldTwoWayFieldMotion,
    F_NMB,                                                          /* the 10 macroblock calls above */
    F_BlockEnd = F_NMB, F_StartList, F_StartListSyntheticP, F_EndList, F_ShowBuffer,
    F_GetBlitStatus, F_TMPGetLumaPlane, F_LibInit, F_LibClose, F_Preflight, F_AllocVRAM, F_FreeVRAM,
    F_RegisterWithQS, F_UnregisterWithQS, F_ClearBuffers, F_SubPicSetPalette, F_SubPicButton, F_SetBtnHLI,
    F_SetSubPicDisplay, F_SubPicNew, F_SubPicShow, F_InitBufPtrs, F_GetBufPtrs, F_FreeBufPtrs, F_GetKeyColor,
    F_CloseOverlay, F_SetupOverlay, F_SetCropRect, F_ChipHasAdaptiveDeinterlace, F_GetAdaptiveDeinterlace,
    F_SetAdaptiveDeinterlace,
    F_COUNT
};
static const char *const kName[] = {
    "MListFrameIntra", "MListFrameOneWayFieldMotion", "MListFrameOneWayFrameMotion", "MListFrameTwoWayFieldMotion",
    "MListFrameTwoWayFrameMotion", "MListFieldIntra", "MListFieldOneWay16X8Motion", "MListFieldOneWayFieldMotion",
    "MListFieldTwoWay16X8Motion", "MListFieldTwoWayFieldMotion",
    "MListBlockEnd", "MCAM_StartList", "MCAM_StartListSyntheticP", "MCAM_EndList", "MCAM_ShowBuffer",
    "MCAM_GetBlitStatus", "TMPGetLumaPlane", "LIBRARY_Init", "LIBRARY_Close", "MCAM_Preflight", "MCAM_AllocVRAM",
    "MCAM_FreeVRAM", "MCAM_RegisterWithQS", "MCAM_UnregisterWithQS", "MCAM_ClearBuffers", "MCAM_SubPicSetPalette",
    "MCAM_SubPicButton", "MCAM_SetBtnHLI", "MCAM_SetSubPicDisplay", "MCAM_SubPicNew", "MCAM_SubPicShow",
    "MCAM_InitBufPtrs", "MCAM_GetBufPtrs", "MCAM_FreeBufPtrs", "MCAM_GetKeyColor", "MCAM_CloseOverlay",
    "MCAM_SetupOverlay", "MCAM_SetCropRect", "MCAM_ChipHasAdaptiveDeinterlace", "MCAM_GetAdaptiveDeinterlace",
    "MCAM_SetAdaptiveDeinterlace"
};
_Static_assert(sizeof kName / sizeof kName[0] == F_COUNT, "kName and the F_ list differ");

/* ------------------------------------------------------------------------------------------------ the state ---- */
/* Everything mutable is here, in the statics below or in draw_core.h's, held in RAM at load (HoldMemory) so a call
 * below task level never takes a page fault. */
static struct {
    UInt32   seq;
    UInt32   count[F_COUNT];
    UInt8    levels[F_COUNT];            /* bit n set = called at execution level n */
    UInt32   firstLR[F_COUNT];
    /* the log ring (the probe's) */
    char    *ring[2];
    SInt32   ringLen[2];
    SInt32   cur;
    SInt32   dropped;
    UInt32   lastFlush, flushes;
    Boolean  inFlush, capped, folderReady, held;
    short    logVRef;
    long     logDir;
    /* reconstruction */
    UInt8   *storeMem;
    Boolean  storesHeld, storesSys, decOK;
    UInt8   *mbData;                     /* where the open macroblock's coefficients start; NULL outside one */
    McMB     mb;
    Boolean  inPicture;
    UInt32   pictures, synthPictures, mbByFn[F_NMB];
    UInt32   mbNoEnd, endNoMB, endBad, wraps, listOutside, startNoEnd, endNoStart, mvBadPtr, fieldMvOddIn;
    UInt32   structHist[4], typeHist[4], scanHist[3];
    unsigned long long picT0, picDec, lastEnd;
    UInt32   picN, picMax, picHist[kHist], decMax, decHist[kHist], gapMax, gapHist[kHist];
    unsigned long long picSum, decSum;
    /* display */
    GDHandle gd;
    Boolean  dispOK;                     /* a 16- or 32-bit screen with a frame buffer */
    UInt8   *fb;
    long     fbRow;
    short    depth;
    QRect    gdRect;
    UInt32   key;                        /* the key colour as a pixel */
    Boolean  overlayOn, haveRects;
    QRect    src, dest, clip, crop;
    short    dx, dy, dw, dh;             /* the dest rect, screen-local, clipped to the screen */
    short    vx, vy, vw, vh;             /* the picture's rect (clip, or dest), screen-local, clipped */
    UInt32   maskPixels, maskKey, maskSig, maskSpeck, maskOverRows;
    Boolean  maskAll;                    /* the mask found too little key colour: every pixel of dest is drawn */
    unsigned long long geoT;             /* the last geometry change (SetupOverlay, SetCropRect) */
    UInt32   watchN, watchMax, watchWhy[4], rebuildWait, rebuildMax, watchLogged;
    unsigned long long watchSum;
    TimerID  timer;                      /* the second look after a geometry change */
    SInt32   timerArmed;
    UInt32   timerSet, timerFires, timerCancels, timerSetFail, timerCancelFail;
    OSStatus timerErr;
    SInt32   lastShown;
    SInt32   drawing, drawAgain;         /* the draw lock (also held across a geometry change) and its retry flag */
    SInt32   sihQueued;
    UInt32   sihDraws, sihFail, geoBusy;
    UInt32   shows, draws, redraws, skipMenu, skipOff, drawMax, drawHist[kHist], maskUs, maskN;
    unsigned long long drawSum;
    /* subpictures */
    Ptr      sub;
    UInt32   subBase;
    SInt32   subIdx;
    Boolean  subHeld;
    Boolean  spOn, spHli, spVisible, spHave, spPending;
    int      spBm, spLines, spPendBm, spPendLines, spDcsq;
    int      spX1, spX2, spY1, spY2;
    UInt16   spColour, spContrast, btColour, btContrast;
    int      btX0, btY0, btX1, btY1;
    UInt8    palY[16], palU[16], palV[16];
    UInt32   spShows, spBadUnit;
    int      spuH;                       /* A: the SPU lines spread over the dest: the source height rounded up to 16 */
    SInt32   spGen, spRunsGen;           /* B: bumped at each change the visible runs depend on; the runs' own */
    Boolean  spRunsValid;
    UInt32   spRunsN, spRunsMax;         /* B: the runs found, and the longest that took, us */
    unsigned long long spRunsSum;
    /* D: a subpicture change is shown by the next picture's draw while pictures flow, else by the SPU timer */
    unsigned long long lastShowT;        /* the last ShowBuffer */
    SInt32   spuSeq, spuDone;            /* changes so far; the last one a draw had seen when it started */
    TimerID  spuTimer;
    SInt32   spuTimerArmed;
    unsigned long long spuTimerWhen;
    UInt32   spuDeferred, spuTimed, spuAtOnce, spuBelow, spuTimerFires, spuTimerDraws, spuTimerFail;
#ifdef ATI_IDCT_CAPTURE
    Handle   capH;
    UInt8   *cap;
    SInt32   capSize, capUsed, capEnd;
    Boolean  capHeld;
    UInt32   capRecords, capWrites;
#endif
} g;

static McDecoder gDec;
/* The coefficient list is static, not allocated: the gadget writes through whatever MCAM_StartList returns, so the
 * list must exist even if an allocation failed or the init routine never ran. Held at load like g. */
static UInt8 gList[kListSize];
/* (the display tables, gRuns and the rest, are draw_core.h's) */
/* TheMenu, read through a volatile pointer: GCC takes a constant address below 4096 for a null pointer's offset and
 * warns (-Warray-bounds) wherever the read is inlined, and a plain static it would propagate as a constant */
static volatile short *volatile gLowTheMenu = (volatile short *)kLowTheMenu;

/* ------------------------------------------------------------------------------------- records (any level) ---- */
/* A record is built on the stack, then copied into the ring at a place reserved with AddAtomic. No stdio: these run
 * below task level too, so the number formatting is done here by hand. */
typedef struct { int n; char b[480]; } Rec;

static void Rc(Rec *r, char c) { if (r->n < (int)sizeof r->b - 2) r->b[r->n++] = c; }
static void Rs(Rec *r, const char *s) { while (*s) Rc(r, *s++); }
static void Rx(Rec *r, UInt32 v, int digits)
{
    static const char h[] = "0123456789ABCDEF";
    int i;
    for (i = digits - 1; i >= 0; i--) Rc(r, h[(v >> (i * 4)) & 15]);
}
static void Ru(Rec *r, unsigned long long v)
{
    char t[24]; int i = 0;
    do { t[i++] = (char)('0' + (int)(v % 10)); v /= 10; } while (v && i < 23);
    while (i) Rc(r, t[--i]);
}
static void Rd(Rec *r, long v)
{
    if (v < 0) { Rc(r, '-'); Ru(r, (unsigned long long)(-(long long)v)); }
    else Ru(r, (unsigned long long)v);
}
static void Rput(Rec *r)
{
    SInt32 cur, old;
    Rc(r, '\r');
    if (!g.ring[0]) return;
    cur = g.cur;
    old = AddAtomic(r->n, &g.ringLen[cur]);
    if (old + r->n <= kRingSize) memcpy(g.ring[cur] + old, r->b, (size_t)r->n);
    else { (void)AddAtomic(-r->n, &g.ringLen[cur]); (void)AddAtomic(1, &g.dropped); }   /* full: taken back */
}
static unsigned long long Now(void)      /* UpTime as one number (AbsoluteTime units): Driver Services, any level */
{
    AbsoluteTime a = UpTime();
    return ((unsigned long long)a.hi << 32) | a.lo;
}
static UInt32 Us(unsigned long long d)   /* an interval in AbsoluteTime units, in microseconds: any level */
{
    AbsoluteTime a; Nanoseconds ns;
    a.hi = (UInt32)(d >> 32); a.lo = (UInt32)d;
    ns = AbsoluteToNanoseconds(a);
    return (UInt32)((((unsigned long long)ns.hi << 32) | ns.lo) / 1000ULL);
}
static void Rhead(Rec *r, int fn, int lv)
{
    r->n = 0;
    Rc(r, '#'); Ru(r, g.seq);
    Rs(r, " t"); Ru(r, TickCount());
    Rs(r, " L"); Rd(r, lv);
    Rc(r, ' '); Rs(r, kName[fn]);
}
static void Rargs(Rec *r, const long *a, int na)
{
    int i;
    for (i = 0; i < na; i++) { Rs(r, " r"); Rd(r, 3 + i); Rc(r, '='); Rx(r, (UInt32)a[i], 8); }
}
static void Hist(UInt32 *h, UInt32 v) { h[v < kHist - 1 ? v : kHist - 1]++; }

/* ----------------------------------------------------------------------------------- the log (task level) ---- */
static Boolean LogFolder(void)
{
    if (g.folderReady) return true;
    if (FindFolder(kOnSystemDisk, kSystemFolderType, kDontCreateFolder, &g.logVRef, &g.logDir) != noErr) return false;
    g.folderReady = true;
    return true;
}

static void WriteOut(const char *p, long len)    /* TASK LEVEL ONLY: append to the log, closed and flushed */
{
    FSSpec sp; short ref; long n, eof = 0; OSErr e;
    if (g.capped || len <= 0 || !LogFolder()) return;
    e = FSMakeFSSpec(g.logVRef, g.logDir, "\p" kLogName, &sp);
    if (e == fnfErr) e = FSpCreate(&sp, 'ttxt', 'TEXT', smSystemScript);
    if (e != noErr && e != dupFNErr) return;
    if (FSpOpenDF(&sp, fsRdWrPerm, &ref) != noErr) return;
    if (GetEOF(ref, &eof) != noErr) eof = 0;
    if (eof + len > kLogMax) {
        static const char kCap[] = "\r!! the log reached its 10 MB cap: nothing more is written until the next load\r";
        n = (long)sizeof kCap - 1;
        if (SetFPos(ref, fsFromStart, eof) == noErr) (void)FSWrite(ref, &n, kCap);
        g.capped = true;
    } else {
        n = len;
        if (SetFPos(ref, fsFromStart, eof) == noErr) (void)FSWrite(ref, &n, p);    /* a log: nothing to retry */
    }
    (void)FSClose(ref);
    (void)FlushVol(NULL, g.logVRef);
}

static void Flush(void)                  /* at task level only; below it, nothing (the records wait in the ring) */
{
    SInt32 was, len, lost;
    if (CurrentExecutionLevel() != kTaskLevel || g.inFlush || !g.ring[0]) return;
    g.inFlush = true;
    was = g.cur;
    g.cur = was ^ 1;                     /* records go to the other (empty) buffer from here */
    len = g.ringLen[was];
    if (len > kRingSize) len = kRingSize;   /* cannot happen: a failed reservation is taken back at once */
    WriteOut(g.ring[was], len);
    g.ringLen[was] = 0;
    lost = g.dropped;
    if (lost) {
        Rec r; r.n = 0;
        Rs(&r, "!! "); Rd(&r, lost); Rs(&r, " records were dropped: the ring was full");
        (void)AddAtomic(-lost, &g.dropped);
        Rput(&r);
    }
    g.lastFlush = TickCount();
    g.flushes++;
    g.inFlush = false;
}

static void MaybeFlush(void)
{
    SInt32 pend = g.ringLen[g.cur];
    if (pend <= 0) return;
    if (pend >= 48L * 1024 || TickCount() - g.lastFlush >= 120) Flush();
}

/* ------------------------------------------------------------------------------------------- the bookkeeping ---- */
static int Enter(int fn, UInt32 lr)
{
    int lv = (int)CurrentExecutionLevel();
    g.seq++;
    g.count[fn]++;
    if (lv >= 0 && lv < 8) g.levels[fn] |= (UInt8)(1u << lv);
    if (!g.firstLR[fn]) g.firstLR[fn] = lr;
    return lv;
}

static Boolean LogThis(int fn)           /* the policy for calls that are not per macroblock or per picture */
{
    UInt32 c = g.count[fn];
    return c <= kFullOther || c % 100 == 0;
}

static void LogCall(int fn, int lv, UInt32 lr, const long *a, int na, long ret)
{
    Rec r;
    Rhead(&r, fn, lv);
    Rargs(&r, a, na);
    Rs(&r, " @"); Rx(&r, lr, 8);
    Rs(&r, " -> "); Rd(&r, ret);
    Rput(&r);
}

static Boolean SanePtr(long p) { return (UInt32)p >= 0x3000 && !(p & 1); }
static Boolean WordPtr(long p) { return (UInt32)p >= 0x3000 && !(p & 3); }

static void LogRect(const char *what, const QRect *q)
{
    Rec r;
    r.n = 0;
    Rs(&r, "    "); Rs(&r, what); Rs(&r, " (t,l,b,r) = ");
    Rd(&r, q->t); Rc(&r, ','); Rd(&r, q->l); Rc(&r, ','); Rd(&r, q->b); Rc(&r, ','); Rd(&r, q->r);
    Rput(&r);
}

static Boolean ReadRect(long p, QRect *q)               /* a Rect the gadget passed: task level only */
{
    const short *s;
    if (CurrentExecutionLevel() != kTaskLevel || !SanePtr(p)) return false;
    s = (const short *)p;
    q->t = s[0]; q->l = s[1]; q->b = s[2]; q->r = s[3];
    return true;
}

/* ----------------------------------------------------------------------------- the capture (DIAG, QEMU only) ---- */
#ifdef ATI_IDCT_CAPTURE
static void Put32(UInt8 *p, UInt32 v) { p[0] = (UInt8)(v >> 24); p[1] = (UInt8)(v >> 16); p[2] = (UInt8)(v >> 8); p[3] = (UInt8)v; }

/* The capture file ("ATI IDCT Capture", host/replay.c reads it): records, each a tag, its payload's length in bytes,
 * then the payload (big-endian words, then raw bytes, padded to a word). Format 1:
 *   'VERS' 4 words   format 1, MC_W, MC_H, MC_NSTORES
 *   'PIC ' 7 words   StartList's r3..r8 (structure, type, dest, fwd, bwd, scan), then the call (F_ number)
 *   'MB  ' 24 bytes  call (F_), kind, McMacroblock's result (signed), flags (bit 0 dct_type, 1-2 dirs, 3-6 sel[0][0],
 *                    sel[0][1], sel[1][0], sel[1][1]), x, y (int16), mv[r][s][t] (8 x int16, field y already halved),
 *                    then the coefficient bytes exactly as the gadget wrote them
 *   'END ' none      EndList
 *   'SHOW' 3 words   ShowBuffer's r3, r4, then McCrcStore of that store (720 x height) as this library made it
 *   'OVLY' 12 words  SetupOverlay's src, dest, clip (t, l, b, r each); 'CROP' 4 words SetCropRect's; 'CLRB' none
 * Space is reserved with AddAtomic. Once a record does not fit, capEnd marks where the file ends (whole records only)
 * and nothing more is reserved, so capUsed cannot run on past the buffer. */
static UInt8 *CapRecord(UInt32 tag, UInt32 nWords, UInt32 nBytes)
{
    SInt32 need = (SInt32)(8 + 4 * nWords + ((nBytes + 3) & ~3UL)), old;
    UInt8 *p;
    if (!g.cap || g.capUsed >= g.capSize) return NULL;
    old = AddAtomic(need, &g.capUsed);
    if (old + need > g.capSize) { if (old < g.capEnd) g.capEnd = old; return NULL; }
    p = g.cap + old;
    Put32(p, tag);
    Put32(p + 4, 4 * nWords + nBytes);
    g.capRecords++;
    return p + 8;
}

static void CapWords(UInt32 tag, const long *w, int n)
{
    UInt8 *p = CapRecord(tag, (UInt32)n, 0);
    int i;
    if (p) for (i = 0; i < n; i++) Put32(p + 4 * i, (UInt32)w[i]);
}

static void Put16(UInt8 *p, int v) { p[0] = (UInt8)((unsigned)v >> 8); p[1] = (UInt8)v; }

static void CapMB(int fn, const McMB *m, int result, const UInt8 *coef, const UInt8 *end)
{
    UInt32 n = (UInt32)(end - coef);
    UInt8 *p = CapRecord('MB  ', 6, n);
    int r, s, t, k = 8;
    if (!p) return;
    p[0] = (UInt8)fn;
    p[1] = (UInt8)m->kind;
    p[2] = (UInt8)(SInt8)result;
    p[3] = (UInt8)((m->dctField ? 1 : 0) | (m->dirs & 3) << 1 | (m->sel[0][0] & 1) << 3 | (m->sel[0][1] & 1) << 4 |
                   (m->sel[1][0] & 1) << 5 | (m->sel[1][1] & 1) << 6);
    Put16(p + 4, m->x);
    Put16(p + 6, m->y);
    for (r = 0; r < 2; r++) for (s = 0; s < 2; s++) for (t = 0; t < 2; t++, k += 2) Put16(p + k, m->mv[r][s][t]);
    memcpy(p + 24, coef, n);
}

static void CapWrite(void)               /* TASK LEVEL ONLY: the whole capture so far, as one file (replaced) */
{
    FSSpec sp; short ref; long n; OSErr e;
    SInt32 len = g.capUsed < g.capEnd ? g.capUsed : g.capEnd;
    Rec r;
    if (!g.cap || len <= 0 || CurrentExecutionLevel() != kTaskLevel || !LogFolder()) return;
    if (len > g.capSize) len = g.capSize;
    e = FSMakeFSSpec(g.logVRef, g.logDir, "\p" kCapName, &sp);
    if (e == fnfErr) e = FSpCreate(&sp, 'IDCs', 'BINA', smSystemScript);
    if (e == noErr || e == dupFNErr) e = FSpOpenDF(&sp, fsRdWrPerm, &ref);
    if (e == noErr) {
        n = len;
        e = SetEOF(ref, 0);
        if (e == noErr) e = FSWrite(ref, &n, g.cap);
        (void)FSClose(ref);
        (void)FlushVol(NULL, g.logVRef);
    }
    g.capWrites++;
    r.n = 0;
    Rs(&r, "    capture: "); Rd(&r, len); Rs(&r, " bytes, "); Ru(&r, g.capRecords); Rs(&r, " records to \"" kCapName "\"");
    Rs(&r, g.capEnd < g.capSize ? " (FULL: later records lost)" : ""); Rs(&r, ", error "); Rd(&r, e);
    Rput(&r);
}
#define CAP(x) x
#else
#define CAP(x)
#endif

/* -------------------------------------------------------------------------------------------- the display ---- */
/* (InitTables, the YUV -> RGB tables and the pixel packing are draw_core.h's) */

/* the signature: red and blue odd, green even (in 16 bits, of the 5-bit fields) */
static Boolean Sig32(UInt32 p) { return (p & 0x010101UL) == 0x010001UL; }
static Boolean Sig16(UInt32 p) { return (p & 0x0421UL) == 0x0401UL; }

/* The GDevice the app registered (RegisterWithQS / Preflight): its frame buffer, depth, row bytes, place. Task level. */
static void ReadGDevice(void)
{
    GDHandle gd = g.gd;
    PixMapHandle pm;
    Rec r;
    g.dispOK = false;
    if (!gd || !SanePtr((long)gd) || !*gd) return;
    pm = (**gd).gdPMap;
    if (!pm || !*pm) return;
    g.fb = (UInt8 *)(**pm).baseAddr;
    g.fbRow = (long)((**pm).rowBytes & 0x3FFF);
    g.depth = (**pm).pixelSize;
    g.gdRect.t = (**gd).gdRect.top; g.gdRect.l = (**gd).gdRect.left;
    g.gdRect.b = (**gd).gdRect.bottom; g.gdRect.r = (**gd).gdRect.right;
    g.key = g.depth == 32 ? 0x001000UL : 0x0040UL;
    g.dispOK = g.fb && g.fbRow > 0 && (g.depth == 32 || g.depth == 16);
    r.n = 0;
    Rs(&r, "    screen: gdRefNum "); Rd(&r, (**gd).gdRefNum); Rs(&r, ", (t,l,b,r) = "); Rd(&r, g.gdRect.t); Rc(&r, ',');
    Rd(&r, g.gdRect.l); Rc(&r, ','); Rd(&r, g.gdRect.b); Rc(&r, ','); Rd(&r, g.gdRect.r); Rs(&r, ", ");
    Rd(&r, g.depth); Rs(&r, " bits, row bytes "); Rd(&r, g.fbRow); Rs(&r, ", frame buffer "); Rx(&r, (UInt32)g.fb, 8);
    Rs(&r, g.dispOK ? ": the software display draws here" : ": NOT drawable (16 or 32 bits only): no picture");
    Rput(&r);
}

static UInt32 Pix(const UInt8 *row, int x)
{
    return g.depth == 32 ? ((const volatile UInt32 *)row)[x] & 0xFFFFFFUL : ((const volatile UInt16 *)row)[x] & 0x7FFFUL;
}

/* The mask: for each dest row, the runs of pixels the app left in its key colour or that hold a pixel of this
 * library's (the signature). Read back from the screen: on the AlBook that is VRAM read by the CPU (24 MB/s, R3xxInfo
 * H7 in runs 4 and 5: ~50 ms for 640 x 480), so it is read at a geometry change and when the watch below finds the
 * screen changed, never per picture. A run of signature pixels alone shorter than kMinSigRun is someone else's pixels
 * that happen to fit the signature (1 colour in 8 does, though no grey can) and is left out. Then the letterbox (dest
 * less the picture's rect) is painted black, in the mask only. Below hardware interrupt level only (Show sees to it). */
static void BuildMask(void)
{
    int y, x, n;
    unsigned long long t0 = Now();
    g.maskPixels = g.maskKey = g.maskSig = g.maskSpeck = g.maskOverRows = 0;
    g.maskAll = false;
    for (y = 0; y < g.dh; y++) {
        const UInt8 *row = g.fb + (long)(g.dy + y) * g.fbRow;
        int in = 0, start = 0, hasKey = 0;
        n = 0;
        gOver[y] = 0;
        for (x = 0; x <= g.dw; x++) {                       /* x == dw closes a run still open */
            int key = 0, sig = 0;
            if (x < g.dw) {
                UInt32 p = Pix(row, g.dx + x);
                key = p == g.key;
                sig = !key && (g.depth == 32 ? Sig32(p) : Sig16(p));
                if (key) g.maskKey++;
                if (sig) g.maskSig++;
            }
            if (key || sig) {
                if (!in) { in = 1; start = x; hasKey = 0; }
                if (key) hasKey = 1;
            } else if (in) {
                in = 0;
                if (!hasKey && x - start < kMinSigRun) g.maskSpeck++;
                else if (n < kMaxRuns) {
                    gRuns[y][n][0] = (UInt16)start; gRuns[y][n][1] = (UInt16)x; n++;
                    g.maskPixels += (UInt32)(x - start);
                } else gOver[y] = 1;
            }
        }
        gNRuns[y] = (UInt8)n;
        if (gOver[y]) g.maskOverRows++;
    }
    if (g.maskPixels * 10 < (UInt32)g.dw * g.dh) {          /* not painted yet: draw it all */
        g.maskAll = true;
        for (y = 0; y < g.dh; y++) { gRuns[y][0][0] = 0; gRuns[y][0][1] = (UInt16)g.dw; gNRuns[y] = 1; gOver[y] = 0; }
    }
    g.maskUs = Us(Now() - t0);
    g.maskN++;
    /* the letterbox: black (with the signature), in the mask */
    for (y = 0; y < g.dh; y++) {
        int sy = g.dy + y, k;
        UInt8 *row = g.fb + (long)sy * g.fbRow;
        Boolean whole = sy < g.vy || sy >= g.vy + g.vh;
        for (k = 0; k < gNRuns[y]; k++) {
            int x0 = g.dx + gRuns[y][k][0], x1 = g.dx + gRuns[y][k][1];
            for (x = x0; x < x1; x++) {
                if (!whole && x >= g.vx && x < g.vx + g.vw) continue;
                if (g.depth == 32) ((UInt32 *)row)[x] = 0x010001UL;
                else ((UInt16 *)row)[x] = 0x0401;
            }
        }
    }
    memset(gBarSpu, 0, sizeof gBarSpu);      /* A: the bars are all black now; the next draw adds the subpicture's */
}

/* the last mask read, for the log: "P of M dest pixels drawable (...)" */
static void MaskLine(Rec *r)
{
    Ru(r, g.maskPixels); Rs(r, " of "); Ru(r, (UInt32)g.dw * g.dh); Rs(r, " dest pixels drawable (");
    Ru(r, g.maskKey); Rs(r, " key colour, "); Ru(r, g.maskSig); Rs(r, " this library's; ");
    Ru(r, g.maskSpeck); Rs(r, " short runs of the signature alone left out, "); Ru(r, g.maskOverRows);
    Rs(r, " rows over 8 runs)"); Rs(r, g.maskAll ? "; too few: ALL drawn" : ""); Rs(r, ", read in ");
    Ru(r, g.maskUs); Rs(r, " us");
}

static Boolean InMask(int y, int x)
{
    int k;
    for (k = 0; k < gNRuns[y]; k++) if (x >= gRuns[y][k][0] && x < gRuns[y][k][1]) return true;
    return false;
}

/* The watch, before each draw below hardware interrupt level: 1 pixel in kWatchStep x kWatchStep of dest (1,200 for
 * 640 x 480: ~0.2 ms of VRAM reads on the AlBook). It returns why the mask no longer fits the screen, or 0:
 *   1 the mask is "draw it all" and a tenth of the samples are the key colour: the app has painted its window. In
 *     QEMU (2026-12-18) SetupOverlay found the Viewer black, and the app painted its key after it;
 *   2 a key-colour sample outside the mask: the app repainted where something in front of it had been;
 *   3 a sample inside the mask that is neither the key colour nor this library's: something is in front now (the
 *     controller, an alert, another application's window).
 * Every pixel of a mask holds the key colour or the signature once BuildMask or a draw has been there (a draw covers
 * the picture's rect, BuildMask the letterbox), so a mask just read never trips it. */
static int Watch(void)
{
    int y, x, n = 0, keys = 0;
    for (y = kWatchStep / 2; y < g.dh; y += kWatchStep) {
        const UInt8 *row = g.fb + (long)(g.dy + y) * g.fbRow;
        for (x = kWatchStep / 2; x < g.dw; x += kWatchStep) {
            UInt32 p = Pix(row, g.dx + x);
            n++;
            if (p == g.key) {
                keys++;
                if (!g.maskAll && !gOver[y] && !InMask(y, x)) return 2;
            } else if (!g.maskAll && !(g.depth == 32 ? Sig32(p) : Sig16(p)) && InMask(y, x)) return 3;
        }
    }
    return g.maskAll && n && keys * 10 >= n ? 1 : 0;
}

/* The watch tripped: read the mask again (with the draw lock held, so no draw is using it) */
static void Rebuild(int why)
{
    BuildMask();
    g.watchWhy[why & 3]++;
    g.rebuildWait = kRebuildGap;
    if (g.maskUs > g.rebuildMax) g.rebuildMax = g.maskUs;
    if (g.watchLogged < kWatchLog) {
        Rec r;
        g.watchLogged++;
        r.n = 0;
        Rs(&r, "    mask read again at a draw, level "); Rd(&r, (long)CurrentExecutionLevel()); Rs(&r, " (");
        Rs(&r, why == 1 ? "the app's key colour has appeared" : why == 2 ? "key colour outside the mask" :
                          "something in front of the picture");
        Rs(&r, "), "); Ru(&r, Us(Now() - g.geoT) / 1000); Rs(&r, " ms after the last geometry change: ");
        MaskLine(&r);
        Rput(&r);
    }
}

/* SetupOverlay / SetCropRect / RegisterWithQS: the picture's place on the screen and the scaling tables, and A's
 * subpicture tables (task level). The arithmetic is draw_core.h's DcLayout (0.2d1's, moved). */
static void Geometry(void)
{
    QRect v = g.haveRects && g.clip.b > g.clip.t ? g.clip : g.dest;
    DcFrame f;
    int ok;
    Rec r;
    ReadGDevice();
    if (!g.dispOK || !g.haveRects) return;
    g.spuH = ((g.src.b - g.src.t) + 15) & ~15;              /* ATI 0x06FC4: the source height, rounded up to 16 */
    ok = DcLayout(&f, &g.gdRect, &g.dest, &v, &g.crop, g.spuH);
    g.dx = (short)f.dx; g.dy = (short)f.dy; g.dw = (short)f.dw; g.dh = (short)f.dh;
    g.vx = (short)f.vx; g.vy = (short)f.vy; g.vw = (short)f.vw; g.vh = (short)f.vh;
    if (!ok) return;
    r.n = 0;
    Rs(&r, "    geometry: dest "); Rd(&r, g.dw); Rc(&r, 'x'); Rd(&r, g.dh); Rs(&r, " at "); Rd(&r, g.dx); Rc(&r, ',');
    Rd(&r, g.dy); Rs(&r, ", picture "); Rd(&r, g.vw); Rc(&r, 'x'); Rd(&r, g.vh); Rs(&r, " at "); Rd(&r, g.vx);
    Rc(&r, ','); Rd(&r, g.vy); Rs(&r, " from crop "); Rd(&r, g.crop.r - g.crop.l); Rc(&r, 'x');
    Rd(&r, g.crop.b - g.crop.t); Rs(&r, " at "); Rd(&r, g.crop.l); Rc(&r, ','); Rd(&r, g.crop.t);
    Rs(&r, "; subpicture 720x"); Rd(&r, g.spuH); Rs(&r, " over the whole dest "); Rd(&r, g.dest.r - g.dest.l);
    Rc(&r, 'x'); Rd(&r, g.dest.b - g.dest.t); Rs(&r, " (ATI's mapping: SPU line y at ");
    Rd(&r, g.dest.t - g.gdRect.t); Rs(&r, " + y x "); Rd(&r, g.dest.b - g.dest.t); Rc(&r, '/'); Rd(&r, g.spuH);
    Rs(&r, ")");
    Rput(&r);
}

/* One store onto the screen, below hardware interrupt level, with the draw lock held (so the tables and rects cannot
 * change under it): draw_core.h's DcDraw, with a snapshot of the subpicture taken here. B: its visible runs are found
 * again first when anything they depend on has changed (spGen). The snapshot can be torn by a hardware-level call in
 * the middle of it: then spGen has moved on too, and the next draw is right again. */
static void Draw(int s)
{
    DcFrame f;
    DcSpu sp;
    const DcSpu *ps = NULL;
    f.fb = g.fb; f.fbRow = g.fbRow; f.depth = g.depth;
    f.dx = g.dx; f.dy = g.dy; f.dw = g.dw; f.dh = g.dh; f.vx = g.vx; f.vy = g.vy; f.vw = g.vw; f.vh = g.vh;
    if (g.spOn && g.spVisible && g.spHave && g.sub && g.subHeld) {
        SInt32 gen = g.spGen;
        sp.bm = (const UInt8 *)(g.subBase + (g.spBm ? kSubStride : 0));
        sp.x1 = g.spX1; sp.x2 = g.spX2; sp.y1 = g.spY1; sp.lines = g.spLines;
        sp.colour = g.spColour; sp.contrast = g.spContrast;
        sp.hli = g.spHli; sp.btColour = g.btColour; sp.btContrast = g.btContrast;
        sp.bx0 = g.btX0; sp.by0 = g.btY0; sp.bx1 = g.btX1; sp.by1 = g.btY1;
        sp.palY = g.palY; sp.palU = g.palU; sp.palV = g.palV;
        if (!g.spRunsValid || gen != g.spRunsGen) {
            unsigned long long t0 = Now();
            UInt32 us;
            DcSpuRuns(&sp);
            us = Us(Now() - t0);
            g.spRunsN++; g.spRunsSum += us;
            if (us > g.spRunsMax) g.spRunsMax = us;
            g.spRunsGen = gen;
            g.spRunsValid = true;
        }
        ps = &sp;
    }
    DcDraw(&f, gDec.y[s], gDec.cb[s], gDec.cr[s], ps);
}

/* The draw lock: held by a draw and by a geometry change (task level). Whoever finds it held sets drawAgain and leaves;
 * the holder, a draw, then draws the newest picture once more before letting go, and a geometry change is always
 * followed by a draw of its own. */
static Boolean Lock(void)
{
    if (AddAtomic(1, &g.drawing) == 0) return true;
    g.drawAgain = 1;
    (void)AddAtomic(-1, &g.drawing);
    return false;
}
static void Unlock(void) { (void)AddAtomic(-1, &g.drawing); }

/* Draw the last picture shown, now: below hardware interrupt level only (a frame is ~10 ms of stores to the screen). */
static void DrawNow(Boolean again)
{
    unsigned long long t0;
    UInt32 us;
    int s;
    SInt32 seq;
    if (!Lock()) return;
    do {
        g.drawAgain = 0;
        seq = g.spuSeq;                  /* D: the subpicture changes this draw will show */
        s = g.lastShown;
        if (s < 0 || s >= MC_NSTORES || !g.decOK) break;
        if (!g.overlayOn || !g.dispOK || !g.vw || !g.vh) { g.skipOff++; break; }
        if (*gLowTheMenu) { g.skipMenu++; break; }          /* a menu is down: leave the screen to it */
        if (g.rebuildWait) g.rebuildWait--;
        else {
            int why;
            t0 = Now();
            why = Watch();
            us = Us(Now() - t0);
            g.watchN++;
            g.watchSum += us;
            if (us > g.watchMax) g.watchMax = us;
            if (why) Rebuild(why);
        }
        t0 = Now();
        Draw(s);
        g.spuDone = seq;
        us = Us(Now() - t0);
        g.draws++;
        if (again) g.redraws++;
        g.drawSum += us;
        if (us > g.drawMax) g.drawMax = us;
        Hist(g.drawHist, us / 1000);
    } while (g.drawAgain);
    Unlock();
}

/* The secondary interrupt handler a hardware-level Show queues. Hardware interrupts stay enabled while it draws, so
 * the drawing never holds off the sound or anything else. As usb2-ehci's: the flag is cleared FIRST, so a ShowBuffer
 * that comes while this draws queues a fresh one, and lastShown is read only after the clear. */
static OSStatus DrawSIH(void *p1, void *p2)
{
    (void)p1; (void)p2;
    g.sihQueued = 0;
    g.sihDraws++;
    DrawNow(false);
    return noErr;
}

/* Show a store (s >= 0), or the last one again (s < 0): at hardware interrupt level by a secondary interrupt handler,
 * else at once. */
static void Show(int s, Boolean again)
{
    if (s >= 0 && s < MC_NSTORES) g.lastShown = s;
    if (CurrentExecutionLevel() == kHardwareInterruptLevel) {
        if (!g.sihQueued) {
            OSStatus e;
            g.sihQueued = 1;
            e = QueueSecondaryInterruptHandler(DrawSIH, NULL, NULL, NULL);
            if (e != noErr) { g.sihQueued = 0; g.sihFail++; }      /* the picture waits for the next ShowBuffer */
        }
        return;
    }
    DrawNow(again);
}

/* The second look after a geometry change. The app paints its key colour after SetupOverlay, and while it is paused
 * no ShowBuffer comes to draw over that: the Viewer would stay the key colour (dark green) until playback resumes.
 * So kRedrawMs after each geometry change the last picture is drawn once more, through the watch. Driver Services
 * calls the handler at secondary interrupt level. Armed and cancelled at task level only; LIBRARY_Close cancels it
 * first, before this code can go away (a timer that has fired has finished: secondary interrupt handlers all run
 * before task level resumes). */
static OSStatus RedrawTimer(void *p1, void *p2)
{
    (void)p1; (void)p2;
    g.timerArmed = 0;
    g.timerFires++;
    DrawNow(true);
    return noErr;
}

static void DisarmRedraw(void)
{
    AbsoluteTime left;
    OSStatus e;
    if (CurrentExecutionLevel() != kTaskLevel || !g.timerArmed) return;
    g.timerArmed = 0;
    e = CancelTimer(g.timer, &left);
    if (e == noErr) g.timerCancels++;
    else { g.timerCancelFail++; g.timerErr = e; }       /* it had fired between the test and the cancel: nothing left */
}

static void ArmRedraw(void)
{
    AbsoluteTime when;
    OSStatus e;
    if (CurrentExecutionLevel() != kTaskLevel) return;
    DisarmRedraw();
    when = AddDurationToAbsolute(kRedrawMs * durationMillisecond, UpTime());
    e = SetInterruptTimer(&when, RedrawTimer, NULL, &g.timer);
    if (e == noErr) { g.timerArmed = 1; g.timerSet++; }
    else { g.timerSetFail++; g.timerErr = e; }
}

/* D: the subpicture's own timer, beside the geometry one (a hover must not cancel the look after a geometry change).
 * Armed and cancelled at task level only, as that one; its handler runs at secondary interrupt level and draws the
 * last picture again only if no draw has started since the last subpicture change. */
static OSStatus SpuTimer(void *p1, void *p2)
{
    (void)p1; (void)p2;
    g.spuTimerArmed = 0;
    g.spuTimerFires++;
    if (g.spuDone != g.spuSeq) { g.spuTimerDraws++; DrawNow(true); }
    return noErr;
}

static void DisarmSpu(void)
{
    AbsoluteTime left;
    OSStatus e;
    if (CurrentExecutionLevel() != kTaskLevel || !g.spuTimerArmed) return;
    g.spuTimerArmed = 0;
    e = CancelTimer(g.spuTimer, &left);
    if (e != noErr) { g.timerCancelFail++; g.timerErr = e; }    /* it had fired: nothing left */
}

/* Set the subpicture's timer ms from now, unless one already set fires as soon or sooner (a stream of hovers must not
 * keep pushing the draw away). False if no timer could be set: the caller then draws at once, as 0.2d1 did. */
static Boolean ArmSpu(UInt32 ms)
{
    AbsoluteTime when;
    unsigned long long at;
    OSStatus e;
    if (CurrentExecutionLevel() != kTaskLevel) return false;
    when = AddDurationToAbsolute((Duration)ms * durationMillisecond, UpTime());
    at = ((unsigned long long)when.hi << 32) | when.lo;
    if (g.spuTimerArmed && g.spuTimerWhen <= at) return true;
    DisarmSpu();
    e = SetInterruptTimer(&when, SpuTimer, NULL, &g.spuTimer);
    if (e != noErr) { g.spuTimerFail++; g.timerErr = e; return false; }
    g.spuTimerWhen = at;
    g.spuTimerArmed = 1;
    return true;
}

static Boolean Flowing(void)             /* D: a ShowBuffer within the last kFlowMs */
{
    unsigned long long t = g.lastShowT, d;
    if (!t) return false;
    d = Now() - t;
    if (d >> 32) return false;           /* 2^32 time base ticks is minutes on any Mac; Us() would wrap past 71 */
    return Us(d) < kFlowMs * 1000UL;
}

/* D: something a subpicture draw shows has changed; runs: something its visible runs depend on (B) as well. At task
 * level (the app's calls: run 45's hovers) never a draw inside the call: while pictures are flowing the next picture's
 * draw shows it, with the timer kSpuSafeMs later in case none comes; while they are not, the timer draws it kSpuDrawMs
 * later, at secondary interrupt level. Below task level exactly as 0.2d1: Show, which at hardware level queues a
 * secondary interrupt handler to draw it. Run 45 had SetBtnHLI, SetSubPicDisplay and SubPicShow at hardware level too
 * (levels 41), and no timer can be set there: left to "the next picture", a change that came with a still menu's only
 * picture would never be drawn. So is a task-level change whose timer cannot be set: it is drawn at once, as 0.2d1.
 * The counts are bumped AFTER the caller changed the state, so a draw that sees the old count sees the new state too
 * or is followed by one that does. */
static void SpuChanged(Boolean runs)
{
    if (runs) (void)AddAtomic(1, &g.spGen);
    (void)AddAtomic(1, &g.spuSeq);
    if (CurrentExecutionLevel() != kTaskLevel) { g.spuBelow++; Show(-1, true); return; }
    if (Flowing()) {
        if (ArmSpu(kSpuSafeMs)) { g.spuDeferred++; return; }
    } else if (ArmSpu(kSpuDrawMs)) { g.spuTimed++; return; }
    g.spuAtOnce++;
    Show(-1, true);
}

/* ------------------------------------------------------------------------------------------ subpictures ---- */
/* SubPicShow: the unit's display control sequence number spDcsq (SubPicNew's r5) from the raw unit in out2, as ATI's
 * Execute_DCSQ runs it: SET_COLOR, SET_CONTR, SET_DAREA, start and stop. CHG_COLCON is skipped. */
static void RunDcsq(void)
{
    const UInt8 *u = (const UInt8 *)(g.subBase + kSubOut2);
    UInt32 size = ((UInt32)u[0] << 8) | u[1], off = ((UInt32)u[2] << 8) | u[3], p, i;
    if (size > kSpuMax || off + 4 > size) { g.spBadUnit++; return; }
    for (i = 0; i < (UInt32)g.spDcsq; i++) {                /* the n-th sequence: follow the next pointers */
        UInt32 next = ((UInt32)u[off + 2] << 8) | u[off + 3];
        if (next == off || next + 4 > size) { g.spBadUnit++; return; }
        off = next;
    }
    for (p = off + 4; p < size;) {
        UInt8 c = u[p];
        if (c == 0xFF) break;
        if (c <= 2) { if (c == 2) g.spVisible = false; else g.spVisible = true; p += 1; }
        else if (c == 3 && p + 3 <= size) { g.spColour = (UInt16)((u[p + 1] << 8) | u[p + 2]); p += 3; }
        else if (c == 4 && p + 3 <= size) { g.spContrast = (UInt16)((u[p + 1] << 8) | u[p + 2]); p += 3; }
        else if (c == 5 && p + 7 <= size) {
            const UInt8 *a = u + p + 1;
            g.spX1 = (a[0] << 4) | (a[1] >> 4); g.spX2 = ((a[1] & 15) << 8) | a[2];
            g.spY1 = (a[3] << 4) | (a[4] >> 4); g.spY2 = ((a[4] & 15) << 8) | a[5];
            p += 7;
        } else if (c == 6 && p + 5 <= size) p += 5;
        else if (c == 7 && p + 3 <= size) p += 1 + (((UInt32)u[p + 1] << 8) | u[p + 2]);
        else { g.spBadUnit++; break; }
    }
}

/* --------------------------------------------------------------------------------------- the macroblock calls ---- */
static void Vec(int *mv, long p)         /* p -> mv[2] (x, y) */
{
    if (!WordPtr(p)) { g.mvBadPtr++; return; }
    mv[0] = (int)((const SInt32 *)p)[0];
    mv[1] = (int)((const SInt32 *)p)[1];
}

/* p -> ptr[2] -> mv[2] each: direction s's top and bottom field vectors. As ATI's code does, y is halved IN PLACE in the
 * gadget's storage (srawi, stw back: frame units to field half pels), and the halved value is the one used. */
static void FieldVecs(McMB *m, int s, long p)
{
    int r;
    if (!WordPtr(p)) { g.mvBadPtr++; return; }
    for (r = 0; r < 2; r++) {
        long q = ((const long *)p)[r];
        SInt32 *v;
        if (!WordPtr(q)) { g.mvBadPtr++; continue; }
        v = (SInt32 *)q;
        if (v[1] & 1) g.fieldMvOddIn++;      /* a y that was not even on the way in: halved twice? (never, so far) */
        v[1] = v[1] >> 1;
        m->mv[r][s][0] = (int)v[0];
        m->mv[r][s][1] = (int)v[1];
    }
}

static int Sel(long p, int i)
{
    if (!WordPtr(p)) { g.mvBadPtr++; return 0; }
    return (int)((const SInt32 *)p)[i] & 1;
}

/* The macroblock's place, kind and vectors, read where ATI's MList code reads them (read 2026-12-18): r4 x, r5 y, r6
 * dct_type; FrameOneWay*: r8 byte dir (0 forward), r9 the vector(s), r10 the selects at [dir], [dir + 2];
 * FrameTwoWayFrame: r8 forward, r9 backward; FrameTwoWayField: r8, r9 the field vectors, r10 sel[4]. */
static void ReadMB(int fn, long a4, long a5, long a6, long a8, long a9, long a10)
{
    McMB *m = &g.mb;
    int dir = (a8 & 0xFF) ? 1 : 0;
    memset(m, 0, sizeof *m);
    m->x = (int)a4;
    m->y = (int)a5;
    m->dctField = (a6 & 0xFF) != 0;
    switch (fn) {
    case F_FrameIntra: m->kind = MC_FRAME_INTRA; break;
    case F_FrameOneWayFrameMotion: m->kind = MC_FRAME_FRAME; m->dirs = 1 << dir; Vec(m->mv[0][dir], a9); break;
    case F_FrameTwoWayFrameMotion:
        m->kind = MC_FRAME_FRAME; m->dirs = 3; Vec(m->mv[0][0], a8); Vec(m->mv[0][1], a9);
        break;
    case F_FrameOneWayFieldMotion:
        m->kind = MC_FRAME_FIELD; m->dirs = 1 << dir;
        m->sel[0][dir] = Sel(a10, dir); m->sel[1][dir] = Sel(a10, dir + 2);
        FieldVecs(m, dir, a9);
        break;
    case F_FrameTwoWayFieldMotion:
        m->kind = MC_FRAME_FIELD; m->dirs = 3;
        m->sel[0][0] = Sel(a10, 0); m->sel[0][1] = Sel(a10, 1); m->sel[1][0] = Sel(a10, 2); m->sel[1][1] = Sel(a10, 3);
        FieldVecs(m, 0, a8);
        FieldVecs(m, 1, a9);
        break;
    default: m->kind = MC_FIELD_PICTURE; break;            /* MListField*: counted, not reconstructed */
    }
}

static long MBCall(int fn, UInt32 lr, ARGS)
{
    UInt8 *p = (UInt8 *)a3;
    UInt32 *h;
    (void)Enter(fn, lr);
    if (p < gList || p >= gList + kListSize) { g.listOutside++; p = gList; }   /* never write outside gList */
    if (g.mbData) g.mbNoEnd++;
    if (p + kListGuard > gList + kListSize) { p = gList; g.wraps++; }
    h = (UInt32 *)p;
    h[0] = 0x4D420000UL | (UInt32)fn;
    h[1] = (UInt32)a4; h[2] = (UInt32)a5; h[3] = (UInt32)a6; h[4] = (UInt32)a7;
    h[5] = (UInt32)a8; h[6] = (UInt32)a9; h[7] = (UInt32)a10;
    ReadMB(fn, a4, a5, a6, a8, a9, a10);
    g.mbByFn[fn]++;
    g.mbData = p + kHdrBytes;
    return (long)g.mbData;
}

long MListFrameIntra(ARGS)             { return MBCall(F_FrameIntra, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFrameOneWayFieldMotion(ARGS) { return MBCall(F_FrameOneWayFieldMotion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFrameOneWayFrameMotion(ARGS) { return MBCall(F_FrameOneWayFrameMotion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFrameTwoWayFieldMotion(ARGS) { return MBCall(F_FrameTwoWayFieldMotion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFrameTwoWayFrameMotion(ARGS) { return MBCall(F_FrameTwoWayFrameMotion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFieldIntra(ARGS)             { return MBCall(F_FieldIntra, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFieldOneWay16X8Motion(ARGS)  { return MBCall(F_FieldOneWay16X8Motion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFieldOneWayFieldMotion(ARGS) { return MBCall(F_FieldOneWayFieldMotion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFieldTwoWay16X8Motion(ARGS)  { return MBCall(F_FieldTwoWay16X8Motion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MListFieldTwoWayFieldMotion(ARGS) { return MBCall(F_FieldTwoWayFieldMotion, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }

long MListBlockEnd(ARGS)
{
    UInt32 lr = LR();
    UInt8 *end = (UInt8 *)a3;
    (void)Enter(F_BlockEnd, lr);
    if (!g.mbData) g.endNoMB++;                             /* coefficients with no macroblock call before them */
    else if (end < g.mbData || end > gList + kListSize) g.endBad++;
    else if (g.decOK) {
        unsigned long long t = Now();
        int res = McMacroblock(&gDec, &g.mb, g.mbData, end);
        g.picDec += Now() - t;
        CAP(CapMB((int)(((UInt32 *)(g.mbData - kHdrBytes))[0] & 0xFF), &g.mb, res, g.mbData, end));
        (void)res;                       /* every failure is counted inside McMacroblock (gDec.st); only DIAG records it */
    }
    g.mbData = NULL;
    return a3;
}

/* ------------------------------------------------------------------------------------------ the picture calls ---- */
static int StoreIdx(long a) { int s = (int)(a & 0xFF); return s < MC_NSTORES ? s : -1; }
static Boolean PicLogged(UInt32 n) { return n <= kFullPic || n % 300 == 0; }

static long Start(int fn, UInt32 lr, ARGS)
{
    int lv = Enter(fn, lr);
    if (g.inPicture) g.startNoEnd++;
    if (g.mbData) g.mbNoEnd++;
    g.mbData = NULL;
    McStartPicture(&gDec, (int)a3, (int)a4, StoreIdx(a5), StoreIdx(a6), StoreIdx(a7), a8 != 0);
    if (fn == F_StartListSyntheticP) g.synthPictures++;
    g.structHist[(UInt32)a3 <= 3 ? a3 : 0]++;               /* 1 top field, 2 bottom field, 3 frame */
    g.typeHist[(UInt32)a4 <= 3 ? a4 : 0]++;                 /* 1 I, 2 P, 3 B */
    g.scanHist[(UInt32)a8 <= 1 ? a8 : 2]++;                 /* 0 zig-zag, 1 alternate */
    g.inPicture = true;
    g.picDec = 0;
    if (PicLogged(g.pictures + 1)) {
        long a[6]; a[0] = a3; a[1] = a4; a[2] = a5; a[3] = a6; a[4] = a7; a[5] = a8;
        LogCall(fn, lv, lr, a, 6, (long)gList);
    }
    CAP({ long w[7]; w[0] = a3; w[1] = a4; w[2] = a5; w[3] = a6; w[4] = a7; w[5] = a8; w[6] = fn; CapWords('PIC ', w, 7); });
    g.picT0 = Now();
    return (long)gList;
}

long MCAM_StartList(ARGS)           { return Start(F_StartList, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_StartListSyntheticP(ARGS) { return Start(F_StartListSyntheticP, LR(), a3, a4, a5, a6, a7, a8, a9, a10); }

long MCAM_EndList(ARGS)
{
    unsigned long long now = Now();
    UInt32 lr = LR(), picUs = 0, decUs, gapUs = 0;
    int lv = Enter(F_EndList, lr);
    if (!g.inPicture) g.endNoStart++;
    if (g.mbData) { g.mbNoEnd++; g.mbData = NULL; }
    g.pictures++;
    decUs = Us(g.picDec);
    if (g.inPicture) {
        picUs = Us(now - g.picT0);
        g.picN++; g.picSum += picUs; g.decSum += decUs;
        if (picUs > g.picMax) g.picMax = picUs;
        if (decUs > g.decMax) g.decMax = decUs;
        Hist(g.picHist, picUs / 1000);
        Hist(g.decHist, decUs / 1000);
    }
    if (g.lastEnd) {
        gapUs = Us(now - g.lastEnd);
        if (gapUs > g.gapMax) g.gapMax = gapUs;
        Hist(g.gapHist, gapUs / 1000);
    }
    if (PicLogged(g.pictures)) {
        Rec r;
        Rhead(&r, F_EndList, lv);
        Rs(&r, " picture "); Ru(&r, g.pictures); Rs(&r, " type "); Rd(&r, gDec.type); Rs(&r, " into ");
        Rd(&r, gDec.dest); Rs(&r, ": "); Ru(&r, picUs); Rs(&r, " us from StartList, "); Ru(&r, decUs);
        Rs(&r, " of them reconstructing; "); Ru(&r, gapUs); Rs(&r, " us since the last @"); Rx(&r, lr, 8);
        Rput(&r);
    }
    CAP(CapWords('END ', NULL, 0));
    g.lastEnd = now;
    g.inPicture = false;
    MaybeFlush();
    return 0;
}

long MCAM_ShowBuffer(ARGS)
{
    UInt32 lr = LR();
    int lv = Enter(F_ShowBuffer, lr), s = StoreIdx(a3);
    g.shows++;
    g.lastShowT = Now();                 /* D: pictures are flowing */
    if (s >= 0) g.lastShown = s;
    if (PicLogged(g.count[F_ShowBuffer])) { long a[2]; a[0] = a3; a[1] = a4; LogCall(F_ShowBuffer, lv, lr, a, 2, 0); }
    CAP({ long w[3]; w[0] = a3; w[1] = a4; w[2] = g.decOK ? (long)McCrcStore(&gDec, s, gDec.width, gDec.height) : 0;
          CapWords('SHOW', w, 3); });
    if (s >= 0) Show(s, false);
    MaybeFlush();
    return 0;
}

/* ------------------------------------------------------------------------------------------ everything else ---- */
/* The common shape (the probe's): count, log r3..r10 under the LogThis policy, return what the gadget needs. */
static long Other(int fn, UInt32 lr, long ret, ARGS)
{
    int lv = Enter(fn, lr);
    if (LogThis(fn)) {
        long a[8];
        a[0] = a3; a[1] = a4; a[2] = a5; a[3] = a6; a[4] = a7; a[5] = a8; a[6] = a9; a[7] = a10;
        LogCall(fn, lv, lr, a, 8, ret);
    }
    MaybeFlush();
    return ret;
}

static void Summary(const char *why);

long MCAM_GetBlitStatus(ARGS)    { return Other(F_GetBlitStatus, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long TMPGetLumaPlane(ARGS)       { return Other(F_TMPGetLumaPlane, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_AllocVRAM(ARGS)        { return Other(F_AllocVRAM, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_FreeVRAM(ARGS)         { return Other(F_FreeVRAM, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_FreeBufPtrs(ARGS)      { return Other(F_FreeBufPtrs, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_ChipHasAdaptiveDeinterlace(ARGS) { return Other(F_ChipHasAdaptiveDeinterlace, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_GetAdaptiveDeinterlace(ARGS)     { return Other(F_GetAdaptiveDeinterlace, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }
long MCAM_SetAdaptiveDeinterlace(ARGS)     { return Other(F_SetAdaptiveDeinterlace, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10); }

static void TakeGDevice(long a3)         /* RegisterWithQS / Preflight: r3 is the screen's GDHandle (task level) */
{
    if (CurrentExecutionLevel() != kTaskLevel || !SanePtr(a3)) return;
    if (!Lock()) { g.geoBusy++; return; }
    g.gd = (GDHandle)a3;
    Geometry();                          /* the screen may have changed under rects already set */
    Unlock();
}

long MCAM_Preflight(ARGS)
{
    long ret = Other(F_Preflight, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    TakeGDevice(a3);
    return ret;
}

long MCAM_RegisterWithQS(ARGS)
{
    long ret = Other(F_RegisterWithQS, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    TakeGDevice(a3);
    return ret;
}

long MCAM_UnregisterWithQS(ARGS)
{
    long ret = Other(F_UnregisterWithQS, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    Summary("MCAM_UnregisterWithQS");
    return ret;
}

long MCAM_ClearBuffers(ARGS)             /* black stores (ATI clears its surfaces): before playback starts */
{
    long ret = Other(F_ClearBuffers, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    int s;
    if (g.decOK) for (s = 0; s < MC_NSTORES; s++) McClearStore(&gDec, s);
    CAP(CapWords('CLRB', NULL, 0));
    return ret;
}

long MCAM_CloseOverlay(ARGS)
{
    long ret = Other(F_CloseOverlay, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    g.overlayOn = false;
    DisarmRedraw();
    DisarmSpu();
    return ret;
}

/* SetupOverlay(src, dest, clip or NULL, flag): as ATI's, the crop goes back to the whole source (SetCropRect then
 * narrows it); the app calls this after each repaint of its window, so the mask is rebuilt and the last picture drawn
 * again (ATI's overlay kept showing it by itself). */
long MCAM_SetupOverlay(ARGS)
{
    long ret = Other(F_SetupOverlay, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    QRect s, d, c;
    if (ReadRect(a3, &s) && ReadRect(a4, &d)) {
        if (!a5 || !ReadRect(a5, &c)) c = d;
        if (LogThis(F_SetupOverlay)) { LogRect("src", &s); LogRect("dest", &d); LogRect("clip", &c); }
        if (!Lock()) { g.geoBusy++; return ret; }       /* never, at task level: counted if it ever is */
        g.src = s; g.dest = d; g.clip = c; g.crop = s;
        g.haveRects = true;
        McSetSize(&gDec, s.r - s.l, s.b - s.t);
        Geometry();
        g.overlayOn = true;
        g.geoT = Now();
        g.rebuildWait = 0;
        if (g.dispOK && g.dw && g.dh) BuildMask();
        Unlock();
        if (g.dispOK && g.dw && g.dh) {
            Rec r;
            r.n = 0;
            Rs(&r, "    mask: "); MaskLine(&r);
            Rput(&r);
        }
        CAP({ long w[12]; w[0] = s.t; w[1] = s.l; w[2] = s.b; w[3] = s.r; w[4] = d.t; w[5] = d.l; w[6] = d.b;
              w[7] = d.r; w[8] = c.t; w[9] = c.l; w[10] = c.b; w[11] = c.r; CapWords('OVLY', w, 12); });
        Show(-1, true);
        ArmRedraw();
    }
    return ret;
}

long MCAM_SetCropRect(ARGS)
{
    long ret = Other(F_SetCropRect, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    QRect c;
    if (ReadRect(a3, &c) && c.r > c.l && c.b > c.t) {
        if (LogThis(F_SetCropRect)) LogRect("crop", &c);
        if (!Lock()) { g.geoBusy++; return ret; }
        g.crop = c;
        Geometry();
        g.geoT = Now();
        Unlock();
        CAP({ long w[4]; w[0] = c.t; w[1] = c.l; w[2] = c.b; w[3] = c.r; CapWords('CROP', w, 4); });
        Show(-1, true);
        ArmRedraw();
    }
    return ret;
}

long MCAM_GetKeyColor(ARGS)
{
    long ret = a3 == 8 ? 0xEA : a3 == 32 ? 0x1000 : 0x40;    /* ATI's values: 16 bits and anything else get 0x40 */
    return Other(F_GetKeyColor, LR(), ret, a3, a4, a5, a6, a7, a8, a9, a10);
}

long MCAM_InitBufPtrs(ARGS)
{
    UInt32 lr = LR();
    /* ATI allocates here, in the application heap. This allocates once and keeps it (FreeBufPtrs leaves it), so a
     * buffer the gadget still points at is never freed under it; held, since the display reads it at any level. */
    if (!g.sub && CurrentExecutionLevel() == kTaskLevel) {
        g.sub = NewPtrClear(kSubBytes);
        if (g.sub) {
            g.subBase = ((UInt32)g.sub + 31) & ~31UL;
            g.subHeld = HoldMemory(g.sub, kSubBytes) == noErr;
        }
    }
    return Other(F_InitBufPtrs, lr, g.sub ? 0 : -108, a3, a4, a5, a6, a7, a8, a9, a10);
}

long MCAM_GetBufPtrs(ARGS)
{
    UInt32 lr = LR();
    long ret = 0;
    if (g.sub && SanePtr(a3) && SanePtr(a4)) {
        ((UInt32 *)a3)[0] = g.subBase;
        ((UInt32 *)a3)[1] = g.subBase + kSubStride;
        *(UInt32 *)a4 = g.subBase + kSubOut2;
        ret = 1;
    }
    return Other(F_GetBufPtrs, lr, ret, a3, a4, a5, a6, a7, a8, a9, a10);
}

long MCAM_SubPicSetPalette(ARGS)         /* 16 words 00 Y Cr Cb (ATI's SetR128Palette reads exactly these) */
{
    long ret = Other(F_SubPicSetPalette, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    int i;
    if (SanePtr(a3))
        for (i = 0; i < 16; i++) {
            const UInt8 *p = (const UInt8 *)a3 + 4 * i;
            g.palY[i] = p[1]; g.palV[i] = p[2]; g.palU[i] = p[3];
        }
    return ret;
}

long MCAM_SubPicButton(ARGS)             /* (colours << 16 | contrasts, x0 << 16 | y0, x1 << 16 | y1) */
{
    long ret = Other(F_SubPicButton, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    g.btColour = (UInt16)((UInt32)a3 >> 16);
    g.btContrast = (UInt16)a3;
    g.btX0 = (int)((UInt32)a4 >> 16); g.btY0 = (int)(a4 & 0xFFFF);
    g.btX1 = (int)((UInt32)a5 >> 16); g.btY1 = (int)(a5 & 0xFFFF);
    if (g.spHli) SpuChanged(true);       /* D; with the highlight off the button shows nothing (SetBtnHLI bumps B) */
    return ret;
}

long MCAM_SetBtnHLI(ARGS)
{
    long ret = Other(F_SetBtnHLI, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    g.spHli = a3 != 0;
    SpuChanged(true);
    return ret;
}

long MCAM_SetSubPicDisplay(ARGS)
{
    long ret = Other(F_SetSubPicDisplay, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    Boolean was = g.spOn;
    g.spOn = a3 != 0;
    if (was != g.spOn) SpuChanged(false);
    return ret;
}

/* SubPicNew(lines, flags, dcsq, r6): flags bit 1 says the gadget wrote a bitmap of `lines` lines into the current
 * buffer; the index flips (only then, as ATI's) and the new one is returned. SubPicShow commits it. */
long MCAM_SubPicNew(ARGS)
{
    UInt32 lr = LR();
    if (a4 & 2) {
        g.spPendBm = g.subIdx;
        g.spPendLines = (int)((UInt32)a3 > kSubLines ? kSubLines : (UInt32)a3);
        g.spPending = true;
        g.subIdx ^= 1;
    }
    g.spDcsq = (int)(a5 & 0xFF);
    return Other(F_SubPicNew, lr, g.subIdx, a3, a4, a5, a6, a7, a8, a9, a10);
}

long MCAM_SubPicShow(ARGS)
{
    long ret = Other(F_SubPicShow, LR(), 0, a3, a4, a5, a6, a7, a8, a9, a10);
    if (g.sub && g.subHeld) {
        if (g.spPending) { g.spBm = g.spPendBm; g.spLines = g.spPendLines; g.spPending = false; g.spHave = true; }
        RunDcsq();
        g.spShows++;
        SpuChanged(true);
    }
    return ret;
}

/* ---------------------------------------------------------------------------------------- the summary ---- */
static void HistLine(const char *what, const UInt32 *h)    /* the nonzero buckets as bucket x count */
{
    Rec r; int i, k = 0;
    r.n = 0;
    Rs(&r, "  "); Rs(&r, what); Rc(&r, ':');
    for (i = 0; i < kHist; i++) {
        if (!h[i]) continue;
        if (k && k % 20 == 0) { Rput(&r); r.n = 0; Rs(&r, "    "); }
        Rc(&r, ' '); Rd(&r, i); Rc(&r, 'x'); Ru(&r, h[i]);
        k++;
    }
    if (!k) Rs(&r, " none");
    Rput(&r);
}

static void Summary(const char *why)     /* the totals, then a flush (which happens only at task level) */
{
    Rec r; int i;
    const McStats *st = &gDec.st;
    r.n = 0;
    Rs(&r, "--- summary at "); Rs(&r, why); Rs(&r, " (t"); Ru(&r, TickCount()); Rs(&r, "): "); Ru(&r, g.seq);
    Rs(&r, " calls, "); Ru(&r, g.pictures); Rs(&r, " pictures ("); Ru(&r, g.synthPictures); Rs(&r, " synthetic P)");
    Rput(&r);
    for (i = 0; i < F_COUNT; i++) {
        if (!g.count[i]) continue;
        r.n = 0;
        Rs(&r, "  "); Rs(&r, kName[i]); Rs(&r, " x"); Ru(&r, g.count[i]);
        Rs(&r, ", levels "); Rx(&r, g.levels[i], 2); Rs(&r, ", first @"); Rx(&r, g.firstLR[i], 8);
        Rput(&r);
    }
    r.n = 0;
    Rs(&r, "  pictures by structure (1 top, 2 bottom, 3 frame, 0 other):");
    for (i = 0; i < 4; i++) { Rc(&r, ' '); Rd(&r, i); Rc(&r, '='); Ru(&r, g.structHist[i]); }
    Rs(&r, "; by type (1 I, 2 P, 3 B):");
    for (i = 0; i < 4; i++) { Rc(&r, ' '); Rd(&r, i); Rc(&r, '='); Ru(&r, g.typeHist[i]); }
    Rs(&r, "; scan (zig-zag, alternate, other):");
    for (i = 0; i < 3; i++) { Rc(&r, ' '); Ru(&r, g.scanHist[i]); }
    Rput(&r);
    r.n = 0;
    Rs(&r, "  reconstruction: "); Ru(&r, st->mbs); Rs(&r, " macroblocks ("); Ru(&r, st->intra); Rs(&r, " intra, ");
    Ru(&r, st->fieldMBs); Rs(&r, " of field pictures NOT reconstructed); blocks "); Ru(&r, st->blocksCoded);
    Rs(&r, " coded, "); Ru(&r, st->blocksEmpty); Rs(&r, " empty; level sums odd "); Ru(&r, st->parityOdd);
    Rs(&r, ", even "); Ru(&r, st->parityEven);
    Rput(&r);
    r.n = 0;
    Rs(&r, "  checks: parse errors "); Ru(&r, st->parseErrors); Rs(&r, ", length mismatches "); Ru(&r, st->lengthMismatch);
    Rs(&r, ", levels past 63 "); Ru(&r, st->posOver); Rs(&r, ", missing references "); Ru(&r, st->refMissing);
    Rs(&r, ", clamped reads "); Ru(&r, st->clamps); Rs(&r, ", bad vector pointers "); Ru(&r, g.mvBadPtr);
    Rs(&r, ", odd field y on entry "); Ru(&r, g.fieldMvOddIn); Rs(&r, ", MB without BlockEnd "); Ru(&r, g.mbNoEnd);
    Rs(&r, ", BlockEnd without MB "); Ru(&r, g.endNoMB); Rs(&r, ", bad BlockEnd "); Ru(&r, g.endBad);
    Rs(&r, ", list outside "); Ru(&r, g.listOutside); Rs(&r, ", wraps "); Ru(&r, g.wraps);
    Rs(&r, ", Start without End "); Ru(&r, g.startNoEnd); Rs(&r, ", End without Start "); Ru(&r, g.endNoStart);
    Rput(&r);
    r.n = 0;
    Rs(&r, "  time per picture: StartList to EndList mean "); Ru(&r, g.picN ? g.picSum / g.picN : 0);
    Rs(&r, " us (max "); Ru(&r, g.picMax); Rs(&r, "), reconstructing mean "); Ru(&r, g.picN ? g.decSum / g.picN : 0);
    Rs(&r, " us (max "); Ru(&r, g.decMax); Rs(&r, "); drawing mean "); Ru(&r, g.draws ? g.drawSum / g.draws : 0);
    Rs(&r, " us (max "); Ru(&r, g.drawMax); Rs(&r, "); the longest gap between pictures "); Ru(&r, g.gapMax);
    Rs(&r, " us");
    Rput(&r);
    HistLine("StartList to EndList, ms (bucket x pictures)", g.picHist);
    HistLine("reconstructing, ms", g.decHist);
    HistLine("drawing, ms", g.drawHist);
    HistLine("interval between EndLists, ms", g.gapHist);
    r.n = 0;
    Rs(&r, "  display: "); Ru(&r, g.shows); Rs(&r, " ShowBuffer calls, "); Ru(&r, g.draws); Rs(&r, " draws (");
    Ru(&r, g.redraws); Rs(&r, " redraws), skipped "); Ru(&r, g.skipMenu); Rs(&r, " for a menu, "); Ru(&r, g.skipOff);
    Rs(&r, " with no overlay or screen; "); Ru(&r, g.maskN); Rs(&r, " masks read; subpictures shown "); Ru(&r, g.spShows);
    Rs(&r, ", bad units "); Ru(&r, g.spBadUnit);
    Rput(&r);
    r.n = 0;
    Rs(&r, "  drawing below hardware level: "); Ru(&r, g.sihDraws); Rs(&r, " secondary interrupt draws, ");
    Ru(&r, g.sihFail); Rs(&r, " not queued; geometry changes refused "); Ru(&r, g.geoBusy);
    Rput(&r);
    r.n = 0;
    Rs(&r, "  mask watch: "); Ru(&r, g.watchN); Rs(&r, " looks (mean "); Ru(&r, g.watchN ? g.watchSum / g.watchN : 0);
    Rs(&r, " us, max "); Ru(&r, g.watchMax); Rs(&r, " us); read again for the app's key colour "); Ru(&r, g.watchWhy[1]);
    Rs(&r, ", key colour outside the mask "); Ru(&r, g.watchWhy[2]); Rs(&r, ", something in front ");
    Ru(&r, g.watchWhy[3]); Rs(&r, " (the longest read "); Ru(&r, g.rebuildMax); Rs(&r, " us); the timer after a geometry change: set ");
    Ru(&r, g.timerSet); Rs(&r, ", fired "); Ru(&r, g.timerFires); Rs(&r, ", cancelled "); Ru(&r, g.timerCancels);
    Rs(&r, ", not set "); Ru(&r, g.timerSetFail); Rs(&r, ", cancel refused "); Ru(&r, g.timerCancelFail);
    Rs(&r, " (last error "); Rd(&r, (long)g.timerErr); Rs(&r, ")");
    Rput(&r);
    r.n = 0;
    Rs(&r, "  draw work: source rows converted "); Ru(&r, gDcStats.rowsConverted); Rs(&r, ", reused ");
    Ru(&r, gDcStats.rowsReused); Rs(&r, " (C); subpicture pixels drawn "); Ru(&r, gDcStats.spuPixels);
    Rs(&r, ", bar rows drawn "); Ru(&r, gDcStats.barRows); Rs(&r, " (A); visible runs found "); Ru(&r, g.spRunsN);
    Rs(&r, " times, mean "); Ru(&r, g.spRunsN ? g.spRunsSum / g.spRunsN : 0); Rs(&r, " us, max ");
    Ru(&r, g.spRunsMax); Rs(&r, " us (B)");
    Rput(&r);
    r.n = 0;
    Rs(&r, "  subpicture changes (D): "); Ru(&r, (UInt32)g.spuSeq); Rs(&r, "; at task level left to the next picture ");
    Ru(&r, g.spuDeferred); Rs(&r, ", to the "); Rd(&r, kSpuDrawMs); Rs(&r, " ms timer "); Ru(&r, g.spuTimed);
    Rs(&r, ", drawn at once (no timer) "); Ru(&r, g.spuAtOnce); Rs(&r, "; below task level, as 0.2d1 ");
    Ru(&r, g.spuBelow); Rs(&r, "; the timer fired "); Ru(&r, g.spuTimerFires); Rs(&r, " times and drew ");
    Ru(&r, g.spuTimerDraws); Rs(&r, ", not set "); Ru(&r, g.spuTimerFail);
    Rput(&r);
    Flush();
}

/* ---------------------------------------------------------------------------------- load and unload (CFM) ---- */
static void LogGadgetFile(void)          /* which "DVD Navigation Manager ATI" loaded this, from the catalog */
{
    short vRef; long dir; FSSpec sp; CInfoPBRec pb; Rec r; OSErr e;
    r.n = 0;
    Rs(&r, "    " kGadgetName " in Extensions: ");
    e = FindFolder(kOnSystemDisk, kExtensionFolderType, kDontCreateFolder, &vRef, &dir);
    if (e == noErr) e = FSMakeFSSpec(vRef, dir, "\p" kGadgetName, &sp);
    if (e == noErr) {
        memset(&pb, 0, sizeof pb);
        pb.hFileInfo.ioNamePtr = sp.name;
        pb.hFileInfo.ioVRefNum = sp.vRefNum;
        pb.hFileInfo.ioDirID = sp.parID;
        e = PBGetCatInfoSync(&pb);
    }
    if (e != noErr) { Rs(&r, "not read, error "); Rd(&r, e); }
    else {
        Rs(&r, "data fork "); Ru(&r, (UInt32)pb.hFileInfo.ioFlLgLen); Rs(&r, " bytes, resource fork ");
        Ru(&r, (UInt32)pb.hFileInfo.ioFlRLgLen); Rs(&r, " bytes, modified "); Ru(&r, pb.hFileInfo.ioFlMdDat);
        Rs(&r, " (seconds since 1904)");
    }
    Rput(&r);
}

/* patch-pef-initterm.py points the fragment's init routine at LIBRARY_Init and its term routine at LIBRARY_Close.
 * Both run at task level (CFM loads and unloads at task level); both are also exported, as ATI's are. */
long LIBRARY_Init(ARGS)
{
    UInt32 lr = LR();
    Rec r;
    Boolean first = !g.ring[0];
    if (first) {
        g.ring[0] = NewPtrSysClear(2 * kRingSize);
        if (!g.ring[0]) g.ring[0] = NewPtrClear(2 * kRingSize);
        if (g.ring[0]) {
            g.ring[1] = g.ring[0] + kRingSize;
            g.held = HoldMemory(g.ring[0], 2 * kRingSize) == noErr;
        }
        /* the four stores: reconstructed into at interrupt level, so held, or not used at all */
        g.storeMem = (UInt8 *)NewPtrSys((Size)(MC_NSTORES * MC_STORE_BYTES));
        g.storesSys = g.storeMem != NULL;
        if (!g.storeMem) g.storeMem = (UInt8 *)NewPtr((Size)(MC_NSTORES * MC_STORE_BYTES));
        if (g.storeMem && !(g.storesHeld = HoldMemory(g.storeMem, MC_NSTORES * MC_STORE_BYTES) == noErr)) {
            DisposePtr((Ptr)g.storeMem);
            g.storeMem = NULL;
        }
        if (g.storeMem) { McInit(&gDec, g.storeMem); g.decOK = true; }
        (void)HoldMemory(&g, sizeof g);
        (void)HoldMemory(&gDec, sizeof gDec);
        (void)HoldMemory(gList, kListSize);
        (void)HoldMemory(gRuns, sizeof gRuns);
        (void)HoldMemory(gNRuns, sizeof gNRuns);
        (void)HoldMemory(gColTab, sizeof gColTab);
        (void)HoldMemory(gRowTab, sizeof gRowTab);
        (void)HoldMemory(gTY, sizeof gTY); (void)HoldMemory(gTRV, sizeof gTRV); (void)HoldMemory(gTGU, sizeof gTGU);
        (void)HoldMemory(gTGV, sizeof gTGV); (void)HoldMemory(gTBU, sizeof gTBU); (void)HoldMemory(gClamp, sizeof gClamp);
        /* 0.2d2: draw_core.h's other tables (and gOver, which 0.2d1 left unheld) */
        (void)HoldMemory(gOver, sizeof gOver);
        (void)HoldMemory(gSpuCol, sizeof gSpuCol); (void)HoldMemory(gSpuRow, sizeof gSpuRow);
        (void)HoldMemory(gSpuStart, sizeof gSpuStart); (void)HoldMemory(gSpRuns, sizeof gSpRuns);
        (void)HoldMemory(gSpNRuns, sizeof gSpNRuns); (void)HoldMemory(gRowPix, sizeof gRowPix);
        (void)HoldMemory(gBarSpu, sizeof gBarSpu); (void)HoldMemory(&gDcStats, sizeof gDcStats);
        InitTables();
        g.lastShown = -1;
        g.lastFlush = TickCount();
#ifdef ATI_IDCT_CAPTURE
        {   /* DIAG: as much as temporary memory gives, up to 320 MB (the test disc's 900 pictures: ~120 MB) */
            static const SInt32 kTry[] = { 320L << 20, 256L << 20, 192L << 20, 128L << 20, 96L << 20, 64L << 20 };
            OSErr e;
            int i;
            for (i = 0; i < (int)(sizeof kTry / sizeof kTry[0]) && !g.capH; i++) {
                g.capH = TempNewHandle(kTry[i], &e);
                if (g.capH && e != noErr) g.capH = NULL;
                if (g.capH) g.capSize = kTry[i];
            }
            if (g.capH) {
                HLock(g.capH);
                g.cap = (UInt8 *)*g.capH;
                g.capHeld = HoldMemory(g.cap, g.capSize) == noErr;
                if (!g.capHeld) { DisposeHandle(g.capH); g.capH = NULL; g.cap = NULL; g.capSize = 0; }
            }
            g.capEnd = 0x7FFFFFFF;
            { long w[4]; w[0] = 1; w[1] = MC_W; w[2] = MC_H; w[3] = MC_NSTORES; CapWords('VERS', w, 4); }
        }
#endif
    }
    (void)Enter(F_LibInit, lr);
    r.n = 0;
    Rs(&r, "=== ATI DVD Decoder " kVers " loaded (built " __DATE__ " " __TIME__ "): ring 2 x ");
    Rd(&r, kRingSize / 1024); Rs(&r, " KB"); Rs(&r, g.held ? " (held)" : " (NOT held)"); Rs(&r, ", stores ");
    Rd(&r, (long)(MC_NSTORES * MC_STORE_BYTES / 1024)); Rs(&r, " KB at "); Rx(&r, (UInt32)g.storeMem, 8);
    Rs(&r, g.decOK ? " (held)" : " (NONE: no pictures)"); Rs(&r, ", list at "); Rx(&r, (UInt32)gList, 8);
#ifdef ATI_IDCT_CAPTURE
    Rs(&r, ", DIAG capture "); Rd(&r, g.capSize >> 20); Rs(&r, " MB");
#endif
    Rs(&r, ", level "); Rd(&r, (long)CurrentExecutionLevel()); Rs(&r, ", t"); Ru(&r, TickCount());
    Rput(&r);
    if (first) LogGadgetFile();
    Flush();
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a8; (void)a9; (void)a10;
    return noErr;
}

/* As the probe's: at task level only, give back what is in the system heap (the ring; the stores when they came from
 * there) and the DIAG capture (temporary memory); what is in the app's heap (the subpicture buffers; the stores if the
 * system heap had no room) is only unheld, never disposed: the app's heap may already be on its way out. */
long LIBRARY_Close(ARGS)
{
    UInt32 lr = LR();
    DisarmRedraw();                      /* first: the timers' handlers are in this fragment, which is going away */
    DisarmSpu();
    (void)Enter(F_LibClose, lr);
    Summary("LIBRARY_Close (unload)");
    CAP(CapWrite());                     /* once, here: ~100 MB+ takes a while, and nothing comes after the unload */
    CAP(Flush());
    g.overlayOn = false;
    if (CurrentExecutionLevel() == kTaskLevel) {
        if (g.storeMem) {
            UInt8 *s = g.storeMem;
            g.decOK = false;
            g.storeMem = NULL;
            if (g.storesHeld) (void)UnholdMemory(s, MC_NSTORES * MC_STORE_BYTES);
            if (g.storesSys) DisposePtr((Ptr)s);
        }
        if (g.sub && g.subHeld) { (void)UnholdMemory(g.sub, kSubBytes); g.subHeld = false; }
#ifdef ATI_IDCT_CAPTURE
        if (g.capH) {
            Handle h = g.capH;
            g.capH = NULL; g.cap = NULL;
            if (g.capHeld) (void)UnholdMemory(*h, g.capSize);
            DisposeHandle(h);
        }
#endif
        if (g.ring[0]) {
            Ptr p = g.ring[0];
            g.ring[0] = g.ring[1] = NULL;
            if (g.held) (void)UnholdMemory(p, 2 * kRingSize);
            DisposePtr(p);
        }
        (void)UnholdMemory(gList, kListSize);
        (void)UnholdMemory(&gDec, sizeof gDec);
        (void)UnholdMemory(gRuns, sizeof gRuns);
        (void)UnholdMemory(gNRuns, sizeof gNRuns);
        (void)UnholdMemory(gColTab, sizeof gColTab);
        (void)UnholdMemory(gRowTab, sizeof gRowTab);
        (void)UnholdMemory(gTY, sizeof gTY); (void)UnholdMemory(gTRV, sizeof gTRV); (void)UnholdMemory(gTGU, sizeof gTGU);
        (void)UnholdMemory(gTGV, sizeof gTGV); (void)UnholdMemory(gTBU, sizeof gTBU);
        (void)UnholdMemory(gClamp, sizeof gClamp);
        (void)UnholdMemory(gOver, sizeof gOver);
        (void)UnholdMemory(gSpuCol, sizeof gSpuCol); (void)UnholdMemory(gSpuRow, sizeof gSpuRow);
        (void)UnholdMemory(gSpuStart, sizeof gSpuStart); (void)UnholdMemory(gSpRuns, sizeof gSpRuns);
        (void)UnholdMemory(gSpNRuns, sizeof gSpNRuns); (void)UnholdMemory(gRowPix, sizeof gRowPix);
        (void)UnholdMemory(gBarSpu, sizeof gBarSpu); (void)UnholdMemory(&gDcStats, sizeof gDcStats);
        (void)UnholdMemory(&g, sizeof g);
    }
    (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a8; (void)a9; (void)a10;
    return 0;
}
