/*
 * rv_main.c -- R3xx RAVE 1.0: a QuickDraw 3D RAVE drawing engine for the Radeon R3xx (RV350: the MDD's G5 Radeon
 * 9600), Phase 4 of the R3xx acceleration project. DESIGN.md has the reasons for everything here. The measure of
 * success (2026-11-27): every RAVE and OpenGL game the Radeon 9000 Pro ran, behaving as ATI's own R200
 * engine did (ATI-ENGINE.md), with Unreal Tournament first; every frame is timed and the engine says where it went.
 *
 * TEMPLATE. NV34 RAVE (matrasoriginal/macos9-nv34-driver, nv34rave/engine.c, MIT License, Copyright (c) 2026 Martin
 * Stedron): the RAVE plumbing (registration from the CFM init routine, the draw-context method table, gestalts, notice
 * methods) and what it learned from Unreal Tournament in 27 hardware runs (vendor 1, getInt 1011, the getPtr 1021
 * table; z clamped at 0; Z24 at 16 bpp; RAVE's bottom-left texture origin; 16-bit textures kept 16-bit) are adapted
 * from it ("NV34" below). Phase 1 replaced NV34's UT-only rules with what ATI's R200_3D does (the ATI interface for
 * every process, tags 1020/1022/1034-1037 as R200_3D reads them, ATI's texel kill instead of a forced alpha test, no
 * 2D-primitive rule unless the prefs ask). The GPU half is ours: R3xx 3D Test v1/v2 measured every register sequence.
 *
 * ONE INSTANCE PER PROCESS (NV34: RAVE loads engines with each application's QAInit, and the init routine reads the
 * process name), ONE SHARED BLOCK PER BOOT (system heap, Gestalt 'R3rv'): the GPU's addresses, the VRAM arena and its
 * allocator, the frame count, the OFF state after a timeout.
 *
 * SAFETY. Task level only (checked at RenderStart and context creation). The engine writes the 3D registers, the 2D
 * copy's registers, WAIT_UNTIL and HOST_PATH_CNTL; on a timeout it logs RBBM_STATUS decoded, resets without the
 * command processor and stays off for every process until restart. Every 3D draw is scissored to its back buffer;
 * every swap rectangle is checked to lie on the screen and in the back buffer; every VRAM write is inside the arena.
 */
#include <MacTypes.h>
#include <MacMemory.h>
#include <Quickdraw.h>
#include <Files.h>
#include <Folders.h>
#include <Gestalt.h>
#include <Processes.h>
#include <Events.h>
#include <OSUtils.h>
#include <Patches.h>
#include <DateTimeUtils.h>
#include <NameRegistry.h>
#include <DriverServices.h>
#include <PCI.h>                                /* 1.0b4: ExpMgrConfigReadLong (PCILib), the GPU's AGP command (FwGate) */
#include <CodeFragments.h>
#include <Script.h>
#include <Errors.h>
#include <RAVE.h>
#include <RAVESystem.h>
#include <MachineExceptions.h>
#include <Multiprocessing.h>                    /* run 33's keeper (rv_cpu1.c): the types only; its calls go through
                                                 * FindSymbol, and build.sh links no MPLibrary, so a direct call fails
                                                 * the link */
#include <stddef.h>
#include "rv.h"

/* ---- the mirrors in rv.h checked against Apple's RAVE.h (a mismatch fails the build) ----------------------------- */
#define RV_ASSERT(n, c) typedef char rv_assert_##n[(c) ? 1 : -1]
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wenum-compare"    /* comparing our enums with Apple's is the point here */
RV_ASSERT(p0, RV_PIX_ALPHA1 == kQAPixel_Alpha1);
RV_ASSERT(p1, RV_PIX_RGB16 == kQAPixel_RGB16);
RV_ASSERT(p2, RV_PIX_ARGB16 == kQAPixel_ARGB16);
RV_ASSERT(p3, RV_PIX_RGB32 == kQAPixel_RGB32);
RV_ASSERT(p4, RV_PIX_ARGB32 == kQAPixel_ARGB32);
RV_ASSERT(p5, RV_PIX_CL4 == kQAPixel_CL4);
RV_ASSERT(p6, RV_PIX_CL8 == kQAPixel_CL8);
RV_ASSERT(p7, RV_PIX_RGB16_565 == kQAPixel_RGB16_565);
RV_ASSERT(p8, RV_PIX_RGB24 == kQAPixel_RGB24);
RV_ASSERT(p9, RV_PIX_RGB8_332 == kQAPixel_RGB8_332);
RV_ASSERT(p10, RV_PIX_ARGB16_4444 == kQAPixel_ARGB16_4444);
RV_ASSERT(p11, RV_PIX_ACL16_88 == kQAPixel_ACL16_88);
RV_ASSERT(p12, RV_PIX_I8 == kQAPixel_I8);
RV_ASSERT(p13, RV_PIX_AI16_88 == kQAPixel_AI16_88);
RV_ASSERT(b0, RV_BLEND_PREMULTIPLY == kQABlend_PreMultiply && RV_BLEND_INTERPOLATE == kQABlend_Interpolate &&
              RV_BLEND_OPENGL == kQABlend_OpenGL);
RV_ASSERT(z0, RV_Z_NONE == kQAZFunction_None && RV_Z_LT == kQAZFunction_LT && RV_Z_EQ == kQAZFunction_EQ &&
              RV_Z_LE == kQAZFunction_LE && RV_Z_GT == kQAZFunction_GT && RV_Z_NE == kQAZFunction_NE &&
              RV_Z_GE == kQAZFunction_GE && RV_Z_TRUE == kQAZFunction_True && RV_Z_FALSE == kQAZFunction_False);
RV_ASSERT(a0, RV_AT_NONE == kQAAlphaTest_None && RV_AT_LT == kQAAlphaTest_LT && RV_AT_GT == kQAAlphaTest_GT &&
              RV_AT_TRUE == kQAAlphaTest_True);
RV_ASSERT(f0, RV_FILTER_FAST == kQATextureFilter_Fast && RV_FILTER_MID == kQATextureFilter_Mid &&
              RV_FILTER_BEST == kQATextureFilter_Best);
RV_ASSERT(g0, RV_GL_REPEAT == kQAGL_Repeat && RV_GL_CLAMP == kQAGL_Clamp);
RV_ASSERT(v0, RV_VM_POINT == (int)kQAVertexMode_Point && RV_VM_LINE == (int)kQAVertexMode_Line &&
              RV_VM_POLYLINE == (int)kQAVertexMode_Polyline && RV_VM_TRI == (int)kQAVertexMode_Tri &&
              RV_VM_STRIP == (int)kQAVertexMode_Strip && RV_VM_FAN == (int)kQAVertexMode_Fan);
RV_ASSERT(t0, RV_TOP_MODULATE == kQATextureOp_Modulate && RV_TOP_HIGHLIGHT == kQATextureOp_Highlight &&
              RV_TOP_DECAL == kQATextureOp_Decal);
RV_ASSERT(t1, RV_TEXF_MIPMAP == kQATexture_Mipmap && RV_TEXF_FLIP == kQATexture_FlipOrigin &&
              RV_TEXF_FLIP == kQABitmap_FlipOrigin);
RV_ASSERT(zm, RV_ZMASK_DISABLE == kQAZBufferMask_Disable && RV_ZMASK_ENABLE == kQAZBufferMask_Enable);
RV_ASSERT(vg, sizeof(RvVG) == sizeof(TQAVGouraud) && offsetof(RvVG, x) == offsetof(TQAVGouraud, x) &&
              offsetof(RvVG, invW) == offsetof(TQAVGouraud, invW) && offsetof(RvVG, a) == offsetof(TQAVGouraud, a));
RV_ASSERT(vt, sizeof(RvVT) == sizeof(TQAVTexture) && offsetof(RvVT, invW) == offsetof(TQAVTexture, invW) &&
              offsetof(RvVT, a) == offsetof(TQAVTexture, a) && offsetof(RvVT, uOverW) == offsetof(TQAVTexture, uOverW) &&
              offsetof(RvVT, kd_r) == offsetof(TQAVTexture, kd_r) && offsetof(RvVT, ks_b) == offsetof(TQAVTexture, ks_b));
#pragma GCC diagnostic pop

/* ---- rv_hw.c ---------------------------------------------------------------------------------------------------- */
extern volatile UInt8 *gRvMMIO, *gRvVRAM;
extern UInt32 gRvPolls, gRvStalls, gRvDwords, gRvWrites, gRvTimeouts;
extern UInt32 gRvIdleCount, gRvOpenEpisodes, gRvOpenClosed;
extern volatile UInt32 *gRvFifoOwner;
extern UInt32 gRvFifoMe;
extern UInt32 gRvRingDw, gRvCommits, gRvRoomTB, gRvDrainTB;
extern UInt32 gRvFenceTB, gRvBacks, gRvBackLate, gRvBackWrong, gRvBackAt, gRvBackGot, gRvBackWant;
void    RvHwRingAttach(RvRing *g);
void    RvHwRingReset(void);
int     RvHwRing(int on);
int     RvHwRingOn(void);
int     RvHwRingPending(void);
void    RvHwKick(void);
void    RvHwKickSoon(void);
void    RvHwFence(int back, UInt32 kickTicks);
int     RvHwFenceBack(void);
Boolean RvHwRingDrained(UInt32 usLimit);
void    RvHwRingDrop(void);
void    RvHwRingAbandon(void);
Boolean RvHwRingBusy(void);
void    RvCpRead(RvCpRegs *s);
void    RvCpReadLite(RvCpRegs *s);
int     RvCpUcodeLoad(int *firstBad, int *zeros);
Boolean RvCpProgram(UInt32 gpuAddr, UInt32 cntl, RvCpRegs *after);
UInt32  RvCpStart(void);
UInt32  RvCpPause(void);
int     RvCpResume(UInt32 gpuAddr, UInt32 cntl, RvCpRegs *after, int *how, UInt32 *csq, UInt32 *rptr, UInt32 *st);
void    RvCpUcodeWord(int i, UInt32 *gotH, UInt32 *gotL, UInt32 *wantH, UInt32 *wantL);
Boolean RvCpStop(RvCpRegs *after, Boolean *streamIdle);
void    RvRingFill(void);
void    RvFault(const char *what);
UInt32  RR(UInt32 off);
void    WR(UInt32 off, UInt32 v);
void    RvNoteOpenDraw(UInt32 sigSt, UInt32 intoUs, UInt32 heldUs, int how, UInt32 endSt, UInt32 afterUs);
void    RvHwFast(int noEieio);
void    RvHwForget(void);
UInt32  RvTB(void);
UInt32  RvElapsedUs(AbsoluteTime t0);
Boolean RvWaitIdle(void);
Boolean RvFinish2D(void);
void    RvHdpInvalidate(void);
void    RvHostFence(void);
void    RvEngineReset(UInt32 *before, UInt32 *after);
void    RvCopyToVram(UInt32 off, const void *src, UInt32 bytes);

/* the CFM init and termination routines (build.sh sets them in the PEF loader header) */
OSErr R3RaveInit(const CFragInitBlock *ib);
void  R3RaveTerm(void);

#define kTimeoutUs      250000UL
/* The layout (2026-12-23): chosen at start from CONFIG_MEMSIZE, so that one file serves every
 * card (LayoutChoose; the shared block's arenaOff, arenaLow and screenRoom). The most the arena reaches is arenaOff +
 * RV_ARENA_MAX (run 31: 128 MB on the 9600, whose upper region is VRAM 64-128 MB through aperture 1: HOST_PATH_CNTL's
 * HDP_APER_CNTL, Linux r100_get_accessible_vram, twice CONFIG_APER_SIZE on an RV350) */
#define kArenaOff64     0x02000000UL            /* a card of 64 MB or more (the 9600's 128, the Mobility 9700's 64): the
                                                 * arena at 32 MB (DESIGN.md), checked against everything in use */
#define kArenaLow64     0x02000000UL            /* its low region: 32 MB, to the end of aperture 0 (the whole arena
                                                 * through run 30) */
#define kScreenRoom64   0x01000000UL            /* treated as in use above the CRTC1 offset (3D Test v2) */
#define kArenaOff32     0x01000000UL            /* a card of 32 MB (the iBook's Mobility 9550): the arena is VRAM 16-32
                                                 * MB, the second display's memory (ATY,Base of ATY,Snowy_B: iBook run
                                                 * 10), as the AlBook's arena is ATY,Jasper_B's. A multiple of 256 KB,
                                                 * which the ring needs (RvAllocGetIn aligns within the arena) */
#define kArenaLow32     0x01000000UL            /* its low region: all of it, to the end of the card's memory */
#define kScreenRoom32   0x00400000UL            /* 4 MB: this card's largest screen, 1024 x 768 in Millions, takes 3 MB
                                                 * (iBook run 10, Snowy's three resolutions); the extra room begins above
                                                 * it, where the 16 MB would leave none */
#define kArenaAlign     0x00040000UL            /* the ring's 256 KB (RV_RING_DWORDS), to which the arena's start keeps */
#define kDryArena       0x01000000UL            /* a dry run simulates 16 MB of arena (run 31: 12 MB until then; P1c: 4
                                                 * MB until then; F10's full-screen context needs 3.75 MB at QEMU's
                                                 * 1280 x 768 x 32, and 7.5 MB with UT's Z buffer, beside the ring's
                                                 * 256 KB) */
#define kDryLow         0x00C00000UL            /* of which the low region is the 12 MB it was, and the upper 4 MB */
#define kDryExt         0x00400000UL            /* 2026-12-22: and, with the PowerBook5,4's map, 4 MB below the arena as
                                                 * the extra room (rv.h RvExtra); 2026-12-23: with the PowerBook6,7's too */
#define kProbeStep      0x00010000UL            /* run 31: the upper region probed every 64 KB */
#define kTagMax         160                     /* RAVE's tags run to kQATagGL_LinePatternFactor (149) */
#define kBatchDwords    8192                    /* the triangle batch: 682 textured vertices, 227 triangles */
#define kGlCenN         128                     /* P2c.4: the census's distinct GL draw states, per context (R3xx GL
                                                 * Test alone filled 32 before its last scenes: the QEMU dry run) */
#define kGlCwN          16                      /* P2c.4: the distinct combine blocks a context logs (GlCombineNote) */
/* F5: every draw (a batch, or a strip or fan built in it) is one 3D_DRAW_IMMD_2; a commit's worth, the largest draw and
 * a full register reservation fit in half the ring, so a wait for room always ends once the CP has run */
RV_ASSERT(batch_immd, kBatchDwords <= CP_IMMD_MAX_VTX_DW);
RV_ASSERT(ring_room, RV_RING_COMMIT < RV_RING_COMMIT_BACK &&
                     RV_RING_COMMIT_BACK + kBatchDwords + 2 + 2 * 64 + RV_RING_ALIGN < RV_RING_DWORDS / 2);
#define kMaxCtxDim      2048
#define kRowMax         RV_ROW_MAX

static RvShared *S = NULL;
static RvInfo gInfo;
static ProcessSerialNumber gPSN;
static unsigned char gProcName[34];
static Boolean gSharedOther = false;            /* a shared block of another build is in this boot: not registering */
static double  gUsPerTB = 0.0;                  /* microseconds per timebase tick, measured at init */
static Boolean gRegistered = false;
/* F5, this process's: where RB_RPTR read right after each pause (0, the last commit, elsewhere: hardware run 6's
 * question, since run 5 saw only a stop move it), and how each resume went (started as the last frame left it, or the
 * ring's registers programmed again). The ring line logs them (StatsLine). */
static UInt32  gPauseZero = 0, gPauseKept = 0, gPauseElse = 0, gResumeAsLeft = 0, gResumeProg = 0;

/* P2g (OPENGL.md "P2g as designed"): the application's GL calls timed at OpenGLLibrary's door. The stub and trampoline
 * (rv_pure.c RvHkCode) read the first six words at rv.h's RV_HK_* offsets: sp, the shadow stack's next frame; lim, its
 * end (0: the instrument out, every call sent on untimed); seq, the frame edges passed (GlFrame's open and FrameLines'
 * end each add one); ours, the engine's time so far in time base ticks (LEAVE, the log in FrameLines, TexCharge and the
 * tag setters add to it whether or not the instrument is in, so a process's counts are the same either way); tramp, the
 * trampoline's address; acct, the accounting's transition vector (rv_gl.c HkAcct). The rest is C's: edgeTB and
 * edgeOurs, the last edge's time and ours then; inFrame, a GL frame open; setTB, the tag setters' share of ours; on,
 * the stubs in; refs, the GL contexts counted since the install (the last one's deletion puts the transition vectors
 * back); failed, the install failed in this process (not tried again) */
typedef struct {
    UInt32 sp, lim, seq, ours, tramp, acct;
    UInt32 edgeTB, edgeOurs, inFrame, setTB, on, refs, failed;
} RvHkG;
static RvHkG gHk;
RV_ASSERT(hk0, offsetof(RvHkG, sp) == RV_HK_SP && offsetof(RvHkG, lim) == RV_HK_LIM && offsetof(RvHkG, seq) == RV_HK_SEQ &&
               offsetof(RvHkG, ours) == RV_HK_OURS && offsetof(RvHkG, tramp) == RV_HK_TRAMP &&
               offsetof(RvHkG, acct) == RV_HK_ACCT);


/* ==== the log: QD Accel 1.0b2's (buffered; written at task level while the File Manager is idle; hard cap) ======= */
/* HARD CAP (2026-11-24: no log may grow without end, 10 MB in all). The log and its "(previous)" each
 * stop at kLogFileCap, 5 MB, with a last line saying so. From 2026-12-02 (run 24's log had filled 3.5 minutes into RTCW)
 * to AlBook run 56 it was 50 MB, for testing. The release build brings it back down (build.sh holds the limit), with a
 * log that needs far less (gPrefLog, below). Every process's
 * instance appends to the same file; the instance that creates the shared block (the first after startup) sets the
 * last boot's log aside. */
#define kLogBuf         16384
#define kLogMaxEOF      262144L
#define kLogFileCap     5242880L
#define kLogFullRoom    256

static char    gLogBuf[kLogBuf];
static long    gLogLen = 0;
static Boolean gLogLoc = false, gLogFull = false;
static short   gLogVRef = 0;
static long    gLogDir = 0;
static Str255  gLogName;
static UInt32  gSeq = 0, gT0 = 0, gLastFlush = 0;
static UInt32  gLogDropped = 0, gLogFails = 0, gLogDeferred = 0;
static OSErr   gLogErr = noErr;
static volatile short *gFSBusy = NULL;          /* low memory FSBusy (0x0360; no accessor exists), set at init as QD
                                                   Accel does (a constant initializer draws -Warray-bounds) */

static void C2P(const char *c, unsigned char *p)
{
    int n = 0;
    while (c[n] && n < 255) { p[n + 1] = (unsigned char)c[n]; n++; }
    p[0] = (unsigned char)n;
}

static Boolean LogSafe(void)
{
    return gFSBusy != NULL && CurrentExecutionLevel() == kTaskLevel && *gFSBusy == 0;
}

/* HOSTTEST-BEGIN logfit */
/* How much of buf (len bytes) can be appended to a file of eof bytes without passing limit bytes: all of it when it
 * fits, otherwise whole lines (each ending in CR) from the start. (A host test checks it.) */
static long LogFit(const char *buf, long len, long eof, long limit)
{
    long room = limit - eof, i;
    if (room <= 0 || len <= 0) return 0;
    if (len <= room) return len;
    for (i = room; i > 0; i--)
        if (buf[i - 1] == '\r') return i;
    return 0;
}
/* HOSTTEST-END logfit */

static int LogHead(char *o, int cap)
{
    unsigned long secs = 0, t = (unsigned long)(TickCount() - gT0);
    DateTimeRec dt;
    GetDateTime(&secs);
    SecondsToDate(secs, &dt);
    return RvFmt(o, cap, "[%lu] %02d:%02d:%02d +%lu.%02lu p%lu ", (unsigned long)++gSeq, (int)dt.hour, (int)dt.minute,
                 (int)dt.second, t / 60, (t % 60) * 100 / 60, (unsigned long)gPSN.lowLongOfPSN);
}

/* writes the buffer; flushVol: also FlushVol (slow on a disk: not in the middle of a game, DESIGN.md) */
static void LogFlush(Boolean flushVol)
{
    FSSpec sp;
    short ref;
    long n, eof = 0;
    OSErr e;

    if (gLogLen == 0) return;
    if (!gLogLoc || gLogFull) { gLogLen = 0; return; }
    if (!LogSafe()) { gLogDeferred++; return; }
    e = FSMakeFSSpec(gLogVRef, gLogDir, gLogName, &sp);
    if (e == fnfErr) e = FSpCreate(&sp, 'ttxt', 'TEXT', smSystemScript);
    if (e == noErr) {
        e = FSpOpenDF(&sp, fsRdWrPerm, &ref);
        if (e == noErr) {
            e = GetEOF(ref, &eof);
            if (e == noErr) e = SetFPos(ref, fsFromLEOF, 0);
            if (e == noErr) {
                n = LogFit(gLogBuf, gLogLen, eof, kLogFileCap - kLogFullRoom);
                if (n > 0) e = FSWrite(ref, &n, gLogBuf);
                if (e == noErr && n < gLogLen) {
                    char note[kLogFullRoom];
                    long m, i;
                    for (i = n; i < gLogLen; i++)
                        if (gLogBuf[i] == '\r') gLogDropped++;
                    m = LogHead(note, kLogFullRoom - 1);
                    m += RvFmt(note + m, (int)(kLogFullRoom - 1 - m), "LOG FULL: this file has reached its cap of "
                               "%ld bytes (with \"%s\", %ld at most); nothing more is written to it until the next "
                               "startup", kLogFileCap, RV_LOG_PREV, 2 * kLogFileCap);
                    note[m++] = '\r';
                    gLogFull = true;
                    if (eof + n + m <= kLogFileCap) e = FSWrite(ref, &m, note);
                }
            }
            (void)FSClose(ref);
            if (flushVol) (void)FlushVol(NULL, gLogVRef);
        }
    }
    if (e != noErr) { gLogFails++; gLogErr = e; }
    gLogLen = 0;
    gLastFlush = TickCount();
}

/* NV34's first_time(): calls an application makes every frame (UT asks getInt 1011 in each Unlock) log at most twice
 * per key, so the log neither floods nor costs frame time. key = kind << 24 | tag. */
#define kOnceSlots 512
static UInt32 gOnceKey[kOnceSlots];
static UInt8  gOnceN[kOnceSlots];

static Boolean Once(UInt32 key)
{
    UInt32 h = (key * 2654435761UL) >> 23, i;
    for (i = 0; i < kOnceSlots; i++) {
        UInt32 s = (h + i) & (kOnceSlots - 1);
        if (gOnceN[s] == 0) { gOnceKey[s] = key; gOnceN[s] = 1; return true; }
        if (gOnceKey[s] == key) return gOnceN[s] < 2 ? (gOnceN[s]++, true) : false;
    }
    return false;                               /* the table is full: no new kinds of line */
}
#define ONCE(kind, tag) Once(((UInt32)(kind) << 24) | ((UInt32)(tag) & 0xFFFFFFUL))

/* ==== DIAG28: AlBook run 28's diagnostic build (2026-12-13) ======================================================
 * Runs 26 and 27, and a repeat of run 26: after a sleep and wake, Unreal Tournament froze the AlBook, and the
 * log's last line on the disk was its context's creation [measured: AlBook run 27, 2026-12-13], the last point
 * that flushes the volume before frames run (DrawPrivateNew). From there the engine writes its buffer at most every
 * 2 s while frames run, with no FlushVol (FrameLines), and only the boot's first CP bring-up flushes; so a freeze in
 * the first frames after a wake leaves nothing on the disk. While this build's window is open, every line goes to the
 * disk as it is made (LogFlush(true): written, the file closed, the volume flushed), every frame begun is traced from
 * the first (not only the third), "D" lines mark the steps of a frame's start and end and of a CP bring-up, and every
 * CP bring-up logs the CP in full (outside the window, only the boot's first does). A D line is logged BEFORE its step,
 * before the step's GPU accesses, and says "starting" it: if the Mac stops in a step, the last line on the disk names
 * that step. Only two come after theirs and say so: "the swap returned" (or the close's) and "frame N ended".
 * The window opens when the engine loads into a process and shuts once that process has ended kDiagFrames frames, after
 * kDiagLines lines, or when the engine turns itself off; its last line says what the writes cost. Nothing else changes:
 * the same calls, waits and GPU writes in the same order. A line made inside a timed wait (RvNoteOpenDraw, from
 * rv_hw.c's RvWaitIdle loop) is not written there: a write's milliseconds would count against the wait's 250 ms; it
 * goes with the next line.
 * Only a build with RV_DIAG28 1 opens the window (build.sh: DIAG28=1, AlBook run 28's engine, never for others). The
 * default, 0, never opens it: every DIAG28 line, trace and write above stays out of the log, and the engine logs, traces
 * and decides as it did before DIAG28 (rv_main.c at 047954b0). (1.0b3, a test build's for iBook run 23, opened it in
 * every build at the boot's first CP bring-up and the first after each loss; 1.0 for the three cards takes that out
 * again: c8a679e7's window, its 60 s of flushes after it, and LOUDWORK's difference from LOUD.)
 * In a dry run only (QEMU), with RV_DIAG28 1, two marker files in Extensions test the window itself: "R3xx RAVE Diag
 * Hang" makes the process's second frame hang for ever, as the AlBook froze, right after the D line starting
 * RvSeqInit3D (the log on the disk must then end with that line), and "R3xx RAVE Diag Off" keeps the window shut (the
 * control: the same hang leaves the log at its last flush). Neither file is looked for with a GPU. */
#ifndef RV_DIAG28
#define RV_DIAG28       0                       /* 1: AlBook run 28's diagnostic engine (build.sh: DIAG28=1) */
#endif
#define kDiagFrames     4UL
#define kDiagLines      12000UL
#define kDiagHangFile   "R3xx RAVE Diag Hang"
#define kDiagOffFile    "R3xx RAVE Diag Off"
static Boolean gDiag = false;                   /* the window is open */
static Boolean gDiagHang = false;               /* a dry run's test hang (kDiagHangFile) */
static int     gDiagHold = 0;                   /* inside a timed wait: lines wait in the buffer */
static UInt32  gDiagLines = 0, gDiagWrites = 0, gDiagWriteUs = 0, gDiagWriteMaxUs = 0;
#define DIAG(args) do { if (gDiag) LogF args; } while (0)
static void DiagShut(const char *why);
static UInt32 TBtoUs(UInt32 ticks);

/* each line made in the window: on the disk now, when the File Manager may be called and no timed wait is running;
 * otherwise it waits in the buffer for the next write, as every line does outside the window */
static void DiagLine(void)
{
    UInt32 tb0, us;
    if (++gDiagLines >= kDiagLines) { DiagShut("its line budget"); return; }
    if (gDiagHold || !LogSafe()) return;
    tb0 = RvTB();
    LogFlush(true);
    us = TBtoUs(RvTB() - tb0);
    gDiagWrites++;
    gDiagWriteUs += us;
    if (us > gDiagWriteMaxUs) gDiagWriteMaxUs = us;
}

static void LogF(const char *fmt, ...)
{
    char line[720];
    int n;
    va_list ap;

    if (gLogFull) { gLogDropped++; return; }
    n = LogHead(line, (int)sizeof(line) - 1);
    va_start(ap, fmt);
    n += RvVFmt(line + n, (int)sizeof(line) - 1 - n, fmt, ap);
    va_end(ap);
    line[n++] = '\r';
    if (gLogLen + n > kLogBuf) LogFlush(false);
    if (gLogFull || gLogLen + n > kLogBuf) { gLogDropped++; return; }
    memcpy(gLogBuf + gLogLen, line, (__SIZE_TYPE__)n);
    gLogLen += n;
    if (gDiag) DiagLine();                      /* DIAG28: in the window, on the disk now */
}

/* The short log and the full one (the release build, 2026-12-22): the prefs' "log" line, read with the others (ReadPrefs).
 * 0, the default, the short log: what a problem report needs, some 20 KB a game. The banner and the settings, the GPU's
 * check, contexts as they come and go, every refusal, failure and thing not drawn, each unknown tag twice, and of the
 * game's speed one line every ten seconds and one for its whole life (ShortCount). 1: besides these, everything the test
 * runs up to AlBook run 56 logged: some eight lines of statistics a second (95% of RTCW's 3.86 MB in 17 minutes, run 56),
 * the third frame's trace and Caps Lock's, the first uses of each call, OpenGL's census and totals, and run 5's watch
 * over the heap. A diagnostic build counts as 1 */
#if RV_DIAG28 || RV_DIAG32
#define RV_LOG_DEFAULT  1UL
#else
#define RV_LOG_DEFAULT  0UL
#endif
static UInt32 gPrefLog = RV_LOG_DEFAULT;
#define LOUD            (gPrefLog != 0 || gDiag)
#define LOGV(args) do { if (LOUD) LogF args; } while (0)
/* the full log's work beyond its lines (P2e's measurement, which stores into VRAM: rv_gl.c's GlVbCosts; run 5's heap
 * watch, which scans at every frame's end once armed: rv_tcl.c). 1.0b3 kept it out of the window a bring-up opened; with
 * that window gone (1.0) it is LOUD again, as before iBook run 23 */
#define LOUDWORK        LOUD

/* the log on the disk before a step that could hang the Mac (Unwedge: PLL stores, then a soft reset, on a GPU a stop
 * left jammed). LogFlush writes nothing while the File Manager is busy (LogSafe), and an application's I/O can be in
 * flight at a timeout, so this waits for it at task level, 500 ms at most (that I/O completes at interrupt level, which
 * the wait does not hold off). Still not safe then: the lines stay in memory, and a line says so, which reaches the disk
 * only if the Mac survives (run 31's review, 2026-12-14: the unwedge's first flush came after its PLL stores, and
 * LogFlush does not wait) */
static void LogFlushBefore(const char *what)
{
    UInt32 t0 = RvTB();
    if (gLogLen == 0) return;
    if (gFSBusy && CurrentExecutionLevel() == kTaskLevel)
        while (*gFSBusy && TBtoUs(RvTB() - t0) < 500000UL) { }
    if (LogSafe()) {
        LogFlush(true);
        return;
    }
    LogF("the log NOT on the disk %s: %s after %lu us; the lines above are in memory only", what,
         !gFSBusy ? "no log yet" : CurrentExecutionLevel() != kTaskLevel ? "not at task level" :
         "the File Manager still busy (FSBusy)", (unsigned long)TBtoUs(RvTB() - t0));
}

#if RV_DIAG32
/* AlBook run 32's review (2026-12-15): room in the buffer for a long run of lines. Over half full: on the disk first,
 * waiting for the File Manager as LogFlushBefore does (500 ms at most), without its line when that fails. LogF drops a
 * line that meets a full buffer while the File Manager is busy, and a re-init whose reset changed most of its table
 * makes some 40 KB of lines past a 16 KB buffer */
static void LogRoom(void)
{
    UInt32 t0 = RvTB();
    if (gLogLen <= kLogBuf / 2) return;
    if (gFSBusy && CurrentExecutionLevel() == kTaskLevel)
        while (*gFSBusy && TBtoUs(RvTB() - t0) < 500000UL) { }
    if (LogSafe()) LogFlush(true);
}

/* the lines LogF and LogFlush have dropped in this copy of the engine, this process's (the buffer full while the File
 * Manager was busy, or the file at its cap), which no line said before: the re-init's DONE line says it */
static UInt32 LogLost(void)
{
    return gLogDropped;
}
#endif

/* the first instance after startup: a log past kLogMaxEOF becomes "(previous)" (replacing an older one); a log or
 * "(previous)" over the cap (which no capped build can have written) is emptied or deleted (QD Accel's LogOpen) */
static void LogLocate(Boolean rotate)
{
    FSSpec sp, prev;
    short ref;
    long eof = 0;
    Str255 prevName;
    OSErr e;

    C2P(RV_LOG, gLogName);
    C2P(RV_LOG_PREV, prevName);
    if (FindFolder(kOnSystemDisk, kSystemFolderType, kDontCreateFolder, &gLogVRef, &gLogDir) != noErr) return;
    gLogLoc = true;
    if (!rotate) return;
    if (FSMakeFSSpec(gLogVRef, gLogDir, prevName, &prev) == noErr && FSpOpenDF(&prev, fsRdPerm, &ref) == noErr) {
        if (GetEOF(ref, &eof) != noErr) eof = 0;
        (void)FSClose(ref);
        if (eof > kLogFileCap) (void)FSpDelete(&prev);
    }
    eof = 0;
    if (FSMakeFSSpec(gLogVRef, gLogDir, gLogName, &sp) != noErr || FSpOpenDF(&sp, fsRdPerm, &ref) != noErr) return;
    if (GetEOF(ref, &eof) != noErr) eof = 0;
    (void)FSClose(ref);
    if (eof <= kLogMaxEOF) return;
    e = noErr;
    if (eof <= kLogFileCap) {
        e = FSMakeFSSpec(gLogVRef, gLogDir, prevName, &prev);
        if (e == noErr) e = FSpDelete(&prev);
        else if (e == fnfErr) e = noErr;
        if (e == noErr) e = FSpRename(&sp, prevName);
    }
    if (eof > kLogFileCap || e != noErr) {
        if (FSpOpenDF(&sp, fsRdWrPerm, &ref) == noErr) {
            (void)SetEOF(ref, 0);
            (void)FSClose(ref);
        }
    }
}


/* ==== time ======================================================================================================== */

/* microseconds per timebase tick, against Driver Services' clock over 5 ms */
static void TimeCalibrate(void)
{
    AbsoluteTime t0 = UpTime();
    UInt32 tb0 = RvTB(), us = 0, tb1;
    while ((us = RvElapsedUs(t0)) < 5000UL) { }
    tb1 = RvTB();
    gUsPerTB = tb1 != tb0 ? (double)us / (double)(tb1 - tb0) : 0.0;
}

static UInt32 TBtoUs(UInt32 ticks)
{
    double u = (double)ticks * gUsPerTB;
    return u > 2.0e9 ? 2000000000UL : (UInt32)(long)u;
}

/* DIAG28: the window shut, with what its writes cost; that line is written and flushed itself (unless a timed wait
 * is running: then it goes with the next write) */
static void DiagShut(const char *why)
{
    if (!gDiag) return;
    gDiag = false;
    LogF("DIAG28: the window shut (%s): %lu line(s) made in it, %lu written to the disk one by one, %lu.%03lu s in those "
         "writes (%lu us a write on average, the longest %lu us); from here the log is written as in every build", why,
         (unsigned long)gDiagLines, (unsigned long)gDiagWrites, (unsigned long)(gDiagWriteUs / 1000000UL),
         (unsigned long)((gDiagWriteUs / 1000UL) % 1000UL),
         (unsigned long)(gDiagWrites ? gDiagWriteUs / gDiagWrites : 0UL), (unsigned long)gDiagWriteMaxUs);
    if (!gDiagHold && LogSafe()) LogFlush(true);
}

/* a dry run's test of a bring-up after a loss (QEMU), "R3xx RAVE Dry Loss" in Extensions: bring-up kDryLossAt finds the
 * CP's registers as a power-on leaves them (as hosttest/hwtest.c's SimSleep: the queue off, the ring's registers and
 * pointers 0, its base 0xCDCDCDCC as every hardware log shows it after a power-on), so ChipLosses counts a loss there and
 * the bring-up goes on as after a wake: BusLog against the boot's first, the CP logged in full. (Written for 1.0b3's
 * window, iBook run 23, which 1.0 takes out; the loss's path stays and the test with it.) Never looked for with a GPU
 * (the file is read at load only in a dry run, where the registers are RAM). hosttest/cp_head.h stands in a call that
 * does nothing */
#define kDryLossFile    "R3xx RAVE Dry Loss"
#define kDryLossAt      12UL                    /* well past the boot's first bring-up */
static Boolean gDryLoss = false;
static void DryLossTest(void)
{
    if (!gDryLoss || !S->dryRun || S->ring.bringUps != kDryLossAt || !S->ring.baseSet) return;
    WR(R_CP_CSQ_CNTL, 0);
    WR(R_CP_CSQ_MODE, 0);
    WR(R_CP_RB_CNTL, 0);
    WR(R_CP_RB_RPTR, 0);
    WR(R_CP_RB_WPTR, 0);
    WR(R_CP_RB_BASE, 0xCDCDCDCCUL);
    LogF("a dry run's test (\"%s\" in Extensions): the CP's registers set as a power-on leaves them (the queue off, the "
         "ring's registers and pointers 0, CP_RB_BASE 0xCDCDCDCC), as a sleep does, before bring-up %lu looks for a loss",
         kDryLossFile, (unsigned long)kDryLossAt);
}

/* DIAG28, a dry run's test only ("R3xx RAVE Diag Hang"): the Mac stops here for ever, as the AlBook froze; QEMU is
 * stopped from outside, and the log on its disk is what the window wrote */
static void DiagHangNow(void)
{
    volatile UInt32 spin = 0;
    for (;;) spin++;
}


/* ==== the GPU and the shared block ================================================================================ */

static Boolean ExtFilePresent(const char *cname)
{
    short v;
    long dir;
    FSSpec sp;
    Str255 name;
    if (FindFolder(kOnSystemDisk, kExtensionFolderType, kDontCreateFolder, &v, &dir) != noErr) return false;
    C2P(cname, name);
    return FSMakeFSSpec(v, dir, name, &sp) == noErr;
}

static UInt32 BE32(const UInt8 *p)
{
    return ((UInt32)p[0] << 24) | ((UInt32)p[1] << 16) | ((UInt32)p[2] << 8) | (UInt32)p[3];
}

static Boolean PropU32(const RegEntryID *id, const char *name, UInt32 *v)
{
    UInt8 b[8];
    RegPropertyValueSize sz = 0;
    if (RegistryPropertyGetSize(id, name, &sz) != noErr || sz < 4 || sz > sizeof(b)) return false;
    if (RegistryPropertyGet(id, name, b, &sz) != noErr) return false;
    *v = BE32(b);
    return true;
}

/* QD Accel 1.0b2's FindGPU: the first ATI display controller with its BARs' logical addresses (AAPL,address). iBook run
 * 19: and its ATY,RefCLK (the PLLs' reference clock in kHz, which R3xx Info 4 reads from the same node: 27000 on the
 * iBook, run 10), for BusLog's clocks; 0 when the node has none, which BusLog's line then says */
static Boolean FindGPU(UInt32 *mmio, UInt32 *vram, UInt32 *vramSize, UInt32 *device, UInt32 *rev, UInt32 *refKHz)
{
    RegEntryIter cookie;
    RegEntryID e;
    Boolean done = false, found = false;
    OSStatus err;

    *mmio = *vram = *vramSize = *device = *rev = *refKHz = 0;
    if (RegistryEntryIterateCreate(&cookie) != noErr) return false;
    for (;;) {
        UInt32 v = 0, cls = 0, dev = 0;
        RegistryEntryIDInit(&e);
        err = RegistryEntryIterate(&cookie, kRegIterContinue, &e, &done);
        if (err != noErr || done) { RegistryEntryIDDispose(&e); break; }
        if (!found && PropU32(&e, "vendor-id", &v) && v == 0x1002 && PropU32(&e, "class-code", &cls) &&
            ((cls >> 16) & 0xFF) == 0x03 && PropU32(&e, "device-id", &dev)) {
            UInt8 aa[20 * 8];
            UInt32 al[8];
            RegPropertyValueSize na = 0, nl = 0;
            if (RegistryPropertyGetSize(&e, "assigned-addresses", &na) == noErr && na <= sizeof(aa) &&
                RegistryPropertyGet(&e, "assigned-addresses", aa, &na) == noErr &&
                RegistryPropertyGetSize(&e, "AAPL,address", &nl) == noErr && nl <= sizeof(al) &&
                RegistryPropertyGet(&e, "AAPL,address", al, &nl) == noErr) {
                UInt32 i, n = na / 20;
                if (n > nl / 4) n = nl / 4;
                for (i = 0; i < n; i++) {
                    UInt32 reg = BE32(aa + 20 * i) & 0xFF;
                    if (reg == 0x18) *mmio = al[i];
                    if (reg == 0x10) { *vram = al[i]; *vramSize = BE32(aa + 20 * i + 16); }
                }
                *device = dev;
                (void)PropU32(&e, "revision-id", rev);
                if (!PropU32(&e, "ATY,RefCLK", refKHz)) *refKHz = 0;    /* none: BusLog says so */
                found = true;
            }
        }
        RegistryEntryIDDispose(&e);
    }
    RegistryEntryIterateDispose(&cookie);
    return found && *mmio && *vram && *vramSize;
}

/* ==== the AGP link's state, and what it allows the ring (1.0b4, iBook run 26; the read-back since iBook run 29) ======
 * iBook runs 20 to 25 [measured]: frames through the CP's ring in VRAM played with the AGP link's fast writes on (run
 * 20: 66.7 fps) and stopped 3D in its first second with them off (run 23: RBBM_STATUS 0x84010140, the engine off until a
 * restart, AlBook run 28's after-wake stop register for register); frames through the registers play with them off. So
 * through run 29 the ring went with fast writes, and every OpenGL game on the iBook with it: RTCW 45.8 fps with the ring,
 * 18.2 to 26.3 without [measured, runs 28 and 29]. Run 29's ring test found what had stopped it: the CP fetched ring
 * words that had not reached VRAM yet, and a commit whose last word is read back first never lets it (rv_hw.c "the
 * fence", rv_ring.c RvLinkRing). With fast writes off the ring now stays on, behind that fence.
 * Sleep Assistant turns them off on the iBook at its first pass, 11 to 18 s after it loads (a wake with them on damaged
 * the CPU's 8-byte stores in 4 of 5 wakes there), and OS 9's AGP driver turns AGP and them off at each sleep. So the
 * engine reads the GPU's AGP command (its config space: the word Sleep Assistant and Sleep Trace read, through PCILib)
 * whenever it reads the prefs (a process's load, each context's creation), when R3xx RAVE Test sets a context's
 * features, and after each bring-up of the CP (LinkAgain: a game may have run across a sleep). By that word:
 *   AGP on, fast writes on    the ring behind a register read, as ever (the FW800, the AlBook)
 *   AGP on, fast writes off, or on and Sleep Assistant about to turn them off    the ring behind the read-back
 *   anything else (AGP off, no AGP capability, a read that failed, no entry with this GPU's device-id)    F5 cleared for
 *     the context being made, every frame through the registers: nothing was measured there. A context that has the ring
 *     already keeps it, behind the read-back
 * A dry run (QEMU, no GPU) reads nothing: fast writes on, or off with "R3xx RAVE Dry FW Off" in Extensions (read at load
 * only in a dry run, never with a GPU). TASK LEVEL only (ReadPrefs, SetInt, a frame's start) */
#define kAgpCmdAgp      0x00000100UL            /* PCI_AGP_COMMAND_AGP (Linux pci_regs.h): AGP on */
#define kAgpCmdFw       0x00000010UL            /* PCI_AGP_COMMAND_FW: fast writes on */
#define kDryFwOffFile   "R3xx RAVE Dry FW Off"
static Boolean gDryFwOff = false;

/* one function's AGP command: its capability list walked as Sleep Assistant's AgpCapOf walks it */
static int FwOf(RegEntryID *e, UInt32 *cmd, UInt32 *cap, OSStatus *err)
{
    UInt32 st = 0, p = 0, h = 0;
    int k;
    if ((*err = ExpMgrConfigReadLong(e, (LogicalAddress)0x04UL, &st)) != noErr || st == 0xFFFFFFFFUL) return RV_LINK_READ;
    if (!(st & 0x00100000UL)) return RV_LINK_NOCAP;     /* the status half: no capability list */
    if ((*err = ExpMgrConfigReadLong(e, (LogicalAddress)0x34UL, &p)) != noErr || p == 0xFFFFFFFFUL) return RV_LINK_READ;
    p &= 0xFCUL;
    for (k = 0; k < 16 && p >= 0x40UL && p < 0x100UL; k++) {
        if ((*err = ExpMgrConfigReadLong(e, (LogicalAddress)p, &h)) != noErr || h == 0xFFFFFFFFUL) return RV_LINK_READ;
        if ((h & 0xFFUL) == 0x02UL) {           /* AGP: its command at +8 */
            *cap = p;
            if ((*err = ExpMgrConfigReadLong(e, (LogicalAddress)(p + 8UL), cmd)) != noErr || *cmd == 0xFFFFFFFFUL)
                return RV_LINK_READ;
            if (!(*cmd & kAgpCmdAgp)) return RV_LINK_AGPOFF;
            return (*cmd & kAgpCmdFw) ? RV_LINK_FWON : RV_LINK_FWOFF;
        }
        p = (h >> 8) & 0xFCUL;
    }
    return RV_LINK_NOCAP;
}

/* 1.0: an entry whose reg begins with a config-space address (IEEE 1275's PCI binding: five words to an entry, phys.hi's
 * space code, bits 24-25, and register number, bits 0-7, both 0), so the GPU's PCI function and never a display head:
 * the test of Sleep Trace 1.5.1, a probe of mine, which the AlBook's heads taught. OS 9 gives a
 * head the card's vendor-id (the AlBook's ATY,Jasper_A, with a one-word reg), or its vendor-id and device-id (the MDD
 * 9600's ATY,Piton_A) [read: OS 9 dumps]. No head seen has a class-code, so FwRead's class-code test passes over them
 * already; this one holds without it. A reg over 16 entries is not read (no PCI function seen has more than 7) */
static Boolean PciFunctionReg(const RegEntryID *id)
{
    UInt8 reg[20 * 16];
    RegPropertyValueSize sz = 0;
    if (RegistryPropertyGetSize(id, "reg", &sz) != noErr || sz < 20 || sz > sizeof(reg) || sz % 20 != 0) return false;
    if (RegistryPropertyGet(id, "reg", reg, &sz) != noErr) return false;
    return (BE32(reg) & 0x030000FFUL) == 0;
}

/* the entry FindGPU found (vendor ATI, a display controller, this GPU's device-id), its AGP command read; 1.0: and only
 * a PCI function's (PciFunctionReg) */
static int FwRead(UInt32 *cmd, UInt32 *cap, OSStatus *err)
{
    RegEntryIter cookie;
    RegEntryID e;
    Boolean done = false;
    int r = RV_LINK_NOGPU;
    if (RegistryEntryIterateCreate(&cookie) != noErr) return RV_LINK_NOGPU;
    for (;;) {
        UInt32 v = 0, cls = 0, dev = 0;
        RegistryEntryIDInit(&e);
        if (RegistryEntryIterate(&cookie, kRegIterContinue, &e, &done) != noErr || done) {
            RegistryEntryIDDispose(&e);
            break;
        }
        if (PropU32(&e, "vendor-id", &v) && v == 0x1002 && PropU32(&e, "class-code", &cls) &&
            ((cls >> 16) & 0xFF) == 0x03 && PropU32(&e, "device-id", &dev) && dev == S->device && PciFunctionReg(&e)) {
            r = FwOf(&e, cmd, cap, err);
            RegistryEntryIDDispose(&e);
            break;
        }
        RegistryEntryIDDispose(&e);
    }
    RegistryEntryIterateDispose(&cookie);
    return r;
}

/* HOSTTEST-BEGIN link */
/* 1.0 (the three cards): Sleep Assistant's word. From 2.0 it registers Gestalt 'UwFw' at its install (at start-up, long
 * before any game) on a Mac whose row turns the AGP link's fast writes off at its first pass, 11 to 18 s after it loads
 * (the iBook: usb_wake_resident.c, SaFwGestalt). A context made before that pass would read fast writes on and lose them
 * under a game: so with bit 0 set they count as off from the start (RV_LINK_SA), whatever the read says now. A Mac
 * without that row, or without Sleep Assistant, has no such word: the read alone decides, as in 1.0b4 */
#define kSaFwGestalt    0x55774677UL            /* 'UwFw' */
#define kSaFwOff        0x00000001UL            /* bit 0: Sleep Assistant turns this Mac's fast writes off */
static int     gFwSaid = 0;                     /* the state last logged (this process) and its word */
static UInt32  gFwWordSaid = 0;
static UInt32  gFenceUps = 0;                   /* S->ring.bringUps when this copy last set its fence by the link */

/* the link as it is now, one of RV_LINK_*; the GPU's AGP command, its capability's place, a read's error, and Sleep
 * Assistant's word (0: none). A dry run asks Gestalt too (it is no hardware) */
static int LinkNow(UInt32 *cmd, UInt32 *cap, OSStatus *err, long *sa)
{
    int r;
    *cmd = 0xFFFFFFFFUL;
    *cap = 0;
    *err = noErr;
    *sa = 0;
    if (S->dryRun) {
        r = gDryFwOff ? RV_LINK_FWOFF : RV_LINK_FWON;
        *cmd = gDryFwOff ? 0x07000304UL : 0x07000314UL; /* the iBook's two words (run 25), as the dry run's stand-in */
        *cap = 0x58UL;
    } else {
        r = FwRead(cmd, cap, err);
    }
    if (Gestalt(kSaFwGestalt, sa) != noErr) *sa = 0;    /* 1.0: no such selector (gestaltUndefSelectorErr): no such word */
    return r == RV_LINK_FWON && (*sa & kSaFwOff) ? RV_LINK_SA : r;
}

/* this copy's fence by the link r: a register read with fast writes on, the read-back with anything else (rv_hw.c) */
static void FenceBy(int r)
{
    RvHwFence(r != RV_LINK_FWON, gUsPerTB > 0.0 ? (UInt32)((double)RV_KICK_US / gUsPerTB) : 0);
    gFenceUps = S->ring.bringUps;
}

/* the features f as this link allows them (the table above), and the fence it needs; each new state logged once a
 * process */
static UInt32 FwGate(UInt32 f)
{
    UInt32 cmd, cap;
    OSStatus err;
    long sa;
    int r, ring;
    if (!S || S->state != RV_ST_OK) return f;   /* no engine: nothing draws */
    r = LinkNow(&cmd, &cap, &err, &sa);
    ring = RvLinkRing(r);
    FenceBy(r);
    if (r != gFwSaid || cmd != gFwWordSaid) {
        const char *how = ring == RV_RINGS_FENCE ? "the ring (F5) as the settings say" : ring == RV_RINGS_BACK ?
                          "the ring (F5) as the settings say, the end of each commit read back before the CP is sent to it" :
                          "NO ring (F5 cleared): every frame through the registers";
        gFwSaid = r;
        gFwWordSaid = cmd;
        if (r == RV_LINK_SA)
            LogF("fast writes: the GPU's AGP command 0x%08lX (config 0x%02lX%s): AGP on, fast writes on now, but Sleep "
                 "Assistant turns them off on this Mac at its first pass (Gestalt 'UwFw' 0x%08lX): %s", (unsigned long)cmd,
                 (unsigned long)cap, S->dryRun ? ", a dry run's stand-in" : "", (unsigned long)sa, how);
        else if (r == RV_LINK_FWON || r == RV_LINK_FWOFF || r == RV_LINK_AGPOFF)
            LogF("fast writes: the GPU's AGP command 0x%08lX (config 0x%02lX%s): AGP %s, fast writes %s: %s",
                 (unsigned long)cmd, (unsigned long)cap, S->dryRun ? ", a dry run's stand-in" : "",
                 r == RV_LINK_AGPOFF ? "OFF" : "on", (cmd & kAgpCmdFw) ? "on" : "off", how);
        else if (r == RV_LINK_NOCAP)
            LogF("fast writes: the GPU (device-id 0x%04lX) has no AGP capability: %s", (unsigned long)S->device, how);
        else if (r == RV_LINK_READ)
            LogF("fast writes: !! the GPU's config space not read (error %ld%s): %s", (long)err,
                 cap ? ", in its AGP capability" : "", how);
        else
            LogF("fast writes: !! no Name Registry entry is this GPU's PCI function (vendor 0x1002, a display class, "
                 "device-id 0x%04lX, a config-space reg): %s", (unsigned long)S->device, how);
    }
    return ring == RV_RINGS_NONE ? f & ~RV_F_RING : f;
}

/* the link read again where the CP was brought up since this copy last looked (CpBringUp; RingForFrame, for another
 * process's copy): a game may have run across a sleep, and OS 9 wakes with AGP and fast writes off where no Sleep
 * Assistant turns them on again. Only the fence follows; a change of it is logged */
static void LinkAgain(void)
{
    UInt32 cmd, cap;
    OSStatus err;
    long sa;
    int was = RvHwFenceBack(), r = LinkNow(&cmd, &cap, &err, &sa);
    FenceBy(r);
    if (RvHwFenceBack() == was) return;
    LogF("F5: the AGP link changed since this process last read it: the GPU's AGP command 0x%08lX (error %ld), %s: from "
         "here on %s", (unsigned long)cmd, (long)err, r == RV_LINK_FWON ? "fast writes on" : r == RV_LINK_SA ?
         "fast writes on until Sleep Assistant's first pass" : r == RV_LINK_FWOFF ? "fast writes off" :
         r == RV_LINK_AGPOFF ? "AGP off" : "not known", RvHwFenceBack() ? "the end of each commit is read back before the "
         "CP is sent to it" : "a register read before the CP is sent to a commit, as ever with fast writes on");
}
/* HOSTTEST-END link */

static Boolean Disjoint(UInt32 a, UInt32 an, UInt32 b, UInt32 bn)
{
    return a + an <= b || b + bn <= a;
}

static void DecodeRBBM(UInt32 v, char *o, int max)
{
    static const struct { int bit; const char *name; } k[] = {
        { 8, "HIRQ_ON_RBB" }, { 9, "CPRQ_ON_RBB" }, { 10, "CFRQ_ON_RBB" }, { 11, "HIRQ_IN_RTBUF" }, { 12, "CPRQ_IN_RTBUF" },
        { 13, "CFRQ_IN_RTBUF" }, { 14, "CF_PIPE" }, { 15, "ENG_EV" }, { 16, "CP_CMDSTRM" }, { 17, "E2" }, { 18, "RB2D" },
        { 19, "RB3D" }, { 20, "VAP" }, { 21, "RE" }, { 22, "TAM" }, { 23, "TDM" }, { 24, "PB" }, { 25, "TIM" }, { 26, "GA" },
        { 27, "CBA2D" }, { 31, "GUI_ACTIVE" } };
    int i, pos, any = 0;
    pos = RvFmt(o, max, "FIFO free %lu; busy:", (unsigned long)(v & 0x7F));
    for (i = 0; i < (int)(sizeof(k) / sizeof(k[0])) && pos < max - 1; i++)
        if ((v >> k[i].bit) & 1) { pos += RvFmt(o + pos, max - pos, " %s", k[i].name); any = 1; }
    if (!any && pos < max - 1) RvFmt(o + pos, max - pos, " nothing (idle)");
}

/* Run 31, at startup after GpuCheck's checks of the low region passed: where the arena's upper region would end
 * (s->upperTop), or none (0, s->upperWhy says why). It never turns the engine off: without an upper region the arena
 * is its low region, as through run 30. The region is VRAM from arenaOff + arenaLow to the lowest of CONFIG_MEMSIZE,
 * MC_FB's end, what the CPU reaches (CONFIG_APER_SIZE, twice that with HDP_APER_CNTL, and the BAR) and arenaOff +
 * RV_ARENA_MAX, and it is checked as GpuCheck checks the low region: no surface, the screen (+its room), the cursor,
 * CRTC2, and the AGP
 * aperture in the GPU's space (MC_AGP_LOCATION) clear of it. Nothing here touches VRAM: UpperProbe proves it, at the
 * first context of a process that may use it. The AlBook port: every argument is a VRAM offset (fbEnd: MC_FB's last
 * byte), and the AGP aperture is compared in GPU addresses, the region's being s->fbBase plus its offsets; with fbBase
 * 0 (the MDD) each test is the one made through run 33 */
static void UpperDecide(RvShared *s, UInt32 fbEnd, UInt32 aperSize, UInt32 screenVram, UInt32 curVram, UInt32 crtc2Gen,
                        UInt32 crtc2Vram)
{
    UInt32 mem = RR(R_CONFIG_MEMSIZE), hp = RR(R_HOST_PATH_CNTL), agp = RR(R_MC_AGP_LOCATION);
    UInt32 agpStart = (agp & 0xFFFF) << 16, agpTop = (agp & 0xFFFF0000UL) | 0xFFFF;
    UInt32 cpu = (hp & HDP_APER_CNTL) ? 2 * aperSize : aperSize, top = s->arenaOff + RV_ARENA_MAX;
    UInt32 lo = s->arenaOff + s->arenaLow, room = s->screenRoom, n;
    int i;
    char what[60];
    s->upperTop = 0;
    what[0] = 0;
    if (mem < top) { top = mem; RvFmt(what, sizeof(what), "CONFIG_MEMSIZE"); }
    if (fbEnd != 0xFFFFFFFFUL && fbEnd + 1 < top) { top = fbEnd + 1; RvFmt(what, sizeof(what), "MC_FB's end"); }
    if (cpu < top) { top = cpu; RvFmt(what, sizeof(what), "the CPU's reach (aperture size%s)", (hp & HDP_APER_CNTL) ? " x 2" : ""); }
    if (s->vramSize < top) { top = s->vramSize; RvFmt(what, sizeof(what), "the VRAM BAR"); }
    if (!what[0]) RvFmt(what, sizeof(what), "the arena's most (%lu MB)", (unsigned long)(RV_ARENA_MAX >> 20));
    if (top <= lo) {
        RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: %s ends at 0x%08lX, not above the low region's end 0x%08lX", what,
              (unsigned long)top, (unsigned long)lo);
    } else {
        UInt32 sc = RR(R_SURFACE_CNTL);
        n = top - lo;
        if (top > aperSize && (sc & ((1UL << 22) | (1UL << 23))))     /* NONSURF_AP1_SWP_16BPP, _32BPP (radeon_reg.h) */
            RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: SURFACE_CNTL 0x%08lX swaps aperture 1 outside the surfaces, "
                  "and aperture 0 not (a texture written through it would reach the GPU in another byte order)",
                  (unsigned long)sc);
        else if (agpStart <= agpTop && agpStart <= s->fbBase + (top - 1) && agpTop >= s->fbBase)
            RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: the AGP aperture 0x%08lX-0x%08lX (MC_AGP_LOCATION 0x%08lX) "
                  "is within VRAM's addresses below 0x%08lX", (unsigned long)agpStart, (unsigned long)agpTop,
                  (unsigned long)agp, (unsigned long)(s->fbBase + top));
        else if (!Disjoint(lo, n, screenVram, room))
            RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: it is within %lu MB of the screen (0x%08lX)",
                  (unsigned long)(room >> 20), (unsigned long)screenVram);
        else if (!Disjoint(lo, n, curVram, 0x4000))
            RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: it holds the cursor image (0x%08lX)", (unsigned long)curVram);
        else if (((crtc2Gen >> 25) & 1) && !Disjoint(lo, n, crtc2Vram, room))
            RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: CRTC2 scans out near it (0x%08lX)", (unsigned long)crtc2Vram);
        else {
            for (i = 0; i < 8; i++) {
                UInt32 slo = RR(R_SURFACE0_LOWER + 16 * i), shi = RR(R_SURFACE0_LOWER + 4 + 16 * i);
                UInt32 info = RR(R_SURFACE0_LOWER + 8 + 16 * i);
                if ((info != 0 || shi > 0x1F) && !Disjoint(lo, n, slo, shi - slo + 1)) {
                    RvFmt(s->upperWhy, sizeof(s->upperWhy), "none: SURFACE%d 0x%08lX-0x%08lX covers it", i,
                          (unsigned long)slo, (unsigned long)shi);
                    break;
                }
            }
            if (i == 8) {
                s->upperTop = top;
                RvFmt(s->upperWhy, sizeof(s->upperWhy), "not yet probed (the first context of a process with \"arena 96\" "
                      "probes it)");
            }
        }
    }
    LogF("the arena's upper region: VRAM 0x%08lX-0x%08lX (%lu MB, to %s)%s; CONFIG_MEMSIZE %lu MB, CONFIG_APER_SIZE %lu MB, "
         "HOST_PATH_CNTL 0x%08lX (HDP_APER_CNTL %lu: aperture 1 reaches %s), MC_FB to VRAM 0x%08lX, MC_AGP_LOCATION 0x%08lX "
         "(the AGP aperture at GPU 0x%08lX-0x%08lX): %s", (unsigned long)lo,
         (unsigned long)(top > lo ? top - 1 : lo), (unsigned long)(top > lo ? (top - lo) >> 20 : 0), what,
         s->upperTop ? "" : " (NOT USED)", (unsigned long)(mem >> 20), (unsigned long)(aperSize >> 20), (unsigned long)hp,
         (unsigned long)((hp & HDP_APER_CNTL) != 0), (hp & HDP_APER_CNTL) ? "the VRAM above aperture 0's" :
         "the same VRAM as aperture 0", (unsigned long)fbEnd, (unsigned long)agp, (unsigned long)agpStart,
         (unsigned long)agpTop, s->upperWhy);
}

/* 2026-12-22, after UpperDecide: is there an extra room for textures (rv.h RvExtra), the VRAM between the screen's room
 * (16 MB; 4 MB on a 32 MB card) and the arena? Only where the arena is its low region alone, and with GpuCheck's own
 * checks of the arena: no surface, the cursor, CRTC2 (+its room) clear of it. It never turns the engine off. Nothing
 * here touches VRAM: ExtStart proves it, at the first context. (The PowerBook5,4's device tree has the first display's
 * memory at VRAM 0 and the second's at 0x02000000, where the arena begins: AlBook run 5's R3xx Info, ATY,Base of
 * ATY,Jasper_A and _B. The PowerBook6,7's has them at 0 and 0x01000000, ATY,Snowy_A and _B: iBook run 10) */
static void ExtDecide(RvShared *s, UInt32 screenVram, UInt32 curVram, UInt32 crtc2Gen, UInt32 crtc2Vram)
{
    UInt32 room = s->screenRoom, lo = (screenVram + room + 0xFFFFUL) & ~0xFFFFUL, top = s->arenaOff, n;
    char why[80];
    int i;
    s->extLo = s->extTop = 0;
    why[0] = 0;
    n = lo < top ? top - lo : 0;
    if (s->upperTop) RvFmt(why, sizeof(why), "the arena has its upper region");
    else if (screenVram >= top || n < 0x00100000UL) RvFmt(why, sizeof(why), "the screen's room reaches the arena");
    else if (n > RV_EXT_PAGES_MAX * RV_PAGE) RvFmt(why, sizeof(why), "it would be over 16 MB");
    else if (!Disjoint(lo, n, curVram, 0x4000)) RvFmt(why, sizeof(why), "it holds the cursor image");
    else if (((crtc2Gen >> 25) & 1) && !Disjoint(lo, n, crtc2Vram, room))
        RvFmt(why, sizeof(why), "CRTC2 scans out near it (0x%08lX)", (unsigned long)crtc2Vram);
    else
        for (i = 0; i < 8 && !why[0]; i++) {
            UInt32 slo = RR(R_SURFACE0_LOWER + 16 * i), shi = RR(R_SURFACE0_LOWER + 4 + 16 * i);
            UInt32 info = RR(R_SURFACE0_LOWER + 8 + 16 * i);
            if ((info != 0 || shi > 0x1F) && !Disjoint(lo, n, slo, shi - slo + 1))
                RvFmt(why, sizeof(why), "SURFACE%d 0x%08lX-0x%08lX covers it", i, (unsigned long)slo, (unsigned long)shi);
        }
    if (why[0]) {
        LogF("the extra room for textures (between the screen's %lu MB and the arena): none: %s",
             (unsigned long)(room >> 20), why);
        return;
    }
    s->extLo = lo;
    s->extTop = top;
    LogF("the extra room for textures: VRAM 0x%08lX-0x%08lX (%lu KB), clear of the screen (+%lu MB), the cursor, CRTC2 "
         "and every surface; not yet proven (the first context does that)", (unsigned long)lo, (unsigned long)(top - 1),
         (unsigned long)(n >> 10), (unsigned long)(room >> 20));
}

/* its state and allocator, once GpuCheck found it (s->extTop); lo is its first byte (a dry run's is its own) */
static void ExtNew(RvShared *s, UInt32 lo)
{
    if (!s->extTop) return;
    s->ext = (RvExtra *)NewPtrSysClear(sizeof(RvExtra));
    if (s->ext) RvAllocInit(&s->ext->a, lo, s->extTop - lo - RV_PAGE);  /* (the last page is the mark, never handed out) */
    LogF("the extra room: %s (%lu bytes, system heap), VRAM 0x%08lX-0x%08lX", s->ext ? "its records are made" :
         "NOT USED: no memory for its records", (unsigned long)sizeof(RvExtra), (unsigned long)lo,
         (unsigned long)(s->extTop - 1));
}

/* 2026-12-23: the layout for this card, from CONFIG_MEMSIZE, into the shared block. 64 MB
 * and more: the arena at 32 MB, its low region 32 MB, 16 MB kept for the screen, as every build through 1.0 had them.
 * From 32 MB to 64 MB: the arena at 16 MB, all of it its low region, 4 MB kept for the screen. Less: false, s->why
 * says so. Only the 32 MB layout is logged, so that the other cards' logs read word for word as they did */
static Boolean LayoutChoose(RvShared *s, UInt32 memSize)
{
    if (memSize >= 0x04000000UL) {
        s->arenaOff = kArenaOff64;
        s->arenaLow = kArenaLow64;
        s->screenRoom = kScreenRoom64;
    } else if (memSize >= 0x02000000UL) {
        s->arenaOff = kArenaOff32;
        s->arenaLow = kArenaLow32;
        s->screenRoom = kScreenRoom32;
        LogF("the layout for a card of %lu MB (CONFIG_MEMSIZE 0x%08lX): the arena from VRAM 0x%08lX, its low region %lu "
             "MB, and %lu MB kept free above the screen's start (a card of 64 MB or more: the arena from 0x%08lX, %lu MB "
             "kept)", (unsigned long)(memSize >> 20), (unsigned long)memSize, (unsigned long)s->arenaOff,
             (unsigned long)(s->arenaLow >> 20), (unsigned long)(s->screenRoom >> 20), (unsigned long)kArenaOff64,
             (unsigned long)(kScreenRoom64 >> 20));
    } else {
        s->arenaOff = s->arenaLow = s->screenRoom = 0;
        RvFmt(s->why, sizeof(s->why), "the card has %lu MB (CONFIG_MEMSIZE 0x%08lX): the arena needs a card of 32 MB "
              "or more", (unsigned long)(memSize >> 20), (unsigned long)memSize);
        return false;
    }
    if (s->arenaOff & (kArenaAlign - 1)) {
        RvFmt(s->why, sizeof(s->why), "the arena's start 0x%08lX is not a multiple of 256 KB, which the ring needs",
              (unsigned long)s->arenaOff);
        return false;
    }
    return true;
}

/* 3D Test v2's Preflight for the arena: every check logged, the first failure named in S->why. Returns whether the
 * GPU may be used.
 * The AlBook port: VRAM need not start at GPU address 0. s->fbBase is MC_FB_LOCATION's start, and every address the
 * engine gives the GPU is a VRAM offset plus it (rv_seq.c gRvFbBase, RingGPU). The map must pass QD Accel 1.0b4's
 * verdict (MapVerdict, which ran on the AlBook in its run 7): MC_FB's top not below its start, and the AGP aperture
 * clear of MC_FB (radeonfb's lockup map). The other checks are made in VRAM offsets: the screen, the cursor and CRTC2
 * each at its display base plus its offset, less MC_FB's start; and the arena must also be within CONFIG_MEMSIZE. The
 * MDD's 9600 reads MC_FB 0x07FF0000 (start 0) and the AGP aperture 0xE0000000-0xFFFFFFFF, so there every offset and
 * test is what it was through run 33; the PowerBook5,4 reads 0xBFFFB800 (start 0xB8000000) and the same aperture
 * (AlBook run 5's R3xx Info) */
static Boolean GpuCheck(RvShared *s)
{
    UInt32 le, fbLoc, fbStart, fbTop, fbEnd, agpLoc, agpStart, agpTop, memSize, aperSize, crtcOff, dispBase, curOff;
    UInt32 crtc2Gen, crtc2Off, crtc2Base, screenVram, curVram, crtc2Vram, surfCntl, st;
    UInt32 mode, aOff, aLow, room;
    int i;
    Boolean held = false;                       /* a second display's picture or a surface is in the arena, or near it */
    char o[200];

    gRvMMIO = (volatile UInt8 *)s->mmio;
    gRvVRAM = (volatile UInt8 *)s->vram;
    le = RR(R_PCI_CFG_MIRROR);
    LogF("GPU device 0x%04lX revision 0x%02lX, registers 0x%08lX, VRAM BAR 0x%08lX (%lu MB); oracle 0xF00 = 0x%08lX, "
         "expected 0x%08lX: %s", (unsigned long)s->device, (unsigned long)s->revision, (unsigned long)s->mmio,
         (unsigned long)s->vram, (unsigned long)(s->vramSize >> 20), (unsigned long)le,
         (unsigned long)((s->device << 16) | 0x1002), le == ((s->device << 16) | 0x1002) ? "PASS" : "FAIL");
    if (le != ((s->device << 16) | 0x1002)) { RvFmt(s->why, sizeof(s->why), "the MMIO oracle failed"); return false; }
    fbLoc = RR(R_MC_FB_LOCATION);
    fbStart = (fbLoc & 0xFFFF) << 16;
    fbTop = (fbLoc & 0xFFFF0000UL) | 0xFFFF;
    fbEnd = fbTop - fbStart;                    /* MC_FB's last byte as a VRAM offset (once its top is not below its start) */
    agpLoc = RR(R_MC_AGP_LOCATION);
    agpStart = (agpLoc & 0xFFFF) << 16;
    agpTop = (agpLoc & 0xFFFF0000UL) | 0xFFFF;
    memSize = RR(R_CONFIG_MEMSIZE);
    aperSize = RR(R_CONFIG_APER_SIZE);
    crtcOff = RR(R_CRTC_OFFSET) & 0x07FFFFFFUL;
    dispBase = RR(R_DISPLAY_BASE_ADDR);
    curOff = RR(R_CUR_OFFSET) & 0x07FFFFFFUL;
    crtc2Gen = RR(R_CRTC2_GEN_CNTL);
    crtc2Off = RR(R_CRTC2_OFFSET) & 0x07FFFFFFUL;
    crtc2Base = RR(R_CRTC2_DISPLAY_BASE_ADDR);
    screenVram = dispBase + crtcOff - fbStart;  /* CRTC_OFFSET, CUR_OFFSET and CRTC2_OFFSET are relative to their CRTC's */
    curVram = dispBase + curOff - fbStart;      /* display base (radeon_legacy_crtc.c, radeon_cursor.c) */
    crtc2Vram = crtc2Base + crtc2Off - fbStart;
    surfCntl = RR(R_SURFACE_CNTL);
    LogF("MC_FB_LOCATION 0x%08lX (VRAM at GPU 0x%08lX-0x%08lX), MC_AGP_LOCATION 0x%08lX (GPU 0x%08lX-0x%08lX), "
         "CONFIG_MEMSIZE 0x%08lX, CONFIG_APER_SIZE 0x%08lX, HOST_PATH_CNTL 0x%08lX; in VRAM offsets: CRTC1 scanout "
         "0x%08lX (DISPLAY_BASE_ADDR 0x%08lX), the cursor 0x%08lX (CUR_OFFSET 0x%08lX), CRTC2_GEN_CNTL 0x%08lX "
         "(CRTC2_EN %lu) CRTC2 0x%08lX (CRTC2_DISPLAY_BASE_ADDR 0x%08lX, CRTC2_OFFSET 0x%08lX); SURFACE_CNTL 0x%08lX",
         (unsigned long)fbLoc, (unsigned long)fbStart, (unsigned long)fbTop, (unsigned long)agpLoc,
         (unsigned long)agpStart, (unsigned long)agpTop, (unsigned long)memSize, (unsigned long)aperSize,
         (unsigned long)RR(R_HOST_PATH_CNTL), (unsigned long)screenVram, (unsigned long)dispBase, (unsigned long)curVram,
         (unsigned long)curOff, (unsigned long)crtc2Gen, (unsigned long)((crtc2Gen >> 25) & 1), (unsigned long)crtc2Vram,
         (unsigned long)crtc2Base, (unsigned long)crtc2Off, (unsigned long)surfCntl);
    if (fbTop < fbStart) {
        RvFmt(s->why, sizeof(s->why), "MC_FB_LOCATION 0x%08lX: its top is below its start", (unsigned long)fbLoc);
        return false;
    }
    if (agpTop >= agpStart && agpStart <= fbTop && fbStart <= agpTop) {
        RvFmt(s->why, sizeof(s->why), "the AGP aperture 0x%08lX-0x%08lX overlaps VRAM's GPU addresses 0x%08lX-0x%08lX "
              "(radeonfb's lockup map)", (unsigned long)agpStart, (unsigned long)agpTop, (unsigned long)fbStart,
              (unsigned long)fbTop);
        return false;
    }
    s->fbBase = fbStart;
    gRvFbBase = fbStart;
    LogF("VRAM's GPU address 0x%08lX (MC_FB's start): every address the engine gives the GPU is a VRAM offset plus "
         "it%s", (unsigned long)fbStart, fbStart ? "" : " (0: each offset is its own address)");
    if (surfCntl & ((1UL << 20) | (1UL << 21))) {
        RvFmt(s->why, sizeof(s->why), "SURFACE_CNTL swaps aperture 0 outside the surfaces");
        return false;
    }
    if (!LayoutChoose(s, memSize)) return false;        /* 2026-12-23: the arena and the screen's room follow the card */
    aOff = s->arenaOff;
    aLow = s->arenaLow;
    room = s->screenRoom;
    if (aOff + aLow - 1 > fbEnd || aOff + aLow > aperSize || aOff + aLow > s->vramSize || aOff + aLow > memSize) {
        RvFmt(s->why, sizeof(s->why), "the arena 0x%08lX-0x%08lX is outside MC_FB, aperture 0, the VRAM BAR or the "
              "card's memory (CONFIG_MEMSIZE)", (unsigned long)aOff, (unsigned long)(aOff + aLow - 1));
        return false;
    }
    for (i = 0; i < 8; i++) {
        UInt32 lo = RR(R_SURFACE0_LOWER + 16 * i), hi = RR(R_SURFACE0_LOWER + 4 + 16 * i), info = RR(R_SURFACE0_LOWER + 8 + 16 * i);
        Boolean used = info != 0 || hi > 0x1F;
        if (used) LogF("  SURFACE%d 0x%08lX-0x%08lX info 0x%08lX%s", i, (unsigned long)lo, (unsigned long)hi,
                       (unsigned long)info, Disjoint(aOff, aLow, lo, hi - lo + 1) ? " (clear of the arena)" :
                       " OVERLAPS THE ARENA");
        if (used && !Disjoint(aOff, aLow, lo, hi - lo + 1)) held = true;
    }
    if (!Disjoint(aOff, aLow, screenVram, room)) {
        RvFmt(s->why, sizeof(s->why), "the arena is within %lu MB of the screen", (unsigned long)(room >> 20));
        return false;
    }
    if (!Disjoint(aOff, aLow, curVram, 0x4000)) { RvFmt(s->why, sizeof(s->why), "the arena holds the cursor image"); return false; }
    /* 2026-12-27: a second display's picture, or a surface, in the arena is no reason to do without 3D until restart (as
     * it was through the build of 00:20 that day): each context's creation holds that memory back as the display is
     * then (HeadHold) */
    if (((crtc2Gen >> 25) & 1) && !Disjoint(aOff, aLow, crtc2Vram, room)) held = true;
    st = RR(R_RBBM_STATUS);
    DecodeRBBM(st, o, (int)sizeof(o));
    LogF("the arena VRAM 0x%08lX-0x%08lX (%lu MB) is clear of %s (+%lu MB)%s; "
         "RBBM_STATUS 0x%08lX: %s", (unsigned long)aOff, (unsigned long)(aOff + aLow - 1), (unsigned long)(aLow >> 20),
         held ? "the screen" : "every surface, the screen", (unsigned long)(room >> 20), held ? " and the cursor, but a "
         "second display is in it or near it: its memory is held back when a program draws in 3D" : ", the cursor and CRTC2",
         (unsigned long)st, o);
    UpperDecide(s, fbEnd, aperSize, screenVram, curVram, crtc2Gen, crtc2Vram);  /* run 31: logged; never a failure */
    ExtDecide(s, screenVram, curVram, crtc2Gen, crtc2Vram);     /* 2026-12-22: the same */
    {                                           /* idle (the engine is not "on" yet, so not RvWaitIdle) */
        AbsoluteTime t0 = UpTime();
        while (((st = RR(R_RBBM_STATUS)) & RBBM_FIFO_MASK) < 64 || (st & RBBM_GUI_ACTIVE))
            if (RvElapsedUs(t0) > kTimeoutUs) {
                DecodeRBBM(st, o, (int)sizeof(o));
                RvFmt(s->why, sizeof(s->why), "the engine did not go idle in 250 ms (RBBM_STATUS 0x%08lX)", (unsigned long)st);
                LogF("the engine did not go idle: %s", o);
                return false;
            }
    }
    /* the 2D destination cache mode the swap needs (QD Accel sets it at startup; without QD Accel this does) */
    mode = RR(R2D_RB2D_DSTCACHE_MODE);
    if ((mode & R2D_DSTCACHE_MODE_BITS) != R2D_DSTCACHE_MODE_BITS) {
        WR(R2D_RB2D_DSTCACHE_MODE, mode | R2D_DSTCACHE_MODE_BITS);
        LogF("RB2D_DSTCACHE_MODE 0x%08lX: AUTOFLUSH and DC_DISABLE_IGNORE_PE set (QD Accel's startup value)",
             (unsigned long)mode);
    }
    return true;
}

/* The AlBook port, a dry run: GpuCheck rehearsed on a register file that holds a card's measured values, so that its
 * map checks run in QEMU; the simulated GPU's own registers are not touched. The MDD's 9600: R3xx Info v1 (2026-11-23,
 * 32 bpp: its surfaces, CRTC2 and RBBM_STATUS) and run 32's engine log (the rest); the PowerBook5,4's Mobility 9700,
 * with RV_DRYRUN_ALBOOK in Extensions: AlBook run 5's R3xx Info; the PowerBook6,7's Mobility 9550, with
 * RV_DRYRUN_IBOOK (2026-12-23): iBook run 10's second R3xx Info (Snowy, 1024 x 768 in Millions). GpuCheck and
 * UpperDecide read and write registers only (never VRAM, whose BAR address is the card's and not mapped here). Returns
 * GpuCheck's answer: on success s->fbBase and the layout are that card's, and on failure s->why says why */
typedef struct { UInt32 reg, v; } RvRegVal;
enum { kMapMdd = 0, kMapAlBook = 1, kMapIBook = 2 };
static const RvRegVal kRehearseMdd[] = {
    { R_PCI_CFG_MIRROR, 0x41501002UL }, { R_MC_FB_LOCATION, 0x07FF0000UL }, { R_MC_AGP_LOCATION, 0xFFFFE000UL },
    { R_CONFIG_MEMSIZE, 0x08000000UL }, { R_CONFIG_APER_SIZE, 0x04000000UL }, { R_HOST_PATH_CNTL, 0x00800000UL },
    { R_DISPLAY_BASE_ADDR, 0 }, { R_CRTC_OFFSET, 0x00010000UL }, { R_CUR_OFFSET, 0x00004000UL },
    { R_CRTC2_GEN_CNTL, 0x00000600UL }, { R_CRTC2_OFFSET, 0 }, { R_CRTC2_DISPLAY_BASE_ADDR, 0 }, { R_SURFACE_CNTL, 0 },
    { R_RBBM_STATUS, 0x00000140UL }, { R_SURFACE0_LOWER + 16 * 7, 0x00010000UL },
    { R_SURFACE0_LOWER + 16 * 7 + 4, 0x006FBFFFUL }, { R_SURFACE0_LOWER + 16 * 7 + 8, 0x03A10360UL } };
static const RvRegVal kRehearseAlBook[] = {
    { R_PCI_CFG_MIRROR, 0x4E501002UL }, { R_MC_FB_LOCATION, 0xBFFFB800UL }, { R_MC_AGP_LOCATION, 0xFFFFE000UL },
    { R_CONFIG_MEMSIZE, 0x04000000UL }, { R_CONFIG_APER_SIZE, 0x04000000UL }, { R_HOST_PATH_CNTL, 0x70800000UL },
    { R_DISPLAY_BASE_ADDR, 0xB8000000UL }, { R_CRTC_OFFSET, 0x00010000UL }, { R_CUR_OFFSET, 0x00004000UL },
    { R_CRTC2_GEN_CNTL, 0x04000200UL }, { R_CRTC2_OFFSET, 0 }, { R_CRTC2_DISPLAY_BASE_ADDR, 0xB8000000UL },
    { R_SURFACE_CNTL, 0 }, { R_RBBM_STATUS, 0x00000140UL }, { R_SURFACE0_LOWER + 16 * 7, 0x00010000UL },
    { R_SURFACE0_LOWER + 16 * 7 + 4, 0x0043B7FFUL }, { R_SURFACE0_LOWER + 16 * 7 + 8, 0x03A10280UL } };
static const RvRegVal kRehearseIBook[] = {
    { R_PCI_CFG_MIRROR, 0x4E561002UL }, { R_MC_FB_LOCATION, 0x07FF0000UL }, { R_MC_AGP_LOCATION, 0xFFFFE000UL },
    { R_CONFIG_MEMSIZE, 0x02000000UL }, { R_CONFIG_APER_SIZE, 0x04000000UL }, { R_HOST_PATH_CNTL, 0x70800000UL },
    { R_DISPLAY_BASE_ADDR, 0 }, { R_CRTC_OFFSET, 0x00010000UL }, { R_CUR_OFFSET, 0x00004000UL },
    { R_CRTC2_GEN_CNTL, 0x04000200UL }, { R_CRTC2_OFFSET, 0 }, { R_CRTC2_DISPLAY_BASE_ADDR, 0 },
    { R_SURFACE_CNTL, 0 }, { R_RBBM_STATUS, 0x00000140UL }, { R_SURFACE0_LOWER + 16 * 7, 0x00010000UL },
    { R_SURFACE0_LOWER + 16 * 7 + 4, 0x0030FFFFUL }, { R_SURFACE0_LOWER + 16 * 7 + 8, 0x03A10200UL } };

/* A dry run's second display (2026-12-27, QEMU), by a file in Extensions beside RV_DRYRUN; never looked for with a GPU:
 *   kDryHeadFile    an extended desktop's, on from the start: CRTC2 and SURFACE6 as the card's driver would set them (its
 *                   picture in the second head's half of VRAM, 64 KB up), and the memory of the picture filled with a
 *                   pattern that is read back as each process quits (DryHeadCheck);
 *   kDryMirrorFile  mirrored: CRTC2 on the main screen's picture;
 *   kDryLaterFile   none yet, but the simulated card has the memory for one: R3xx RAVE Test turns it on.
 * With the first and the third the simulated arena is as large as the card's, and the rehearsal's own. A 20-inch
 * Cinema Display on the two larger cards (its surface as SURFACE7 on the FW800); 1024 x 768 in Millions on the iBook's */
#define kDryHeadFile    "R3xx RAVE Dry Head"
#define kDryMirrorFile  "R3xx RAVE Dry Mirror"
#define kDryLaterFile   "R3xx RAVE Dry Head Later"
#define kDryUpper       0x01000000UL            /* the simulated upper region then: 16 MB, of which a display takes 12 */
enum { kDryHeadNone = 0, kDryHeadOn, kDryHeadMirror, kDryHeadLater };

static int DryHeadAsked(void)
{
    return ExtFilePresent(kDryHeadFile) ? kDryHeadOn : ExtFilePresent(kDryMirrorFile) ? kDryHeadMirror :
           ExtFilePresent(kDryLaterFile) ? kDryHeadLater : kDryHeadNone;
}

static void DryHeadRegs(int map, int head)
{
    UInt32 at = (map == kMapIBook ? 0x01000000UL : map == kMapAlBook ? 0x02000000UL : 0x04000000UL) + 0x10000UL;
    UInt32 px = map == kMapIBook ? 1024UL : 1728UL, rows = map == kMapIBook ? 768UL : 1050UL;
    if (head != kDryHeadOn && head != kDryHeadMirror) return;
    if (head == kDryHeadMirror) {
        at = 0x10000UL;
        if (map == kMapAlBook) { px = 1280UL; rows = 854UL; }
    }
    WR(R_CRTC2_DISPLAY_BASE_ADDR, map == kMapAlBook ? 0xB8000000UL : 0);
    WR(R_CRTC2_OFFSET, at);
    WR(R_CRTC2_OFFSET_CNTL, 0x00208200UL);      /* tiled, as CRTC1's (iBook run 10) */
    WR(R_CRTC2_PITCH, px / 8UL);
    WR(R_CRTC2_V_TOTAL_DISP, (rows - 1UL) << 16 | (rows + 30UL));
    WR(R_CRTC2_GEN_CNTL, CRTC2_EN | 0x600UL);
    WR(R_SURFACE0_LOWER + 16 * 6, at);
    WR(R_SURFACE0_LOWER + 16 * 6 + 4, at + ((px * 4UL * rows + 2047UL) & ~2047UL) - 1UL);
    WR(R_SURFACE0_LOWER + 16 * 6 + 8, 0x03A10000UL | (px * 4UL / 8UL));
}

static Boolean DryRehearse(RvShared *s, int map, int head)
{
    const RvRegVal *t = map == kMapIBook ? kRehearseIBook : map == kMapAlBook ? kRehearseAlBook : kRehearseMdd;
    int n = map == kMapIBook ? (int)(sizeof(kRehearseIBook) / sizeof(kRehearseIBook[0])) :
            map == kMapAlBook ? (int)(sizeof(kRehearseAlBook) / sizeof(kRehearseAlBook[0])) :
                                (int)(sizeof(kRehearseMdd) / sizeof(kRehearseMdd[0])), i;
    UInt8 *regs = (UInt8 *)NewPtrSysClear(0x10000);
    Boolean ok;
    if (!regs) { RvFmt(s->why, sizeof(s->why), "a dry run could not allocate its rehearsal's registers"); return false; }
    gRvMMIO = (volatile UInt8 *)regs;
    for (i = 0; i < 8; i++) WR(R_SURFACE0_LOWER + 4 + 16 * i, 0x1FUL);    /* an unused surface reads 0-0x1F on both */
    for (i = 0; i < n; i++) WR(t[i].reg, t[i].v);
    DryHeadRegs(map, head);
    s->mmio = (UInt32)regs;
    s->vram = map == kMapAlBook ? 0xB8000000UL : 0x98000000UL;
    s->vramSize = 0x08000000UL;
    s->device = map == kMapIBook ? 0x4E56UL : map == kMapAlBook ? 0x4E50UL : 0x4150UL;
    s->revision = 0;
    LogF("DRY RUN: GpuCheck rehearsed on %s registers as measured (a register file in RAM; VRAM is not touched)",
         map == kMapIBook ? "the PowerBook6,7's" : map == kMapAlBook ? "the PowerBook5,4's" : "the MDD 9600's");
    ok = GpuCheck(s);
    LogF("DRY RUN: the rehearsal %s%s%s", ok ? "PASSED" : "FAILED", ok ? "" : ": ", ok ? "" : s->why);
    DisposePtr((Ptr)regs);
    gRvMMIO = NULL;
    gRvVRAM = NULL;
    return ok;
}

/* the pattern in a dry run's second display (kDryHeadFile): each word its own VRAM offset, turned over. fill: written, once
 * a boot; else read back as a process quits: the engine's own writes (the ring, textures, vertices, a probe) must never
 * have been there. (Where the GPU would write is the ring check's: RvRingAudit's hole.) The picture is VRAM [lo, hi) */
static UInt32 gDryPicLo = 0, gDryPicHi = 0;     /* this copy's view of it: 0, 0 without the file */

static void DryHeadCheck(const char *when, Boolean fill)
{
    UInt32 o, bad = 0, first = 0;
    for (o = gDryPicLo; o < gDryPicHi; o += 4) {
        volatile UInt32 *p = (volatile UInt32 *)(gRvVRAM + o);
        if (fill) *p = ~o;
        else if (*p != ~o && !bad++) first = o;
    }
    if (gDryPicHi <= gDryPicLo) return;
    if (bad)
        LogF("DRY RUN: THE ENGINE WROTE IN THE SECOND DISPLAY'S PICTURE, VRAM 0x%08lX-0x%08lX: %lu word(s) changed, the first "
             "at 0x%08lX (%s)", (unsigned long)gDryPicLo, (unsigned long)(gDryPicHi - 1UL), (unsigned long)bad,
             (unsigned long)first, when);
    else
        LogF("DRY RUN: the second display's picture, VRAM 0x%08lX-0x%08lX, %s (%s)", (unsigned long)gDryPicLo,
             (unsigned long)(gDryPicHi - 1UL), fill ? "filled with a pattern" : "is untouched", when);
}

/* The shared block: found through Gestalt 'R3rv', or created (system heap) by the first instance after startup, which
 * also finds the GPU (or sets up a dry run) and checks the arena. *created says which. */
static RvShared *SharedGet(Boolean *created)
{
    long r = 0;
    RvShared *s;
    UInt32 mmio, vram, vsz, dev, rev, ref;
    Boolean gpu, dry;

    *created = false;
    if (Gestalt(RV_GESTALT, &r) == noErr && r) {
        s = (RvShared *)r;
        if (s->magic == RV_MAGIC && s->version == RV_SHARED_VER && s->size == sizeof(RvShared)) return s;
        /* another build's block (R3xx RAVE replaced without a restart): a second allocator over the same arena would
         * hand out VRAM the first one's processes are using, so this copy stays out until the next restart */
        gSharedOther = true;
        return NULL;
    }
    s = (RvShared *)NewPtrSysClear(sizeof(RvShared));
    if (!s) return NULL;
    *created = true;
    s->magic = RV_MAGIC;
    s->version = RV_SHARED_VER;
    s->size = sizeof(RvShared);
    s->state = RV_ST_NOGPU;
    s->vbFaceFlip = RV_FACE_FLIP;               /* (the self-test checks it, where there is a ring: rv_gl.c) */
    LogLocate(true);
    gpu = FindGPU(&mmio, &vram, &vsz, &dev, &rev, &ref);
    s->bus.refKHz = ref;                        /* iBook run 19: BusLog's clocks (0: none found) */
    dry = ExtFilePresent(RV_DRYRUN);
    LogF("==== %s %s (built %s %s): shared block created (%lu bytes, system heap); GPU %s%s ====", RV_NAME, RV_VER,
         __DATE__, __TIME__, (unsigned long)sizeof(RvShared), gpu ? "found" : "not found",
         dry ? "; \"" RV_DRYRUN "\" is in Extensions" : "");
    /* the RV350s, one pipe (Linux's CHIP_RV350): 0x4150-0x4157, and (the AlBook port) the mobility parts 0x4E50-0x4E57,
     * the PowerBook5,4's Mobility 9700 being 0x4E50 */
    if (gpu && ((dev & 0xFFF8UL) == 0x4150UL || (dev & 0xFFF8UL) == 0x4E50UL)) {
        s->mmio = mmio;
        s->vram = vram;
        s->vramSize = vsz;
        s->device = dev;
        s->revision = rev;
#if RV_DIAG32
        gRvWT = &s->wt;                         /* AlBook run 32: GpuCheck's writes are the engine's too (the tracker) */
#endif
        if (GpuCheck(s)) {
            /* run 31: the allocator spans the upper region if there is one, its limit at the low region until
             * UpperProbe proves the rest */
            RvAllocInit(&s->alloc, s->arenaOff, s->upperTop ? s->upperTop - s->arenaOff : s->arenaLow);
            (void)RvAllocSetLow(&s->alloc, s->arenaLow);
            ExtNew(s, s->extLo);
            s->state = RV_ST_OK;
        }
    } else if (dry) {
        /* QEMU: registers (64 KB) and an arena (kDryArena) in RAM; RBBM_STATUS reads 64 free, idle (lwbrx of 40 00 00 00).
         * The AlBook port: GpuCheck is rehearsed first (DryRehearse); with RV_DRYRUN_ALBOOK the simulated GPU also takes
         * the PowerBook5,4's map, VRAM at GPU 0xB8000000: its MC_FB_LOCATION and DISPLAY_BASE_ADDR in the simulated
         * registers (SurfDerive, SurfStill and the flip read them), and every address the engine sends carries the base
         * (Commit's ring check, RvRingAudit). Without it the simulated registers are as they were through run 33.
         * 2026-12-23, RV_DRYRUN_IBOOK: the PowerBook6,7's map, VRAM at GPU 0 as on the MDD, its layout the 32 MB one (the
         * arena from 16 MB, and the rehearsal's own: no upper region), and the extra room below the arena as the AlBook's */
        int map = ExtFilePresent(RV_DRYRUN_IBOOK) ? kMapIBook : ExtFilePresent(RV_DRYRUN_ALBOOK) ? kMapAlBook : kMapMdd;
        int head = DryHeadAsked();                      /* 2026-12-27: a second display (DryHeadRegs) */
        Boolean albook = map == kMapAlBook, ibook = map == kMapIBook, room = head == kDryHeadOn || head == kDryHeadLater;
        UInt32 below = (albook || ibook) ? kDryExt : 0; /* the extra room, below the arena in the same block */
        UInt32 arena = kDryArena, low = ibook ? kDryArena : kDryLow, past = 0;
        UInt8 *regs = (UInt8 *)NewPtrSysClear(0x10000), *ram = NULL;
        Boolean ok = regs && DryRehearse(s, map, head);
        if (ok && room) {                               /* with room for a second display: the card's own low region, and
                                                         * an upper one only where the rehearsal found it */
            low = s->arenaLow;
            arena = low + (s->upperTop ? kDryUpper : 0);
            if (map == kMapMdd && !s->upperTop) past = kDryUpper;       /* the display's memory, above the arena */
            if (s->extTop) below = kDryExt;
        }
        if (ok) ram = (UInt8 *)NewPtrSysClear((Size)(below + arena + past));
        if (ok && ram) {
            regs[R_RBBM_STATUS] = 0x40;
            s->dryRun = 1;
            s->ring.dry = 1;                            /* F5: no CP; RB_RPTR follows RB_WPTR at each commit */
            s->mmio = (UInt32)regs;
            s->vram = (UInt32)ram + below - s->arenaOff;    /* so that vram + an arena offset lands in ram */
            s->vramSize = s->arenaOff + arena + past;
            s->device = ibook ? 0x4E56UL : albook ? 0x4E50UL : 0x4150UL;
            gRvMMIO = (volatile UInt8 *)s->mmio;
            gRvVRAM = (volatile UInt8 *)s->vram;
#if RV_DIAG32
            gRvWT = &s->wt;                     /* AlBook run 32: after the rehearsal, whose registers are gone */
#endif
            /* AlBook run 31: the clocks' PLL registers, simulated (rv_hw.c gRvDryPll): SCLK_CNTL as the AlBook reads it
             * at launch and after the wake (Sleep Trace, run 30); SCLK_CNTL2 a stand-in, radeonfb's RV350 dynamic mode
             * (its three MAX_DYN_STOP_LAT bits, no force bit), since no log has read the AlBook's. The iBook: SCLK_CNTL
             * as Snowy leaves it (iBook run 10's R3xx Info), SCLK_CNTL2 the same stand-in */
            s->clk.dryPll[PLL_SCLK_CNTL] = ibook ? 0x00A00002UL : 0x00A07FFAUL;
            s->clk.dryPll[PLL_SCLK_CNTL2] = SCLK2_MAX_DYN_STOP_LAT;
            if (ibook) {                        /* iBook run 19: BusLog's clocks as iBook run 10's R3xx Info read them */
                s->clk.dryPll[PLL_M_SPLL_REF_FB_DIV] = 0x025DA30CUL;
                s->clk.dryPll[PLL_MCLK_CNTL] = 0x001F2323UL;
                s->bus.refKHz = 27000UL;
            }
            gRvDryPll = s->clk.dryPll;
            if (albook) {
                WR(R_MC_FB_LOCATION, 0xBFFFB800UL);
                WR(R_DISPLAY_BASE_ADDR, 0xB8000000UL);
            }
            if (head != kDryHeadNone) {
                WR(R_CONFIG_APER_SIZE, 0x04000000UL);
                DryHeadRegs(map, head);
                LogF("DRY RUN: a second display: %s; %lu KB of VRAM simulated above the arena's start, %lu KB of it the "
                     "low region", head == kDryHeadOn ? "\"" kDryHeadFile "\", an extended desktop's from the start" :
                     head == kDryHeadMirror ? "\"" kDryMirrorFile "\", mirrored" : "\"" kDryLaterFile "\", none yet",
                     (unsigned long)((arena + past) >> 10), (unsigned long)(low >> 10));
            }
            RvAllocInit(&s->alloc, s->arenaOff, arena);
            (void)RvAllocSetLow(&s->alloc, low);
            if (arena > low) {                          /* run 31: the last 4 MB (with room for a display, 16) stand for
                                                         * the upper region. The iBook's: none, as on the card, all of it
                                                         * low (s->upperTop 0, s->upperWhy the rehearsal's) */
                s->upperTop = s->arenaOff + arena;
                RvFmt(s->upperWhy, sizeof(s->upperWhy), "not yet probed (a dry run's: simulated RAM)");
            }
            if (below) ExtNew(s, s->arenaOff - below);  /* (s->extTop: the rehearsal found the card's) */
            s->state = RV_ST_OK;
            if (ibook)
                LogF("DRY RUN: the GPU is simulated in RAM (registers 0x%08lX, arena 0x%08lX, %lu KB, all of it its low "
                     "region, as on the card); nothing reaches a card, nothing is shown; the PowerBook6,7's map, VRAM at "
                     "GPU 0x%08lX", (unsigned long)regs, (unsigned long)(ram + below), (unsigned long)(arena >> 10),
                     (unsigned long)s->fbBase);
            else
                LogF("DRY RUN: the GPU is simulated in RAM (registers 0x%08lX, arena 0x%08lX, %lu KB, the last %lu KB its "
                     "upper region); nothing reaches a card, nothing is shown; %s map, VRAM at GPU 0x%08lX",
                     (unsigned long)regs, (unsigned long)(ram + below), (unsigned long)(arena >> 10),
                     (unsigned long)((arena - low) >> 10), albook ? "the PowerBook5,4's" : "the MDD's",
                     (unsigned long)s->fbBase);
        } else {
            if (regs) DisposePtr((Ptr)regs);
            if (ram) DisposePtr((Ptr)ram);
            if (!s->why[0]) RvFmt(s->why, sizeof(s->why), "a dry run could not allocate its simulated GPU");
        }
    } else if (gpu) {
        RvFmt(s->why, sizeof(s->why), "device 0x%04lX is not an RV350 (9550/9600, Mobility 9600/9700): this build "
              "programs one pipe", (unsigned long)dev);
    } else {
        RvFmt(s->why, sizeof(s->why), "no R3xx in the Name Registry (and no \"%s\" in Extensions)", RV_DRYRUN);
    }
    if (s->state != RV_ST_OK) LogF("NOT REGISTERING: %s", s->why);
    if (NewGestaltValue(RV_GESTALT, (long)s) != noErr) (void)ReplaceGestaltValue(RV_GESTALT, (long)s);
    return s;
}

int RvEngineOn(void)
{
    return S != NULL && S->state == RV_ST_OK;
}

#if RV_DIAG32
static Boolean WaitIdle3D(void);                /* below: AlBook run 32's re-init (the cpdown region's end) uses them */
static void    EngineOff(const char *why);
#endif

/* HOSTTEST-BEGIN cpdown */
/* (hosttest/run.sh cuts this region and the "cp" region below into hosttest/cplife.c: hwtest.c drives them against its
 * simulated command processor, so the code between the markers must compile with only hosttest/cp_head.h around it) */
/* The CP (F5) stopped: CP Test v2's stop, logged decoded. Whenever the engine set it up, or a queue is on whoever turned
 * it on (a failure stops everything before a reset). Returns whether it stopped clean (no unit at work, its queue
 * empty); true when there was nothing to stop. Not clean: it would resume mid-stream, so nothing may be reset (Linux
 * r300.c: a CP reset can hard-lock the computer), and that answer sticks for the boot (notClean). */
static Boolean CpDown(const char *when)
{
    RvCpRegs a;
    Boolean streamIdle = false, clean;
    UInt32 csq;
    char o1[300], o2[160];
    RvHwRingDrop();
    if (!S) return true;
    if (S->ring.notClean) return false;
    /* a dry run stops its simulated CP the same way (RAM registers: quiet at once, RB_RPTR to 0 as on this chip) */
    csq = RR(R_CP_CSQ_CNTL);
    if (!S->ring.up && !(csq >> 28)) return true;  /* nothing set up by the engine, and no queue on */
    clean = RvCpStop(&a, &streamIdle);
    S->ring.paused = 0;
    if (!clean) S->ring.notClean = 1;
    RvDecodeCSQCntl(a.csqCntl, o1, (int)sizeof(o1));
    LogF("the command processor stopped (%s)%s: its command stream %s before the stop; then CP_CSQ_CNTL 0x%08lX (%s)",
         when, S->ring.dry ? " (DRY RUN: simulated)" : "", streamIdle ? "was idle" : "was STILL BUSY 250 ms",
         (unsigned long)a.csqCntl, o1);
    RvDecodeCSQMode(a.csqMode, o1, (int)sizeof(o1));
    LogF("  CP_CSQ_MODE 0x%08lX (%s)", (unsigned long)a.csqMode, o1);
    RvDecodeCPStat(a.cpStat, o1, (int)sizeof(o1));
    RvDecodeCSQStat(a.csqStat, o2, (int)sizeof(o2));
    /* RB_RPTR moved (run 5: to 0) with RB_WPTR at the last commit is this chip's stop (hardware run 5), not work left:
     * the next bring-up knows it for the engine's own (RvCpNotOurs) */
    LogF("  CP_STAT 0x%08lX (%s); CP_CSQ_STAT 0x%08lX (%s); RB_RPTR %lu, RB_WPTR %lu, the last commit %lu: %s",
         (unsigned long)a.cpStat, o1, (unsigned long)a.csqStat, o2, (unsigned long)(a.rbRptr & RB_PTR_MASK),
         (unsigned long)(a.rbWptr & RB_PTR_MASK), (unsigned long)S->ring.committed,
         clean ? "stopped clean" : "NOT CLEAN: it would resume mid-stream");
    return clean;
}

/* ==== AlBook run 31 (2026-12-14): the engine's clocks, and the jam a stop that was not clean leaves ================
 * [measured: AlBook run 30, 2026-12-14, and the runs before it] After the wake UT's 3D stops in its first frames
 * (runs 26 to 30) with GA busy (and VAP in run 30), and the CP's stop is not clean. Runs 28 and 29 left the RBBM FIFO
 * empty (free 64) and UT's Command-Q then quit fine; run 30 left it full (free 0) and the Command-Q hung the Mac in the
 * display driver's mode change. SCLK_CNTL reads 0x00A07FFA at launch and after the wake (Sleep Trace, run 30): every
 * engine block's clock gated while idle but VAP's and VIP's. SCLK_CNTL2 (the TCL's, GA's and CBA's gating) has never
 * been read. ATI's own driver forces every engine clock on before the sleep (SCLK_CNTL 0xFEFFFFF8 in Sleep Trace's S
 * snapshot) and gates them again at the wake; radeonfb's RV350 radeon_pm_disable_dynamic_mode forces the same sixteen
 * SCLK_CNTL bits and SCLK_CNTL2's three; Linux r300_clock_startup forces CP, VIP and (RV350) VAP.
 * The clocks' question: with every engine clock forced on while the engine uses the CP, does UT's 3D still stop after
 * the wake? ClkForce, at each bring-up: both registers read as found and logged decoded (before the sleep and after the
 * wake: the comparison no log has made), then forced. ClkPutBack, when the last context goes and the CP stopped clean:
 * the force bits back as found, so the sleep and the wake meet the clocks as ATI's driver left them, as in run 30.
 * After a stop that was not clean they stay forced (the safe direction).
 * The jam's question: after a stop that was not clean, do the 3D engine's blocks come free, so the display driver's
 * mode change at UT's Command-Q works? Unwedge resets them (RvEngineReset: HI VAP RE PP E2 RB GA, as after a timeout
 * whose stop was clean), never the CP (Linux r300_asic_reset resets VAP and GA first, then the CP with "resetting the
 * CP seems to be problematic sometimes it end up hard locking the computer"), with the clocks forced first.
 * Added after the Linux comparison: CacheModeSet (below) sets RB2D_DSTCACHE_MODE's two bits again at each bring-up, as
 * Linux's resume does; its line says whether the wake had left one clear. Run 25 ran UT with them set again after the
 * wake and it stopped the same way, so the clocks stay the run's question. */

/* a PLL register read for the clocks' code: an index that did not read back as stored, or moved during the read, is
 * tried again (twice at most: an interrupt's own PLL access in between, as ATI's driver makes); the value is used only
 * from a read that kept the index throughout */
static Boolean ClkRd(UInt32 reg, UInt32 *v, const char *when)
{
    UInt32 idx = 0;
    int e = RV_PLL_IDX, k;
    char o[100];
    for (k = 0; k < 3 && e != RV_PLL_OK; k++) {
        e = RvPllRead(reg, v, &idx);
        if (e != RV_PLL_OK) S->clk.guards++;
    }
    if (e != RV_PLL_OK) {
        RvDecodePllIndex(idx, o, (int)sizeof(o));
        LogF("clocks (%s): PLL 0x%02lX NOT READ: CLOCK_CNTL_INDEX read 0x%08lX (%s), %s (3 tries)", when,
             (unsigned long)reg, (unsigned long)idx, o, e == RV_PLL_IDX ? "not as stored" : "moved during the read");
    }
    return e == RV_PLL_OK;
}

/* a PLL register stored: an index that did not read back as stored is tried again (twice at most: nothing was stored);
 * one that moved after it was ours stops every PLL store this boot (S->clk.halt), since the word may have gone to the
 * register the index then named, which the log says */
static Boolean ClkWr(UInt32 reg, UInt32 v, const char *when)
{
    UInt32 idx = 0;
    int e = RV_PLL_IDX, k;
    char o[100];
    if (S->clk.halt) return false;
    for (k = 0; k < 3 && e == RV_PLL_IDX; k++) {
        e = RvPllWrite(reg, v, &idx);
        if (e != RV_PLL_OK) S->clk.guards++;
    }
    RvDecodePllIndex(idx, o, (int)sizeof(o));
    if (e == RV_PLL_IDX)
        LogF("clocks (%s): PLL 0x%02lX NOT STORED: CLOCK_CNTL_INDEX read 0x%08lX (%s), not as stored (3 tries)", when,
             (unsigned long)reg, (unsigned long)idx, o);
    else if (e == RV_PLL_MOVED) {
        S->clk.halt = 1;
        LogF("clocks (%s): CLOCK_CNTL_INDEX MOVED during the store of 0x%08lX to PLL 0x%02lX: it read 0x%08lX (%s) "
             "after, so the word may have gone to PLL 0x%02lX instead. No more PLL stores this boot", when,
             (unsigned long)v, (unsigned long)reg, (unsigned long)idx, o, (unsigned long)(idx & PLL_ADDR_MASK));
    } else if (e == RV_PLL_LATE)
        LogF("clocks (%s): PLL 0x%02lX stored, but CLOCK_CNTL_INDEX read 0x%08lX (%s) as its write enable went off "
             "(someone else's access after the store)", when, (unsigned long)reg, (unsigned long)idx, o);
    return e == RV_PLL_OK || e == RV_PLL_LATE;
}

/* CLOCK_CNTL_INDEX put back as the clocks' access found it (RvPllIndexPut), and judged from its read-back as the guards
 * judge an index (the low byte, bit 6 aside). One that does not read back so (a put-back that did not land, or the
 * display driver's access right after it) is logged with both values decoded, as Sleep Trace logs its index as found
 * and after its put-back (run 31's review, 2026-12-14). Returns whether it reads back so */
static Boolean ClkIndexBack(UInt32 idx0, const char *when)
{
    UInt32 got = RvPllIndexPut(idx0);
    char o1[100], o2[100];
    if (((got ^ idx0) & 0xBFUL) == 0) return true;
    RvDecodePllIndex(idx0, o1, (int)sizeof(o1));
    RvDecodePllIndex(got, o2, (int)sizeof(o2));
    LogF("clocks (%s): CLOCK_CNTL_INDEX NOT BACK as found: 0x%08lX (%s) put back, it reads 0x%08lX (%s)", when,
         (unsigned long)idx0, o1, (unsigned long)got, o2);
    return false;
}

/* the end of a clocks line: the index's put-back, which ClkIndexBack made (and logged above when it did not hold) */
static const char *ClkIdxSays(Boolean back)
{
    return back ? "CLOCK_CNTL_INDEX back as found" : "CLOCK_CNTL_INDEX NOT BACK as found (above)";
}

/* SCLK_CNTL and SCLK_CNTL2 read and logged decoded (with CLOCK_CNTL_INDEX as found, put back at the end), then every
 * engine clock forced on and read back. Already forced since the last put-back and still reading so: logged, nothing
 * stored. A register forced since then but found cleared (the wake's driver gates the clocks again): taken as found now.
 * A value not read is never logged as one. Returns whether they read forced at the end. */
static Boolean ClkForce(const char *when)
{
    UInt32 idx0 = RvPllIndex(), sc, sc2, r = 0, r2 = 0;
    Boolean on, on1, on2, rd, back;
    char o1[300], o2[160], o3[100];
    if (!ClkRd(PLL_SCLK_CNTL, &sc, when) || !ClkRd(PLL_SCLK_CNTL2, &sc2, when)) {
        (void)ClkIndexBack(idx0, when);         /* the read's NOT READ line says the rest; a NOT BACK line if not */
        return false;
    }
    on1 = (sc & SCLK_FORCE_ENGINE) == SCLK_FORCE_ENGINE;
    on2 = (sc2 & SCLK2_FORCE_ENGINE) == SCLK2_FORCE_ENGINE;
    RvDecodeSclk(sc, o1, (int)sizeof(o1));
    RvDecodeSclk2(sc2, o2, (int)sizeof(o2));
    if (S->clk.forced && on1 && on2) {
        back = ClkIndexBack(idx0, when);
        LogF("clocks (%s): still forced since bring-up %lu: SCLK_CNTL 0x%08lX (%s); SCLK_CNTL2 0x%08lX (%s); nothing "
             "stored; %s", when, (unsigned long)S->clk.by, (unsigned long)sc, o1, (unsigned long)sc2, o2,
             ClkIdxSays(back));
        return true;
    }
    if (S->clk.forced)
        LogF("clocks (%s): forced since bring-up %lu, but %s force bits read cleared since (a wake's driver gates them "
             "again): taken as found now", when, (unsigned long)S->clk.by,
             !on1 && !on2 ? "both registers'" : !on1 ? "SCLK_CNTL's" : "SCLK_CNTL2's");
    RvDecodePllIndex(idx0, o3, (int)sizeof(o3));
    LogF("clocks (%s), as found: SCLK_CNTL 0x%08lX (%s); SCLK_CNTL2 0x%08lX (%s); CLOCK_CNTL_INDEX 0x%08lX (%s)%s", when,
         (unsigned long)sc, o1, (unsigned long)sc2, o2, (unsigned long)idx0, o3,
         S->dryRun ? " (a DRY RUN's simulated PLL)" : "");
    /* what the put-back restores: each register as found, unless the forcing since the last put-back still holds in it
     * (then its found value stays the earlier one) */
    if (!S->clk.forced || !on1) S->clk.sclk = sc;
    if (!S->clk.forced || !on2) S->clk.sclk2 = sc2;
    if (S->clk.halt) {
        back = ClkIndexBack(idx0, when);
        LogF("clocks (%s): NOT forced: PLL stores stopped this boot (above); %s", when, ClkIdxSays(back));
        return false;
    }
    S->clk.forced = 1;                          /* from the first store on: the put-back compares each register */
    S->clk.by = S->ring.bringUps;
    S->clk.forces++;
    if (!on2) (void)ClkWr(PLL_SCLK_CNTL2, sc2 | SCLK2_FORCE_ENGINE, when);  /* radeonfb's order; read back below */
    if (!on1) (void)ClkWr(PLL_SCLK_CNTL, sc | SCLK_FORCE_ENGINE, when);
    rd = ClkRd(PLL_SCLK_CNTL, &r, when) && ClkRd(PLL_SCLK_CNTL2, &r2, when);
    on = rd && (r & SCLK_FORCE_ENGINE) == SCLK_FORCE_ENGINE && (r2 & SCLK2_FORCE_ENGINE) == SCLK2_FORCE_ENGINE;
    back = ClkIndexBack(idx0, when);            /* first, then the line: the index ours no longer than needed */
    if (rd) {
        RvDecodeSclk(r, o1, (int)sizeof(o1));
        RvDecodeSclk2(r2, o2, (int)sizeof(o2));
        LogF("clocks (%s): %s: SCLK_CNTL 0x%08lX (%s); SCLK_CNTL2 0x%08lX (%s) (forcings this boot %lu); %s", when,
             on ? "every engine clock FORCED ON (radeonfb's RV350 set)" : "NOT ALL FORCED (as read back)",
             (unsigned long)r, o1, (unsigned long)r2, o2, (unsigned long)S->clk.forces, ClkIdxSays(back));
    } else
        LogF("clocks (%s): NOT KNOWN FORCED: not read back (the NOT READ line above) (forcings this boot %lu); %s", when,
             (unsigned long)S->clk.forces, ClkIdxSays(back));
    return on;
}

/* the force bits back as the forcing found them (every other bit as it reads now), read back and logged. Only after the
 * CP stopped clean with no context left (RingRelease) */
static void ClkPutBack(const char *when)
{
    UInt32 idx0, sc, sc2, w, w2, r = 0, r2 = 0;
    Boolean ok, stored, rd = false, back;
    char o1[300], o2[160];
    if (!S->clk.forced) return;
    if (S->clk.halt) {
        LogF("clocks (%s): NOT put back: PLL stores stopped this boot (above); they stay as they read", when);
        return;
    }
    idx0 = RvPllIndex();
    if (!ClkRd(PLL_SCLK_CNTL, &sc, when) || !ClkRd(PLL_SCLK_CNTL2, &sc2, when)) {
        back = ClkIndexBack(idx0, when);
        LogF("clocks (%s): NOT put back (a read failed, above); they stay forced; %s", when, ClkIdxSays(back));
        return;
    }
    w = (sc & ~SCLK_FORCE_ENGINE) | (S->clk.sclk & SCLK_FORCE_ENGINE);
    w2 = (sc2 & ~SCLK2_FORCE_ENGINE) | (S->clk.sclk2 & SCLK2_FORCE_ENGINE);
    ok = true;
    if (w2 != sc2) ok = ClkWr(PLL_SCLK_CNTL2, w2, when);       /* radeonfb's order (enable_dynamic_mode) */
    if (ok && w != sc) ok = ClkWr(PLL_SCLK_CNTL, w, when);
    stored = ok;                                /* a store that failed is not read back: its own line says why */
    if (stored) {
        rd = ClkRd(PLL_SCLK_CNTL, &r, when) && ClkRd(PLL_SCLK_CNTL2, &r2, when);
        ok = rd && r == w && r2 == w2;
    }
    back = ClkIndexBack(idx0, when);
    if (ok) {
        S->clk.forced = 0;
        S->clk.putBacks++;
    }
    if (rd) {
        RvDecodeSclk(r, o1, (int)sizeof(o1));
        RvDecodeSclk2(r2, o2, (int)sizeof(o2));
        LogF("clocks (%s): %s as found before bring-up %lu's forcing: SCLK_CNTL 0x%08lX (%s); SCLK_CNTL2 0x%08lX (%s); "
             "%s", when, ok ? "PUT BACK" : "NOT ALL PUT BACK (as read back; they stay marked forced)",
             (unsigned long)S->clk.by, (unsigned long)r, o1, (unsigned long)r2, o2, ClkIdxSays(back));
    } else
        LogF("clocks (%s): NOT ALL PUT BACK as found before bring-up %lu's forcing: %s failed (above), so not read "
             "back; they stay marked forced; %s", when, (unsigned long)S->clk.by,
             stored ? "a read-back's read" : "a store", ClkIdxSays(back));
}

/* the put-back when the last context goes and the CP had stopped before (F5 refused after a clean stop, the CP found
 * changed 64 times, or the engine off): as after RingRelease's own clean stop, unless a stop was not clean this boot
 * (the unwedge forced the clocks; they stay so until restart, the safe way). Run 31's review, 2026-12-14: RingRelease
 * returned before its put-back in these cases, and the clocks stayed forced for the rest of the boot */
static void ClkPutBackStopped(void)
{
    if (!S->clk.unwedges) ClkPutBack("no context uses the ring now; the CP had stopped before");
}

/* after a stop that was not clean (RvFail, EngineOff): the 3D engine's blocks reset, never the CP, its clocks forced
 * first; then up to 250 ms for the FIFO to empty with VAP and GA idle, and the verdict: STILL WEDGED (the FIFO not
 * empty, as run 30's that hung the mode change), NOT FREED by Linux's test (VAP or GA busy, the FIFO empty, as runs 28
 * and 29 left it before a Command-Q that quit fine), or FREE. Once a boot: the engine is off until restart from here.
 * The log goes to the disk before the clock stores and again before the reset (LogFlushBefore), in case either hangs
 * the Mac. */
static void Unwedge(const char *when)
{
    UInt32 st0, before = 0, after = 0, st, t0, us;
    RvCpRegs s;
    Boolean freeNow, fifoEmpty;
    char o1[200], o2[300], o3[160];
    if (!S || S->clk.unwedges) return;
    S->clk.unwedges++;
    st0 = RR(R_RBBM_STATUS);
    DecodeRBBM(st0, o1, (int)sizeof(o1));
    LogF("unwedge (%s): RBBM_STATUS 0x%08lX (%s). Next: the engine clocks forced, then HI VAP RE PP E2 RB GA reset for "
         "500 ms, never the CP, so the display driver meets a GPU that takes its writes%s", when, (unsigned long)st0, o1,
         S->dryRun ? " (a DRY RUN's simulated registers)" : "");
    LogFlushBefore("before the unwedge's clock stores");     /* the stop's lines first: nothing is stored before them */
    (void)ClkForce("before the unwedge");       /* its own lines say how they read; the reset goes ahead either way */
    LogFlushBefore("before the unwedge's reset");
    RvEngineReset(&before, &after);
    t0 = RvTB();
    do st = RR(R_RBBM_STATUS);
    while (((st & RBBM_FIFO_MASK) < 64 || (st & (RBBM_GA_BUSY | RBBM_VAP_BUSY))) && TBtoUs(RvTB() - t0) < 250000UL);
    us = TBtoUs(RvTB() - t0);                   /* when st was read, not when its line is made (run 32's review) */
    RvCpRead(&s);
    freeNow = (st & RBBM_FIFO_MASK) >= 64 && !(st & (RBBM_GA_BUSY | RBBM_VAP_BUSY));
    fifoEmpty = (st & RBBM_FIFO_MASK) >= 64;    /* runs 28 and 29: empty, GA busy, and Command-Q quit fine; run 30: full */
    DecodeRBBM(after, o1, (int)sizeof(o1));
    LogF("unwedge (%s): at the reset's end RBBM_STATUS 0x%08lX (%s)", when, (unsigned long)after, o1);
    DecodeRBBM(st, o1, (int)sizeof(o1));
    RvDecodeCPStat(s.cpStat, o2, (int)sizeof(o2));
    RvDecodeCSQStat(s.csqStat, o3, (int)sizeof(o3));
    LogF("unwedge (%s): %lu us after it: RBBM_STATUS 0x%08lX (%s); CP_STAT 0x%08lX (%s); CP_CSQ_STAT 0x%08lX (%s): %s",
         when, (unsigned long)us, (unsigned long)st, o1, (unsigned long)s.cpStat, o2,
         (unsigned long)s.csqStat, o3,
         !fifoEmpty ? "STILL WEDGED, the FIFO not empty: the display driver may hang on this GPU (as at run 30's "
                      "Command-Q, the FIFO full)" :
         !freeNow ? "NOT FREED by Linux's test (VAP or GA still busy, above), but the FIFO empty: as runs 28 and 29 "
                    "left the GPU before a Command-Q that quit fine" :
         RvCpQuiet(&s) ? "FREE: the FIFO empty, VAP and GA idle, the CP at rest" :
         "FREE: the FIFO empty, VAP and GA idle (the CP still busy, as runs 28 and 29 left it before a Command-Q that "
         "quit fine)");
    LogFlush(true);
}

/* AlBook run 31, added after the Linux comparison (2026-12-14): RB2D_DSTCACHE_MODE's two bits
 * (AUTOFLUSH 8, DC_DISABLE_IGNORE_PE 17) set again at every bring-up, as Linux sets them at every resume and engine
 * reset (KMS r300_gpu_init; UMS radeon_init_pipes; radeonfb_engine_init, and its reset's "(1<<17) FIXME"). GpuCheck
 * sets them only when the shared block is made, and the wake clears bit 17 [measured: Sleep Trace, runs 26 to 30,
 * 0x00020100 -> 0x00000100]. Not taken for the cause on its own: in run 25 QD Accel's copies had set the bits again
 * before UT, and UT stopped the same way. It closes a gap with Linux's resume, and its line says whether it acted.
 * The engine is idle here (the self-test drained the ring and the FIFO: WaitRing), as at GpuCheck's store; the store
 * waits up to 1 ms for the FIFO to pass it on (no wait for GUI idle: hosttest/audit_close.py's rule), then reads it
 * back. */
static void CacheModeSet(const char *when)
{
    UInt32 m = RR(R2D_RB2D_DSTCACHE_MODE), r, st, t0;
    char o1[120], o2[120], o3[200];
    RvDecodeDstCacheMode(m, o1, (int)sizeof(o1));
    if ((m & R2D_DSTCACHE_MODE_BITS) == R2D_DSTCACHE_MODE_BITS) {
        LogF("cache mode (%s): RB2D_DSTCACHE_MODE 0x%08lX (%s): both bits set as found; nothing stored%s", when,
             (unsigned long)m, o1, S->dryRun ? " (a DRY RUN's simulated register)" : "");
        return;
    }
    WR(R2D_RB2D_DSTCACHE_MODE, m | R2D_DSTCACHE_MODE_BITS);
    t0 = RvTB();
    do st = RR(R_RBBM_STATUS);
    while ((st & RBBM_FIFO_MASK) < 64 && TBtoUs(RvTB() - t0) < 1000UL);
    r = RR(R2D_RB2D_DSTCACHE_MODE);
    S->clk.dcSets++;
    RvDecodeDstCacheMode(r, o2, (int)sizeof(o2));
    DecodeRBBM(st, o3, (int)sizeof(o3));
    LogF("cache mode (%s): RB2D_DSTCACHE_MODE as found 0x%08lX (%s); 0x%08lX stored, read back 0x%08lX (%s): %s "
         "(RBBM_STATUS 0x%08lX (%s); sets this boot %lu)%s", when, (unsigned long)m, o1,
         (unsigned long)(m | R2D_DSTCACHE_MODE_BITS), (unsigned long)r, o2,
         (r & R2D_DSTCACHE_MODE_BITS) == R2D_DSTCACHE_MODE_BITS ? "SET, Linux's resume value" : "NOT SET (as read back)",
         (unsigned long)st, o3, (unsigned long)S->clk.dcSets, S->dryRun ? " (a DRY RUN's simulated register)" : "");
}

#if RV_DIAG32
/* ==== DIAG32: AlBook run 32's diagnostic build (2026-12-15) ======================================================
 * [measured: AlBook runs 26 to 31] Runs 26 to 31 each changed one thing before UT's
 * first draw after a wake (the CP's own state, the clocks, the cache mode, the jam's reset), and each time UT's 3D
 * stopped in its first frames, VAP and GA busy, the FIFO full. Linux powers this GPU off in a sleep (radeonfb's
 * radeon_pm_off; radeon_reinitialize_M10 at the wake), and its old drivers make three steps before the first use
 * after a resume: the engine's soft reset (the old DRM's radeon_do_engine_reset), the pipes' set-up (its
 * radeon_init_pipes: GB_TILE_CONFIG, a wait for idle, DST_PIPE_CONFIG |= PIPE_AUTO_CONFIG, RB2D_DSTCACHE_MODE |= its
 * two bits), then the whole 3D state (X's RADEONInit3DEngine; Mesa's r300 adds three invariants: VAP_PVS_VTX_TIMEOUT_REG,
 * which Gallium writes on every chip at its header's RV350 value, and the two discard thresholds of its RV350 branch).
 * The engine made only the last, without Mesa's three. Run 32 stops testing one suspect at a time: ReInit32 makes all
 * three at a CP bring-up at a frame's start (RingForFrameStart: FrameOpen, right after its 3D init), before the
 * microcode, with run 31's reset (HI VAP RE PP E2 RB GA held 500 ms, never the CP, the engine clocks forced first), not
 * the old DRM's (MCLK forced, no hold). A bring-up in the middle of a frame (OpenGL's GlFrame) skips it.
 * Around it, three reads of the table tools/gen-w32.py makes from Mesa's r300_reg.h (rv_w32.h: the 3D engine's
 * registers, the 2D settings QD Accel uses, four below 0x1000; no trigger, no second address of a register): W1 before
 * the reset, W2 after it, W3 after the re-init, each with the registers that say a state decoded. W1 is judged against
 * what the engine wrote (rv_hw.c's tracker, S->wt) and against the first complete W1 of the boot (the reference): what
 * changed that the engine never wrote is the wake's own footprint, which no run has read. The engine sees no sleep, so
 * the reference comes before any sleep only as the run's sheet makes it (UT first, the sleep after); Sleep Trace's log
 * says when the sleep came. After the reset each register it changed is put back as W1 read it, except one the engine
 * never wrote that changed since the reference: that goes back to the reference's value (a 2D setting, or one below
 * 0x1000, where the tracker notes nothing, excepted). The 3D init's own registers are left to it (it comes right
 * after). ISYNC_CNTL is logged against the old DRM's value (0x33) and never set to it: Sleep Trace read it 0 at launch
 * and after the wake alike (runs 28 to 31), so it is no wake footprint (as a table register it is put back like the
 * others). The question: with the old drivers' whole re-init before the first draw after the wake, does UT's 3D still
 * stop?
 * AlBook run 33 (2026-12-15) [measured: run 32, the same day]: run 32 never reached that
 * question. UT stopped the Mac at its first frame, before any sleep, in both processes; each log ends on the clocks'
 * "FORCED ON" line, so the stop came in the re-init's reads, before W1's line: and 314 of the table's 428 registers had
 * never been read on an RV350 by anything of ours. Run 33 changes the reads only: the table is now the registers a
 * log of an RV350 shows read (tools/gen-w32.py, each row naming its record; 121), every other read the re-init can
 * reach has a record too (hosttest/audit_reads.py), and a line goes to the disk BEFORE each block of reads (W32Read's
 * rows, 16 at a time; W32Say's next steps), so a read that stops the Mac leaves its block named as the log's last
 * line. The reset, the put-back (of what the reads cover), the pipes and the 3D state with Mesa's three invariants
 * are run 32's.
 * AlBook run 35 (2026-12-15), RV_DIAG35 (build.sh DIAG35=1, with DIAG32=1): THE READS ONLY. [measured:
 * runs 33 and 34, the same day] Run 33's reads all
 * completed on the AlBook, twice, and its reset then left the VAP busy before any sleep; run 34 showed that every 3D
 * program stops after a wake (Quake III, Nanosaur), Nanosaur's stop UT's line for line. So this build makes the re-init's
 * start (the engine idle, the clocks forced), W1 and its second read, W1's state and W1's judgments exactly as run 33's,
 * then returns: no reset, no put-back, no pipes, no 3D state again, no invariants, no W2 or W3. The bring-up goes on:
 * the microcode, the self-test, the cache mode. The clocks were forced in the re-init, before the microcode (run 31
 * forced them after the self-test), so this is not run 34's engine (the daily one of Dec 10) with reads added: run
 * 35's review. The engine still sees no sleep: the run's sheet makes the boot's first bring-up (the reference) come
 * before the sleep and a later one after the wake. A wake resets the GPU (run 34's Sleep Trace), so W1's lists after it
 * name many registers whatever stops 3D: how they are read was written down before the run. Also new here, in every DIAG32 build: W1's list of the reads that gave their own
 * address (S->mmio + the offset; run 33's four VAP_GB_ rows, 0xB0002220-C on their second read, inferred there as the
 * chip not answering). They stay in the table (121 rows, run 33's), flagged by that list, their values not trusted
 * (run 35's review: the first build had them out, against its plan). */
#include "rv_w32.h"

typedef char RvW32Fits[kW32N <= RV_W32_MAX ? 1 : -1];  /* tools/gen-w32.py refuses a longer table, and so does this */

static UInt32 gW1[RV_W32_MAX], gW1b[RV_W32_MAX], gW2[RV_W32_MAX], gW3[RV_W32_MAX], gWant[RV_W32_MAX];
static UInt8  gWrote[RV_W32_MAX];               /* the put-back wrote row i (gWant[i]), unnoted: not the engine's own */
static UInt32 gWKeep[RV_WT_N / 32];             /* the tracker's "since" bits across the re-init's 3D init */
static Boolean gW32Cache;                       /* this bring-up's re-init set the cache mode (else CpBringUp does,
                                                 * after the self-test, as in run 31) */
static Boolean gW32AtStart;                     /* RingForFrameStart's bring-up: the frame's 3D init just written and
                                                 * nothing since (run 32's review, finding 2) */
static Boolean gW32Read;                        /* AlBook run 35: this bring-up's re-init made its reads (DIAG35: and
                                                 * nothing after them), so CpBringUp's cache mode line says so, not
                                                 * "skipped" */
/* the words the re-init's lines use for what follows its reads: run 33's reset, or (DIAG35) nothing */
#if RV_DIAG35
#define kW32ClkWhen  "the re-init, before its reads"
#define kW32ReadWhen "with nothing reset after them (read-only)"
#define kW32Not2D    " (a 2D setting)"          /* why a changed row is not put back: read-only, none is */
#define kW32NotUn    " (unstable)"
#define kW32NotLow   ""
#else
#define kW32ClkWhen  "the re-init, before its reset"
#define kW32ReadWhen "before the reset"
#define kW32Not2D    " (a 2D setting: not restored)"
#define kW32NotUn    " (unstable: not restored)"
#define kW32NotLow   " (not restored)"
#endif

/* a list logged in lines the Mac's log takes whole (720 bytes with its header): W32Begin names it and its separator,
 * W32Item adds an item, W32End logs what is left and returns how many items there were (none: no line) */
static char gWl[520];
static const char *gWlHead, *gWlSep;
static int gWlLen, gWlN, gWlLines;

static void W32Begin(const char *head, const char *sep)
{
    gWlHead = head;
    gWlSep = sep;
    gWlLen = gWlN = gWlLines = 0;
    gWl[0] = 0;
}

static void W32Line(void)
{
    LogRoom();                                  /* a list of 400 registers is some 18 KB: on the disk as it goes */
    LogF("%s%s: %s", gWlHead, gWlLines ? " (continued)" : "", gWl);
    gWlLines++;
    gWlLen = 0;
    gWl[0] = 0;
}

static void W32Item(const char *fmt, ...)
{
    char it[160];
    va_list ap;
    int n, k;
    va_start(ap, fmt);
    n = RvVFmt(it, (int)sizeof(it), fmt, ap);
    va_end(ap);
    if (gWlLen && gWlLen + 2 + n > 500) W32Line();
    if (gWlLen) gWlLen += RvFmt(gWl + gWlLen, (int)sizeof(gWl) - gWlLen, "%s", gWlSep);
    for (k = 0; k < n && gWlLen < (int)sizeof(gWl) - 1; k++) gWl[gWlLen++] = it[k];
    gWl[gWlLen] = 0;
    gWlN++;
}

static int W32End(void)
{
    if (gWlLen) W32Line();
    return gWlN;
}

/* row i's bit in the tracker's ever or since: none below 0x1000, where the tracker notes nothing */
static Boolean W32Bit(const UInt32 *bits, int i)
{
    UInt32 k;
    if ((UInt32)kW32[i].off < RV_WT_FIRST) return false;
    k = ((UInt32)kW32[i].off - RV_WT_FIRST) >> 2;
    return ((bits[k >> 5] >> (k & 31UL)) & 1UL) != 0;
}

/* what the engine last wrote to row i (where W32Bit(ever) says it did) */
static UInt32 W32Val(int i)
{
    return S->wt.val[((UInt32)kW32[i].off - RV_WT_FIRST) >> 2];
}

/* the bits compared and written: VAP_CNTL_STATUS's 8:0 (3D Test v2: bit 11 and 31:24 read busy, not as written) */
static UInt32 W32Mask(int i)
{
    return (UInt32)kW32[i].off == R3D_VAP_CNTL_STATUS ? 0x000001FFUL : 0xFFFFFFFFUL;
}

/* AlBook run 33: a line about the step that comes next, on the disk before its first register access, so a stop in it
 * leaves that line last on the disk. Inside DIAG28's window every line goes to the disk as it is made, and
 * LogFlushBefore then finds nothing to write; once the window has shut (a process's fourth frame: a bring-up later in
 * that process) it writes the line itself, waiting for the File Manager as the reset's own flush does. Run 32's stop
 * came after a line and before the next, in reads no line named. Run 33's review (2026-12-15): every step of the
 * re-init has its line, the put-back and the 3D state's writes included, and the line names every register the step
 * reads (hosttest/hwtest.c's read trace holds each access to the line then last on the disk) */
static void W32Say(UInt32 n, const char *what)
{
    LogF("re-init (bring-up %lu): next, %s", (unsigned long)n, what);
    LogFlushBefore("before the re-init's next step");
}

#define kW32Block 16                            /* rows read under one line: a stop names 16 at most */

/* every row, in the table's order (the engine idle and every clock forced: the caller's), kW32Block at a time, each
 * block's line on the disk before its first read (run 33). which: "W1", "W1 (its second read)", "W2", "W3" */
static void W32Read(UInt32 *v, UInt32 n, const char *which)
{
    int i, j, k;
    for (i = 0; i < kW32N; i = j) {
        j = i + kW32Block < kW32N ? i + kW32Block : kW32N;
        LogF("re-init (bring-up %lu) %s: reading rows %d-%d of %d (0x%04lX %s to 0x%04lX %s), each read before on an "
             "RV350 (rv_w32.h names the record)", (unsigned long)n, which, i, j - 1, kW32N, (unsigned long)kW32[i].off,
             kW32[i].name, (unsigned long)kW32[j - 1].off, kW32[j - 1].name);
        LogFlushBefore("before the re-init's next reads");
        for (k = i; k < j; k++) v[k] = RR((UInt32)kW32[k].off);
    }
}

static void W32Dump(const char *head, const UInt32 *v)
{
    int i;
    W32Begin(head, " ");
    for (i = 0; i < kW32N; i++) W32Item("%04lX=%08lX", (unsigned long)kW32[i].off, (unsigned long)v[i]);
    (void)W32End();                             /* the count is kW32N */
}

/* RvWaitIdle's test: the FIFO empty (64 free) and GUI_ACTIVE clear. hosttest/audit_close.py counts a read of
 * GUI_ACTIVE as a wait: every call is in ReInit32Body, after its WaitIdle3D (the close) */
static Boolean W32Idle(UInt32 st)
{
    return (st & RBBM_FIFO_MASK) >= 64 && !(st & RBBM_GUI_ACTIVE);
}

/* row i goes back to the reference's value: a register the engine never wrote (not a 2D setting, one that says a state
 * or VAP_VF_CNTL, nor one below 0x1000, where the tracker cannot say so), read the same twice now and at the
 * reference, that changed since the reference */
static Boolean W32Restorable(const RvWt *w, int i, Boolean cmp)
{
    UInt32 m = W32Mask(i);
    return cmp && !(kW32[i].flags & (RV_W_STATUS | RV_W_NOWRITE | RV_W_2D)) && (UInt32)kW32[i].off >= RV_WT_FIRST &&
           !W32Bit(w->ever, i) && w->refStable[i] && gW1[i] == gW1b[i] && (gW1[i] & m) != (w->ref[i] & m);
}

/* the rows that say a state (and VAP_CNTL_STATUS, whose busy bits do), decoded where a read of the table logs them
 * (never a status register as a bare number; run 32's review): the caches' CTLSTATs and MC_STATUS by their
 * fields, the index registers as indices (the CMASK and ZMASK ones have no field any reference here defines) */
static void W32Status(UInt32 n, const char *which, const UInt32 *v)
{
    static char head[140];                      /* static: W32Begin keeps its address (gcc's -Wdangling-pointer) */
    char o[120];
    int i;
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) %s: the registers that say a state, decoded",
          (unsigned long)n, which);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        UInt32 off = (UInt32)kW32[i].off, x = v[i];
        if (!(kW32[i].flags & RV_W_STATUS) && off != R3D_VAP_CNTL_STATUS) continue;
        if (off == R_MC_STATUS) RvDecodeMCStatus(x, o, (int)sizeof(o));
        else if (off == R2D_DSTCACHE_CTLSTAT || off == R2D_RB2D_DSTCACHE_CTLSTAT) RvDecodeDC2D(x, o, (int)sizeof(o));
        else if (off == R3D_RB3D_DSTCACHE_CTLSTAT) RvDecodeDC3D(x, o, (int)sizeof(o));
        else if (off == R3D_ZB_ZCACHE_CTLSTAT) RvDecodeZC(x, o, (int)sizeof(o));
        else if (off == R3D_VAP_CNTL_STATUS) RvDecodeVapStatus(x, o, (int)sizeof(o));
        else if (off == R3D_VAP_PVS_VECTOR_INDX_REG) RvDecodePvsIndex(x, o, (int)sizeof(o));
        else if (off == R3D_ZB_HIZ_WRINDEX || off == R3D_ZB_HIZ_RDINDEX) RvDecodeHizIndex(x, o, (int)sizeof(o));
        else RvFmt(o, (int)sizeof(o), "index %lu, no field defined", (unsigned long)x);
        W32Item("%s 0x%08lX (%s)", kW32[i].name, (unsigned long)x, o);
    }
    (void)W32End();
}

static Boolean ReInit32Body(RvWt *w, UInt32 n, UInt32 aperture)
{
    UInt32 refBy = w->refBy, st0, st1, csq, mc, pc, pcr, isync, before = 0, after = 0, st, t0, us, m, want,
           gb = R3D_ENABLE_TILING | R3D_TILE_SIZE_16 | R3D_PIPE_COUNT_RV350;
    Boolean clk, cmp = refBy != 0 && n > refBy, ok = true;
    int i, k, pass, cSince = 0, cEver = 0, cNever = 0, cLow = 0, cStat = 0, cMis, cChg, cNew, cLowChg, cUnst, cOwn,
        cReset, cBack, cRest, cBad;
    char head[140], o1[200], o2[200], o3[200];
    const char *dry = S->dryRun ? " (a dry run: its registers are RAM)" : "";

    /* run 33's review: before the first access, the start's line on the disk (outside DIAG28's window nothing
     * before W1's first block reached it) */
    W32Say(n, "the engine idle (WaitIdle3D: SC_CLIP_RULE, RB3D_DSTCACHE_CTLSTAT and WAIT_UNTIL written, then "
           "RBBM_STATUS until idle), the clocks forced (ClkForce: SCLK_CNTL and SCLK_CNTL2 read and written through "
           "CLOCK_CNTL_INDEX and CLOCK_CNTL_DATA), then RBBM_STATUS");
    if (!WaitIdle3D()) return false;            /* the close, then the wait (CpReady made them too): no draw is open */
    clk = ClkForce(kW32ClkWhen);                /* first: the reads (and the reset) meet every clock on */
    /* only at a frame's start (RingForFrameStart: FrameOpen right after its 3D init, nothing written since). OpenGL's
     * GlFrame brings the CP up in the middle of a frame too (the CP found changed, or the ring down), the context's
     * state on the GPU and its shadows saying so (Bind returns at once): a reset there, and a put-back that leaves the
     * registers written since the 3D init to an init that already ran, would draw the rest of that frame on the reset's
     * values (run 32's independent review, finding 2). The clocks are forced on either path, as in run 31 */
    if (!gW32AtStart) {
        w->skips++;
        LogF("re-init (bring-up %lu) SKIPPED: not at a frame's start (a bring-up in the middle of a frame, OpenGL's: "
             "its context's state is on the GPU): nothing read, nothing written; the bring-up goes on: the microcode, "
             "the self-test, the cache mode (skips this boot %lu)", (unsigned long)n, (unsigned long)w->skips);
        return true;
    }
    /* and never a read of the table with a clock gated (W32Read's rule; ClkForce read every one forced in run 31,
     * before the sleep and after the wake) */
    if (!clk) {
        w->skips++;
        LogF("re-init (bring-up %lu) SKIPPED: the engine clocks NOT known forced (the clocks' lines above): nothing read, "
             "nothing written; the bring-up goes on: the microcode, the self-test, the cache mode (skips this boot %lu)",
             (unsigned long)n, (unsigned long)w->skips);
        return true;
    }
    st0 = RR(R_RBBM_STATUS);
    if (!W32Idle(st0)) {
        w->skips++;
        DecodeRBBM(st0, o1, (int)sizeof(o1));
        LogF("re-init (bring-up %lu) SKIPPED: the engine NOT idle before W1, RBBM_STATUS 0x%08lX (%s): nothing read, "
             "nothing written; the bring-up goes on: the microcode, the self-test, the cache mode (skips this boot %lu)",
             (unsigned long)n, (unsigned long)st0, o1, (unsigned long)w->skips);
        return true;
    }
    W32Read(gW1, n, "W1");
    W32Read(gW1b, n, "W1 (its second read)");   /* twice: a register that changes by itself is never restored */
    W32Say(n, "W1's state: RBBM_STATUS, CP_CSQ_CNTL, MC_STATUS, DST_PIPE_CONFIG, ISYNC_CNTL");
    st1 = RR(R_RBBM_STATUS);
    csq = RR(R_CP_CSQ_CNTL);
    mc = RR(R_MC_STATUS);
    pc = RR(R2D_DST_PIPE_CONFIG);
    isync = RR(R2D_ISYNC_CNTL);
    DecodeRBBM(st0, o1, (int)sizeof(o1));
    if (cmp) RvFmt(o2, (int)sizeof(o2), "judged against bring-up %lu's (the reference)", (unsigned long)refBy);
    else RvFmt(o2, (int)sizeof(o2), "no reference yet: this one becomes it if the engine stays idle through it");
    LogF("re-init (bring-up %lu): RBBM_STATUS 0x%08lX (%s); W1: the table's %d registers read twice, " kW32ReadWhen
         ", %s%s", (unsigned long)n, (unsigned long)st0, o1, kW32N, o2, dry);
    RvDecodeMCStatus(mc, o1, (int)sizeof(o1));
    RvDecodePipeConfig(pc, o2, (int)sizeof(o2));
    RvDecodeISync(isync, o3, (int)sizeof(o3));
    LogF("re-init (bring-up %lu): MC_STATUS 0x%08lX (%s; MC_IDLE reads 0 on the AlBook even idle); DST_PIPE_CONFIG "
         "0x%08lX (%s); ISYNC_CNTL 0x%08lX (%s; never set to the old DRM's value: a table register like the others)",
         (unsigned long)n, (unsigned long)mc, o1, (unsigned long)pc, o2, (unsigned long)isync, o3);
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1 (offset=value)", (unsigned long)n);
    W32Dump(head, gW1);
    W32Status(n, "W1", gW1);

    /* W1 judged, row by row; a row that says a state (STATUS) is only dumped and decoded */
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1: written since the 3D init, reads otherwise (MISMATCH)",
          (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        if (kW32[i].flags & RV_W_STATUS) { cStat++; continue; }
        if (!W32Bit(w->since, i)) continue;
        cSince++;
        m = W32Mask(i);
        if ((gW1[i] & m) != (W32Val(i) & m))
            W32Item("%s wrote 0x%08lX, reads 0x%08lX", kW32[i].name, (unsigned long)W32Val(i), (unsigned long)gW1[i]);
    }
    cMis = W32End();
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1: written by the engine before the 3D init, changed since",
          (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        if ((kW32[i].flags & RV_W_STATUS) || W32Bit(w->since, i) || !W32Bit(w->ever, i)) continue;
        cEver++;
        m = W32Mask(i);
        if ((gW1[i] & m) != (W32Val(i) & m))
            W32Item("%s wrote 0x%08lX, reads 0x%08lX", kW32[i].name, (unsigned long)W32Val(i), (unsigned long)gW1[i]);
    }
    cChg = W32End();
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1: never written by the engine, changed since bring-up %lu "
          "(the reference)", (unsigned long)n, (unsigned long)refBy);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        UInt32 f = kW32[i].flags;
        if ((f & RV_W_STATUS) || W32Bit(w->ever, i) || (UInt32)kW32[i].off < RV_WT_FIRST) continue;
        cNever++;
        m = W32Mask(i);
        if (cmp && (gW1[i] & m) != (w->ref[i] & m))
            W32Item("%s 0x%08lX -> 0x%08lX%s", kW32[i].name, (unsigned long)w->ref[i], (unsigned long)gW1[i],
                    W32Restorable(w, i, cmp) ? "" : (f & RV_W_2D) ? kW32Not2D :
                    (f & RV_W_NOWRITE) ? " (never written)" : kW32NotUn);
    }
    cNew = W32End();
    /* below 0x1000 the tracker notes no write (rv_hw.c: RV_WT_FIRST), so whether the engine wrote one of these is not
     * known (RvEngineReset and RvHdpInvalidate write HOST_PATH_CNTL): their own list, never restored (run 32's review) */
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1: below 0x1000 (the tracker notes no write there), changed "
          "since bring-up %lu (the reference)", (unsigned long)n, (unsigned long)refBy);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        if ((kW32[i].flags & RV_W_STATUS) || (UInt32)kW32[i].off >= RV_WT_FIRST) continue;
        cLow++;
        m = W32Mask(i);
        if (cmp && (gW1[i] & m) != (w->ref[i] & m))
            W32Item("%s 0x%08lX -> 0x%08lX" kW32NotLow, kW32[i].name, (unsigned long)w->ref[i],
                    (unsigned long)gW1[i]);
    }
    cLowChg = W32End();
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1: unstable (its two reads differ)", (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++)
        if (gW1[i] != gW1b[i])
            W32Item("%s 0x%08lX / 0x%08lX", kW32[i].name, (unsigned long)gW1[i], (unsigned long)gW1b[i]);
    cUnst = W32End();
    /* AlBook run 35: a read that returned the register's own address (aperture, the registers' address, plus its
     * offset): run 33's four VAP_GB_ rows read 0xB0002220-C so on their second read (its record, section 3, inferred
     * there as the chip not answering), and the engine's log names its registers at 0xB0000000. Named apart, from
     * either read; such a value is not trusted (run 34's record NEXT (a): "flagged, not trusted") */
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W1: gave its own address (its value not trusted)",
          (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        UInt32 own = aperture + (UInt32)kW32[i].off;
        if (gW1[i] == own || gW1b[i] == own)
            W32Item("%s 0x%08lX / 0x%08lX", kW32[i].name, (unsigned long)gW1[i], (unsigned long)gW1b[i]);
    }
    cOwn = W32End();
    LogF("re-init (bring-up %lu) W1: %d registers; %d say a state (decoded above, as is VAP_CNTL_STATUS); written "
         "since the 3D init %d (%d MISMATCH); written before it %d (%d changed since); never written %d (%d changed "
         "since the reference); below 0x1000 %d (%d changed since the reference); unstable %d; gave its own address %d",
         (unsigned long)n, kW32N, cStat, cSince, cMis, cEver, cChg, cNever, cNew, cLow, cLowChg, cUnst, cOwn);
    if (!refBy && W32Idle(st1)) {
        for (i = 0; i < kW32N; i++) {
            w->ref[i] = gW1[i];
            w->refStable[i] = (UInt8)(gW1[i] == gW1b[i]);
        }
        w->refBy = n;
        LogF("re-init (bring-up %lu): this W1 is the reference: every later bring-up's W1 is judged against it%s. The "
             "engine sees no sleep: this is a reference from before any sleep only if a 3D program came before the "
             "sleep (the run's sheet), as Sleep Trace's log can confirm", (unsigned long)n,
             RV_DIAG35 ? " (read-only: nothing is ever put back)" : ", and a register the engine never wrote that "
             "changes after it goes back to its value here");
    }
#if RV_DIAG35
    /* AlBook run 35: the reads only. Nothing after W1 is made: no guard is needed, since nothing is reset; the engine's
     * state after W1 is said here (run 33 asked whether its reads left the VAP as they found it) */
    DecodeRBBM(st1, o1, (int)sizeof(o1));
    RvDecodeCSQCntl(csq, o2, (int)sizeof(o2));
    /* LogF's line is 720 bytes, LogHead's part 47 at the most: this one fits even with every busy bit set, the longest
     * CSQ decode and every count at ten digits (run 35's review measured the first build's at 680 + 47, cut) */
    LogF("re-init (bring-up %lu) DONE, read-only (AlBook run 35): W1 read twice and judged (above), %d gave its own "
         "address; after W1 RBBM_STATUS 0x%08lX (%s), CP_CSQ_CNTL 0x%08lX (%s); nothing reset or written back; next "
         "the microcode, the self-test, the cache mode (this boot: re-inits %lu, skips %lu; this process's log lines "
         "lost %lu)", (unsigned long)n, cOwn, (unsigned long)st1, o1, (unsigned long)csq, o2,
         (unsigned long)w->reInits, (unsigned long)w->skips, (unsigned long)LogLost());
    gW32Read = true;                            /* CpBringUp's cache mode, after the self-test, says so */
    return true;
#endif

    /* the guard: the reset only with the engine idle through W1 and no queue of the CP on (the clocks: above) */
    if (!W32Idle(st1) || (csq >> 28)) {
        w->skips++;
        DecodeRBBM(st1, o1, (int)sizeof(o1));
        RvDecodeCSQCntl(csq, o2, (int)sizeof(o2));
        LogF("re-init (bring-up %lu) SKIPPED after W1: %s; RBBM_STATUS 0x%08lX (%s), CP_CSQ_CNTL 0x%08lX (%s): no "
             "reset, nothing re-written; the bring-up goes on (skips this boot %lu)", (unsigned long)n,
             !W32Idle(st1) ? "the engine NOT idle after it" : "a queue of the CP is ON", (unsigned long)st1, o1,
             (unsigned long)csq, o2, (unsigned long)w->skips);
        return true;                            /* (the cache mode: after the self-test, as in run 31) */
    }

    /* the reset: run 31's (rv_hw.c RvEngineReset, the HDP's after it), its line and the log on the disk first */
    LogF("re-init (bring-up %lu): next, the reset (RvEngineReset, as run 31 ran it after a timeout): RBBM_SOFT_RESET "
         "and HOST_PATH_CNTL read, RBBM_STATUS, HI VAP RE PP E2 RB GA set and read back, 500 ms, cleared and read "
         "back, the HDP's reset in HOST_PATH_CNTL, RBBM_STATUS; then RBBM_STATUS until idle", (unsigned long)n);
    LogFlushBefore("before the re-init's reset");
    RvEngineReset(&before, &after);
    w->resets++;
    t0 = RvTB();
    do st = RR(R_RBBM_STATUS);
    while (!W32Idle(st) && TBtoUs(RvTB() - t0) < 250000UL);
    us = TBtoUs(RvTB() - t0);                   /* when st was read, not when its line is made (run 32's review) */
    DecodeRBBM(before, o1, (int)sizeof(o1));
    DecodeRBBM(after, o2, (int)sizeof(o2));
    LogF("re-init (bring-up %lu): the reset (HI VAP RE PP E2 RB GA held 500 ms, never the CP: run 31's, not the old "
         "DRM's MCLK-forced one; resets this boot %lu): RBBM_STATUS before 0x%08lX (%s), at its end 0x%08lX (%s)%s",
         (unsigned long)n, (unsigned long)w->resets, (unsigned long)before, o1, (unsigned long)after, o2, dry);
    DecodeRBBM(st, o1, (int)sizeof(o1));
    LogF("re-init (bring-up %lu): %lu us after the reset RBBM_STATUS 0x%08lX (%s): %s", (unsigned long)n,
         (unsigned long)us, (unsigned long)st, o1, W32Idle(st) ? "idle" : "NOT idle in 250 ms");
    if (!W32Idle(st)) {
        EngineOff("the re-init's reset left the engine busy 250 ms (above), before the CP was started");
        return false;
    }
    W32Read(gW2, n, "W2");
    W32Status(n, "W2", gW2);
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W2: what the reset changed (W1 -> W2)", (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++)
        if (gW2[i] != gW1[i])
            W32Item("%s 0x%08lX -> 0x%08lX%s", kW32[i].name, (unsigned long)gW1[i], (unsigned long)gW2[i],
                    gW1[i] != gW1b[i] ? " (unstable: changes by itself)" : "");
    cReset = W32End();
    /* run 33's review: the put-back's line on the disk before its writes (else the last line on the disk was W2's last
     * block, and a stop here would have been read as a stop in those reads) */
    W32Say(n, "the put-back: each table register the reset changed written back, as W1 read it or as the reference "
           "holds it, RBBM_STATUS for FIFO room before each");

    /* the put-back: GB_FIFO_SIZE first ("must be the first one written", Mesa), then the table's order. A register of
     * the 3D init's (written since it) is left to it: it comes next and writes every one of them again. One whose two
     * W1 reads differ changes by itself (a count, a state): never written */
    for (i = 0; i < kW32N; i++) gWrote[i] = 0;
    RvWtQuiet(1);                               /* the put-back's writes are not the engine's own: the tracker skips them */
    for (pass = 0; pass < 2 && ok; pass++)
        for (i = 0; i < kW32N && ok; i++) {
            UInt32 f = kW32[i].flags;
            if ((pass == 0) != ((f & RV_W_FIRST) != 0) || (f & (RV_W_STATUS | RV_W_NOWRITE)) || W32Bit(w->since, i) ||
                gW1[i] != gW1b[i])
                continue;
            m = W32Mask(i);
            want = W32Restorable(w, i, cmp) ? w->ref[i] : gW1[i];
            if ((gW2[i] & m) == (want & m)) continue;
            if (!Fifo(1)) ok = false;           /* a timeout: RvFail turned the engine off */
            else {
                Out((UInt32)kW32[i].off, want & m);
                gWrote[i] = 1;
                gWant[i] = want & m;
            }
        }
    RvWtQuiet(0);
    if (!ok) return false;
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu): re-written as read before it (W2 -> W1)", (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++)
        if (gWrote[i] && !W32Restorable(w, i, cmp))
            W32Item("%s 0x%08lX -> 0x%08lX", kW32[i].name, (unsigned long)gW2[i], (unsigned long)gWant[i]);
    cBack = W32End();
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu): RESTORED to bring-up %lu's value (W1 -> the reference)",
          (unsigned long)n, (unsigned long)refBy);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++)
        if (W32Restorable(w, i, cmp))
            W32Item("%s 0x%08lX -> 0x%08lX%s", kW32[i].name, (unsigned long)gW1[i], (unsigned long)w->ref[i],
                    gWrote[i] ? "" : " (as the reset left it)");
    cRest = W32End();
    w->restores += (UInt32)cRest;

    /* the pipes, as the old DRM's radeon_init_pipes for an RV350 (one pipe): GB_TILE_CONFIG, the engine idle,
     * DST_PIPE_CONFIG |= AUTO_CONFIG (read-modify-write), RB2D_DSTCACHE_MODE |= its two bits (CacheModeSet) */
    W32Say(n, "the pipes: GB_TILE_CONFIG written, RBBM_STATUS until idle, DST_PIPE_CONFIG read, AUTO_CONFIG added, "
           "RBBM_STATUS until the FIFO is empty, DST_PIPE_CONFIG read back");
    if (!Fifo(1)) return false;
    Out(R3D_GB_TILE_CONFIG, gb);
    t0 = RvTB();
    do st = RR(R_RBBM_STATUS);
    while (!W32Idle(st) && TBtoUs(RvTB() - t0) < 250000UL);
    if (!W32Idle(st)) {
        DecodeRBBM(st, o1, (int)sizeof(o1));
        LogF("re-init (bring-up %lu): the engine NOT idle 250 ms after GB_TILE_CONFIG: RBBM_STATUS 0x%08lX (%s)",
             (unsigned long)n, (unsigned long)st, o1);
        EngineOff("the re-init's pipe set-up left the engine busy 250 ms (above), before the CP was started");
        return false;
    }
    pc = RR(R2D_DST_PIPE_CONFIG);
    if (!Fifo(1)) return false;
    Out(R2D_DST_PIPE_CONFIG, pc | R2D_PIPE_AUTO_CONFIG);
    t0 = RvTB();
    do st = RR(R_RBBM_STATUS);
    while ((st & RBBM_FIFO_MASK) < 64 && TBtoUs(RvTB() - t0) < 1000UL);
    us = TBtoUs(RvTB() - t0);
    pcr = RR(R2D_DST_PIPE_CONFIG);
    RvDecodePipeConfig(pc, o1, (int)sizeof(o1));
    RvDecodePipeConfig(pcr, o2, (int)sizeof(o2));
    LogF("re-init (bring-up %lu): the pipes as the old DRM's radeon_init_pipes: GB_TILE_CONFIG 0x%08lX, the engine "
         "idle; DST_PIPE_CONFIG as found 0x%08lX (%s), 0x%08lX stored, read back 0x%08lX (%s): %s%s", (unsigned long)n,
         (unsigned long)gb, (unsigned long)pc, o1, (unsigned long)(pc | R2D_PIPE_AUTO_CONFIG), (unsigned long)pcr, o2,
         (pcr & R2D_PIPE_AUTO_CONFIG) ? "AUTO_CONFIG on" : "AUTO_CONFIG still OFF as read back", dry);
    /* the store's wait, said: a read-back with the store still in the FIFO says nothing (run 32's review; as
     * CacheModeSet's line says its own) */
    DecodeRBBM(st, o3, (int)sizeof(o3));
    LogF("re-init (bring-up %lu): the DST_PIPE_CONFIG store's wait, before its read-back: %lu us, RBBM_STATUS 0x%08lX "
         "(%s): %s", (unsigned long)n, (unsigned long)us, (unsigned long)st, o3, (st & RBBM_FIFO_MASK) >= 64 ?
         "the FIFO empty (the store had left it)" : "the FIFO NOT empty in 1 ms: the read-back may predate the store");
    W32Say(n, "the cache mode (CacheModeSet, as at every bring-up of run 31): RB2D_DSTCACHE_MODE read, its two bits "
           "added, RBBM_STATUS, RB2D_DSTCACHE_MODE read back");
    CacheModeSet("the re-init");
    gW32Cache = true;

    /* the whole 3D state again (it starts the tracker's frame over: the pipes' writes stay this re-init's for W3),
     * then Mesa's three invariants the 3D init lacks: VAP_PVS_VTX_TIMEOUT_REG (Gallium's r300_init_states writes it on
     * every chip, at the value Mesa's header names R300_2288_RV350) and the two discard thresholds (its is_rv350
     * branch) */
    for (k = 0; k < RV_WT_N / 32; k++) gWKeep[k] = w->since[k];
    /* run 33's review: each with its line on the disk first (else the last line on the disk was the cache mode's) */
    W32Say(n, "the whole 3D state written again (RvSeqInit3D, as this frame's start wrote it), RBBM_STATUS for FIFO "
           "room");
    if (!RvSeqInit3D()) return false;
    for (k = 0; k < RV_WT_N / 32; k++) w->since[k] |= gWKeep[k];
    W32Say(n, "Mesa's three invariants written: VAP_PVS_VTX_TIMEOUT_REG, RB3D_DISCARD_SRC_PIXEL_LTE_THRESHOLD and "
           "RB3D_DISCARD_SRC_PIXEL_GTE_THRESHOLD (first written in run 32's build, which stopped before them), "
           "RBBM_STATUS for FIFO room; then the engine idle (WaitIdle3D: SC_CLIP_RULE, RB3D_DSTCACHE_CTLSTAT and "
           "WAIT_UNTIL written, then RBBM_STATUS until idle)");
    if (!Fifo(3)) return false;
    Out(R3D_VAP_PVS_VTX_TIMEOUT, R3D_VTX_TIMEOUT_RV350);
    Out(R3D_RB3D_DISCARD_LTE, R3D_DISCARD_LTE_RV350);
    Out(R3D_RB3D_DISCARD_GTE, R3D_DISCARD_GTE_RV350);
    if (!WaitIdle3D()) return false;
    LogF("re-init (bring-up %lu): the whole 3D state written again (RvSeqInit3D), then Mesa's three invariants the 3D "
         "init lacks: VAP_PVS_VTX_TIMEOUT_REG 0x%08lX, RB3D_DISCARD_SRC_PIXEL_LTE_THRESHOLD 0x%08lX, _GTE_THRESHOLD "
         "0x%08lX; the engine idle", (unsigned long)n, (unsigned long)R3D_VTX_TIMEOUT_RV350,
         (unsigned long)R3D_DISCARD_LTE_RV350, (unsigned long)R3D_DISCARD_GTE_RV350);

    /* W3: as written (the 3D init's, the pipes', the invariants', the cache mode's), as put back, else as the reset
     * left it */
    W32Read(gW3, n, "W3");
    W32Status(n, "W3", gW3);
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W3: NOT as wanted (wanted, reads)", (unsigned long)n);
    W32Begin(head, "; ");
    for (i = 0; i < kW32N; i++) {
        if (kW32[i].flags & RV_W_STATUS) continue;
        m = W32Mask(i);
        want = (W32Bit(w->since, i) ? W32Val(i) : gWrote[i] ? gWant[i] : gW2[i]) & m;
        if ((gW3[i] & m) != want)
            W32Item("%s 0x%08lX, reads 0x%08lX", kW32[i].name, (unsigned long)want, (unsigned long)gW3[i]);
    }
    cBad = W32End();
    RvFmt(head, (int)sizeof(head), "re-init (bring-up %lu) W3 (offset=value)", (unsigned long)n);
    W32Dump(head, gW3);
    if (cmp) RvFmt(o1, (int)sizeof(o1), "RESTORED to bring-up %lu's value", (unsigned long)refBy);
    else RvFmt(o1, (int)sizeof(o1), "RESTORED (no reference before this bring-up)");
    LogF("re-init (bring-up %lu) DONE: the reset changed %d registers, %d re-written as read before it, %d %s, %d of %d "
         "not as wanted after; the CP's bring-up goes on (this boot: re-inits %lu, resets %lu, skips %lu, registers "
         "restored %lu; this process's log lines lost %lu)", (unsigned long)n, cReset, cBack, cRest, o1, cBad,
         kW32N - cStat, (unsigned long)w->reInits, (unsigned long)w->resets, (unsigned long)w->skips,
         (unsigned long)w->restores, (unsigned long)LogLost());
    return true;
}

/* AlBook run 32's re-init (above), from CpBringUp before the microcode, the engine idle (CpReady waited). Skipped
 * (logged, nothing written) unless the bring-up is at a frame's start (RingForFrameStart), every engine clock reads
 * forced, the engine reads idle through W1 and no queue of the CP is on; then the bring-up goes on: the microcode, the
 * self-test, then (gW32Cache false) CpBringUp's cache mode. False only when the engine went off (a wait
 * timed out, or the reset or the pipes' set-up left it busy).
 * S->wt.us: what the re-inits took (hosttest's bounds on a frame's start leave it out). aperture: the registers'
 * address (CpBringUp's S->mmio), a number W1's own-address list compares with (AlBook run 35) */
static Boolean ReInit32(UInt32 aperture)
{
    RvWt *w = &S->wt;
    UInt32 t0 = RvTB();
    Boolean ok;
    w->reInits++;
    gW32Cache = false;
    gW32Read = false;
    ok = ReInit32Body(w, S->ring.bringUps, aperture);
    /* run 33's review: its last line (DONE, SKIPPED, or the engine off) on the disk before the bring-up's next access,
     * the microcode's (else a stop there would leave W3's last block, or the start's line, last on the disk) */
    LogFlushBefore("after the re-init, before the CP's bring-up goes on");
    w->us += TBtoUs(RvTB() - t0);
    return ok;
}
#endif
/* HOSTTEST-END cpdown */

/* ==== DIAG29: AlBook run 29's diagnostic build (2026-12-14) ======================================================
 * Run 28 [measured, 2026-12-13]: after a sleep and wake, UT's second frame went into the ring
 * (13,904 dwords) and never finished; a wait for the ring timed out with RBBM_STATUS 0x84010140 (FIFO free 64; busy:
 * CP_CMDSTRM GA). The stop then put RB_RPTR at 0, so how far the CP had got in those dwords was not known, nor which
 * draw the 3D pipe was in. This build asks the GPU:
 *  - a FENCE after every draw through the ring (RvDiagFence; rv_seq.c RvSeqFence): SCRATCH_REG0 = 0xA21FFkkk, "issued"
 *    (the CP has sent draw kkk of the process's frame FF whole), then Finish3D's own three writes (the SC write that
 *    closes the draw, the 3D cache flushed and freed, WAIT_UNTIL 3D idle and clean), then SCRATCH_REG0 = 0xA22FFkkk,
 *    "done" (that draw has finished). After the flip's writes, a mark 0xA23FFkkk (no wait). Each frame's fences count
 *    from 1 (kkk mod 4096, FF mod 256). The values are PACKET2s should the CP ever take one for a header (the frame
 *    probe's rule). Draws through MMIO (the ring off) get none.
 *  - a MAP of this copy's last kDiagMap fences: where in the ring each began, after which draw, of how many vertices;
 *    begun again with the ring (RvHwRingReset: each frame's resume puts both pointers at 0). UT's game frames take up
 *    to 75,850 ring dwords [measured: run 28], more than the ring's 65,536, so a walk of the ring begins at the newest
 *    fence behind the CP, not at the frame's start.
 *  - at a TIMEOUT, before the CP's stop (RvFail: DiagStall): RB_RPTR, RB_WPTR, CP_CSQ_CNTL, CP_CSQ_STAT, CP_STAT,
 *    RBBM_STATUS, MC_STATUS and SCRATCH_REG0, each decoded; the draw behind the fence SCRATCH_REG0 holds, and the next;
 *    the last wait for the ring (when it began, where RB_RPTR and SCRATCH_REG0 stood then, its last progress); the
 *    ring's packets around the CP, decoded, the CP's place marked; and the call chain that waited (return addresses,
 *    which the build's rv.xcoff names). SCRATCH_REG0
 *    is read while the GPU may be busy, as ATI's ATIResManager polls its stamps there (ARMQSTimeStampElapsed)
 *    and Linux's radeon its fences on an AGP card
 *    (DiagStall). The CP's registers go to the disk before SCRATCH_REG0 is read, they and it before the ring is read
 *    from VRAM, and the ring before the stack is walked.
 * What run 29 asks: which draw the 3D pipe hangs in after a wake. SCRATCH_REG0 "issued" k: draw k went to the GPU
 * whole and never finished; "done" k: draw k finished, and the CP stopped before draw k+1 was sent whole (in its state
 * or its vertices). The window's T lines give that draw's state. If no hang comes with the fences, the hang needs work
 * overlapping in the GPU (a draw still running while the next one's state or vertices arrive), which the fences forbid.
 * The fences make each draw wait for the one before it and flush the 3D cache, as every frame's end already does:
 * slower, and no write the engine does not already make. Only a build with RV_DIAG29 1 (build.sh DIAG29=1, which
 * opens DIAG28's window too) has any of it; the default build compiles none of it. In a dry run only, "R3xx RAVE Diag
 * Stall" in Extensions stalls the first frame from the process's second on to reach a third fence, there, as if the 3D
 * pipe hung in that draw: the simulated registers are set as such a CP would read them, then the timeout's own path
 * runs, so QEMU checks the capture and the decoder against a known answer. */
#if RV_DIAG29 && !RV_DIAG28
#error "DIAG29 includes DIAG28's window: build them together (build.sh DIAG29=1)"
#endif
#if RV_DIAG29
#define kDiagMap        1024UL                  /* fences remembered: a full ring of UT's draws and their fences */
#define kDiagStallFile  "R3xx RAVE Diag Stall"
#define kDiagMcStatus   0x0150UL                /* MC_STATUS (Linux v6.6 radeon_reg.h RADEON_MC_STATUS) */
#define kDiagChain      24                      /* return addresses walked at a stall: the engine's six or so, then
                                                 * the RAVE manager's and the application's (QEMU's test: 14 reached
                                                 * the application's code) */
#define kDiagBack       12                      /* packets logged before the CP's place */
#define kDiagAfter      10                      /* and after RB_RPTR's */
#define kDiagShown      48                      /* at most, in all */
#define DIAG29_VAL(ph, f, k) (0xA2000000UL | ((UInt32)(ph) << 20) | (((UInt32)(f) & 0xFFUL) << 12) | \
                              ((UInt32)(k) & 0xFFFUL))
typedef struct {
    UInt32 at;                                  /* the ring offset of the fence's first dword (a packet boundary) */
    UInt32 cum;                                 /* gRvRingDw then: this copy's ring dwords written before it */
    UInt32 val;                                 /* its "done" value (the flip's: its mark) */
    UInt32 frame, k;                            /* the process's frame and the fence's number in it, whole */
    UInt32 n;                                   /* the draw's vertices or indices; the Z mask clear's dwords */
    UInt32 hand;                                /* S->ring.handovers then: another copy has written since if it differs */
    UInt8  kind, prim;                          /* RV_FENCE_*; the draw's primitive */
} DiagFenceEnt;
static DiagFenceEnt gDiagMap[kDiagMap];
static UInt32  gDiagMapN = 0;                   /* fences this copy made */
static UInt32  gDiagMapFirst = 0;               /* the first of them since the ring's last reset */
static UInt32  gDiagResetCum = 0;               /* gRvRingDw at that reset (the ring's offset 0) */
static UInt32  gDiagResetHand = 0;              /* and S->ring.handovers */
static Boolean gDiagResetSeen = false;
static UInt32  gDiagFrame = 0, gDiagK = 0;      /* the frame the fences count in, and its last fence */
static UInt32  gDiagLastVal = 0;                /* the last fence value written */
static Boolean gDiagStall = false;              /* a dry run's test stall asked for (kDiagStallFile) */
static Boolean gDiagStalled = false;            /* and made */
void RvFail(const char *what);                  /* below */

static const char *DiagPrim(UInt32 vf)          /* VAP_VF_CNTL's PRIM_TYPE (r300_reg.h R300_VAP_VF_CNTL__PRIM_*) */
{
    switch (vf & 0xFUL) {
    case 0: return "no primitive";
    case 1: return "points";
    case 2: return "lines";
    case 3: return "a line strip";
    case 4: return "triangles";
    case 5: return "a triangle fan";
    case 6: return "a triangle strip";
    case 12: return "a line loop";
    case 13: return "quads";
    case 14: return "a quad strip";
    case 15: return "a polygon";
    }
    return "a primitive type this engine never draws";
}

static void DiagWhat(const DiagFenceEnt *e, char *o, int max)
{
    if (e->kind == RV_FENCE_IMMD)
        RvFmt(o, max, "a 3D_DRAW_IMMD_2 of %lu vertices (%s)", (unsigned long)e->n, DiagPrim(e->prim));
    else if (e->kind == RV_FENCE_INDX)
        RvFmt(o, max, "a 3D_DRAW_INDX_2 of %lu indices (%s)", (unsigned long)e->n, DiagPrim(e->prim));
    else if (e->kind == RV_FENCE_ZMASK)
        RvFmt(o, max, "a 3D_CLEAR_ZMASK of %lu dwords (a depth clear)", (unsigned long)e->n);
    else if (e->kind == RV_FENCE_FLIP)
        RvFmt(o, max, "the flip's writes (a mark: no wait)");
    else
        RvFmt(o, max, "an unknown kind %lu", (unsigned long)e->kind);
}

/* a value SCRATCH_REG0 can hold, said. A fence's value holds its frame mod 256 and its number mod 4096: the map's
 * entry (DiagFenceDraws) has them whole */
static void DiagValue(UInt32 v, char *o, int max)
{
    UInt32 ph = (v >> 20) & 0xFUL, f = (v >> 12) & 0xFFUL, k = v & 0xFFFUL;
    if ((v >> 24) == 0xA2UL && ph == 1)
        RvFmt(o, max, "fence %lu of frame %lu (mod 256) ISSUED: the CP had sent that draw whole, and its wait for 3D "
              "idle had not ended", (unsigned long)k, (unsigned long)f);
    else if ((v >> 24) == 0xA2UL && ph == 2)
        RvFmt(o, max, "fence %lu of frame %lu (mod 256) DONE: that draw had finished", (unsigned long)k,
              (unsigned long)f);
    else if ((v >> 24) == 0xA2UL && ph == 3)
        RvFmt(o, max, "mark %lu of frame %lu (mod 256): the flip's writes had been made", (unsigned long)k,
              (unsigned long)f);
    else if ((v & 0xFFFF0000UL) == 0x80A50000UL)
        RvFmt(o, max, "a frame's probe (probe %lu): no fence since", (unsigned long)(v & 0xFFFFUL));
    else if ((v & 0xFFFF0000UL) == 0x805A0000UL)
        RvFmt(o, max, "a bring-up's self-test (bring-up %lu): no fence since", (unsigned long)(v & 0xFFFFUL));
    else
        RvFmt(o, max, "not a value this engine writes");
}

/* rv_hw.c's RvHwRingReset: the ring starts again at offset 0, and the fences before are no longer in it */
void RvDiagRingReset(void)
{
    gDiagMapFirst = gDiagMapN;
    gDiagResetCum = gRvRingDw;
    gDiagResetHand = S ? S->ring.handovers : 0;
    gDiagResetSeen = true;
}

static void DiagStallTest(const DiagFenceEnt *e, UInt32 issued);

/* rv_seq.c, after a draw: the fence, its map entry, and in the window its F line. True with the ring off (no fence);
 * false when the fence could not be written, or the engine is off after it */
Boolean RvDiagFence(int kind, UInt32 prim, UInt32 n)
{
    UInt32 f, k, at, cum, issued, done;
    DiagFenceEnt *e;
    Boolean stall;
    char o[160];
    if (!S || !RvHwRingOn()) return true;
    f = gInfo.frames + 1;                       /* the process's frame the draw is in: those ended, and this one */
    if (f != gDiagFrame) {
        gDiagFrame = f;
        gDiagK = 0;
    }
    k = ++gDiagK;
    at = S->ring.w;
    cum = gRvRingDw;
    issued = DIAG29_VAL(kind == RV_FENCE_FLIP ? 3 : 1, f, k);
    done = DIAG29_VAL(kind == RV_FENCE_FLIP ? 3 : 2, f, k);
    if (!(kind == RV_FENCE_FLIP ? RvSeqMark(done) : RvSeqFence(issued, done))) return false;
    if (!RvHwRingOn()) return RvEngineOn();     /* the fence went through MMIO (the ring went off in its claim) */
    e = &gDiagMap[gDiagMapN % kDiagMap];
    e->at = at;
    e->cum = cum;
    e->val = done;
    e->frame = f;
    e->k = k;
    e->n = n;
    e->hand = S->ring.handovers;
    e->kind = (UInt8)kind;
    e->prim = (UInt8)prim;
    gDiagMapN++;
    gDiagLastVal = done;
    stall = gDiagStall && !gDiagStalled && f >= 2 && k >= 3 && kind != RV_FENCE_FLIP;  /* a dry run's test only */
    if (gDiag || stall) {                       /* the test's fence too: R3xx RAVE Test draws no ring frame in the window */
        DiagWhat(e, o, (int)sizeof(o));
        LogF("F frame %lu fence %lu (0x%08lX): after %s; the fence from ring dword %lu", (unsigned long)f,
             (unsigned long)k, (unsigned long)done, o, (unsigned long)at);
    }
    if (stall) DiagStallTest(e, issued);
    return RvEngineOn();
}

/* the ring's dword i as the CP reads it */
static UInt32 DiagRd(UInt32 i)
{
    return RvRingLE(((const volatile UInt32 *)(gRvVRAM + S->ring.off))[i & (S->ring.dwords - 1UL)]);
}

/* DIAG29, a dry run's test only ("R3xx RAVE Diag Stall"): as if the 3D pipe hung in the draw just fenced, the
 * simulated CP holds at the fence's WAIT_UNTIL: SCRATCH_REG0 the "issued" value, the CP's next dword the fence's
 * last write, RB_RPTR as far past it as a queue's worth (at most 64 dwords, to the last commit) and CSQ_CNT_PRIMARY
 * that many. Then the timeout's own path (RvFail). Its log must name this fence ISSUED and mark the fence's last write
 * as the CP's next. gDiagStall is set only in a dry run; checked again here */
static void DiagStallTest(const DiagFenceEnt *e, UInt32 issued)
{
    UInt32 m, i, p, q;
    if (!S->dryRun) return;
    gDiagStalled = true;
    RvHwKick();                                 /* the fence committed: the simulated CP holds it all */
    m = S->ring.dwords - 1UL;
    i = e->at & m;
    while (i != (S->ring.w & m) && (DiagRd(i) >> 30) == 2UL) i = (i + 1UL) & m;    /* a commit's pad first */
    p = (i + 8UL) & m;                          /* past SCRATCH_REG0 issued, SC_CLIP_RULE, the flush, WAIT_UNTIL */
    q = (S->ring.committed - p) & m;
    if (q > 64UL) q = 64UL;
    WR(R_CP_RB_RPTR, (p + q) & m);
    WR(R_CP_CSQ_CNTL, (RR(R_CP_CSQ_CNTL) & ~0xFFUL) | q);
    WR(R_SCRATCH_REG0, issued);
    LogF("DIAG29: \"" kDiagStallFile "\" (a dry run's test): the simulated CP now holds at frame %lu's fence %lu's "
         "WAIT_UNTIL: SCRATCH_REG0 0x%08lX, RB_RPTR %lu, CSQ_CNT_PRIMARY %lu. The timeout's own path follows: it must "
         "name that fence ISSUED and mark ring dword %lu as the CP's next", (unsigned long)e->frame, (unsigned long)e->k,
         (unsigned long)issued, (unsigned long)((p + q) & m), (unsigned long)q, (unsigned long)p);
    RvFail("DIAG29: a dry run's test stall (\"" kDiagStallFile "\")");
}

/* the draw behind the fence SCRATCH_REG0 holds, and the next one this copy fenced */
static void DiagFenceDraws(UInt32 v)
{
    UInt32 i, lo = gDiagMapN > kDiagMap ? gDiagMapN - kDiagMap : 0;
    char o[160];
    if ((v >> 24) != 0xA2UL) return;
    for (i = gDiagMapN; i > lo; i--) {
        const DiagFenceEnt *e = &gDiagMap[(i - 1UL) % kDiagMap];
        if ((e->val & 0x000FFFFFUL) != (v & 0x000FFFFFUL)) continue;   /* the frame (mod 256) and the fence (mod 4096) */
        DiagWhat(e, o, (int)sizeof(o));
        LogF("DIAG29:   that fence, frame %lu's %lu, came after %s; the fence from ring dword %lu", (unsigned long)e->frame,
             (unsigned long)e->k, o, (unsigned long)e->at);
        if (i < gDiagMapN) {
            const DiagFenceEnt *x = &gDiagMap[i % kDiagMap];
            DiagWhat(x, o, (int)sizeof(o));
            LogF("DIAG29:   the next fence this copy wrote, frame %lu's %lu, came after %s; the fence from ring dword %lu",
                 (unsigned long)x->frame, (unsigned long)x->k, o, (unsigned long)x->at);
        } else {
            LogF("DIAG29:   this copy wrote no fence after it");
        }
        return;
    }
    LogF("DIAG29:   no fence 0x%08lX among the %lu this copy remembers", (unsigned long)v, (unsigned long)(gDiagMapN - lo));
}

/* the last wait for the ring (rv_hw.c WaitRing), from now */
static void DiagWaitSays(UInt32 now)
{
    const RvWaitTr *t = &gRvWaitTr;
    char o[160];
    if (t->state == 0) {
        LogF("DIAG29:   no wait for the ring (WaitRing) in this copy yet");
        return;
    }
    DiagValue(t->s0, o, (int)sizeof(o));
    LogF("DIAG29:   the last wait for the ring (WaitRing, this copy's %lu): %s; it began %lu us before this, with RB_RPTR "
         "%lu, the FIFO's free count %lu, SCRATCH_REG0 0x%08lX (%s)", (unsigned long)t->waits, t->state == 1 ?
         "still running" : t->state == 2 ? "it ended with the CP done" : "it TIMED OUT",
         (unsigned long)TBtoUs(now - t->startTB), (unsigned long)t->r0, (unsigned long)t->f0, (unsigned long)t->s0, o);
    LogF("DIAG29:   its last progress (RB_RPTR or the FIFO's free count moved; its first poll counts) %lu us before "
         "this, to RB_RPTR %lu, the FIFO's free count %lu; %lu poll(s)", (unsigned long)TBtoUs(now - t->lastTB),
         (unsigned long)t->lastR, (unsigned long)t->lastF, (unsigned long)t->polls);
}

/* a packet boundary behind the CP's next dword p, in the order written up to the writer w: the fence of this copy's
 * before the newest one that is not past p (so the draw that fence follows is walked too), or that newest one if the
 * older is gone; else the ring's offset 0, if nothing has wrapped since its reset. None once another copy has written
 * through the GPU since (S->ring.handovers moved): this copy's count of ring dwords no longer says what is in the ring */
static Boolean DiagWalkStart(UInt32 p, UInt32 w, UInt32 *start, char *why, int max)
{
    UInt32 size = S->ring.dwords, m = size - 1UL, bp = (w - p) & m, i, lo;
    lo = gDiagMapN > kDiagMap ? gDiagMapN - kDiagMap : 0;
    if (lo < gDiagMapFirst) lo = gDiagMapFirst;
    for (i = gDiagMapN; i > lo; i--) {
        const DiagFenceEnt *e = &gDiagMap[(i - 1UL) % kDiagMap];
        if (gRvRingDw - e->cum >= size || e->hand != S->ring.handovers) break;     /* written over since (and older) */
        if (((w - e->at) & m) < bp) continue;   /* past the CP's place */
        if (i - 1UL > lo && gRvRingDw - gDiagMap[(i - 2UL) % kDiagMap].cum < size &&
            gDiagMap[(i - 2UL) % kDiagMap].hand == S->ring.handovers)   /* the older one by the same two rules */
            e = &gDiagMap[(i - 2UL) % kDiagMap];
        *start = e->at & m;
        RvFmt(why, max, "frame %lu's fence %lu", (unsigned long)e->frame, (unsigned long)e->k);
        return true;
    }
    if (gDiagResetSeen && gRvRingDw - gDiagResetCum < size && gDiagResetHand == S->ring.handovers) {
        *start = 0;
        RvFmt(why, max, "the ring's start (its last reset)");
        return true;
    }
    return false;
}

static const char *DiagRegName(UInt32 reg)
{
    static const struct { UInt32 reg; const char *name; } k[] = {
        { R_SCRATCH_REG0, "SCRATCH_REG0" }, { R3D_WAIT_UNTIL, "WAIT_UNTIL" }, { R3D_SC_CLIP_RULE, "SC_CLIP_RULE" },
        { R3D_RB3D_DSTCACHE_CTLSTAT, "RB3D_DSTCACHE_CTLSTAT" }, { R3D_ZB_ZCACHE_CTLSTAT, "ZB_ZCACHE_CTLSTAT" },
        { R3D_VAP_VF_CNTL, "VAP_VF_CNTL" }, { R3D_VAP_VF_MAX_VTX_INDX, "VAP_VF_MAX_VTX_INDX" },
        { R3D_VAP_VF_MIN_VTX_INDX, "VAP_VF_MIN_VTX_INDX" }, { R_CRTC_OFFSET, "CRTC_OFFSET" },
        { R3D_TX_INVALTAGS, "TX_INVALTAGS" }, { R3D_ZB_DEPTHCLEARVALUE, "ZB_DEPTHCLEARVALUE" },
        { R3D_RB3D_COLOROFFSET0, "RB3D_COLOROFFSET0" }, { R3D_ZB_DEPTHOFFSET, "ZB_DEPTHOFFSET" },
        { R3D_TX_OFFSET_0, "TX_OFFSET_0" }, { R3D_TX_OFFSET_1, "TX_OFFSET_1" }, { R3D_TX_ENABLE, "TX_ENABLE" },
        { R3D_TX_BORDER_COLOR_0, "TX_BORDER_COLOR_0" }, { R3D_RB3D_CCTL, "RB3D_CCTL" },
        { R3D_RB3D_BLENDCNTL, "RB3D_BLENDCNTL" }, { R3D_ZB_CNTL, "ZB_CNTL" }, { R3D_ZB_ZSTENCILCNTL, "ZB_ZSTENCILCNTL" },
        { R3D_ZB_STENCILREFMASK, "ZB_STENCILREFMASK" }, { R3D_FG_DEPTH_SRC, "FG_DEPTH_SRC" },
        { R3D_VAP_VTX_SIZE, "VAP_VTX_SIZE" }, { R3D_VAP_CNTL_STATUS, "VAP_CNTL_STATUS" } };
    int i;
    for (i = 0; i < (int)(sizeof(k) / sizeof(k[0])); i++)
        if (k[i].reg == reg) return k[i].name;
    return NULL;
}

/* a register write's value said, for the registers a fence, a draw and a flip write */
static void DiagRegSays(UInt32 reg, UInt32 v, char *o, int max)
{
    static const struct { int bit; const char *name; } wu[] = {     /* Linux v6.6 radeon_reg.h RADEON_WAIT_* */
        { 0, "CRTC_PFLIP" }, { 1, "RE_CRTC_VLINE" }, { 2, "FE_CRTC_VLINE" }, { 3, "CRTC_VLINE" }, { 8, "DMA_VID_IDLE" },
        { 9, "DMA_GUI_IDLE" }, { 10, "CMDFIFO" }, { 11, "OV0_FLIP" }, { 13, "AGP_FLUSH" }, { 14, "2D_IDLE" },
        { 15, "3D_IDLE" }, { 16, "2D_IDLECLEAN" }, { 17, "3D_IDLECLEAN" }, { 18, "HOST_IDLECLEAN" }, { 28, "VAP_IDLE" },
        { 30, "BOTH_CRTC_PFLIP" } };
    static const char *const walk[4] = { "state-based", "indices", "a vertex list", "the vertex data in the packet" };
    char t[160];
    int i, p;
    o[0] = 0;
    if (reg == R_SCRATCH_REG0) {
        DiagValue(v, t, (int)sizeof(t));
        RvFmt(o, max, " (%s)", t);
    } else if (reg == R3D_WAIT_UNTIL) {
        p = RvFmt(o, max, " (waits for");
        for (i = 0; i < (int)(sizeof(wu) / sizeof(wu[0])); i++)
            if ((v >> wu[i].bit) & 1UL) p += RvFmt(o + p, max - p, " %s", wu[i].name);
        RvFmt(o + p, max - p, ")");
    } else if (reg == R3D_VAP_VF_CNTL) {
        RvFmt(o, max, " (%s, %s, %lu vertices)", DiagPrim(v), walk[(v >> 4) & 3UL], (unsigned long)(v >> 16));
    } else if (reg == R3D_RB3D_DSTCACHE_CTLSTAT) {
        RvFmt(o, max, " (%s%s%s)", (v & R3D_DC_FLUSH_3D) ? "flush 3D" : "", (v & R3D_DC_FLUSH_3D) && (v & R3D_DC_FREE_3D) ?
              ", " : "", (v & R3D_DC_FREE_3D) ? "free 3D" : "");
    } else if (reg == R3D_SC_CLIP_RULE && v == 0xAAAAUL) {
        RvFmt(o, max, " (the SC write that closes a draw)");
    }
}

static const char *DiagOp(UInt32 op)
{
    return op == CP_3D_DRAW_IMMD_2 ? "3D_DRAW_IMMD_2" : op == CP_3D_DRAW_INDX_2 ? "3D_DRAW_INDX_2" :
           op == CP_3D_CLEAR_ZMASK ? "3D_CLEAR_ZMASK" : op == CP_3D_LOAD_VBPNTR ? "3D_LOAD_VBPNTR" :
           "an opcode this engine never writes";
}

/* one packet of the walk (n: its dwords; a run of no-ops counts as one), with the CP's places marked */
static void DiagPacket(UInt32 off, UInt32 h, UInt32 n, Boolean markP, Boolean markR, UInt32 p, UInt32 r, UInt32 cnt)
{
    char b[520], s[200];
    int len;
    UInt32 type = h >> 30;
    if (type == 2) {
        len = RvFmt(b, (int)sizeof(b), "DIAG29:     ring %lu: %lu no-op(s) (PACKET2)", (unsigned long)off, (unsigned long)n);
    } else if (type == 0) {
        UInt32 reg = (h & 0x1FFFUL) << 2, v = DiagRd(off + 1UL);
        const char *nm = DiagRegName(reg);
        DiagRegSays(reg, v, s, (int)sizeof(s));
        if (nm) len = RvFmt(b, (int)sizeof(b), "DIAG29:     ring %lu: PACKET0 %s = 0x%08lX%s", (unsigned long)off, nm,
                            (unsigned long)v, s);
        else len = RvFmt(b, (int)sizeof(b), "DIAG29:     ring %lu: PACKET0 register 0x%04lX = 0x%08lX",
                         (unsigned long)off, (unsigned long)reg, (unsigned long)v);
        if (n > 2UL)
            len += RvFmt(b + len, (int)sizeof(b) - len, ", and %lu more value(s) %s", (unsigned long)(n - 2UL),
                         (h & 0x8000UL) ? "to the same register" : "to the registers after it");
    } else {
        UInt32 op = (h >> 8) & 0xFFUL;
        len = RvFmt(b, (int)sizeof(b), "DIAG29:     ring %lu: PACKET3 %s (opcode 0x%02lX), %lu dwords", (unsigned long)off,
                    DiagOp(op), (unsigned long)op, (unsigned long)n);
        if (op == CP_3D_DRAW_IMMD_2 || op == CP_3D_DRAW_INDX_2) {
            UInt32 vf = DiagRd(off + 1UL);
            len += RvFmt(b + len, (int)sizeof(b) - len, ": VAP_VF_CNTL 0x%08lX (%s, %lu vertices)", (unsigned long)vf,
                         DiagPrim(vf), (unsigned long)(vf >> 16));
        }
    }
    if (markP)
        len += RvFmt(b + len, (int)sizeof(b) - len, "  <<< the CP's next dword, estimated: %lu (RB_RPTR less "
                     "CSQ_CNT_PRIMARY %lu)", (unsigned long)p, (unsigned long)cnt);
    if (markR)
        RvFmt(b + len, (int)sizeof(b) - len, "  <<< RB_RPTR %lu: the CP has fetched up to here", (unsigned long)r);
    LogF("%s", b);
}

/* the ring's packets from start: the kDiagBack before the packet holding the CP's next dword p, that packet, and on to
 * kDiagAfter past the one holding RB_RPTR (r); the walk stops at the writer w */
static void DiagWalk(UInt32 start, UInt32 p, UInt32 r, UInt32 w, UInt32 cnt)
{
    UInt32 m = S->ring.dwords - 1UL, dP = (p - start) & m, dR = (r - start) & m, dW = (w - start) & m, d = 0;
    UInt32 back[kDiagBack][3], nb = 0, i, after = 0, shown = 0;
    Boolean reached = false;
    if (dP > dR || dR > dW) {
        LogF("DIAG29:     not walked: the CP's next dword (%lu) and RB_RPTR (%lu) do not lie in that order between ring "
             "dword %lu and the writer (%lu)", (unsigned long)p, (unsigned long)r, (unsigned long)start, (unsigned long)w);
        return;
    }
    while (d < dW) {
        UInt32 at = (start + d) & m, h = DiagRd(at), type = h >> 30, n;
        if (type == 2) {
            n = 1;
            while (d + n < dW && (DiagRd(start + d + n) >> 30) == 2UL) n++;
        } else if (type == 1) {
            LogF("DIAG29:     ring %lu: 0x%08lX, a PACKET1 (this engine never writes one): the walk stops",
                 (unsigned long)at, (unsigned long)h);
            return;
        } else {
            n = ((h >> 16) & 0x3FFFUL) + 2UL;
        }
        if (d + n > dW) {
            LogF("DIAG29:     ring %lu: 0x%08lX, a packet of %lu dwords that runs past the writer (%lu): the walk stops",
                 (unsigned long)at, (unsigned long)h, (unsigned long)n, (unsigned long)w);
            return;
        }
        if (!reached && d + n <= dP) {          /* before the CP's place: kept, the newest kDiagBack */
            back[nb % kDiagBack][0] = at;
            back[nb % kDiagBack][1] = h;
            back[nb % kDiagBack][2] = n;
            nb++;
            d += n;
            continue;
        }
        if (!reached) {
            reached = true;
            for (i = nb > kDiagBack ? nb - kDiagBack : 0; i < nb; i++, shown++)
                DiagPacket(back[i % kDiagBack][0], back[i % kDiagBack][1], back[i % kDiagBack][2], false, false, p, r, cnt);
        }
        if (++shown > kDiagShown) {
            LogF("DIAG29:     (the walk stops at ring dword %lu: %lu line(s) shown)", (unsigned long)at,
                 (unsigned long)kDiagShown);
            return;
        }
        DiagPacket(at, h, n, dP >= d && dP < d + n, dR >= d && dR < d + n, p, r, cnt);
        if (d + n > dR && ++after > kDiagAfter) return;
        d += n;
    }
    if (!reached)
        for (i = nb > kDiagBack ? nb - kDiagBack : 0; i < nb; i++)
            DiagPacket(back[i % kDiagBack][0], back[i % kDiagBack][1], back[i % kDiagBack][2], false, false, p, r, cnt);
    if (dP == dW) LogF("DIAG29:     the CP's next dword, estimated, is the writer's (%lu): it had everything", (unsigned long)w);
    if (dR == dW) LogF("DIAG29:     RB_RPTR is the writer's (%lu): the CP had fetched everything written", (unsigned long)w);
}

/* the call chain at the stall: the PowerPC back chain (a frame's first word is its caller's frame, and the return
 * address into that caller is saved at +8 of it), as usb-wake's ActHook walks it; frames climb, and a jump of 64 KB, a
 * backward one or a Mixed Mode switch frame (the low bit set) ends it. Task level only: it reads this task's live
 * frames and nothing else. Each return address is a number: the build's own symbol table names those in the engine
 * (rv.xcoff, nm -n: RvFmt's code address, logged with them, is RvFmt's offset there). No code is read to name them
 * here: GCC orders the engine's functions as it likes, so no two of them bound its code, and a scan for a traceback
 * table past the end of a code section could read memory that is not there */
static void DiagChain(void)
{
    UInt32 sp = (UInt32)__builtin_frame_address(0), f, prev, a, base;
    char b[700];
    int n = 0, len;
    if (CurrentExecutionLevel() != kTaskLevel) {
        LogF("DIAG29:   the call chain not walked: not at task level");
        return;
    }
    base = *(const UInt32 *)(UInt32)&RvFmt;     /* RvFmt's code address: a TVector's first word */
    len = RvFmt(b, (int)sizeof(b), "DIAG29:   the call chain, nearest first, as return addresses (RvFmt's code at "
                "%08lX: the build's rv.xcoff names those in the engine):", (unsigned long)base);
    prev = sp;
    f = (sp && !(sp & 3UL)) ? *(const volatile UInt32 *)sp : 0;
    while (n < kDiagChain && !(f & 3UL) && f > prev && f - prev < 0x10000UL) {
        a = *(const volatile UInt32 *)(f + 8UL);
        n++;
        len += RvFmt(b + len, (int)sizeof(b) - len, " %d %08lX;", n, (unsigned long)a);
        prev = f;
        f = *(const volatile UInt32 *)f;
    }
    RvFmt(b + len, (int)sizeof(b) - len, " %s", (f & 1UL) ? "then a Mixed Mode switch frame (68K code beyond)" :
          n >= kDiagChain ? "(more frames not walked)" : "the end of the chain");
    LogF("%s", b);
}

/* RvFail, before the CP's stop: where the CP stood, the fence, the last wait, the ring around the CP, the call chain */
static void DiagStall(const char *what)
{
    RvCpRegs s;
    UInt32 scratch, mc, now = RvTB(), m, w, r, cnt, p, start;
    char o1[240], o2[240], why[80];
    RvCpRead(&s);                               /* the CP's and RBBM_STATUS: registers below 0x1400, never queued */
    mc = RR(kDiagMcStatus);
    LogF("DIAG29: THE STALL (%s, during %s; this process had ended %lu frame(s)), read before the CP's stop%s: RB_RPTR "
         "%lu (the CP has fetched the ring up to here), RB_WPTR %lu, the last commit %lu, this copy's writer at %lu, a "
         "ring of %lu dwords", what, gRvWhere, (unsigned long)gInfo.frames, S->dryRun ? " (DRY RUN: simulated)" : "",
         (unsigned long)(s.rbRptr & RB_PTR_MASK),
         (unsigned long)(s.rbWptr & RB_PTR_MASK), (unsigned long)S->ring.committed, (unsigned long)S->ring.w,
         (unsigned long)S->ring.dwords);
    RvDecodeCSQCntl(s.csqCntl, o1, (int)sizeof(o1));
    RvDecodeCSQStat(s.csqStat, o2, (int)sizeof(o2));
    LogF("DIAG29:   CP_CSQ_CNTL 0x%08lX (%s); CP_CSQ_STAT 0x%08lX (%s)", (unsigned long)s.csqCntl, o1,
         (unsigned long)s.csqStat, o2);
    RvDecodeCPStat(s.cpStat, o1, (int)sizeof(o1));
    DecodeRBBM(s.rbbm, o2, (int)sizeof(o2));
    LogF("DIAG29:   CP_STAT 0x%08lX (%s); RBBM_STATUS 0x%08lX (%s); MC_STATUS 0x%08lX (Linux v6.6 radeon_reg.h: "
         "MEM_PWRUP_COMPL A %lu B %lu C %lu D %lu, R300_MC_IDLE %lu; Sleep Trace read 0x00000003 at run 28's launch, "
         "the engine idle)", (unsigned long)s.cpStat, o1, (unsigned long)s.rbbm, o2, (unsigned long)mc,
         (unsigned long)(mc & 1UL), (unsigned long)((mc >> 1) & 1UL), (unsigned long)((mc >> 2) & 1UL),
         (unsigned long)((mc >> 3) & 1UL), (unsigned long)((mc >> 4) & 1UL));
    if (LogSafe()) LogFlush(true);
    /* SCRATCH_REG0 after those are on the disk: it is in the range the AMD guide calls queued before R5xx (0x1400-
     * 0x1EFF), which the CP test read only with the engine idle. ATI's ATIResManager reads it with the GPU running
     * (ARMQSTimeStampElapsed), and Linux v6.6's radeon reads its fences so on an AGP card (radeon_wb_init: write-back
     * "often unreliable on AGP"; radeon_fence_read: RREG32(scratch_reg)), its lockup check included
     * (radeon_fence_check_lockup -> radeon_fence_activity -> radeon_fence_read): it does not wait for a hung GPU. The
     * order costs nothing if that is so, and keeps the CP's registers if it is not */
    scratch = RR(R_SCRATCH_REG0);
    DiagValue(scratch, o1, (int)sizeof(o1));
    DiagValue(gDiagLastVal, o2, (int)sizeof(o2));
    LogF("DIAG29:   SCRATCH_REG0 0x%08lX: %s. The last fence this copy wrote: 0x%08lX (%s); fences this copy %lu, since "
         "the ring's last reset %lu", (unsigned long)scratch, o1, (unsigned long)gDiagLastVal, o2,
         (unsigned long)gDiagMapN, (unsigned long)(gDiagMapN - gDiagMapFirst));
    DiagFenceDraws(scratch);
    if (gDiagMapN && gDiagMap[(gDiagMapN - 1UL) % kDiagMap].hand != S->ring.handovers)
        LogF("DIAG29:   another copy of the engine has written through the GPU since this copy's last fence (the ring's "
             "handovers %lu then, %lu now): its writes are not in this copy's map", (unsigned long)
             gDiagMap[(gDiagMapN - 1UL) % kDiagMap].hand, (unsigned long)S->ring.handovers);
    DiagWaitSays(now);
    if (LogSafe()) LogFlush(true);              /* on the disk before the ring is read from VRAM */
    if (S->ring.up && S->ring.dwords >= 64UL && S->ring.off && gRvVRAM) {
        m = S->ring.dwords - 1UL;
        w = S->ring.w & m;
        r = s.rbRptr & RB_PTR_MASK & m;
        cnt = s.csqCntl & 0xFFUL;
        p = (r - cnt) & m;
        if (DiagWalkStart(p, w, &start, why, (int)sizeof(why))) {
            LogF("DIAG29:   the ring from %s (ring dword %lu), decoded as the CP reads it; the CP's next dword, estimated: "
                 "%lu (RB_RPTR %lu less CSQ_CNT_PRIMARY %lu, the dwords its queue holds)", why, (unsigned long)start,
                 (unsigned long)p, (unsigned long)r, (unsigned long)cnt);
            DiagWalk(start, p, r, w, cnt);
        } else {
            LogF("DIAG29:   the ring not decoded: no fence of this copy's is still in the ring behind the CP's next dword "
                 "(%lu), and the ring has wrapped since its reset", (unsigned long)p);
        }
        if (LogSafe()) LogFlush(true);          /* on the disk before the stack is walked */
    }
    DiagChain();
}
#endif

static void FlipPutBack(int copy, const char *why);     /* P1c: below */

/* a timeout: logged with RBBM_STATUS decoded, the CP stopped if it runs, the engine reset (never the CP; not at all if
 * the CP did not stop clean) and off for every process */
void RvFail(const char *what)
{
    UInt32 before = 0, after = 0;
    Boolean cpClean;
    char o1[200], o2[200];
    if (!S || S->state != RV_ST_OK) return;
    S->state = RV_ST_OFF;
    S->timeouts++;
    gInfo.timeouts++;
    RvFmt(S->why, sizeof(S->why), "a timeout %s during %s", what, gRvWhere);
#if RV_DIAG29
    DiagStall(what);                            /* DIAG29: before the stop puts RB_RPTR at 0, where the CP stood */
#endif
    cpClean = CpDown("a timeout");
    if (!S->dryRun && cpClean) {
        RvEngineReset(&before, &after);
        DecodeRBBM(before, o1, (int)sizeof(o1));
        DecodeRBBM(after, o2, (int)sizeof(o2));
    } else {
        before = after = S->dryRun ? 0 : RR(R_RBBM_STATUS);
        if (!S->dryRun) DecodeRBBM(before, o1, (int)sizeof(o1)); else o1[0] = 0;
        o2[0] = 0;
    }
    if (cpClean)
        LogF("TIMEOUT (%lu us) %s during %s: RBBM_STATUS 0x%08lX (%s); reset HI VAP RE PP E2 RB GA for 500 ms, never the "
             "CP: 0x%08lX (%s), %s. THE ENGINE IS OFF until restart (every RAVE call now does nothing).",
             (unsigned long)kTimeoutUs, what, gRvWhere, (unsigned long)before, o1, (unsigned long)after, o2,
             ((after >> 26) & 1) || ((after >> 20) & 1) ? "the 3D engine is still wedged" : "the reset worked");
    else {
        LogF("TIMEOUT (%lu us) %s during %s: RBBM_STATUS 0x%08lX (%s). The command processor did NOT stop clean, so it "
             "is never reset (a CP reset can hard-lock the Mac); the 3D engine's blocks are (AlBook run 31's unwedge, "
             "below). THE ENGINE IS OFF until restart (every RAVE call is answered as when it works): RESTART THE MAC "
             "when you can.", (unsigned long)kTimeoutUs, what, gRvWhere, (unsigned long)before, o1);
        Unwedge("after the timeout");
    }
    FlipPutBack(0, "the engine went off");      /* P1c: the screen back (CRTC registers, not the GUI engine's) */
    if (gDiag) DiagShut("a timeout turned the engine off");     /* DIAG28: no frame ends from here; its lines written */
    LogFlush(true);
}

/* the engine off for every process, without a reset (nothing timed out: a check failed); the CP, if it runs, is stopped.
 * Returns whether that was clean. Off until restart; until (2026-12-27): when it comes back sooner, if the stop was
 * clean: a second display's memory (HeadOff, HeadBack) */
static Boolean EngineStop(const char *why, const char *until)
{
    Boolean cpClean;
    if (!S || S->state != RV_ST_OK) return false;
    S->state = RV_ST_OFF;
    RvFmt(S->why, sizeof(S->why), "%s", why);
    cpClean = CpDown("the engine goes off");
    LogF("%s. THE ENGINE IS OFF %s (every RAVE call now does nothing)%s.", why, cpClean && until ? until : "until restart",
         cpClean ? "" : "; the command processor did NOT stop clean, so it is never reset; the 3D engine's blocks are "
                        "(AlBook run 31's unwedge, below): RESTART THE MAC when you can");
    if (!cpClean) Unwedge("the engine goes off");
    FlipPutBack(0, "the engine went off");      /* P1c: the screen back (CRTC registers, not the GUI engine's) */
    if (gDiag) DiagShut("the engine turned itself off");    /* DIAG28: no frame ends from here; its lines written */
    LogFlush(true);
    return cpClean;
}

static void EngineOff(const char *why)
{
    (void)EngineStop(why, NULL);                /* (its answer is in its log line; the CP that did not stop is notClean) */
}

/* not a timeout: something the ring could not carry (rv_hw.c; the host test makes these unreachable) */
void RvFault(const char *what)
{
    char why[120];
    RvFmt(why, (int)sizeof(why), "a fault during %s: %s", gRvWhere, what);
    EngineOff(why);
}

/* ==== the engine off: every call answered as when it works (2026-12-14) ===========================================
 * AlBook run 28 [measured, 2026-12-13, and UT 436's own code, its URaveRenderDevice disassembled]: after a wake a wait timed out inside UT's QASync and the engine went off. UT's next
 * QATextureNew was answered kQAError (the engine refused a texture while off); UT flushed its textures (QASync and a
 * QATextureDelete of each), asked again, was refused again, and raised "Out of RAVE texture memory". Its error path
 * (URaveRenderDevice::ShutdownAfterError) deleted the draw context without forgetting it, and the next frame's
 * EndFlash called setInt through the freed context: MacsBug. UT's renderer ignores every other answer it gets (Lock's
 * QASync, Unlock's QARenderEnd, ATI[2]); a refused QATextureNew is the one that reaches its error path.
 * So once the engine is off, every call answers as it does while the engine works, and draws nothing: a texture or a
 * bitmap is made (its copy in RAM only, as one that found no VRAM), a frame ends, a wait is done, a buffer is cleared.
 * A program's error paths are its least tested code (UT's crashed), and an error it can do nothing about helps no one:
 * the log says what happened, and the TIMEOUT line says to restart. The program keeps running; its screen shows the
 * last frame shown, and it quits as usual. Only a NEW context is refused (EngineCheckDevice and DrawPrivateNew), so a
 * program that starts after the engine went off takes its own way for a Mac without an accelerator: UT finds its
 * engine with QADeviceGetFirstEngine, which lists only the engines whose CheckDevice accepts the screen, and shows an
 * alert. Each process logs the first such answer, and at each context's deletion how many it gave. */
static UInt32 gOffAnswers = 0;                  /* this process: answers its being off would have made errors */
static UInt32 gOffImages = 0;                   /* ... textures and bitmaps made with no VRAM because it was off */
static UInt32 gOffFrames = 0;                   /* ... frames ended while it was off, nothing drawn */

/* a call's answer: kQANoErr when it did what it was asked; when it did not, kQAError while the engine is on (its own
 * failure, answered as always), and kQANoErr when the engine is off (counted; the process's first logged) */
static TQAError OffAnswer(Boolean ok, const char *call)
{
    if (ok) return kQANoErr;
    if (RvEngineOn()) return kQAError;
    if (gOffAnswers++ == 0) {
        LogF("the engine is off (%s): %s answered as if it had worked, as every call is from here on; nothing is drawn, "
             "and the application keeps running, its screen showing the last frame shown: quit it as usual",
             S ? S->why : "no shared block", call);
        LogFlush(true);                         /* (itself deferred below task level) */
    }
    return kQANoErr;
}

/* a context's line at its deletion (ctx: its number): what this process was answered while the engine was off */
static void OffLine(UInt32 ctx)
{
    if (!gOffAnswers && !gOffImages && !gOffFrames) return;
    LogF("ctx %lu: while the engine was off this process was answered as if it worked: %lu answer(s) its being off "
         "would have made errors, %lu texture(s) and bitmap(s) made with no VRAM, %lu frame(s) ended with nothing "
         "drawn", (unsigned long)ctx, (unsigned long)gOffAnswers, (unsigned long)gOffImages,
         (unsigned long)gOffFrames);
}

/* The test of the answers, a dry run's only: "R3xx RAVE Dry Timeout" in Extensions. At the end of the process's
 * second frame the simulated GPU is left as run 28's after the wake: RBBM_STATUS 0x84010140 (FIFO free 64; busy:
 * HIRQ_ON_RBB CP_CMDSTRM GA GUI_ACTIVE) and CP_STAT 0xC0002004 (busy: RSIU CSI CMDSTRM CP_BUSY), for ever. The next
 * call that waits (UT's and R3xx RAVE Test's: QASync) times out through the engine's own path (rv_hw.c WaitRing or
 * RvWaitIdle, RvFail), the CP's stop is not clean as run 28's was not, and the engine goes off; what the application
 * then calls is answered as above. gDryTimeout is set only in a dry run; checked again here. */
#define kDryTimeoutFile "R3xx RAVE Dry Timeout"
static Boolean gDryTimeout = false, gDryHung = false;

static void DryHang(void)
{
    if (!S || !S->dryRun || gDryHung) return;
    gDryHung = true;
    WR(R_RBBM_STATUS, 0x84010140UL);
    WR(R_CP_STAT, 0xC0002004UL);
    LogF("\"" kDryTimeoutFile "\" (a dry run's test): the process's frame 2 has ended, and the simulated GPU now reads "
         "as run 28's after the wake, for ever: RBBM_STATUS 0x84010140 (busy: HIRQ_ON_RBB CP_CMDSTRM GA GUI_ACTIVE), "
         "CP_STAT 0xC0002004 (busy: RSIU CSI CMDSTRM CP_BUSY). The next wait times out through the engine's own path");
}


/* ==== the screen as the swap's destination: QD Accel 1.0b2's SurfDerive/SurfStill ================================= */

typedef struct {
    Ptr    base;
    UInt32 rowBytes;
    int    bpp, cpp, width, height;
    int    ok, tiled, type;
    UInt32 gpu, po;
    int    crtc;                                /* the CRTC that shows it: 1, 2 (RvSurfWhy), or 0: neither */
    int    sn;
    UInt32 slo, shi, sinfo, crtcTile, scan, mcfb;
    const char *why;
} RvSurf;

static RvSurf gSurf;
static UInt32 gSurfLogged = 0;

/* HOSTTEST-BEGIN headread */
/* CRTC2 as it reads now ("a second display's memory", below): one register while it is off */
static UInt32 HeadMost(void)
{
    return S->vramSize <= 0x02000000UL ? RV_HOLD_MOST32 : RV_HOLD_MOST;
}

static void HeadRead(RvHead *h)
{
    UInt32 gen = RR(R_CRTC2_GEN_CNTL);
    memset(h, 0, sizeof(*h));
    if (gen & CRTC2_EN)
        RvHeadOf(h, gen, RR(R_CRTC2_DISPLAY_BASE_ADDR), RR(R_CRTC2_OFFSET), RR(R_CRTC2_PITCH), RR(R_CRTC2_V_TOTAL_DISP),
                 S->fbBase, HeadMost());
}
/* HOSTTEST-END headread */

static void SurfDerive(PixMapPtr pm)
{
    UInt32 rb = (UInt32)(pm->rowBytes & 0x3FFF), base = (UInt32)pm->baseAddr, off, info = 0, lo = 0, hi = 0, scan, mcfb;
    int i, n = -1, tile = 0, swap = 0, crtc = 1;
    const char *why = NULL;
    RvSurfIn in;

    memset(&gSurf, 0, sizeof(gSurf));
    gSurf.base = pm->baseAddr;
    gSurf.rowBytes = rb;
    gSurf.bpp = pm->pixelSize;
    gSurf.cpp = pm->pixelSize / 8;
    gSurf.width = pm->bounds.right - pm->bounds.left;
    gSurf.height = pm->bounds.bottom - pm->bounds.top;
    off = base - S->vram;
    scan = RR(R_DISPLAY_BASE_ADDR) + (RR(R_CRTC_OFFSET) & 0x07FFFFFFUL) - S->fbBase;  /* the AlBook port: a VRAM offset */
    mcfb = RR(R_MC_FB_LOCATION);
    for (i = 0; i < 8 && n < 0; i++) {
        UInt32 l = RR(R_SURFACE0_LOWER + 16 * i), h = RR(R_SURFACE0_LOWER + 4 + 16 * i), f = RR(R_SURFACE0_LOWER + 8 + 16 * i);
        if ((f != 0 || h > 0x1F) && l == off) { n = i; lo = l; hi = h; info = f; }
    }
    tile = (int)((info >> 16) & 0xF);
    memset(&in, 0, sizeof(in));
    in.aper = RR(R_CONFIG_APER_SIZE);
    swap = (int)RvSurfSwap(info, off, in.aper);
    if (S->dryRun) {
        /* a dry run (QEMU) has no screen on the card: the screen is taken to be at VRAM 0 of the simulated VRAM, an
         * untiled surface (SURFACE0 as the simulated registers read) with the pixmap's rowBytes, so Swap's whole path
         * runs on OS 9: the copy's set-up and rectangles, and F8's queue and tail (review 2: before this a dry run
         * never queued a swap). Nothing copies (the simulated GPU executes nothing), and the 2D engine's pitch/offsets
         * are not read back (SwapGate and F8's gate skip them in a dry run). Depth and pitch are judged as on the card */
        off = 0;
        n = 0;
        lo = RR(R_SURFACE0_LOWER);
        hi = RR(R_SURFACE0_LOWER + 4);
        info = RR(R_SURFACE0_LOWER + 8);
        tile = 0;
        if (gSurf.bpp != 16 && gSurf.bpp != 32) why = "not 16 or 32 bpp";
        else if (rb % 64 != 0 || rb / 64 > 255 || rb > kRowMax) why = "rowBytes is not a usable pitch";
    }
    else {
        /* on the card: rv_pure.c RvSurfWhy, whose answers the host test checks. P1c: while a context flips this screen,
         * CRTC1 may show its back buffer. 2026-12-27: CRTC2's picture too (the menu bar on a second display) */
        in.base = base;
        in.rowBytes = rb;
        in.bpp = gSurf.bpp;
        in.height = gSurf.height;
        in.vram = S->vram;
        in.vramSize = S->vramSize;
        in.off = off;
        in.scan = scan;
        in.crtcTile = RR(R_CRTC_OFFSET_CNTL) & CRTC_MACRO_TILE_EN ? 1 : 0;
        in.flipped = S->flip.on && S->flip.front == off && scan == S->flip.back;
        HeadRead(&in.head);
        in.crtc2Tile = in.head.on && (RR(R_CRTC2_OFFSET_CNTL) & CRTC_MACRO_TILE_EN) ? 1 : 0;
        in.sn = n;
        in.slo = lo;
        in.shi = hi;
        in.sinfo = info;
        in.mcfb = mcfb;
        in.fbBase = S->fbBase;
        why = RvSurfWhy(&in, &crtc);
    }
    gSurf.crtc = crtc;
    if (crtc == 2) scan = in.head.at;           /* what SurfStill looks at, and the log says, is the screen's own CRTC's */
    gSurf.tiled = tile == 1;
    gSurf.type = gSurf.bpp == 32 ? 6 : 3;
    gSurf.gpu = off;                            /* (a VRAM offset, as every address the engine keeps: the GPU's is it plus
                                                 * S->fbBase, which RvPitchOffset adds) */
    gSurf.po = RvPitchOffset(off, rb) | (gSurf.tiled ? R2D_DST_TILE_MACRO : 0);
    gSurf.sn = n;
    gSurf.slo = lo;
    gSurf.shi = hi;
    gSurf.sinfo = info;
    gSurf.crtcTile = (RR(crtc == 2 ? R_CRTC2_OFFSET_CNTL : R_CRTC_OFFSET_CNTL) >> 15) & 1;
    gSurf.scan = scan;
    gSurf.mcfb = mcfb;
    gSurf.ok = why == NULL;
    gSurf.why = why;
    if (gSurfLogged < 16) {
        gSurfLogged++;
        LogF("screen %dx%d at %d bpp, rowBytes %lu, VRAM 0x%08lX; SURFACE%d 0x%08lX-0x%08lX info 0x%08lX (tile %d, swap %d), "
             "scanout 0x%08lX%s: %s%s; pitch/offset 0x%08lX, datatype %d", gSurf.width, gSurf.height, gSurf.bpp,
             (unsigned long)rb, (unsigned long)off, n, (unsigned long)lo, (unsigned long)hi, (unsigned long)info, tile,
             swap, (unsigned long)scan, crtc == 2 ? " (CRTC2's)" : "", !gSurf.ok ? "NO SWAP: " : S->dryRun ?
             "the swap's destination (DRY RUN: taken to be at VRAM 0; nothing is copied)" : "the swap's destination",
             why ? why : "",
             (unsigned long)gSurf.po, gSurf.type);
    }
}

static Boolean SurfStill(void)
{
    UInt32 s = 16UL * (UInt32)gSurf.sn, scan = RR(R_DISPLAY_BASE_ADDR) + (RR(R_CRTC_OFFSET) & 0x07FFFFFFUL) - S->fbBase;
    /* P1c: while a context flips this screen, CRTC1 shows the screen or that context's back buffer by turns */
    Boolean flipped = S->flip.on && S->flip.front == gSurf.gpu && (scan == S->flip.front || scan == S->flip.back);
    Boolean second = gSurf.crtc == 2;           /* 2026-12-27: a main screen on the second display: CRTC2's registers */
    if (second) {
        if (!(RR(R_CRTC2_GEN_CNTL) & CRTC2_EN)) return false;
        scan = RR(R_CRTC2_DISPLAY_BASE_ADDR) + (RR(R_CRTC2_OFFSET) & 0x07FFFFFFUL) - S->fbBase;
    }
    return RR(R_SURFACE0_LOWER + s) == gSurf.slo && RR(R_SURFACE0_LOWER + 4 + s) == gSurf.shi &&
           RR(R_SURFACE0_LOWER + 8 + s) == gSurf.sinfo &&
           ((RR(second ? R_CRTC2_OFFSET_CNTL : R_CRTC_OFFSET_CNTL) >> 15) & 1) == gSurf.crtcTile &&
           (scan == gSurf.scan || (flipped && !second)) && RR(R_MC_FB_LOCATION) == gSurf.mcfb;
}

static Boolean EnsureSurface(PixMapPtr pm)
{
    if (pm->baseAddr != gSurf.base || (UInt32)(pm->rowBytes & 0x3FFF) != gSurf.rowBytes || pm->pixelSize != gSurf.bpp ||
        pm->bounds.right - pm->bounds.left != gSurf.width || pm->bounds.bottom - pm->bounds.top != gSurf.height ||
        (gSurf.ok && !SurfStill()))
        SurfDerive(pm);
    return gSurf.ok;
}


/* ==== textures, bitmaps and colour tables ========================================================================== */

typedef struct RvClut {
    UInt32 magic;
    UInt32 n;
    Boolean transparent;
    UInt32 argb[256];
} RvClut;

typedef struct RvTex {
    UInt32  magic;
    struct RvTex *next, *prev;
    UInt32  id;
    UInt32  w, h, pixelType, flags;
    int     rect, gf, levels;
    UInt32  bpp, pitch, size;
    UInt32  levelOff[RV_MAX_LEVELS];
    UInt8  *ram;
    Handle  ramH;                       /* the RAM copy's handle when it came from temporary memory */
    UInt8  *idx;                        /* CL4/CL8/ACL16: the source levels, kept for a later colour table */
    UInt32  idxRowBytes[RV_MAX_LEVELS], idxOff[RV_MAX_LEVELS];
    RvClut *clut;
    UInt32  vram;                       /* VRAM offset, 0 = not resident */
    UInt32  gen;                        /* bumped when its VRAM bytes change (a rebind writes TX_INVALTAGS) */
    RvRes   res;                        /* lastUse (S->frames when a draw last used it), useIdle (gRvIdleCount when a
                                         * draw that may read it was last sent: Drew, TexQuiet), and its place among the
                                         * resident ones (rv.h; res.size 0: in no list) */
    UInt32  alphaLevels;               /* F6: bit i set while level i's texels may have an alpha under 1 (TexConvert:
                                         * the pixel type and the colour table THAT conversion used; a table deleted
                                         * later leaves its transparent texels in the texture). 0: opaque throughout */
    UInt32  held;                       /* P1f: held triangles' records and snapshots that name it (any context): its
                                         * deletion draws their lists first, as R200_3D's (func_70EF0) */
} RvTex;

static RvTex  *gTexList = NULL;
static UInt32  gTexIds = 0, gTexAlive = 0, gTexLogged = 0, gEvictLogged = 0;
/* run 31: this process's resident textures and bitmaps (count and VRAM, pages rounded up) and the most at once */
static UInt32  gTexRes = 0, gTexResPeak = 0, gTexVram = 0, gTexVramPeak = 0;

/* run 31, the prefs' "arena": 1 (the default, "arena 96") lets this process's textures and bitmaps use the arena's
 * upper region once it is proven, placed from the top; 0 ("arena 32") keeps them in the low region, placed first fit
 * from the bottom as every build through run 30 placed them (the control: the same placement as run 30's) */
static UInt32  gPrefArena = 1;

/* the pages this process's textures and bitmaps may use */
static UInt32 ArenaCap(void)
{
    return gPrefArena && S->upperState == 1 ? S->alloc.limitPages : S->alloc.lowPages;
}

/* 2026-12-22, the prefs' "evict": 1 (the default) makes room for a texture as rv.h's RvRes says (TexMakeRoom); 0 as every
 * build through AlBook run 55 did (TexMakeRoomOld: the control). The resident textures are kept by address from the first
 * one that finds no room (gResOn, in TexMakeRoom): a process whose textures all fit pays nothing */
static UInt32    gPrefEvict = 1;
static RvResList gRes[2];                       /* 0: the arena's, 1: the extra room's */
static Boolean   gResOn = false;
static UInt32    gSweepAt = 0;                  /* TickCount when TexMakeRoom last looked for dead processes' VRAM */

/* 2026-12-22, the prefs' "texroom": 1 (the default) lets this process's textures go to the extra room (rv.h RvExtra) when
 * the arena has none for one; 0 leaves it alone, as every build before. In a dry run, once each, 2 changes a word of its
 * pattern and 3 one of a texture there, which its check must find, and 4 does to it and to the chip what a short sleep
 * does, which it must outlive (ExtLook, ExtTexLook) */
static UInt32    gPrefTexRoom = 1;
static UInt32    gExtPlanted = 0;

/* may a texture go there now? */
static Boolean ExtOn(void)
{
    return gPrefTexRoom && S->ext && S->ext->state == 1;
}

/* the allocator that handed out this VRAM offset */
static RvAlloc *AllocOf(UInt32 off)
{
    RvExtra *x = S->ext;
    return x && off >= x->a.arenaOff && off - x->a.arenaOff < x->a.arenaSize ? &x->a : &S->alloc;
}

static void TexVramCount(const RvTex *t, int on)
{
    UInt32 b = (t->size + RV_PAGE - 1) / RV_PAGE * RV_PAGE;
    if (on) {
        gTexRes++;
        gTexVram += b;
        if (gTexRes > gTexResPeak) gTexResPeak = gTexRes;
        if (gTexVram > gTexVramPeak) gTexVramPeak = gTexVram;
    } else {
        gTexRes--;
        gTexVram -= b;
    }
}

static Boolean TexValid(const void *p, UInt32 magic)
{
    return p != NULL && ((const RvTex *)p)->magic == magic;
}

/* run 5 (AlBook 3D): the engine's own blocks of RamGet and DeferBlock, so that a heap block the watch finds (rv_gl.c,
 * gWt) can be told the engine's or not. AlBook runs 2 and 4 crashed in the Process Manager's clean-up of GL Test's
 * temporary memory (2026-12-09). Each entry: the block's data address (a
 * temporary handle's, locked; its header is the 0x10 bytes before), its size, its handle (0: NewPtr's, in the
 * application heap). The first 24 taken and the first 24 freed are logged as they come; EbList names those held. Only
 * with the full log ("log 1"), as the watch it serves: the short log keeps no table */
#define kEbMax 128
static struct { UInt32 p, h, size; } gEb[kEbMax];
static UInt32 gEbLive = 0, gEbLost = 0, gEbTook = 0, gEbSaidT = 0, gEbSaidF = 0;

static void EbTake(const void *p, Handle h, UInt32 size, const char *who)
{
    UInt32 i;
    if (!p || !LOUD) return;
    gEbTook++;
    for (i = 0; i < kEbMax && gEb[i].p; i++) {}
    if (i < kEbMax) {
        gEb[i].p = (UInt32)p;
        gEb[i].h = (UInt32)h;
        gEb[i].size = size;
        gEbLive++;
    } else gEbLost++;
    if (gEbSaidT < 24) {
        gEbSaidT++;
        LogF("run 5: %s took %lu bytes at 0x%08lX (%s 0x%08lX)", who, (unsigned long)size, (unsigned long)p,
             h ? "temporary memory: handle" : "NewPtr, the application heap:", (unsigned long)h);
    }
}

static void EbFree(const void *p)
{
    UInt32 i;
    if (!p || !gEbLive) return;
    for (i = 0; i < kEbMax; i++)
        if (gEb[i].p == (UInt32)p) {
            if (gEbSaidF < 24) {
                gEbSaidF++;
                LogF("run 5: the engine freed its %lu bytes at 0x%08lX", (unsigned long)gEb[i].size, (unsigned long)p);
            }
            gEb[i].p = 0;
            gEbLive--;
            return;
        }
}

/* 1 + the table's index of the engine's block whose data starts at data, or 0 */
static long EbOwned(UInt32 data)
{
    UInt32 i;
    for (i = 0; i < kEbMax; i++)
        if (gEb[i].p && gEb[i].p == data) return (long)i + 1;
    return 0;
}

static void EbList(const char *at)
{
    UInt32 i, n = 0;
    LogF("run 5: %s: the engine holds %lu block(s) of its own (%lu taken in all, %lu past its table)", at,
         (unsigned long)gEbLive, (unsigned long)gEbTook, (unsigned long)gEbLost);
    for (i = 0; i < kEbMax; i++)
        if (gEb[i].p && n++ < 48)
            LogF("run 5:   0x%08lX (its header 0x%08lX), %lu bytes, %s", (unsigned long)gEb[i].p,
                 (unsigned long)(gEb[i].p - 0x10UL), (unsigned long)gEb[i].size,
                 gEb[i].h ? "temporary memory" : "the application heap");
}

/* RAM for a copy: temporary memory first, else the application heap while 2 MB stay free; never the system heap
 * (NV34 wolf-1: a growing system heap stalls OS 9) */
static UInt8 *RamGet(UInt32 bytes, Handle *h)
{
    OSErr e = noErr;
    Ptr p;
    *h = TempNewHandle((Size)bytes, &e);
    if (*h && e == noErr) {
        HLock(*h);
        EbTake(**h, *h, bytes, "RamGet");      /* run 5 */
        return (UInt8 *)**h;
    }
    *h = NULL;
    if (FreeMem() > (long)bytes + 2 * 1024 * 1024) {
        p = NewPtr((Size)bytes);
        if (p) {
            EbTake(p, NULL, bytes, "RamGet");   /* run 5 */
            return (UInt8 *)p;
        }
    }
    return NULL;
}

static void RamFree(UInt8 *p, Handle h)
{
    EbFree(h ? (const void *)*h : (const void *)p);    /* run 5: a locked handle's data is where it was taken */
    if (h) DisposeHandle(h);
    else if (p) DisposePtr((Ptr)p);
}

/* one level of the source into the RAM copy */
static void TexConvert(RvTex *t, int lvl, const UInt8 *src, long rowBytes)
{
    UInt32 lw = t->w >> lvl, lh = t->h >> lvl;
    /* P1g (R6; the review of P1g's revision, finding 2): R200_3D's BitmapBindColorTable is TextureBindColorTable without
     * its transparent-index step (code+0x71478..0x7148C), so a bitmap's colour table is never transparent there: its
     * transparent index draws opaque, in the table's colour. RV_F_NOCLKILL: transparent, as before P1g */
    int tr = t->clut ? t->clut->transparent : 0;
    if (t->rect && !(gInfo.features & RV_F_NOCLKILL)) tr = 0;
    if (lw == 0) lw = 1;
    if (lh == 0) lh = 1;
    if (lvl >= 0 && lvl < 32) {                 /* what this level's texels can now hold of alpha (F6) */
        if (RvTexOpaque((int)t->pixelType, tr)) t->alphaLevels &= ~(1UL << lvl);
        else t->alphaLevels |= 1UL << lvl;
    }
    RvTexConvertLevel((int)t->pixelType, src, rowBytes, lw, lh, RvTexFlip(t->rect, t->flags),
                      t->clut ? t->clut->argb : NULL, tr, t->gf,
                      t->ram + t->levelOff[lvl], lvl == 0 ? t->pitch : RvAlign(lw * t->bpp, 32));
}

static void FlushBatch(void);
static UInt32 gUploadTB = 0;

/* AMD (R5xx guide 10.2.3): a draw is closed only by a later write to SC or a block after it; until then SC and RS
 * never go idle and RBBM_STATUS shows GA busy for ever. Hardware run 1: S13's ATI[2] (UT's per-frame texture replace)
 * waited on the textured quad it had just drawn, 250 ms, and the engine went off. So EVERY wait for idle that can follow
 * a draw goes through here: the batch drawn, the draws closed by X's closing sequence (Finish3D), then the wait. The
 * host test's audit (hosttest/audit_close.py) fails the build's tests on a wait that is not. */
static Boolean FlightLost(void);
static void    FlightQueue(int gate, UInt32 so, UInt32 sp, UInt32 dof, UInt32 dp);
static Boolean FlightTail(void);
static UInt32  Rd2DOff(UInt32 reg);            /* the AlBook port (beside RingGPU, in hosttest's "cp" region) */
static void    QdGuardCheck(void);

/* F8: a queued swap may be pending here (RenderEnd left it running): first, is the CP still running the ring? After
 * a sleep it is not, and the wait would end in a timeout that turns the engine off (FlightLost abandons it instead) */
static Boolean WaitIdle3D(void)
{
    if (S && S->ring.flight) (void)FlightLost();
    FlushBatch();
    return RvSeqFinish3D() && RvWaitIdle();
}

/* rv_hw.c's open-draw episodes (RvWaitIdle): the signature (FIFO empty, only GA busy) held 1 ms or more. All are
 * counted (the per-second line); this copy's first 12 are logged with the status decoded and how each ended, which is
 * the question hardware run 2 left: in UT, waits right after big draws met the signature, and all ended in idle. */
static UInt32 gOpenLogged = 0;

void RvNoteOpenDraw(UInt32 sigSt, UInt32 intoUs, UInt32 heldUs, int how, UInt32 endSt, UInt32 afterUs)
{
    char o1[200], o2[200];
    if (!LOUD || gOpenLogged >= 12) return;
    gOpenLogged++;
    gDiagHold++;                                /* DIAG28: called inside RvWaitIdle's timed loop: no write here */
    DecodeRBBM(sigSt, o1, (int)sizeof(o1));
    DecodeRBBM(endSt, o2, (int)sizeof(o2));
    /* LogF's line is 720 bytes: two decoded statuses fit with this wording even with every busy bit set */
    if (how == 1)
        LogF("OPEN-DRAW SIGNATURE %lu during %s: 0x%08lX (%s) from %lu us into the wait, held %lu us: X's SC write sent; "
             "next 0x%08lX (%s); idle %lu us after it (a few us: it WAS open; longer: still drawing)",
             (unsigned long)gOpenLogged, gRvWhere, (unsigned long)sigSt, o1, (unsigned long)intoUs, (unsigned long)heldUs,
             (unsigned long)endSt, o2, (unsigned long)afterUs);
    else
        LogF("OPEN-DRAW SIGNATURE %lu during %s: 0x%08lX (%s) from %lu us into the wait, held %lu us, then 0x%08lX (%s) "
             "with nothing sent: %s", (unsigned long)gOpenLogged, gRvWhere, (unsigned long)sigSt, o1,
             (unsigned long)intoUs, (unsigned long)heldUs, (unsigned long)endSt, o2,
             how == 0 ? "idle by itself (a long draw, not an open one)" : "other blocks busy again (still drawing)");
    gDiagHold--;
}
/* texture calls have no draw context: their time is the engine's, charged as upload to the context of the last
 * draw-context call (TexCharge, defined with the contexts), so it never shows up as the application's */
static UInt32 LastDrawTB(void);
static int    TexCompress(unsigned long flags);         /* P1g (R5): with the contexts, it reads the device's owner */
static void   TexCharge(UInt32 tb0, UInt32 draw0);
static void   CountTex(UInt32 uploads, UInt32 bytes, UInt32 evictions);
static void   CountTexWait(int waited, UInt32 tb);
static void   CountRoom(UInt32 out, UInt32 outBytes, int waited, int white, UInt32 tb);
static int    SweepDead(void);
static Boolean HeadForImage(void);              /* "a second display's memory", with the contexts */
static Boolean Ready(void);                     /* the engine may be used: before the command processor's part */

/* Before a resident texture's VRAM is rewritten (ATI[2], a colour table) or freed: the batch drawn first, so a pending
 * draw of it counts, then a wait for idle ONLY if a draw that may read it was sent since this copy last saw the engine
 * idle (t->res.useIdle == gRvIdleCount; Drew stamps it as each draw goes). Every swap waits for idle, so a texture not yet
 * drawn this frame never waits. Hardware run 2: UT replaces its water and fire textures before it draws them, and the
 * wait this replaces (always, after the whole frame so far) was inside "upload", 7 ms a frame on average and up to 22
 * (how much of that was waiting is inferred: VRAM takes 290+ MB/s and UT sent ~75 KB a frame; the per-second line now
 * splits it). The count is this copy's own: another process's waits never advance it (review 1's objection to lastUse
 * does not apply).
 * Returns false only if the wait failed (the engine is then off). */
static Boolean TexQuiet(RvTex *t)
{
    UInt32 tb0;
    Boolean ok;
    FlushBatch();
    if (t->res.useIdle != gRvIdleCount) {
        CountTexWait(0, 0);
        return true;
    }
    tb0 = RvTB();
    ok = WaitIdle3D();
    CountTexWait(1, RvTB() - tb0);
    return ok;
}

/* run 31: VRAM for a texture or bitmap within this process's cap: from the top when the cap reaches above the low
 * region (the upper region fills first, and the low region keeps its room for the buffers), else first fit from the
 * bottom, as every build through run 30 placed it. 2026-12-22: and when that has no room, the extra room */
static UInt32 TexAlloc(const RvTex *t)
{
    UInt32 cap = ArenaCap(), kind = t->rect ? RV_AK_BMP : RV_AK_TEX, off;
    off = RvAllocGetIn(&S->alloc, t->size, 256, gPSN.highLongOfPSN, gPSN.lowLongOfPSN, kind, t->id, cap,
                       cap > S->alloc.lowPages);
    if (!off && ExtOn()) {
        RvExtra *x = S->ext;
        off = RvAllocGetIn(&x->a, t->size, 256, gPSN.highLongOfPSN, gPSN.lowLongOfPSN, kind, t->id, x->a.limitPages, 0);
        if (off) {
            x->allocs++;
            RvExtTaken(x, off, t->size);
        }
    }
    return off;
}

/* t's place among the resident textures (gRes), once those are kept */
static void ResAdd(RvTex *t)
{
    if (!gResOn) return;
    t->res.off = t->vram;
    t->res.size = t->size;
    RvResAdd(&gRes[AllocOf(t->vram) != &S->alloc], &t->res);
}

static void ResDrop(RvTex *t)
{
    if (t->res.size) RvResDrop(&gRes[AllocOf(t->res.off) != &S->alloc], &t->res);
}

/* HOSTTEST-BEGIN vramfrees */
/* May the VRAM of a texture or a context be given back as it is deleted? While the engine works (the caller has waited
 * for what reads it). And after a stop for a second display, whose CP stopped clean: nothing reads it any more, and 3D
 * comes back once no running program has any of the engine's memory (HeadBack), so a program that deletes all it has and
 * makes it anew without quitting, as a RAVE game may when its resolution is changed, goes on in 3D. (An OpenGL program
 * keeps its vertex buffers until it quits.) After any other stop the GPU may hang in that memory: taken until restart */
static Boolean VramFrees(void)
{
    return RvEngineOn() || (S && S->headOff);
}
/* HOSTTEST-END vramfrees */

/* t's VRAM given back. Nothing may be reading it any more: the caller has seen to that (TexQuiet, or its useIdle) */
static void TexVramFree(RvTex *t)
{
    ResDrop(t);
    (void)RvAllocFree(AllocOf(t->vram), t->vram);
    t->vram = 0;
    TexVramCount(t, 0);
}

/* a texture that is about to leave the extra room for good: does its VRAM still hold what this engine put there (64
 * words of it at most, against its RAM copy)? Only this engine writes a texture's VRAM (TexUpload, BindClut,
 * AtiTexUpdate: the RAM copy first, then the same bytes). ExtLook judges what was found */
static void ExtTexLook(const RvTex *t)
{
    RvExtra *x = S->ext;
    UInt32 n = t->size >> 2, step = n > 64 ? n / 64 : 1, i, v, want;
    if (!x || !t->vram || AllocOf(t->vram) != &x->a) return;
    if (!S->dryRun) RvHdpInvalidate();
    else if (gPrefTexRoom == 3 && !gExtPlanted) {
        gExtPlanted = 1;
        *(volatile UInt32 *)(gRvVRAM + t->vram) ^= 0x00010000UL;
        LogF("DRY RUN: \"texroom 3\": a word of texture %lu in the extra room changed (VRAM 0x%08lX)", (unsigned long)t->id,
             (unsigned long)t->vram);
    }
    for (i = 0; i < n; i += step) {
        v = *(volatile UInt32 *)(gRvVRAM + t->vram + 4 * i);
        want = ((const UInt32 *)t->ram)[i];
        x->texWords++;
        if (v == want) continue;
        if (!x->texBad++) {
            x->texBadOff = t->vram + 4 * i;
            x->texBadGot = v;
            x->texBadWant = want;
        }
    }
}

/* t's RAM copy into the VRAM it was just given */
static void TexUpload(RvTex *t)
{
    UInt32 tb0 = RvTB();
    TexVramCount(t, 1);
    ResAdd(t);
    RvCopyToVram(t->vram, t->ram, t->size);
    RvHostFence();
    gUploadTB += RvTB() - tb0;
    t->gen++;
    CountTex(1, t->size, 0);
}

/* t into VRAM that is free now. Returns whether it is resident */
static Boolean TexPlace(RvTex *t)
{
    if (t->vram) return true;
    if (!RvEngineOn() || !t->ram) return false;
    t->vram = TexAlloc(t);
    if (!t->vram) return false;
    TexUpload(t);
    return true;
}

static void SayRoom(const RvTex *t, UInt32 n, UInt32 bytes, int waited)
{
    if (gEvictLogged >= 8) return;
    gEvictLogged++;
    LogF("VRAM full for texture %lu (%lux%lu, %lu KB): %lu evicted (%lu KB)%s, %s; arena free %lu KB (this process's "
         "textures: %lu resident, %lu KB)", (unsigned long)t->id, (unsigned long)t->w, (unsigned long)t->h,
         (unsigned long)(t->size >> 10), (unsigned long)n, (unsigned long)(bytes >> 10),
         waited ? " after a wait for the GPU" : ", no wait", t->vram ? "now resident" :
         "STILL NOT RESIDENT (drawn untextured)", (unsigned long)(RvAllocFreeBelow(&S->alloc, ArenaCap()) >> 10),
         (unsigned long)gTexRes, (unsigned long)(gTexVram >> 10));
}

/* "evict 0", every build through AlBook run 55: after the engine is idle, the least recently used of this process's
 * textures not used in this frame go, one by one, until t happens to fit. Returns whether t has its VRAM */
static Boolean TexMakeRoomOld(RvTex *t)
{
    RvTex *v, *lru;
    UInt32 n = 0, bytes = 0, tb0 = RvTB();
    if (SweepDead()) {                          /* processes that quit without freeing theirs go first */
        t->vram = TexAlloc(t);
        if (t->vram) return true;
    }
    if (!WaitIdle3D()) return false;
    while (!t->vram) {
        lru = NULL;
        for (v = gTexList; v; v = v->next)
            if (v != t && v->vram && v->res.lastUse != S->frames && (!lru || v->res.lastUse < lru->res.lastUse)) lru = v;
        if (!lru) break;
        TexVramFree(lru);
        n++;
        bytes += lru->size;
        CountTex(0, 0, 1);
        t->vram = TexAlloc(t);
    }
    CountRoom(n, bytes, 1, !t->vram, RvTB() - tb0);
    SayRoom(t, n, bytes, 1);
    return t->vram != 0;
}

/* 2026-12-22 ("evict 1"): the cheapest run of neighbours among this process's textures goes (rv.h RvRes, rv_pure.c
 * RvRoomFind), so that t fits for sure; never keep, the draw's other texture. The GPU is waited for only when a draw
 * that is still queued may read one of them, TexQuiet's rule: what else they were drawn with is done, so nothing reads
 * their memory any more, and t's own binding writes TX_INVALTAGS (t->gen, TexUpload). t goes without only when no run is
 * large enough: when something other than this process's textures holds the arena. Returns whether t has its VRAM */
static Boolean TexMakeRoom(RvTex *t, const RvTex *keep)
{
    RvRoom room, ext;
    RvRes *r, *next;
    const RvRes *stay = keep ? &keep->res : NULL;
    UInt32 tb0 = RvTB(), bytes = 0, now = TickCount();
    int n = 0, i;
    if (!gSweepAt || now - gSweepAt >= 60) {    /* processes that quit without freeing theirs go first (a walk over every
                                                 * allocation: at most once a second) */
        gSweepAt = now ? now : 1;
        if (SweepDead()) {
            t->vram = TexAlloc(t);
            if (t->vram) return true;
        }
    }
    FlushBatch();                               /* the pending triangles' textures count as being read (Drew) */
    if (!RvEngineOn()) return false;
    if (!gResOn) {                              /* this process's first: the resident textures, from now on by address */
        RvTex *v;
        gResOn = true;
        for (v = gTexList; v; v = v->next) if (v->vram) ResAdd(v);
    }
    n = RvRoomFind(&S->alloc, &gRes[0], t->size, ArenaCap(), S->frames, gRvIdleCount, stay, &room);
    if (ExtOn() && RvRoomFind(&S->ext->a, &gRes[1], t->size, S->ext->a.limitPages, S->frames, gRvIdleCount, stay, &ext) &&
        (!n || ext.cost < room.cost)) {
        room = ext;
        n = ext.n;
    }
    if (n) {
        if (room.busy && !WaitIdle3D()) return false;       /* (the engine is off now) */
        for (r = room.first, i = 0; i < n && r; i++, r = next) {
            RvTex *v = (RvTex *)((char *)r - offsetof(RvTex, res));
            next = r->next;
            bytes += v->size;
            TexVramFree(v);
            CountTex(0, 0, 1);
        }
        t->vram = TexAlloc(t);
    }
    CountRoom((UInt32)n, bytes, n && room.busy, !t->vram, RvTB() - tb0);
    SayRoom(t, (UInt32)n, bytes, n && room.busy);
    return t->vram != 0;
}

/* a texture about to be drawn: into VRAM, making room when there is none (keep: the draw's other texture, which must
 * stay). Returns whether it is resident */
static Boolean TexResident(RvTex *t, const RvTex *keep)
{
    if (TexPlace(t)) return true;
    if (!RvEngineOn() || !t->ram) return false;
    if (gPrefEvict ? !TexMakeRoom(t, keep) : !TexMakeRoomOld(t)) return false;
    TexUpload(t);
    return true;
}

#define kImgSaid 32UL                           /* NewImage's refusals logged, a process: a game may ask again each frame */
static UInt32 gImgSaid = 0;

static TQAError NewImage(unsigned long flags, long pixelType, const TQAImage *images, int rect, RvTex **out)
{
    RvTex *t;
    UInt32 bpp = 0, i, idxBytes = 0, tb0 = RvTB(), draw0 = LastDrawTB();
    int gf, wantLevels = 1, cl;

    *out = NULL;
    /* the engine off: made all the same, its copy in RAM only (TexResident gives no VRAM while off), as a texture that
     * found no VRAM is: refused, UT raised an error whose path crashed it (run 28; "the engine off", above) */
    if (!S) return kQAError;                    /* (never: the engine registers only with its shared block) */
    if (!images || images[0].width <= 0 || images[0].height <= 0 || !images[0].pixmap) return kQAParamErr;
    /* P2b: ATI's own types 1005 and 1006 (its OpenGL renderer's) are converted as any other (RvTexelARGB). P1f: CL4 and
     * CL8 as ARGB1555; P1g (R5): ARGB32 as ARGB4444 and RGB32 as ARGB1555 by R200_3D's default (TexCompress) */
    gf = RvTexGpuFormatAti((int)pixelType, !(gInfo.features & RV_F_NOCL16), TexCompress(flags), &bpp);
    if (gf < 0) {
        if (gImgSaid++ < kImgSaid)
            LogF("%s of pixel type %ld refused: not supported", rect ? "bitmap" : "texture", pixelType);
        return kQANotSupported;
    }
    if ((UInt32)images[0].width > RV_MAX_DIM || (UInt32)images[0].height > RV_MAX_DIM ||
        (!rect && (!RvIsPow2((UInt32)images[0].width) || !RvIsPow2((UInt32)images[0].height)))) {
        if (gImgSaid++ < kImgSaid)
            LogF("%s %ldx%ld refused: %s", rect ? "bitmap" : "texture", images[0].width, images[0].height,
                 rect ? "over 2048" : "not a power of two up to 2048");
        return kQANotSupported;
    }
    t = (RvTex *)NewPtrClear(sizeof(RvTex));
    if (!t) return kQAOutOfMemory;
    t->magic = RV_TEX_MAGIC;
    t->res.useIdle = gRvIdleCount - 1;          /* never drawn: no draw can read it (TexQuiet) */
    t->id = ++gTexIds;
    t->w = (UInt32)images[0].width;
    t->h = (UInt32)images[0].height;
    t->pixelType = (UInt32)pixelType;
    t->flags = flags;
    t->rect = rect;
    t->gf = gf;
    t->bpp = bpp;
    if (!rect && (flags & RV_TEXF_MIPMAP) && (gInfo.features & RV_F_MIPMAP)) {
        int n = (int)(RvLog2(t->w > t->h ? t->w : t->h) + 1);
        /* every level the chain needs must be there, at its size: a short chain would be read past its buffers */
        for (wantLevels = 1; wantLevels < n; wantLevels++) {
            const TQAImage *im = &images[wantLevels];
            UInt32 lw = t->w >> wantLevels, lh = t->h >> wantLevels;
            if (!lw) lw = 1;
            if (!lh) lh = 1;
            if (!im->pixmap || (UInt32)im->width != lw || (UInt32)im->height != lh || im->rowBytes <= 0) break;
        }
        if (wantLevels < n) {
            if (ONCE(10, 0))
                LogF("texture %lux%lu: mipmap level %d missing or not %lux%lu: drawn without mipmaps",
                     (unsigned long)t->w, (unsigned long)t->h, wantLevels, (unsigned long)((t->w >> wantLevels) ? t->w >> wantLevels : 1),
                     (unsigned long)((t->h >> wantLevels) ? t->h >> wantLevels : 1));
            wantLevels = 1;
        }
    }
    t->levels = RvTexLayout(t->w, t->h, bpp, wantLevels, t->levelOff, &t->pitch, &t->size);
    t->ram = RamGet(t->size, &t->ramH);
    if (!t->ram) {
        if (gImgSaid++ < kImgSaid)
            LogF("%s %lux%lu: no RAM for its %lu KB copy", rect ? "bitmap" : "texture", (unsigned long)t->w,
                 (unsigned long)t->h, (unsigned long)(t->size >> 10));
        DisposePtr((Ptr)t);
        return kQAOutOfMemory;
    }
    cl = pixelType == kQAPixel_CL4 || pixelType == kQAPixel_CL8 || pixelType == kQAPixel_ACL16_88;
    if (cl) {                                   /* the indices, kept for QATextureBindColorTable */
        for (i = 0; i < (UInt32)t->levels; i++) {
            UInt32 lw = t->w >> i, lh = t->h >> i, rb;
            if (!lw) lw = 1;
            if (!lh) lh = 1;
            rb = pixelType == kQAPixel_CL4 ? (lw + 1) / 2 : pixelType == kQAPixel_CL8 ? lw : 2 * lw;
            t->idxOff[i] = idxBytes;
            t->idxRowBytes[i] = rb;
            idxBytes += rb * lh;
        }
        t->idx = (UInt8 *)NewPtr((Size)idxBytes);
        if (t->idx)
            for (i = 0; i < (UInt32)t->levels; i++) {
                UInt32 lh = t->h >> i, y;
                if (!lh) lh = 1;
                for (y = 0; y < lh; y++)
                    memcpy(t->idx + t->idxOff[i] + y * t->idxRowBytes[i],
                           (const UInt8 *)images[i].pixmap + (long)y * images[i].rowBytes, t->idxRowBytes[i]);
            }
    }
    for (i = 0; i < (UInt32)t->levels; i++)
        TexConvert(t, (int)i, (const UInt8 *)images[i].pixmap, images[i].rowBytes);
    if (gf != RV_GF_8888 && (pixelType == kQAPixel_ARGB32 || pixelType == kQAPixel_RGB32)) gInfo.tex16++;   /* P1g (R5) */
    t->res.lastUse = S->frames;
    t->next = gTexList;
    if (gTexList) gTexList->prev = t;
    gTexList = t;
    gTexAlive++;
    /* to VRAM now if it fits. When the arena is full it stays in RAM until it is drawn: nothing in use goes for a
     * texture that may never be. ("evict 0": textures not used in the current frame make room, as before 2026-12-22).
     * 2026-12-27: nor beside a second display whose memory cannot be held back (HeadForImage) */
    if (HeadForImage()) {
        if (gPrefEvict) (void)TexPlace(t);
        else (void)TexResident(t, NULL);
    }
    if (LOUD && gTexLogged < 24) {              /* (run 31: after TexResident, so the line says where it went) */
        gTexLogged++;
        LogF("%s %lu: type %ld %lux%lu flags 0x%08lX, %d level(s), VRAM format %s, pitch %lu, %lu bytes (RAM: %s); %s; "
             "VRAM 0x%08lX", rect ? "bitmap" : "texture", (unsigned long)t->id, pixelType, (unsigned long)t->w,
             (unsigned long)t->h, (unsigned long)flags, t->levels,
             gf == RV_GF_8888 ? "ARGB8888" : gf == RV_GF_1555 ? "ARGB1555" : "ARGB4444", (unsigned long)t->pitch,
             (unsigned long)t->size, t->ramH ? "temporary memory" : "application heap",
             t->alphaLevels ? "its texels may have alpha" : "no alpha in its texels", (unsigned long)t->vram);
    }
    if (!RvEngineOn()) {                        /* the engine off: before this, an error */
        gOffImages++;
        (void)OffAnswer(false, rect ? "QABitmapNew" : "QATextureNew");      /* (counted and logged: kQANoErr) */
    }
    *out = t;
    TexCharge(tb0, draw0);
    return kQANoErr;
}

static TQAError TextureNew(unsigned long flags, TQAImagePixelType pixelType, const TQAImage images[], TQATexture **out)
{
    RvTex *t = NULL;
    TQAError e = NewImage(flags, (long)pixelType, images, 0, &t);
    *out = (TQATexture *)t;
    return e;
}

static TQAError BitmapNew(unsigned long flags, TQAImagePixelType pixelType, const TQAImage *image, TQABitmap **out)
{
    RvTex *t = NULL;
    /* P1g (R5): a bitmap's NoCompression too, which R200_3D reads as a texture's (BitmapNew goes through func_3030) */
    TQAError e = NewImage((flags & kQABitmap_FlipOrigin ? kQATexture_FlipOrigin : 0) |
                          (flags & kQABitmap_NoCompression ? kQATexture_NoCompression : 0), (long)pixelType, image, 1, &t);
    *out = (TQABitmap *)t;
    return e;
}

static TQAError TextureDetach(TQATexture *t)
{
    (void)t;
    return kQANoErr;
}

static TQAError BitmapDetach(TQABitmap *b)
{
    (void)b;
    return kQANoErr;
}

static void CtxForgetTex(const RvTex *t);

static void DeferForTex(RvTex *t);             /* P1f: below, with the late drawing */

static void TexDelete(RvTex *t)
{
    UInt32 tb0, draw0;
    if (!TexValid(t, RV_TEX_MAGIC)) return;
    /* P1f: held triangles that name it are drawn first (R200_3D's), each list charged to its own context (ENTER and
     * LEAVE); the deletion's own time after it, so the list's drawing is not counted twice (independent review) */
    if (t->held) DeferForTex(t);
    tb0 = RvTB();
    draw0 = LastDrawTB();
    if (t->vram && RvEngineOn()) {
        /* a pending batch or the GPU may still read it: TexQuiet waits when a draw of it was sent since this copy last
         * saw the engine idle. (lastUse could not tell, review 1: it counts every process's frames.) If the wait
         * fails the engine is off and nothing will read the memory again. */
        (void)TexQuiet(t);
        ExtTexLook(t);
        TexVramFree(t);
    } else if (t->vram && VramFrees()) TexVramFree(t);  /* (stopped for a second display: nothing reads it) */
    if (t->vram) TexVramCount(t, 0);            /* (the engine was off: its VRAM stays taken, its record goes) */
    ResDrop(t);
    CtxForgetTex(t);                            /* no context keeps a pointer to freed memory */
    if (t->prev) t->prev->next = t->next;
    else if (gTexList == t) gTexList = t->next;
    if (t->next) t->next->prev = t->prev;
    RamFree(t->ram, t->ramH);
    if (t->idx) DisposePtr((Ptr)t->idx);
    t->magic = 0;
    gTexAlive--;
    DisposePtr((Ptr)t);
    TexCharge(tb0, draw0);
}

static void TextureDelete(TQATexture *t) { TexDelete((RvTex *)t); }
static void BitmapDelete(TQABitmap *b) { TexDelete((RvTex *)b); }

static TQAError ColorTableNew(TQAColorTableType type, void *data, long transparent, TQAColorTable **out)
{
    RvClut *c;
    UInt32 i;
    *out = NULL;
    if (!data) return kQAParamErr;
    c = (RvClut *)NewPtrClear(sizeof(RvClut));
    if (!c) return kQAOutOfMemory;
    c->magic = RV_CLUT_MAGIC;
    c->n = type == kQAColorTable_CL4_RGB32 ? 16 : 256;
    c->transparent = transparent != 0;
    for (i = 0; i < c->n; i++) c->argb[i] = ((const UInt32 *)data)[i] | 0xFF000000UL;
    *out = (TQAColorTable *)c;
    return kQANoErr;
}

/* a table still bound to textures goes: they keep their texels, and no longer point at it (review 6) */
static void ColorTableDelete(TQAColorTable *ct)
{
    RvClut *c = (RvClut *)ct;
    RvTex *t;
    if (!c || c->magic != RV_CLUT_MAGIC) return;
    for (t = gTexList; t; t = t->next)
        if (t->clut == c) t->clut = NULL;
    c->magic = 0;
    DisposePtr((Ptr)c);
}

/* a colour table bound after creation: the levels converted again from the kept indices, and VRAM refreshed */
static TQAError BindClut(RvTex *t, RvClut *c)
{
    UInt32 tb0 = RvTB(), draw0 = LastDrawTB();
    TQAError e = kQANoErr;
    int i;
    if (!TexValid(t, RV_TEX_MAGIC) || (c && c->magic != RV_CLUT_MAGIC)) return kQAParamErr;
    t->clut = c;
    if (!t->idx) return kQANoErr;
    for (i = 0; i < t->levels; i++) TexConvert(t, i, t->idx + t->idxOff[i], (long)t->idxRowBytes[i]);
    if (t->vram && Ready()) {                   /* (2026-12-27: Ready, as in ATI[2]) */
        if (TexQuiet(t)) {
            RvCopyToVram(t->vram, t->ram, t->size);
            RvHostFence();
            t->gen++;
            CountTex(1, t->size, 0);
        } else {                                /* the wait failed: the engine is off now (its RAM copy has the table) */
            e = OffAnswer(false, t->rect ? "QABitmapBindColorTable" : "QATextureBindColorTable");
        }
    }
    TexCharge(tb0, draw0);
    return e;
}

static TQAError TextureBindColorTable(TQATexture *t, TQAColorTable *c) { return BindClut((RvTex *)t, (RvClut *)c); }
static TQAError BitmapBindColorTable(TQABitmap *b, TQAColorTable *c) { return BindClut((RvTex *)b, (RvClut *)c); }


/* ==== draw contexts ================================================================================================ */

typedef struct {
    UInt32 frames;
    UInt32 frameTB, engineTB, drawTB, stateTB, uploadTB, clearTB, swapTB, logTB;
    UInt32 calls, cTri, cVTri, cMesh, cBmp, cOther;
    UInt32 tris, verts, dwords, draws, texBinds, uploads, uploadKB, evictions, dropped, texMiss, polls, stalls;
    UInt32 texWrites, texWaits, texWaitTB;      /* TexQuiet: resident textures replaced or freed; after a wait; its time */
    UInt32 roomRuns, roomKB, roomWaits, roomWhite, roomTB;  /* 2026-12-22 (CountRoom): textures that found no room, the KB
                                                 * pushed out for them, after a wait for the GPU, the ones that stayed
                                                 * without (drawn untextured), and the time it took (not the uploads') */
    UInt32 ringFrames, ends;                   /* RenderEnds: of them, frames drawn through the ring (F5) */
    UInt32 trisCopy, trisBlend;                 /* triangles put to the GPU with blending off (F6) and on */
    UInt32 clearsColor, clearsDepth, clearsSkipped;     /* clears sent, by buffer; clears not sent (F7) */
    double px[RV_PX_CLASSES];                   /* the pixels of the triangles put to the GPU, by class (RvTriArea) */
    UInt32 queued, waitedNotice, waitedQd, waitedOff;  /* F8: RenderEnds that queued their swap; F8 frames that
                                                        * waited, why (a RenderCompletion method, QD Accel, F8 off) */
    UInt32 settleTB;                            /* F8: RenderStart waiting for the last frame's queued swap (in swapTB) */
    UInt32 betweenTB, betweens;                 /* the application's time from RenderEnd's return to RenderStart */
    UInt32 zSkipped;                            /* F9: draws whose depth write was left out (each repeated a remembered
                                                 * draw of this frame) */
    /* QASync (DESIGN.md "F9", the counter): its calls, the ones that found a queued swap in flight (F8) and the ones
     * made inside a frame; its time (not the engine's: Sync charges no context, as before); between frames, the time
     * from RenderEnd's return to the call (and the longest), and from its return to the next RenderStart */
    UInt32 syncs, syncFlights, syncInFrame, syncTB;
    UInt32 syncAfterTB, syncAfterN, syncAfterMax, afterSyncTB, afterSyncN;
    UInt32 trisTwo;                             /* P1b: triangles drawn with two texture units (layout L) */
    UInt32 trisVb;                              /* P2d: of trisCopy and trisBlend, the triangles drawn from vertex buffers
                                                 * (not in px: the vertices are in VRAM) */
    UInt32 vbCopyB, vbCopyTB, vbCopies;         /* P2e: the bytes the buffer draws copied from RAM into VRAM, the
                                                 * copies' time (in drawTB) and the runs they copied (P2e.1) */
    UInt32 vbSpills;                            /* P2e.2: of those, the references drawn from fresh copies (one vertex
                                                 * each, in vbCopyB and vbCopyTB, not in vbCopies) */
    UInt32 trisW, trisWBad;                     /* P1e: textured triangles sent with W = invW (as R200_3D's), and those a
                                                 * bad invW sent with W = 1 */
    UInt32 flips, flipWaitUs, clearsZMask;      /* P1c: frames shown by a flip; the CPU's wait for CRTC_OFFSET to take
                                                 * one (also in swap); depth clears made by the Z mask */
    UInt32 deferHeld, deferDrawn, deferLists, deferDropped, deferNow, deferSnaps;   /* P1f: the late drawing (RvInfo's) */
    UInt32 drawsA8, drawsOneA, bmpRule, drawsAdd, listsS1, drawsClKill;         /* P1g: its rules (RvInfo's) */
} RvStats;

/* the short log's record of a context's drawing (ShortCount, the release build): its seconds, their frames and time in
 * ms, the slowest second's frames a second times ten, the seconds under 40 and under 30; the textures pushed out for
 * others and the draws that went without theirs. A second under 5 frames a second is a game loading, waiting or put
 * aside, not a slow scene: a pause, counted apart with its time */
typedef struct {
    UInt32 secs, frames, ms, slow10, under40, under30, out, white, pauses, pauseMs;
    /* since iBook run 29: where those frames' time went, in microseconds, by RvStats's parts (the rest of `eng` is
     * packing and the calls), and what they sent: draws, vertices and textures copied into VRAM; through the ring, its
     * dwords, commits, and the time of their fences and of the waits for room and for the CP */
    UInt32 ends, ringFrames;
    double eng, draw, copy, state, upload, clear, swap, settle, log;
    double draws, copyKB, uploadKB, ringDw, commits, fence, room, drain;
} RvShort;

/* P1f (DESIGN.md "P1f" 2.3): a held triangle's state snapshot, everything Prepare reads that an application sets (the
 * tags of kSnapInt, AlphaTestRef, the textures, ATI's 1012-1039 and 1024, the fog). R200_3D takes one at the first
 * held triangle after each state validation; this engine at the first after any setInt, setFloat or setPtr */
#define RV_SNAP_INTS 11
typedef struct {
    unsigned long si[RV_SNAP_INTS];
    float   alphaRef;
    struct RvTex *tex, *mtTex;          /* each held (RvTex.held) while the snapshot is */
    int     mtOn, x2, mtWrapSet, alphaOn;
    unsigned long mtOp, mtMin, mtMag, mtBlendA, mtWrapU, mtWrapV;
    float   mtFactor;
    RvFog   fog;
    RvS1    s1;                         /* P1g (R4): its own stage 1, from the tags saved (a bitmap's: the context's,
                                         * which drawBitmap's one-unit draw does not change). It draws with the GPU's;
                                         * this one counts the lists in which they differ (listsS1) */
} RvSnap;

/* a held triangle: its vertices as the application gave them (a Gouraud one's in the first eight floats of each), its
 * snapshot, and for a bitmap's quad the bitmap, which the replay draws only when the snapshot names no texture, and
 * (P1g, R2) its alpha rule: bit 0 on, bit 1 the context's texture had alpha, bit 2 the context's op had Modulate */
typedef struct {
    RvVT    v[3];
    struct RvTex *bmp;
    UInt32  snap;
    UInt8   textured, flat2D, isBmp, rule;
    UInt8   s1On;                       /* P1g (R4): TEX_BLEND_1_ENABLE as its validation left it (the snapshot's
                                         * PP_CNTL, which the replay restores) */
} RvDefer;

enum { kSaidShown = 1, kSaidNowhere = 2 };      /* RvCtx.said: its first copy to the screen; a frame copied nowhere */

typedef struct RvCtx {
    UInt32  magic, id;
    TQADrawContext *dc;
    GDHandle gd;
    TQARect rect;                       /* the display's own coordinates (Swap); RAVE's order: left, right, top, bottom */
    RgnHandle clip;                     /* in the same coordinates */
    int     said;                       /* what the log has said of where its frames go (Swap): kSaid... */
    UInt32  flags;
    int     w, h, bpp, dbl, hasZ, ati, noClear, alphaOn;  /* ati: ATI's private tags and rules (every context; R3xx
                                                     * RAVE Test can turn them off); noClear: tag 1020, RenderStart
                                                     * clears nothing; alphaOn: tag 1024, the application's alpha test */
    UInt32  features;
    UInt32  back, backPitchPx, backPO, cfmt, z;
    unsigned long si[kTagMax];
    float   sf[kTagMax];
    RvTex  *tex;
    /* P1b, ATI's second texture unit as R200_3D's tags set it (DESIGN.md "P1b"): mtOn 1012; mtOp 1013 (raw); mtMin and
     * mtMag 1015 and 1016; mtBlendA 1019; mtWrapU/V 1030/1031 (mtWrapSet once either is set); x2 1039; mtFactor 1014;
     * mtTex setPtr(1018) */
    int     mtOn, x2, mtWrapSet;
    unsigned long mtOp, mtMin, mtMag, mtBlendA, mtWrapU, mtWrapV;
    float   mtFactor;
    RvTex  *mtTex;
    const TQAVGouraud *vg;
    const TQAVTexture *vt;
    unsigned long nvg, nvt;
    TQANoticeMethod notice[5];
    void   *noticeRef[5];
    /* what the GPU holds for this context (valid while S->gpuOwner == id and hwValid) */
    int     hwValid, hwLay, hwLean, hwFP;
    RvTex  *hwTex;
    UInt32  hwTexGen, hwTexVram, hwFilt, hwBlend, hwAlpha, hwZCntl, hwZS, hwMask;
    RvTex  *hwTex1;                     /* P1b: texture unit 1's, as hwTex's */
    UInt32  hwTex1Gen, hwTex1Vram, hwFilt1;
    UInt32  hwCache0;                   /* P1b: unit 0's texture cache region (the whole cache; half 0 beside unit 1) */
    /* P1c (DESIGN.md "P1c"): the page flip (F10) and the Z mask (F11) */
    int     vsync, pageFlip;            /* ATI's tags 1053 and 1054, as R200_3D stores them: 0 or 1 */
    int     flipCap;                    /* F10 at creation, and the screen's rectangle, depth and pitch (RvFlipFits):
                                         * its back buffer has the screen's pitch and its rows on 8 (a macro tile) */
    UInt32  tgt;                        /* the buffer it draws into: its back buffer, or while it flips whichever of
                                         * the screen and the back buffer CRTC1 does not show */
    int     tgtTiled;                   /* that buffer is macro tiled (the screen's tiling while it flips) */
    int     zTiled;                     /* F11 at creation: its Z buffer is micro-tiled, its rows on 16 */
    UInt32  zmDwords, zmPitch;          /* the Z mask its Z buffer takes (0 dwords: more than the RAM holds) */
    int     zmInUse;                    /* it holds the Z mask (S->zmOwner) and cleared through it: compression on */
    UInt32  zmClear;                    /* ZB_DEPTHCLEARVALUE of its last Z mask clear */
    UInt32  hwZBw;                      /* ZB_BW_CNTL as the GPU holds it for this context (0xFFFFFFFF: not known) */
    int     everBound;                  /* the GPU has drawn for it (Bind, HwReplay): its buffers' layout is fixed */
    /* P1d (DESIGN.md "P1d"): ATI's tags 1027 (a texture-compression default, R200_3D's 4, 8 or 6; stored only: this
     * engine never compresses) and 1000 (ZSortedHint's alias: its own slot; tag 29 written too, sorting not done);
     * the frame-3 trace's line budget ('R3tr') */
    unsigned long tag1027, tag1000;
    UInt32  traceBudget;
    /* P1d: fog as R200_3D does it (rv_pure.c RvFog*): its state; whether the draw Prepare last made ready goes fogged (a
     * fog layout and program); the fog colour the GPU's constant 0 holds for it (0xFFFFFFFF: not known) */
    RvFog   fog;
    int     fogDraw;
    UInt32  hwFog;
    /* P1d: ATI's scaled present (r200_scaled_presentation.md): 1043's slot (0 or 1; stored only on a double-buffered
     * context presented by copy), and 1044-1047's, the destination on the screen: left, right, top, bottom, each
     * clamped to the screen at the call. While 1043's slot is 1 every present is a 3D quad from the back buffer, and
     * the context never flips */
    int     scale;
    UInt32  dst[4];
    /* phase 2, P2b (OPENGL.md "P2b as designed"): an OpenGL context (setInt 1050 = 1 under RV_F_GL). glFrame: a
     * displayed frame is open, from its first [23] after a swap to its [29]. The texture units' records as ATI's
     * renderer sets them (tag 34 selects one: the unit minus 1; glUnit 2 takes what P2b keeps no record of); glUnits is
     * tag 33, how many units past unit 0 are on. Shade model 1051, blend enable 1052, front face 1056 and cull mode
     * 1057 (GL's enums). hwScis: the GPU's scissor as this context last wrote it ([0] < 0: not known) */
    int     gl, glFrame, glUnit, glShade, glBlendOn;
    unsigned long glUnits, glFront, glCull;
    /* P2c.4: cw, the unit's combine block (1079-1092), and scale, its RGB and alpha scales (1093, 1094) */
    struct { RvTex *tex; unsigned long env, combine, base, wrapS, wrapT, magF, minF, cw[14]; float scale[2]; } glu[3];
    int     hwScis[4];
    UInt32  glCulled, glSkipped;        /* triangles culled; draws P2b does not do (polygon modes) */
    int     glW;                        /* P2c.1: set by GlDraw around its Prepare: this draw needs the full layouts (W) */
    UInt32  glWDraws, glWBad;           /* P2c.1: draws sent with W = 1/w; draws a bad 1/w sent with W = 1 */
    /* P2c.4 (OPENGL.md "Phase 2 resumed"): GlDraw's decisions for its Prepare: unit 1 drawn (glTwo), the two-unit
     * program's operation and x2 (RvGlMt); polygon offset for fill from the GL state block (glPolyOn, glPoly: RvPolyOffset's
     * words) and what the GPU holds (hwPolyOn, hwPoly; -1 not known). The census: the distinct states drawn with
     * (RvGlCenKey), counted, logged 30 s after a new state came, every 10 minutes otherwise while drawing, and at the
     * context's deletion (glCenNLogged: the table's size at the last print). glCwSeen: a hash of each combine block
     * already logged whole (GlCombineNote), glCwN of them */
    int     glTwo, glMtKind, glMtX2, glPolyOn, hwPolyOn;
    UInt32  glPoly[4], hwPoly[4];
    /* P2d (OPENGL.md "P2d as designed"): a vertex buffer's draw tells its Prepare its layout's buffer key (vbKey; 0 for
     * every other draw) and the culling and shading it wants (vbCull, vbColCtl: the SU culls and the GA shades flat in
     * hardware); what the GPU holds of SU_CULL_MODE, GA_COLOR_CONTROL and RB3D_DITHER_CTL (0xFFFFFFFF: not known).
     * glDither: GL_DITHER, the GL state block's +0x70 (GlStateBlock); gl1040: the renderer's tag 1040, its mirror,
     * logged beside it once. glRctx: the renderer's context of the last rctx-first call ([12]/[13] bring none) */
    int     vbKey, glDither;
    long    gl1040, glRctx;
    UInt32  vbCull, vbColCtl, hwCull, hwColCtl, hwDither;
    struct { UInt32 k0, k1, n; } glCen[kGlCenN];
    int     glCenN, glCenNLogged, glCenHit, glCwN;
    UInt32  glCwSeen[kGlCwN];
    UInt32  glCenOver, glCenTick, glCenSeen, glCenLogged, glTwoDraws;
    /* T2 (TCL.md section 6): a TCL draw tells its Prepare its layout's TCL key (tclKey, RV_TCL_KEY0 and above; 0 for
     * every other draw), the program's constants (tclC: RvTclConsts's words) and the viewport (tclV: Apple's window
     * map, SE_VPORT's words) it draws with, and its culling and shading in vbCull and vbColCtl, as a buffer draw does
     * (the SU culls: the CPU never sees a TCL vertex's window position). What the GPU holds of the constants and the
     * viewport: hwTclC and hwTclV, known where hwTclOK has bit 0 (the constants) and bit 1 (the viewport) */
    int     tclKey, hwTclOK;
    UInt32  tclC[RV_TCL_CONST_WORDS], tclV[RV_TCL_VP_WORDS], hwTclC[RV_TCL_CONST_WORDS], hwTclV[RV_TCL_VP_WORDS];
    RvClearMem clr;                     /* F7: which of its buffers are still as their last clear left them */
    RvZRep  zr;                         /* F9: the depth-writing draws of this frame that may be repeated (rv.h) */
    int     zrAdd;                      /* F9: Prepare found the draw it made ready may be remembered, once it went whole */
    int     pxClass;                    /* the RV_PX_* class of the triangles Prepare last made ready */
    /* measurement */
    RvStats st;                         /* since the last log line */
    RvShort ten, life;                  /* the short log's: since its last line, and since the context was made */
    UInt32  openSeen, closedSeen;      /* gRvOpenEpisodes and gRvOpenClosed at the last log line (this process's) */
    UInt32  ringDwSeen, commitsSeen, roomSeen, drainSeen, fenceSeen;   /* rv_hw.c's ring counts at the last log line */
    UInt32  lastStartTB, lastLineTick, frames, traceLeft, traces;
    UInt32  lastEndTB;                  /* RvTB as its last RenderEnd returned (0: none since its last RenderStart) */
    UInt32  lastSyncTB;                 /* RvTB as its last QASync between frames returned (0: none since RenderStart) */
    Boolean f8Noted;                    /* why its F8 frames wait has been logged */
    Boolean capsWas, inFrame;
    Boolean ringUser;                   /* it drew through the ring: counted in S->ring.users */
    int     hk;                         /* P2g: counted in gHk.refs (its GL mode found gltime 1) */
    /* P1f (DESIGN.md "P1f" 2): ZSortedHint as R200_3D keeps it (on at creation with a Z buffer; tag 29's slot, and tag
     * 1000's in tag1000 above); its held triangles (records, keys, snapshots: blocks of temporary memory, locked, that
     * grow; the first may come from the application heap at the context's creation: DeferBlock); snapDirty:
     * a setInt, setFloat or setPtr since the last snapshot; replaying: its list is being drawn (Prepare: no depth
     * writes, the texel kill from the live op and 1012 in replayOp and replayMt); dfFull: the list could not grow */
    int     hint, snapDirty, replaying, dfFull, replayMt;
    int     fogA1;                      /* P1f: Prepare's alpha-fog vertices go with alpha 1 (PutG, PutT) */
    unsigned long slot29, replayOp;
    RvDefer *df;
    RvDeferKey *dfKey;
    UInt32  dfN, dfCap;
    RvSnap  *dfSnap;
    UInt32  dfSnapN, dfSnapCap;
    Handle  dfH, dfKeyH, dfSnapH;       /* their temporary-memory handles (NULL: a pointer block, or none) */
    /* P1g (DESIGN.md "P1g" 3). R2: inBmp, Prepare is drawing a bitmap's quad (DrawBitmap, or its held record replayed);
     * bmpRule, under R200_3D's alpha rule, which follows bmpRuleOp (the context's raw TextureOp) and bmpCtxA (the
     * context's texture had alpha); bmpKillCtx, its texel kill and blend need follow bmpRuleOp and bmpMtOn (the
     * context's 1012: KillOpMt); bmpS1, the context's own stage 1 for the quad's snapshot. R4: s1, which stage 1 the
     * GPU holds and its flag (RvS1State: its gpu is what every two-unit draw goes with) */
    int     inBmp, bmpRule, bmpCtxA, bmpKillCtx, bmpMtOn;
    int     replayS1On, s1Skip;         /* R4: the replayed record's TEX_BLEND_1_ENABLE (S1On); Prepare validates no
                                         * stage 1 (DrawVTexture's second, untextured Prepare of points and lines:
                                         * R200_3D validates the call once, as textured) */
    unsigned long bmpRuleOp;
    RvS1    bmpS1;
    RvS1State s1;
    struct RvCtx *nextCtx;              /* this process's contexts */
} RvCtx;

static RvCtx *gCtxList = NULL;
static RvCtx *gLastCtx = NULL;                  /* the context of the last draw-context call (ENTER) */
#define kLean(c) (((c)->features & RV_F_LEAN) != 0)     /* its vertices go in the lean layouts (F1) */

/* P1d: the context that owns the device, as R200_3D keeps it for engine gestalt 1000 (r200_gestalt1000_owner.md): one
 * per process (these globals are the process's own copy of the engine) and this engine has one card. A RenderStart
 * that finds no owner makes its context the owner; the owner's RenderEnd, RenderAbort and deletion give it up. Flush,
 * Sync, Busy, the swaps, the clears and the texture calls leave it alone, and a second RenderStart by the owner keeps
 * it. Unlike R200_3D, a context that starts a frame while another owns the device still draws (ATI drops that frame
 * without a word), and nothing here ends open frames at a display-mode change, so none releases it there */
static RvCtx *gOwner = NULL;

static void OwnerDrop(const RvCtx *c)
{
    if (c && gOwner == c) gOwner = NULL;
}

/* P1g (R5): R200_3D's choice for a 32-bit texture or bitmap (func_3030, code+0x3030..0x3094): kept at 8 bits with
 * kQATexture_NoCompression (kQABitmap_NoCompression, the same bit), or when the context that owns the device has tag
 * 1027 at 4; otherwise ATI's Resource Manager is asked, and on the FW400 it asked for 16 bits (hardware run 22's S52).
 * So no owner, or 6 or 8 there, stores them at 16 bits. RV_F_NO16TEX: never */
static int TexCompress(unsigned long flags)
{
    if ((gInfo.features & RV_F_NO16TEX) || (flags & kQATexture_NoCompression)) return 0;
    return !(gOwner && gOwner->ati && gOwner->tag1027 == 4);
}

static UInt32 LastDrawTB(void)
{
    return gLastCtx ? gLastCtx->st.drawTB : 0;
}

/* textures sent to VRAM and evicted: this process's totals, and the last context's per-second counts */
static void CountTex(UInt32 uploads, UInt32 bytes, UInt32 evictions)
{
    UInt32 kb = (bytes + 1023) >> 10;
    gInfo.uploads += uploads;
    gInfo.uploadKB += kb;
    gInfo.evictions += evictions;
    if (gLastCtx) {
        gLastCtx->st.uploads += uploads;
        gLastCtx->st.uploadKB += kb;
        gLastCtx->st.evictions += evictions;
    }
}

/* a texture that found no room (TexMakeRoom, TexMakeRoomOld): this process's totals (its quit line) and the last
 * context's per-second counts */
static struct { UInt32 runs, out, waits, white; } gRoomAll = { 0, 0, 0, 0 };

static void CountRoom(UInt32 out, UInt32 outBytes, int waited, int white, UInt32 tb)
{
    gRoomAll.runs++;
    gRoomAll.out += out;
    gRoomAll.waits += waited != 0;
    gRoomAll.white += white != 0;
    if (gLastCtx) {
        RvStats *s = &gLastCtx->st;
        s->roomRuns++;
        s->roomKB += (outBytes + 1023) >> 10;
        s->roomWaits += waited != 0;
        s->roomWhite += white != 0;
        s->roomTB += tb;
    }
}

/* TexQuiet's decision: this process's totals (RvInfo, which R3xx RAVE Test checks) and the last context's counts */
static void CountTexWait(int waited, UInt32 tb)
{
    gInfo.texWrites++;
    if (waited) gInfo.texWaits++;
    if (gLastCtx) {
        gLastCtx->st.texWrites++;
        if (waited) {
            gLastCtx->st.texWaits++;
            gLastCtx->st.texWaitTB += tb;
        }
    }
}

/* a draw is about to go: if it is textured (layout T or H; only those layouts' fragment programs fetch), the texture
 * this context has bound may be read by the GPU from now until the next idle. Gouraud draws and the clears (layout G,
 * the colour program) read none, so the clear that opens a frame does not mark the last frame's texture. An unknown
 * layout (-1, after HwForget) counts as textured. */
static void Drew(RvCtx *c)
{
    if (c && c->hwTex && RvLayBase(c->hwLay) != RV_LAY_G) c->hwTex->res.useIdle = gRvIdleCount; /* (P1d: GF too) */
    if (c && c->hwTex1 && (RvLayBase(c->hwLay) == RV_LAY_L || c->hwLay < 0))      /* P1b: unit 1 (P2c.4: LF too) */
        c->hwTex1->res.useIdle = gRvIdleCount;
}

/* A triangle of this context is going to the GPU (into the batch, or as one of a strip's or a fan's): called by every
 * path that puts vertices there, TriG, TriT, HwPrimG and HwPrimT (the clears' own quad is not a triangle of the
 * application's and does not come here). From now on neither buffer is as its last clear left it (F7: RvClearDrew,
 * whatever the triangle's state, and even if its batch is later dropped). It is counted under the blend word it will be
 * drawn with (every change of hwBlend flushes the batch first, so that is the word at this moment), and its pixels in
 * the class Prepare found (RvTriArea: an upper estimate; hidden pixels count). */
static void Sent(RvCtx *c, float x0, float y0, float x1, float y1, float x2, float y2)
{
    float a = RvTriArea(x0, y0, x1, y1, x2, y2, (float)c->w, (float)c->h);
    int k = c->pxClass;
    UInt32 n = (UInt32)(long)a;
    RvClearDrew(&c->clr);
    if (c->hwBlend & R3D_ALPHA_BLEND_ENABLE) { c->st.trisBlend++; gInfo.trisBlend++; }
    else { c->st.trisCopy++; gInfo.trisCopy++; }
    if (RvLayBase(c->hwLay) == RV_LAY_L) { c->st.trisTwo++; gInfo.trisTwo++; }   /* P1b: two units (P2c.4: LF too) */
    if (k < 0 || k >= RV_PX_CLASSES) return;
    c->st.px[k] += (double)a;
    gInfo.pxLo[k] += n;
    if (gInfo.pxLo[k] < n) gInfo.pxHi[k]++;
}

/* a texture call's time (since tb0), less the batch it drew, as the last context's upload time (see LastDrawTB) */
static void TexCharge(UInt32 tb0, UInt32 draw0)
{
    RvCtx *c = gLastCtx;
    UInt32 e = RvTB() - tb0, d;
    gHk.ours += e;                              /* P2g: the engine's time, with or without a context to charge it to */
    if (!c) return;
    d = c->st.drawTB - draw0;
    c->st.engineTB += e;
    c->st.uploadTB += e > d ? e - d : 0;
}

/* VRAM of processes that are gone without their termination routine (a crash, a forced quit), at a context's creation
 * and when an allocation fails. Their render caches are flushed first, so no dirty line lands in memory that is about
 * to be given to something else. Task level. Returns how many allocations were freed. */
static void ZmRelease(UInt32 ctxId, const char *why);   /* P1c: below */

/* P1c: is this process still running? (this one always is) */
static Boolean ProcessAlive(UInt32 hi, UInt32 lo)
{
    ProcessInfoRec info;
    ProcessSerialNumber psn;
    if (hi == gPSN.highLongOfPSN && lo == gPSN.lowLongOfPSN) return true;
    psn.highLongOfPSN = hi;
    psn.lowLongOfPSN = lo;
    memset(&info, 0, sizeof(info));
    info.processInfoLength = sizeof(info);
    return GetProcessInformation(&psn, &info) == noErr;
}

static int SweepDead(void)
{
    UInt32 k;
    int swept = 0, flushed = 0;
    ProcessInfoRec info;
    ProcessSerialNumber psn;
    if (!S || !RvEngineOn()) return 0;
    /* P1c: a flip or a Z mask whose process is gone (it quit without its termination: a crash, a force quit): the
     * screen back before that process's back buffer is freed below (no copy: its last frame is not this process's
     * to draw); the Z mask free for the next context. The GPU drained first, so no flip that process queued can move
     * CRTC1 after the screen is put back (the claim finishes another process's ring; P1c review 8) */
    if (S->flip.on && !ProcessAlive(S->flip.ownerHi, S->flip.ownerLo)) {
        if (!RvSeqFlushCaches() || !RvWaitIdle()) return 0;    /* (a timeout: RvFail has put the screen back) */
        flushed = 1;                            /* (nothing drawn since: the frees below need no second flush) */
        FlipPutBack(0, "its process is gone");
    }
    if (S->zmOwner && !ProcessAlive(S->zmOwnerHi, S->zmOwnerLo)) ZmRelease(S->zmOwner, "its process is gone");
    for (k = 0; k < (S->ext ? 2 * RV_ALLOCS : RV_ALLOCS); k++) {        /* (2026-12-22: the extra room's after them) */
        RvAlloc *al = k < RV_ALLOCS ? &S->alloc : &S->ext->a;
        RvAllocRec *a = &al->rec[k % RV_ALLOCS];
        if (!a->size || (a->ownerHi == gPSN.highLongOfPSN && a->ownerLo == gPSN.lowLongOfPSN)) continue;
        if (!a->ownerHi && !a->ownerLo) continue;       /* the ring's (owner 0:0, kNoProcess): the boot's, not a process's */
        psn.highLongOfPSN = a->ownerHi;
        psn.lowLongOfPSN = a->ownerLo;
        memset(&info, 0, sizeof(info));
        info.processInfoLength = sizeof(info);
        if (GetProcessInformation(&psn, &info) == noErr) continue;
        if (!flushed) {
            flushed = 1;
            if (!RvSeqFlushCaches() || !RvWaitIdle()) return swept;
        }
        swept += RvAllocFreeOwner(al, psn.highLongOfPSN, psn.lowLongOfPSN);
    }
    if (swept) LogF("%d VRAM allocation(s) of processes that are gone freed; arena free %lu KB", swept,
                    (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10));
    return swept;
}

static RvCtx *Ctx(const TQADrawContext *dc)
{
    RvCtx *c = dc ? (RvCtx *)dc->drawPrivate : NULL;
    return c && c->magic == RV_CTX_MAGIC ? c : NULL;
}

/* a texture is going: no context may keep drawing with it, nor think the GPU still holds it */
static void CtxForgetTex(const RvTex *t)
{
    RvCtx *c;
    for (c = gCtxList; c; c = c->nextCtx) {
        if (c->tex == t) c->tex = NULL;
        if (c->hwTex == t) { c->hwTex = NULL; c->hwTexGen = c->hwTexVram = c->hwFilt = c->hwCache0 = 0xFFFFFFFFUL; }
        if (c->mtTex == t) c->mtTex = NULL;                             /* P1b: unit 1's, the same */
        if (c->hwTex1 == t) { c->hwTex1 = NULL; c->hwTex1Gen = c->hwTex1Vram = c->hwFilt1 = 0xFFFFFFFFUL; }
        {                                                               /* P2b: a GL unit's */
            int u;
            for (u = 0; u < 3; u++) if (c->glu[u].tex == t) c->glu[u].tex = NULL;
        }
    }
}

/* ---- the frame trace: one line per call (frame 3 of each context, 2000 lines; a frame per Caps Lock press, 4 at
 * most, 6000 lines each: run 3's match frame ran past 2000 with its state calls). A trace that runs out of lines in the
 * middle of its frame says so (run 3's stopped without a word) ---------------------------------------------------- */
#define kTraceFirst 2000UL
#define kTraceCaps  6000UL
#define kTracesMax  5                           /* frame 3 and four Caps Lock frames, per context */

static long F1000(float f)
{
    return !(f == f) ? -999999L : f > 2.0e6f ? 2000000000L : f < -2.0e6f ? -2000000000L : (long)(f * 1000.0f);
}

#define TRACE(c, args) do { if ((c)->traceLeft) { LogF args; if (--(c)->traceLeft == 0) \
    LogF("---- ctx %lu: trace cut at its line budget; the frame goes on untraced ----", (unsigned long)(c)->id); } } \
    while (0)

/* ---- the triangle batch: single triangles (and expanded strips and fans) into one draw until the state changes ---- */
static UInt32 gBatch[kBatchDwords];
static UInt32 gBatchN = 0, gBatchV = 0;
static int    gBatchDw = 0;
static RvCtx *gBatchCtx = NULL;
static Boolean gInit3D = false;                 /* this process has written the whole 3D state (see Bind) */

/* the texture unit for t with this filter word (Prepare, HwReplay). cache: the texture cache region in TX_FORMAT1 (P1b,
 * independent review): the whole cache for one texture; half 0 when unit 1 is bound beside it, as X splits it on
 * R300-class chips for a mask (radeon_exa_render.c L1240-1245) and Gallium for any two textures */
static Boolean SeqTex(const RvTex *t, UInt32 filt, UInt32 cache)
{
    return RvSeqTexture(t->vram, RvTexFormat0(t->w, t->h, t->levels, t->rect), RvTexFormat1(t->gf) | cache,
                        t->rect ? t->pitch / t->bpp - 1 : 0, filt);
}

/* P1b: texture unit 1 for t, the same (filt from RvTexFilter1), always in the cache's other half */
static Boolean SeqTex1(const RvTex *t, UInt32 filt)
{
    return RvSeqTexture1(t->vram, RvTexFormat0(t->w, t->h, t->levels, t->rect), RvTexFormat1(t->gf) | R3D_TX_CACHE_HALF_1,
                         t->rect ? t->pitch / t->bpp - 1 : 0, filt);
}

/* A batch is drawn under the state it was built for. Within a process that is always what the GPU holds: every change
 * of a context's hw* shadows, and every Bind, flushes the batch first. Another process (its own copy of this engine)
 * can change the GPU only between this process's calls, when it yields with a batch pending (review 1b): gpuOwner then
 * names that process's context, and this context's state goes back from its shadows, which are exactly the batch's. */
static Boolean SeqTargetZ(RvCtx *c);            /* P1c, below */
static Boolean SeqZMode(RvCtx *c, UInt32 zcntl, UInt32 zs);
static void    CtxRelayout(RvCtx *c, UInt32 was);
static void    ScisFull(RvCtx *c);              /* P2b, below */
static int     ScisIsFull(const RvCtx *c);

static Boolean HwReplay(RvCtx *c)
{
    const RvTex *t = c->hwTex, *t1 = c->hwTex1;
    int base = RvLayBase(c->hwLay), two = base == RV_LAY_L;                      /* (P2c.4: LF too) */
    int textured = base == RV_LAY_T || base == RV_LAY_H || base == RV_LAY_L;      /* (P1d: TF and HF too) */
    if (c->hwLay < 0 || c->hwLean < 0 || c->hwFP < 0 || c->hwBlend == 0xFFFFFFFFUL || c->hwAlpha == 0xFFFFFFFFUL ||
        c->hwZCntl == 0xFFFFFFFFUL || c->hwMask == 0xFFFFFFFFUL || (RvFpHasFog(c->hwFP) && c->hwFog == 0xFFFFFFFFUL) ||
        (c->hwLean >= RV_TCL_KEY0 && c->hwTclOK != 3))  /* (T2: a TCL batch's constants and viewport, below) */
        return false;
    if (textured && (!t || !t->vram || t->vram != c->hwTexVram || t->gen != c->hwTexGen)) return false;
    if (two && (!t1 || !t1->vram || t1->vram != c->hwTex1Vram || t1->gen != c->hwTex1Gen)) return false;
    if (!RvSeqFlushCaches() || !RvSeqInit3D()) return false;
    gInit3D = true;
    S->zmBw = 0;                                /* RvSeqInit3D wrote ZB_BW_CNTL 0 (P1c) */
    S->polyMaybe = 0;                           /* P2c.4: and polygon offset's enable 0 */
    S->p2dMaybe = 0;                            /* P2d: and culling off, Gouraud, no dithering */
    c->everBound = 1;
    if (!SeqTargetZ(c)) return false;
    /* P2b: a GL batch was built under its context's scissor; RvSeqTarget just wrote the whole context's */
    if (c->hwScis[0] < 0) ScisFull(c);
    else if (!ScisIsFull(c) && !RvSeqScissor(c->hwScis[0], c->hwScis[1], c->hwScis[2], c->hwScis[3])) return false;
    if (!(c->hwLean >= RV_TCL_KEY0 ? RvSeqTclLayout(c->hwLay, c->hwLean) :
          c->hwLean >= 2 ? RvSeqVbLayout(c->hwLay, c->hwLean) : RvSeqLayout(c->hwLay, c->hwLean)) || !RvSeqFP(c->hwFP))
        return false;                           /* (P2d: a buffer layout's key is hwLean 2 and above; T2: a TCL layout's
                                                 * RV_TCL_KEY0 and above, its programs loaded again after the init) */
    /* T2: a TCL batch's constants and viewport, which another process's TCL draw may have replaced (the 3D init writes
     * neither); a TCL batch is always built with both known (Prepare's TclState; checked above) */
    if (c->hwLean >= RV_TCL_KEY0 && (!RvSeqTclConsts(c->hwTclC) || !RvSeqTclViewport(c->hwTclV))) return false;
    if (RvFpHasFog(c->hwFP) && !RvSeqFogColor(c->hwFog)) return false;    /* P1d: constant 0, another process's since */
    if (textured && !SeqTex(t, c->hwFilt, c->hwCache0)) return false;
    if (two && !SeqTex1(t1, c->hwFilt1)) return false;
    if (!RvSeqBlend(c->hwBlend) || !RvSeqAlpha(c->hwAlpha) || !SeqZMode(c, c->hwZCntl, c->hwZS) || !RvSeqMask(c->hwMask))
        return false;
    /* P2c.4: RvSeqInit3D left polygon offset off; this context's goes back if its batch was built with it */
    if (c->hwPolyOn == 1) {
        if (!RvSeqPolyOffset(1, c->hwPoly)) return false;
        S->polyMaybe = 1;
    }
    if (c->hwPolyOn != 1) c->hwPolyOn = 0;
    /* P2d: RvSeqInit3D left culling off, Gouraud and no dithering; this context's own go back where it held others
     * (an OpenGL context's 16-bit batch dithered) */
    if (c->hwCull != 0xFFFFFFFFUL && c->hwCull != R3D_FACE_NEG) {
        if (!RvSeqCull(c->hwCull)) return false;
        S->p2dMaybe |= RV_P2D_CULL;
    } else c->hwCull = R3D_FACE_NEG;
    if (c->hwColCtl != 0xFFFFFFFFUL && c->hwColCtl != R3D_GA_GOURAUD_ALL) {
        if (!RvSeqColCtl(c->hwColCtl)) return false;
        S->p2dMaybe |= RV_P2D_COLCTL;
    } else c->hwColCtl = R3D_GA_GOURAUD_ALL;
    if (c->hwDither != 0xFFFFFFFFUL && c->hwDither != 0) {
        if (!RvSeqDither(c->hwDither)) return false;
        S->p2dMaybe |= RV_P2D_DITHER;
    } else c->hwDither = 0;
    /* a unit this batch's layout does not use was not written here, so it holds whatever the other process left in
     * it: its shadow must not say otherwise, or a later draw would skip the write (independent review; unit 0 after a
     * Gouraud batch had the same flaw before P1b) */
    if (!textured) { c->hwTex = NULL; c->hwTexGen = c->hwTexVram = c->hwFilt = c->hwCache0 = 0xFFFFFFFFUL; }
    if (!two) { c->hwTex1 = NULL; c->hwTex1Gen = c->hwTex1Vram = c->hwFilt1 = 0xFFFFFFFFUL; }
    S->gpuOwner = c->id;
    c->hwValid = 1;
    return true;
}

/* a batch that must not be sent: its triangles are counted as dropped and named once per reason */
static void BatchDrop(RvCtx *c, int why)
{
    static const char *const kWhy[3] = {
        "another process drew since it was built and its state could not be restored",
        "its vertex size is not the vertex layout the GPU holds (sending it would hang the VAP)",
        "the engine is off" };
    if (c) {
        c->st.dropped += gBatchV / 3;
        RvZRepReset(&c->zr);                    /* F9: a remembered draw may be among the triangles that never went */
    }
    gInfo.dropped += gBatchV / 3;
    if (why >= 0 && why < 3 && ONCE(9, why))
        LogF("ctx %lu: a batch of %lu triangles NOT drawn: %s", c ? (unsigned long)c->id : 0UL,
             (unsigned long)(gBatchV / 3), kWhy[why]);
    gBatchN = gBatchV = 0;
}

static void FlushBatch(void)
{
    RvCtx *c = gBatchCtx;
    UInt32 tb0, d0;
    if (!gBatchV) return;
    if (!c || !RvEngineOn()) { BatchDrop(c, 2); return; }
    tb0 = RvTB();
    d0 = gRvDwords;
    if ((S->gpuOwner != c->id || !c->hwValid) && !HwReplay(c)) {
        c->st.drawTB += RvTB() - tb0;
        BatchDrop(c, 0);
        return;
    }
    /* the VAP hangs unless exactly NUM_VERTICES x VTX_SIZE dwords arrive (AMD): checked here, on every batch, because
     * the host test covers RvSeqDraw but not the calls that build a batch (review 9) */
    if (gBatchDw != RvLayDwords(c->hwLay, c->hwLean) || gBatchN != gBatchV * (UInt32)gBatchDw) {
        c->st.drawTB += RvTB() - tb0;
        BatchDrop(c, 1);
        return;
    }
    Drew(c);
    if (RvSeqDraw(R3D_PRIM_TRIANGLES, gBatchV, gBatch, gBatchDw)) {
        c->st.draws++;
        c->st.verts += gBatchV;
        c->st.tris += gBatchV / 3;
        c->st.dwords += gRvDwords - d0;
        gInfo.draws++;
        gInfo.vertices += gBatchV;
        gInfo.triangles += gBatchV / 3;
    }
    if (c) c->st.drawTB += RvTB() - tb0;
    gBatchN = gBatchV = 0;
}

/* room for `verts` more vertices of dw dwords in the batch (flushed first when it would not fit) */
static UInt32 *BatchRoom(RvCtx *c, int dw, UInt32 verts)
{
    if (gBatchCtx != c || gBatchDw != dw || gBatchN + verts * (UInt32)dw > kBatchDwords) FlushBatch();
    gBatchCtx = c;
    gBatchDw = dw;
    return &gBatch[gBatchN];
}

static void BatchCommit(UInt32 verts, UInt32 dwords)
{
    gBatchV += verts;
    gBatchN += dwords;
}

/* ---- the GPU's state for a context ------------------------------------------------------------------------------- */
static void HwForget(RvCtx *c)
{
    c->hwValid = 0;
    c->hwLay = c->hwLean = c->hwFP = -1;
    c->hwTex = NULL;
    c->hwTexGen = c->hwTexVram = c->hwFilt = c->hwBlend = c->hwAlpha = c->hwZCntl = c->hwZS = c->hwMask = 0xFFFFFFFFUL;
    c->hwTex1 = NULL;                           /* P1b */
    c->hwTex1Gen = c->hwTex1Vram = c->hwFilt1 = c->hwCache0 = 0xFFFFFFFFUL;
    c->hwZBw = 0xFFFFFFFFUL;                    /* P1c */
    c->hwFog = 0xFFFFFFFFUL;                    /* P1d */
    c->hwScis[0] = -1;                          /* P2b */
    c->hwPolyOn = S->polyMaybe ? -1 : 0;        /* P2c.4: off is known unless an OpenGL context may have left it on
                                                 * (RvShared.polyMaybe), so RAVE alone sends nothing more than before */
    /* P2d: the 3D init's culling, shading and dithering are known unless an OpenGL context may have left others
     * (RvShared.p2dMaybe), so again RAVE alone sends nothing more */
    c->hwCull = (S->p2dMaybe & RV_P2D_CULL) ? 0xFFFFFFFFUL : R3D_FACE_NEG;
    c->hwColCtl = (S->p2dMaybe & RV_P2D_COLCTL) ? 0xFFFFFFFFUL : R3D_GA_GOURAUD_ALL;
    c->hwDither = (S->p2dMaybe & RV_P2D_DITHER) ? 0xFFFFFFFFUL : 0;
    c->hwTclOK = 0;                             /* T2: another context's TCL draw may have written its own constants and
                                                 * viewport (nothing else writes them, and the 3D init does not) */
}

/* T2: n words differ (the TCL constants and viewport against what the GPU holds) */
static int WordsDiffer(const UInt32 *a, const UInt32 *b, int n)
{
    int i;
    for (i = 0; i < n; i++) if (a[i] != b[i]) return 1;
    return 0;
}

/* T2: a TCL draw's constants and viewport, each written only where the GPU may hold others, the batch drawn first */
static Boolean TclState(RvCtx *c)
{
    if (!(c->hwTclOK & 1) || WordsDiffer(c->tclC, c->hwTclC, RV_TCL_CONST_WORDS)) {
        FlushBatch();
        if (!RvSeqTclConsts(c->tclC)) return false;
        memcpy(c->hwTclC, c->tclC, sizeof(c->hwTclC));
        c->hwTclOK |= 1;
    }
    if (!(c->hwTclOK & 2) || WordsDiffer(c->tclV, c->hwTclV, RV_TCL_VP_WORDS)) {
        FlushBatch();
        if (!RvSeqTclViewport(c->tclV)) return false;
        memcpy(c->hwTclV, c->tclV, sizeof(c->hwTclV));
        c->hwTclOK |= 2;
    }
    return true;
}

/* P2d: culling, shading and dithering as a draw wants them (Prepare; the clears and the scaled swap want the 3D
 * init's), each written only when the GPU may hold another, the batch drawn first; RvShared.p2dMaybe says what the
 * GPU holds now for the next context to take it over (HwForget) */
static Boolean P2dState(RvCtx *c, UInt32 cull, UInt32 col, UInt32 dith)
{
    if (cull != c->hwCull) { FlushBatch(); if (!RvSeqCull(cull)) return false; c->hwCull = cull; }
    if (col != c->hwColCtl) { FlushBatch(); if (!RvSeqColCtl(col)) return false; c->hwColCtl = col; }
    if (dith != c->hwDither) { FlushBatch(); if (!RvSeqDither(dith)) return false; c->hwDither = dith; }
    S->p2dMaybe = (cull != R3D_FACE_NEG ? RV_P2D_CULL : 0UL) | (col != R3D_GA_GOURAUD_ALL ? RV_P2D_COLCTL : 0UL) |
                  (dith ? RV_P2D_DITHER : 0UL);
    return true;
}

/* P2c.4: polygon offset's enable off before a drawn depth clear (ClearBuffers, GlClear), which writes its own state and
 * would otherwise clear to an offset depth after an OpenGL offset draw in the frame, or after another context's since
 * this one's Bind (independent review, finding 3). Nothing is sent when this context knows it is off already */
static Boolean PolyOffsetOff(RvCtx *c)
{
    if (c->hwPolyOn == 0) return true;
    if (!RvSeqPolyOffset(0, c->hwPoly)) return false;
    c->hwPolyOn = 0;
    S->polyMaybe = 0;
    return true;
}

/* P2b: the scissor RvSeqTarget leaves, the whole context, as the GPU now holds it (Bind) */
static void ScisFull(RvCtx *c)
{
    c->hwScis[0] = 0;
    c->hwScis[1] = 0;
    c->hwScis[2] = c->w;
    c->hwScis[3] = c->h;
}

static int ScisIsFull(const RvCtx *c)
{
    return c->hwScis[0] == 0 && c->hwScis[1] == 0 && c->hwScis[2] == c->w && c->hwScis[3] == c->h;
}

/* P2b: a GL context's scissor (tags 105-108) on the GPU before a draw or a clear, the batch drawn first if it changes
 * (OPENGL.md "P2b as designed"). 1: set; 0: no pixel is inside (nothing drawn); -1: the write failed */
static int GlScissorSync(RvCtx *c)
{
    long tag[4];
    int r[4];
    tag[0] = (long)c->si[kQATagGL_ScissorXMin];
    tag[1] = (long)c->si[kQATagGL_ScissorYMin];
    tag[2] = (long)c->si[kQATagGL_ScissorXMax];
    tag[3] = (long)c->si[kQATagGL_ScissorYMax];
    if (!RvGlScissor(tag, c->w, c->h, r)) return 0;
    if (r[0] != c->hwScis[0] || r[1] != c->hwScis[1] || r[2] != c->hwScis[2] || r[3] != c->hwScis[3]) {
        FlushBatch();
        if (!RvSeqScissor(r[0], r[1], r[2], r[3])) return -1;
        c->hwScis[0] = r[0]; c->hwScis[1] = r[1]; c->hwScis[2] = r[2]; c->hwScis[3] = r[3];
    }
    return 1;
}

/* P2b: GL's blending off (1052 = 0): ONE, ZERO with the blender on, the source alone. Prepare's F6 rule then makes it
 * RB3D_BLENDCNTL 0 only with every channel written, as for any draw: blending off under a partial colour mask is not
 * measured (independent review, finding 2; the clears keep the same rule, GlClear) */
static UInt32 GlBlendCopy(void)
{
    return R3D_ALPHA_BLEND_ENABLE | R3D_READ_ENABLE | (R3D_BLEND_GL_ONE << R3D_SRC_BLEND_SHIFT) |
           (R3D_BLEND_GL_ZERO << R3D_DST_BLEND_SHIFT);
}

/* ---- P1c: the Z mask (F11; DESIGN.md "P1c") ---------------------------------------------------------------------- */

/* does this context hold the Z mask? (one context at a time, any process: S->zmOwner) */
static int ZmHeld(const RvCtx *c)
{
    return c->zTiled && S && S->zmOwner != 0 && S->zmOwner == c->id;
}

/* its Z mode: ZB_CNTL and ZB_ZSTENCILCNTL; for a micro-tiled Z buffer (F11) ZB_BW_CNTL first: fast fill and both
 * compressions while it holds the Z mask and has cleared through it, else 0. A linear Z buffer's writes are as before
 * P1c, byte for byte */
static Boolean SeqZMode(RvCtx *c, UInt32 zcntl, UInt32 zs)
{
    UInt32 bw;
    if (!c->zTiled) return RvSeqZMode(zcntl, zs);
    bw = ZmHeld(c) ? RvZBwCntl(c->zmInUse, zcntl) : 0;
    if (!RvSeqZModeBw(zcntl, zs, bw)) return false;
    c->hwZBw = bw;
    S->zmBw = bw != 0;
    return true;
}

/* the target and the Z buffer the GPU draws into for this context (Bind, HwReplay): the buffer it draws into now (its
 * back buffer, or while it flips the one CRTC1 does not show), macro tiled as that buffer is; its Z buffer linear, or
 * micro-tiled under F11 with the Z mask's registers while it holds it. A context whose Z buffer is not the Z mask's
 * first writes ZB_BW_CNTL 0 if the GPU may still hold the owner's (S->zmBw: Bind does not rewrite the 3D state) */
static Boolean SeqTargetZ(RvCtx *c)
{
    if (!RvSeqTarget(c->tgt, c->backPitchPx, c->cfmt | (c->tgtTiled ? R3D_COLOR_TILE_ENABLE : 0), c->w, c->h))
        return false;
    if (S->zmBw && !ZmHeld(c)) {
        if (!RvSeqZBwOff()) return false;
        S->zmBw = 0;
    }
    if (!c->hasZ) return true;
    if (!c->zTiled) return RvSeqZBuffer(c->z, c->backPitchPx);
    return RvSeqZBufferHz(c->z, c->backPitchPx, ZmHeld(c), c->zmPitch, c->zmClear);
}

/* the Z mask given up by its owner (deleted, its process gone): the next context to clear through it takes it. The
 * GPU may still hold the owner's ZB_BW_CNTL (S->zmBw stays as it is: the next Bind of another context writes it 0) */
static void ZmRelease(UInt32 ctxId, const char *why)
{
    if (!S || !S->zmOwner || S->zmOwner != ctxId) return;
    S->zmOwner = S->zmOwnerHi = S->zmOwnerLo = 0;
    LogF("ctx %lu: gives up the Z mask (F11): %s; %lu Z mask clear(s) this boot", (unsigned long)ctxId, why,
         (unsigned long)S->zmClears);
}

/* the target and Z buffer this context draws into (the GPU holds one context's at a time). The whole 3D state is
 * written at every RenderStart; a clear or a draw before this process's first RenderStart (UT's ATI[0] and [1] can
 * come first) writes it here (gInit3D), so nothing ever meets the card's power-up register state (random: 3D Test
 * v1). The caches are flushed before the target changes (Gallium's gpu_flush on every framebuffer change, review 2). */
static Boolean Bind(RvCtx *c)
{
    if (!RvEngineOn() || !c->back) return false;    /* (P1c: no buffer after a relayout that found no VRAM) */
    if (!gInit3D) {
        FlushBatch();
        if (!RvSeqInit3D()) return false;
        gInit3D = true;
        S->gpuOwner = 0;
        S->zmBw = 0;                            /* P1c: RvSeqInit3D wrote ZB_BW_CNTL 0 */
        S->polyMaybe = 0;                       /* P2c.4: and polygon offset's enable 0 */
        S->p2dMaybe = 0;                        /* P2d: and culling off, Gouraud, no dithering */
    }
    if (S->gpuOwner == c->id && c->hwValid) return true;
    FlushBatch();
    if (!RvSeqFlushCaches()) return false;
    if (!SeqTargetZ(c)) return false;           /* P1c: the buffer it draws into now; its Z buffer as it is laid out */
    c->everBound = 1;
    HwForget(c);
    ScisFull(c);                                /* P2b: RvSeqTarget wrote the whole context's scissor */
    c->hwValid = 1;
    S->gpuOwner = c->id;
    return true;
}

/* F9: a draw's vertices, as the vertex-list calls hand them over (TQAVTexture or TQAVGouraud: x, y, z, invW first) */
typedef struct {
    const void *v;
    UInt32 stride, n, mode;                     /* bytes a vertex; how many; RAVE's vertex mode (Tri, Strip or Fan) */
} RvKey;

/* ---- P1g (R4; DESIGN.md "P1g as built"): stage 1 as R200_3D's GPU holds it -----------------------------------------
 * R200_3D's validation programs stage 1 when a change to its tags (or a frame's start) marked it and 1012 is on, and
 * sends it at once, a held draw's too (func_9D40 ends in func_49980); with 1012 off the mark is dropped. The late
 * list's restore leaves stage 1 out of what it sends (emit mask 0x3FD), so every held two-unit triangle draws with the
 * last stage 1 programmed before its list, RenderEnd's own validation included (r200_part4_mechanisms.md section 4) */
static UInt32 FBitsOf(float f);

/* the context's own stage 1 (rv_pure.c's RvS1Mark and RvS1Validate decide which one the GPU holds) */
static void S1Of(const RvCtx *c, RvS1 *k)
{
    k->op = c->mtOp;
    k->blendA = c->mtBlendA;
    k->factor = FBitsOf(c->mtFactor);
    k->x2 = c->x2;
}

/* the stage 1 a two-unit draw goes with: the GPU's on ATI's interface, the draw's own (the context's, or its
 * snapshot's when replayed) under RV_F_NOS1GPU or elsewhere */
static void S1Use(const RvCtx *c, RvS1 *k)
{
    if (c->ati && !c->gl && !(c->features & RV_F_NOS1GPU)) *k = c->s1.gpu;
    else S1Of(c, k);
}

/* whether stage 1 draws at all (R200_3D's TEX_BLEND_1_ENABLE): as the draw's validation left it, a replayed one's as
 * its own did (RvDefer.s1On); always under RV_F_NOS1GPU or elsewhere */
static int S1On(const RvCtx *c)
{
    if (!c->ati || c->gl || (c->features & RV_F_NOS1GPU)) return 1;
    return c->replaying ? c->replayS1On : c->s1.blend;
}

/* P1g (R2; the review of P1g, findings 1 and 6): the TextureOp (its RAVE bits) and 1012 that R200_3D's texel kill and
 * its texture's blend need see (func_DAA0): a draw's own (op0); a bitmap's other than Alpha1, under P1g's rules, the
 * context's, since func_52B10 writes neither (DrawBitmap keeps them: bmpRuleOp, bmpMtOn) */
static void KillOpMt(const RvCtx *c, unsigned long op0, unsigned long *kOp, int *kMt)
{
    if (c->inBmp && c->bmpKillCtx) {
        *kOp = c->bmpRuleOp & 0xFUL;
        *kMt = c->ati && c->bmpMtOn;
    } else {
        *kOp = op0;
        *kMt = c->ati && c->mtOn;
    }
}

/* P1b (DESIGN.md "P1b"): unit 1's texture for a textured draw under ATI's tag 1012, or NULL when the draw goes with
 * unit 0 alone, which is what every application got before P1b (each reason logged once). R200_3D's multiplying unit-1
 * operations, P1g's add (kind: RvMtKind of op1, the operation drawn), and not with Decal or Highlight. Unit 0's texture
 * is marked used this frame first, so unit 1's upload can evict only textures this frame has not drawn with. */
static RvTex *MtUnit1(RvCtx *c, RvTex *t0, unsigned long op, int kind, unsigned long op1, int s1On)
{
    static const char *const kWhy[5] = {
        "the TextureOp has Decal or Highlight", "unit 1's operation (tag 1013) neither multiplies nor adds",
        "no texture is bound to unit 1 (setPtr 1018)", "unit 1's texture could not be made resident (VRAM full)",
        "stage 1 is off (1012 turned off and on again with no change to 1013, 1014, 1019, 1039 or the draw type "
        "since: R200_3D's TEX_BLEND_1_ENABLE)" };
    RvTex *t1 = c->mtTex;
    int why = -1;
    if (op & (RV_TOP_DECAL | RV_TOP_HIGHLIGHT)) why = 0;
    else if (kind == RV_MT_NONE) why = 1;
    else if (!s1On) why = 4;                    /* P1g (R4): R200_3D's blend bit for stage 1 */
    else if (!TexValid(t1, RV_TEX_MAGIC)) why = 2;
    else {
        t0->res.lastUse = S->frames;
        if (!TexResident(t1, t0)) why = 3;
    }
    if (why < 0) return t1;
    if (ONCE(12, ((UInt32)why << 16) | (UInt32)(op1 & 0xFFFF)))
        LogF("ctx %lu: tag 1012 is on, but a draw goes with texture unit 0 alone: %s (TextureOp 0x%lX, unit 1's "
             "operation 0x%lX)", (unsigned long)c->id, kWhy[why], op, op1);
    return NULL;
}

static const char *const kFpName[RV_FP_COUNT] = { "COL", "TEX", "HI", "DECAL", "LM", "LM2", "LMM2", "TEX2",
                                                   "COL_F", "TEX_F", "HI_F", "DECAL_F", "TEX2_F",       /* P1d: fog */
                                                   "TEXCA", "TEXCA_F", "LMS0", "LMA", "LMA2", "LMSA", "LMMA2",    /* P1g */
                                                   "LM_F", "LMA_F", "LM2_F", "LMA2_F" };                         /* P2c.4 */

/* everything a draw needs, written only where it differs from what the GPU holds (the batch drawn first, under the
 * state it was built for). want 1 = textured. flat2D: NV34's 2D primitive (its rule only with the prefs' RV_F_FLAT2D,
 * phase 1). vOpaque: every vertex of the
 * draw has alpha 1 or more (F6: with a fragment program and a texture that add no alpha of their own, a blend whose
 * result is then the source alone goes with blending off). key: the draw's vertices, for F9 (NULL for draws that are
 * not one vertex list of triangles). needs (P1f): ATI's per-primitive blending as the caller decided it (AtiNeeds):
 * 0 draws unblended, 1 under the blend tags, -1 as before P1f (GL contexts, RV_F_NOATIBLEND, ATI's rules off).
 * Returns the layout and the texture operation, or -1 when nothing may be drawn. */
static int Prepare(RvCtx *c, int want, int flat2D, int vOpaque, unsigned long *opOut, const RvKey *key, int needs)
{
    UInt32 tb0 = RvTB(), draw0 = c->st.drawTB, up0 = gUploadTB, blend, alpha, zcntl, zs, mask, filt = 0, filt1 = 0, cache0;
    /* the TextureOp's RAVE bits only (Modulate, Highlight, Decal, Shrink): the engine's own share the word (RV_TOP_A8,
     * ONEA, ALPHA0), and an application's raw value must not reach them (the review of P1g, finding 3) */
    unsigned long op0 = c->si[kQATag_TextureOp] & 0xFUL, op = op0, bl = c->si[kQATag_Blend];
    int lay, fp, fp0, lean = (c->features & RV_F_LEAN) != 0 && !c->glW, srcA = 0, write, force, aOne, zrSkip = 0,
        zrEnter = 0, kind = RV_MT_NONE, clKill;   /* P2c.1: a GL draw with W = 1/w takes the full layouts (glW) */
    RvTex *t = NULL, *t1 = NULL;
    char u1[120];

    /* P1f (R2): R200_3D's combiner takes Decal's arguments, then Modulate's over them (code+0xA128..0xA198; Highlight
     * only adds ks), so an ORed Modulate | Decal draws as Modulate (hardware run 21's S44). Its texel kill reads the
     * raw Decal bit (code+0xDBC4): op0 below */
    if (c->ati && !c->gl && !(c->features & RV_F_NOOPOR)) op = RvOpAti(op0);
    c->zrAdd = 0;
    c->fogDraw = 0;                             /* P1d: nothing to fog unless this draw is made ready below */
    if (!Bind(c)) return -1;
    /* P1g (R4): this draw's validation, of the type the call names (want: textured). A held triangle is validated in
     * DeferTri, a bitmap in DrawBitmap (with the context's own stage 1 and 1012), and a replayed one not at all (it
     * draws with the GPU's) */
    if (!c->replaying && !c->inBmp && !c->s1Skip) {
        RvS1 k;
        S1Of(c, &k);
        RvS1Validate(&c->s1, &k, c->mtOn, want ? RV_DRAW_TEX : RV_DRAW_COL);
    }
    if (want) {
        t = c->tex;
        if (!TexValid(t, RV_TEX_MAGIC) || !TexResident(t, NULL)) {
            c->st.texMiss++;
            want = 0;
            t = NULL;
        }
    }
    if (want) {
        fp = (op & RV_TOP_DECAL) ? RV_FP_DECAL : (op & RV_TOP_HIGHLIGHT) ? RV_FP_HI : RV_FP_TEX;
        lay = fp == RV_FP_HI ? RV_LAY_H : RV_LAY_T;
        /* P1b: UT's one pass. Under ATI's 1012 a second texture multiplies the first (R200_3D's stage 1), x2 under 1039,
         * and with Modulate under 1039 stage 0 is x2 as well; one texture with Modulate under 1039: TEX2. P1g: unit 1's
         * operation and x2 are those of the GPU's stage 1 (R4: S1Use), stage 0's x2 the draw's own; the add (R3) beside
         * the multiply */
        if (c->gl) {
            /* P2c.4 (OPENGL.md "Phase 2 resumed"): OpenGL's second unit, as GlDraw decided it (RvGlMt: multiply or add,
             * x2 or not; unit 0's environment one LM's stage 0 draws). Unit 0's texture is marked used this frame first,
             * as MtUnit1 does, so unit 1's upload cannot evict it. Not for a bitmap (glDrawPixels, glBitmap): GlDraw
             * set glTwo for its own last draw, and a bitmap is one texture (independent review, finding 2) */
            if (c->glTwo && !c->inBmp) {
                t1 = c->glu[1].tex;
                t->res.lastUse = S->frames;
                if (TexValid(t1, RV_TEX_MAGIC) && TexResident(t1, t)) {
                    kind = c->glMtKind;
                    fp = RvFpLm(0, kind, c->glMtX2);
                    lay = RV_LAY_L;
                } else {
                    t1 = NULL;
                    if (ONCE(22, 0x700))
                        LogF("ctx %lu: OpenGL: unit 1's texture could not be made resident (VRAM full): drawn with unit "
                             "0 alone", (unsigned long)c->id);
                }
            }
        } else if (c->ati && c->mtOn) {
            RvS1 s1;
            S1Use(c, &s1);
            kind = RvMtKind(s1.op, !(c->features & RV_F_NOADD1));
            t1 = MtUnit1(c, t, op, kind, s1.op, S1On(c));
            if (t1) {
                fp = RvFpLm(c->x2 && (op & RV_TOP_MODULATE), kind, s1.x2);
                lay = RV_LAY_L;
            }
        }
        if (!t1 && fp == RV_FP_TEX && c->ati && c->x2 && (op & RV_TOP_MODULATE)) fp = RV_FP_TEX2;
    } else {
        fp = RV_FP_COL;
        lay = RV_LAY_G;
    }
    /* P1d: fog (DESIGN.md "P1d"; r200_fog.md section 8). With a fog mode on, every draw but a clear goes fogged: the
     * program's fog form and its layout's, the factor in each vertex (FogPut*). Two texture units have no fog form (UT
     * never fogs): such a draw goes unfogged, said once. Alpha fog: the vertex alpha is the factor, and the vertices go
     * with alpha 1, so it neither turns blending on nor reaches the alpha test (item 6) */
    fp0 = fp;
    c->fogDraw = 0;
    /* T2: a TCL draw fogs exactly when its key's program computes the factor (the caller built the key from this same
     * fog state: GlTclFogM); RvTclKeyOK below refuses a key whose formula the layout does not match */
    if (c->tclKey ? RV_TCL_FOGM(c->tclKey) != RV_TCL_FOG_NONE : c->fog.m != RV_FOG_NONE && !(c->features & RV_F_NOFOG)) {
        int ff = RvFpFog(fp);
        if (ff < 0 && c->gl) ff = RvFpFogL(fp);     /* P2c.4: OpenGL's two units fog (layout LF); RAVE's still do not */
        if (ff >= 0) {
            fp = ff;
            lay = RvLayFog(lay);
            c->fogDraw = 1;
            /* P1f: the vertices keep their alpha in alpha fog (R200_3D's: hardware run 20, S33's fourth band); fogA1,
             * below the texel kill, says where they still go with alpha 1 (PutG, PutT) */
        } else if (ONCE(17, 0xFFFFFFUL)) {
            LogF("ctx %lu: fog is on (mode %lu), but a draw with two texture units (tag 1012) goes unfogged: this engine "
                 "fogs one texture unit only", (unsigned long)c->id, (unsigned long)c->fog.m);
        }
    }
    /* ATI's texel kill (R200_3D func_DAA0): an ARGB16 texture's alpha-0 texels are discarded unless the operation is
     * Decal or MultiTextureEnable is on (P1b: tag 1012, whether or not unit 1 then draws; audit 2(a)). Here as GREATER 0
     * on the fragment's alpha. NV34 forced that test on every RAVE blend instead (rave-9/21); for UT's masked textures,
     * which are ARGB16 and never drawn under 1012, the picture is the same. */
    /* P1g (R6): and a colour table's transparent index stored as ARGB1555 (RvTexKillAti; hardware run 22's S52). R2: a
     * bitmap's under the context's TextureOp and 1012 (KillOpMt). Decided before the bitmap's program, which it picks */
    clKill = c->ati && !(c->features & RV_F_NOCLKILL);
    {
        unsigned long kOp;
        int kMt;
        KillOpMt(c, op0, &kOp, &kMt);
        force = !c->gl && t && RvTexKillAti((int)t->pixelType, t->gf, t->alphaLevels != 0, kOp, kMt, clKill);
    }
    /* P1f: a held triangle drawn now takes the texel kill from the live op and 1012, as R200_3D's replay re-binds its
     * texture under the state of the moment (r200_deferred_triangles.md section 5) */
    if (c->replaying)
        force = !c->gl && t && RvTexKillAti((int)t->pixelType, t->gf, t->alphaLevels != 0, c->replayOp,
                                            c->ati && c->replayMt, clKill);
    /* P1g (R1, R2; DESIGN.md "P1g" 3): colour 0's alpha as R200_3D's emitters and unit-0 combiner leave it. A textured
     * draw whose TextureOp has neither Modulate nor Decal (op0, the raw ORed bits) sends the vertex's a as a packed
     * colour, which the combiner reads only for a texture without alpha (A8); with alpha it reads the texel's alone
     * (ONEA). A bitmap follows the context's op and texture (DrawBitmap), on TEXCA where R200_3D does not read the
     * bitmap's own alpha, unless the texel kill takes its alpha-0 texels (RvFpBmp). Not in alpha fog: not measured,
     * P1f's alpha fog stays */
    if (t && c->ati && !c->gl && !(c->features & RV_F_NOPKA) && !(c->fogDraw && c->fog.m == RV_FOG_ALPHA)) {
        unsigned long pka = 0;
        if (c->inBmp) {
            if (c->bmpRule) {
                if (!(c->bmpRuleOp & RV_TOP_MODULATE)) pka = c->bmpCtxA ? RV_TOP_ONEA : RV_TOP_A8;
                fp = RvFpBmp(fp, c->bmpCtxA, force);
            }
        } else if (!(op0 & (RV_TOP_MODULATE | RV_TOP_DECAL))) {
            pka = RvTexAlphaAti((int)t->pixelType, t->alphaLevels != 0) ? RV_TOP_ONEA : RV_TOP_A8;
        }
        op |= pka;
    }
    blend = RvBlendCntl(bl, c->si[kQATagGL_BlendSrc], c->si[kQATagGL_BlendDst], 0, &srcA);   /* no "2x": not ATI's */
    /* P2b: GL's blending is off while 1052 is 0, whatever 9 is; a bitmap (glDrawPixels, glBitmap through drawBitmap)
     * keeps RAVE's rule until P2d (independent review, finding 3: glBitmap's 0 bits are transparent only blended) */
    if (c->gl && !c->glBlendOn && !(t && t->rect)) blend = GlBlendCopy();
    /* P1f: alpha fog's vertices at alpha 1 as P1d sent them under RV_F_NOAFOG, and also where the alpha would only feed
     * the texel kill (an unblended draw): ATI's kill is the texel's alpha alone, ours GREATER 0 on the fragment's.
     * Under RV_F_NOATIBLEND too (a RAVE context's): blending by the tags with the fog factor as alpha would make fog a
     * translucency that neither P1d nor ATI's engine draws (independent review); P1d sent alpha 1 with that blending */
    c->fogA1 = c->fogDraw && c->fog.m == RV_FOG_ALPHA &&
               ((c->features & RV_F_NOAFOG) || (!c->gl && (c->features & RV_F_NOATIBLEND)) || (force && needs == 0));
    if (c->fogA1) vOpaque = 1;
    alpha = c->ati ? RvAlphaFuncAti(c->si[kQATag_AlphaTestFunc], c->sf[kQATag_AlphaTestRef], force, c->alphaOn)
                   : RvAlphaFunc(c->si[kQATag_AlphaTestFunc], c->sf[kQATag_AlphaTestRef], force);   /* RAVE's rule */
    write = c->si[kQATag_ZBufferMask] != RV_ZMASK_DISABLE && !(flat2D && (c->features & RV_F_FLAT2D));  /* NV34 rave-12 */
    if (c->replaying) write = 0;                /* P1f: a held triangle writes no depth (R200_3D clears Z_WRITE_ENABLE) */
    zcntl = RvZCntl(c->si[kQATag_ZFunction], c->hasZ, write, &zs);
    mask = RvChannelMask(c->si[kQATag_ChannelMask]);
    /* every fragment's alpha is exactly 1 (two units: both textures must be opaque). P1f: Decal's is 0 on ATI's engine
     * (colour 0's alpha, RV_TOP_ALPHA0 below), so never 1 */
    aOne = RvAlphaOne(fp, vOpaque, t ? t->alphaLevels == 0 && (!t1 || t1->alphaLevels == 0) : 0);
    /* P1g (R1): colour 0's alpha is not the vertex's here: A8 of 1 is 0.247, and ONEA leaves the texel's alone */
    if (op & RV_TOP_A8) aOne = 0;
    else if (op & RV_TOP_ONEA) aOne = RvAlphaOne(fp, 1, t ? t->alphaLevels == 0 && (!t1 || t1->alphaLevels == 0) : 0);
    if (fp0 == RV_FP_DECAL && needs >= 0) {
        aOne = 0;
        op |= RV_TOP_ALPHA0;
    }
    if (op & RV_TOP_A8) { c->st.drawsA8++; gInfo.drawsA8++; }           /* P1g: its rules, counted (RvInfo 11) */
    if (op & RV_TOP_ONEA) { c->st.drawsOneA++; gInfo.drawsOneA++; }
    if (t1 && kind == RV_MT_ADD && !c->gl) { c->st.drawsAdd++; gInfo.drawsAdd++; }  /* (P2c.4: GL's ADD is not R3) */
    if (force && t && (t->pixelType == RV_PIX_CL4 || t->pixelType == RV_PIX_CL8)) {
        c->st.drawsClKill++;
        gInfo.drawsClKill++;
    }
    /* P1f: ATI's per-primitive blending (r200_fog.md section 5): a primitive R200_3D would draw unblended goes with
     * blending off, whatever its blend tags say. Only Decal (alpha 0) and an alpha in [255/256, 1) look different.
     * With a partial channel mask, a copy through the blender (ONE, ZERO): blending off with one is not measured, and
     * F6 leaves such draws as they were (independent review) */
    if (needs == 0) blend = mask == RvChannelMask(0xF) ? 0 : GlBlendCopy();
    /* F6: RB3D_BLENDCNTL 0, blending off (Gallium r300's word for a disabled blend), where blending would leave the
     * source alone. The alpha test above (ATI's texel kill and gate) is decided before this: it does not depend on
     * whether the blender runs. Only with every channel written: what a partial channel mask does without the
     * destination read is not measured (nothing known draws with one), so those draws stay as they were. */
    if ((c->features & RV_F_OPAQUE) && mask == RvChannelMask(0xF) && RvBlendIsCopy(blend, aOne))
        blend = 0;
    /* F9 (DESIGN.md "F9"): a draw that repeats a remembered one of this frame, vertex for vertex, under LESS, LEQUAL or
     * EQUAL could only write the depth that is there: it goes without the write. Every other draw tells the memory
     * what it does to the depth buffer (RvZRepClass): one that may move it away from a remembered draw's depth makes
     * the memory forget everything; one that leaves its own depth or nearer over every pixel it covers, with no pixel
     * that its alpha test can reject (the test off, or every fragment's alpha exactly 1 and the test passing 1: UT's
     * forced GREATER 0), is remembered once it has gone to the GPU whole (the caller, zrAdd) */
    if (c->features & RV_F_ZREP) {
        if (key && RvZRepCanSkip(zcntl, zs) && RvZRepFind(&c->zr, key->v, key->stride, key->n, key->mode, lay, lean)) {
            zcntl &= ~R3D_Z_WRITE_ENABLE;
            zrSkip = 1;
        } else {
            int k = RvZRepClass(zcntl, zs, !(alpha & R3D_FG_ALPHA_FUNC_ENABLE) || (aOne && RvAlphaPassesOne(alpha)));
            if (k == RV_ZR_RESET) RvZRepReset(&c->zr);
            zrEnter = key && k == RV_ZR_ENTER;
        }
    }
    /* what decided it, in a traced frame: without this a log could say that F6 took few of an application's draws
     * but not whether its vertices' alpha, its textures or its blend kept them (review) */
    u1[0] = 0;
    if (t1 && c->traceLeft && c->gl)            /* P2c.4: OpenGL's unit 1 */
        (void)RvFmt(u1, (int)sizeof(u1), "; unit 1: texture %lu, alpha in its levels 0x%lX, GL env 0x%lX%s, %s%s",
                    (unsigned long)t1->id, (unsigned long)t1->alphaLevels, c->glu[1].env,
                    c->glu[1].combine ? " (combine)" : "", kind == RV_MT_ADD ? "add" : "multiply",
                    c->glMtX2 ? " x2" : "");
    else if (t1 && c->traceLeft)
        (void)RvFmt(u1, (int)sizeof(u1), "; unit 1: texture %lu, alpha in its levels 0x%lX, operation 0x%lX, min %lu mag "
                    "%lu%s", (unsigned long)t1->id, (unsigned long)t1->alphaLevels, c->mtOp, c->mtMin, c->mtMag,
                    c->x2 ? ", x2 (1039)" : "");
    TRACE(c, ("T   state: alpha 1 at every vertex %s; program %s; texture %lu, alpha in its levels 0x%lX%s; channels "
              "0x%lX; blend %lu, word 0x%08lX (%s); FG_ALPHA_FUNC 0x%lX%s; ZB_CNTL 0x%lX%s", vOpaque ? "yes" : "NO",
              kFpName[fp], t ? (unsigned long)t->id : 0UL, t ? (unsigned long)t->alphaLevels : 0UL, u1,
              (unsigned long)mask, bl,
              (unsigned long)blend, blend ? "blended" : "blending off (F6)", (unsigned long)alpha,
              (force && !(c->ati && c->alphaOn)) ? " (texel kill)" :
              (c->ati && !c->alphaOn) ? " (application's test off: tag 1024)" : "",
              (unsigned long)zcntl,
              zrSkip ? " (F9: repeats a draw of this frame, no depth write)" : zrEnter ? " (F9: remembered)" : ""));
    if (t && c->gl && !t->rect)                 /* P2b: unit 0's own GL filters and wraps (a bitmap: RAVE's, as before) */
        filt = RvGlTexFilter(c->glu[0].magF, c->glu[0].minF, c->glu[0].wrapS, c->glu[0].wrapT, t->levels);
    else if (t)
        filt = RvTexFilter0(t->rect ? RV_FILTER_FAST : c->si[kQATag_TextureFilter], c->si[kQATagGL_TextureWrapU],
                            c->si[kQATagGL_TextureWrapV], t->rect, t->levels);
    if (t1 && c->gl)                            /* P2c.4: unit 1's own GL filters and wraps, as unit 0's, its TX_ID 1 */
        filt1 = RvGlTexFilter(c->glu[1].magF, c->glu[1].minF, c->glu[1].wrapS, c->glu[1].wrapT, t1->levels) |
                (1UL << R3D_TX_ID_SHIFT);
    else if (t1)                                /* P1b: 1030/1031 once set, else the context's wrap (unit 0's) */
        filt1 = RvTexFilter1(c->mtMin, c->mtMag, (c->mtWrapSet & 1) ? c->mtWrapU : c->si[kQATagGL_TextureWrapU],
                             (c->mtWrapSet & 2) ? c->mtWrapV : c->si[kQATagGL_TextureWrapV], t1->rect);
    if (c->tclKey) {                            /* T2: a TCL draw: its layout's TCL form (the key is kept as hwLean,
                                                 * RV_TCL_KEY0 and above, past every buffer key), then the program's
                                                 * constants and the viewport (TclState) */
        if (!RvTclKeyOK(lay, c->tclKey)) return -1;
        if (lay != c->hwLay || c->tclKey != c->hwLean) {
            FlushBatch();
            if (!RvSeqTclLayout(lay, c->tclKey)) return -1;
            c->hwLay = lay;
            c->hwLean = c->tclKey;
        }
        if (!TclState(c)) return -1;
    } else if (c->vbKey) {                      /* P2d: a vertex buffer's draw: its layout's buffer form (the key is kept
                                                 * as hwLean, 2 and above: every immediate layout's check sees a change) */
        if (!RvVbKeyOK(lay, c->vbKey)) return -1;
        if (lay != c->hwLay || c->vbKey != c->hwLean) {
            FlushBatch();
            if (!RvSeqVbLayout(lay, c->vbKey)) return -1;
            c->hwLay = lay;
            c->hwLean = c->vbKey;
        }
    } else if (lay != c->hwLay || lean != c->hwLean) {
        FlushBatch();
        if (!RvSeqLayout(lay, lean)) return -1;
        c->hwLay = lay;
        c->hwLean = lean;
    }
    if (fp != c->hwFP) {
        FlushBatch();
        if (!RvSeqFP(fp)) return -1;
        c->hwFP = fp;
    }
    if (RvFpHasFog(fp) && c->fog.rgb != c->hwFog) {     /* P1d: the fog colour, constant 0 */
        FlushBatch();
        if (!RvSeqFogColor(c->fog.rgb)) return -1;
        c->hwFog = c->fog.rgb;
    }
    /* unit 0's cache region is part of its binding (P1b): half 0 beside unit 1, the whole cache alone, so a change
     * between one and two units writes unit 0 again */
    cache0 = t1 ? R3D_TX_CACHE_HALF_0 : R3D_TX_CACHE_WHOLE;
    if (t && (t != c->hwTex || t->gen != c->hwTexGen || t->vram != c->hwTexVram || filt != c->hwFilt ||
              cache0 != c->hwCache0)) {
        FlushBatch();
        if (!SeqTex(t, filt, cache0)) return -1;
        c->hwTex = t;
        c->hwTexGen = t->gen;
        c->hwTexVram = t->vram;
        c->hwFilt = filt;
        c->hwCache0 = cache0;
        c->st.texBinds++;
    }
    if (t1 && (t1 != c->hwTex1 || t1->gen != c->hwTex1Gen || t1->vram != c->hwTex1Vram || filt1 != c->hwFilt1)) {
        FlushBatch();                           /* P1b: unit 1, as unit 0 */
        if (!SeqTex1(t1, filt1)) return -1;
        c->hwTex1 = t1;
        c->hwTex1Gen = t1->gen;
        c->hwTex1Vram = t1->vram;
        c->hwFilt1 = filt1;
        c->st.texBinds++;
    }
    if (blend != c->hwBlend) { FlushBatch(); if (!RvSeqBlend(blend)) return -1; c->hwBlend = blend; }
    if (alpha != c->hwAlpha) { FlushBatch(); if (!RvSeqAlpha(alpha)) return -1; c->hwAlpha = alpha; }
    if (zcntl != c->hwZCntl || zs != c->hwZS) {
        FlushBatch();
        if (!SeqZMode(c, zcntl, zs)) return -1;         /* P1c: with ZB_BW_CNTL for a micro-tiled Z buffer */
        c->hwZCntl = zcntl;
        c->hwZS = zs;
    }
    if (mask != c->hwMask) { FlushBatch(); if (!RvSeqMask(mask)) return -1; c->hwMask = mask; }
    {   /* P2c.4: polygon offset, OpenGL's for fill (GlDraw read it from the GL state block); off for every other draw,
         * a GL context's bitmaps included (GL offsets polygons only; glPolyOn is GlDraw's last: review, finding 2) */
        int po = c->gl && c->glPolyOn && !c->inBmp, k, same = 1;
        for (k = 0; k < 4; k++) if (c->glPoly[k] != c->hwPoly[k]) same = 0;
        if (po != c->hwPolyOn || (po && !same)) {
            FlushBatch();
            if (!RvSeqPolyOffset(po, c->glPoly)) return -1;
            S->polyMaybe = (UInt32)po;          /* (the shared block: what the next context to take the GPU finds) */
            c->hwPolyOn = po;
            if (po) for (k = 0; k < 4; k++) c->hwPoly[k] = c->glPoly[k];
        }
    }
    /* P2d: culling and shading, a buffer draw's (the SU culls and the GA shades flat: its vertices never reach the CPU)
     * or the 3D init's for every other draw (culled and made flat on the CPU: RvGlCull, RvGlFlat); dithering by
     * R200_3D's OpenGL rule (RvGlDitherCtl: GL_DITHER, no NoDither, a 16-bit buffer), none for RAVE's contexts (ATI
     * dithers those too, but no RAVE title has shown it: OPENGL.md "P2d as designed", 8). T2: a TCL draw's are its
     * caller's, as a buffer draw's (the CPU never sees a TCL vertex's window position, so the SU culls) */
    if (!P2dState(c, (c->vbKey || c->tclKey) ? c->vbCull : R3D_FACE_NEG,
                  (c->vbKey || c->tclKey) ? c->vbColCtl : R3D_GA_GOURAUD_ALL,
                  c->gl ? RvGlDitherCtl(c->glDither, (c->flags & (UInt32)kQAContext_NoDither) != 0, c->bpp,
                                        (c->features & RV_F_NODITHER) != 0) : 0UL))
        return -1;
    if (c->gl && GlScissorSync(c) <= 0) return -1;     /* P2b: GL's scissor (none inside it: nothing to draw) */
    c->pxClass = RvPxClass(blend, zcntl);       /* what the triangles that follow do to the buffers (Sent) */
    if (t) t->res.lastUse = S->frames;
    if (t1) t1->res.lastUse = S->frames;
    c->zrAdd = zrEnter;                         /* F9: only a draw that is about to go (the state above is set) */
    if (zrSkip) { c->st.zSkipped++; gInfo.zSkipped++; }
    *opOut = op;
    c->st.stateTB += (RvTB() - tb0) - (c->st.drawTB - draw0) - (gUploadTB - up0);   /* the categories do not overlap */
    return lay;
}

static UInt32 FBitsOf(float f)
{
    union { float f; UInt32 u; } x;
    x.f = f;
    return x.u;
}

/* P1c (F11): may this context clear its depth through the Z mask now? Its Z buffer micro-tiled with a Z mask the RAM
 * holds, F11 among its paths, the frame through the ring (the clear is a packet), and the Z mask nobody's or its own */
static int ZmCanClear(const RvCtx *c)
{
    if (!c->zTiled || !c->zmDwords || !(c->features & RV_F_HYPERZ) || !RvHwRingOn()) return 0;
    return S->zmOwner == 0 || S->zmOwner == c->id;
}

static UInt32 gZmLogged = 0;

/* the depth clear by the Z mask: the context takes it if it is free (its registers then written by Bind), and every
 * block's mask goes to 0, so each depth reads as the clear value until it is written. Compression is on from here
 * (zmInUse; the next draw's Z mode writes ZB_BW_CNTL). False if the packet could not go (the ring went off: a sleep),
 * and the caller draws the clear */
static Boolean ZmClear(RvCtx *c, float depth)
{
    UInt32 cv = RvZClearValue(depth);
    if (S->zmOwner != c->id) {
        S->zmOwner = c->id;
        S->zmOwnerHi = gPSN.highLongOfPSN;
        S->zmOwnerLo = gPSN.lowLongOfPSN;
        c->zmInUse = 0;
        c->hwValid = 0;                         /* Bind writes its Z buffer again, with the Z mask's registers */
        LogF("ctx %lu: holds the Z mask (F11): %lu dword(s) of %lu, pitch %lu px; its depth clears go by 3D_CLEAR_ZMASK",
             (unsigned long)c->id, (unsigned long)c->zmDwords, (unsigned long)RV_ZMASK_RAM_DWORDS,
             (unsigned long)c->zmPitch);
    }
    if (!Bind(c)) return false;
    FlushBatch();
    if (!RvSeqZMaskClear(c->zmDwords, cv)) return false;
    c->zmInUse = 1;
    c->zmClear = cv;
    c->hwZCntl = c->hwZS = 0xFFFFFFFFUL;        /* the next draw's Z mode writes ZB_BW_CNTL with compression on */
    S->zmClears++;
    c->st.clearsZMask++;
    gInfo.clearsZMask++;
    if (LOUD && gZmLogged < 4) {
        gZmLogged++;
        LogF("ctx %lu: depth clear by the Z mask: ZB_DEPTHCLEARVALUE 0x%08lX (depth %ld/1000), %lu dword(s) (this boot: "
             "%lu)", (unsigned long)c->id, (unsigned long)cv, (long)(depth * 1000.0f), (unsigned long)c->zmDwords,
             (unsigned long)S->zmClears);
    }
    return true;
}

/* a quad over the whole back buffer in the background colour and depth: the clears (3D Test v2's, ZFUNC ALWAYS).
 * F7: a buffer that is still as its last clear in this frame left it, at the same value, is not cleared again (UT
 * clears Z itself straight after RenderStart has). F6: the quad goes with blending off: its factors were ONE, ZERO.
 * Returns the buffers it left out (RV_CLR bits: 1 colour, 2 depth), for the trace. */
static int ClearBuffers(RvCtx *c, int color, int depth)
{
    UInt32 zs = 0, zcntl = 0, tb0 = RvTB(), draw0 = c->st.drawTB, sent0, *d;
    UInt32 cv[4], zv[4];
    RvVG col;
    int lean = (c->features & RV_F_LEAN) != 0, dw = RvLayDwords(RV_LAY_G, lean), skipped = 0;
    if (!depth || !c->hasZ) depth = 0;
    if (depth) RvZRepReset(&c->zr);             /* F9: the depth buffer goes back to the clear value (or is there) */
    cv[0] = FBitsOf(c->sf[kQATag_ColorBG_r]);
    cv[1] = FBitsOf(c->sf[kQATag_ColorBG_g]);
    cv[2] = FBitsOf(c->sf[kQATag_ColorBG_b]);
    cv[3] = FBitsOf(c->sf[kQATag_ColorBG_a]);
    zv[0] = FBitsOf(c->sf[kQATagGL_DepthBG]);
    zv[1] = zv[2] = zv[3] = 0;
    if (c->features & RV_F_CLEARS) {
        if (color && RvClearSkip(&c->clr, c->frames, c->inFrame, RV_CLR_COLOR, cv)) { color = 0; skipped |= 1; }
        if (depth && RvClearSkip(&c->clr, c->frames, c->inFrame, RV_CLR_DEPTH, zv)) { depth = 0; skipped |= 2; }
        if (skipped) {
            c->st.clearsSkipped += (UInt32)((skipped & 1) + (skipped >> 1));
            gInfo.clearsSkipped += (UInt32)((skipped & 1) + (skipped >> 1));
        }
    }
    if (!color && !depth) return skipped;
    /* P1c (F11): the depth through the Z mask; a colour clear asked with it is still the quad, depth left alone */
    if (depth && ZmCanClear(c) && ZmClear(c, c->sf[kQATagGL_DepthBG])) {
        RvClearDone(&c->clr, c->frames, RV_CLR_DEPTH, zv);
        c->st.clearsDepth++;
        gInfo.clearsDepth++;
        depth = 0;
        if (!color) {
            c->st.clearTB += (RvTB() - tb0) - (c->st.drawTB - draw0);
            return skipped;
        }
    }
    if (!Bind(c)) return skipped;
    FlushBatch();
    if (c->hwLay != RV_LAY_G || c->hwLean != lean) {
        if (!RvSeqLayout(RV_LAY_G, lean)) return skipped;
        c->hwLay = RV_LAY_G;
        c->hwLean = lean;
    }
    if (c->hwFP != RV_FP_COL) { if (!RvSeqFP(RV_FP_COL)) return skipped; c->hwFP = RV_FP_COL; }
    if (depth) zcntl = RvZCntl(kQAZFunction_True, 1, 1, &zs);
    if (!RvSeqBlend((c->features & RV_F_OPAQUE) ? 0 : R3D_ALPHA_BLEND_ENABLE | R3D_READ_ENABLE |
                    (R3D_BLEND_GL_ONE << R3D_SRC_BLEND_SHIFT) | (R3D_BLEND_GL_ZERO << R3D_DST_BLEND_SHIFT)) ||
        !RvSeqAlpha(0) || !SeqZMode(c, zcntl, zs) || !RvSeqMask(color ? RvChannelMask(0xF) : 0) ||
        (depth && !PolyOffsetOff(c)) ||         /* P2c.4: never an offset depth clear */
        !P2dState(c, R3D_FACE_NEG, R3D_GA_GOURAUD_ALL, 0))      /* P2d: never culled or dithered (ATI's clears) */
        return skipped;
    if (depth && c->hwZBw && c->hwZBw != 0xFFFFFFFFUL) gInfo.clearsZQuadHz++;    /* P1c: a drawn depth clear, compressed */
    c->hwBlend = c->hwAlpha = c->hwZCntl = c->hwZS = c->hwMask = 0xFFFFFFFFUL;    /* the app's state goes back next */
    col.x = col.y = 0.0f;
    col.z = c->sf[kQATagGL_DepthBG];
    col.invW = 1.0f;
    col.r = c->sf[kQATag_ColorBG_r];
    col.g = c->sf[kQATag_ColorBG_g];
    col.b = c->sf[kQATag_ColorBG_b];
    col.a = c->sf[kQATag_ColorBG_a];
    d = BatchRoom(c, dw, 6);
    (void)RvPutQuadG(d, 0.0f, 0.0f, (float)c->w, (float)c->h, c->sf[kQATagGL_DepthBG], &col, lean);
    BatchCommit(6, 6 * (UInt32)dw);
    sent0 = gInfo.draws;
    FlushBatch();
    if (gInfo.draws != sent0) {                 /* the quad went (FlushBatch counts only a draw it sent): the buffers
                                                 * cleared hold these values until a triangle is sent (Sent) */
        if (color) { RvClearDone(&c->clr, c->frames, RV_CLR_COLOR, cv); c->st.clearsColor++; gInfo.clearsColor++; }
        if (depth) { RvClearDone(&c->clr, c->frames, RV_CLR_DEPTH, zv); c->st.clearsDepth++; gInfo.clearsDepth++; }
    }
    c->st.clearTB += (RvTB() - tb0) - (c->st.drawTB - draw0);
    return skipped;
}

/* ---- the swap: the back buffer to the screen, one 2D copy per rectangle of the clip region -------------------- */
static UInt32 gSwapNoted = 0;

static void SwapNote(const char *why)
{
    if (gSwapNoted < 8) { gSwapNoted++; LogF("no swap: %s", why); }
}

/* QD Accel 1.0b2's gate (GpuCopies): the engine idle, then the registers behind the two pitch/offsets read back, and
 * the copy goes only if they hold the back buffer (source) and the screen (destination). A mismatch means the writes
 * are not landing or something else is writing the 2D state: nothing is copied and the engine goes off (review 5). */
static Boolean SwapGate(const RvCtx *c)
{
    UInt32 so, sp, dof, dp, wantSP = c->backPitchPx * (UInt32)(c->bpp / 8);
    char why[200];
    if (!RvWaitIdle()) return false;
    so = Rd2DOff(R2D_SRC_OFFSET);
    sp = RR(R2D_SRC_PITCH) & 0x3FFFUL;
    dof = Rd2DOff(R2D_DST_OFFSET);
    dp = RR(R2D_DST_PITCH) & 0x3FFFUL;
    if ((so == c->back && sp == wantSP && dof == gSurf.gpu && dp == gSurf.rowBytes) || S->dryRun) return true;
    RvFmt(why, sizeof(why), "SWAP GATE: the 2D engine holds source 0x%08lX pitch %lu, destination 0x%08lX pitch %lu; "
          "written: back buffer 0x%08lX pitch %lu, screen 0x%08lX pitch %lu; nothing copied", (unsigned long)so,
          (unsigned long)sp, (unsigned long)dof, (unsigned long)dp, (unsigned long)c->back, (unsigned long)wantSP,
          (unsigned long)gSurf.gpu, (unsigned long)gSurf.rowBytes);
    EngineOff(why);
    return false;
}

/* F8's gate is read after the copy (FlightTail), and whether the 2D engine still holds the copy's pitch/offsets once a
 * copy is done had never been read on this card: SwapGate and QD Accel read them after writing them, before copying.
 * Read here too, where the CPU waited for the copy (RvFinish2D: idle, the destination cache flushed), and counted, so
 * that R3xx RAVE Test's waited scenes answer it before its F8 block runs (review 4). Not judged; not in a dry run (its
 * registers do not split the pitch/offsets) */
static UInt32 gGateWaitLogged = 0;

static void GateAfterWaited(const RvCtx *c)
{
    UInt32 so, sp, dof, dp, wantSP = c->backPitchPx * (UInt32)(c->bpp / 8);
    Boolean same;
    if (S->dryRun) return;
    so = Rd2DOff(R2D_SRC_OFFSET);
    sp = RR(R2D_SRC_PITCH) & 0x3FFFUL;
    dof = Rd2DOff(R2D_DST_OFFSET);
    dp = RR(R2D_DST_PITCH) & 0x3FFFUL;
    same = so == c->back && sp == wantSP && dof == gSurf.gpu && dp == gSurf.rowBytes;
    if (same) gInfo.gateWaitSame++;
    else gInfo.gateWaitDiffer++;
    if (gGateWaitLogged < 4 && (!same || gInfo.gateWaitSame == 1)) {
        gGateWaitLogged++;
        LogF("the 2D engine after a copy the CPU waited for: source 0x%08lX pitch %lu, destination 0x%08lX pitch %lu; the "
             "copy set back buffer 0x%08lX pitch %lu, screen 0x%08lX pitch %lu: %s (this boot: %lu the same, %lu not)",
             (unsigned long)so, (unsigned long)sp, (unsigned long)dof, (unsigned long)dp, (unsigned long)c->back,
             (unsigned long)wantSP, (unsigned long)gSurf.gpu, (unsigned long)gSurf.rowBytes, same ?
             "the same, so F8's gate read after a queued copy can judge" : "NOT the same: a copy changes them on this "
             "card, so F8's gate read after a queued copy will find them changed and turn F8 off",
             (unsigned long)gInfo.gateWaitSame, (unsigned long)gInfo.gateWaitDiffer);
    }
}

/* ==== P1c: the page flip (fast path F10; DESIGN.md "P1c") =========================================================
 * A context that may flip (flipCap: created full screen under F10) and asks to (ATI's tag 1054) draws its frames into
 * the screen and its back buffer by turns, and each frame's end moves CRTC1 to the buffer just drawn (ATI's func_4B140)
 * instead of copying the back buffer to the screen. RenderStart picks the buffer CRTC1 does not show, after the last
 * flip is taken (FlipFrame); leaving puts the screen back (FlipPutBack). The flip's state is the boot's (S->flip): any
 * engine copy that finds its process gone, or the engine going off, puts the screen back. */

#define kFlipLatchUs 50000UL                    /* the longest wait for CRTC_OFFSET to take a flip: 3 frames at 60 Hz */

static UInt32 gFlipLogged = 0, gFlipNoted = 0;

static void FlipNote(const RvCtx *c, const char *why)
{
    if (gFlipNoted < 8) {
        gFlipNoted++;
        LogF("ctx %lu: no page flip: %s; its frames are copied to the screen", (unsigned long)c->id, why);
    }
}

/* until CRTC_OFFSET has taken what was written (its PENDING bit clear), at most kFlipLatchUs. Returns the microseconds
 * waited, or kFlipLatchUs + 1 if it never took it; *seen: PENDING was read set at least once (else it was taken before
 * the first read, or this chip does not report it) */
static UInt32 FlipLatch(int *seen)
{
    AbsoluteTime t0 = UpTime();
    UInt32 us;
    *seen = 0;
    for (;;) {
        UInt32 v = RR(R_CRTC_OFFSET);
        us = RvElapsedUs(t0);
        if (!(v & CRTC_OFFSET_PENDING)) return us;
        *seen = 1;
        if (us > kFlipLatchUs) return kFlipLatchUs + 1;
    }
}

static void FlipCountWait(RvCtx *c, UInt32 us, int seen)
{
    if (!seen) S->flip.unseen++;
    if (us > S->flip.latchMaxUs) S->flip.latchMaxUs = us;
    if (us > gInfo.flipWaitMaxUs) gInfo.flipWaitMaxUs = us;
    gInfo.flipWaits++;
    if (c) c->st.flipWaitUs += us;
}

/* the back buffer's last frame to the screen before CRTC1 goes back to it: one 2D copy of the whole screen, both tiled
 * as the screen is, waited for (RvFinish2D). Task level, the engine on, the ring empty. First the 3D side closed and
 * its cache flushed (RvSeqFinish3D: an open draw would keep the wait busy for ever, and the frame must be in memory
 * before the 2D engine reads it) */
static Boolean FlipCopyBack(void)
{
    RvFlip *f = &S->flip;
    UInt32 spo = RvPitchOffset(f->back, f->pitch) | (f->tiled ? R2D_SRC_TILE_MACRO : 0);
    UInt32 dpo = RvPitchOffset(f->front, f->pitch) | (f->tiled ? R2D_DST_TILE_MACRO : 0);
    if (!RvSeqFinish3D() || !RvWaitIdle()) return false;
    if (!RvSeqCopySetup(spo, dpo, f->type)) return false;
    if (!RvSeqCopyRect(0, 0, 0, 0, (int)f->width, (int)f->height)) return false;
    return RvFinish2D();
}

/* The screen back, the flip over: if CRTC1 shows the back buffer, its frame is first copied to the screen (copy: the
 * GPU usable; not from EngineOff or for a process that is gone), then CRTC_OFFSET goes to the screen; CRTC_OFFSET_CNTL
 * as found if it still holds the flip's. If CRTC1 shows neither (the display driver moved it: a display change, a
 * wake), neither register is touched: they are the driver's now. MMIO: the CRTC's registers are not the GUI engine's,
 * so this works with the engine wedged */
static void FlipPutBack(int copy, const char *why)
{
    RvFlip *f;
    UInt32 v, us = 0, pre;
    int shown, seen = 0, preSeen = 0, copied = 0, cntl = 0;
    char pend[64];
    if (!S || !S->flip.on) return;
    f = &S->flip;
    f->on = 0;                                  /* first: a failure below must not bring anyone back here */
    /* the last flip written is taken first (P1c review 1). RvFlipShown reads the offset without its PENDING bit, so a
     * flip to the screen written and not yet taken (VSync on: until the vertical blank) would read as the screen shown:
     * CRTC_OFFSET_CNTL would go back under a pending update, and the back buffer be freed with CRTC1 still scanning it.
     * ATI's leave ends the same way: func_4BBE0 calls func_4B140, whose stream holds at WAIT_UNTIL CRTC_PFLIP */
    pre = FlipLatch(&preSeen);
    pend[0] = 0;
    if (preSeen && pre > kFlipLatchUs) RvFmt(pend, (int)sizeof(pend), "; a flip STILL pending after 50 ms");
    else if (preSeen) RvFmt(pend, (int)sizeof(pend), "; the last flip pending, taken after %lu us", (unsigned long)pre);
    v = RR(R_CRTC_OFFSET);
    shown = RvFlipShown(v, f->front, f->back);
    if (shown == 2) {
        if (copy && RvEngineOn() && !RvHwRingOn()) copied = FlipCopyBack();
        WR(R_CRTC_OFFSET, f->front);
        WR(R_CRTC_OFFSET, f->front);
        WR(R_CRTC_OFFSET, f->front);
        us = FlipLatch(&seen);
    }
    if (!shown) f->outside++;
    if (RR(R_CRTC_OFFSET_CNTL) == f->cntlOurs) { WR(R_CRTC_OFFSET_CNTL, f->cntlOrig); cntl = 1; }
    f->leaves++;
    gInfo.flipLeaves++;
    if (copied) { f->restores++; gInfo.flipRestores++; }
    LogF("page flip ends (ctx %lu: %s%s): CRTC1 showed %s%s; CRTC_OFFSET 0x%08lX now%s; CRTC_OFFSET_CNTL %s 0x%08lX; "
         "this boot: %lu flip(s), the longest wait for one %lu us, %lu never read pending", (unsigned long)f->ctx, why,
         pend, shown == 1 ? "the screen" : shown == 2 ? "the back buffer" : "neither buffer (the display driver moved it)",
         shown == 2 ? (copied ? ", its last frame copied to the screen" : ", its last frame NOT copied (the screen shows "
                       "the frame before)") : "", (unsigned long)RR(R_CRTC_OFFSET),
         shown == 2 ? (us > kFlipLatchUs ? " (NOT taken within 50 ms)" : " (taken)") : "", cntl ? "put back to" :
         "left as the driver has it,", (unsigned long)RR(R_CRTC_OFFSET_CNTL), (unsigned long)f->flips,
         (unsigned long)f->latchMaxUs, (unsigned long)f->unseen);
}

/* F10 off until restart: CRTC_OFFSET did not take a flip, so which buffer CRTC1 shows cannot be known */
static void FlipFail(RvCtx *c, const char *why)
{
    if (!S->flip.failed) {
        S->flip.failed = 1;
        RvFmt(S->flip.why, (int)sizeof(S->flip.why), "%s", why);
        LogF("PAGE FLIP OFF until restart: %s", why);
    }
    FlipPutBack(0, why);
    if (c) { c->tgt = c->back; c->tgtTiled = 0; c->hwValid = 0; }
}

/* the context gives the flip up: the screen back first (its last frame copied if the back buffer is shown) */
static void FlipLeave(RvCtx *c, int copy, const char *why)
{
    if (!S || !S->flip.on || S->flip.ctx != c->id) return;
    FlipPutBack(copy, why);
    c->tgt = c->back;
    c->tgtTiled = 0;
    c->hwValid = 0;                             /* Bind writes the target again */
}

/* the screen as the flip began: the same VRAM, pitch, size, depth and tiling; DISPLAY_BASE_ADDR VRAM's GPU address
 * (S->fbBase: 0 on the MDD, 0xB8000000 on the AlBook, where Apple's driver sets it so), so that CRTC_OFFSET, relative
 * to it, is the VRAM offset the flip writes; CRTC2 off (a second CRTC showing the screen would not flip with it: ATI
 * flips one CRTC), and a tiled scanout's origin 0 (R300_CRTC_TILE_X0_Y0) */
static const char *FlipScreenWhy(const RvCtx *c)
{
    PixMapPtr pm = *(**c->gd).gdPMap;
    if (!EnsureSurface(pm)) return gSurf.why ? gSurf.why : "the screen cannot be drawn by the engine";
    if (RR(R_DISPLAY_BASE_ADDR) != S->fbBase) return "DISPLAY_BASE_ADDR is not VRAM's GPU address (MC_FB's start)";
    if (RR(R_CRTC2_GEN_CNTL) & CRTC2_EN) return "CRTC2 is on (mirroring or a second display): ATI flips one CRTC";
    if (gSurf.tiled && RR(R_CRTC_TILE_X0_Y0) != 0) return "the tiled scanout's origin (CRTC_TILE_X0_Y0) is not 0";
    if (S->flip.on && (gSurf.gpu != S->flip.front || gSurf.rowBytes != S->flip.pitch || (UInt32)gSurf.width !=
        S->flip.width || (UInt32)gSurf.height != S->flip.height || (UInt32)gSurf.bpp != S->flip.bpp ||
        (UInt32)gSurf.tiled != S->flip.tiled))
        return "the screen changed";
    return NULL;
}

/* the flip begins for this context: CRTC1 must show the screen, taken; CRTC_OFFSET_CNTL gets ATI's flip bits */
static Boolean FlipBegin(RvCtx *c)
{
    UInt32 found, cntl, v;
    const char *why = FlipScreenWhy(c);
    if (!why && gSurf.rowBytes != c->backPitchPx * (UInt32)(c->bpp / 8)) why = "the screen's pitch is not the back buffer's";
    v = RR(R_CRTC_OFFSET);
    if (!why && (v & CRTC_OFFSET_PENDING)) why = "CRTC_OFFSET reads pending (another flip not yet taken)";
    if (!why && RvFlipShown(v, gSurf.gpu, c->back) != 1) why = "CRTC1 does not show the screen";
    if (why) { FlipNote(c, why); return false; }
    found = RR(R_CRTC_OFFSET_CNTL);
    cntl = RvFlipCntl(found, c->vsync);
    WR(R_CRTC_OFFSET_CNTL, cntl);
    S->flip.on = 1;
    S->flip.ctx = c->id;
    S->flip.by = gInfo.me;
    S->flip.ownerHi = gPSN.highLongOfPSN;
    S->flip.ownerLo = gPSN.lowLongOfPSN;
    S->flip.front = gSurf.gpu;
    S->flip.back = c->back;
    S->flip.pitch = gSurf.rowBytes;
    S->flip.width = (UInt32)gSurf.width;
    S->flip.height = (UInt32)gSurf.height;
    S->flip.bpp = (UInt32)gSurf.bpp;
    S->flip.type = (UInt32)gSurf.type;
    S->flip.tiled = (UInt32)gSurf.tiled;
    S->flip.cntlOrig = found;
    S->flip.cntlOurs = cntl;
    S->flip.enters++;
    gInfo.flipEnters++;
    LogF("ctx %lu: page flip begins (F10, tag 1054): CRTC1 between the screen 0x%08lX and its back buffer 0x%08lX, "
         "%lux%lu at %lu bpp, pitch %lu, %s; CRTC_OFFSET_CNTL 0x%08lX -> 0x%08lX (GUI_TRIG_OFFSET_LEFT_EN, OFFSET_FLIP_CNTL "
         "%s: VSync %s, tag 1053)%s", (unsigned long)c->id, (unsigned long)S->flip.front, (unsigned long)S->flip.back,
         (unsigned long)S->flip.width, (unsigned long)S->flip.height, (unsigned long)S->flip.bpp,
         (unsigned long)S->flip.pitch, S->flip.tiled ? "macro tiled" : "linear", (unsigned long)found,
         (unsigned long)cntl, c->vsync ? "0" : "1", c->vsync ? "on" : "off", S->dryRun ? " (DRY RUN: simulated)" : "");
    return true;
}

/* RenderStart (the GPU idle: RingOff has waited): the buffer this frame draws into. A context that may and asks to
 * flip begins, or goes on: the last flip waited for until CRTC_OFFSET has taken it (so nothing draws into a buffer
 * still shown), then the frame drawn into the buffer CRTC1 does not show. A change of tag 1053 rewrites
 * OFFSET_FLIP_CNTL. A context that stops asking, or a screen found changed, ends it */
static void FlipFrame(RvCtx *c)
{
    int scaled = c->scale && !(c->features & RV_F_NOSCALE), shown, seen;   /* P1d: never while ATI's scaled present */
    int want = (c->features & RV_F_FLIP) && c->flipCap && c->pageFlip && !S->flip.failed && !scaled;   /* is on */
    UInt32 us, v, tb0;
    const char *why;
    if (S->flip.on && S->flip.ctx == c->id) {
        tb0 = RvTB();
        us = FlipLatch(&seen);
        c->st.swapTB += RvTB() - tb0;           /* the swap's time: the wait has only moved */
        if (us > kFlipLatchUs) { FlipFail(c, "CRTC_OFFSET did not take a flip within 50 ms"); return; }
        FlipCountWait(c, us, seen);
        v = RR(R_CRTC_OFFSET);
        shown = RvFlipShown(v, S->flip.front, S->flip.back);
        why = FlipScreenWhy(c);
        if (!shown) {
            FlipLeave(c, 0, "CRTC1 shows neither buffer: the display was changed");
        } else if (why) {
            FlipLeave(c, 0, why);
        } else if (!want) {
            FlipLeave(c, 1, scaled ? "ATI's scaled present (1043) is on: R200_3D never flips a scaled context" :
                            c->pageFlip ? "F10 is no longer among its paths" : "tag 1054 is 0");
        } else {
            UInt32 cn = RR(R_CRTC_OFFSET_CNTL), ours = RvFlipCntl(S->flip.cntlOrig, c->vsync);
            if (cn != S->flip.cntlOurs) {
                FlipLeave(c, 1, "CRTC_OFFSET_CNTL was rewritten by someone else");
            } else {
                if (ours != cn) {               /* tag 1053 changed: OFFSET_FLIP_CNTL follows it */
                    WR(R_CRTC_OFFSET_CNTL, ours);
                    S->flip.cntlOurs = ours;
                    LogF("ctx %lu: VSync %s (tag 1053): CRTC_OFFSET_CNTL 0x%08lX", (unsigned long)c->id,
                         c->vsync ? "on" : "off", (unsigned long)ours);
                }
                c->tgt = shown == 1 ? S->flip.back : S->flip.front;
                c->tgtTiled = (int)S->flip.tiled;
                return;
            }
        }
    } else if (want) {
        if (S->flip.on) FlipNote(c, "another context flips the screen");
        else if (FlipBegin(c)) {
            c->tgt = S->flip.back;
            c->tgtTiled = (int)S->flip.tiled;
            return;
        }
    }
    c->tgt = c->back;
    c->tgtTiled = 0;
}

/* the frame's end, flipping: CRTC1 to the buffer just drawn, behind the frame in the stream (RvSeqFlip). With F8 it is
 * queued and the next frame's start waits for it to be taken (FlipFrame); without, the CPU waits here. With the ring
 * off the CPU first waits for the frame itself: a CRTC register write is not held behind the GUI FIFO */
static Boolean SwapFlip(RvCtx *c, int queue, int *queued)
{
    UInt32 us;
    int seen;
    if (!RvHwRingOn() && !RvWaitIdle()) return false;
    if (!RvSeqFlip(c->tgt)) return false;
    S->flip.flips++;
    c->st.flips++;
    gInfo.flips++;
    if (queue) {
        FlightQueue(2, c->tgt, 0, 0, 0);
        if (queued) *queued = 1;
        return true;
    }
    if (!RvWaitIdle()) return false;
    RvHdpInvalidate();                          /* the frame went into VRAM the CPU reads (the screen, every other one):
                                                 * as RvFinish2D and FlightTail do (P1c review 7) */
    us = FlipLatch(&seen);
    if (us > kFlipLatchUs) { FlipFail(c, "CRTC_OFFSET did not take a flip within 50 ms"); return true; }
    FlipCountWait(c, us, seen);
    if (LOUD && gFlipLogged < 6) {
        gFlipLogged++;
        LogF("ctx %lu: flip %lu: CRTC_OFFSET 0x%08lX taken after %lu us%s", (unsigned long)c->id,
             (unsigned long)S->flip.flips, (unsigned long)c->tgt, (unsigned long)us,
             seen ? "" : " (never read pending)");
    }
    return true;
}

/* P1d: a frame shown under ATI's 1043 (r200_scaled_presentation.md, "What our engine must do" 8): the back buffer as
 * texture 0 (its own format, TXPITCH, linear, bilinear both ways, clamped at its edges, one level) stretched by the 3D
 * engine onto the destination 1044-1047 on the screen, in one quad scissored to it (ATI's 1044-1047 set its one clip
 * rectangle to the whole destination), with the TEX program on white (the texel as it is), no blending, Z or alpha
 * test. The source is RenderEnd's modified rect clamped to the context, or all of it, stretched over the whole
 * destination as ATI does. The quad converts depth: the back buffer's format in, the screen's out. Swap has finished
 * the frame (its draws closed, the 3D colour cache flushed into the back buffer, the GPU held until 3D is idle) before
 * the texture is read; after the quad the same, then the CPU waits and the HDP read buffer is invalidated (the screen
 * is VRAM the CPU reads), as after a copy. Never queued (F8): the frame waits. The context's own state goes back at
 * its next draw (HwForget: Bind and Prepare write it all again). Not done: ATI dithers this quad unless the context
 * has kQAContext_NoDither (this engine dithers nothing), and its VSync wait (1053) before it */
static Boolean SwapScaled(RvCtx *c, const TQARect *mod)
{
    static const int kTri[6] = { 0, 1, 2, 0, 2, 3 };
    PixMapPtr pm = *(**c->gd).gdPMap;
    int src[4], dst[4], i;
    float q[4][4];
    RvVT v[4];
    UInt32 d[6 * 12], *p = d, cfmt;
    if (!EnsureSurface(pm)) { SwapNote(gSurf.why); return RvWaitIdle(); }
    if (!RvScaleSource(mod != NULL, mod ? mod->left : 0, mod ? mod->right : 0, mod ? mod->top : 0, mod ? mod->bottom : 0,
                       c->w, c->h, src))
        return RvWaitIdle();                    /* nothing modified: nothing to show */
    dst[0] = (int)c->dst[0];                    /* 1044 left, 1046 top, 1045 right, 1047 bottom */
    dst[1] = (int)c->dst[2];
    dst[2] = (int)c->dst[1];
    dst[3] = (int)c->dst[3];
    if (dst[2] > gSurf.width) dst[2] = gSurf.width;      /* (clamped at the call; the screen may have changed since) */
    if (dst[3] > gSurf.height) dst[3] = gSurf.height;
    if (dst[2] <= dst[0] || dst[3] <= dst[1]) {
        if (ONCE(21, (c->id << 4) | 1))
            LogF("ctx %lu: scaled present: the destination (1044-1047) %d,%d-%d,%d holds no pixel of the %dx%d screen: "
                 "nothing shown", (unsigned long)c->id, dst[0], dst[1], dst[2], dst[3], gSurf.width, gSurf.height);
        return RvWaitIdle();
    }
    RvScaleQuad(src, dst, c->w, c->h, q);
    memset(v, 0, sizeof(v));
    for (i = 0; i < 4; i++) {
        v[i].x = q[i][0];
        v[i].y = q[i][1];
        v[i].invW = 1.0f;
        v[i].r = v[i].g = v[i].b = v[i].a = 1.0f;
        v[i].uOverW = q[i][2];
        v[i].vOverW = q[i][3];
    }
    for (i = 0; i < 6; i++) p = RvPutT(p, &v[kTri[i]], 0, 0);     /* proven T, TextureOp None: colour (1, 1, 1, 1) */
    cfmt = (gSurf.bpp == 32 ? R3D_COLORFORMAT_ARGB8888 : R3D_COLORFORMAT_ARGB1555) |
           (gSurf.tiled ? R3D_COLOR_TILE_ENABLE : 0);
    if (!gInit3D) {                             /* a QASwapBuffers before this process's first frame: the whole 3D state
                                                 * first, as Bind writes it (never the card's power-up state) */
        if (!RvSeqInit3D()) return false;
        gInit3D = true;
        S->zmBw = 0;                            /* (RvSeqInit3D wrote ZB_BW_CNTL 0) */
        S->polyMaybe = 0;                       /* (and polygon offset's enable 0: P2c.4) */
        S->p2dMaybe = 0;                        /* (and culling off, Gouraud, no dithering: P2d) */
    }
    HwForget(c);                                /* from here the GPU no longer holds this context's state */
    S->gpuOwner = 0;
    if (!RvSeqTarget(gSurf.gpu, gSurf.rowBytes / (UInt32)gSurf.cpp, cfmt, gSurf.width, gSurf.height) ||
        !RvSeqScissor(dst[0], dst[1], dst[2], dst[3]) || !RvSeqLayout(RV_LAY_T, 0) || !RvSeqFP(RV_FP_TEX) ||
        !RvSeqTexture(c->back, RvTexFormat0((UInt32)c->w, (UInt32)c->h, 1, 1),
                      RvTexFormat1(c->bpp == 32 ? RV_GF_8888 : RV_GF_1555) | R3D_TX_CACHE_WHOLE, c->backPitchPx - 1,
                      RvTexFilter0(RV_FILTER_MID, RV_GL_CLAMP, RV_GL_CLAMP, 0, 1)) ||
        !RvSeqBlend(0) || !RvSeqAlpha(0) || !RvSeqZMode(0, 0) || !RvSeqMask(RvChannelMask(0xF)) ||
        !P2dState(c, R3D_FACE_NEG, R3D_GA_GOURAUD_ALL, 0) ||     /* P2d: never culled, flat or dithered */
        !RvSeqDraw(R3D_PRIM_TRIANGLES, 6, d, RvLayDwords(RV_LAY_T, 0)) || !RvSeqFinish3D() || !RvWaitIdle())
        return false;
    RvHdpInvalidate();
    if (ONCE(21, c->id << 4))
        LogF("ctx %lu: scaled present (ATI's 1043): source %d,%d-%d,%d of its %dx%d back buffer (%d bpp) onto %d,%d-%d,%d "
             "of the %dx%d screen (%d bpp%s), bilinear, by the 3D engine%s", (unsigned long)c->id, src[0], src[1], src[2],
             src[3], c->w, c->h, c->bpp, dst[0], dst[1], dst[2], dst[3], gSurf.width, gSurf.height, gSurf.bpp,
             gSurf.tiled ? ", macro tiled" : "", S->dryRun ? " (DRY RUN: nothing drawn)" : "");
    return true;
}

/* HOSTTEST-BEGIN swap */
/* queue (F8, a frame through the ring): the copy goes into the stream after the frame and the CPU does not wait for
 * it; SwapGate's judgement and RvFinish2D's tail are made by whoever later finds the CP done (FlightTail). *queued
 * says whether a copy was queued (the paths that show nothing still wait, as before).
 * Every rectangle here is in the display's OWN coordinates, (0, 0) its top left wherever it lies on the desktop: the
 * context's and its clip region's (RAVE's "device coordinates": R200_3D adds to the rectangle only the place of the
 * display's pixels in its front buffer, and OpenGLRendererATI takes gdRect's origin off both before it calls), and the
 * screen's, which is what the copy's destination counts from. Until FW800 run 37 they were taken for the desktop's and
 * met with gdRect: the same on the display at the desktop's (0, 0), the menu bar's, and nothing in common on any other
 * (RTCW beside the menu bar's display: 2,546 frames copied nowhere, and no line said so) */
static Boolean Swap(RvCtx *c, const TQARect *mod, int queue, int *queued)
{
    static RvRect rr[RV_MAX_RECTS];
    PixMapPtr pm;
    RvRect lim, scr, s, t;
    int n = 0, i, rects = 0;

    if (queued) *queued = 0;
    if (!RvEngineOn()) return false;
    FlushBatch();
    /* F8: a swap queued earlier and not yet waited for (QASwapBuffers after a RenderEnd that queued its swap, or another
     * context's frame end): finished, and its tail done with its gate read, before this swap writes the 2D engine's
     * pitch/offsets; read after them, the gate would find this swap's and turn F8 off (review 4) */
    if (S->ring.flight) {
        if (!WaitIdle3D()) return false;
        if (S->ring.flight && !RvHwRingPending() && !FlightTail()) return false;
    }
    if (!RvSeqFinish3D()) return false;
    /* P1c (F10): a context that flips shows its frame by moving CRTC1 to it; nothing is copied (FlipFrame chose the
     * buffer at RenderStart and checked the screen) */
    if (S->flip.on && S->flip.ctx == c->id) return SwapFlip(c, queue, queued);
    if (c->scale && !(c->features & RV_F_NOSCALE)) {   /* P1d: ATI's 1043 (never queued) */
        if (!c->clip) return SwapScaled(c, mod);
        /* a context with a clip region is shown 1:1, by the copy below, which never writes outside the region (review
         * 6). ATI's scaled present takes the region's rectangles at the destination's top-left instead (its clip mode
         * 1), which could cover other windows; no title is known to scale such a context (independent review) */
        if (ONCE(21, (c->id << 4) | 2))
            LogF("ctx %lu: scaled present (1043) on a context with a clip region: shown 1:1 by the copy, the region "
                 "honoured (ATI's scaled clip list is not done)", (unsigned long)c->id);
    }
    pm = *(**c->gd).gdPMap;
    if (!EnsureSurface(pm)) { SwapNote(gSurf.why); return RvWaitIdle(); }
    /* (gSurf's, which it took from pm: a line in the log can move memory, and pm is a handle's pointer) */
    if (gSurf.bpp != c->bpp) { SwapNote("the screen's depth is not the context's"); return RvWaitIdle(); }
    scr.left = scr.top = 0;                     /* never gdRect, the display's place on the desktop (above) */
    scr.right = (short)gSurf.width; scr.bottom = (short)gSurf.height;
    lim.left = (short)c->rect.left; lim.right = (short)c->rect.right;
    lim.top = (short)c->rect.top; lim.bottom = (short)c->rect.bottom;
    if (mod) {                                  /* modifiedRect is relative to the context (NV34) */
        t.left = (short)(c->rect.left + mod->left); t.right = (short)(c->rect.left + mod->right);
        t.top = (short)(c->rect.top + mod->top); t.bottom = (short)(c->rect.top + mod->bottom);
        if (!RvSect(&lim, &t, &lim)) return RvWaitIdle();
    }
    if (c->clip && *c->clip && GetHandleSize((Handle)c->clip) >= 10) {
        SInt8 state = HGetState((Handle)c->clip);
        HLock((Handle)c->clip);
        n = RvRegionRects((const short *)*c->clip, GetHandleSize((Handle)c->clip) / 2, rr, RV_MAX_RECTS);
        HSetState((Handle)c->clip, state);
        /* nothing outside the clip region is ever written: a region that does not decode (or has more than
         * RV_MAX_RECTS rectangles) skips the frame rather than cover other windows (review 6) */
        if (n < 0) { SwapNote("the clip region has more rectangles than the engine takes, or does not decode: frame not shown"); return RvWaitIdle(); }
        if (n == 0) return RvWaitIdle();        /* empty, or no area: nothing to show */
    } else if (c->clip) {
        SwapNote("the clip region's handle is empty or short: frame not shown");
        return RvWaitIdle();
    }
    if (n == 0) { rr[0] = lim; n = 1; }
    if (!RvSeqCopySetup(c->backPO, gSurf.po, (UInt32)gSurf.type)) return false;
    if (!queue && !SwapGate(c)) return false;
    for (i = 0; i < n; i++) {
        int sx, sy, dx, dy, w, h;
        if (!RvSect(&rr[i], &lim, &s) || !RvSect(&s, &scr, &s)) continue;
        sx = s.left - (short)c->rect.left;
        sy = s.top - (short)c->rect.top;
        dx = s.left;
        dy = s.top;
        w = s.right - s.left;
        h = s.bottom - s.top;
        if (sx < 0 || sy < 0 || sx + w > c->w || sy + h > c->h || dx < 0 || dy < 0 || dx + w > gSurf.width ||
            dy + h > gSurf.height)
            continue;                           /* cannot happen after the intersections; never sent if it does */
        if (!RvSeqCopyRect(sx, sy, dx, dy, w, h)) return false;
        if (!rects++ && !(c->said & kSaidShown)) {      /* the log, once a context: where its picture goes */
            c->said |= kSaidShown;
            LogF("ctx %lu: its first copy to the screen: %dx%d, from (%d,%d) of its back buffer to (%d,%d) of the %dx%d "
                 "display%s", (unsigned long)c->id, w, h, sx, sy, dx, dy, gSurf.width, gSurf.height,
                 S->dryRun ? " (DRY RUN: nothing copied)" : "");
        }
    }
    if (!rects && !(c->said & kSaidNowhere)) {  /* and once, that a frame of it went nowhere */
        c->said |= kSaidNowhere;
        LogF("ctx %lu: a frame copied NOWHERE: its rectangle (%ld,%ld)-(%ld,%ld)%s no pixel of the %dx%d display",
             (unsigned long)c->id, c->rect.left, c->rect.top, c->rect.right, c->rect.bottom,
             c->clip ? ", cut to its clip region, holds" : " holds", gSurf.width, gSurf.height);
    }
    if (!queue) {
        if (!RvFinish2D()) return false;
        GateAfterWaited(c);
        return true;
    }
    if (!RvSeqCopyDone()) return false;
    FlightQueue(1, c->back, c->backPitchPx * (UInt32)(c->bpp / 8), gSurf.gpu, gSurf.rowBytes);
    if (queued) *queued = 1;
    return true;
}
/* HOSTTEST-END swap */

/* ---- the per-second line and the frame boundary ------------------------------------------------------------------ */
static void Ms2(char *o, int cap, UInt32 us)   /* microseconds as "m.mm" milliseconds */
{
    RvFmt(o, cap, "%lu.%02lu", (unsigned long)(us / 1000), (unsigned long)((us % 1000) / 10));
}

static void GlVbSecondLine(const RvCtx *c);    /* rv_gl.c: P2e's copy, each second */
static void HkSecondLines(const RvCtx *c);     /* rv_gl.c: P2g's split of the frame, each second */

/* The AlBook port, a dry run: the ring check's tally (rv_hw.c Commit, rv_ring.c RvRingAudit), logged at the first
 * per-second line after it has walked a commit, again whenever an address outside VRAM's or a stopped walk is new, and
 * as the process quits (when) */
static Boolean gAuditSaid = false;

static void AuditSay(const char *when)
{
    RvAudit *a = &gRvAudit;
    UInt32 k = (a->bad << 16) | (a->broken & 0xFFFFUL);
    if (!S || !S->dryRun || !a->commits || (!when && gAuditSaid && k == a->logged)) return;
    gAuditSaid = true;
    a->logged = k;
    LogF("DRY RUN, the ring's addresses%s%s: %lu commits walked, %lu addresses checked against VRAM's GPU addresses "
         "0x%08lX-0x%08lX: %s", when ? " as " : "", when ? when : "", (unsigned long)a->commits,
         (unsigned long)a->checked, (unsigned long)a->lo, (unsigned long)a->hi,
         a->bad || a->broken ? "NOT ALL WITHIN (below)" : "every one within");
    if (a->bad)
        LogF("  %lu OUTSIDE; the first: %s 0x%04lX, value 0x%08lX", (unsigned long)a->bad,
             (a->badReg & 0x10000UL) ? "PACKET3 opcode" : "register", (unsigned long)(a->badReg & 0xFFFFUL),
             (unsigned long)a->badVal);
    if (a->broken)
        LogF("  %lu walk(s) stopped by a packet that runs past its commit's end; the first at ring index %lu",
             (unsigned long)a->broken, (unsigned long)a->brokenAt);
}

/* the frames of the last second or more (StatsLine), in frames a second times ten, and their time in *us */
static UInt32 Fps10(const RvStats *s, UInt32 *us)
{
    *us = TBtoUs(s->frameTB);
    return *us ? (UInt32)((double)s->frames * 1.0e7 / (double)*us) : 0;
}

/* the short log's line from h (RvShort): the ten seconds since the last one, or at the context's deletion its whole life */
#define kShortMs 10000UL

/* a sum of h over n frames, a frame's: "m.mm" milliseconds from microseconds, or a rounded count */
static void MsOf(char *o, int cap, double us, UInt32 n)
{
    Ms2(o, cap, n && us > 0.0 ? (UInt32)(us / (double)n + 0.5) : 0);
}

static unsigned long PerFrame(double v, UInt32 n)
{
    return n && v > 0.0 ? (unsigned long)(v / (double)n + 0.5) : 0;
}

static void ShortSay(const RvCtx *c, const RvShort *h, int life)
{
    UInt32 fps10 = h->ms ? (UInt32)((double)h->frames * 1.0e4 / (double)h->ms) : 0;
    char low[64], idle[80], fr[16], en[16];
    if (!h->secs) return;                       /* it drew nothing at a game's speed: loading, or waiting */
    low[0] = idle[0] = 0;
    MsOf(fr, (int)sizeof(fr), (double)h->ms * 1000.0, h->frames);
    MsOf(en, (int)sizeof(en), h->eng, h->frames);
    if (life)
        (void)RvFmt(low, (int)sizeof(low), " (%lu second(s) under 40 fps, %lu under 30)", (unsigned long)h->under40,
                    (unsigned long)h->under30);
    if (h->pauses)
        (void)RvFmt(idle, (int)sizeof(idle), "; besides, %lu pause(s), %lu.%lu s (loading, or waiting)",
                    (unsigned long)h->pauses, (unsigned long)(h->pauseMs / 1000UL),
                    (unsigned long)(h->pauseMs % 1000UL / 100UL));
    LogF("ctx %lu%s: %lu.%lu fps (%lu frames in %lu.%lu s), its slowest second %lu.%lu%s; a frame %s ms, this engine's "
         "part %s; %lu texture(s) pushed out, %lu draw(s) without their texture%s", (unsigned long)c->id,
         life ? ", its whole life" : "", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
         (unsigned long)h->frames, (unsigned long)(h->ms / 1000UL), (unsigned long)(h->ms % 1000UL / 100UL),
         (unsigned long)(h->slow10 / 10), (unsigned long)(h->slow10 % 10), low, fr, en, (unsigned long)h->out,
         (unsigned long)h->white, idle);
}

/* at a context's deletion, after its ShortSay: where its frames' time went and what the ring took; then, in a process
 * whose fences read VRAM back, how those went (rv_hw.c "the fence"). One line each, so that a slow game's log says which
 * part to look at */
static void ShortWhere(const RvCtx *c)
{
    const RvShort *h = &c->life;
    char fr[16], ap[16], en[16], dr[16], cp[16], st[16], up[16], cl[16], sw[16], se[16], lg[16], fe[16], ro[16], da[16];
    double all = (double)h->ms * 1000.0;
    if (h->secs) {
        MsOf(fr, (int)sizeof(fr), all, h->frames);
        MsOf(ap, (int)sizeof(ap), all - h->eng - h->log, h->frames);
        MsOf(en, (int)sizeof(en), h->eng, h->frames);
        MsOf(dr, (int)sizeof(dr), h->draw, h->frames);
        MsOf(cp, (int)sizeof(cp), h->copy, h->frames);
        MsOf(st, (int)sizeof(st), h->state, h->frames);
        MsOf(up, (int)sizeof(up), h->upload, h->frames);
        MsOf(cl, (int)sizeof(cl), h->clear, h->frames);
        MsOf(sw, (int)sizeof(sw), h->swap, h->frames);
        MsOf(se, (int)sizeof(se), h->settle, h->frames);
        MsOf(lg, (int)sizeof(lg), h->log, h->frames);
        MsOf(fe, (int)sizeof(fe), h->fence, h->ringFrames);
        MsOf(ro, (int)sizeof(ro), h->room, h->ringFrames);
        MsOf(da, (int)sizeof(da), h->drain, h->ringFrames);
        LogF("ctx %lu, a frame's %s ms: the application %s; this engine %s (draws %s, of it copying vertices %s; state %s; "
             "textures %s; clears %s; the swap %s, of it waiting for the last frame's %s; the rest calls and packing); the "
             "log %s; %lu draws, %lu KB of vertices and %lu KB of textures copied; %lu of %lu frames through the ring, each "
             "%lu words in %lu commits, their fences %s ms, waiting for room %s, for the CP %s", (unsigned long)c->id, fr,
             ap, en, dr, cp, st, up, cl, sw, se, lg, PerFrame(h->draws, h->frames), PerFrame(h->copyKB, h->frames),
             PerFrame(h->uploadKB, h->frames), (unsigned long)h->ringFrames, (unsigned long)h->ends,
             PerFrame(h->ringDw, h->ringFrames), PerFrame(h->commits, h->ringFrames), fe, ro, da);
    }
    if (!gRvBacks) return;
    if (gRvBackWrong)
        LogF("the fences that read VRAM back (this process): %lu, of them %lu came right after more reads and %lu NEVER; "
             "the first of those at VRAM 0x%08lX: stored 0x%08lX, read 0x%08lX", (unsigned long)gRvBacks,
             (unsigned long)gRvBackLate, (unsigned long)gRvBackWrong, (unsigned long)gRvBackAt,
             (unsigned long)gRvBackWant, (unsigned long)gRvBackGot);
    else
        LogF("the fences that read VRAM back (this process): %lu, every one right (%lu after more reads)",
             (unsigned long)gRvBacks, (unsigned long)gRvBackLate);
}

/* the last second into the context's two records, and the short log's line when ten seconds are full */
static void ShortCount(RvCtx *c)
{
    const RvStats *s = &c->st;
    UInt32 us, fps10 = Fps10(s, &us), i;
    for (i = 0; i < 2; i++) {
        RvShort *h = i ? &c->life : &c->ten;
        h->out += s->evictions;
        h->white += s->texMiss;
        if (fps10 < 50) {                       /* under 5 a second */
            h->pauses++;
            h->pauseMs += us / 1000UL;
            continue;
        }
        if (!h->secs++ || fps10 < h->slow10) h->slow10 = fps10;
        h->frames += s->frames;
        h->ms += us / 1000UL;
        if (fps10 < 400) h->under40++;
        if (fps10 < 300) h->under30++;
        h->ends += s->ends;
        h->eng += (double)s->engineTB * gUsPerTB;
        h->draw += (double)s->drawTB * gUsPerTB;
        h->copy += (double)s->vbCopyTB * gUsPerTB;
        h->state += (double)s->stateTB * gUsPerTB;
        h->upload += (double)s->uploadTB * gUsPerTB;
        h->clear += (double)s->clearTB * gUsPerTB;
        h->swap += (double)s->swapTB * gUsPerTB;
        h->settle += (double)s->settleTB * gUsPerTB;
        h->log += (double)s->logTB * gUsPerTB;
        h->draws += (double)s->draws;
        h->copyKB += (double)s->vbCopyB / 1024.0;
        h->uploadKB += (double)s->uploadKB;
        if (!s->ringFrames) continue;           /* the ring's counts are the process's: only where this context drew */
        h->ringFrames += s->ringFrames;
        h->ringDw += (double)(gRvRingDw - c->ringDwSeen);
        h->commits += (double)(gRvCommits - c->commitsSeen);
        h->fence += (double)(gRvFenceTB - c->fenceSeen) * gUsPerTB;
        h->room += (double)(gRvRoomTB - c->roomSeen) * gUsPerTB;
        h->drain += (double)(gRvDrainTB - c->drainSeen) * gUsPerTB;
    }
    if (c->ten.ms + c->ten.pauseMs < kShortMs) return;
    if (!LOUD) ShortSay(c, &c->ten, 0);
    memset(&c->ten, 0, sizeof(c->ten));
}

/* the full log's lines for the last second */
static void StatsLines(RvCtx *c)
{
    RvStats *s = &c->st;
    char fr[16], app[16], eng[16], dr[16], stt[16], up[16], cl[16], sw[16], lg[16], ot[16], tw[16];
    UInt32 openN = gRvOpenEpisodes - c->openSeen, closedN = gRvOpenClosed - c->closedSeen;
    UInt32 f = s->frames ? s->frames : 1, frameUs, engUs = TBtoUs(s->engineTB + s->logTB);
    UInt32 fps10 = Fps10(s, &frameUs);
    UInt32 parts = s->drawTB + s->stateTB + s->uploadTB + s->clearTB + s->swapTB;
    /* other: the engine's time in none of the parts (packing vertices into the batch, the calls themselves) */
    Ms2(ot, sizeof(ot), s->engineTB > parts ? TBtoUs(s->engineTB - parts) / f : 0);
    Ms2(fr, sizeof(fr), frameUs / f);
    Ms2(app, sizeof(app), frameUs > engUs ? (frameUs - engUs) / f : 0);
    Ms2(eng, sizeof(eng), TBtoUs(s->engineTB) / f);
    Ms2(dr, sizeof(dr), TBtoUs(s->drawTB) / f);
    Ms2(stt, sizeof(stt), TBtoUs(s->stateTB) / f);
    Ms2(up, sizeof(up), TBtoUs(s->uploadTB) / f);
    Ms2(cl, sizeof(cl), TBtoUs(s->clearTB) / f);
    Ms2(sw, sizeof(sw), TBtoUs(s->swapTB) / f);
    Ms2(lg, sizeof(lg), TBtoUs(s->logTB) / f);
    Ms2(tw, sizeof(tw), TBtoUs(s->texWaitTB));
    /* the last clause is totals for the line, not per frame: these are counts of rare events (TexQuiet, rv_hw.c's
     * open-draw episodes) and the waiting is part of "upload" above */
    LogF("ctx %lu: %lu.%lu fps (%lu frames); frame %s ms = app %s + engine %s (draw %s, state %s, upload %s, clear %s, "
         "swap %s, other %s) + log %s; a frame: %lu calls (tri %lu, vtx %lu, mesh %lu, bmp %lu, other %lu), %lu tri, "
         "%lu vtx, %lu dw, %lu draws, %lu binds, %lu uploads (%lu KB), %lu evicted, %lu dropped, %lu untextured; FIFO "
         "%lu polls, %lu short; features 0x%lX; arena free %lu KB; in these %lu frames: %lu texture writes, %lu after a "
         "wait (%s ms waiting in all), %lu open-draw signatures (%lu closed)", (unsigned long)c->id, (unsigned long)(fps10 / 10),
         (unsigned long)(fps10 % 10), (unsigned long)s->frames, fr, app, eng, dr, stt, up, cl, sw, ot, lg,
         (unsigned long)(s->calls / f), (unsigned long)(s->cTri / f), (unsigned long)(s->cVTri / f),
         (unsigned long)(s->cMesh / f), (unsigned long)(s->cBmp / f), (unsigned long)(s->cOther / f),
         (unsigned long)(s->tris / f), (unsigned long)(s->verts / f), (unsigned long)(s->dwords / f),
         (unsigned long)(s->draws / f), (unsigned long)(s->texBinds / f), (unsigned long)(s->uploads / f),
         (unsigned long)(s->uploadKB / f), (unsigned long)(s->evictions / f), (unsigned long)(s->dropped / f),
         (unsigned long)(s->texMiss / f), (unsigned long)(s->polls / f), (unsigned long)(s->stalls / f),
         (unsigned long)c->features, (unsigned long)(RvAllocFreeBelow(&S->alloc, ArenaCap()) >> 10), (unsigned long)s->frames,
         (unsigned long)s->texWrites, (unsigned long)s->texWaits, tw, (unsigned long)openN, (unsigned long)closedN);
    if (s->roomRuns || (S->ext && S->ext->a.recs)) {    /* 2026-12-22: the second's textures that found no room
                                                 * (TexMakeRoom), and what the extra room holds */
        const RvAlloc *x = S->ext ? &S->ext->a : NULL;
        char rm[16];
        Ms2(rm, sizeof(rm), TBtoUs(s->roomTB) / f);
        LogF("ctx %lu: %lu texture(s) found no room in these %lu frames: %lu KB of others pushed out, %lu time(s) after a "
             "wait for the GPU, %lu stayed without (drawn untextured); %s ms a frame for it (in state above, without the "
             "uploads); the extra room holds %lu texture(s), %lu of its %lu KB", (unsigned long)c->id,
             (unsigned long)s->roomRuns, (unsigned long)s->frames, (unsigned long)s->roomKB, (unsigned long)s->roomWaits,
             (unsigned long)s->roomWhite, rm, (unsigned long)(x ? x->recs : 0),
             (unsigned long)(x ? (x->pages - x->freePages) * RV_PAGE >> 10 : 0), (unsigned long)(x ? x->arenaSize >> 10 : 0));
    }
    {   /* what the frames asked of the buffers, to set against the fill probe's costs (hardware run 7): the triangles'
         * pixels in hundredths of a screen of this context, by class, and the clears. Per frame ENDED since the last
         * line (s->ends), not per frame started as the line above counts them: a context's first line has one more
         * frame's draws than starts counted, and would show a frame's pixels and clears too high (review) */
        UInt32 fe = s->ends ? s->ends : 1;
        double scr = (double)c->w * (double)c->h * (double)fe;
        unsigned long p[RV_PX_CLASSES];
        char vb[160];
        int k;
        for (k = 0; k < RV_PX_CLASSES; k++) p[k] = scr > 0.0 ? (unsigned long)(long)(s->px[k] * 100.0 / scr + 0.5) : 0;
        vb[0] = 0;
        if (s->trisVb)                          /* P2d: only then, so a RAVE context's line reads as before. Short:
                                                 * the line is near LogF's 720 characters */
            RvFmt(vb, sizeof(vb), "; P2d: %lu from vertex buffers (not in the pixels)", (unsigned long)s->trisVb);
        LogF("ctx %lu: pixels a frame, in screens of %dx%d (each triangle's area, no more than its bounding box in the "
             "context; hidden pixels count): not blended %lu.%02lu without depth, %lu.%02lu depth tested, %lu.%02lu depth "
             "written; blended %lu.%02lu, %lu.%02lu, %lu.%02lu; in the %lu frames that ended: %lu triangles not blended "
             "(F6), %lu blended; clears sent: %lu colour, %lu depth; clears not sent (F7): %lu; draws without their depth "
             "write (F9): %lu; triangles with two texture units (P1b): %lu; textured triangles with W = 1/w (P1e: "
             "colour and fog perspective-correct, as R200_3D's): %lu, with a 1/w that could not be used: %lu%s",
             (unsigned long)c->id,
             c->w, c->h, p[0] / 100, p[0] % 100, p[1] / 100, p[1] % 100, p[2] / 100, p[2] % 100, p[3] / 100, p[3] % 100,
             p[4] / 100, p[4] % 100, p[5] / 100, p[5] % 100, (unsigned long)s->ends, (unsigned long)s->trisCopy,
             (unsigned long)s->trisBlend, (unsigned long)s->clearsColor, (unsigned long)s->clearsDepth,
             (unsigned long)s->clearsSkipped, (unsigned long)s->zSkipped, (unsigned long)s->trisTwo,
             (unsigned long)s->trisW, (unsigned long)s->trisWBad, vb);
    }
    GlVbSecondLine(c);                          /* P2e: how much of the frame's draw time was the copy */
    if (c->gl && gHk.on) HkSecondLines(c);      /* P2g: the frame split at the GL calls' edges */
    if (s->ringFrames) {                        /* F5: what the ring carried and what it cost, per frame through it */
        UInt32 rf = s->ringFrames, dw = gRvRingDw - c->ringDwSeen, cm = gRvCommits - c->commitsSeen;
        char room[16], drain[16];
        Ms2(room, sizeof(room), TBtoUs(gRvRoomTB - c->roomSeen) / rf);
        Ms2(drain, sizeof(drain), TBtoUs(gRvDrainTB - c->drainSeen) / rf);
        LogF("ctx %lu: ring (F5): %lu of the %lu frames ended since the last line went through it; a frame through it: "
             "%lu ring dwords, %lu commits, %s ms waiting for ring room, %s ms waiting for the CP to finish (in the waits "
             "above); this boot: the CP brought up %lu time(s), %lu frames probed, found changed %lu time(s); this "
             "process: right after a pause RB_RPTR read 0 %lu, the last commit %lu, elsewhere %lu time(s); resumes "
             "started as left %lu, programmed again %lu", (unsigned long)c->id, (unsigned long)rf,
             (unsigned long)s->ends, (unsigned long)(dw / rf), (unsigned long)(cm / rf), room, drain,
             (unsigned long)S->ring.bringUps, (unsigned long)S->ring.probes, (unsigned long)S->ring.lost,
             (unsigned long)gPauseZero, (unsigned long)gPauseKept, (unsigned long)gPauseElse,
             (unsigned long)gResumeAsLeft, (unsigned long)gResumeProg);
    }
    if (s->betweens || (c->features & RV_F_NOWAIT)) {  /* the time between frames, and what F8 did with it */
        char btw[16], stl[16];
        UInt32 fe = s->ends ? s->ends : 1;
        Ms2(btw, sizeof(btw), s->betweens ? TBtoUs(s->betweenTB) / s->betweens : 0);
        Ms2(stl, sizeof(stl), TBtoUs(s->settleTB) / fe);
        LogF("ctx %lu: between frames (RenderEnd's return to the next RenderStart) the application %s ms a frame; F8: "
             "%lu of the %lu frames ended queued their swap and did not wait for it; the wait for them at the next "
             "frame's start %s ms a frame (in swap above); frames that waited instead: %lu for a RenderCompletion "
             "method, %lu for the 2D extension, %lu with F8 off this boot; this boot: %lu swaps queued, %lu abandoned%s",
             (unsigned long)c->id, btw, (unsigned long)s->queued, (unsigned long)s->ends, stl,
             (unsigned long)s->waitedNotice, (unsigned long)s->waitedQd, (unsigned long)s->waitedOff,
             (unsigned long)S->ring.queued, (unsigned long)S->ring.abandoned, S->ring.f8Off ? "; F8 OFF" : "");
    }
    if (s->ends) {                               /* QASync (DESIGN.md "F9", the counter): a line even with no calls */
        char sw[16], af[16], mx[16], to[16];
        Ms2(sw, sizeof(sw), TBtoUs(s->syncTB) / s->ends);
        Ms2(af, sizeof(af), s->syncAfterN ? TBtoUs(s->syncAfterTB) / s->syncAfterN : 0);
        Ms2(mx, sizeof(mx), TBtoUs(s->syncAfterMax));
        Ms2(to, sizeof(to), s->afterSyncN ? TBtoUs(s->afterSyncTB) / s->afterSyncN : 0);
        LogF("ctx %lu: QASync: %lu call(s) in the %lu frames that ended (%lu found a swap in flight, %lu inside a frame); "
             "%s ms a frame inside it (not in the engine's time above); between frames it came %s ms after RenderEnd's "
             "return (the longest %s) in %lu call(s), and the next RenderStart %s ms after it returned (%lu frame "
             "start(s))", (unsigned long)c->id, (unsigned long)s->syncs, (unsigned long)s->ends,
             (unsigned long)s->syncFlights, (unsigned long)s->syncInFrame, sw, af, mx, (unsigned long)s->syncAfterN, to,
             (unsigned long)s->afterSyncN);
    }
    if (c->features & (RV_F_FLIP | RV_F_HYPERZ)) {  /* P1c: what the flip and the Z mask did */
        char fw[16];
        UInt32 fe = s->ends ? s->ends : 1;
        Ms2(fw, sizeof(fw), s->flipWaitUs / fe);
        LogF("ctx %lu: P1c: %lu of the %lu frames ended were shown by a flip (F10), %s ms a frame waiting for CRTC_OFFSET "
             "to take one (in swap above)%s; %lu depth clear(s) by the Z mask (F11), the Z mask %s%s; this boot: %lu "
             "flip(s), the longest wait %lu us, %lu never read pending; %lu Z mask clear(s)", (unsigned long)c->id,
             (unsigned long)s->flips, (unsigned long)s->ends, fw, S->flip.failed ? "; PAGE FLIP OFF this boot" : "",
             (unsigned long)s->clearsZMask, ZmHeld(c) ? "this context's" : S->zmOwner ? "another context's" : "nobody's",
             ZmHeld(c) ? (c->zmInUse ? " (compression on)" : " (not yet cleared through it)") : "",
             (unsigned long)S->flip.flips, (unsigned long)S->flip.latchMaxUs, (unsigned long)S->flip.unseen,
             (unsigned long)S->zmClears);
    }
    if (s->deferHeld || s->deferNow || s->deferDropped) {     /* P1f: the late drawing (RvInfo's counts are the total) */
        UInt32 fe = s->ends ? s->ends : 1;
        LogF("ctx %lu: P1f: ZSortedHint %s; %lu triangle(s) held for later (%lu a frame), %lu drawn from %lu list(s), "
             "%lu snapshot(s); %lu drawn at once (list full), %lu dropped undrawn", (unsigned long)c->id,
             c->hint ? "on" : "off", (unsigned long)s->deferHeld, (unsigned long)(s->deferHeld / fe),
             (unsigned long)s->deferDrawn, (unsigned long)s->deferLists, (unsigned long)s->deferSnaps,
             (unsigned long)s->deferNow, (unsigned long)s->deferDropped);
    }
    if (s->drawsA8 || s->drawsOneA || s->bmpRule || s->drawsAdd || s->listsS1 || s->drawsClKill)  /* P1g: its rules */
        LogF("ctx %lu: P1g: %lu draw(s) at op None's packed alpha, %lu at the texel's alpha alone (R1); %lu bitmap(s) "
             "under ATI's alpha rule (R2); %lu two-unit draw(s) adding (R3); %lu list(s) whose two-unit triangles took "
             "the GPU's stage 1 over their own (R4); %lu draw(s) killing a colour table's transparent texels (R6); this process: %lu 32-bit texture(s) "
             "stored at 16 bits (R5)", (unsigned long)c->id, (unsigned long)s->drawsA8, (unsigned long)s->drawsOneA,
             (unsigned long)s->bmpRule, (unsigned long)s->drawsAdd, (unsigned long)s->listsS1,
             (unsigned long)s->drawsClKill, (unsigned long)gInfo.tex16);
}

/* about every second while a context draws, and at its deletion: what the log says of the time since the last call, by
 * the prefs' "log" (LOUD), and the counts from 0 again */
static void StatsLine(RvCtx *c)
{
    AuditSay(NULL);                             /* the AlBook port: a dry run's ring check, when it has news */
    ShortCount(c);
    if (LOUD) StatsLines(c);
    else if (c->gl && gHk.on) HkSecondLines(c); /* "gltime 1": a test's, whatever the log */
    c->openSeen = gRvOpenEpisodes;
    c->closedSeen = gRvOpenClosed;
    c->ringDwSeen = gRvRingDw;
    c->commitsSeen = gRvCommits;
    c->roomSeen = gRvRoomTB;
    c->drainSeen = gRvDrainTB;
    c->fenceSeen = gRvFenceTB;
    memset(&c->st, 0, sizeof(c->st));
}

/* every RAVE call charges its time to its context: ENTER at the top, LEAVE before every return. With the ring on (F5),
 * LEAVE also commits what the call wrote, so the GPU works on it while the game computes until its next call; behind the
 * read-back fence, only every RV_KICK_US or RV_RING_COMMIT_BACK dwords (rv_hw.c RvHwKickSoon). Where nothing may follow
 * for a while (a frame's end, a flush) the call commits itself (RvHwKick) before its LEAVE */
#define ENTER(c) UInt32 tbEnter_ = RvTB(), polls0_ = gRvPolls, stalls0_ = gRvStalls, up0_ = gUploadTB; \
                 (c)->st.calls++; gLastCtx = (c)
#define LEAVE(c) do { UInt32 d_; RvHwKickSoon(); d_ = RvTB() - tbEnter_; (c)->st.engineTB += d_; gHk.ours += d_; \
                      (c)->st.polls += gRvPolls - polls0_; (c)->st.stalls += gRvStalls - stalls0_; \
                      (c)->st.uploadTB += gUploadTB - up0_; } while (0)   /* (gHk.ours: P2g) */

static Boolean HeadBetween(void);               /* 2026-12-27: the region "head", below */

/* the engine may be used. Task level is checked where a frame starts and where a context is made (DESIGN.md): a
 * Driver Services call on each of UT's ~1000 draws a frame would cost more than it guards. And (2026-12-27) no second
 * display has come on over this program's memory since its last frame (HeadBetween; inside a frame, two loads) */
static Boolean Ready(void)
{
    return RvEngineOn() && HeadBetween();
}

static Boolean ReadyTask(void)
{
    return CurrentExecutionLevel() == kTaskLevel && Ready();
}


/* HOSTTEST-BEGIN cp */
/* ==== the command processor and its ring: fast path F5 (DESIGN.md "R3, step 2") ===================================== */
/* The ring is on only inside a frame of an F5 context (RingForFrame at RenderStart, RingOff at the frame's end, which
 * waits for idle anyway): every call outside a frame, every other process, QD Accel and the application's own
 * QuickDraw meet an idle CP and an empty ring. The assumption left (DESIGN.md): an application does not yield, or draw
 * on the screen through QuickDraw, between RenderStart and RenderEnd. UT and R3xx RAVE Test do neither.
 * F8 (DESIGN.md "F8") moves the frame's end to the next call that needs the GPU idle: RenderEnd queues its swap and
 * leaves the ring on, so the GPU finishes the frame while the application computes; the next RenderStart's RingOff
 * (or QASync, a texture's rewrite, a context's deletion, another process's first write) waits for it. Until then the
 * CP's queue is on: QD Accel 1.0b3 steps aside while it is (Gestalt 'R3qc'), and the engine queues nothing without
 * that. */

static UInt32 gRingFrames = 0;                  /* this process's frames through the ring (RvInfo.ringFrames) */
static RvCtx *gRingCtx = NULL;                  /* the context whose frame has the ring on */

/* the ring's GPU address: its VRAM offset plus VRAM's GPU address (S->fbBase, MC_FB_LOCATION's start: 0 on the MDD,
 * where the offset was the address, as through run 33; 0xB8000000 on the AlBook) */
static UInt32 RingGPU(void)
{
    return S->ring.off + S->fbBase;
}

/* 2026-12-22, after AlBook run 56: has the chip lost its registers since the ring was programmed? A sleep takes the
 * chip's power, and VRAM's contents go with the registers. CP_RB_BASE holds the ring's address from each bring-up on,
 * a stopped CP keeps it (run 37: four bring-ups in a row without a sleep), and nobody else programs the CP; its value
 * after a power-on is 0xCDCDCDCC [measured: at the first bring-up of every start-up in every log, both cards, and on
 * the AlBook at the first one after the sleeps of runs 28 to 31, 35 and 37; the MDD's logs do not show it after a
 * sleep]. Any value but the ring's counts, once a loss, here and at every bring-up before it programs the ring again.
 * Returns the losses seen this boot; none can be seen before the boot's first bring-up. (Not queued: safe to read at
 * any time, as RvCpRead does first at every bring-up.) The ring's as last programmed (progBase): a ring placed anew for
 * a second display (HeadHold) is not in CP_RB_BASE before its first bring-up, and that is no loss */
static UInt32 ChipLosses(void)
{
    UInt32 v;
    if (S->ring.baseSet && (v = RR(R_CP_RB_BASE)) != S->ring.progBase) {
        S->ring.baseSet = 0;
        S->ring.losses++;
        LogF("the chip lost its registers since the ring was programmed, as in a sleep, and VRAM its contents with them: "
             "CP_RB_BASE reads 0x%08lX%s, not the ring's 0x%08lX (%lu time(s) this boot)", (unsigned long)v,
             v == 0xCDCDCDCCUL ? " (its value after a power-on)" : "", (unsigned long)S->ring.progBase,
             (unsigned long)S->ring.losses);
    }
    return S->ring.losses;
}

/* ==== iBook run 19 (2026-12-24): the bus, the host path, the memory controller and the clocks =======================
 * Logged at the boot's first bring-up and at the first after each loss (ChipLosses), each register then against the
 * first. Run 18's wake [measured, the same day]: the GPU had lost its power (CP_RB_BASE 0xCDCDCDCC),
 * Sleep Assistant put the AGP link back with fast writes on as at launch, and then the CPU's wide stores into VRAM
 * (RvCopyToVram's textures, 8 bytes; QuickDraw's) came out damaged where its 4-byte ring stores did not, and the
 * engine drew at 28 fps where it drew 73 before the sleep. radeonfb's radeon_reinitialize_M10 (ATY,SnowyParent) puts
 * back after a laptop's sleep FW_CNTL, BUS_CNTL, BUS_CNTL1, HOST_PATH_CNTL, HDP_DEBUG, the memory controller and the
 * clocks, and Linux never turns AGP fast writes on with Apple's bridge or a Radeon. The questions: does the display
 * driver's wake leave each of these as it was before the sleep, and do the engine's and memory's clocks come back the
 * same? Every register here is below 0x1000 (none is queued: no wait on the engine), and each has a record of a read
 * on an RV350, Sleep Trace's wide read on the AlBook (run 31), which hosttest/audit_reads.py holds kBusReg and kBusPll
 * to. The PLL's through ClkRd, CLOCK_CNTL_INDEX put back as found after (ClkIndexBack). MC_STATUS (a status) and
 * SCLK_CNTL (the clocks' forcing sets its force bits; ClkForce's line has it) are logged and not compared */
typedef void (*BusDecode)(UInt32 v, char *o, int max);
typedef struct { UInt32 reg; const char *name; BusDecode dec; Boolean cmp; } BusReg;
static const BusReg kBusReg[] = {
    { R_BUS_CNTL, "BUS_CNTL", RvDecodeBusCntl, true }, { R_BUS_CNTL1, "BUS_CNTL1", RvDecodeBusCntl1, true },
    { R_CONFIG_CNTL, "CONFIG_CNTL", NULL, true }, { R_RBBM_CNTL, "RBBM_CNTL", NULL, true },
    { R_CONFIG_MEMSIZE, "CONFIG_MEMSIZE", NULL, true }, { R_FW_CNTL, "FW_CNTL", NULL, true },
    { R_HOST_PATH_CNTL, "HOST_PATH_CNTL", RvDecodeHostPath, true }, { R_HDP_DEBUG, "HDP_DEBUG", NULL, true },
    { R_MEM_CNTL, "MEM_CNTL", RvDecodeMemCntl, true }, { R_MC_TIMING_CNTL, "MC_TIMING_CNTL", NULL, true },
    { R_MC_FB_LOCATION, "MC_FB_LOCATION", NULL, true }, { R_MC_AGP_LOCATION, "MC_AGP_LOCATION", NULL, true },
    { R_MC_STATUS, "MC_STATUS", RvDecodeMCStatus, false },
    { R_MC_INIT_GFX_LAT_TIMER, "MC_INIT_GFX_LAT_TIMER", NULL, true },
    { R_MEM_SDRAM_MODE_REG, "MEM_SDRAM_MODE_REG", NULL, true }, { R_AGP_CNTL, "AGP_CNTL", NULL, true },
    { R_MEM_REFRESH_CNTL, "MEM_REFRESH_CNTL", NULL, true }, { R_MC_READ_CNTL_AB, "MC_READ_CNTL_AB", NULL, true },
    { R_MC_INIT_MISC_LAT_TIMER, "MC_INIT_MISC_LAT_TIMER", NULL, true },
    { R_MC_IOPAD_CNTL, "MC_IOPAD_CNTL", NULL, true }, { R_MC_DEBUG, "MC_DEBUG", NULL, true },
    { R_MC_CHIP_IO_OE_CNTL_AB, "MC_CHIP_IO_OE_CNTL_AB", NULL, true },
    { R_MPP_TB_CONFIG, "MPP_TB_CONFIG", NULL, true }, { R_DISPLAY_BASE_ADDR, "DISPLAY_BASE_ADDR", NULL, true },
    { R_GRPH_BUFFER_CNTL, "GRPH_BUFFER_CNTL", NULL, true }, { R_GRPH2_BUFFER_CNTL, "GRPH2_BUFFER_CNTL", NULL, true },
    { R_FCP_CNTL, "FCP_CNTL", NULL, true }, { R_PAMAC0_DLY_CNTL, "PAMAC0_DLY_CNTL", NULL, true },
    { R_PAMAC1_DLY_CNTL, "PAMAC1_DLY_CNTL", NULL, true }, { R_PAMAC2_DLY_CNTL, "PAMAC2_DLY_CNTL", NULL, true },
    { R_PAD_CTLR_MISC, "PAD_CTLR_MISC", NULL, true }, { R_SURFACE_CNTL, "SURFACE_CNTL", NULL, true },
    { R_DISP_MISC_CNTL, "DISP_MISC_CNTL", NULL, true }, { R_DISP_PWR_MAN, "DISP_PWR_MAN", NULL, true },
    { R_DISP_HW_DEBUG, "DISP_HW_DEBUG", NULL, true } };
/* the PLL's: M_SPLL_REF_FB_DIV is decoded with the clocks (RvDecodeSpllRefFb), from SCLK_CNTL's and MCLK_CNTL's post
 * divider selects, read in the same block */
static const BusReg kBusPll[] = {
    { PLL_CLK_PIN_CNTL, "CLK_PIN_CNTL", NULL, true }, { PLL_M_SPLL_REF_FB_DIV, "M_SPLL_REF_FB_DIV", NULL, true },
    { PLL_AGP_PLL_CNTL, "AGP_PLL_CNTL", NULL, true }, { PLL_SPLL_CNTL, "SPLL_CNTL", RvDecodeSpllCntl, true },
    { PLL_SCLK_CNTL, "SCLK_CNTL", RvDecodeSclk, false }, { PLL_MPLL_CNTL, "MPLL_CNTL", NULL, true },
    { PLL_MDLL_CKO, "MDLL_CKO", NULL, true }, { PLL_MDLL_RDCKA, "MDLL_RDCKA", NULL, true },
    { PLL_MDLL_RDCKB, "MDLL_RDCKB", NULL, true }, { PLL_MCLK_CNTL, "MCLK_CNTL", RvDecodeMclkCntl, true },
    { PLL_CLK_PWRMGT_CNTL, "CLK_PWRMGT_CNTL", NULL, true }, { PLL_PLL_PWRMGT_CNTL, "PLL_PWRMGT_CNTL", NULL, true },
    { PLL_MCLK_MISC, "MCLK_MISC", RvDecodeMclkMisc, true }, { PLL_SPLL_AUX_CNTL, "SPLL_AUX_CNTL", NULL, true },
    { PLL_MPLL_AUX_CNTL, "MPLL_AUX_CNTL", NULL, true }, { PLL_SCLK_MORE_CNTL, "SCLK_MORE_CNTL", NULL, true } };
typedef char BusRegCount[(sizeof(kBusReg) / sizeof(kBusReg[0]) == RV_BUS_N) ? 1 : -1];     /* rv.h's counts hold */
typedef char BusPllCount[(sizeof(kBusPll) / sizeof(kBusPll[0]) == RV_BUS_PLL) ? 1 : -1];

/* the short entries share lines, a few to a line */
typedef struct { char t[560]; int n; } BusLine;
static void BusPut(BusLine *L, const char *s)
{
    if (L->n > 380) { LogF("%s", L->t); L->n = 0; }
    L->n += RvFmt(L->t + L->n, (int)sizeof(L->t) - L->n, L->n ? "; %s" : "  %s", s);
}
static void BusFlush(BusLine *L)
{
    if (L->n) LogF("%s", L->t);
    L->n = 0;
}

/* one register's entry: its value; against the first (cmp: compared), "(=)" or CHANGED with the bits that changed.
 * Decoded (dec, or the text in extra) on a line of its own, and when it changed the first's decoding (dec, or extra0)
 * on the next. Returns whether it changed */
static Boolean BusEntry(BusLine *L, const char *where, const BusReg *r, UInt32 v, Boolean against, UInt32 v0,
                        const char *extra, const char *extra0)
{
    char e[200], o[420];
    Boolean ch = against && r->cmp && v != v0;
    if (!against) RvFmt(e, (int)sizeof(e), "%s %s 0x%08lX", where, r->name, (unsigned long)v);
    else if (!r->cmp) RvFmt(e, (int)sizeof(e), "%s %s 0x%08lX (not compared)", where, r->name, (unsigned long)v);
    else if (!ch) RvFmt(e, (int)sizeof(e), "%s %s 0x%08lX (=)", where, r->name, (unsigned long)v);
    else RvFmt(e, (int)sizeof(e), "%s %s 0x%08lX CHANGED from 0x%08lX (bits 0x%08lX)", where, r->name, (unsigned long)v,
               (unsigned long)v0, (unsigned long)(v ^ v0));
    if (!r->dec && !extra) {
        BusPut(L, e);
        return ch;
    }
    BusFlush(L);
    if (extra) LogF("  %s: %s", e, extra);
    else {
        r->dec(v, o, (int)sizeof(o));
        LogF("  %s: %s", e, o);
    }
    if (ch && (extra0 || r->dec)) {
        if (extra0) LogF("    the first, 0x%08lX: %s", (unsigned long)v0, extra0);
        else {
            r->dec(v0, o, (int)sizeof(o));
            LogF("    the first, 0x%08lX: %s", (unsigned long)v0, o);
        }
    }
    return ch;
}

/* a changed register's name added to the summary line's list; one that does not fit is not added, and the list then
 * ends "and more (the lines above)" (*cut) */
static void BusName(char *names, int max, const char *name, Boolean *cut)
{
    int n = RvStrLen(names);
    if (n + RvStrLen(name) + 2 < max - 40) RvFmt(names + n, max - n, " %s", name);
    else *cut = true;
}

/* task level only (CpBringUp): its buffers are static, off the application's stack (a game's, while it starts) */
static void BusLog(void)
{
    UInt32 v[RV_BUS_N], p[RV_BUS_PLL], rd = 0, idx0, sclkSel = 0, mclkSel = 0, sclkSel0 = 0, mclkSel0 = 0, i;
    UInt32 losses = S->ring.losses;
    Boolean against, back, cut = false;
    int changed = 0, unread = 0;
    static BusLine L;
    static char names[400], spll[300], spll0[300];
    char where[24];
    RvBus *b = &S->bus;

    if (b->have && losses == b->losses) return;     /* logged already: the first, or this loss */
    against = b->have != 0;
    LogF("the bus, the host path, the memory controller and the clocks (iBook run 19) at bring-up %lu: %s%s",
         (unsigned long)S->ring.bringUps, !against ? "the boot's first log of them (whether a sleep came before it, the "
         "Sleep Assistant Log says)" : "the first since a loss of the chip's power (the CP_RB_BASE line above), each "
         "against the boot's first", S->dryRun ? " (a DRY RUN: the registers are RAM)" : "");
    LogFlushBefore("before BusLog's reads");    /* a read that hangs the Mac leaves the line above on the disk */
    for (i = 0; i < RV_BUS_N; i++) {            /* iBook run 23: in DIAG28's window (the boot's first bring-up and the
                                                 * first after a loss), each read named on the disk before it is made */
        DIAG(("D   BusLog: reading 0x%04lX %s", (unsigned long)kBusReg[i].reg, kBusReg[i].name));
        v[i] = RR(kBusReg[i].reg);
    }
    idx0 = RvPllIndex();
    for (i = 0; i < RV_BUS_PLL; i++) {
        DIAG(("D   BusLog: reading PLL 0x%02lX %s", (unsigned long)kBusPll[i].reg, kBusPll[i].name));
        if (ClkRd(kBusPll[i].reg, &p[i], "BusLog")) rd |= 1UL << i;
    }
    back = ClkIndexBack(idx0, "BusLog");
    /* iBook run 23: in DIAG28's window this line is on the disk at once, so a log that ends above it says the Mac
     * stopped in the reads (at the D line's register), and one that goes past it says it did not. The D lines' writes
     * lengthen the PLL loop to some milliseconds: ClkRd's guard and ClkIndexBack's read-back judge an index the display
     * driver's interrupt takes meanwhile, as they do at any length */
    LogF("BusLog: its reads returned (%lu registers, then %lu PLL registers through CLOCK_CNTL_INDEX)",
         (unsigned long)RV_BUS_N, (unsigned long)RV_BUS_PLL);
    L.n = 0;
    names[0] = 0;
    for (i = 0; i < RV_BUS_N; i++) {
        RvFmt(where, (int)sizeof(where), "0x%04lX", (unsigned long)kBusReg[i].reg);
        if (BusEntry(&L, where, &kBusReg[i], v[i], against, b->first[i], NULL, NULL)) {
            changed++;
            BusName(names, (int)sizeof(names), kBusReg[i].name, &cut);
        }
    }
    /* the post dividers' selects, now and (after a loss) the first's: a select not read is taken as 0, no division,
     * and the line's SCLK_SRC_SEL or MCLKA_SRC_SEL says so */
    for (i = 0; i < RV_BUS_PLL; i++) {
        if (kBusPll[i].reg == PLL_SCLK_CNTL) {
            if ((rd >> i) & 1UL) sclkSel = p[i] & SCLK_SRC_SEL_MASK;
            if ((b->pllRead >> i) & 1UL) sclkSel0 = b->firstPll[i] & SCLK_SRC_SEL_MASK;
        }
        if (kBusPll[i].reg == PLL_MCLK_CNTL) {
            if ((rd >> i) & 1UL) mclkSel = p[i] & MCLKA_SRC_SEL_MASK;
            if ((b->pllRead >> i) & 1UL) mclkSel0 = b->firstPll[i] & MCLKA_SRC_SEL_MASK;
        }
    }
    for (i = 0; i < RV_BUS_PLL; i++) {
        Boolean spllReg = kBusPll[i].reg == PLL_M_SPLL_REF_FB_DIV, first = against && ((b->pllRead >> i) & 1UL);
        RvFmt(where, (int)sizeof(where), "PLL 0x%02lX", (unsigned long)kBusPll[i].reg);
        if (!((rd >> i) & 1UL)) {
            RvFmt(spll, (int)sizeof(spll), "%s %s NOT READ (the line above)", where, kBusPll[i].name);
            BusPut(&L, spll);
            unread++;
            continue;
        }
        if (spllReg) {                          /* the clocks from the dividers, and the first's from its own */
            RvDecodeSpllRefFb(p[i], b->refKHz, sclkSel, mclkSel, spll, (int)sizeof(spll));
            if (first) RvDecodeSpllRefFb(b->firstPll[i], b->refKHz, sclkSel0, mclkSel0, spll0, (int)sizeof(spll0));
        }
        if (against && !first) {                /* the first log did not read it: nothing to compare with */
            (void)BusEntry(&L, where, &kBusPll[i], p[i], false, 0, spllReg ? spll : NULL, NULL);
            continue;
        }
        if (BusEntry(&L, where, &kBusPll[i], p[i], against, b->firstPll[i], spllReg ? spll : NULL,
                     spllReg && first ? spll0 : NULL)) {
            changed++;
            BusName(names, (int)sizeof(names), kBusPll[i].name, &cut);
        }
    }
    BusFlush(&L);
    b->logs++;
    if (!against) {
        for (i = 0; i < RV_BUS_N; i++) b->first[i] = v[i];
        for (i = 0; i < RV_BUS_PLL; i++) b->firstPll[i] = p[i];
        b->pllRead = rd;
        b->have = 1;
        LogF("bus log %lu: %lu registers and %lu PLL registers read (%d PLL NOT READ), kept as the boot's first; %s",
             (unsigned long)b->logs, (unsigned long)RV_BUS_N, (unsigned long)(RV_BUS_PLL - unread), unread,
             ClkIdxSays(back));
    } else
        LogF("bus log %lu (after %lu loss(es) of the chip's registers): %d of the compared registers CHANGED since the "
             "boot's first%s%s%s; %d PLL NOT READ; %s", (unsigned long)b->logs, (unsigned long)losses, changed,
             changed ? ":" : "", names, cut ? " and more (the lines above)" : "", unread, ClkIdxSays(back));
    b->losses = losses;
}

/* The AlBook port: SRC_OFFSET or DST_OFFSET read back as a VRAM offset (SwapGate, GateAfterWaited, F8's gate). They
 * hold the GPU address the pitch/offset gave them, all 32 bits (QD Accel 1.0b4: the AlBook reads back 0xB8010000
 * whole, its run 7; the MDD exactly what was written), so S->fbBase comes off and nothing is masked: through run 33
 * these reads kept 28 bits, which on the AlBook's map would hide a register that dropped the top four (QD Accel
 * 1.0b4's reason for comparing whole) */
static UInt32 Rd2DOff(UInt32 reg)
{
    return RR(reg) - S->fbBase;
}

static void CpLogRegs(const char *tag, const RvCpRegs *s)
{
    char o[300];
    LogF("  the CP %s:", tag);
    DecodeRBBM(s->rbbm, o, (int)sizeof(o));
    LogF("    RBBM_STATUS 0x%08lX: %s", (unsigned long)s->rbbm, o);
    RvDecodeCSQCntl(s->csqCntl, o, (int)sizeof(o));
    LogF("    CP_CSQ_CNTL 0x%08lX: %s", (unsigned long)s->csqCntl, o);
    RvDecodeCSQMode(s->csqMode, o, (int)sizeof(o));
    LogF("    CP_CSQ_MODE 0x%08lX: %s", (unsigned long)s->csqMode, o);
    RvDecodeCSQStat(s->csqStat, o, (int)sizeof(o));
    LogF("    CP_CSQ_STAT 0x%08lX: %s", (unsigned long)s->csqStat, o);
    RvDecodeCPStat(s->cpStat, o, (int)sizeof(o));
    LogF("    CP_STAT 0x%08lX: %s (RSIU and CP_BUSY are this chip at rest: CP Test v2)", (unsigned long)s->cpStat, o);
    RvDecodeMECntl(s->meCntl, o, (int)sizeof(o));
    LogF("    CP_ME_CNTL 0x%08lX: %s", (unsigned long)s->meCntl, o);
    RvDecodeRBCntl(s->rbCntl, o, (int)sizeof(o));
    LogF("    CP_RB_CNTL 0x%08lX: %s", (unsigned long)s->rbCntl, o);
    LogF("    CP_RB_BASE 0x%08lX; RB_RPTR %lu, RB_WPTR %lu (%s); RB_WPTR_DELAY 0x%08lX; RB_RPTR_ADDR 0x%08lX; "
         "SCRATCH_UMSK 0x%08lX (scratch writeback %s)", (unsigned long)s->rbBase, (unsigned long)(s->rbRptr & RB_PTR_MASK),
         (unsigned long)(s->rbWptr & RB_PTR_MASK), (s->rbRptr & RB_PTR_MASK) == (s->rbWptr & RB_PTR_MASK) ? "equal: empty" :
         "NOT equal: work queued", (unsigned long)s->rbWptrDelay, (unsigned long)s->rbRptrAddr, (unsigned long)s->umsk,
         (s->umsk & 0xFFUL) ? "ON" : "off");
}

/* F5 off until restart, with the reason; the engine itself stays on */
static void RingRefuse(const char *why)
{
    S->ring.failed = 1;
    RvFmt(S->ring.why, (int)sizeof(S->ring.why), "%s", why);
    LogF("F5 (the ring) is OFF until restart: %s. Frames go through MMIO, as without F5.", why);
}

/* The CP up with the ring (CP Test v2's sequence, which passed on this card) and self-tested through it: a PACKET0 to
 * SCRATCH_REG0 after an MMIO control write, drained, read back (Linux's r100_ring_test). The caller waited for idle.
 * Returns whether the ring may be used. A self-test that fails stops the CP: clean, F5 is off and the engine goes on
 * through MMIO; not clean, the engine goes off (the CP would resume mid-stream, and is never reset). The boot's first
 * bring-up logs every CP register decoded, as found and as programmed; later ones (each new F5 context after the CP
 * was stopped, R3xx RAVE Test's every scene) log a line, and everything only if something fails. */
static Boolean CpBringUp(void)
{
    RvCpRegs s, a;
    const char *what, *mine;
    long r = 0;
    int bad = 0, first = -1, zeros = 0;
    UInt32 cntl, csq, val, got = 0, tb0;
    Boolean ok, verbose, boot1, own = false;
    char why[200];

    S->ring.bringUps++;
    boot1 = S->ring.bringUps == 1;
    verbose = boot1 || gDiag;                   /* the boot's first in full; DIAG28: and every one in its window */
    LogF("F5: bringing the command processor up (bring-up %lu this boot) with a %lu KB ring at VRAM 0x%08lX%s",
         (unsigned long)S->ring.bringUps, (unsigned long)(S->ring.dwords >> 8), (unsigned long)S->ring.off,
         S->ring.dry ? " (DRY RUN: the CP is simulated, no microcode, no self-test value)" : "");
    LinkAgain();                                /* the fence by the link as it is now: the ring's fill below needs it */
    DryLossTest();                              /* a dry run's test only ("R3xx RAVE Dry Loss"): bring-up 12 finds a loss */
    (void)ChipLosses();                         /* (its count stays in S->ring.losses: the last moment to see a loss) */
    if (boot1 || (S->bus.have && S->ring.losses != S->bus.losses))      /* iBook run 23: the boot's first, or the first
                                                 * since a loss (BusLog's own test, before BusLog logs it): the CP as
                                                 * found and as programmed in full, as at the boot's first (1.0b3's
                                                 * window opened here too; 1.0 takes it out, this log stays) */
        verbose = true;
    BusLog();                                   /* iBook run 19: the boot's first, and the first after each loss */
    if (Gestalt('ATI ', &r) == noErr || Gestalt('ATIl', &r) == noErr) {
        RingRefuse("ATI's own accelerator is engaged (Gestalt 'ATI ' or 'ATIl'): it may own the CP");
        return false;
    }
    /* as found (a dry run judges its simulated CP too): anyone's queue on, work, or a ring with work queued refuses;
     * the engine's own ring as its stop left it does not (RB_RPTR moved, RB_WPTR at the last commit: hardware run 5) */
    DIAG(("D   bring-up: starting RvCpRead (reads the CP's registers as found)"));
    RvCpRead(&s);
    what = RvCpInUse(&s);
    mine = RvCpNotOurs(&s, &S->ring, S->ring.progBase);     /* (the ring may be somewhere else since: HeadHold) */
    if (what && !mine) {
        own = true;
        what = NULL;
    }
    if (verbose || what) CpLogRegs("as found", &s);
    if (what) {
        if (S->ring.cntl) LogF("  not the engine's own stopped ring: %s", mine);
        RvFmt(why, (int)sizeof(why), "the CP is in use (%s)", what);
        RingRefuse(why);
        return false;
    }
    if (own)
        LogF("  the CP as the engine's own stop left it: RB_RPTR %lu, RB_WPTR %lu (the last commit), the ring's registers "
             "as programmed, nothing at work; turning the queue off moves RB_RPTR on this chip (hardware run 5), so "
             "this is the stop's footprint, not work: programmed over", (unsigned long)(s.rbRptr & RB_PTR_MASK),
             (unsigned long)(s.rbWptr & RB_PTR_MASK));
#if RV_DIAG32
    /* AlBook run 32 (the cpdown region's end): the old drivers' re-init before the microcode, the CP not yet started,
     * at a frame's start only (RingForFrameStart); it forces the clocks, which run 31 did after the self-test, and sets
     * the cache mode (if it is skipped, the cache mode is set after the self-test, as in run 31). AlBook run 35: the
     * registers' address goes in as a number (W1 names a read that returned it plus the register's offset); nothing
     * the re-init reaches names the aperture itself (hosttest/audit_reads.py: only RR loads through it) */
    if (!ReInit32(S->mmio)) return false;
#endif
    if (!S->ring.dry) {
        what = RvCpLeftovers(&s);
        if (what && verbose)
            LogF("  an idle owner's leftovers: %s; programmed over (Linux's r100_restore_sanity clears them)", what);
        DIAG(("D   bring-up: starting RvCpUcodeLoad (loads the R300 microcode, 256 words, and reads it back)"));
        bad = RvCpUcodeLoad(&first, &zeros);
        if (verbose || bad)
            LogF("  the R300 microcode loaded and read back: %d of 256 words differ%s", bad,
                 bad ? (zeros == 256 ? " (all read zero)" : " (the first is logged below)") : " (exact)");
        if (bad) {
            UInt32 gh, gl, wh, wl;
            RvCpUcodeWord(first, &gh, &gl, &wh, &wl);
            LogF("  the first word that differs: %d, read back %02lX:%08lX, the microcode's %02lX:%08lX (DATAH:DATAL)",
                 first, (unsigned long)gh, (unsigned long)gl, (unsigned long)wh, (unsigned long)wl);
            RingRefuse("the CP's microcode did not read back as loaded");
            return false;
        }
        if (boot1) S->ring.foundScratch = RR(R_SCRATCH_REG0);      /* queued: the engine is idle (the caller waited) */
    }
    DIAG(("D   bring-up: starting RvRingFill (fills the ring with no-ops: %lu KB of VRAM from 0x%08lX, written by the "
          "CPU through the aperture)", (unsigned long)(S->ring.dwords >> 8), (unsigned long)S->ring.off));
    RvRingFill();
    cntl = RvRingCntl(RvRingL2(S->ring.dwords), 9, 1);
    S->ring.cntl = cntl;
    S->ring.baseSet = 0;
    DIAG(("D   bring-up: starting RvCpProgram (programs the CP, r100_cp_init's sequence, and reads it back)"));
    ok = RvCpProgram(RingGPU(), cntl, &a);
    if (!S->ring.dry && (verbose || !ok)) CpLogRegs("programmed (r100_cp_init's sequence)", &a);
    if (!ok) {
        RingRefuse("the ring's registers did not read back as written");
        return false;
    }
    S->ring.progBase = RingGPU();
    S->ring.baseSet = 1;                        /* CP_RB_BASE read back as the ring's: ChipLosses can see the next loss */
    RvHwRingReset();
    S->ring.up = 1;
    S->ring.paused = 0;
    DIAG(("D   bring-up: starting RvCpStart (starts the CP's queue)"));
    csq = RvCpStart();
    DIAG(("D   bring-up: starting the self-test (writes SCRATCH_REG0 through the ring, drains the ring, reads it back)"));
    /* the self-test, through the engine's own ring path (Fifo/Out, the commit, the drain). SCRATCH_REG0 is queued:
     * read and written only with the engine idle. Both values are PACKET2s should the CP ever take one for a header. */
    val = 0x805A0000UL | (S->ring.bringUps & 0xFFFFUL);
    WR(R_SCRATCH_REG0, val ^ 0x00FF0000UL);
    gRvWhere = "the ring's self-test";
    tb0 = RvTB();
    ok = (csq >> 28) == (CSQ_PRIBM_INDDIS >> 28) && RvHwRing(1) && Fifo(1);
    if (ok) {
        Out(R_SCRATCH_REG0, val);
        ok = RvHwRingDrained(kTimeoutUs);
    }
    if (ok && !S->ring.dry) got = RR(R_SCRATCH_REG0);
    if (ok && (S->ring.dry || got == val)) {
        RvHwRing(0);
        LogF("F5: the command processor is UP: SCRATCH_REG0 0x%08lX written through the ring%s; the self-test took %lu us "
             "(the FIFO's wait, the commit and the CP's run); the ring at %lu, the CP done to %lu",
             (unsigned long)val, S->ring.dry ? " (simulated)" : " and read back", (unsigned long)TBtoUs(RvTB() - tb0),
             (unsigned long)S->ring.w, (unsigned long)S->ring.done);
        /* AlBook run 31: every engine clock forced on before the first draw, the engine idle (the self-test drained the
         * ring); the bring-up itself as in run 30. Its lines say how they read; the frame goes on either way, since
         * the clocks are the run's question, not a condition of the CP. Then the cache mode's bits, as Linux's resume
         * sets them after its clocks (r300_clock_startup, then r300_gpu_init). DIAG32 (run 32): the re-init forced the
         * clocks before the microcode, and set the cache mode unless it was skipped; then the cache mode is set here,
         * as in run 31 */
#if !RV_DIAG32
        (void)ClkForce("the CP's bring-up");
        CacheModeSet("the CP's bring-up");
#else
        if (!gW32Cache) CacheModeSet(gW32Read ? "the CP's bring-up, after the re-init's reads" :
                                     "the CP's bring-up, the re-init skipped");
#endif
        if (verbose) LogFlush(true);
        return true;
    }
    RvHwRingDrop();
    if (!RvEngineOn()) return false;            /* RvFail stopped the CP and logged it: nothing more is written */
    RvDecodeCSQCntl(csq, why, (int)sizeof(why));
    LogF("F5: the self-test FAILED: %s; SCRATCH_REG0 0x%08lX, wanted 0x%08lX (the MMIO control wrote 0x%08lX); "
         "CP_CSQ_CNTL after the start 0x%08lX (%s)", (csq >> 28) != (CSQ_PRIBM_INDDIS >> 28) ? "the queue did not start" :
         ok ? "the value did not land" : "the CP did not finish the ring", (unsigned long)got, (unsigned long)val,
         (unsigned long)(val ^ 0x00FF0000UL), (unsigned long)csq, why);
    RvCpRead(&s);
    CpLogRegs("after the self-test", &s);
    if (!CpDown("its self-test failed")) {
        EngineOff("the command processor did not stop clean after its self-test failed");
        return false;
    }
    if (!S->ring.dry) WR(R_SCRATCH_REG0, S->ring.foundScratch);
    RingRefuse("the ring's self-test failed (the CP stopped clean)");
    LogFlush(true);
    return false;
}

/* The ring's VRAM, once a boot, early (a context's creation asks when its features have F5), before textures fill the
 * arena: owner 0:0, so no process's exit and no dead-process sweep frees it. 2026-12-27: asked for again when a second
 * display's memory had to go where it was (HeadHold). By then textures may have filled the arena, so finding no place
 * is not for good: the next frame asks again, and until then frames go through MMIO */
static Boolean RingAlloc(void)
{
    if (!RvEngineOn() || S->ring.failed) return false;
    if (S->ring.off) return true;
    S->ring.dwords = RV_RING_DWORDS;
    S->ring.off = RvAllocGet(&S->alloc, RV_RING_DWORDS * 4UL, RV_RING_DWORDS * 4UL, 0, 0, RV_AK_RING, 0);
    if (!S->ring.off) {
        if (!S->holds) RingRefuse("no 256 KB of the arena for the ring");
        else if (ONCE(37, 0))
            LogF("F5: no 256 KB of the arena are free for the ring, which had to make room for a second display: frames go "
                 "through MMIO until there are");
        return false;
    }
    LogF("F5: the ring is VRAM 0x%08lX-0x%08lX (%lu dwords), the arena's for this boot (owner 0:0)",
         (unsigned long)S->ring.off, (unsigned long)(S->ring.off + RV_RING_DWORDS * 4UL - 1),
         (unsigned long)RV_RING_DWORDS);
    return true;
}

/* The CP is ready for a frame: as the last frame's end left it (RvCpNotOurs on nine registers, a few us: its queue off,
 * the ring's registers as programmed, RB_WPTR at the last commit, RB_RPTR anywhere in the ring since turning the queue
 * off moves it on this chip: hardware run 5; nothing at work; RingForFrame's resume then sets both pointers unless
 * they read as left), or brought up: at the first F5 frame after no
 * context used the ring, or when something changed it (a sleep, the display driver; 64 of those a boot, then F5 is
 * off). If the engine's own CP is found with a queue on and its registers changed, it is stopped first (it is never
 * left running on a ring the engine no longer knows). Called with the 3D state written (RenderStart), so the wait for
 * idle before a bring-up meets an initialised engine. Returns whether this frame may use the ring. */
static Boolean CpReady(void)
{
    RvCpRegs s;
    const char *why;
    if (!RingAlloc()) return false;
    if (S->ring.up) {
        RvCpReadLite(&s);                       /* a dry run reads its simulated CP: the same judgement */
        why = RvCpNotOurs(&s, &S->ring, RingGPU());
        if (!why) return true;
        S->ring.lost++;
        LogF("F5: the command processor is not as the last frame left it (%s; %lu time(s) this boot); the last commit "
             "%lu", why, (unsigned long)S->ring.lost, (unsigned long)S->ring.committed);
        RvCpRead(&s);
        CpLogRegs("found at the frame's start", &s);
        RvHwRingDrop();
        if ((s.csqCntl >> 28) && s.rbBase == RingGPU()) {           /* the engine's CP, a queue on: stop it first */
            if (!CpDown("it was not as the last frame left it")) {
                EngineOff("the command processor did not stop clean when it was found changed");
                return false;
            }
        }
        S->ring.up = 0;
        S->ring.paused = 0;
        if (S->ring.lost >= 64) {
            RingRefuse("the command processor was found changed 64 times this boot");
            return false;
        }
    }
    if (!WaitIdle3D()) return false;            /* the engine idle and no draw open before the CP is touched */
    return CpBringUp();
}

/* F8: a frame's swap queued and left running (RenderEnd). gate: it holds a copy to the screen, after which the 2D
 * engine must hold so/sp (the back buffer's offset and pitch in bytes) and dof/dp (the screen's), SwapGate's values */
static void FlightQueue(int gate, UInt32 so, UInt32 sp, UInt32 dof, UInt32 dp)
{
    S->ring.flight = 1;
    S->ring.flightBy = gInfo.me;
    S->ring.flightGate = (UInt32)gate;
    S->ring.flightSO = so;
    S->ring.flightSP = sp;
    S->ring.flightDO = dof;
    S->ring.flightDP = dp;
    S->ring.flightHand = S->ring.handovers;
    S->ring.queued++;
    gInfo.queued++;
}

/* F8: a queued swap's tail, by whoever first finds the CP done with it (RingOff after its drain, QASync after its
 * wait): what RvFinish2D did with the CPU waiting at the frame's end. The 2D destination cache seen idle (the stream
 * flushed it: RvSeqCopyDone), the HDP read buffer invalidated so the CPU's next reads of VRAM see the copy, and the
 * swap's gate read back after the fact: the 2D engine must hold the back buffer and the screen as the queued copy set
 * them (SwapGate's judgement, made after the copy instead of before it). Read only if this copy queued it, no other
 * copy has written since (another copy's writes would make the reading say nothing), the screen is still as the copy
 * found it (SurfStill: a display change between the copy and the reading is the display driver's writing), and not in
 * a dry run (SwapGate's rule: the simulated registers do not split the pitch/offsets). A mismatch turns F8 off until
 * restart, not the engine (review 4): the copy is made by now and cannot be judged, and from the next frame every
 * frame waits for its swap again, with SwapGate judging the 2D engine before each copy as it did before F8; if the
 * writes really do not land, SwapGate turns the engine off then. Returns false if the engine went off. */
static Boolean FlightTail(void)
{
    AbsoluteTime t0;
    UInt32 so, sp, dof, dp;
    if (!S->ring.flight) return true;
    S->ring.flight = 0;
    gInfo.settled++;
    t0 = UpTime();
    while (RR(R2D_DSTCACHE_CTLSTAT) & R2D_DC_BUSY)
        if (RvElapsedUs(t0) > kTimeoutUs) {
            EngineOff("F8: the 2D destination cache stayed busy after a queued swap");
            return false;
        }
    RvHdpInvalidate();
    if (!S->ring.flightGate) return true;
    if (S->ring.flightBy != gInfo.me || S->ring.handovers != S->ring.flightHand || S->dryRun || !SurfStill()) {
        gInfo.gateSkipped++;
        return true;
    }
    if (S->ring.flightGate == 2) {              /* P1c: a queued flip (F10): CRTC_OFFSET must name the buffer it wrote */
        UInt32 v = RR(R_CRTC_OFFSET);
        if (v & CRTC_OFFSET_PENDING) {          /* written, not yet taken: what a pending register reads back is not
                                                 * known on this card, so not judged (the next frame's start waits for
                                                 * it and reads it then: FlipFrame) */
            gInfo.gateSkipped++;
            return true;
        }
        if ((v & CRTC_OFFSET_MASK) == (S->ring.flightSO & CRTC_OFFSET_MASK)) {
            gInfo.gateAfter++;
            return true;
        }
        gInfo.gateDiffer++;
        if (ONCE(14, 0))
            LogF("F8: after a queued flip CRTC_OFFSET reads 0x%08lX, where the flip wrote 0x%08lX: written by someone "
                 "else since (the next frame's start finds which buffer CRTC1 shows)", (unsigned long)v,
                 (unsigned long)S->ring.flightSO);
        return true;
    }
    so = Rd2DOff(R2D_SRC_OFFSET);
    sp = RR(R2D_SRC_PITCH) & 0x3FFFUL;
    dof = Rd2DOff(R2D_DST_OFFSET);
    dp = RR(R2D_DST_PITCH) & 0x3FFFUL;
    if (so == S->ring.flightSO && sp == S->ring.flightSP && dof == S->ring.flightDO && dp == S->ring.flightDP) {
        gInfo.gateAfter++;
        return true;
    }
    gInfo.gateDiffer++;
    if (!S->ring.f8Off) {
        S->ring.f8Off = 1;
        RvFmt(S->ring.f8Why, (int)sizeof(S->ring.f8Why), "after a queued copy the 2D engine held source 0x%08lX pitch "
              "%lu, destination 0x%08lX pitch %lu; the copy set back buffer 0x%08lX pitch %lu, screen 0x%08lX pitch %lu",
              (unsigned long)so, (unsigned long)sp, (unsigned long)dof, (unsigned long)dp,
              (unsigned long)S->ring.flightSO, (unsigned long)S->ring.flightSP, (unsigned long)S->ring.flightDO,
              (unsigned long)S->ring.flightDP);
        LogF("SWAP GATE (after a queued swap, F8): F8 is OFF until restart: %s. From the next frame every frame waits "
             "for its swap again, and SwapGate judges the 2D engine before each copy, as before F8; the engine stays on",
             S->ring.f8Why);
    }
    return true;
}

/* F8: before anyone waits for a queued swap, does the CP still run the ring (RvCpRunsOurs, nine registers)? A sleep
 * resets it, and a wait for a CP that will never reach the commit would end in a timeout that turns the engine off.
 * It is given up only when the CP's queue reads OFF, which is what a reset leaves: its work given up as done (the next
 * frame draws the screen again), the CP counted as found changed and marked down (ring.up 0: nothing more is written
 * to it, and no pause), and every copy back on MMIO (rv_hw.c's Claim); the next frame's CpReady then brings it up
 * again. A CP whose queue is on but which does not read as the ring's is not given up (review 5): pausing a CP that
 * does run would cut a packet in two and wedge the engine, so it is logged and waited for as before F8 (a timeout
 * then turns the engine off with every register logged). Never in a dry run (its CP finishes at each commit).
 * Returns true if the flight was abandoned. */
static UInt32 gFlightOdd = 0;                   /* flights whose CP read with its queue on but not as they left it */
static UInt32 gFlightOddAt = 0;                 /* the last such flight (S->ring.queued when it was queued) */

static Boolean FlightLost(void)
{
    RvCpRegs s;
    const char *why;
    if (!S || !S->ring.flight || S->ring.dry || !S->ring.up || !RvHwRingPending()) return false;
    RvCpReadLite(&s);
    why = RvCpRunsOurs(&s, &S->ring, RingGPU());
    if (!why) return false;
    if ((s.csqCntl >> 28) != (CSQ_PRIDIS_INDDIS >> 28)) {
        if (gFlightOddAt != S->ring.queued && gFlightOdd < 4) {     /* once a flight: every wait asks (RingSettle) */
            gFlightOddAt = S->ring.queued;
            gFlightOdd++;
            LogF("F8: with a swap queued the command processor does not read as the ring's (%s), but its queue is on: "
                 "not a reset; not given up, waited for as usual", why);
            RvCpRead(&s);
            CpLogRegs("with the swap in flight", &s);
        }
        return false;
    }
    S->ring.flight = 0;
    S->ring.abandoned++;
    S->ring.lost++;
    gInfo.abandoned++;
    if (S->ring.abandoned <= 8) {
        LogF("F8: a queued swap was abandoned: the command processor's queue is off and it no longer runs the ring (%s; "
             "a sleep resets it); %lu time(s) this boot; the last commit %lu; the next frame brings the CP up again",
             why, (unsigned long)S->ring.abandoned, (unsigned long)S->ring.committed);
        RvCpRead(&s);
        CpLogRegs("found with the swap in flight", &s);
    }
    RvHwRingAbandon();
    S->ring.up = 0;
    S->ring.paused = 0;
    if (S->ring.lost >= 64) RingRefuse("the command processor was found changed 64 times this boot");
    return true;
}

/* rv_hw.c asks this before each of its waits for the CP (RingSettle, RingRoom): every wait for the ring, whoever makes
 * it (a context's deletion, a dead process's sweep, another process's first write, QASwapBuffers), meets FlightLost
 * first (review 1). One load when no swap is queued. */
Boolean RvFlightLost(void)
{
    return S && S->ring.flight ? FlightLost() : false;
}

/* The ring off (the CP finishes it first: after a frame's swap it already has, and this costs nothing; after F8's
 * queued swap this is where the CPU waits for it, and does its tail), then the CP's primary queue paused until the
 * next frame (Linux v2.6.30's radeon_do_cp_stop, CSQ_CNTL alone; Linux follows it with a reset of the pointers, the
 * engine with RvCpResume's at the next frame): between frames the display driver, QD Accel and every other
 * application meet a CP whose queue is off. A pause that does not read back stops it. */
static void RingOff(void)
{
    UInt32 v;
    char o[200];
    gRingCtx = NULL;
    if (S && S->ring.flight) (void)FlightLost();
    if (RvHwRingOn()) {
        if (RvHwRingPending()) (void)WaitIdle3D();  /* closed, then drained (RvWaitIdle) */
        RvHwRing(0);
    } else if (RvHwRingPending() && RvEngineOn()) {
        /* another copy's ring with work pending (F8: its process's queued swap) while this copy's ring is off: drained
         * here (WaitIdle3D's close goes through MMIO, and the handover before it waits for the CP to finish that
         * copy's ring), so that its tail and the pause below are done now. Left pending, the queue would stay on, and
         * this frame's CpReady would find the CP changed and bring it up again; 64 of those turn F5 off (review 3a) */
        (void)WaitIdle3D();
    }
    if (S && S->ring.flight && !RvHwRingPending() && RvEngineOn() && !FlightTail()) return;
    if (!S || !S->ring.up || S->ring.paused || !RvEngineOn() || RvHwRingPending()) return;
    v = RvCpPause();
    S->ring.paused = 1;
    if ((v >> 28) == (CSQ_PRIDIS_INDDIS >> 28)) {
        /* where the pause alone left RB_RPTR (run 5 saw only a stop, which also wrote CSQ_MODE 0): counted, each kind
         * said once. Not judged: the next frame's resume sets the pointers unless they are as left */
        UInt32 rp = RR(R_CP_RB_RPTR) & RB_PTR_MASK, c = S->ring.committed;
        if (!c) return;                         /* the last commit at 0: the reading could not tell the cases apart */
        if (rp == c) {
            if (gPauseKept++ == 0)
                LogF("F5: right after the pause the CP's RB_RPTR read the last commit (%lu): the pause alone keeps it on "
                     "this chip (the stop moved it to 0: hardware run 5)", (unsigned long)c);
        } else if (rp == 0) {
            if (gPauseZero++ == 0)
                LogF("F5: right after the pause the CP's RB_RPTR read 0, RB_WPTR at the last commit (%lu): the pause "
                     "alone zeroes RB_RPTR on this chip; the next resume sets both pointers", (unsigned long)c);
        } else if (gPauseElse++ == 0) {
            LogF("F5: right after the pause the CP's RB_RPTR read %lu, the last commit %lu: the pause moves it, neither "
                 "to 0 nor kept; the next resume sets both pointers", (unsigned long)rp, (unsigned long)c);
        }
        return;
    }
    RvDecodeCSQCntl(v, o, (int)sizeof(o));
    LogF("F5: the command processor's queue did not pause: CP_CSQ_CNTL 0x%08lX (%s)", (unsigned long)v, o);
    if (!CpDown("its queue did not pause")) {
        EngineOff("the command processor did not stop clean when its queue would not pause");
        return;
    }
    RingRefuse("the command processor's queue did not pause (it stopped clean)");
}

/* Each frame's first ring write after the queue is resumed: SCRATCH_REG0 = a value of this frame, drained and read
 * back (the bring-up's self-test, a few us), so the CP has shown it runs (its microcode, the ring, the resume) before
 * any of the frame's commands go to it. Both values are PACKET2s should the CP take one for a header. */
static Boolean RingProbe(UInt32 *gotOut, UInt32 *wantOut)
{
    UInt32 val = 0x80A50000UL | (++S->ring.probes & 0xFFFFUL);
    *wantOut = val;
    *gotOut = 0;
    gRvWhere = "the frame's probe of the ring";
    if (!Fifo(1)) return false;
    Out(R_SCRATCH_REG0, val);
    if (!RvHwRingDrained(kTimeoutUs)) return false;
    if (S->ring.dry) return true;
    *gotOut = RR(R_SCRATCH_REG0);               /* queued: the drain left the FIFO empty and the CP done */
    return *gotOut == val;
}

/* RenderStart, after the 3D state is written: the ring on for the rest of a frame of an F5 context whose CP is ready
 * (resumed, its pointers programmed again, and probed if it was paused; the context then counts as one of the ring's
 * users), else off. A probe or a resume that fails stops the CP (clean: F5 off for the boot; not clean: the engine
 * off). */
static void RingForFrame(RvCtx *c)
{
    RvCpRegs a;
    UInt32 csq, rp, st, got = 0, want = 0;
    int res, how = 0;
    Boolean ok = true, probe;
    const char *what = NULL;
    char o[200], o2[200];
    if (!(c->features & RV_F_RING) || !CpReady()) {
        RingOff();
        return;
    }
    if (gFenceUps != S->ring.bringUps) LinkAgain();     /* another process's copy brought the CP up (a sleep between?) */
    probe = S->ring.paused != 0;                /* a bring-up just now ran its own self-test */
    if (probe) {
        /* the resume, after a wait for idle (radeon_do_cp_start waits before its start): the queue started as the
         * last frame left it, or the ring's pointers set first (RvCpResume). Turning the queue off moves RB_RPTR on
         * this chip (hardware run 5), and a start with the pointers apart would run the last frames' ring again */
        DIAG(("D   RingForFrame: starting WaitIdle3D (waits for the engine to be idle before the CP's resume)"));
        if (!WaitIdle3D()) return;              /* a timeout: RvFail stopped the CP and turned the engine off */
        DIAG(("D   RingForFrame: starting RvCpResume (resumes the CP's queue)"));
        res = RvCpResume(RingGPU(), S->ring.cntl, &a, &how, &csq, &rp, &st);
        S->ring.paused = 0;
        if (res == RV_RESUME_OK) {
            if (how) gResumeProg++;
            else gResumeAsLeft++;
        } else if (res == RV_RESUME_PROGRAM) {
            LogF("F5: the command processor did not resume: the ring's registers did not read back as programmed "
                 "(both pointers 0); the queue was not started");
            CpLogRegs("programmed again at the resume", &a);
        } else if (res == RV_RESUME_START) {
            RvDecodeCSQCntl(csq, o, (int)sizeof(o));
            LogF("F5: the command processor did not resume (%s): its queue did not start; CP_CSQ_CNTL read back "
                 "0x%08lX (%s)", how ? "its pointers set first" : "as left", (unsigned long)csq, o);
        } else {
            RvDecodeCSQCntl(csq, o, (int)sizeof(o));
            DecodeRBBM(st, o2, (int)sizeof(o2));
            LogF("F5: the command processor did not resume (%s): RB_RPTR moved to %lu within %lu us of the start with "
                 "nothing committed, so the CP was fetching old ring contents: its queue was turned off at once; "
                 "CP_CSQ_CNTL at the start 0x%08lX (%s), RBBM_STATUS 0x%08lX (%s)", how ? "its pointers set to 0 first" :
                 "as left", (unsigned long)(rp & RB_PTR_MASK), (unsigned long)RV_RESUME_WATCH_US, (unsigned long)csq,
                 o, (unsigned long)st, o2);
        }
        if (res != RV_RESUME_OK) {
            ok = false;
            what = "its resume failed";
        }
    }
    if (ok && !RvHwRing(1)) return;             /* only after a failure (the engine is off) */
    if (ok && probe) DIAG(("D   RingForFrame: starting RingProbe (a frame's probe: SCRATCH_REG0 through the ring)"));
    if (ok && probe && !RingProbe(&got, &want)) {
        if (!RvEngineOn()) return;
        LogF("F5: a frame's probe FAILED: SCRATCH_REG0 0x%08lX, wanted 0x%08lX (%s); probes this boot %lu",
             (unsigned long)got, (unsigned long)want, RvHwRingPending() ? "the CP did not finish the ring" :
             "the value did not land", (unsigned long)S->ring.probes);
        ok = false;
        what = "a frame's probe failed";
    }
    if (!ok) {
        RvHwRingDrop();
        if (!CpDown(what)) {
            EngineOff("the command processor did not stop clean after a frame's probe or resume failed");
            return;
        }
        RingRefuse("the command processor failed a frame's resume or probe (it stopped clean)");
        return;
    }
    gRingCtx = c;
    if (!c->ringUser) {
        c->ringUser = true;
        S->ring.users++;
    }
}

/* RingForFrame at a frame's start: FrameOpen's, right after its 3D init (RvSeqInit3D), with nothing written since
 * (hosttest's HostFrameStart calls it the same way). DIAG32 (AlBook run 32): only a bring-up from here makes the
 * re-init; OpenGL's GlFrame calls RingForFrame itself in the middle of a frame, and its bring-up skips it (run 32's
 * review, finding 2; hosttest/audit_unwedge.py holds both callers to this) */
static void RingForFrameStart(RvCtx *c)
{
#if RV_DIAG32
    gW32AtStart = true;
#endif
    RingForFrame(c);
#if RV_DIAG32
    gW32AtStart = false;
#endif
}

/* A context that drew through the ring goes (its deletion, its process's end). When it was the last one, the CP is
 * stopped clean (CP Test v2's stop: CSQ_CNTL and CSQ_MODE 0, logged decoded) and SCRATCH_REG0 put back as the first
 * bring-up found it; the ring's registers and the microcode stay. The display driver, QD Accel and other applications
 * then meet a stopped CP, and the next F5 context brings it up again. One that does not stop clean turns the engine
 * off. AlBook run 31: after a clean stop, here or before (ClkPutBackStopped), the engine clocks go back as the
 * bring-up found them. */
static void RingRelease(RvCtx *c)
{
    if (!c->ringUser) return;
    c->ringUser = false;
    if (S->ring.users) S->ring.users--;
    if (S->ring.users) return;
    if (!S->ring.up || !RvEngineOn()) {         /* the CP stopped before (AlBook run 31: the clocks back unless that */
        ClkPutBackStopped();                    /* stop was not clean) */
        return;
    }
    RingOff();
    if (!S->ring.up) {                          /* RingOff's pause failed and already stopped it */
        ClkPutBackStopped();
        return;
    }
    if (!CpDown("no context uses the ring now")) {
        EngineOff("the command processor did not stop clean when no context used the ring any more");
        return;
    }
    if (!S->ring.dry) WR(R_SCRATCH_REG0, S->ring.foundScratch);
    ClkPutBack("no context uses the ring now");     /* AlBook run 31: the clocks as the bring-up found them */
}
/* HOSTTEST-END cp */


/* HOSTTEST-BEGIN head */
/* ==== a second display's memory (2026-12-27; DESIGN.md "A second display") ==========================================
 * With an external display as an extended desktop, ATI's driver keeps that display's picture at the start of the second
 * head's half of VRAM: 0x02010000 on the PowerBook5,4 and 0x01010000 on the PowerBook6,7, the first megabytes of the
 * engine's arena, where the ring is; 0x04010000 on the 9600, in the arena's upper region. Through the build of
 * 2026-12-27 00:20, 3D was off until restart when such a display was on at the first load, and when one came later the
 * engine only said so in its log: Mac OS would have drawn over the ring and the running game's buffers.
 * Now that memory is held back while the display is on: one record of the allocator's (owner 0:0) that no program can
 * be given, with the ring placed anew beside it.
 *   - At every context's creation the registers are read, and the memory is held, moved or given back (HeadHold).
 *     CheckDevice judges the same and changes nothing (HeadCan).
 *   - At every frame's start one register is read (HeadLook), and the others if the display is on. A display change
 *     takes the driver 4 to 6 s in which no program runs (AlBook run 56's log of the 2D extension), so the GPU has long
 *     finished the last frame when Mac OS first draws in the new picture. Memory that nobody uses is held back on the
 *     spot, and the game goes on (the 9600's: textures fill the upper region from its top). If the ring or a buffer is
 *     there, the engine stops before anything is read or written there again (HeadOff); it comes back, without a
 *     restart, once the programs that had its memory have quit (HeadBack).
 * Mirrored, CRTC2 shows the main screen's own picture, clear of the arena, and nothing is held. */

/* the least the engine must keep clear of now (most 0), or with room for the display's largest picture (most): the
 * display's picture with its cursor image, and any surface in use over the arena, where the CPU's writes would be
 * swapped or tiled. RvHoldPlan's answer: 0 nothing, 1 *hold, -1 *hold but too little of the arena would be left */
static int HeadPlan(const RvHead *h, UInt32 most, RvSpan *hold)
{
    RvSpan b[9];
    int i;
    b[0] = RvHeadBusy(h, most);
    for (i = 0; i < 8; i++) {
        UInt32 lo = RR(R_SURFACE0_LOWER + 16 * i), hi = RR(R_SURFACE0_LOWER + 4 + 16 * i);
        b[i + 1].lo = b[i + 1].hi = 0;
        if (RR(R_SURFACE0_LOWER + 8 + 16 * i) == 0 && hi <= 0x1F) continue;    /* not in use (GpuCheck's rule) */
        b[i + 1].lo = lo;
        b[i + 1].hi = hi < 0xFFFFFFFFUL ? hi + 1UL : hi;
    }
    return RvHoldPlan(S->alloc.arenaOff, S->alloc.arenaOff + S->alloc.limitPages * RV_PAGE, b, 9, RV_HOLD_LEAST, hold);
}

/* may the ring be placed anew? Not while a program that still runs has a context (each has a back buffer) */
static Boolean HeadRingMoves(void)
{
    int k;
    for (k = 0; k < RV_ALLOCS; k++) {
        const RvAllocRec *r = &S->alloc.rec[k];
        if (r->size && r->kind == RV_AK_BACK && ProcessAlive(r->ownerHi, r->ownerLo)) return false;
    }
    return true;
}

/* the first record in w that stays where it is: a running program's, or the ring when it may not move; NULL: none. (The
 * records of programs that have ended go at the next sweep, and the piece held now is given up for the new one) */
static const RvAllocRec *HeadInWay(const RvSpan *w, Boolean moves)
{
    int k;
    for (k = 0; k < RV_ALLOCS; k++) {
        const RvAllocRec *r = &S->alloc.rec[k];
        if (!r->size || r->kind == RV_AK_HEAD || r->off >= w->hi || r->off + r->size <= w->lo) continue;
        if (r->kind == RV_AK_RING ? !moves : ProcessAlive(r->ownerHi, r->ownerLo)) return r;
    }
    return NULL;
}

/* What a new context needs done, judged with nothing changed. KEEP: nothing (no display in the arena and nothing held,
 * or what is held covers it); TAKE: *want held instead of what is; GIVE: what is held given back; NO: no 3D beside this
 * display (*who the record in the way, or NULL: too little of the arena would be left). *moves: the ring may move */
enum { HEAD_KEEP = 0, HEAD_TAKE, HEAD_GIVE, HEAD_NO };
static int HeadJudge(const RvHead *h, RvSpan *want, Boolean *moves, const RvAllocRec **who)
{
    RvSpan least;
    int k = HeadPlan(h, 0, &least);
    *who = NULL;
    *moves = false;
    *want = least;
    if (k == 0 && !S->holdSize) return HEAD_KEEP;
    if (k > 0 && S->holdSize && least.lo >= S->holdOff && least.hi <= S->holdOff + S->holdSize) return HEAD_KEEP;
    *moves = HeadRingMoves();
    if (k == 0) return HEAD_GIVE;
    if (k < 0) return HEAD_NO;
    if (HeadPlan(h, HeadMost(), want) > 0 && !HeadInWay(want, *moves)) return HEAD_TAKE;
    *want = least;
    *who = HeadInWay(want, *moves);
    return *who ? HEAD_NO : HEAD_TAKE;
}

/* the display named in the log when it comes, changes or goes: each once a boot, whichever process sees it first */
static void HeadNote(const RvHead *h)
{
    RvHead *n = &S->headNoted;
    if (h->on == n->on && h->at == n->at && h->len == n->len) return;
    if (h->on)
        LogF("a second display is on (CRTC2_GEN_CNTL 0x%08lX): its picture is at VRAM 0x%08lX", (unsigned long)h->gen,
             (unsigned long)h->at);
    else LogF("the second display is off");
    *n = *h;
}

/* what is held, for this process's check of the ring in a dry run (rv_ring.c RvRingAudit): no packet may name it */
static void HeadAudit(void)
{
    gRvAudit.xlo = S->holdSize ? S->fbBase + S->holdOff : 0;
    gRvAudit.xhi = S->holdSize ? S->fbBase + S->holdOff + S->holdSize : 0;
}

/* [w->lo, w->hi) held; the pages must be free. Returns whether they were */
static Boolean HeadTake(const RvSpan *w)
{
    UInt32 off = RvAllocAt(&S->alloc, w->lo, w->hi - w->lo, 0, 0, RV_AK_HEAD, 0);
    if (!off) return false;
    S->holdOff = off;
    S->holdSize = w->hi - w->lo;
    HeadAudit();
    return true;
}

static void HeadGive(void)
{
    if (S->holdSize && !RvAllocFree(&S->alloc, S->holdOff))
        LogF("the memory held back for a second display, VRAM 0x%08lX, had no record", (unsigned long)S->holdOff);
    S->holdOff = S->holdSize = 0;
    HeadAudit();
}

/* the ring given up, to be placed anew (RingAlloc, at the same creation): the CP stopped first if programs that ended
 * left it up, as RingRelease stops it. False: it did not stop clean, and the engine is off */
static Boolean HeadRingDown(void)
{
    if (S->ring.up) {
        RingOff();
        if (!S->ring.up) {                      /* RingOff's pause failed and already stopped it */
            ClkPutBackStopped();
        } else if (!CpDown("the ring is placed anew for a second display")) {
            EngineOff("the command processor did not stop clean when the ring had to move for a second display");
            return false;
        } else {
            if (!S->ring.dry) WR(R_SCRATCH_REG0, S->ring.foundScratch);
            ClkPutBack("the ring is placed anew");
        }
    }
    S->ring.users = 0;
    if (S->ring.off && !RvAllocFree(&S->alloc, S->ring.off))
        LogF("the ring, VRAM 0x%08lX, had no record", (unsigned long)S->ring.off);
    S->ring.off = 0;
    return RvEngineOn() != 0;
}

static UInt32 gHeadNoN = 0;                     /* how often this process said "NO 3D beside this second display" */

/* Before a context is made (ended programs' memory swept, the ring not yet asked for): the second display's memory held
 * back, moved or given back, as the display is now. False: no context beside it (logged) */
static Boolean HeadHold(void)
{
    RvHead h;
    RvSpan w;
    const RvAllocRec *who;
    Boolean moves, ring;
    int act;
    HeadRead(&h);
    HeadNote(&h);
    act = HeadJudge(&h, &w, &moves, &who);
    if (act == HEAD_KEEP) return true;
    if (act == HEAD_NO) {
        if (gHeadNoN >= 8) return false;        /* (said 8 times by this process: every texture it makes asks) */
        gHeadNoN++;
        if (who)
            LogF("NO 3D beside this second display: its picture takes VRAM 0x%08lX-0x%08lX of the engine's memory, where %s "
                 "has 0x%08lX-0x%08lX. It works again when that program has quit", (unsigned long)w.lo,
                 (unsigned long)(w.hi - 1UL), who->kind == RV_AK_RING ? "the ring of a program that is drawing" :
                 "a running program", (unsigned long)who->off, (unsigned long)(who->off + who->size - 1UL));
        else
            LogF("NO 3D beside this second display: its picture takes VRAM 0x%08lX-0x%08lX of the engine's memory and leaves "
                 "no piece of %lu MB beside it", (unsigned long)w.lo, (unsigned long)(w.hi - 1UL),
                 (unsigned long)(RV_HOLD_LEAST >> 20));
        LogFlush(true);
        return false;
    }
    /* the ring is placed anew only where that is of use: out of the display's way (it may move then, or HeadJudge had
     * said no), or back to the arena's start, if the memory given back is there */
    ring = S->ring.off && (act == HEAD_GIVE ? S->ring.off > S->holdOff :
                           S->ring.off < w.hi && S->ring.off + RV_RING_DWORDS * 4UL > w.lo);
    if (ring && moves && !HeadRingDown()) return false;
    if (act == HEAD_GIVE) {
        LogF("no second display's picture is in the engine's memory any more: VRAM 0x%08lX-0x%08lX is given to programs "
             "again%s", (unsigned long)S->holdOff, (unsigned long)(S->holdOff + S->holdSize - 1UL),
             !ring ? "" : moves ? ", and the ring placed anew" : "; the ring stays where it is, a program is drawing");
        HeadGive();
        return true;
    }
    HeadGive();
    if (!HeadTake(&w)) {
        LogF("NO 3D beside this second display: VRAM 0x%08lX-0x%08lX could not be held back", (unsigned long)w.lo,
             (unsigned long)(w.hi - 1UL));
        LogFlush(true);
        return false;
    }
    S->holds++;
    if (h.on)
        LogF("the second display's picture, %lu rows of %lu pixels at %lu bits, is in the engine's memory: VRAM 0x%08lX-"
             "0x%08lX is held back while it is on (time %lu this boot), %lu KB of the arena are left%s",
             (unsigned long)h.rows, (unsigned long)h.pitch, (unsigned long)h.bpp, (unsigned long)w.lo,
             (unsigned long)(w.hi - 1UL), (unsigned long)S->holds, (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10),
             ring ? "; the ring is placed anew" : "");
    else                                        /* (ATI's driver clears a display's surface with the display) */
        LogF("a surface in use covers VRAM 0x%08lX-0x%08lX of the engine's memory, with no second display on: held back while "
             "it is in use (time %lu this boot), %lu KB of the arena are left%s", (unsigned long)w.lo,
             (unsigned long)(w.hi - 1UL), (unsigned long)S->holds, (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10),
             ring ? "; the ring is placed anew" : "");
    LogFlush(true);
    return true;
}

/* CheckDevice's: would a context be made now? HeadHold's judgement, nothing changed and nothing logged */
static Boolean HeadCan(void)
{
    RvHead h;
    RvSpan w;
    const RvAllocRec *who;
    Boolean moves;
    HeadRead(&h);
    return HeadJudge(&h, &w, &moves, &who) != HEAD_NO;
}

/* A display's picture is where the running programs' buffers or the ring are: the engine stops, for every process, with
 * nothing more sent to the GPU (the CP has long finished what it was given), until those programs have quit (HeadBack);
 * until restart if the CP does not stop clean. The programs are answered as after a timeout (OffAnswer) */
static void HeadOff(const RvHead *h)
{
    char why[120];
    S->headStops++;
    RvFmt(why, (int)sizeof(why), "a second display came on with its picture at VRAM 0x%08lX-0x%08lX, where a running "
          "program's memory is", (unsigned long)h->at, (unsigned long)(h->at + h->len - 1UL));
    if (EngineStop(why, "until every program that draws in 3D has quit")) S->headOff = 1;
}

/* At every frame's start, before anything is sent: false when the engine has just stopped. The picture alone is looked
 * at: a surface comes and goes with it, and what is held at a creation covers both */
static Boolean HeadLook(void)
{
    RvHead h;
    RvSpan b, w, wide;
    UInt32 lo = S->alloc.arenaOff, hi = lo + S->alloc.limitPages * RV_PAGE;
    if (S->dryRun) HeadAudit();                 /* (another program's creation may have moved it) */
    HeadRead(&h);
    if (!h.on) return true;
    b = RvHeadBusy(&h, 0);
    if (RvHoldPlan(lo, hi, &b, 1, 0, &w) == 0) return true;             /* clear of the arena (mirrored) */
    if (S->holdSize && w.lo >= S->holdOff && w.hi <= S->holdOff + S->holdSize) return true;     /* held already */
    HeadNote(&h);
    HeadGive();                                 /* (what an earlier display took; the creation after a stop judges anew) */
    b = RvHeadBusy(&h, HeadMost());
    (void)RvHoldPlan(lo, hi, &b, 1, 0, &wide);  /* (never empty: the picture alone was not. Not &b: it is read) */
    if (HeadTake(&wide) || HeadTake(&w)) {
        S->holds++;
        LogF("the second display's picture is in the arena, in memory nobody uses: VRAM 0x%08lX-0x%08lX is held back while "
             "it is on (time %lu this boot), and the program goes on", (unsigned long)S->holdOff,
             (unsigned long)(S->holdOff + S->holdSize - 1UL), (unsigned long)S->holds);
        LogFlush(true);
        return true;
    }
    HeadOff(&h);
    return false;
}

/* 3D back on after HeadOff, without a restart: no running program has any of the engine's memory (those that had have
 * quit, or deleted all they made: VramFrees), and the CP stopped clean. Asked as a process loads the engine, and before a
 * device or a context is judged. (The display may be on still: the creation that follows holds its memory back) */
static void HeadBack(void)
{
    UInt32 k;
    if (!S || S->state != RV_ST_OFF || !S->headOff || S->ring.up || S->ring.notClean) return;
    for (k = 0; k < (S->ext ? 2 * RV_ALLOCS : RV_ALLOCS); k++) {
        const RvAllocRec *r = k < RV_ALLOCS ? &S->alloc.rec[k] : &S->ext->a.rec[k - RV_ALLOCS];
        if (r->size && (r->ownerHi || r->ownerLo) && ProcessAlive(r->ownerHi, r->ownerLo)) return;
    }
    S->state = RV_ST_OK;
    S->headOff = 0;
    S->why[0] = 0;
    S->ring.users = 0;
    S->ring.flight = 0;                         /* a swap queued when the engine stopped: the CP was stopped after it */
    S->gpuOwner = 0;
    LogF("THE ENGINE IS ON again: every program that was drawing when the second display came on has quit or given its "
         "memory back (%lu time(s) this boot)", (unsigned long)S->headStops);
    (void)SweepDead();                          /* (its answer, how many it freed, is in its own line) */
}

/* a texture or bitmap just made is about to be placed. A program may make some before its first context, and the display's
 * memory must be held back before anything goes into the arena. With a context, a display may have come on since its last
 * frame: looked at as at a frame's start, or the texture could land in the new picture. False: it stays in RAM */
static Boolean HeadForImage(void)
{
    if (!RvEngineOn()) return true;             /* (it gets no VRAM while the engine is off: TexResident) */
    return gCtxList ? HeadLook() : HeadHold();
}

/* a call between two frames (Ready), before it sends or stores anything. No program runs during a display change, which
 * takes seconds, so the first call after one must look, whichever it is: UT's is QASync, whose wait goes through the
 * ring, and the ring can lie in the new picture [QEMU, 2026-12-27: 16 words of it written]. Inside a frame its start has
 * looked. Only deletions do not look (audit_head.py's rule 9 has the list): they give memory back, and a program that
 * makes its context anew after the change is not stopped for the old one. Without a context there is nothing to stop.
 * Task level only, as FrameOpen: the log, the allocator. False when the engine has just stopped */
static Boolean HeadBetween(void)
{
    const RvCtx *c;
    if (!gCtxList) return true;
    for (c = gCtxList; c; c = c->nextCtx) if (c->inFrame) return true;
    return CurrentExecutionLevel() != kTaskLevel || HeadLook();
}
/* HOSTTEST-END head */

/* ==== the draw context's methods ==================================================================================== */

/* P1d: fog's tags, RAVE's (17-25) on every context and ATI's (1002-1009) with its interface, unless the prefs' RV_F_NOFOG
 * keeps the engine as before (17-25 only stored, 1002-1009 unknown) */
static int FogTagInt(const RvCtx *c, unsigned long t)
{
    return !(c->features & RV_F_NOFOG) && (t == kQATag_FogMode || (c->ati && t == 1002));
}

static int FogTagFloat(const RvCtx *c, unsigned long t)
{
    return !(c->features & RV_F_NOFOG) && ((t >= kQATag_FogColor_a && t <= kQATag_FogMaxDepth) ||
                                           (c->ati && t >= 1003 && t <= 1009));
}

/* P1d: what a fog tag did, in the log: each mode a tag sets, each float tag's first stores, and the first times ATI's
 * latch keeps a standard tag out (Bugdom sends 1002 per object and the IR FogMode 0 every frame: each once or twice) */
static void FogNote(RvCtx *c, unsigned long t, int r, Boolean latchWas, unsigned long iv, long v1000)
{
    static const char *const kMode[5] = { "off", "exp", "exp2", "alpha", "linear" };
    static const char *const kSlot[8] = { "colour a", "colour r", "colour g", "colour b", "start", "end", "density",
                                          "max depth (stored only)" };
    int k, isInt = t == kQATag_FogMode || t == 1002;
    if (r == RV_FOGSET_LATCHED) {
        if (ONCE(19, t)) {
            if (isInt) LogF("ctx %lu: setInt %lu = %lu ignored: ATI's fog tags (1002-1009) are in use on this context, "
                            "and R200_3D's latch then keeps 17-24 out", (unsigned long)c->id, t, iv);
            else LogF("ctx %lu: setFloat %lu = %ld/1000 ignored: ATI's fog tags (1002-1009) are in use on this context, "
                      "and R200_3D's latch then keeps 17-24 out", (unsigned long)c->id, t, v1000);
        }
        return;
    }
    if (r != RV_FOGSET_STORED) return;
    if (isInt) {
        if (ONCE(17, (t << 8) | (iv & 0xFF)))
            LogF("ctx %lu: fog %s (setInt %lu = %lu%s)", (unsigned long)c->id, kMode[c->fog.m < 5 ? c->fog.m : 0], t, iv,
                 !latchWas && c->fog.latch ? "; ATI's fog tags from now on: 17-24 ignored on this context, R200_3D's "
                 "latch" : "");
        return;
    }
    k = t >= 1003 ? (t == 1006 ? 0 : t == 1007 ? 6 : t == 1008 ? 4 : t == 1009 ? 5 : (int)(t - 1002)) :
        (int)(t - kQATag_FogColor_a);
    if (k >= 0 && k < 8 && ONCE(18, t))
        LogF("ctx %lu: fog %s = %ld/1000 (setFloat %lu = %ld/1000%s)", (unsigned long)c->id, kSlot[k],
             F1000(c->fog.v[k]), t, v1000, !latchWas && c->fog.latch ? "; ATI's fog tags from now on: 17-24 ignored "
             "on this context, R200_3D's latch" : "");
}

/* P1d: does this context show its frames by copying now (double-buffered, and not flipping)? R200_3D's 1043 acts only
 * then (its swap mode 1, which becomes 4 only once a flip has begun). Not "would it flip": a full-screen context given
 * 1043 before 1054 never flips (FlipFrame), and must still be able to turn 1043 off (independent review) */
static int CopyPresented(const RvCtx *c)
{
    return c->dbl && !(S && S->flip.on && S->flip.ctx == c->id);
}

/* P1d: setInt 1043-1047 as R200_3D does (r200_scaled_presentation.md, "What our engine must do" 2-3): 1043 only on a
 * context presented by copy (else not even stored), its slot 0 or 1 and kQAContext_Scale in the flags with it;
 * 1044-1047 the destination's left, right, top and bottom, each clamped to the screen as it is now, stored whatever
 * 1043 is. Each tag and value logged once */
static void ScaleTag(RvCtx *c, unsigned long t, unsigned long v)
{
    Rect gr = (**c->gd).gdRect;
    UInt32 lim;
    if (t == 1043) {
        if (!CopyPresented(c)) {
            if (ONCE(20, (t << 8) | 0xFE))
                LogF("ctx %lu: setInt 1043 = 0x%lX ignored: the context is %s, and R200_3D scales only a double-buffered "
                     "context shown by copy", (unsigned long)c->id, v, c->dbl ? "one that flips (F10, tag 1054)" :
                     "single-buffered");
            return;
        }
        c->scale = v != 0;
        if (c->scale) c->flags |= (UInt32)kQAContext_Scale;
        else c->flags &= ~(UInt32)kQAContext_Scale;
        if (ONCE(20, (t << 8) | (v != 0)))
            LogF("ctx %lu: setInt 1043 = 0x%lX: ATI's scaled present %s%s", (unsigned long)c->id, v, c->scale ? "on: each "
                 "frame stretched from its back buffer onto the destination 1044-1047 by the 3D engine, bilinear" :
                 "off: each frame copied 1:1", c->scale && c->pageFlip ? "; it will not flip while it is on" : "");
        return;
    }
    lim = (UInt32)(t <= 1045 ? gr.right - gr.left : gr.bottom - gr.top);
    c->dst[t - 1044] = RvScaleClamp(v, lim);
    if (ONCE(20, (t << 8) | (v & 0xFF)))
        LogF("ctx %lu: setInt %lu = %lu: the scaled destination's %s = %lu (the screen's %s %lu)", (unsigned long)c->id, t,
             v, t == 1044 ? "left" : t == 1045 ? "right" : t == 1046 ? "top" : "bottom", (unsigned long)c->dst[t - 1044],
             t <= 1045 ? "width" : "height", (unsigned long)lim);
}

static int  GlSetInt(RvCtx *c, unsigned long t, unsigned long v);     /* P2b: rv_gl.c */
static void GlMode(RvCtx *c, unsigned long v);

/* TCL's T1 (rv_tcl.c): a line "tclwin <hex call>", with "tclstate 1", logs from that state-log call every GL entry,
 * tag, [20] call and getInt 1058 for kTlWin calls (TlWinTag here and in GetIntV, TlWin in rv_gl.c GlEntry); 0 when
 * the line is absent. ReadPrefs sets it */
static UInt32 gPrefTclWin = 0;
static void TlWinTag(int kind, unsigned long tag, unsigned long v);

static void SetFloatB(TQADrawContext *dc, TQATagFloat tag, float v)
{
    RvCtx *c = Ctx(dc);
    unsigned long t = (unsigned long)tag;
    if (!c) return;
    c->snapDirty = 1;                           /* P1f: the next held triangle takes a new snapshot */
    TRACE(c, ("T setFloat %lu = %ld/1000", t, F1000(v)));
    if (gPrefTclWin) TlWinTag('f', t, (unsigned long)FBitsOf(v));
    if (FogTagFloat(c, t)) {                    /* P1d */
        Boolean was = c->fog.latch != 0;
        FogNote(c, t, RvFogSetFloat(&c->fog, t, v), was, 0, F1000(v));
        return;
    }
    if (t < kTagMax) { c->sf[t] = v; return; }
    if (c->ati && t == 1025) { c->sf[kQATag_AlphaTestRef] = v; return; }  /* ATI: AlphaTestRef under another name */
    if (c->ati && t == 1014) {                  /* P1b: unit 1's fixed blend factor, clamped as R200_3D does (stored) */
        RvS1 k;
        S1Of(c, &k);
        if (RvS1MarksFactor(&k, v)) RvS1Mark(&c->s1);     /* P1g (R4): a change marks stage 1 */
        c->mtFactor = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
        return;
    }
    if (c->gl && (t == 1093 || t == 1094)) {    /* P2c.4: the current unit's combine scales, RGB and alpha (RvGlMt) */
        c->glu[c->glUnit].scale[t - 1093] = v;
        return;
    }
    if (c->gl && t == kQATag_MultiTextureMipmapBias) {     /* P2c.4: the current unit's LOD bias (GL_EXT_texture_lod_bias,
                                                             * which the renderer advertises): logged, not applied yet
                                                             * (independent review, finding 9) */
        if (!(v == 0.0f) && ONCE(32, c->glUnit))
            LogF("ctx %lu: texture unit %d's LOD bias %ld/1000 (tag 42) is not applied yet: drawn without it",
                 (unsigned long)c->id, c->glUnit, F1000(v));
        return;
    }
    if (ONCE(1, t)) LogF("ctx %lu: setFloat %lu = %ld/1000 (unknown tag)", (unsigned long)c->id, t, F1000(v));
}

/* P2g: the tag setters are the engine's time too, which ENTER and LEAVE do not count (Apple's engine sends its GL state
 * as tags, thousands a frame): added to gHk.ours, and to gHk.setTB so the line can say how much of ours they were */
static void SetFloat(TQADrawContext *dc, TQATagFloat tag, float v)
{
    UInt32 t0 = RvTB(), d;
    SetFloatB(dc, tag, v);
    d = RvTB() - t0;
    gHk.ours += d;
    gHk.setTB += d;
}

static void SetIntB(TQADrawContext *dc, TQATagInt tag, unsigned long v)
{
    RvCtx *c = Ctx(dc);
    unsigned long t = (unsigned long)tag;
    if (!c) return;
    c->snapDirty = 1;                           /* P1f: the next held triangle takes a new snapshot */
    TRACE(c, ("T setInt %lu = 0x%lX", t, v));
    if (gPrefTclWin) TlWinTag('i', t, v);
    /* P1f: ZSortedHint (29) and its alias 1000 as R200_3D's shared handler behind its early return (RvHintSet): a
     * first 29 = 0 is lost, 1000 = 0 is not. Tag 29's slot is what getInt(29) answers */
    if (c->ati && !c->gl && (t == kQATag_ZSortedHint || t == 1000)) {
        int was = c->hint;
        (void)RvHintSet(&c->hint, &c->slot29, &c->tag1000, t, v);
        c->si[kQATag_ZSortedHint] = c->slot29;
        if (was != c->hint && ONCE(29, (c->id << 1) | (UInt32)c->hint))
            LogF("ctx %lu: ZSortedHint %s by setInt %lu = %lu (%s)", (unsigned long)c->id, c->hint ? "on" : "off", t, v,
                 (c->features & RV_F_NODEFER) ? "RV_F_NODEFER: stored only" : "transparent triangles drawn late, sorted");
        return;
    }
    /* P1f: R200_3D ORs a non-zero TextureOp into the last and 0 clears it (audit section 3, code+0x46C4C; hardware run
     * 21's S44). RV_F_NOOPOR: replaced, as before */
    if (t == kQATag_TextureOp && c->ati && !c->gl && !(c->features & RV_F_NOOPOR)) {
        c->si[t] = v ? (c->si[t] | v) : 0;
        return;
    }
    if (FogTagInt(c, t)) {                      /* P1d: 17 and 1002 */
        Boolean was = c->fog.latch != 0;
        FogNote(c, t, RvFogSetInt(&c->fog, t, v), was, v, 0);
        return;
    }
    if (c->ati && t == 1050) { GlMode(c, v); return; }    /* P2b: ATI's "GL vertex mode": an OpenGL context */
    if (c->gl && GlSetInt(c, t, v)) return;               /* P2b: its texture units' tags and GL's own (rv_gl.c) */
    if (t < kTagMax) {
        if ((t == kQATag_FogMode || t == kQATag_MultiTextureEnable || t == kQATag_CSGTag || t == kQATag_Antialias ||
             t == kQATag_PerspectiveZ) && v && c->si[t] != v && ONCE(6, (t << 8) | (v & 0xFF)))
            LogF("ctx %lu: setInt %lu = %lu, which this engine does not do (ignored)", (unsigned long)c->id, t, v);
        if (t == kQATag_ZBufferMask && c->si[t] != v && ONCE(7, v))
            LogF("ctx %lu: ZBufferMask = %lu (%s)", (unsigned long)c->id, v, v == RV_ZMASK_DISABLE ? "no depth writes" :
                 "depth writes");
        c->si[t] = v;
        return;
    }
    if (t == RV_TAG_FEATURES) {                 /* the test's override, for this context and for textures made next */
        UInt32 was = c->features;
        FlushBatch();
        c->features = FwGate(v & (RV_F_ALL | RV_F_P1D_OFF | RV_F_NOTEXW | RV_F_P1F_OFF | RV_F_P1G_OFF));  /* (P1d's to
                                                     * P1g's off bits: the test's controls); F5 as the AGP link allows
                                                     * it, and the fence it needs */
        if ((was ^ c->features) & (RV_F_FLIP | RV_F_HYPERZ)) CtxRelayout(c, was);  /* P1c: they decide the layout */
        RvZRepReset(&c->zr);                                            /* F9: only what it saw with these paths */
        gInfo.features = c->features;
        RvHwFast((c->features & RV_F_NOEIEIO) != 0);
        if (!(c->features & RV_F_RING) && gRingCtx == c) RingOff();     /* F5 off in its frame: from now on MMIO */
        if (c->features & RV_F_RING) (void)RingAlloc();                  /* F5 on: the ring's VRAM now, early */
        LogF("ctx %lu: fast paths 0x%lX (R3xx RAVE Test)%s", (unsigned long)c->id, (unsigned long)c->features,
             ((UInt32)v & RV_F_RING) && !(c->features & RV_F_RING) ? "; F5 asked for and left out: no AGP link" : "");
        if (c->features & RV_F_NOWAIT) QdGuardCheck();                   /* F8: logged once a process */
        return;
    }
    if (t == RV_TAG_ATI) { c->ati = v != 0; return; }
    if (t == RV_TAG_TRACE) { c->traceBudget = (UInt32)v; return; }    /* P1d: the frame-3 trace's budget (the test's) */
    /* P1d: 1027 as R200_3D stores it (4 and 8 kept, anything else 6); 1000 is ZSortedHint's alias (its own slot and
     * tag 29's: ati_private_interface_engine_r200.md, Table B). Both only stored: this engine neither compresses
     * textures nor sorts transparent triangles (DESIGN.md "P1d", not in P1d) */
    if (c->ati && t == 1027) { c->tag1027 = v == 4 || v == 8 ? v : 6; return; }
    if (c->ati && t == 1000) { c->tag1000 = v; c->si[kQATag_ZSortedHint] = v; return; }  /* (a GL context's: P1f above) */
    if (c->ati && t >= 1043 && t <= 1047 && !(c->features & RV_F_NOSCALE)) { ScaleTag(c, t, v); return; }   /* P1d */
    /* ATI's private tags as R200_3D reads them (DESIGN.md "Phase 1"): 1022 is kQATag_ZBufferMask under another name
     * (one flag); 1020 = RenderStart clears nothing; 1034-1037 are ChannelMask's A, R, G and B bits */
    /* (no flush here: like the standard tags, a draw's Prepare compares its state with the GPU's and flushes) */
    if (c->ati && t == 1022) { c->si[kQATag_ZBufferMask] = v ? RV_ZMASK_ENABLE : RV_ZMASK_DISABLE; return; }
    if (c->ati && t == 1020) { c->noClear = v != 0; return; }
    if (c->ati && t == 1024) { c->alphaOn = v != 0; return; }          /* the application's alpha test on (ATI's gate) */
    if (c->ati && t == 1026) {                                          /* the alpha function as GL's 0x200-0x207 */
        if (v >= 0x200 && v <= 0x207) c->si[kQATag_AlphaTestFunc] = v - 0x200;
        return;
    }
    if (c->ati && t >= 1034 && t <= 1037) {
        static const UInt8 kBit[4] = { 8, 1, 2, 4 };                    /* 1034 A, 1035 R, 1036 G, 1037 B */
        if (v) c->si[kQATag_ChannelMask] |= kBit[t - 1034];
        else c->si[kQATag_ChannelMask] &= ~(unsigned long)kBit[t - 1034];
        return;
    }
    /* P1b: ATI's second texture unit (DESIGN.md "P1b"), stored as R200_3D stores them; a draw's Prepare reads them.
     * 1013 keeps its raw value (R200_3D accepts its codes 0-6 and GL's env modes); 1030/1031 are GL wrap codes */
    if (c->ati) {
        RvS1 k;                                 /* P1g (R4): a change to 1013, 1019 or 1039 marks stage 1 */
        S1Of(c, &k);
        if (RvS1MarksInt(&k, t, v)) RvS1Mark(&c->s1);
        switch (t) {
        case 1012:                              /* P1g (R4): every 1012 marks unit 1's enable */
            RvS1MarkEnable(&c->s1);
            c->mtOn = v != 0;
            return;
        case 1013: c->mtOp = v; return;
        case 1015: c->mtMin = v; return;
        case 1016: c->mtMag = v; return;
        case 1019: c->mtBlendA = v != 0; return;   /* as R200_3D stores it (code+0x46E7C..0x46E88) */
        case 1030: c->mtWrapU = v; c->mtWrapSet |= 1; return;
        case 1031: c->mtWrapV = v; c->mtWrapSet |= 2; return;
        case 1039: c->x2 = v != 0; return;
        /* P1c: VSync and page flip, as R200_3D stores them (any non-zero value is 1: UT sends 1054 = 0x10000000, its
         * ini's bit; code+0x47A0C), read at the next RenderStart (FlipFrame), as R200_3D reads them at its next state
         * validation. 1053 matters only while the context flips (OFFSET_FLIP_CNTL): ATI's VSync for a copied frame (a
         * VLINE wait) is not done here (DESIGN.md "P1c") */
        case 1053:
        case 1054:
            if (t == 1053) c->vsync = v != 0; else c->pageFlip = v != 0;
            if (ONCE(15, (t << 8) | (v != 0)))
                LogF("ctx %lu: setInt %lu = 0x%lX: %s %s (ATI's tag)%s", (unsigned long)c->id, t, v,
                     t == 1053 ? "VSync" : "page flip", v ? "on" : "off", t == 1054 && v && !c->flipCap ?
                     (c->features & RV_F_FLIP ? "; this context cannot flip (see its creation line)" :
                      "; F10 is not among its paths") : "");
            return;
        }
    }
    if (ONCE(2, (t << 8) | (v & 0xFF)))        /* each tag, each new low byte of value: NV34 rave-15's view */
        LogF("ctx %lu: setInt %lu = 0x%lX (unknown tag%s)", (unsigned long)c->id, t, v, c->ati ? ", ATI interface" : "");
}

static void SetInt(TQADrawContext *dc, TQATagInt tag, unsigned long v)     /* P2g: timed as SetFloat */
{
    UInt32 t0 = RvTB(), d;
    SetIntB(dc, tag, v);
    d = RvTB() - t0;
    gHk.ours += d;
    gHk.setTB += d;
}

static void SetPtr(TQADrawContext *dc, TQATagPtr tag, const void *v)
{
    RvCtx *c = Ctx(dc);
    if (!c) return;
    c->snapDirty = 1;                           /* P1f: the next held triangle takes a new snapshot */
    TRACE(c, ("T setPtr %lu = 0x%08lX", (unsigned long)tag, (unsigned long)v));
    if (gPrefTclWin) TlWinTag('p', (unsigned long)tag, (unsigned long)v);
    if (tag == kQATag_Texture) { c->tex = (RvTex *)v; return; }
    if (c->ati && (unsigned long)tag == 1018) { c->mtTex = (RvTex *)v; return; }   /* P1b: unit 1's texture */
    if (c->gl && (unsigned long)tag == kQATag_MultiTexture) {          /* P2b: the current GL unit's texture */
        c->glu[c->glUnit].tex = (RvTex *)v;
        return;
    }
    if (ONCE(3, (unsigned long)tag))
        LogF("ctx %lu: setPtr %lu = 0x%08lX (unknown tag)", (unsigned long)c->id, (unsigned long)tag, (unsigned long)v);
}

/* the gets' values (GetFloat, GetInt and GetPtr, below the private table, trace each answer) */
static float GetFloatV(const TQADrawContext *dc, TQATagFloat tag)
{
    RvCtx *c = Ctx(dc);
    unsigned long t = (unsigned long)tag;
    float f;
    if (!c) return 0.0f;
    if (FogTagFloat(c, t) && RvFogGetFloat(&c->fog, t, &f)) return f;    /* P1d: fog's slots */
    /* P1d: R200_3D's supersampling scale factors, 1.0 but for its private flags this engine never sets
     * (r200_scaled_presentation.md item 10) */
    if (c->ati && (t == 1101 || t == 1102) && !(c->features & RV_F_NOSCALE)) return 1.0f;
    if (t < kTagMax) return c->sf[t];
    if (c->ati && t == 1014) return c->mtFactor;                        /* P1b */
    return 0.0f;
}

static void *AtiTable(const RvCtx *c);         /* below: the getPtr(1021) table */

static unsigned long GetIntV(const TQADrawContext *dc, TQATagInt tag)
{
    RvCtx *c = Ctx(dc);
    unsigned long t = (unsigned long)tag, fv;
    if (!c) return 0;
    if (FogTagInt(c, t) && RvFogGetInt(&c->fog, t, &fv)) return fv;      /* P1d: 17's slot and 1002's */
    if (t < kTagMax) return c->si[t];
    if (t == RV_TAG_FEATURES) return c->features;
    if (c->ati && t == 1058) {                  /* phase 2: the depth buffer's bits, R200_3D's 16 or 24 (engine note
                                                 * Table B); ours is Z24S8 at both depths. ATI's OpenGL renderer picks its
                                                 * depth ReadPixels conversion by it, and below 16 does no depth pixels */
        if (gPrefTclWin) TlWinTag('g', t, 24UL);    /* T1's window: code+0x8CD0 asks it on each of its calls */
        return 24;
    }
    if (c->ati && t == 1011) {                  /* ATI's chip class: above 772 UT draws one pass on two units (P1b) */
        unsigned long cls = (c->features & RV_F_TWOPASS) ? RV_ATI_CHIP_TWOPASS : RV_ATI_CHIP;
        if (ONCE(4, t)) LogF("ctx %lu: getInt 1011 -> %lu (ATI chip class%s)", (unsigned long)c->id, cls,
                             cls == RV_ATI_CHIP ? ": one-pass lightmaps" : ", the prefs' two-pass control (0x400)");
        return cls;
    }
    /* R200_3D's getInt reads back what its setInt stored, the table's pointer for 1021 included (its getInt and getPtr
     * share the slot): ATI Video Accelerator reads 1021 with getInt (ATI-ENGINE.md, step 0; review: 0 here is a NULL
     * table it could call through), and a caller may save and restore an alias around its own draws */
    if (c->ati) {
        unsigned long v = 0;
        int known = 1;
        switch (t) {
        case 1020: v = (unsigned long)c->noClear; break;
        case 1021: v = (unsigned long)AtiTable(c); break;
        case 1022: v = c->si[kQATag_ZBufferMask] != RV_ZMASK_DISABLE; break;
        case 1024: v = (unsigned long)c->alphaOn; break;
        case 1026: v = 0x200UL + (c->si[kQATag_AlphaTestFunc] <= 7 ? c->si[kQATag_AlphaTestFunc] : 7); break;
        case 1034: v = (c->si[kQATag_ChannelMask] & 8) != 0; break;
        case 1035: v = (c->si[kQATag_ChannelMask] & 1) != 0; break;
        case 1036: v = (c->si[kQATag_ChannelMask] & 2) != 0; break;
        case 1037: v = (c->si[kQATag_ChannelMask] & 4) != 0; break;
        /* P1b: unit 1's, as set (R200_3D answers the current unit's for 1013; this engine has no current unit) */
        case 1012: v = (unsigned long)c->mtOn; break;
        case 1013: v = c->mtOp; break;
        case 1015: v = c->mtMin; break;
        case 1016: v = c->mtMag; break;
        case 1017: v = 0; break;                /* R200_3D: read-only, 0; meaning not established */
        case 1019: v = c->mtBlendA; break;
        case 1030: v = c->mtWrapU; break;
        case 1031: v = c->mtWrapV; break;
        case 1039: v = (unsigned long)c->x2; break;
        case 1053: v = (unsigned long)c->vsync; break;          /* P1c: R200_3D's slots read back 0 or 1 */
        case 1054: v = (unsigned long)c->pageFlip; break;
        case 1000: v = c->tag1000; break;       /* P1d: their own slots */
        case 1027: v = c->tag1027; break;
        case 1043: case 1044: case 1045: case 1046: case 1047:    /* P1d: the scaled present's (unknown under 0x8000) */
            if (c->features & RV_F_NOSCALE) known = 0;
            else v = t == 1043 ? (unsigned long)c->scale : (unsigned long)c->dst[t - 1044];
            break;
        default: known = 0;
        }
        if (known) {
            if (ONCE(4, t)) LogF("ctx %lu: getInt %lu -> 0x%lX (ATI's tag)", (unsigned long)c->id, t, v);
            return v;
        }
    }
    if (ONCE(4, t)) LogF("ctx %lu: getInt %lu (unknown tag) -> 0", (unsigned long)c->id, t);
    return 0;
}

/* ---- ATI's private table (getPtr 1021, and getInt 1021 since phase 1), as NV34 found UT uses it: [0](ctx, 0) clears colour, [1](ctx, 0) clears Z (after the sky),
 * [2](a, b, TQAImage *, texture) replaces a texture's level 0; the rest log their first call and return 0 ---------- */
/* the ATI calls are timed like every RAVE call: their time is the engine's, not UT's */
static long AtiClearColor(TQADrawContext *dc, long x)
{
    RvCtx *c = Ctx(dc);
    (void)x;
    if (c && Ready()) {
        ENTER(c);
        TRACE(c, ("T ATI[0] clear colour"));
        if (ClearBuffers(c, 1, 0)) TRACE(c, ("T   (not sent: the colour buffer is as this frame's last clear left it)"));
        LEAVE(c);
    }
    return 0;
}

static long AtiClearZ(TQADrawContext *dc, long x)
{
    RvCtx *c = Ctx(dc);
    (void)x;
    if (c && Ready()) {
        ENTER(c);
        TRACE(c, ("T ATI[1] clear Z"));
        if (c->si[kQATag_ZBufferMask] == RV_ZMASK_DISABLE)     /* R200_3D's [1] does nothing with depth writes off */
            TRACE(c, ("T   (not sent: depth writes are off, tag 1022 or ZBufferMask)"));
        else if (ClearBuffers(c, 0, 1))
            TRACE(c, ("T   (not sent: the depth buffer is as this frame's last clear left it)"));
        LEAVE(c);
    }
    return 0;
}

static UInt32 gAtiTexLogged = 0;

/* UT's per-frame texture replace (water, fire). It waits for the GPU only when a draw sent since the engine was last
 * idle may still read the old texels (TexQuiet): UT replaces these textures before it draws them each frame, so after
 * hardware run 2 (7 ms a frame of these waits) it normally does not. A replace of a texture already drawn in this frame
 * still waits (S13); NV34 alternates two VRAM copies instead, a later step if the per-second line shows those waits.
 * The time is charged as upload (TexCharge). */
static long AtiTexUpdate(long a, long b, const TQAImage *img, TQATexture *tq)
{
    RvTex *t = (RvTex *)tq;
    UInt32 tb0 = RvTB(), draw0 = LastDrawTB();
    if (LOUD && gAtiTexLogged < 8) {
        gAtiTexLogged++;
        LogF("ATI[2] (0x%lX, 0x%lX, image %ldx%ld rowBytes %ld, texture %lu)", a, b, img ? img->width : 0,
             img ? img->height : 0, img ? img->rowBytes : 0, TexValid(t, RV_TEX_MAGIC) ? (unsigned long)t->id : 0UL);
    }
    if (!TexValid(t, RV_TEX_MAGIC) || !img || !img->pixmap || (UInt32)img->width != t->w || (UInt32)img->height != t->h)
        return 0;
    if (t->vram && Ready() && !TexQuiet(t)) return 0;       /* (2026-12-27: Ready: between two frames it looks at the
                                                 * second display first; the engine off after it, only the RAM copy) */
    if (t->idx) {                               /* CL types: the kept indices follow, so a later table binds this picture */
        UInt32 y;
        for (y = 0; y < t->h; y++)
            memcpy(t->idx + t->idxOff[0] + y * t->idxRowBytes[0], (const UInt8 *)img->pixmap + (long)y * img->rowBytes,
                   t->idxRowBytes[0]);
    }
    TexConvert(t, 0, (const UInt8 *)img->pixmap, img->rowBytes);
    if (t->vram && RvEngineOn()) {
        UInt32 bytes = t->levels > 1 ? t->levelOff[1] : t->size;
        RvCopyToVram(t->vram, t->ram, bytes);
        RvHostFence();
        t->gen++;
        CountTex(1, bytes, 0);
    }
    TexCharge(tb0, draw0);
    return 0;
}

static UInt32 gAtiStubLogged[80];

static long AtiStub(int n, long a, long b, long c, long d)
{
    if (n >= 0 && n < 80 && gAtiStubLogged[n] < 2) {
        gAtiStubLogged[n]++;
        LogF("ATI[%d] (0x%lX, 0x%lX, 0x%lX, 0x%lX): not implemented, returns 0", n, a, b, c, d);
    }
    return 0;
}

#define ATI_STUB(n) static long AtiStub##n(long a, long b, long c, long d) { return AtiStub(n, a, b, c, d); }
ATI_STUB(3) ATI_STUB(4) ATI_STUB(5) ATI_STUB(6) ATI_STUB(7) ATI_STUB(8) ATI_STUB(9) ATI_STUB(10) ATI_STUB(11)
ATI_STUB(12) ATI_STUB(13) ATI_STUB(14) ATI_STUB(15) ATI_STUB(16) ATI_STUB(17) ATI_STUB(18) ATI_STUB(19) ATI_STUB(20)
ATI_STUB(21) ATI_STUB(22) ATI_STUB(23) ATI_STUB(24) ATI_STUB(25) ATI_STUB(26) ATI_STUB(27) ATI_STUB(28) ATI_STUB(29)
ATI_STUB(30) ATI_STUB(31) ATI_STUB(32) ATI_STUB(33) ATI_STUB(34) ATI_STUB(35) ATI_STUB(36) ATI_STUB(37) ATI_STUB(38)
ATI_STUB(39) ATI_STUB(40) ATI_STUB(41) ATI_STUB(42) ATI_STUB(43) ATI_STUB(44) ATI_STUB(45) ATI_STUB(46) ATI_STUB(47)
ATI_STUB(48) ATI_STUB(49) ATI_STUB(50) ATI_STUB(51) ATI_STUB(52) ATI_STUB(53) ATI_STUB(54) ATI_STUB(55) ATI_STUB(56)
ATI_STUB(57) ATI_STUB(58) ATI_STUB(59) ATI_STUB(60) ATI_STUB(61) ATI_STUB(62) ATI_STUB(63) ATI_STUB(64) ATI_STUB(65)
ATI_STUB(66) ATI_STUB(67) ATI_STUB(68) ATI_STUB(69) ATI_STUB(70) ATI_STUB(71) ATI_STUB(72) ATI_STUB(73) ATI_STUB(74)
ATI_STUB(75) ATI_STUB(76) ATI_STUB(77) ATI_STUB(78) ATI_STUB(79)

/* 80 entries: Apple OpenGL's ATI renderer reads positions 31-60 as functions (NV34 gl-q2-7); UT uses 0-2 */
static void *const gAtiTable[80] = {
    (void *)AtiClearColor, (void *)AtiClearZ, (void *)AtiTexUpdate, (void *)AtiStub3, (void *)AtiStub4, (void *)AtiStub5,
    (void *)AtiStub6, (void *)AtiStub7, (void *)AtiStub8, (void *)AtiStub9, (void *)AtiStub10, (void *)AtiStub11,
    (void *)AtiStub12, (void *)AtiStub13, (void *)AtiStub14, (void *)AtiStub15, (void *)AtiStub16, (void *)AtiStub17,
    (void *)AtiStub18, (void *)AtiStub19, (void *)AtiStub20, (void *)AtiStub21, (void *)AtiStub22, (void *)AtiStub23,
    (void *)AtiStub24, (void *)AtiStub25, (void *)AtiStub26, (void *)AtiStub27, (void *)AtiStub28, (void *)AtiStub29,
    (void *)AtiStub30, (void *)AtiStub31, (void *)AtiStub32, (void *)AtiStub33, (void *)AtiStub34, (void *)AtiStub35,
    (void *)AtiStub36, (void *)AtiStub37, (void *)AtiStub38, (void *)AtiStub39, (void *)AtiStub40, (void *)AtiStub41,
    (void *)AtiStub42, (void *)AtiStub43, (void *)AtiStub44, (void *)AtiStub45, (void *)AtiStub46, (void *)AtiStub47,
    (void *)AtiStub48, (void *)AtiStub49, (void *)AtiStub50, (void *)AtiStub51, (void *)AtiStub52, (void *)AtiStub53,
    (void *)AtiStub54, (void *)AtiStub55, (void *)AtiStub56, (void *)AtiStub57, (void *)AtiStub58, (void *)AtiStub59,
    (void *)AtiStub60, (void *)AtiStub61, (void *)AtiStub62, (void *)AtiStub63, (void *)AtiStub64, (void *)AtiStub65,
    (void *)AtiStub66, (void *)AtiStub67, (void *)AtiStub68, (void *)AtiStub69, (void *)AtiStub70, (void *)AtiStub71,
    (void *)AtiStub72, (void *)AtiStub73, (void *)AtiStub74, (void *)AtiStub75, (void *)AtiStub76, (void *)AtiStub77,
    (void *)AtiStub78, (void *)AtiStub79
};

/* P2d step 0: a line "gl7 0x..." in the prefs answers gestalt 1002 [7] outright, whatever RV_F_NOVB says (a test's
 * knob, so that [7]'s bits can be tried without a feature bit; all ones when the line is absent). ReadPrefs sets it */
static UInt32 gPrefGl7 = 0xFFFFFFFFUL;
/* P2d's renderer name (OPENGL.md "P2d addition: the renderer's name"): a line "glname 0" keeps ATI's "ATI Radeon 9000
 * OpenGL Engine" for a game that looks for it by name. ReadPrefs sets it */
static UInt32 gPrefGlName = 1;
/* P2e (OPENGL.md "P2e as designed", 1): a line "vbram 0" gives a process P2d's vertex buffers in VRAM, run 26's
 * control; otherwise they are RAM, copied into VRAM at each draw. Read when a process makes its buffers. ReadPrefs
 * sets it */
static UInt32 gPrefVbRam = 1;
/* P2g (OPENGL.md "P2g as designed"): a line "gltime 1" times the application's GL calls at OpenGLLibrary's door, from
 * the process's first GL context (rv_gl.c HkInstall). Read at each context's creation; 0 when the line is absent.
 * ReadPrefs sets it */
static UInt32 gPrefGlTime = 0;
/* P2e.1's stale vertices traced (OPENGL.md "P2e.1's stale vertices, traced"): a line "vbtrace 1" follows each buffer
 * vertex's draws, in a dry run only (rv_gl.c gVbTr). Read when a process makes its buffers; 0 when the line is absent.
 * ReadPrefs sets it */
static UInt32 gPrefVbTrace = 0;
/* P2e.2 (OPENGL.md "P2e.1's stale vertices, traced"): a buffer draw's reference to a vertex an earlier draw of its grant
 * used is drawn from a fresh copy past the grant (rv_gl.c GlVbSpill). A line "vbspill 0" draws it from the first use's
 * copy, as P2e.1 did: the control. Read at each buffer draw; 1 when the line is absent. ReadPrefs sets it */
static UInt32 gPrefVbSpill = 1;
/* P2e.2's walk (the run 29 rerun's choice 1; rv_gl.c GlVbReclaim): the grant records are given up by a short walk from
 * the oldest, which stops at the first record past the space being handed out, and each turn of the ring gives up the
 * records the turn before left. A line "vbwalk 0" walks every record and leaves those to the ring, as built through
 * 6b4be7a: the control. "vbwalk 2" checks the short walk against that walk at every call, in a dry run only. Read when
 * a process makes its buffers; 1 when the line is absent. ReadPrefs sets it */
static UInt32 gPrefVbWalk = 1;
/* TCL's phase T0 (TCL.md section 6; rv_tclcap.c): a line "tclcap 1" runs capture A, the census and samples on today's
 * route; "tclcap 2" runs capture B in a dry run only (the stub [20], gestalt 1005 = 1, [30] at TCL's strides). Read at
 * each entry; 0 when the line is absent. ReadPrefs sets it */
static UInt32 gPrefTclCap = 0;
/* TCL's phase T1 (TCL.md section 6; rv_tcl.c): a line "tcl 1" takes the [20] route, the table's [20] an adapter that
 * sends the engine what glrVendorUpdateHardwareState sends today and answers "no TCL"; "tcl 2" (T2) takes the same route
 * and answers "TCL" when the state is in T2's scope, and rv_gl.c draws through the TCL layouts. A line "tclstate 1"
 * logs the engine's state at each GL call that draws, for comparing two runs; "tclsamp N" (T2) logs the first N GL
 * draws after each swap with their first vertices (rv_gl.c GlTsDraw), for comparing a tcl 1 run with a tcl 2 run. Read
 * when the table is handed (tcl) and at each entry (tclstate, tclsamp). ReadPrefs sets them: tcl 2 when its line is absent
 * (the release build; 0, "tcl 0", is the renderer's tags without the [20] route), the others 0 */
static UInt32 gPrefTcl = 2;
static UInt32 gPrefTclState = 0;
static UInt32 gPrefTclSamp = 0;
/* hardware run 33 (rv_cpu1.c): a line "cpu1 1" keeps the second CPU busy in an MP task while the process has a draw
 * context, with two or more processors; "cpu1 2" with one too (a test). Read at each context's creation; 0 when the
 * line is absent. ReadPrefs sets it */
static UInt32 gPrefCpu1 = 0;
/* AlBook 3D run 5's fix (rv_gl.c GlFixApple; OPENGL.md "Apple's OpenGLEngine corrected"): at each OpenGL context's
 * creation the engine corrects one word of Apple's OpenGLEngine in memory, so that glDrawArrays' index list under TCL
 * is written inside its block. A line "glfix 0" leaves Apple's code alone: the control. Read at each context's
 * creation; 1 when the line is absent. ReadPrefs sets it */
static UInt32 gPrefGlFix = 1;

/* phase 2 (OPENGL.md): the OpenGL side, the GL table among it */
#include "rv_gl.c"
/* hardware run 33: the second CPU's keeper */
#include "rv_cpu1.c"

/* a context's private table: the GL table when its prefs had RV_F_GL (phase 2; under T0's capture B, its copy with the
 * stub at [20]: GlTableFor), else UT's */
static void *AtiTable(const RvCtx *c)
{
    return c && (c->features & RV_F_GL) ? GlTableFor(c) : (void *)gAtiTable;
}

static void *GetPtrV(const TQADrawContext *dc, TQATagPtr tag)
{
    RvCtx *c = Ctx(dc);
    unsigned long t = (unsigned long)tag;
    if (!c) return NULL;
    if (t == kQATag_Texture) return c->tex;
    if (c->ati && t == 1021) {
        if (ONCE(5, t)) LogF("ctx %lu: getPtr 1021 -> the %s table", (unsigned long)c->id,
                             (c->features & RV_F_GL) ? "OpenGL (RV_F_GL)" : "ATI");
        return AtiTable(c);
    }
    if (c->ati && t == 1018) return c->mtTex;   /* P1b: unit 1's (R200_3D: the current unit's; this engine has none) */
    if (ONCE(5, t)) LogF("ctx %lu: getPtr %lu (unknown tag) -> NULL", (unsigned long)c->id, t);
    return NULL;
}

/* the gets, each answer in the trace (phase 2: the OpenGL capture needs the renderer's reads as well as its sets) */
static float GetFloat(const TQADrawContext *dc, TQATagFloat tag)
{
    float f = GetFloatV(dc, tag);
    RvCtx *c = Ctx(dc);
    if (c) TRACE(c, ("T getFloat %lu -> %ld/1000", (unsigned long)tag, F1000(f)));
    return f;
}

static unsigned long GetInt(const TQADrawContext *dc, TQATagInt tag)
{
    unsigned long v = GetIntV(dc, tag);
    RvCtx *c = Ctx(dc);
    if (c) TRACE(c, ("T getInt %lu -> 0x%lX", (unsigned long)tag, v));
    return v;
}

static void *GetPtr(const TQADrawContext *dc, TQATagPtr tag)
{
    void *p;
    RvCtx *c;
    gTl.ra = (UInt32)__builtin_return_address(0);  /* TCL's T1: whose code asks for the table (rv_tcl.c TlGateNow) */
    p = GetPtrV(dc, tag);
    gTl.ra = 0;
    c = Ctx(dc);
    if (c) TRACE(c, ("T getPtr %lu -> 0x%08lX", (unsigned long)tag, (unsigned long)p));
    return p;
}

/* ---- drawing -------------------------------------------------------------------------------------------------------- */

static int OkG(const TQAVGouraud *v) { return RvVertexOK(v->x, v->y); }
static int OkT(const TQAVTexture *v) { return RvVertexOK(v->x, v->y); }

/* P1d: one Gouraud vertex in the layout the draw goes in: G's, or under fog GF's, G's with the factor after it (alpha
 * fog: the alpha is the factor, the vertex's colour alpha 1). Every Gouraud path comes here: triangles, lists, strips
 * and fans, meshes, points and lines (their quads), a textured draw whose texture is missing */
static UInt32 *PutG(RvCtx *c, UInt32 *q, const TQAVGouraud *v, int lean)
{
    if (!c->fogDraw) return RvPutG(q, (const RvVG *)v, lean);
    if (c->fogA1) {                             /* P1f: alpha 1 only where Prepare said (RV_F_NOAFOG, the kill) */
        RvVG g = *(const RvVG *)v;
        g.a = 1.0f;
        q = RvPutG(q, &g, lean);
    } else {
        q = RvPutG(q, (const RvVG *)v, lean);
    }
    *q = RvFogVertex(&c->fog, v->invW, v->a);
    return q + 1;
}

/* P1d: one textured vertex in its layout (T, H, L, or under fog TF and HF: the factor last), as PutG; a bitmap's
 * vertices carry invW 1, so a bitmap is fogged at w = 1 as R200_3D fogs it. P1e: w, the draw's TexW decision: the
 * vertex as R200_3D's emitter sends it, W = invW (RvPutTexW); the fog factor from the vertex's own invW either way */
static UInt32 *PutT(RvCtx *c, UInt32 *q, int lay, unsigned long op, const TQAVTexture *v, int lean, int w)
{
    const RvVT *t = (const RvVT *)v;
    RvVT a1;
    int base = RvLayBase(lay);
    if (base != lay && c->fogA1) {              /* P1f: as PutG */
        a1 = *t;
        a1.a = 1.0f;
        t = &a1;
    }
    q = RvPutTexW(q, base, lean, op, t, w);
    if (base != lay) *q++ = RvFogVertex(&c->fog, v->invW, v->a);
    return q;
}

/* P1e (DESIGN.md "P1e"): whether a textured draw's vertices go with W = invW, as R200_3D sends them. Decided for the
 * whole draw (a triangle, or a hardware strip or fan), never per vertex: every invW a finite positive number, one of
 * them not exactly 1. A bad invW (zero, negative, not finite) sends the draw as before P1e, counted and logged once;
 * RV_F_NOTEXW sends every draw so */
static int TexW(RvCtx *c, const TQAVTexture *v, unsigned long n, const TQAVTexture *b, const TQAVTexture *d)
{
    unsigned long i;
    int any = 0;
    if (c->features & RV_F_NOTEXW) return 0;
    for (i = 0; i < n + (b ? 2 : 0); i++) {
        const TQAVTexture *p = i < n ? &v[i] : i == n ? b : d;
        int k = RvGlInvW(p->invW);
        if (k < 0) {
            c->st.trisWBad += b ? 1 : (UInt32)(n - 2);
            if (ONCE(26, c->id))
                LogF("ctx %lu: a textured draw with invW bits 0x%08lX (not a finite positive number): drawn with W = 1, "
                     "its colours and fog screen-linear as before P1e", (unsigned long)c->id,
                     (unsigned long)FBitsOf(p->invW));
            return 0;
        }
        any |= k;
    }
    if (any) c->st.trisW += b ? 1 : (UInt32)(n - 2);
    return any;
}

/* three Gouraud vertices into the batch (dropped, and counted, if any lies outside the rasterizer's range) */
static void TriG(RvCtx *c, int lean, const TQAVGouraud *a, const TQAVGouraud *b, const TQAVGouraud *d)
{
    int dw = RvLayDwords(c->fogDraw ? RV_LAY_GF : RV_LAY_G, lean);
    UInt32 *p, *q;
    if (!OkG(a) || !OkG(b) || !OkG(d)) { c->st.dropped++; return; }
    Sent(c, a->x, a->y, b->x, b->y, d->x, d->y);
    p = q = BatchRoom(c, dw, 3);
    q = PutG(c, q, a, lean);
    q = PutG(c, q, b, lean);
    q = PutG(c, q, d, lean);
    BatchCommit(3, (UInt32)(q - p));
}

static void TriT(RvCtx *c, int lay, int lean, unsigned long op, const TQAVTexture *a, const TQAVTexture *b,
                 const TQAVTexture *d)
{
    int dw = RvLayDwords(lay, lean), w;
    UInt32 *p, *q;
    if (!OkT(a) || !OkT(b) || !OkT(d)) { c->st.dropped++; return; }
    w = TexW(c, a, 1, b, d);                    /* P1e: the triangle's three vertices decide together */
    Sent(c, a->x, a->y, b->x, b->y, d->x, d->y);
    p = q = BatchRoom(c, dw, 3);
    q = PutT(c, q, lay, op, a, lean, w);        /* P1b's L: unit 1's coordinates from the specular fields */
    q = PutT(c, q, lay, op, b, lean, w);
    q = PutT(c, q, lay, op, d, lean, w);
    BatchCommit(3, (UInt32)(q - p));
}

/* a textured vertex as a Gouraud one, when its texture could not be made resident: drawn in the colour its texture
 * operation would have multiplied the texel by (Decal: the vertex colour; Modulate: kd; otherwise white), so a missing
 * texture shows as a flat area rather than as whatever an application left in fields RAVE says it need not set */
static void GFromT(const TQAVTexture *v, unsigned long op, TQAVGouraud *g)
{
    g->x = v->x; g->y = v->y; g->z = v->z; g->invW = v->invW; g->a = v->a;
    if (op & kQATextureOp_Decal) { g->r = v->r; g->g = v->g; g->b = v->b; }
    else if (op & kQATextureOp_Modulate) { g->r = v->kd_r; g->g = v->kd_g; g->b = v->kd_b; }
    else { g->r = g->g = g->b = 1.0f; }
}

/* one textured or Gouraud triangle of a vertex list, whichever layout Prepare chose (P1d: GF as G, fogged by TriG) */
static void TriAny(RvCtx *c, int lay, int lean, unsigned long op, const TQAVTexture *a, const TQAVTexture *b,
                   const TQAVTexture *d)
{
    if (RvLayBase(lay) == RV_LAY_G) {
        TQAVGouraud ga, gb, gd;
        GFromT(a, op, &ga); GFromT(b, op, &gb); GFromT(d, op, &gd);
        TriG(c, lean, &ga, &gb, &gd);
    } else {
        TriT(c, lay, lean, op, a, b, d);
    }
}

/* a strip or fan straight to the hardware (F2): flushed batch, n vertices, one draw; all vertices checked first */
static Boolean HwPrimG(RvCtx *c, int lean, UInt32 prim, unsigned long n, const TQAVGouraud *v)
{
    int dw = RvLayDwords(c->fogDraw ? RV_LAY_GF : RV_LAY_G, lean);     /* P1d: GF under fog (PutG) */
    UInt32 *q = gBatch, i, d0, tb0;
    if (n < 3 || n * (UInt32)dw > kBatchDwords || n > 65535) return false;
    for (i = 0; i < n; i++) if (!OkG(&v[i])) return false;
    FlushBatch();
    for (i = 0; i + 2 < n; i++) {               /* its n - 2 triangles: a fan's share vertex 0, a strip's follow on */
        const TQAVGouraud *a = prim == R3D_PRIM_TRIANGLE_FAN ? &v[0] : &v[i];
        Sent(c, a->x, a->y, v[i + 1].x, v[i + 1].y, v[i + 2].x, v[i + 2].y);
    }
    for (i = 0; i < n; i++) q = PutG(c, q, &v[i], lean);
    tb0 = RvTB();
    d0 = gRvDwords;
    Drew(c);
    if (RvSeqDraw(prim, (UInt32)n, gBatch, dw)) {
        c->st.draws++; c->st.verts += n; c->st.tris += n - 2; c->st.dwords += gRvDwords - d0;
        gInfo.draws++; gInfo.vertices += n; gInfo.triangles += n - 2;
    }
    c->st.drawTB += RvTB() - tb0;
    return true;
}

static Boolean HwPrimT(RvCtx *c, int lay, int lean, unsigned long op, UInt32 prim, unsigned long n, const TQAVTexture *v)
{
    int dw = RvLayDwords(lay, lean), w;
    UInt32 *q = gBatch, i, d0, tb0;
    if (RvLayBase(lay) == RV_LAY_G || n < 3 || n * (UInt32)dw > kBatchDwords || n > 65535) return false;
    for (i = 0; i < n; i++) if (!OkT(&v[i])) return false;
    FlushBatch();
    for (i = 0; i + 2 < n; i++) {               /* its n - 2 triangles, as HwPrimG's */
        const TQAVTexture *a = prim == R3D_PRIM_TRIANGLE_FAN ? &v[0] : &v[i];
        Sent(c, a->x, a->y, v[i + 1].x, v[i + 1].y, v[i + 2].x, v[i + 2].y);
    }
    w = TexW(c, v, n, NULL, NULL);              /* P1e: the whole strip or fan decides together */
    for (i = 0; i < n; i++) q = PutT(c, q, lay, op, &v[i], lean, w);   /* (P1d: fog's dword too) */
    tb0 = RvTB();
    d0 = gRvDwords;
    Drew(c);
    if (RvSeqDraw(prim, (UInt32)n, gBatch, dw)) {
        c->st.draws++; c->st.verts += n; c->st.tris += n - 2; c->st.dwords += gRvDwords - d0;
        gInfo.draws++; gInfo.vertices += n; gInfo.triangles += n - 2;
    }
    c->st.drawTB += RvTB() - tb0;
    return true;
}

/* ---- P1f (DESIGN.md "P1f" 2; r200_deferred_triangles.md): R200_3D's late drawing ------------------------------------
 * With ZSortedHint on, a triangle that needs blending is held: its vertices kept with a snapshot of the state, and the
 * context's held triangles drawn at RenderEnd, QAFlush, QASync, or the deletion of a texture one of them names. They
 * are drawn in R200_3D's order (RvDeferSort, walked from the last key: the farthest first), each under its own
 * snapshot, with blending on and no depth writes, taking the textures' images, the texel kill and the fog's start,
 * end and density as they are then. Task level only: every caller is a RAVE call */

static const unsigned long kSnapInt[RV_SNAP_INTS] = {
    kQATag_TextureOp, kQATag_Blend, kQATagGL_BlendSrc, kQATagGL_BlendDst, kQATag_AlphaTestFunc, kQATag_ZBufferMask,
    kQATag_ZFunction, kQATag_ChannelMask, kQATag_TextureFilter, kQATagGL_TextureWrapU, kQATagGL_TextureWrapV };

#define kDeferGrow  512UL                       /* records a growth adds (snapshots: kSnapGrow) */
#define kSnapGrow   64UL
#define kDeferCap   16384UL                     /* triangles a context holds at most: past it they are drawn at once */

static void TexHold(RvTex *t) { if (TexValid(t, RV_TEX_MAGIC)) t->held++; }
static void TexUnhold(RvTex *t) { if (TexValid(t, RV_TEX_MAGIC) && t->held) t->held--; }

/* the state a snapshot keeps (everything Prepare reads that an application sets), from the context and back */
static void SnapFrom(const RvCtx *c, RvSnap *s)
{
    int i;
    for (i = 0; i < RV_SNAP_INTS; i++) s->si[i] = c->si[kSnapInt[i]];
    s->alphaRef = c->sf[kQATag_AlphaTestRef];
    s->tex = c->tex;
    s->mtTex = c->mtTex;
    s->mtOn = c->mtOn; s->x2 = c->x2; s->mtWrapSet = c->mtWrapSet; s->alphaOn = c->alphaOn;
    s->mtOp = c->mtOp; s->mtMin = c->mtMin; s->mtMag = c->mtMag; s->mtBlendA = c->mtBlendA;
    s->mtWrapU = c->mtWrapU; s->mtWrapV = c->mtWrapV; s->mtFactor = c->mtFactor;
    s->fog = c->fog;
    S1Of(c, &s->s1);                            /* P1g (R4): its stage 1 as validation programs it (DeferSnap: a bitmap's
                                                 * is the context's, not its one-unit draw's) */
}

static void SnapTo(RvCtx *c, const RvSnap *s)
{
    int i;
    for (i = 0; i < RV_SNAP_INTS; i++) c->si[kSnapInt[i]] = s->si[i];
    c->sf[kQATag_AlphaTestRef] = s->alphaRef;
    c->tex = s->tex;
    c->mtTex = s->mtTex;
    c->mtOn = s->mtOn; c->x2 = s->x2; c->mtWrapSet = s->mtWrapSet; c->alphaOn = s->alphaOn;
    c->mtOp = s->mtOp; c->mtMin = s->mtMin; c->mtMag = s->mtMag; c->mtBlendA = s->mtBlendA;
    c->mtWrapU = s->mtWrapU; c->mtWrapV = s->mtWrapV; c->mtFactor = s->mtFactor;
    c->fog = s->fog;
}

/* a block for the late drawing. Inside a draw call only temporary memory, locked: a NewPtr there could compact the
 * application heap and move an unlocked block whose vertices the call is still reading (independent review of P1f;
 * no draw call allocated before P1f), or run the application's GrowZone procedure. At a context's creation (atCreate),
 * which applications expect to allocate, RamGet's policy: temporary memory, else the application heap while 2 MB stay
 * free. Never the system heap (NV34 wolf-1) */
static void *DeferBlock(UInt32 bytes, Handle *h, int atCreate)
{
    OSErr e = noErr;
    Ptr p;
    *h = TempNewHandle((Size)bytes, &e);
    if (*h && e == noErr) {
        HLock(*h);
        EbTake(**h, *h, bytes, "DeferBlock");  /* run 5 */
        return (void *)**h;
    }
    *h = NULL;
    if (atCreate && FreeMem() > (long)bytes + 2 * 1024 * 1024 && (p = NewPtr((Size)bytes)) != NULL) {
        EbTake(p, NULL, bytes, "DeferBlock");   /* run 5 */
        return (void *)p;
    }
    return NULL;
}

static void DeferBlockFree(void *p, Handle h)
{
    EbFree(h ? (const void *)*h : (const void *)p);    /* run 5 */
    if (h) DisposeHandle(h);
    else if (p) DisposePtr((Ptr)p);
}

/* a bigger block for the records and keys (or the snapshots), the held ones copied: false when the cap is reached or
 * there is no room, and the triangle is then drawn at once */
static Boolean DeferGrowTo(RvCtx *c, UInt32 cap, int atCreate)
{
    RvDefer *d;
    RvDeferKey *k;
    Handle dh, kh;
    if (cap > kDeferCap) return false;
    d = (RvDefer *)DeferBlock(cap * (UInt32)sizeof(RvDefer), &dh, atCreate);
    k = d ? (RvDeferKey *)DeferBlock(cap * (UInt32)sizeof(RvDeferKey), &kh, atCreate) : NULL;
    if (!d || !k) {
        if (d) DeferBlockFree(d, dh);
        return false;
    }
    if (c->dfN) {
        memcpy(d, c->df, c->dfN * sizeof(RvDefer));
        memcpy(k, c->dfKey, c->dfN * sizeof(RvDeferKey));
    }
    DeferBlockFree(c->df, c->dfH);
    DeferBlockFree(c->dfKey, c->dfKeyH);
    c->df = d;
    c->dfH = dh;
    c->dfKey = k;
    c->dfKeyH = kh;
    c->dfCap = cap;
    return true;
}

static Boolean DeferGrow(RvCtx *c) { return DeferGrowTo(c, c->dfCap + kDeferGrow, 0); }

static Boolean SnapGrowTo(RvCtx *c, UInt32 cap, int atCreate)
{
    Handle h;
    RvSnap *s = (RvSnap *)DeferBlock(cap * (UInt32)sizeof(RvSnap), &h, atCreate);
    if (!s) return false;
    if (c->dfSnapN) memcpy(s, c->dfSnap, c->dfSnapN * sizeof(RvSnap));
    DeferBlockFree(c->dfSnap, c->dfSnapH);
    c->dfSnap = s;
    c->dfSnapH = h;
    c->dfSnapCap = cap;
    return true;
}

static Boolean SnapGrow(RvCtx *c) { return SnapGrowTo(c, c->dfSnapCap + kSnapGrow, 0); }

/* every block let go (the context deleted) */
static void DeferFreeAll(RvCtx *c)
{
    DeferBlockFree(c->df, c->dfH);
    DeferBlockFree(c->dfKey, c->dfKeyH);
    DeferBlockFree(c->dfSnap, c->dfSnapH);
    c->df = NULL; c->dfKey = NULL; c->dfSnap = NULL;
    c->dfH = c->dfKeyH = c->dfSnapH = NULL;
    c->dfCap = c->dfSnapCap = 0;
}

/* the held triangles' textures let go, the list empty (after a drawing or a drop) */
static void DeferRelease(RvCtx *c)
{
    UInt32 i;
    for (i = 0; i < c->dfN; i++) TexUnhold(c->df[i].bmp);
    for (i = 0; i < c->dfSnapN; i++) { TexUnhold(c->dfSnap[i].tex); TexUnhold(c->dfSnap[i].mtTex); }
    c->dfN = 0;
    c->dfSnapN = 0;
    c->snapDirty = 1;
}

/* the held triangles dropped undrawn: no frame open at a QAFlush or QASync (R200_3D's, priv+0x14F0), a RenderAbort
 * (ATI's would draw them with the next frame's: DESIGN.md "P1f" 2.4, a deliberate difference), the context deleted,
 * or a held texture deleted with no frame open */
static void DeferDrop(RvCtx *c, int why)
{
    static const char *const kWhy[5] = { "no frame was open", "a RenderAbort (ATI's engine would draw them with the "
                                         "next frame)", "the context was deleted", "a held texture was deleted outside "
                                         "a frame", "the engine is off" };
    if (!c->dfN) { DeferRelease(c); return; }
    c->st.deferDropped += c->dfN;
    gInfo.deferDropped += c->dfN;
    if (ONCE(30, (c->id << 3) | (UInt32)why))
        LogF("ctx %lu: %lu held triangle(s) dropped undrawn: %s", (unsigned long)c->id, (unsigned long)c->dfN,
             kWhy[why >= 0 && why <= 4 ? why : 0]);
    DeferRelease(c);
}

static Boolean DeferFull(RvCtx *c)
{
    c->st.deferNow++;
    gInfo.deferNow++;
    if (!c->dfFull) {
        c->dfFull = 1;
        LogF("ctx %lu: a triangle to be drawn late is drawn at once: %s (%lu held)", (unsigned long)c->id,
             c->dfCap >= kDeferCap ? "the list is at its cap" : "no memory for the list", (unsigned long)c->dfN);
    }
    return false;
}

/* a snapshot of the state now (bitmap: the context's own texture in place of the bitmap, as R200_3D's holds priv+0x11C0
 * while drawBitmap programs its own; the next triangle then takes a new one) */
static Boolean DeferSnap(RvCtx *c, int bitmap, RvTex *ctxTex)
{
    RvSnap *s;
    if (c->dfSnapN >= c->dfSnapCap && !SnapGrow(c)) return false;
    s = &c->dfSnap[c->dfSnapN];
    SnapFrom(c, s);
    if (bitmap) s->tex = ctxTex;
    if (bitmap) s->s1 = c->bmpS1;               /* P1g (R4): the context's, which the bitmap's draw left alone */
    TexHold(s->tex);
    TexHold(s->mtTex);
    c->dfSnapN++;
    c->snapDirty = bitmap;
    c->st.deferSnaps++;
    gInfo.deferSnaps++;
    return true;
}

/* holds one triangle (TQAVTexture or TQAVGouraud vertices); false when it cannot, and the caller draws it now */
static Boolean DeferTri(RvCtx *c, int textured, int flat2D, const void *a, const void *b, const void *d, RvTex *bmp,
                        RvTex *ctxTex)
{
    const void *p[3];
    RvDefer *r;
    int i;
    if (c->dfN >= c->dfCap && !DeferGrow(c)) return DeferFull(c);
    if ((c->snapDirty || !c->dfSnapN || bmp) && !DeferSnap(c, bmp != NULL, ctxTex)) return DeferFull(c);
    if (!bmp) {                                 /* P1g (R4): its validation, which sends what it programs (a bitmap's:
                                                 * DrawBitmap's own) */
        RvS1 k;
        S1Of(c, &k);
        RvS1Validate(&c->s1, &k, c->mtOn, textured ? RV_DRAW_TEX : RV_DRAW_COL);
    }
    r = &c->df[c->dfN];
    p[0] = a; p[1] = b; p[2] = d;
    for (i = 0; i < 3; i++) {
        if (textured) r->v[i] = *(const RvVT *)p[i];
        else {
            memset(&r->v[i], 0, sizeof(RvVT));
            memcpy(&r->v[i], p[i], sizeof(RvVG));
        }
    }
    r->bmp = bmp;
    TexHold(bmp);
    r->snap = c->dfSnapN - 1;
    r->textured = (UInt8)(textured != 0);
    r->flat2D = (UInt8)(flat2D != 0);
    r->isBmp = (UInt8)(bmp != NULL);
    r->rule = (UInt8)(bmp && c->bmpRule ? 1 | (c->bmpCtxA ? 2 : 0) | ((c->bmpRuleOp & RV_TOP_MODULATE) ? 4 : 0) : 0);
    r->s1On = (UInt8)(c->s1.blend != 0);        /* P1g (R4): as its validation (above, or DrawBitmap's) left it */
    RvDeferKeyOf(&c->dfKey[c->dfN], r->v[0].z, r->v[1].z, r->v[2].z, c->dfN);
    c->dfN++;
    c->st.deferHeld++;
    gInfo.deferHeld++;
    return true;
}

/* draws the held triangles (R200_3D's func_66380 and func_66920). cause: RV_DEFER_* (RvInfo's count) */
static void DeferDraw(RvCtx *c, int cause)
{
    RvSnap live;
    UInt32 k, n = c->dfN, last = 0xFFFFFFFFUL;
    int lean, rn, differ = 0;
    if (!n) return;
    if (!RvEngineOn()) { DeferDrop(c, 4); return; }
    if (!c->inFrame) { DeferDrop(c, cause == RV_DEFER_DELETE ? 3 : 0); return; }
    SnapFrom(c, &live);
    RvDeferSort(c->dfKey, n);
    c->replaying = 1;
    c->replayOp = live.si[0];                   /* kSnapInt[0]: TextureOp */
    c->replayMt = live.mtOn;
    lean = kLean(c);
    rn = (c->features & RV_F_NOATIBLEND) ? -1 : 1;     /* blended under its blend tags (R200_3D sets ALPHA_BLEND_ENABLE) */
    for (k = n; k-- > 0; ) {
        RvDefer *r = &c->df[c->dfKey[k].idx];
        const TQAVTexture *vt = (const TQAVTexture *)r->v;
        unsigned long op = 0;
        int lay;
        if (r->snap != last) {
            SnapTo(c, &c->dfSnap[r->snap]);
            /* the fog's start, end and density, and their terms, as they are now (r200_fog.md section 5) */
            c->fog.v[4] = live.fog.v[4];
            c->fog.v[5] = live.fog.v[5];
            c->fog.v[6] = live.fog.v[6];
            c->fog.slope = live.fog.slope;
            c->fog.kExp = live.fog.kExp;
            c->fog.kExp2 = live.fog.kExp2;
            last = r->snap;
        }
        if (r->isBmp) {                         /* the snapshot's texture over the bitmap's, as R200_3D's re-bind */
            if (!c->tex) c->tex = r->bmp;
            last = 0xFFFFFFFFUL;
        }
        /* P1g (R4): the replay sends no stage 1, so every two-unit record goes with the GPU's (counted when a record's
         * own differs from it) */
        if (r->textured && c->mtOn && !RvS1Same(&c->dfSnap[r->snap].s1, &c->s1.gpu)) differ = 1;
        c->inBmp = r->isBmp;                    /* P1g (R2): a bitmap's quad keeps the alpha rule it was drawn under */
        c->bmpKillCtx = 0;                      /* (its kill: the live state's, below) */
        c->replayS1On = r->s1On;                /* P1g (R4): its TEX_BLEND_1_ENABLE, which the restore sends */
        c->bmpRule = r->rule & 1;
        c->bmpCtxA = (r->rule & 2) != 0;
        c->bmpRuleOp = (r->rule & 4) ? RV_TOP_MODULATE : 0;
        if (r->textured) {
            lay = Prepare(c, 1, r->flat2D, 0, &op, NULL, rn);
            if (lay >= 0) TriAny(c, lay, lean, op, &vt[0], &vt[1], &vt[2]);
        } else {
            TQAVGouraud g[3];
            int i;
            for (i = 0; i < 3; i++) memcpy(&g[i], &r->v[i], sizeof(TQAVGouraud));
            if (Prepare(c, 0, r->flat2D, 0, &op, NULL, rn) >= 0) TriG(c, lean, &g[0], &g[1], &g[2]);
        }
        c->inBmp = 0;
        c->bmpRule = 0;
        c->st.deferDrawn++;
        gInfo.deferDrawn++;
    }
    SnapTo(c, &live);
    c->replaying = 0;
    c->st.deferLists++;
    gInfo.deferLists[cause & 3]++;
    if (differ && c->ati && !(c->features & RV_F_NOS1GPU)) { c->st.listsS1++; gInfo.listsS1++; }   /* P1g (R4) */
    DeferRelease(c);
}

/* a texture about to be deleted while held triangles name it: every one of this process's contexts that holds
 * triangles draws them (no frame open: drops them), as R200_3D's texture deletion (func_70CE0 -> func_70EF0) */
static void DeferForTex(RvTex *t)
{
    RvCtx *c;
    for (c = gCtxList; c; c = c->nextCtx) {
        if (!c->dfN) continue;
        if (c->inFrame && Ready()) {
            ENTER(c);
            DeferDraw(c, RV_DEFER_DELETE);
            LEAVE(c);
        } else {
            DeferDrop(c, 3);
        }
    }
    if (t->held && ONCE(31, t->id))             /* (a snapshot of another process's context: not this copy's to draw) */
        LogF("texture %lu deleted while %lu held reference(s) remain", (unsigned long)t->id, (unsigned long)t->held);
}

/* P1f: ATI's rules for a draw of this context: on, its per-primitive blending applies (Prepare's needs); state, the
 * state's part of whether a primitive needs blending (the GL blend; the bound texture for a textured draw, and in alpha
 * fog for any); afog, alpha fog (no vertex alpha counts, nothing is held); defer, ZSortedHint holds the primitives that
 * need blending. A primitive's own part is a vertex alpha under 255/256 (RvAlphaAti) */
typedef struct { int on, state, afog, defer; } RvAti;

static void AtiOf(RvCtx *c, int textured, RvAti *a)
{
    RvTex *t = c->tex;
    int texNeeds = 0, alpha1 = 0;
    a->on = c->ati && !c->gl && !(c->features & RV_F_NOATIBLEND);
    a->afog = c->fog.m == RV_FOG_ALPHA && !(c->features & RV_F_NOFOG);
    /* a colour table's texture by what its converted texels hold (F6's alphaLevels), not by its table: a table that
     * made index 0 transparent may be deleted while the texels keep it (R3xx RAVE Test's S24 cell 2) */
    if ((textured || a->afog) && TexValid(t, RV_TEX_MAGIC)) {
        /* P1g (R6): a colour table's transparent index stored as ARGB1555 takes the texel kill, not blending. R2: a
         * bitmap's under the context's TextureOp and 1012 (KillOpMt) */
        int clKill = c->ati && !(c->features & RV_F_NOCLKILL) && t->gf == RV_GF_1555, kMt;
        unsigned long kOp;
        KillOpMt(c, c->si[kQATag_TextureOp] & 0xFUL, &kOp, &kMt);
        texNeeds = RvTexNeedsBlend((int)t->pixelType, t->alphaLevels != 0, kOp, kMt, clKill);
        alpha1 = t->pixelType == RV_PIX_ALPHA1;
    }
    a->state = RvAtiNeedsBlend(c->si[kQATag_Blend] == RV_BLEND_OPENGL, texNeeds, 0, textured, a->afog);
    /* an Alpha1 texture or bitmap (text) is never held: what ATI's engine does with one is not measured, and a held
     * bitmap's replay would draw the context's texture over the whole quad in the glyphs' place (independent review).
     * It is drawn at once and blended, as before P1f */
    a->defer = c->ati && !c->gl && c->hint && !c->replaying && c->inFrame && !a->afog && !alpha1 &&
               !(c->features & RV_F_NODEFER);
}

/* a primitive's need: the state's, or (outside alpha fog) one of its vertex alphas under 255/256 */
static int AtiNeeds(const RvAti *a, float a0, float a1, float a2)
{
    return a->state || (!a->afog && !(RvAlphaAti(a0) && RvAlphaAti(a1) && RvAlphaAti(a2)));
}

/* Prepare's needs argument for a draw whose primitives all need (n) or all do not */
#define AtiArg(a, n) ((a)->on ? ((n) != 0) : -1)

/* the i-th triangle of a vertex list, in the order the engine has always drawn them (a strip's odd ones turned) */
static int ListTri(unsigned long mode, unsigned long n, unsigned long i, unsigned long *ia, unsigned long *ib,
                   unsigned long *ic)
{
    switch ((int)mode) {
    case kQAVertexMode_Strip:
        if (i + 2 >= n) return 0;
        if (i & 1) { *ia = i + 1; *ib = i; } else { *ia = i; *ib = i + 1; }
        *ic = i + 2;
        return 1;
    case kQAVertexMode_Fan:
        if (i + 2 >= n) return 0;
        *ia = 0; *ib = i + 1; *ic = i + 2;
        return 1;
    case kQAVertexMode_Tri:
        if (3 * i + 2 >= n) return 0;
        *ia = 3 * i; *ib = 3 * i + 1; *ic = 3 * i + 2;
        return 1;
    }
    return 0;
}

static float ListA(int textured, const TQAVGouraud *vg, const TQAVTexture *vt, unsigned long i)
{
    return textured ? vt[i].a : vg[i].a;
}

/* how a vertex list's triangles stand under ATI's rules: 0 none needs blending, 1 every one does, 2 some do */
static int ListNeeds(const RvAti *at, int textured, unsigned long n, unsigned long mode, const TQAVGouraud *vg,
                     const TQAVTexture *vt)
{
    unsigned long i, ia, ib, ic, k = 0, m = 0;
    if (at->state) return 1;
    if (at->afog) return 0;
    for (i = 0; ListTri(mode, n, i, &ia, &ib, &ic); i++) {
        k++;
        if (AtiNeeds(at, ListA(textured, vg, vt, ia), ListA(textured, vg, vt, ib), ListA(textured, vg, vt, ic))) m++;
    }
    return m == 0 ? 0 : m == k ? 1 : 2;
}

/* a vertex list triangle by triangle, where ATI's rules part it: a triangle held for later, or one whose blending
 * differs from its neighbours'. Prepare again whenever the decision changes; F2's hardware strips, F6 and F9 are not
 * taken on such a list (the same pixels) */
static void ListParted(RvCtx *c, const RvAti *at, int textured, int flat2D, unsigned long n, unsigned long mode,
                       const TQAVGouraud *vg, const TQAVTexture *vt)
{
    unsigned long i, ia, ib, ic, op = 0;
    int cur = -2, lay = -1, lean = kLean(c);
    for (i = 0; ListTri(mode, n, i, &ia, &ib, &ic); i++) {
        int nd = AtiNeeds(at, ListA(textured, vg, vt, ia), ListA(textured, vg, vt, ib), ListA(textured, vg, vt, ic));
        if (at->defer && nd &&
            (textured ? DeferTri(c, 1, flat2D, &vt[ia], &vt[ib], &vt[ic], NULL, NULL)
                      : DeferTri(c, 0, flat2D, &vg[ia], &vg[ib], &vg[ic], NULL, NULL)))
            continue;
        if (nd != cur) {
            lay = Prepare(c, textured, flat2D, 0, &op, NULL, AtiArg(at, nd));
            cur = nd;
        }
        if (lay < 0) continue;
        if (textured) TriAny(c, lay, lean, op, &vt[ia], &vt[ib], &vt[ic]);
        else TriG(c, lean, &vg[ia], &vg[ib], &vg[ic]);
    }
}

/* a line or a point as a quad (two Gouraud triangles): a line thickened across its minor axis (no square root: the G4
 * has no fsqrt), a point a square of side Width */
static void LineQuad(RvCtx *c, int lean, const TQAVGouraud *a, const TQAVGouraud *b)
{
    float w = c->sf[kQATag_Width] > 0.0f ? c->sf[kQATag_Width] * 0.5f : 0.5f;
    float dx = b->x - a->x, dy = b->y - a->y, ox, oy;
    TQAVGouraud p[4];
    if ((dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy)) { ox = 0.0f; oy = w; } else { ox = w; oy = 0.0f; }
    p[0] = *a; p[1] = *b; p[2] = *b; p[3] = *a;
    p[0].x += ox; p[0].y += oy; p[1].x += ox; p[1].y += oy;
    p[2].x -= ox; p[2].y -= oy; p[3].x -= ox; p[3].y -= oy;
    TriG(c, lean, &p[0], &p[1], &p[2]);
    TriG(c, lean, &p[0], &p[2], &p[3]);
}

static void PointQuad(RvCtx *c, int lean, const TQAVGouraud *v)
{
    float w = c->sf[kQATag_Width] > 0.0f ? c->sf[kQATag_Width] * 0.5f : 0.5f;
    TQAVGouraud p[4];
    p[0] = p[1] = p[2] = p[3] = *v;
    p[0].x -= w; p[0].y -= w; p[1].x += w; p[1].y -= w;
    p[2].x += w; p[2].y += w; p[3].x -= w; p[3].y += w;
    TriG(c, lean, &p[0], &p[1], &p[2]);
    TriG(c, lean, &p[0], &p[2], &p[3]);
}

static void DrawPoint(const TQADrawContext *dc, const TQAVGouraud *v)
{
    RvCtx *c = Ctx(dc);
    unsigned long op;
    RvAti at;
    if (!c || !Ready() || !v) return;
    {
        ENTER(c);
        c->st.cOther++;
        AtiOf(c, 0, &at);                       /* P1f: points and lines are never held, but blended as ATI's */
        if (Prepare(c, 0, c->ati && RvFlat2DG((const RvVG *)v, 1), RvOpaqueG((const RvVG *)v, 1, kLean(c)), &op,
                    NULL, AtiArg(&at, AtiNeeds(&at, v->a, v->a, v->a))) >= 0)
            PointQuad(c, (c->features & RV_F_LEAN) != 0, v);
        LEAVE(c);
    }
}

static void DrawLine(const TQADrawContext *dc, const TQAVGouraud *v0, const TQAVGouraud *v1)
{
    RvCtx *c = Ctx(dc);
    unsigned long op;
    RvAti at;
    if (!c || !Ready() || !v0 || !v1) return;
    {
        ENTER(c);
        c->st.cOther++;
        AtiOf(c, 0, &at);                       /* P1f: as DrawPoint */
        if (Prepare(c, 0, c->ati && RvFlat2DG((const RvVG *)v0, 1) && RvFlat2DG((const RvVG *)v1, 1),
                    RvOpaqueG((const RvVG *)v0, 1, kLean(c)) && RvOpaqueG((const RvVG *)v1, 1, kLean(c)), &op,
                    NULL, AtiArg(&at, AtiNeeds(&at, v0->a, v1->a, v1->a))) >= 0)
            LineQuad(c, (c->features & RV_F_LEAN) != 0, v0, v1);
        LEAVE(c);
    }
}

static void DrawTriGouraud(const TQADrawContext *dc, const TQAVGouraud *v0, const TQAVGouraud *v1,
                           const TQAVGouraud *v2, unsigned long flags)
{
    RvCtx *c = Ctx(dc);
    unsigned long op;
    int flat, nd;
    RvAti at;
    (void)flags;
    if (!c || !Ready()) return;
    {
        ENTER(c);
        c->st.cTri++;
        flat = c->ati && v0->z <= 0.0f && v1->z <= 0.0f && v2->z <= 0.0f;
        TRACE(c, ("T TriG (%ld %ld %ld)/1000 %s", F1000(v0->x), F1000(v0->y), F1000(v0->z), flat ? "2D" : ""));
        AtiOf(c, 0, &at);                       /* P1f: held for later, or blended as ATI's */
        nd = AtiNeeds(&at, v0->a, v1->a, v2->a);
        if (!(at.defer && nd && DeferTri(c, 0, flat, v0, v1, v2, NULL, NULL)) &&
            Prepare(c, 0, flat, RvAlphaIsOne(v0->a, kLean(c)) && RvAlphaIsOne(v1->a, kLean(c)) &&
                    RvAlphaIsOne(v2->a, kLean(c)), &op, NULL, AtiArg(&at, nd)) >= 0)
            TriG(c, (c->features & RV_F_LEAN) != 0, v0, v1, v2);
        LEAVE(c);
    }
}

static void DrawTriTexture(const TQADrawContext *dc, const TQAVTexture *v0, const TQAVTexture *v1,
                           const TQAVTexture *v2, unsigned long flags)
{
    RvCtx *c = Ctx(dc);
    unsigned long op = 0;
    int flat, lay, nd;
    RvAti at;
    (void)flags;
    if (!c || !Ready()) return;
    {
        ENTER(c);
        c->st.cTri++;
        flat = c->ati && v0->z <= 0.0f && v1->z <= 0.0f && v2->z <= 0.0f && v0->invW == 1.0f && v1->invW == 1.0f &&
               v2->invW == 1.0f;
        TRACE(c, ("T TriT (%ld %ld %ld w %ld)/1000 tex %lu %s", F1000(v0->x), F1000(v0->y), F1000(v0->z),
                  F1000(v0->invW), TexValid(c->tex, RV_TEX_MAGIC) ? (unsigned long)c->tex->id : 0UL, flat ? "2D" : ""));
        AtiOf(c, 1, &at);                       /* P1f: held for later, or blended as ATI's */
        nd = AtiNeeds(&at, v0->a, v1->a, v2->a);
        if (!(at.defer && nd && DeferTri(c, 1, flat, v0, v1, v2, NULL, NULL))) {
            lay = Prepare(c, 1, flat, RvAlphaIsOne(v0->a, kLean(c)) && RvAlphaIsOne(v1->a, kLean(c)) &&
                          RvAlphaIsOne(v2->a, kLean(c)), &op, NULL, AtiArg(&at, nd));
            if (lay >= 0) TriAny(c, lay, (c->features & RV_F_LEAN) != 0, op, v0, v1, v2);
        }
        LEAVE(c);
    }
}

static void DrawVGouraud(const TQADrawContext *dc, unsigned long n, TQAVertexMode mode, const TQAVGouraud v[],
                         const unsigned long flags[])
{
    RvCtx *c = Ctx(dc);
    unsigned long op, i;
    int lean, lay, ln, flat;
    RvKey key, *kp = NULL;
    UInt32 drop0;
    RvAti at;
    (void)flags;
    if (!c || !Ready() || !v || n == 0) return;
    {
        ENTER(c);
        c->st.cVTri++;
        lean = (c->features & RV_F_LEAN) != 0;
        drop0 = c->st.dropped;
        flat = c->ati && RvFlat2DG((const RvVG *)v, n);
        AtiOf(c, 0, &at);
        if (mode == kQAVertexMode_Tri || mode == kQAVertexMode_Strip || mode == kQAVertexMode_Fan) {  /* F9's draws */
            key.v = v; key.stride = sizeof(TQAVGouraud); key.n = (UInt32)n; key.mode = (UInt32)mode;
            kp = &key;
            /* P1f: triangles held for later, or blended unlike their neighbours: the list goes triangle by triangle */
            ln = ListNeeds(&at, 0, n, (unsigned long)mode, v, NULL);
            if ((at.defer && ln) || (at.on && ln == 2)) {
                TRACE(c, ("T VG n %lu mode %d parted (P1f: %s)", n, (int)mode, at.defer && ln ? "held" : "mixed"));
                ListParted(c, &at, 0, flat, n, (unsigned long)mode, v, NULL);
                c->zrAdd = 0;
                LEAVE(c);
                return;
            }
        } else {                                /* points and lines: one decision for the draw */
            for (i = 0, ln = at.state; i < n && !ln; i++) ln = AtiNeeds(&at, v[i].a, v[i].a, v[i].a);
        }
        TRACE(c, ("T VG n %lu mode %d (%ld %ld %ld)/1000", n, (int)mode, F1000(v[0].x), F1000(v[0].y), F1000(v[0].z)));
        lay = Prepare(c, 0, flat, RvOpaqueG((const RvVG *)v, n, lean), &op, kp, AtiArg(&at, ln));
        if (lay >= 0) {
            switch ((int)mode) {
            case kQAVertexMode_Point:
                for (i = 0; i < n; i++) PointQuad(c, lean, &v[i]);
                break;
            case kQAVertexMode_Line:
                for (i = 0; i + 1 < n; i += 2) LineQuad(c, lean, &v[i], &v[i + 1]);
                break;
            case kQAVertexMode_Polyline:
                for (i = 0; i + 1 < n; i++) LineQuad(c, lean, &v[i], &v[i + 1]);
                break;
            case kQAVertexMode_Strip:
                if ((c->features & RV_F_PRIMS) && HwPrimG(c, lean, R3D_PRIM_TRIANGLE_STRIP, n, v)) break;
                for (i = 0; i + 2 < n; i++)
                    if (i & 1) TriG(c, lean, &v[i + 1], &v[i], &v[i + 2]);
                    else TriG(c, lean, &v[i], &v[i + 1], &v[i + 2]);
                break;
            case kQAVertexMode_Fan:
                if ((c->features & RV_F_PRIMS) && HwPrimG(c, lean, R3D_PRIM_TRIANGLE_FAN, n, v)) break;
                for (i = 1; i + 1 < n; i++) TriG(c, lean, &v[0], &v[i], &v[i + 1]);
                break;
            default:                            /* kQAVertexMode_Tri */
                for (i = 0; i + 2 < n; i += 3) TriG(c, lean, &v[i], &v[i + 1], &v[i + 2]);
                break;
            }
            /* F9: remembered only if every triangle went (none dropped for a vertex out of range) */
            if (c->zrAdd && kp && c->st.dropped == drop0)
                RvZRepAdd(&c->zr, v, sizeof(TQAVGouraud), (UInt32)n, (UInt32)mode, lay, lean);
        }
        c->zrAdd = 0;
        LEAVE(c);
    }
}

static void DrawVTexture(const TQADrawContext *dc, unsigned long n, TQAVertexMode mode, const TQAVTexture v[],
                         const unsigned long flags[])
{
    RvCtx *c = Ctx(dc);
    unsigned long op = 0, i;
    int lean, lay, ln = 0, flat;
    RvKey key, *kp = NULL;
    UInt32 drop0;
    RvAti at;
    (void)flags;
    if (!c || !Ready() || !v || n == 0) return;
    {
        ENTER(c);
        c->st.cVTri++;
        lean = (c->features & RV_F_LEAN) != 0;
        drop0 = c->st.dropped;
        flat = c->ati && RvFlat2DT((const RvVT *)v, n);
        AtiOf(c, 1, &at);
        if (mode == kQAVertexMode_Tri || mode == kQAVertexMode_Strip || mode == kQAVertexMode_Fan) {  /* F9's draws */
            key.v = v; key.stride = sizeof(TQAVTexture); key.n = (UInt32)n; key.mode = (UInt32)mode;
            kp = &key;
            /* P1f: as DrawVGouraud */
            ln = ListNeeds(&at, 1, n, (unsigned long)mode, NULL, v);
            if ((at.defer && ln) || (at.on && ln == 2)) {
                TRACE(c, ("T VT n %lu mode %d parted (P1f: %s)", n, (int)mode, at.defer && ln ? "held" : "mixed"));
                ListParted(c, &at, 1, flat, n, (unsigned long)mode, NULL, v);
                c->zrAdd = 0;
                LEAVE(c);
                return;
            }
        }
        TRACE(c, ("T VT n %lu mode %d (%ld %ld %ld w %ld)/1000 tex %lu", n, (int)mode, F1000(v[0].x), F1000(v[0].y),
                  F1000(v[0].z), F1000(v[0].invW), TexValid(c->tex, RV_TEX_MAGIC) ? (unsigned long)c->tex->id : 0UL));
        lay = Prepare(c, 1, flat, RvOpaqueT((const RvVT *)v, n, lean), &op, kp, AtiArg(&at, ln));
        if (lay >= 0) {
            switch ((int)mode) {
            case kQAVertexMode_Strip:
                if ((c->features & RV_F_PRIMS) && HwPrimT(c, lay, lean, op, R3D_PRIM_TRIANGLE_STRIP, n, v)) break;
                for (i = 0; i + 2 < n; i++)
                    if (i & 1) TriAny(c, lay, lean, op, &v[i + 1], &v[i], &v[i + 2]);
                    else TriAny(c, lay, lean, op, &v[i], &v[i + 1], &v[i + 2]);
                break;
            case kQAVertexMode_Fan:
                if ((c->features & RV_F_PRIMS) && HwPrimT(c, lay, lean, op, R3D_PRIM_TRIANGLE_FAN, n, v)) break;
                for (i = 1; i + 1 < n; i++) TriAny(c, lay, lean, op, &v[0], &v[i], &v[i + 1]);
                break;
            case kQAVertexMode_Tri:
                for (i = 0; i + 2 < n; i += 3) TriAny(c, lay, lean, op, &v[i], &v[i + 1], &v[i + 2]);
                break;
            default: {                          /* points and lines of textured vertices: in their vertex colours */
                TQAVGouraud a, b;
                unsigned long op2;
                RvAti ag;
                int gn, lay2;
                AtiOf(c, 0, &ag);               /* P1f: Gouraud's rule, one decision for the draw */
                for (i = 0, gn = ag.state; i < n && !gn; i++) gn = AtiNeeds(&ag, v[i].a, v[i].a, v[i].a);
                c->s1Skip = 1;                  /* P1g (R4): R200_3D validated the call once, as textured */
                lay2 = Prepare(c, 0, 0, RvOpaqueT((const RvVT *)v, n, lean), &op2, NULL, AtiArg(&ag, gn));
                c->s1Skip = 0;
                if (lay2 < 0) break;            /* GFromT keeps each alpha */
                for (i = 0; i < n; i++) {
                    GFromT(&v[i], op, &a);
                    if (mode == kQAVertexMode_Point) PointQuad(c, lean, &a);
                    else if (i + 1 < n && (mode == kQAVertexMode_Polyline || !(i & 1))) {
                        GFromT(&v[i + 1], op, &b);
                        LineQuad(c, lean, &a, &b);
                    }
                }
                break;
            }
            }
            /* F9: remembered only if every triangle went (none dropped for a vertex out of range) */
            if (c->zrAdd && kp && c->st.dropped == drop0)
                RvZRepAdd(&c->zr, v, sizeof(TQAVTexture), (UInt32)n, (UInt32)mode, lay, lean);
        }
        c->zrAdd = 0;
        LEAVE(c);
    }
}

static void SubmitVerticesGouraud(const TQADrawContext *dc, unsigned long n, const TQAVGouraud *v)
{
    RvCtx *c = Ctx(dc);
    if (c) { c->vg = v; c->nvg = n; }
}

static void SubmitVerticesTexture(const TQADrawContext *dc, unsigned long n, const TQAVTexture *v)
{
    RvCtx *c = Ctx(dc);
    if (c) { c->vt = v; c->nvt = n; }
}

static void DrawTriMeshGouraud(const TQADrawContext *dc, unsigned long n, const TQAIndexedTriangle *t)
{
    RvCtx *c = Ctx(dc);
    unsigned long op, i, m = 0, kk = 0;
    int lean, opq, cur = -2;
    RvAti at;
    if (!c || !Ready() || !t || !c->vg || n == 0) return;
    {
        ENTER(c);
        c->st.cMesh++;
        lean = (c->features & RV_F_LEAN) != 0;
        TRACE(c, ("T MeshG n %lu of %lu vertices", n, c->nvg));
        AtiOf(c, 0, &at);
        for (i = 0, opq = 1; i < n; i++) {      /* every vertex its triangles name (the ones that will be drawn) */
            const unsigned long *k = t[i].vertices;
            if (k[0] >= c->nvg || k[1] >= c->nvg || k[2] >= c->nvg) continue;
            opq = opq && RvAlphaIsOne(c->vg[k[0]].a, lean) && RvAlphaIsOne(c->vg[k[1]].a, lean) &&
                  RvAlphaIsOne(c->vg[k[2]].a, lean);
            kk++;
            if (AtiNeeds(&at, c->vg[k[0]].a, c->vg[k[1]].a, c->vg[k[2]].a)) m++;
        }
        if ((at.defer && m) || (at.on && m && m != kk)) {      /* P1f: triangle by triangle (as ListParted) */
            int lay = -1;
            for (i = 0; i < n; i++) {
                const unsigned long *k = t[i].vertices;
                int nd;
                if (k[0] >= c->nvg || k[1] >= c->nvg || k[2] >= c->nvg) { c->st.dropped++; continue; }
                nd = AtiNeeds(&at, c->vg[k[0]].a, c->vg[k[1]].a, c->vg[k[2]].a);
                if (at.defer && nd && DeferTri(c, 0, 0, &c->vg[k[0]], &c->vg[k[1]], &c->vg[k[2]], NULL, NULL)) continue;
                if (nd != cur) { lay = Prepare(c, 0, 0, 0, &op, NULL, AtiArg(&at, nd)); cur = nd; }
                if (lay >= 0) TriG(c, lean, &c->vg[k[0]], &c->vg[k[1]], &c->vg[k[2]]);
            }
        } else if (Prepare(c, 0, 0, opq, &op, NULL, AtiArg(&at, m != 0)) >= 0) {
            for (i = 0; i < n; i++) {
                const unsigned long *k = t[i].vertices;
                if (k[0] >= c->nvg || k[1] >= c->nvg || k[2] >= c->nvg) { c->st.dropped++; continue; }
                TriG(c, lean, &c->vg[k[0]], &c->vg[k[1]], &c->vg[k[2]]);
            }
        }
        LEAVE(c);
    }
}

static void DrawTriMeshTexture(const TQADrawContext *dc, unsigned long n, const TQAIndexedTriangle *t)
{
    RvCtx *c = Ctx(dc);
    unsigned long op = 0, i, m = 0, kk = 0;
    int lean, lay = -1, opq, cur = -2;
    RvAti at;
    if (!c || !Ready() || !t || !c->vt || n == 0) return;
    {
        ENTER(c);
        c->st.cMesh++;
        lean = (c->features & RV_F_LEAN) != 0;
        TRACE(c, ("T MeshT n %lu of %lu vertices tex %lu", n, c->nvt,
                  TexValid(c->tex, RV_TEX_MAGIC) ? (unsigned long)c->tex->id : 0UL));
        AtiOf(c, 1, &at);
        for (i = 0, opq = 1; i < n; i++) {      /* as DrawTriMeshGouraud */
            const unsigned long *k = t[i].vertices;
            if (k[0] >= c->nvt || k[1] >= c->nvt || k[2] >= c->nvt) continue;
            opq = opq && RvAlphaIsOne(c->vt[k[0]].a, lean) && RvAlphaIsOne(c->vt[k[1]].a, lean) &&
                  RvAlphaIsOne(c->vt[k[2]].a, lean);
            kk++;
            if (AtiNeeds(&at, c->vt[k[0]].a, c->vt[k[1]].a, c->vt[k[2]].a)) m++;
        }
        if ((at.defer && m) || (at.on && m && m != kk)) {      /* P1f: triangle by triangle (as ListParted) */
            for (i = 0; i < n; i++) {
                const unsigned long *k = t[i].vertices;
                int nd;
                if (k[0] >= c->nvt || k[1] >= c->nvt || k[2] >= c->nvt) { c->st.dropped++; continue; }
                nd = AtiNeeds(&at, c->vt[k[0]].a, c->vt[k[1]].a, c->vt[k[2]].a);
                if (at.defer && nd && DeferTri(c, 1, 0, &c->vt[k[0]], &c->vt[k[1]], &c->vt[k[2]], NULL, NULL)) continue;
                if (nd != cur) { lay = Prepare(c, 1, 0, 0, &op, NULL, AtiArg(&at, nd)); cur = nd; }
                if (lay >= 0) TriAny(c, lay, lean, op, &c->vt[k[0]], &c->vt[k[1]], &c->vt[k[2]]);
            }
        } else {
            lay = Prepare(c, 1, 0, opq, &op, NULL, AtiArg(&at, m != 0));
            if (lay >= 0)
                for (i = 0; i < n; i++) {
                    const unsigned long *k = t[i].vertices;
                    if (k[0] >= c->nvt || k[1] >= c->nvt || k[2] >= c->nvt) { c->st.dropped++; continue; }
                    TriAny(c, lay, lean, op, &c->vt[k[0]], &c->vt[k[1]], &c->vt[k[2]]);
                }
        }
        LEAVE(c);
    }
}

/* a bitmap: a rectangle with the bitmap as a clamped, nearest-sampled texture (TXPITCH_EN, top row first), its top
 * left at (x, y), scaled by BitmapScale; an Alpha1 bitmap carries the vertex colour, the others their own (NV34) */
static void DrawBitmap(const TQADrawContext *dc, const TQAVGouraud *v, TQABitmap *bitmap)
{
    RvCtx *c = Ctx(dc);
    RvTex *t = (RvTex *)bitmap, *saveTex;
    unsigned long saveOp, op = 0;
    float sx, sy, x0, y0, x1, y1;
    TQAVTexture q[4];
    int i, lay, saveMt, saveX2;
    if (!c || !Ready() || !v || !TexValid(t, RV_TEX_MAGIC)) return;
    {
        ENTER(c);
        c->st.cBmp++;
        if (c->gl && !GlFrame(c)) { LEAVE(c); return; }    /* P2b: a GL frame may begin with glDrawPixels or glBitmap */
        sx = c->sf[kQATag_BitmapScale_x] > 0.0f ? c->sf[kQATag_BitmapScale_x] : 1.0f;
        sy = c->sf[kQATag_BitmapScale_y] > 0.0f ? c->sf[kQATag_BitmapScale_y] : 1.0f;
        x0 = v->x; y0 = v->y;
        x1 = x0 + (float)t->w * sx;
        y1 = y0 + (float)t->h * sy;
        memset(q, 0, sizeof(q));
        for (i = 0; i < 4; i++) {
            q[i].z = v->z; q[i].invW = 1.0f; q[i].a = v->a;
            q[i].r = v->r; q[i].g = v->g; q[i].b = v->b;
            q[i].kd_r = v->r; q[i].kd_g = v->g; q[i].kd_b = v->b;
        }
        q[0].x = x0; q[0].y = y0; q[0].uOverW = 0.0f; q[0].vOverW = 0.0f;
        q[1].x = x1; q[1].y = y0; q[1].uOverW = 1.0f; q[1].vOverW = 0.0f;
        q[2].x = x1; q[2].y = y1; q[2].uOverW = 1.0f; q[2].vOverW = 1.0f;
        q[3].x = x0; q[3].y = y1; q[3].uOverW = 0.0f; q[3].vOverW = 1.0f;
        saveTex = c->tex;
        saveOp = c->si[kQATag_TextureOp];
        saveMt = c->mtOn;
        saveX2 = c->x2;
        /* P1g (R4): R200_3D's bitmap validates with the context's own stage 1 and 1012 before its quad goes, held or
         * not, as a textured draw (func_52B10: func_9D40 with type 2 at code+0x52B54) */
        {
            RvS1 k;
            S1Of(c, &k);
            c->bmpS1 = k;
            RvS1Validate(&c->s1, &k, c->mtOn, RV_DRAW_TEX);
        }
        /* P1g (R2; r200_part4_mechanisms.md section 2): a bitmap other than Alpha1 is drawn under the context's own
         * operation, with the alpha argument R200_3D chose for the context's texture. Under a context op with Decal
         * (and no Modulate over it) as P1f drew it: not measured */
        c->bmpRule = c->ati && !c->gl && !(c->features & RV_F_NOPKA) && t->pixelType != kQAPixel_Alpha1 &&
                     (!(saveOp & RV_TOP_DECAL) || (saveOp & RV_TOP_MODULATE));
        c->bmpRuleOp = saveOp;
        c->bmpCtxA = TexValid(saveTex, RV_TEX_MAGIC) && RvTexAlphaAti((int)saveTex->pixelType, saveTex->alphaLevels != 0);
        /* R2: its texel kill and blend need under the context's TextureOp and 1012, a Decal one's too (func_52B10
         * writes neither for a bitmap other than Alpha1; KillOpMt) */
        c->bmpKillCtx = c->ati && !c->gl && !(c->features & RV_F_NOPKA) && t->pixelType != kQAPixel_Alpha1;
        c->bmpMtOn = saveMt;
        if (c->bmpRule) { c->st.bmpRule++; gInfo.bmpRule++; }
        c->tex = t;
        c->si[kQATag_TextureOp] = t->pixelType == kQAPixel_Alpha1 ? kQATextureOp_Modulate : kQATextureOp_None;
        /* P1b: a bitmap is one texture: never ATI's second unit, and without 1039's x2 (R200_3D scales its bitmaps
         * under 1039; no caller is known, so it is logged, not done) */
        c->mtOn = 0;
        c->x2 = 0;
        if (saveX2 && c->ati && ONCE(13, 0))
            LogF("ctx %lu: drawBitmap under tag 1039: drawn without ATI's x2", (unsigned long)c->id);
        /* P1f: the bitmap's type (and the GL blend) decide whether it is blended and held. P1g (R2): and the call's a,
         * which func_52B10 copies into its quad (code+0x52BB0; P1f read the template's 1 and missed the copy) and its
         * emitter compares as any triangle's (RV_F_NOPKA: as P1f). A held quad's snapshot names the context's own
         * texture, which the replay draws in the bitmap's place when there is one (DESIGN.md "P1f" 2.5; run 21's S42) */
        c->inBmp = 1;
        {
            RvAti at;
            int held0 = 0, held1 = 0, flat = c->ati && v->z <= 0.0f, need;
            AtiOf(c, 1, &at);
            need = at.state || (c->ati && !c->gl && !(c->features & RV_F_NOPKA) && !at.afog && !RvAlphaAti(v->a));
            if (at.defer && need) {
                held0 = DeferTri(c, 1, flat, &q[0], &q[1], &q[2], t, saveTex);
                held1 = DeferTri(c, 1, flat, &q[0], &q[2], &q[3], t, saveTex);
            }
            if (!held0 || !held1) {
                lay = Prepare(c, 1, flat, RvAlphaIsOne(v->a, kLean(c)), &op, NULL, AtiArg(&at, need));  /* the quad's
                                                                                       * vertices carry v's alpha */
                if (lay >= 0) {
                    int lean = (c->features & RV_F_LEAN) != 0;
                    if (!held0) TriAny(c, lay, lean, op, &q[0], &q[1], &q[2]);
                    if (!held1) TriAny(c, lay, lean, op, &q[0], &q[2], &q[3]);
                }
            }
            c->snapDirty = 1;                   /* the state about to be put back is not the bitmap's */
        }
        c->inBmp = 0;
        c->bmpRule = 0;
        c->bmpKillCtx = 0;
        c->tex = saveTex;
        c->si[kQATag_TextureOp] = saveOp;
        c->mtOn = saveMt;
        c->x2 = saveX2;
        LEAVE(c);
    }
}

/* ---- frames ------------------------------------------------------------------------------------------------------- */

/* F8 needs a QD Accel that steps aside while the CP's queue is on, or none: an older one would drive the 2D engine
 * through MMIO while a queued swap runs (DESIGN.md "F8"). Asked once a process (extensions do not come and go).
 * 'R3qc' says only that a 1.0b3 or later has loaded; 'R3qa' (its statistics) belongs to the first QD Accel that
 * loaded, so a 1.0b2 that loaded first shows there as statistics older than version 4, and F8 waits (review 6). A
 * 1.0b2 that loaded after a 1.0b3 cannot be told from here (its 'R3qa' failed: duplicate), but its patch would then be
 * CopyBits' trap instead of 1.0b3's: logged, not judged, because any later extension's patch of CopyBits reads the
 * same (DESIGN.md "F8"; the READMEs: only one QD Accel may be installed). */
typedef struct {                                /* QD Accel's QAStats (qd-accel/r3qa.c) as far as F8 reads them */
    UInt32 magic, version, mode, disabled;
    UInt32 calls, gpuCalls, gpuRects, gpuKpx, gpuUs;
    UInt32 qdToScr, qdToScrUs, qdFromScr, qdFromScrUs, qdOther, qdOtherUs;
    UInt32 why[12], whyLevel, whyBusy, whyOff;
    UInt32 timeouts, resets, gateFails, surfaceChanges;
    UInt32 verified, verifyBad;
    UInt32 logDeferred, logDropped, logFails;
    UInt32 oldTrap, myUPP, trapAfterSet;
} RvQdStats;

static Boolean gQdChecked = false, gQdGuard = false;
static char gQdWhy[240];

static void QdGuardCheck(void)
{
    long r = 0, q = 0;
    const RvQdStats *qa;
    UInt32 trap;
    if (gQdChecked) return;
    gQdChecked = true;
    if (Gestalt(RV_QD_GESTALT, &r) != noErr) {
        gQdGuard = true;
        RvFmt(gQdWhy, sizeof(gQdWhy), "no 2D extension (ATI R3xx 2D Accelerator) is installed");
        LogF("F8: %s: a frame's swap may be queued", gQdWhy);
        return;
    }
    qa = (const RvQdStats *)r;
    if (Gestalt(RV_QD_GUARD, &q) != noErr || q < 1) {
        gQdGuard = false;
        RvFmt(gQdWhy, sizeof(gQdWhy), "the 2D extension (an ATI R3xx QD Accel 1.0b2 or earlier: no Gestalt 'R3qc') does not "
              "step aside while the CP's queue is on, so a queued swap could meet its MMIO writes");
    } else if (!qa || qa->magic != RV_QD_GESTALT || qa->version < 4) {
        gQdGuard = false;
        RvFmt(gQdWhy, sizeof(gQdWhy), "two 2D extensions are installed: one steps aside (Gestalt 'R3qc' %ld), but Gestalt "
              "'R3qa' is an older one's (its statistics version %lu), which does not", q,
              qa && qa->magic == RV_QD_GESTALT ? (unsigned long)qa->version : 0UL);
    } else {
        gQdGuard = true;
        RvFmt(gQdWhy, sizeof(gQdWhy), "the 2D extension steps aside while the CP's queue is on (Gestalt 'R3qc' %ld, its "
              "statistics version %lu)", q, (unsigned long)qa->version);
    }
    LogF("F8: %s%s", gQdWhy, gQdGuard ? ": a frame's swap may be queued" : ": every frame waits for its swap");
    if (qa && qa->magic == RV_QD_GESTALT) {
        trap = (UInt32)NGetTrapAddress(0xA8EC, kToolboxTrapType);  /* _CopyBits */
        LogF("F8: CopyBits' trap is 0x%08lX; the 2D extension's patch 0x%08lX (the trap was 0x%08lX before it): %s",
             (unsigned long)trap, (unsigned long)qa->myUPP, (unsigned long)qa->oldTrap, !qa->myUPP ? "it installed no "
             "patch (its log says why)" : trap == qa->myUPP ? "its own, nothing patched it later" : "something patched "
             "CopyBits after it (a second 2D extension would copy without stepping aside: only one may be installed)");
    }
}

/* F8: may this frame's end queue its swap? Its context has F8, the frame went through the ring (F5), the application
 * set no RenderCompletion method (NV34's rule: the notice comes after a sync, so such a frame waits and the notice
 * stays true), and QD Accel steps aside or is absent. Why an F8 frame waits is counted, and logged once a context. */
static int F8Wanted(RvCtx *c)
{
    if (!(c->features & RV_F_NOWAIT) || !RvHwRingOn()) return 0;
    if (S->ring.f8Off) {                        /* its gate after a copy found the 2D engine changed (FlightTail) */
        c->st.waitedOff++;
        gInfo.waitedOff++;
        if (!c->f8Noted) {
            c->f8Noted = true;
            LogF("ctx %lu: F8: this context's frames wait for their swap: F8 went off this boot (%s)",
                 (unsigned long)c->id, S->ring.f8Why);
        }
        return 0;
    }
    if (c->notice[kQAMethod_RenderCompletion].standardNoticeMethod) {
        c->st.waitedNotice++;
        gInfo.waitedNotice++;
        if (!c->f8Noted) {
            c->f8Noted = true;
            LogF("ctx %lu: F8: this context's frames wait for their swap: the application set a RenderCompletion "
                 "method, which is called only after the GPU is done", (unsigned long)c->id);
        }
        return 0;
    }
    QdGuardCheck();
    if (!gQdGuard) {
        c->st.waitedQd++;
        gInfo.waitedQd++;
        if (!c->f8Noted) {
            c->f8Noted = true;
            LogF("ctx %lu: F8: this context's frames wait for their swap: %s", (unsigned long)c->id, gQdWhy);
        }
        return 0;
    }
    return 1;
}

/* P2b: may a GL frame's ring stay on across a [24] (a glFlush or a glFinish, after which the application may yield
 * before its swap)? Only where QD Accel steps aside while the CP's queue is on, as F8's queued swap needs; otherwise
 * the application's QuickDraw must meet an idle, paused CP (independent review, finding 1) */
static int GlRingMayStay(void)
{
    QdGuardCheck();
    return gQdGuard && !(S && S->ring.f8Off);
}

/* A frame begins: RenderStart's work up to its clear, shared with P2b's GL frames (their first [23] after a swap). The
 * batch drawn, the last frame's queued swap waited for (RingOff), the frame counted and perhaps traced, the device's
 * owner taken, the flip target chosen, the whole 3D state written, the ring on for the frame (F5) and the context's
 * buffers bound. False when the 3D state or the binding could not be written. Between ENTER and LEAVE */
static Boolean FrameOpen(RvCtx *c, UInt32 now, int initial)
{
    if (!HeadLook()) return false;              /* 2026-12-27: a second display came on over this program's memory: the
                                                 * engine has stopped, before anything of this frame is sent */
    {
        UInt32 settle0, flight = S->ring.flight;
        if (c->lastEndTB) {                     /* the application's own time between this context's frames */
            c->st.betweenTB += now - c->lastEndTB;
            c->st.betweens++;
            c->lastEndTB = 0;
        }
        if (c->lastSyncTB) {                    /* from its last QASync's return to here (DESIGN.md "F9", the counter) */
            c->st.afterSyncTB += now - c->lastSyncTB;
            c->st.afterSyncN++;
            c->lastSyncTB = 0;
        }
        DIAG(("D ctx %lu frame %lu begins (RenderStart; the process's frame %lu): starting FlushBatch (draws the last "
              "batch, then turns the ring off; a queued swap is waited for)", (unsigned long)c->id,
              (unsigned long)(c->frames + 1), (unsigned long)(gInfo.frames + 1)));
        FlushBatch();                           /* nothing may wait under the state the init is about to replace */
        RvZRepReset(&c->zr);                    /* F9: a new frame (its clear follows) */
        settle0 = RvTB();
        RingOff();                              /* a frame left open (no RenderEnd) ends here: the init goes through
                                                 * MMIO always, and nothing of it can be left in the ring (review 3).
                                                 * F8: the last frame's queued swap is waited for here */
        if (flight) {
            UInt32 w = RvTB() - settle0;
            c->st.settleTB += w;
            c->st.swapTB += w;                  /* still the swap's time: the wait has only moved */
        }
        if (c->lastStartTB) { c->st.frameTB += now - c->lastStartTB; c->st.frames++; }
        c->lastStartTB = now;
        c->frames++;
        c->inFrame = true;
        if (!gOwner) gOwner = c;                /* P1d: the device's owner, first thing in the frame as R200_3D takes it */
        /* P1g (R4): RenderStart's state reset marks every state and forgets the draw type (func_9B20,
         * code+0x9B3C..0x9B5C), stage 1 too: the frame's first validation with 1012 on programs it */
        RvS1Frame(&c->s1);
        if (LOUD && !(c->features & RV_F_GLCAP)) {      /* the frame trace: frame 3 (unless 'R3tr' set its budget 0),
                                                 * and one frame per Caps Lock press; with the full log only. P2b: not
                                                 * under the OpenGL capture, whose trace runs from the context's creation
                                                 * to its budget */
            KeyMap km;
            Boolean caps;
            int f3;
            GetKeys(km);
            caps = (((const UInt8 *)km)[7] & 0x02) != 0;
            /* DIAG28: every frame in the window, whatever 'R3tr' asked (R3xx RAVE Test asks for none, so QEMU's dry
             * run shows the window's traces too); kTraceFirst lines each where the budget is 0 */
            f3 = (c->frames == 3 && c->traceBudget != 0) || gDiag;
            if ((f3 || (caps && !c->capsWas)) && c->traces < kTracesMax) {
                c->traces++;
                c->traceLeft = !f3 ? kTraceCaps : c->traceBudget != 0 ? c->traceBudget : kTraceFirst;
                LogF("---- ctx %lu: trace of frame %lu (%s) ----", (unsigned long)c->id, (unsigned long)c->frames,
                     gDiag ? "DIAG28: a frame in the window" : f3 ? "the third frame" : "Caps Lock");
            } else if (c->traceLeft) {
                LogF("---- ctx %lu: end of the trace ----", (unsigned long)c->id);
                c->traceLeft = 0;
            }
            c->capsWas = caps;
        }
        if (initial) TRACE(c, ("T RenderStart with an initial context (cleared instead)"));
        DIAG(("D   starting FlipFrame (picks the buffer this frame draws into: reads CRTC_OFFSET, begins or keeps a "
              "page flip)"));
        FlipFrame(c);                           /* P1c (F10): the buffer this frame draws into (the GPU idle: RingOff) */
        if (c->tgt != c->back || c->tgtTiled)
            TRACE(c, ("T   (page flip: this frame draws into %s 0x%08lX, %s)", c->tgt == S->flip.front ? "the screen" :
                      "the back buffer", (unsigned long)c->tgt, c->tgtTiled ? "macro tiled" : "linear"));
        DIAG(("D   starting RvSeqInit3D (writes the whole 3D state through MMIO)"));
        if (gDiagHang && gInfo.frames == 1) DiagHangNow();    /* DIAG28: a dry run's test only */
        if (!RvSeqInit3D()) return false;       /* the whole 3D state again (DESIGN.md) */
        gInit3D = true;
        S->gpuOwner = 0;
        S->zmBw = 0;                            /* P1c: RvSeqInit3D wrote ZB_BW_CNTL 0 */
        S->polyMaybe = 0;                       /* P2c.4: and polygon offset's enable 0 */
        S->p2dMaybe = 0;                        /* P2d: and culling off, Gouraud, no dithering */
        HwForget(c);
        DIAG(("D   starting RingForFrame (makes the CP ready for the frame, or brings it up: F5)"));
        RingForFrameStart(c);                   /* F5: the rest of this frame through the CP's ring (else MMIO) */
        DIAG(("D   starting Bind (sends the context's state and textures to the GPU, %s)", RvHwRingOn() ?
              "through the ring" : "through MMIO"));
        return Bind(c);
    }
}

static void RenderStart(const TQADrawContext *dc, const TQARect *dirty, const TQADrawContext *initial)
{
    RvCtx *c = Ctx(dc);
    UInt32 now = RvTB();
    (void)dirty;
    if (!c || !ReadyTask()) return;
    {
        ENTER(c);
        if (FrameOpen(c, now, initial != NULL)) {
            if (c->noClear)                     /* tag 1020: ATI's RenderStart clears nothing (UT clears what it needs) */
                TRACE(c, ("T   (RenderStart clears nothing: tag 1020)"));
            else                                /* always sent: no buffer is "as cleared" in a frame just begun. The
                                                 * depth clear only with depth writes on: R200_3D's skips it then */
                (void)ClearBuffers(c, 1, c->si[kQATag_ZBufferMask] != RV_ZMASK_DISABLE);
        }
        LEAVE(c);
    }
}

/* A frame ends: RenderEnd's work, shared with P2b's GL swap [29]. Its swap (under dontSwap only its 3D work closed),
 * queued when F8 allows, else waited for and the ring off; the frame counted. Between ENTER and LEAVE */
static Boolean FrameEnd(RvCtx *c, const TQARect *modified, int dontSwap)
{
    Boolean ok;
    DIAG(("D ctx %lu frame %lu ends (RenderEnd): %s", (unsigned long)c->id, (unsigned long)c->frames, dontSwap ?
          "starting the close (closes its 3D work, no swap)" :
          "starting the swap (closes the 3D work, then a flip or a copy to the screen)"));
    {
        UInt32 tb0 = RvTB(), draw0 = c->st.drawTB;
        Boolean ringFrame = RvHwRingOn() != 0;
        int queue = ringFrame && F8Wanted(c), queued = 0;
        if (dontSwap) {
            FlushBatch();
            if (queue) {                        /* F8 with nothing to copy: the frame's close queued, not waited for */
                ok = RvSeqFinish3D();
                if (ok) { FlightQueue(0, 0, 0, 0, 0); queued = 1; }
            } else {
                ok = RvSeqFinish3D() && RvWaitIdle();
            }
        } else {
            ok = Swap(c, modified, queue, &queued);
        }
        DIAG(("D   the %s %s%s", dontSwap ? "close" : "swap", ok ? "returned" : "FAILED",
              queued && ok ? ", queued (F8: the ring stays on)" : "; next, the ring off"));
        if (queued && ok) {                     /* F8: committed here, and the ring stays on; the next call that needs
                                                 * the GPU idle waits for it (RingOff, WaitIdle3D, QASync) */
            RvHwKick();
            c->st.queued++;
        } else {
            RingOff();                          /* the swap waited for idle: the ring is already empty */
        }
        c->st.ends++;
        RvZRepReset(&c->zr);                    /* F9: remembered only within a frame */
        if (ringFrame) { gRingFrames++; S->ring.frames++; c->st.ringFrames++; }
        c->st.swapTB += (RvTB() - tb0) - (c->st.drawTB - draw0);   /* the frame's last batch counts as drawing */
        c->inFrame = false;
        S->frames++;
        gInfo.frames++;
        if (gDryTimeout && gInfo.frames == 2) DryHang();       /* a dry run's test only ("the engine off", above) */
        if (c->traceLeft && !(c->features & RV_F_GLCAP)) {     /* (P2b: the capture's trace goes on) */
            LogF("---- ctx %lu: end of the trace (RenderEnd) ----", (unsigned long)c->id);
            c->traceLeft = 0;
        }
    }
    DIAG(("D ctx %lu frame %lu ended (the process's frame %lu)", (unsigned long)c->id, (unsigned long)c->frames,
          (unsigned long)gInfo.frames));
    if (gDiag && gInfo.frames >= kDiagFrames) DiagShut("this process has ended 4 frames");  /* (check35b.py looks for it) */
    return ok;
}

/* after a frame's end and its LEAVE: the per-second line, the log to disk, and the application's time from here */
static void FrameLines(RvCtx *c)
{
    UInt32 tb0 = RvTB(), d;
    if (TickCount() - c->lastLineTick >= 60 && c->st.frames) {
        c->lastLineTick = TickCount();
        StatsLine(c);
    }
    if (TickCount() - gLastFlush >= 120) LogFlush(false);     /* at most every 2 s while frames run, no FlushVol */
    d = RvTB() - tb0;
    c->st.logTB += d;                           /* counted apart: the line says how much the log itself costs */
    gHk.ours += d;                              /* P2g: the engine's time too */
    c->lastEndTB = RvTB();                      /* from here to its next RenderStart: the application's own time */
    if (c->gl) HkEdge(c->lastEndTB, 0);         /* P2g: a GL frame's end, at the time the per-second lines use */
}

static TQAError RenderEnd(const TQADrawContext *dc, const TQARect *modified)
{
    RvCtx *c = Ctx(dc);
    Boolean ok;
    if (!c) return kQAParamErr;
    OwnerDrop(c);                               /* P1d: the frame ends (before its RenderCompletion notice, as ATI's) */
    if (!Ready()) {                             /* the engine off: the frame ends as when it works, nothing drawn */
        DeferDrop(c, 4);
        c->inFrame = false;
        gOffFrames++;
        if (c->notice[kQAMethod_RenderCompletion].standardNoticeMethod)
            c->notice[kQAMethod_RenderCompletion].standardNoticeMethod(dc, c->noticeRef[kQAMethod_RenderCompletion]);
        return OffAnswer(false, "QARenderEnd");
    }
    {
        ENTER(c);
        {                                       /* P1g (R4): RenderEnd validates before its list, as an untextured draw
                                                 * (code+0x65F30); QAFlush and QASync do not */
            RvS1 k;
            S1Of(c, &k);
            RvS1Validate(&c->s1, &k, c->mtOn, RV_DRAW_COL);
        }
        if (c->dfN) DeferDraw(c, RV_DEFER_END);    /* P1f: the held triangles, before the frame's end */
        ok = FrameEnd(c, modified, c->si[kQATag_DontSwap] != 0);
        LEAVE(c);
    }
    if (c->notice[kQAMethod_RenderCompletion].standardNoticeMethod)
        c->notice[kQAMethod_RenderCompletion].standardNoticeMethod(dc, c->noticeRef[kQAMethod_RenderCompletion]);
    FrameLines(c);
    WtFrame(c);                                 /* run 5: the watch (rv_gl.c) at each frame's end */
    return OffAnswer(ok, "QARenderEnd");        /* (a frame whose end turned the engine off ended: kQANoErr) */
}

static TQAError RenderAbort(const TQADrawContext *dc)
{
    RvCtx *c = Ctx(dc);
    OwnerDrop(c);                               /* P1d: the frame ends */
    if (c) DeferDrop(c, 1);                     /* P1f: its held triangles go (R200_3D's would stay for the next frame) */
    if (!c || !Ready()) return kQANoErr;
    /* the batch is the process's: another context's triangles in it are that context's frame, not this one's, and go
     * (before F9 they were dropped too, unseen; with F9 that context could then leave out a write after a draw it
     * remembered but never drew: review 5). This context's own are dropped: what was sent is closed, then waited for */
    if (gBatchCtx && gBatchCtx != c) FlushBatch();
    gBatchN = gBatchV = 0;
    c->inFrame = false;
    c->glFrame = 0;                             /* P2b: ATI's renderer aborts a GL frame at a drawable change */
    RvZRepReset(&c->zr);                        /* F9: what was dropped may have been remembered */
    {
        Boolean ok = WaitIdle3D();
        RingOff();
        return OffAnswer(ok, "QARenderAbort");
    }
}

/* the batch drawn, and with the ring on, committed: the GPU has everything (RAVE: Flush starts the work) */
static TQAError Flush(const TQADrawContext *dc)
{
    RvCtx *c = Ctx(dc);
    if (ReadyTask()) {                          /* task level only: a commit from an interrupt could land in the
                                                 * middle of a packet the task was writing (review 10) */
        if (c && c->dfN) {                      /* P1f: R200_3D's QAFlush draws the held triangles */
            ENTER(c);
            DeferDraw(c, RV_DEFER_FLUSH);
            LEAVE(c);
        }
        FlushBatch();
        RvHwKick();
    }
    return kQANoErr;
}

/* everything drawn and finished. F8: a queued swap among it gets its tail here (FlightTail: the HDP read buffer
 * invalidated, so what the application reads of the screen next is the copy; R3xx RAVE Test reads after QASync) */
static TQAError Sync(const TQADrawContext *dc)
{
    RvCtx *c = Ctx(dc);
    UInt32 t0, t1, flight;
    Boolean ok;
    /* counted (DESIGN.md "F9", the counter): run 9 inferred that UT calls QASync between frames and waits there for
     * the GPU, because this call charges no context. It still charges none (the per-second figures stay comparable);
     * its own line says how often it is called, how long it waits, and where between two frames it comes. Every call
     * is counted, the engine on or off, so R3xx RAVE Test's check of the count cannot hide why the engine went off
     * behind a count that disagrees (review 6) */
    gInfo.syncs++;
    if (c) c->st.syncs++;
    if (!Ready()) return kQANoErr;
    if (c && c->dfN && ReadyTask()) {           /* P1f: R200_3D's QASync draws the held triangles first */
        ENTER(c);
        DeferDraw(c, RV_DEFER_SYNC);
        LEAVE(c);
    }
    t0 = RvTB();
    flight = S->ring.flight;
    ok = WaitIdle3D();
    if (ok && S->ring.flight && !RvHwRingPending()) ok = FlightTail();
    t1 = RvTB();
    if (flight) gInfo.syncFlights++;
    if (c) {
        if (flight) c->st.syncFlights++;
        c->st.syncTB += t1 - t0;
        if (c->inFrame) {
            c->st.syncInFrame++;
        } else if (c->lastEndTB) {
            UInt32 a = t0 - c->lastEndTB;
            c->st.syncAfterTB += a;
            c->st.syncAfterN++;
            if (a > c->st.syncAfterMax) c->st.syncAfterMax = a;
            c->lastSyncTB = t1;
        }
    }
    return OffAnswer(ok, "QASync");             /* (a wait that turned the engine off is over: kQANoErr; run 28's) */
}

static UInt32 gBusyCalls = 0;                   /* this process's QABusy calls: whether UT polls it at all (run 3) */

static TQABoolean Busy(const TQADrawContext *dc)
{
    (void)dc;
    if (!Ready()) return 0;
    if (CurrentExecutionLevel() != kTaskLevel) return 1;   /* nothing written below task level (review 10): "busy" */
    gBusyCalls++;
    FlushBatch();
    /* the last draw is open until something closes it, and an open draw reads as busy for ever (AMD R5xx guide
     * 10.2.3): close it first, by construction (run 2 relied on rv_hw.c's net). Only while one is open: a status read
     * straight after any write sees that write in flight, so a close on every poll kept QABusy busy (run 3) */
    if (gRvDrawOpen && !RvSeqClose()) return 0;
    if (S->ring.flight) (void)FlightLost();     /* F8: a CP a sleep reset would read as busy for ever */
    if (RvHwRingOn()) return RvHwRingBusy();    /* committed; busy until the CP has done it all and the engine is idle */
    return (RR(R_RBBM_STATUS) & RBBM_GUI_ACTIVE) != 0;
}

static TQAError SwapBuffers(const TQADrawContext *dc, const TQARect *dirty)
{
    RvCtx *c = Ctx(dc);
    if (!c) return kQAError;
    if (!Ready()) return OffAnswer(false, "QASwapBuffers");
    return OffAnswer(Swap(c, dirty, 0, NULL), "QASwapBuffers");
}

static TQAError ClearDrawBuffer(const TQADrawContext *dc, const TQARect *r, const TQADrawContext *init)
{
    RvCtx *c = Ctx(dc);
    (void)r;
    (void)init;
    if (!c) return kQAError;
    if (!Ready()) return OffAnswer(false, "QAClearDrawBuffer");
    (void)ClearBuffers(c, 1, 0);                /* (its answer: the buffers it left out, for the trace) */
    return kQANoErr;
}

static TQAError ClearZBuffer(const TQADrawContext *dc, const TQARect *r, const TQADrawContext *init)
{
    RvCtx *c = Ctx(dc);
    (void)r;
    (void)init;
    if (!c) return kQAError;
    if (!Ready()) return OffAnswer(false, "QAClearZBuffer");
    (void)ClearBuffers(c, 0, 1);                /* (its answer: the buffers it left out, for the trace) */
    return kQANoErr;
}

static TQAError SetNoticeMethod(const TQADrawContext *dc, TQAMethodSelector m, TQANoticeMethod cb, void *ref)
{
    RvCtx *c = Ctx(dc);
    if (!c || (int)m < 0 || (int)m > 4) return kQAParamErr;
    c->notice[m] = cb;
    c->noticeRef[m] = ref;
    if (cb.standardNoticeMethod && m != kQAMethod_RenderCompletion && ONCE(8, m))
        LogF("ctx %lu: notice method %d set (only RenderCompletion is called by this engine)", (unsigned long)c->id, (int)m);
    if (cb.standardNoticeMethod && m == kQAMethod_RenderCompletion && ONCE(11, c->id))   /* F8: such frames wait */
        LogF("ctx %lu: notice method 0 (RenderCompletion) set: called after each frame's swap, once the GPU is done",
             (unsigned long)c->id);
    return kQANoErr;
}

static TQAError GetNoticeMethod(const TQADrawContext *dc, TQAMethodSelector m, TQANoticeMethod *cb, void **ref)
{
    RvCtx *c = Ctx(dc);
    if (!c || (int)m < 0 || (int)m > 4 || !cb || !ref) return kQAParamErr;
    *cb = c->notice[m];
    *ref = c->noticeRef[m];
    return kQANoErr;
}

static void SubmitMultiTextureParams(const TQADrawContext *dc, unsigned long n, const TQAVMultiTexture *p)
{
    (void)dc; (void)n; (void)p;
}

/* the back buffer is little-endian in VRAM (the card's swaps do nothing: 3D Test v2), which RAVE's callers would not
 * expect: CPU access to the buffers is not offered (NV34 refused AccessZBuffer too; UT works without either) */
static TQAError AccessDrawBuffer(const TQADrawContext *dc, TQAPixelBuffer *b) { (void)dc; (void)b; return kQANotSupported; }
static TQAError AccessDrawBufferEnd(const TQADrawContext *dc, const TQARect *r) { (void)dc; (void)r; return kQANotSupported; }
static TQAError AccessZBuffer(const TQADrawContext *dc, TQAZBuffer *b) { (void)dc; (void)b; return kQANotSupported; }
static TQAError AccessZBufferEnd(const TQADrawContext *dc, const TQARect *r) { (void)dc; (void)r; return kQANotSupported; }
static TQAError TextureFromContext(const TQADrawContext *dc, unsigned long f, TQATexture **t)
{
    (void)dc; (void)f;
    if (t) *t = NULL;
    return kQANotSupported;
}
static TQAError BitmapFromContext(const TQADrawContext *dc, unsigned long f, TQABitmap **b)
{
    (void)dc; (void)f;
    if (b) *b = NULL;
    return kQANotSupported;
}


/* ==== the engine's methods ========================================================================================= */

/* a prefs line "key 0x..." (or "key = ..."), its hex value into *v; false (and *v untouched) when there is none */
static int PrefHex(const char *buf, const char *key, UInt32 *v)
{
    int i, k;
    for (i = 0; buf[i]; i++) {
        for (k = 0; key[k] && buf[i + k] == key[k]; k++) {}
        if (!key[k] && (i == 0 || buf[i - 1] == '\r' || buf[i - 1] == '\n') &&
            (buf[i + k] == ' ' || buf[i + k] == '=' || buf[i + k] == '\t')) {
            const char *p = buf + i + k;
            UInt32 g = 0;
            while (*p == ' ' || *p == '=' || *p == '\t') p++;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
            for (; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'); p++)
                g = (g << 4) | (UInt32)(*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
            *v = g;
            return 1;
        }
    }
    return 0;
}

/* the prefs, read when the engine loads into a process and at every context creation. Since the release build (2026-12-22)
 * no file is needed: without one, or without a line, each setting is its default: "features" RV_F_DEFAULT (rv.h),
 * "tcl" 2, the short log ("log" 0; 1 logs everything the test runs did), the rest as below. The file is a tester's or a
 * way back: a line "features 0x..." (R3xx RAVE Test writes it) replaces the default whole, "features 0" gives the proven
 * paths without OpenGL;
 * also the lines "gl7" (gPrefGl7, P2d step 0), "glname" (gPrefGlName, P2d's renderer name: 0 keeps ATI's), "vbram"
 * (gPrefVbRam, P2e: 0 gives P2d's buffers in VRAM), "gltime" (gPrefGlTime, P2g: 1 times the GL calls), "vbtrace"
 * (gPrefVbTrace: 1 traces P2e.1's stale vertices in a dry run), "vbspill" (gPrefVbSpill, P2e.2: 0 draws a used
 * vertex from its first copy), "vbwalk" (gPrefVbWalk, P2e.2's walk: 0 every record, as built through 6b4be7a; 2 the
 * short walk checked against it in a dry run), "tclcap" (gPrefTclCap, TCL's T0: 1 capture A, 2 capture B in a dry run), "tcl"
 * (gPrefTcl, TCL's T1: 1 the [20] route answering "no TCL"; T2: 2 TCL on; 0 neither), "tclstate" (gPrefTclState, T1: 1 logs the
 * state at each GL draw), "tclwin" (gPrefTclWin, T1: with tclstate, a window of calls logged one by one from that call)
 * and "tclsamp" (gPrefTclSamp, T2: the GL draws sampled after each swap, rv_gl.c GlTsDraw); run 31: "arena" (gPrefArena:
 * "arena 32" keeps textures in the low region, "arena 96" or no line lets them use the upper region; the digits are
 * read as the other lines' are, so 0x32 and 0x96); run 33: "cpu1" (gPrefCpu1, rv_cpu1.c: 1 keeps the second CPU busy
 * while the process has a draw context, 2 with one processor too); AlBook 3D run 5's fix: "glfix" (gPrefGlFix,
 * rv_gl.c GlFixApple: 0 leaves Apple's OpenGLEngine alone); 2026-12-22: "evict" (gPrefEvict: 0 makes room for a texture
 * as every build through AlBook run 55 did, TexMakeRoomOld) and "texroom" (gPrefTexRoom: 0 leaves the extra room alone).
 * Only the first 255 bytes are read: a test's line goes right after "features". Run 31: PrefsCheck reads up to 1 KB to
 * name, once a process, every line it ignores, and PrefsSaid logs the settings read whenever they change */
static const char *const kPrefKeys[] = { "features", "gl7", "glname", "vbram", "gltime", "vbtrace", "vbspill", "vbwalk",
                                         "tclcap", "tcl", "tclstate", "tclwin", "tclsamp", "arena", "cpu1", "glfix",
                                         "evict", "texroom", "log" };
static Boolean gPrefsChecked = false;
static Boolean gPrefsFile = false;              /* the last ReadPrefs found a file (the context's line names it only then) */
static char    gPrefsAll[1024];
static char    gPrefsSaid[240];
static UInt32  gPrefArenaRaw = 0;               /* the "arena" line's value as read (0: no line) */

/* run 31, once a process: each prefs line the engine ignores, named: a key it does not read, a line that starts past
 * the 255 bytes it reads, or one those 255 bytes cut ('#' lines are comments, R3xx RAVE Test's own) */
static void PrefsCheck(const char *all, long n)
{
    long s = 0, e, k;
    int line = 0, bad = 0;
    unsigned i;
    char key[24], shown[48];
    while (s < n) {
        for (e = s; e < n && all[e] != '\r' && all[e] != '\n'; e++) {}
        line++;
        for (k = s; k < e && (all[k] == ' ' || all[k] == '\t'); k++) {}
        if (k < e && all[k] != '#') {
            long m = 0, w;
            for (w = k; w < e && all[w] != ' ' && all[w] != '\t' && all[w] != '=' && m < (long)sizeof(key) - 1; w++)
                key[m++] = all[w];
            key[m] = 0;
            for (m = 0; m < (long)sizeof(shown) - 1 && k + m < e; m++) shown[m] = all[k + m];
            shown[m] = 0;
            for (i = 0; i < sizeof(kPrefKeys) / sizeof(kPrefKeys[0]); i++) {
                const char *p = kPrefKeys[i];
                long j;
                for (j = 0; p[j] && key[j] == p[j]; j++) {}
                if (!p[j] && !key[j]) break;
            }
            if (s >= 255) {
                LogF("prefs: line %d \"%s\" starts at byte %ld, past the 255 bytes the engine reads: IGNORED (a test's line "
                     "goes right after the features line)", line, shown, s);
                bad++;
            } else if (e > 255) {
                LogF("prefs: line %d \"%s\" is cut by the 255 bytes the engine reads (it ends at byte %ld): IGNORED if its "
                     "value is cut", line, shown, e);
                bad++;
            } else if (i == sizeof(kPrefKeys) / sizeof(kPrefKeys[0])) {
                LogF("prefs: line %d \"%s\": \"%s\" is not a key this engine reads: IGNORED", line, shown, key);
                bad++;
            }
        }
        s = e + 1;
    }
    if (gPrefArenaRaw && gPrefArenaRaw != 0x32 && gPrefArenaRaw != 0x96) {
        LogF("prefs: \"arena %lX\" is neither 32 nor 96: arena 96", (unsigned long)gPrefArenaRaw);
        bad++;
    }
    LogF("prefs: %ld bytes, %d line(s), %d ignored", n, line, bad);
}

/* run 31: the settings read, logged when they differ from the last logged (once a process at the least) */
static void PrefsSaid(UInt32 f)
{
    char o[240];
    int i;
    RvFmt(o, (int)sizeof(o), "features 0x%lX, arena %s, tcl %lu, cpu1 %lu, gltime %lu, vbwalk %lu, vbspill %lu, vbram %lu, "
          "glname %lu, gl7 0x%lX, tclcap %lu, tclstate %lu, tclwin 0x%lX, tclsamp %lu, vbtrace %lu, glfix %lu, evict %lu, "
          "texroom %lu, log %lu", (unsigned long)f,
          gPrefArena ? "96" : "32", (unsigned long)gPrefTcl, (unsigned long)gPrefCpu1, (unsigned long)gPrefGlTime,
          (unsigned long)gPrefVbWalk,
          (unsigned long)gPrefVbSpill, (unsigned long)gPrefVbRam, (unsigned long)gPrefGlName, (unsigned long)gPrefGl7,
          (unsigned long)gPrefTclCap, (unsigned long)gPrefTclState, (unsigned long)gPrefTclWin,
          (unsigned long)gPrefTclSamp, (unsigned long)gPrefVbTrace, (unsigned long)gPrefGlFix, (unsigned long)gPrefEvict,
          (unsigned long)gPrefTexRoom, (unsigned long)gPrefLog);
    for (i = 0; o[i] && o[i] == gPrefsSaid[i]; i++) {}
    if (!o[i] && !gPrefsSaid[i]) return;
    for (i = 0; o[i]; i++) gPrefsSaid[i] = o[i];
    gPrefsSaid[i] = 0;
    LogF("prefs read: %s", o);
}

static UInt32 ReadPrefs(void)
{
    short v, ref;
    long dir, n = 255, all = (long)sizeof(gPrefsAll) - 1;
    FSSpec sp;
    Str255 name;
    char buf[256];
    UInt32 f = RV_F_DEFAULT;                    /* the release's settings: no file is needed (rv.h) */
    int i;
    gPrefLog = RV_LOG_DEFAULT;
    gPrefArena = 1;
    gPrefArenaRaw = 0;
    gPrefGl7 = 0xFFFFFFFFUL;
    gPrefGlName = 1;
    gPrefVbRam = 1;
    gPrefGlTime = 0;
    gPrefVbTrace = 0;
    gPrefVbSpill = 1;
    gPrefVbWalk = 1;
    gPrefTclCap = 0;
    gPrefTcl = 2;
    gPrefTclState = 0;
    gPrefTclWin = 0;
    gPrefTclSamp = 0;
    gPrefCpu1 = 0;
    gPrefGlFix = 1;
    gPrefEvict = 1;
    gPrefTexRoom = 1;
    gPrefsFile = false;
    if (FindFolder(kOnSystemDisk, kPreferencesFolderType, kDontCreateFolder, &v, &dir) != noErr) {
        f = FwGate(f);                          /* F5 as the AGP link allows it */
        PrefsSaid(f);
        return f;
    }
    C2P(RV_PREFS, name);
    if (FSMakeFSSpec(v, dir, name, &sp) != noErr || FSpOpenDF(&sp, fsRdPerm, &ref) != noErr) {
        if (!gPrefsChecked) { gPrefsChecked = true; LogF("prefs: no Preferences:%s: every setting its default", RV_PREFS); }
        f = FwGate(f);                          /* F5 as the AGP link allows it (the iBook from run 26: no file) */
        PrefsSaid(f);
        return f;
    }
    gPrefsFile = true;
    /* run 31: up to 1 KB, for PrefsCheck; the settings come from the first 255 bytes alone, as always */
    if (FSRead(ref, &all, gPrefsAll) != noErr && all <= 0) all = 0;
    (void)FSClose(ref);
    gPrefsAll[all] = 0;
    n = all < 255 ? all : 255;
    for (i = 0; i < n; i++) buf[i] = gPrefsAll[i];
    buf[n] = 0;
    for (i = 0; buf[i]; i++)
        if (buf[i] == 'f' && buf[i + 1] == 'e' && buf[i + 2] == 'a' && buf[i + 3] == 't' && buf[i + 4] == 'u' &&
            buf[i + 5] == 'r' && buf[i + 6] == 'e' && buf[i + 7] == 's') {
            char *p = buf + i + 8, *d;
            UInt32 g = 0;
            while (*p == ' ' || *p == '=' || *p == '\t') p++;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
            for (d = p; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'); p++)
                g = (g << 4) | (UInt32)(*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
            if (p != d) f = g;                  /* (a line without a number leaves the default) */
            break;
        }
    (void)PrefHex(buf, "gl7", &gPrefGl7);
    (void)PrefHex(buf, "glname", &gPrefGlName);
    (void)PrefHex(buf, "vbram", &gPrefVbRam);
    (void)PrefHex(buf, "gltime", &gPrefGlTime);
    (void)PrefHex(buf, "vbtrace", &gPrefVbTrace);
    (void)PrefHex(buf, "vbspill", &gPrefVbSpill);
    (void)PrefHex(buf, "vbwalk", &gPrefVbWalk);
    (void)PrefHex(buf, "tclcap", &gPrefTclCap);
    (void)PrefHex(buf, "tcl", &gPrefTcl);       /* (PrefHex wants a space, '=' or a tab after the name: "tclcap" and
                                                 * "tclstate" are not "tcl") */
    (void)PrefHex(buf, "tclstate", &gPrefTclState);
    (void)PrefHex(buf, "tclwin", &gPrefTclWin);
    (void)PrefHex(buf, "tclsamp", &gPrefTclSamp);
    (void)PrefHex(buf, "cpu1", &gPrefCpu1);     /* run 33 */
    (void)PrefHex(buf, "glfix", &gPrefGlFix);   /* AlBook 3D run 5's fix */
    (void)PrefHex(buf, "evict", &gPrefEvict);   /* 2026-12-22 */
    (void)PrefHex(buf, "texroom", &gPrefTexRoom);
    (void)PrefHex(buf, "log", &gPrefLog);       /* the release build */
    if (PrefHex(buf, "arena", &gPrefArenaRaw) && gPrefArenaRaw == 0x32) gPrefArena = 0;    /* run 31 */
    f &= RV_F_ALL | RV_F_FLAT2D | RV_F_TWOPASS | RV_F_P1D_OFF | RV_F_GL | RV_F_GLCAP | RV_F_NOTEXW | RV_F_P1F_OFF |
         RV_F_P1G_OFF | RV_F_P2D_OFF | RV_F_VBW1;
    if (!gPrefsChecked) {
        gPrefsChecked = true;
        PrefsCheck(gPrefsAll, all);
    }
    f = FwGate(f);                              /* F5 as the AGP link allows it, whatever the file says */
    PrefsSaid(f);
    return f;
}

/* a device this engine draws on: a GDevice whose screen is in this card's VRAM, at 16 or 32 bpp (dry run: any) */
static Boolean DeviceOK(const TQADevice *d, PixMapPtr *out)
{
    PixMapPtr pm;
    UInt32 base;
    if (!RvEngineOn() || !d || d->deviceType != kQADeviceGDevice || !d->device.gDevice) return false;
    pm = *(**d->device.gDevice).gdPMap;
    base = (UInt32)pm->baseAddr;
    if (pm->pixelSize != 16 && pm->pixelSize != 32) return false;
    if (!S->dryRun && (base < S->vram || base >= S->vram + S->vramSize)) return false;
    if (out) *out = pm;
    return true;
}

static UInt32 gCheckLogged = 0;

static TQAError EngineCheckDevice(const TQADevice *d)
{
    Boolean task = CurrentExecutionLevel() == kTaskLevel, ours;
    if (task) HeadBack();                       /* 3D stopped for a second display: may it go on? */
    ours = DeviceOK(d, NULL);
    if (ours && (!task || HeadCan())) return kQANoErr;
    if (gCheckLogged < 8) {
        gCheckLogged++;
        if (ours) LogF("CheckDevice: refused (a second display's picture is where the engine's memory is in use, or leaves "
                       "too little of it)");
        else if (!RvEngineOn()) LogF("CheckDevice: refused (the engine is %s)", S && S->state == RV_ST_OFF ? "OFF" : "without a GPU");
        else if (!d || d->deviceType != kQADeviceGDevice) LogF("CheckDevice: device type %d refused (GDevices only)", d ? (int)d->deviceType : -1);
        else if (!d->device.gDevice) LogF("CheckDevice: a NULL GDevice refused (no full-screen OpenGL renderer here)");
        else LogF("CheckDevice: GDevice at %d bpp, base 0x%08lX refused (16/32 bpp on this card only)",
                  (int)(*(**d->device.gDevice).gdPMap)->pixelSize, (unsigned long)(*(**d->device.gDevice).gdPMap)->baseAddr);
    }
    return kQAError;
}

/* P1d: the gestalt calls this process made, by selector (run 14: a cap of 64 lines in all hid how often Nanosaur asked
 * gestalt 1000). Each selector's first two answers are logged; the counts at each context's deletion and at the
 * process's end. 'R3in' (R3xx RAVE Test's) is neither counted nor logged */
#define kGestSels 40
static UInt32 gGestSel[kGestSels], gGestN[kGestSels], gGestOk[kGestSels];
static UInt32 gGestSels = 0, gGestOther = 0, gGestCalls = 0, gGestLineAt = 0;

/* counts a call; returns how many calls of this selector there have been (0: the table is full, counted apart) */
static UInt32 GestaltCount(unsigned long s, TQAError err)
{
    UInt32 i;
    gGestCalls++;
    for (i = 0; i < gGestSels; i++)
        if (gGestSel[i] == (UInt32)s) break;
    if (i == gGestSels) {
        if (gGestSels == kGestSels) { gGestOther++; return 0; }
        gGestSel[i] = (UInt32)s;
        gGestN[i] = gGestOk[i] = 0;
        gGestSels++;
    }
    gGestN[i]++;
    if (err == kQANoErr) gGestOk[i]++;
    return gGestN[i];
}

static void GestaltLine(const char *when)
{
    char b[640];
    int n = 0;
    UInt32 i;
    if (gGestCalls == gGestLineAt) return;      /* nothing asked since the last line */
    gGestLineAt = gGestCalls;
    b[0] = 0;
    for (i = 0; i < gGestSels && n < (int)sizeof(b) - 48; i++)
        n += RvFmt(b + n, (int)sizeof(b) - n, gGestOk[i] == gGestN[i] ? "%s%lu x%lu" : "%s%lu x%lu (%lu answered)",
                   i ? ", " : "", (unsigned long)gGestSel[i], (unsigned long)gGestN[i], (unsigned long)gGestOk[i]);
    LogF("gestalt calls this process (%s): %lu; by selector: %s%s%s", when, (unsigned long)gGestCalls, b,
         i < gGestSels ? ", ..." : "", gGestOther ? "; and selectors beyond the table" : "");
}

/* P1d: a device engine gestalt 1000 may answer for (r200_gestalt1000_owner.md item 2): NULL, the current device (this
 * card); a GDevice whose screen is in this card's VRAM, at any depth (ATI compares its gdRefNum only; dry run: any
 * GDevice, as DeviceOK); a memory device whose pixels are inside this card's VRAM (ATI accepts it; not in a dry run) */
static Boolean DeviceOurs(const TQADevice *d)
{
    UInt32 base;
    PixMapHandle pmh;
    if (!RvEngineOn()) return false;
    if (!d) return true;
    if (d->deviceType == kQADeviceGDevice) {
        if (!d->device.gDevice || !*d->device.gDevice) return false;
        pmh = (**d->device.gDevice).gdPMap;
        if (!pmh || !*pmh) return false;
        base = (UInt32)(*pmh)->baseAddr;
        return S->dryRun || RvDevInVram(base, S->vram, S->vramSize, 0);
    }
    if (d->deviceType == kQADeviceMemory) {
        base = (UInt32)d->device.memoryDevice.baseAddr;
        return !S->dryRun && RvDevInVram(base, S->vram, S->vramSize, 1);
    }
    return false;
}

/* P1d: ATI's engine gestalt 1000 (r200_gestalt1000_owner.md, "What our engine must do"): *response holds a TQADevice*;
 * the answer is the public TQADrawContext* of the context whose frame is open on that device (the owner), kQANoErr.
 * 1 (kQAError) for a NULL response, a device that is not this card, or no frame open, with *response untouched.
 * Nothing else happens: no lock, flush or wait. Nanosaur asks it once per scene, inside a pass it opens itself, and
 * takes ATI's path (its own fog, filtering and textures) only when it gets its context back */
static TQAError Gestalt1000(void *resp)
{
    static const char *const kWhy[4] = { "", "a NULL response", "the device is not this card's",
                                         "no frame is open (no context owns the device)" };
    int why = RvG1000(resp != NULL, resp && DeviceOurs(*(const TQADevice **)resp), gOwner != NULL);
    UInt32 k;
    if (!why) *(TQADrawContext **)resp = gOwner->dc;
    k = GestaltCount(1000, why ? kQAError : kQANoErr);
    if ((k && k <= 2) || ONCE(16, why ? 0xFFFF00UL | (UInt32)why : gOwner->id)) {   /* and each answer's first two */
        if (why) LogF("gestalt 1000 -> 1: %s", kWhy[why]);
        else LogF("gestalt 1000 -> ctx %lu (it owns the device: its frame is open)", (unsigned long)gOwner->id);
    }
    return why ? kQAError : kQANoErr;
}

static TQAError EngineGestalt(TQAGestaltSelector sel, void *resp)
{
    long *r = (long *)resp;
    unsigned long s = (unsigned long)sel;
    TQAError err = kQANoErr;
    UInt32 calls;
    if (s == 1000 && !(gInfo.features & RV_F_NOOWNER)) return Gestalt1000(resp);  /* (a NULL response is its error 1) */
    if (!resp) return kQAParamErr;
    if ((gInfo.features & RV_F_GL) && GlGestalt(s, r)) return kQANoErr;     /* phase 2: ATI's OpenGL answers (rv_gl.c) */
    switch (s) {
    /* TextureHQ is "tri-linear mip or better" (RAVE.h): offered only while F4 (mipmaps) is verified and on. NV34
     * offered it; UT may choose its filtering from it (review 7) */
    case kQAGestalt_OptionalFeatures:           /* P1d: fog, alpha and depth, as R200_3D claims it (r200_fog.md 6) */
        *r = kQAOptional_DeepZ | kQAOptional_Texture | kQAOptional_TextureColor | kQAOptional_Blend |
             kQAOptional_BlendAlpha | kQAOptional_OpenGL | kQAOptional_CL8 | kQAOptional_NoDither | kQAOptional_AlphaTest |
             kQAOptional_ChannelMask | kQAOptional_ZBufferMask | kQAOptional_ClearDrawBuffer | kQAOptional_ClearZBuffer |
             ((gInfo.features & RV_F_MIPMAP) ? kQAOptional_TextureHQ : 0) |
             ((gInfo.features & RV_F_NOFOG) ? 0 : kQAOptional_FogAlpha | kQAOptional_FogDepth) |
             ((gInfo.features & RV_F_GL) ? kQAOptional_BoundToDevice : 0);  /* phase 2: ATI's OpenGL renderer may pick
                                                                             * it (R200_3D always sets it) */
        break;
    case kQAGestalt_FastFeatures:
        *r = kQAFast_Line | kQAFast_Gouraud | kQAFast_Texture | kQAFast_Blend |
             ((gInfo.features & RV_F_MIPMAP) ? kQAFast_TextureHQ : 0) |
             ((gInfo.features & RV_F_NOFOG) ? 0 : kQAFast_FogAlpha | kQAFast_FogDepth);
        break;
    case kQAGestalt_VendorID:                   /* ATI's identity for every process (DESIGN.md "Phase 1") */
        *r = RV_VENDOR_ATI;
        break;
    case kQAGestalt_EngineID:
        *r = RV_ENGINE_ATI;
        break;
    case kQAGestalt_Revision:
        *r = RV_REVISION;
        break;
    case kQAGestalt_ASCIINameLength:            /* the card's own name since P1b (rv.h RvEngineNameFor) */
        *r = RvStrLen(RvEngineNameFor(S ? S->device : 0));
        break;
    case kQAGestalt_ASCIIName:
        memcpy(resp, RvEngineNameFor(S ? S->device : 0), (__SIZE_TYPE__)(RvStrLen(RvEngineNameFor(S ? S->device : 0)) + 1));
        break;
    case kQAGestalt_TextureMemory:
    case kQAGestalt_FastTextureMemory:
        /* the engine off: answered as when it works ("the engine off", above), the arena as it stands (the CPU's page
         * map; nothing of the GPU's is read), since the textures a program still makes then go to RAM: 0 would tell it
         * its VRAM is full, a path to its error handling (the second check of the review, 2026-12-14) */
        *r = S ? (long)RvAllocFreeBelow(&S->alloc, ArenaCap()) : 0;    /* run 31: within this process's cap */
        break;
    case kQAGestalt_DrawContextPixelTypesAllowed:
    case kQAGestalt_DrawContextPixelTypesPreferred:
        *r = (1L << kQAPixel_ARGB32) | (1L << kQAPixel_RGB16);
        break;
    case kQAGestalt_TexturePixelTypesAllowed:
    case kQAGestalt_BitmapPixelTypesAllowed:
        *r = (1L << kQAPixel_RGB16) | (1L << kQAPixel_ARGB16) | (1L << kQAPixel_RGB32) | (1L << kQAPixel_ARGB32) |
             (1L << kQAPixel_CL4) | (1L << kQAPixel_CL8) | (1L << kQAPixel_ARGB16_4444) | (1L << kQAPixel_I8) |
             (1L << kQAPixel_AI16_88) | (1L << kQAPixel_RGB8_332) | (1L << kQAPixel_ACL16_88) |
             (s == kQAGestalt_BitmapPixelTypesAllowed ? 1L << kQAPixel_Alpha1 : 0);
        break;
    case kQAGestalt_TexturePixelTypesPreferred:
    case kQAGestalt_BitmapPixelTypesPreferred:
        *r = (1L << kQAPixel_RGB16) | (1L << kQAPixel_ARGB16) | (1L << kQAPixel_RGB32) | (1L << kQAPixel_ARGB32);
        break;
    case kQAGestalt_OptionalFeatures2:
        *r = kQAOptional2_Busy | kQAOptional2_SwapBuffers;
        break;
    case kQAGestalt_MultiTextureMax:
        *r = 1;
        break;
    case RV_GESTALT_INFO:
        gInfo.shared = S;
        gInfo.dwords = gRvDwords;
        gInfo.polls = gRvPolls;
        gInfo.stalls = gRvStalls;
        gInfo.ringFrames = gRingFrames;
        gInfo.ringDwords = gRvRingDw;
        gInfo.ringCommits = gRvCommits;
        *(RvInfo **)resp = &gInfo;
        break;
    default:
        /* ATI's other private selectors (R200_3D answers 1001-1005; 1002 is a function table) are not done. The answer
         * is a defined 0 with the error, never what was in the caller's buffer: an ATI-aware caller that ignores the
         * error must not call through garbage (NV34's crash, ATI-ENGINE.md). 1000 comes here only under the prefs'
         * RV_F_NOOWNER (P1d's control: the engine as before) */
        if (s >= 1000 && s <= 1010) *r = 0;
        err = kQAGestaltUnknown;
    }
    if (s == RV_GESTALT_INFO) return err;       /* R3xx RAVE Test's, neither counted nor logged */
    calls = GestaltCount(s, err);
    if (calls && calls <= 2) {                  /* what the application asks (NV34: it showed what UT checks) */
        if (err) LogF("gestalt %lu -> unknown", s);
        else if (s == kQAGestalt_ASCIIName) LogF("gestalt %lu -> \"%s\"", s, RvEngineNameFor(S ? S->device : 0));
        else LogF("gestalt %lu -> 0x%lX", s, (unsigned long)*r);
    }
    return err;
}

/* HOSTTEST-BEGIN ctxlayout */
/* P1c: RvFlipFits's answers, for the creation line */
static const char *const kFlipFitWhy[RV_FLIPFIT_COUNT] = {
    "it may flip: the screen's rectangle, depth and pitch",
    "it is not the screen's rectangle",
    "its depth is not the screen's (16 or 32 bpp)",
    "it is single-buffered",
    "it has a clip region (a flip shows the whole buffer)",
    "the screen's pitch cannot be its back buffer's" };

/* P1c (DESIGN.md "P1c"): the layout of a context's buffers for its paths. F10: a context that may flip (RvFlipFits:
 * the screen's rectangle, depth and pitch) gets the screen's pitch and its rows on 8 (a macro tile), so CRTC1 can show
 * its back buffer and the GPU can draw it tiled as the screen is. F11: a micro-tiled Z buffer, its rows on 16 (whole
 * micro tiles and Z mask blocks), and the Z mask it takes (none if more than the RAM: its depth clears are drawn).
 * Without them the layout is as before P1c. Sets the pitch, flipCap, zTiled and the Z mask's size; the rows into
 * *rows and *zrows; returns F10's verdict for the log (NULL without F10) */
static const char *CtxLayout(RvCtx *c, UInt32 *rows, UInt32 *zrows)
{
    const char *why = NULL;
    c->backPitchPx = RvAlign((UInt32)c->w, 64);
    c->flipCap = c->zTiled = 0;
    c->zmDwords = c->zmPitch = 0;
    *rows = *zrows = (UInt32)c->h;
    if (c->features & RV_F_FLIP) {
        PixMapPtr pm = *(**c->gd).gdPMap;
        /* (the screen's rectangle in the display's own coordinates, as the context's is: Swap; not gdRect) */
        int fit = EnsureSurface(pm) ? RvFlipFits((int)c->rect.left, (int)c->rect.top, (int)c->rect.right,
                                                 (int)c->rect.bottom, 0, 0, gSurf.width, gSurf.height, c->bpp,
                                                 gSurf.bpp, c->dbl, c->clip != NULL, gSurf.rowBytes, gSurf.tiled) : -1;
        if (fit == RV_FLIPFIT_OK) {
            c->flipCap = 1;
            c->backPitchPx = gSurf.rowBytes / (UInt32)(c->bpp / 8);
            *rows = RvAlign(*rows, 8);
        }
        why = fit < 0 ? (gSurf.why ? gSurf.why : "the engine cannot draw the screen") :
              fit < RV_FLIPFIT_COUNT ? kFlipFitWhy[fit] : "?";
    }
    if (c->hasZ && (c->features & RV_F_HYPERZ)) {
        c->zTiled = 1;
        *zrows = RvAlign(*zrows, RV_ZMASK_BLOCK);
        c->zmPitch = RvZMaskPitch(c->backPitchPx);
        c->zmDwords = RvZMaskDwords(c->backPitchPx, (UInt32)c->h);
        if (c->zmDwords > RV_ZMASK_RAM_DWORDS) c->zmDwords = 0;
    }
    return why;
}
/* HOSTTEST-END ctxlayout */

/* the back buffer (and Z buffer) for that layout into *back and *z; both or neither (false: VRAM is short) */
static Boolean CtxAlloc(RvCtx *c, UInt32 rows, UInt32 zrows, UInt32 *back, UInt32 *z)
{
    *z = 0;
    *back = RvAllocGet(&S->alloc, c->backPitchPx * (UInt32)(c->bpp / 8) * rows, 4096, gPSN.highLongOfPSN,
                       gPSN.lowLongOfPSN, RV_AK_BACK, c->id);
    if (*back && c->hasZ) {
        *z = RvAllocGet(&S->alloc, c->backPitchPx * 4 * zrows, 4096, gPSN.highLongOfPSN, gPSN.lowLongOfPSN, RV_AK_Z,
                        c->id);
        if (!*z) { (void)RvAllocFree(&S->alloc, *back); *back = 0; }
    }
    return *back != 0;
}

static void CtxLogP1c(const RvCtx *c, const char *flipWhy)
{
    char zm[160];
    if (!(c->features & (RV_F_FLIP | RV_F_HYPERZ))) return;
    if (!c->zTiled) RvFmt(zm, (int)sizeof(zm), "%s", c->hasZ ? "not among its paths" : "it has no Z buffer");
    else if (c->zmDwords) RvFmt(zm, (int)sizeof(zm), "Z buffer micro-tiled; its Z mask %lu of %lu dwords, pitch %lu px",
                                (unsigned long)c->zmDwords, (unsigned long)RV_ZMASK_RAM_DWORDS, (unsigned long)c->zmPitch);
    else RvFmt(zm, (int)sizeof(zm), "Z buffer micro-tiled; its Z mask would need %lu dwords, more than the %lu there are: "
               "its depth clears are drawn", (unsigned long)RvZMaskDwords(c->backPitchPx, (UInt32)c->h),
               (unsigned long)RV_ZMASK_RAM_DWORDS);
    LogF("ctx %lu: P1c: page flip (F10): %s%s; HyperZ (F11): %s; back VRAM 0x%08lX pitch %lu px, Z 0x%08lX",
         (unsigned long)c->id, flipWhy ? flipWhy : "not among its paths",
         c->flipCap ? " (back buffer at the screen's pitch, rows on 8)" : "", zm, (unsigned long)c->back,
         (unsigned long)c->backPitchPx, (unsigned long)c->z);
}

/* R3xx RAVE Test sets a context's paths after QADrawContextNew made it with the prefs' ('R3ft'), and F10 and F11 decide
 * its buffers' layout: a context that has not drawn gets buffers laid out for its new paths. Its buffers hold nothing
 * yet, so the old are freed first (never VRAM for both at once: F10's full-screen context takes 7.3 MB of the 32 MB
 * arena at 1680 x 1050 x 32, and most of the dry run's 8 MB at 1280 x 768); if the new layout does not
 * fit, the old layout is allocated again, with the two bits as they were (its space was just freed). One that has
 * drawn keeps its buffers and the two bits as made */
static void CtxRelayout(RvCtx *c, UInt32 was)
{
    UInt32 rows, zrows, back, z;
    const char *why;
    if (c->everBound || c->frames) {
        c->features = (c->features & ~(RV_F_FLIP | RV_F_HYPERZ)) | (was & (RV_F_FLIP | RV_F_HYPERZ));
        LogF("ctx %lu: F10 and F11 stay as the context was made (0x%lX): it has drawn, and they decide its buffers' "
             "layout", (unsigned long)c->id, (unsigned long)(was & (RV_F_FLIP | RV_F_HYPERZ)));
        return;
    }
    if (c->back) (void)RvAllocFree(&S->alloc, c->back);
    if (c->z) (void)RvAllocFree(&S->alloc, c->z);
    c->back = c->z = 0;
    why = CtxLayout(c, &rows, &zrows);
    if (!CtxAlloc(c, rows, zrows, &back, &z)) {
        LogF("ctx %lu: no VRAM for the layout of F10 and F11 0x%lX (arena free %lu KB): F10 and F11 as made (0x%lX)",
             (unsigned long)c->id, (unsigned long)(c->features & (RV_F_FLIP | RV_F_HYPERZ)),
             (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10), (unsigned long)(was & (RV_F_FLIP | RV_F_HYPERZ)));
        c->features = (c->features & ~(RV_F_FLIP | RV_F_HYPERZ)) | (was & (RV_F_FLIP | RV_F_HYPERZ));
        why = CtxLayout(c, &rows, &zrows);
        if (!CtxAlloc(c, rows, zrows, &back, &z)) {
            back = z = 0;                       /* Bind refuses a context with no buffer: nothing is drawn */
            LogF("ctx %lu: NO VRAM for its buffers as made either: it draws nothing", (unsigned long)c->id);
        }
    }
    c->back = back;
    c->z = z;
    c->tgt = back;
    c->tgtTiled = 0;
    c->backPO = RvPitchOffset(back, c->backPitchPx * (UInt32)(c->bpp / 8));
    CtxLogP1c(c, why);
}

/* HOSTTEST-BEGIN ctxfree */
static void CtxFree(RvCtx *c)
{
    if (VramFrees()) {
        if (c->back) (void)RvAllocFree(&S->alloc, c->back);
        if (c->z) (void)RvAllocFree(&S->alloc, c->z);
        if (S->gpuOwner == c->id) S->gpuOwner = 0;
    }
    c->back = c->z = 0;
}
/* HOSTTEST-END ctxfree */

/* ---- run 31: the arena's upper region proven -------------------------------------------------------------------- */
/* The probe's exception handler (MachineExceptions.h's InstallExceptionHandler, per process; the NV34 MiniGL's crash
 * capture is its prior art in an application's process): an access the MMU refuses (an address it does not map, or
 * maps against the access) is counted and stepped over, so a probe of an unmapped aperture reads as a fault, not a
 * crash. Any other exception goes to the handler that was there (none: the system's) */
static ExceptionHandlerTPP gProbePrev = NULL;
static volatile UInt32 gProbeFaults = 0, gProbeKind = 0, gProbeDar = 0;

static OSStatus ProbeFault(ExceptionInformation *e)
{
    if (e && e->machineState && (e->theKind == kAccessException || e->theKind == kUnmappedMemoryException ||
                                 e->theKind == kExcludedMemoryException)) {
        gProbeFaults++;
        gProbeKind = e->theKind;
        gProbeDar = e->machineState->DAR.lo;
        e->machineState->PC.lo += 4;            /* past the load or store */
        return noErr;
    }
    return gProbePrev ? gProbePrev(e) : (OSStatus)-1;
}

static void ProbeOn(void)
{
    gProbeFaults = gProbeKind = gProbeDar = 0;
    gProbePrev = InstallExceptionHandler((ExceptionHandlerTPP)ProbeFault);
}

static void ProbeOff(void)
{
    (void)InstallExceptionHandler(gProbePrev);
    gProbePrev = NULL;
}

/* Run 31: the upper region proven before any texture goes there, at the first context after startup of a process
 * with "arena 96"; the answer is the boot's (S->upperState), logged decoded, and the log written before each step so
 * that a crash in one names it. The exception handler is in for both steps:
 *  1. aliasing, when the region reaches into aperture 1: a page of the low region is taken; its first dwords are
 *     written through aperture 0 (BAR + p, VRAM p) and through aperture 1 at the same offset (BAR + aperture size + p)
 *     with other values. With HDP_APER_CNTL the second is VRAM aperture size + p, inside the upper region, which
 *     nothing uses yet; without it, aperture 1 would show VRAM p again, the page just taken: no write can land in VRAM
 *     anyone uses. Each aperture must read back its own values;
 *  2. the whole region: every 64 KB and its last dword written with its own offset, then all read back (a hole, an
 *     alias within the region, a mapping that refuses a write, or a fault fails it).
 * A failure leaves the arena at its low region until restart (upperWhy). A dry run has no aperture 1: step 1 is left
 * out, and step 2 runs over the simulated RAM. */
static void UpperProbe(void)
{
    UInt32 lo, top, aper = 0, hp = 0, p = 0, k, steps, bad = 0, badOff = 0, badGot = 0, i;
    UInt32 w0[4], w1[4], r0[4], r1[4];
    Boolean alias;
    char st1[160];
    RvHead h;
    RvSpan b;
    if (!RvEngineOn() || !gPrefArena || S->upperState != 0 || !S->upperTop) return;
    lo = S->alloc.arenaOff + S->alloc.lowPages * RV_PAGE;
    top = S->upperTop;
    HeadRead(&h);                               /* 2026-12-27: never over a second display's picture (the 9600's is here);
                                                 * a context made when it is off probes the region then */
    b = RvHeadBusy(&h, HeadMost());
    if (b.lo < top && b.hi > lo) return;
    if (!S->dryRun) {
        aper = RR(R_CONFIG_APER_SIZE);
        hp = RR(R_HOST_PATH_CNTL);
    }
    alias = !S->dryRun && top > aper;
    st1[0] = 0;
    if (alias && !(hp & HDP_APER_CNTL)) {
        RvFmt(S->upperWhy, sizeof(S->upperWhy), "FAILED before any access: HOST_PATH_CNTL 0x%08lX has HDP_APER_CNTL clear "
              "now, so aperture 1 shows aperture 0's VRAM", (unsigned long)hp);
        goto fail;
    }
    if (alias) {
        p = RvAllocGet(&S->alloc, 4096, 4096, gPSN.highLongOfPSN, gPSN.lowLongOfPSN, RV_AK_TEX, 0);
        if (!p) {
            LogF("the arena's upper region: not probed yet (no free page in the low region for step 1; arena free %lu "
                 "KB): the next context probes it", (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10));
            return;
        }
        if (aper + p + 4096 > top) {
            (void)RvAllocFree(&S->alloc, p);
            RvFmt(S->upperWhy, sizeof(S->upperWhy), "FAILED before any access: aperture 1's copy of the page at 0x%08lX "
                  "(VRAM 0x%08lX) would lie past the region's end 0x%08lX", (unsigned long)p, (unsigned long)(aper + p),
                  (unsigned long)top);
            goto fail;
        }
        LogF("the arena's upper region: probe step 1 (aliasing): writing VRAM 0x%08lX through aperture 0 and BAR+0x%08lX "
             "through aperture 1 (HOST_PATH_CNTL 0x%08lX, CONFIG_APER_SIZE 0x%08lX)", (unsigned long)p,
             (unsigned long)(aper + p), (unsigned long)hp, (unsigned long)aper);
        LogFlush(true);
        {
            volatile UInt32 *a0 = (volatile UInt32 *)(S->vram + p), *a1 = (volatile UInt32 *)(S->vram + aper + p);
            for (i = 0; i < 4; i++) { w0[i] = 0x52330000UL | (i << 8) | 0xA0; w1[i] = 0x52330000UL | (i << 8) | 0xA1; }
            ProbeOn();
            for (i = 0; i < 4; i++) a0[i] = w0[i];
            __asm__ volatile ("sync" ::: "memory");
            for (i = 0; i < 4; i++) a1[i] = w1[i];
            __asm__ volatile ("sync" ::: "memory");
            ProbeOff();
            RvHdpInvalidate();
            ProbeOn();
            for (i = 0; i < 4; i++) { r0[i] = a0[i]; r1[i] = a1[i]; }
            ProbeOff();
        }
        (void)RvAllocFree(&S->alloc, p);
        for (i = 0; i < 4 && r0[i] == w0[i] && r1[i] == w1[i]; i++) {}
        RvFmt(st1, sizeof(st1), "step 1: aperture 0 read 0x%08lX..0x%08lX (wrote 0x%08lX..), aperture 1 0x%08lX..0x%08lX "
              "(wrote 0x%08lX..), %lu fault(s)", (unsigned long)r0[0], (unsigned long)r0[3], (unsigned long)w0[0],
              (unsigned long)r1[0], (unsigned long)r1[3], (unsigned long)w1[0], (unsigned long)gProbeFaults);
        if (gProbeFaults || i < 4) {
            RvFmt(S->upperWhy, sizeof(S->upperWhy), "FAILED: %s: %s (fault kind %lu at 0x%08lX)", st1,
                  gProbeFaults ? "an access faulted" : r0[i] == w1[i] ? "aperture 1 shows aperture 0's VRAM" :
                  "a dword did not read back", (unsigned long)gProbeKind, (unsigned long)gProbeDar);
            goto fail;
        }
    } else {
        RvFmt(st1, sizeof(st1), "step 1 left out (%s)", S->dryRun ? "a dry run has no aperture 1" :
              "the region lies within aperture 0");
    }
    steps = (top - lo) / kProbeStep;
    LogF("the arena's upper region: probe step 2: writing and reading back VRAM 0x%08lX-0x%08lX every %lu KB (%lu places)",
         (unsigned long)lo, (unsigned long)(top - 1), (unsigned long)(kProbeStep >> 10), (unsigned long)(steps + 1));
    LogFlush(true);
    ProbeOn();
    for (k = 0; k < steps; k++) *(volatile UInt32 *)(S->vram + lo + k * kProbeStep) = lo + k * kProbeStep;
    *(volatile UInt32 *)(S->vram + top - 4) = top - 4;
    __asm__ volatile ("sync" ::: "memory");
    ProbeOff();
    if (!S->dryRun) RvHdpInvalidate();
    ProbeOn();
    for (k = 0; k <= steps; k++) {
        UInt32 off = k < steps ? lo + k * kProbeStep : top - 4, got = *(volatile UInt32 *)(S->vram + off);
        if (got != off && !bad++) { badOff = off; badGot = got; }
    }
    ProbeOff();
    if (gProbeFaults || bad) {
        RvFmt(S->upperWhy, sizeof(S->upperWhy), "FAILED: %s; step 2: %lu of %lu places wrong (the first VRAM 0x%08lX read "
              "0x%08lX), %lu fault(s) (kind %lu at 0x%08lX)", st1, (unsigned long)bad, (unsigned long)(steps + 1),
              (unsigned long)badOff, (unsigned long)badGot, (unsigned long)gProbeFaults, (unsigned long)gProbeKind,
              (unsigned long)gProbeDar);
        goto fail;
    }
    (void)RvAllocRaise(&S->alloc);
    S->upperState = 1;
    S->upperBy = gPSN.lowLongOfPSN;
    RvFmt(S->upperWhy, sizeof(S->upperWhy), "PROVEN%s: %s; step 2: %lu places written and read back, every one its own; "
          "0 faults", S->dryRun ? " (a dry run: simulated RAM)" : "", st1, (unsigned long)(steps + 1));
    LogF("the arena's upper region VRAM 0x%08lX-0x%08lX (%lu MB) %s: the arena is %lu MB, %lu KB free; textures and bitmaps "
         "of processes with \"arena 96\" go there first, from the top", (unsigned long)lo, (unsigned long)(top - 1),
         (unsigned long)((top - lo) >> 20), S->upperWhy, (unsigned long)(S->alloc.arenaSize >> 20),
         (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10));
    LogFlush(true);
    return;
fail:
    S->upperState = -1;
    S->upperBy = gPSN.lowLongOfPSN;
    LogF("the arena's upper region VRAM 0x%08lX-0x%08lX %s: the arena stays at its low region (%lu MB) until restart",
         (unsigned long)lo, (unsigned long)(top - 1), S->upperWhy, (unsigned long)((S->alloc.lowPages * RV_PAGE) >> 20));
    LogFlush(true);
}

/* ---- the extra room's proof and its watch (2026-12-22; rv.h RvExtra), all at task level, between frames ------------ */

/* out of use until restart. This process's textures there are drawn from the arena again when their turn comes (their
 * copies are in RAM); another process's stay until it deletes them */
static void ExtShut(const char *why)
{
    RvExtra *x = S->ext;
    RvTex *t;
    UInt32 n = 0;
    x->state = -1;
    RvFmt(x->why, (int)sizeof(x->why), "%s", why);
    for (t = gTexList; t; t = t->next) {
        if (!t->vram || AllocOf(t->vram) != &x->a) continue;
        if (!n && !WaitIdle3D()) break;         /* (the engine is off now) */
        n++;
        TexVramFree(t);
    }
    LogF("THE EXTRA ROOM IS OUT OF USE until restart: %s; %lu texture(s) of this process moved out of it", x->why,
         (unsigned long)n);
    LogFlush(true);
}

/* the pattern read back and judged, with what ExtTexLook found, then written into every free page again. Not more than
 * once a minute, unless textures have gone there since the last time (R3xx GL Test makes a context for each scene) */
static void ExtLook(const char *when)
{
    RvExtra *x = S->ext;
    RvExtSeen o;
    UInt32 now = TickCount();
    char why[260];
    int v, gone;
    if (!RvEngineOn() || !x || x->state != 1) return;
    if (x->allocs == x->lookAllocs && now - x->lookTick < 3600) return;
    if (S->dryRun && gPrefTexRoom == 4 && !gExtPlanted && S->ring.baseSet) {   /* AlBook run 56's short sleep */
        UInt32 p, k, m = 0;
        gExtPlanted = 1;
        for (p = 0; p < x->a.pages; p++)        /* (not the mark, the page after them: that sleep left it whole) */
            for (k = 0; k < RV_PAGE / 256UL && ((x->armed[p >> 3] >> (p & 7)) & 1); k++)
                if (++m % 4 == 0)
                    *(volatile UInt32 *)(gRvVRAM + RvExtOff(x, p * (RV_PAGE / 256UL) + k)) ^= 1UL << ((m >> 2) & 31);
        WR(R_CP_RB_CNTL, 0);
        WR(R_CP_RB_RPTR, 0);
        WR(R_CP_RB_WPTR, 0);
        WR(R_CP_RB_BASE, 0xCDCDCDCCUL);
        LogF("DRY RUN: \"texroom 4\": a short sleep: %lu of the extra room's %lu words changed and none of the mark's, the "
             "ring's registers as a power-off leaves them", (unsigned long)(m / 4), (unsigned long)(m + RV_EXT_MARK));
    }
    if (S->dryRun && gPrefTexRoom == 2 && !gExtPlanted) {
        gExtPlanted = 1;
        for (v = 0; v < (int)x->a.pages && !((x->armed[v >> 3] >> (v & 7)) & 1); v++) {}
        if (v < (int)x->a.pages) {
            *(volatile UInt32 *)(gRvVRAM + RvExtOff(x, (UInt32)v * 4)) ^= 0x00010000UL;
            LogF("DRY RUN: \"texroom 2\": a word of the extra room's pattern changed (VRAM 0x%08lX)",
                 (unsigned long)RvExtOff(x, (UInt32)v * 4));
        }
    }
    if (!S->dryRun) RvHdpInvalidate();
    gone = ChipLosses() != x->losses;           /* a sleep since the pattern was written */
    RvExtLook(x, gRvVRAM, &o);
    x->looks++;
    v = RvExtVerdict(&o, x->texBad, gone);
    if (v == RV_EXT_WRITER) {
        if (o.bad)
            RvFmt(why, (int)sizeof(why), "%s: someone else wrote there: %lu of %lu words changed (%lu of them the mark's), "
                  "the first at VRAM 0x%08lX (0x%08lX, not 0x%08lX), the last at 0x%08lX", when, (unsigned long)o.bad,
                  (unsigned long)o.words, (unsigned long)o.mark, (unsigned long)o.first, (unsigned long)o.got,
                  (unsigned long)RvExtWord(o.first), (unsigned long)o.last);
        else
            RvFmt(why, (int)sizeof(why), "%s: someone else wrote on its textures: %lu of %lu words changed, the first at "
                  "VRAM 0x%08lX (0x%08lX, not 0x%08lX)", when, (unsigned long)x->texBad, (unsigned long)x->texWords,
                  (unsigned long)x->texBadOff, (unsigned long)x->texBadGot, (unsigned long)x->texBadWant);
        ExtShut(why);
        return;
    }
    if (v == RV_EXT_LOST) {
        x->lost++;
        LogF("the extra room, %s: %lu of its %lu words are gone, in %lu of the %lu 64 KB parts at least half free and %lu of "
             "the mark's %lu (the first at VRAM 0x%08lX, now 0x%08lX): VRAM lost its contents, as in a sleep, by %s (%lu "
             "time(s) this boot); written again", when, (unsigned long)o.bad, (unsigned long)o.words,
             (unsigned long)o.badParts, (unsigned long)o.parts,
             (unsigned long)o.mark, (unsigned long)RV_EXT_MARK, (unsigned long)o.first, (unsigned long)o.got,
             gone ? "the chip's registers, lost too" : "the words alone", (unsigned long)x->lost);
    } else {
        LogF("the extra room, %s: its %lu words are all as written and so are the %lu compared in textures that left it: "
             "nobody else writes there. This boot: read back %lu time(s), %lu texture(s) went there, at most %lu of %lu "
             "KB at once", when, (unsigned long)o.words, (unsigned long)x->texWords, (unsigned long)x->looks,
             (unsigned long)x->allocs, (unsigned long)((x->a.peakPages * RV_PAGE) >> 10),
             (unsigned long)(x->a.arenaSize >> 10));
    }
    x->texWords = x->texBad = 0;
    RvExtArm(x, gRvVRAM);
    x->losses = S->ring.losses;                 /* (counted above, just now) */
    x->lookTick = now;
    x->lookAllocs = x->allocs;
}

/* at every context's creation: a second display's picture, if there is one, kept clear of (HeadHold has named it in the
 * log, and held back what it takes of the arena); the extra room proven the first time of a boot (every word of the
 * pattern written, then all read back, with the exception handler in and the log on the disk before), and read back
 * after that */
static void ExtStart(void)
{
    RvExtra *x = S->ext;
    RvExtSeen o;
    RvHead h;
    UInt32 want;
    char why[260];
    if (!RvEngineOn()) return;
    HeadRead(&h);
    if (h.on) {
        UInt32 room = S->screenRoom;            /* 2026-12-23: the layout's (16 MB; 4 MB on a 32 MB card) */
        if (x && x->state >= 0 && !Disjoint(x->a.arenaOff, x->a.arenaSize, h.at, room)) {
            RvFmt(why, (int)sizeof(why), "a second display's picture at VRAM 0x%08lX is within %lu MB of it",
                  (unsigned long)h.at, (unsigned long)(room >> 20));
            ExtShut(why);
            return;
        }
    }
    if (!x || !gPrefTexRoom || x->state < 0) return;
    if (x->state == 1) {
        ExtLook("a context is made");
        return;
    }
    LogF("the extra room VRAM 0x%08lX-0x%08lX: a word in each 256 bytes written, then read back", (unsigned long)x->a.arenaOff,
         (unsigned long)(x->a.arenaOff + x->a.arenaSize - 1));
    LogFlush(true);
    x->losses = ChipLosses();
    ProbeOn();
    RvExtArm(x, gRvVRAM);
    __asm__ volatile ("sync" ::: "memory");
    ProbeOff();
    if (gProbeFaults) {
        RvFmt(why, (int)sizeof(why), "%lu fault(s) as it was written (kind %lu at 0x%08lX)", (unsigned long)gProbeFaults,
              (unsigned long)gProbeKind, (unsigned long)gProbeDar);
        ExtShut(why);
        return;
    }
    if (!S->dryRun) RvHdpInvalidate();
    ProbeOn();
    RvExtLook(x, gRvVRAM, &o);
    ProbeOff();
    want = x->a.pages * (RV_PAGE / 256UL) + RV_EXT_MARK;
    if (gProbeFaults || o.bad || o.words != want) {
        RvFmt(why, (int)sizeof(why), "not proven: %lu of %lu words did not read back (the first at VRAM 0x%08lX: 0x%08lX), "
              "%lu fault(s) (kind %lu at 0x%08lX)", (unsigned long)o.bad, (unsigned long)want,
              (unsigned long)o.first, (unsigned long)o.got, (unsigned long)gProbeFaults, (unsigned long)gProbeKind,
              (unsigned long)gProbeDar);
        ExtShut(why);
        return;
    }
    x->state = 1;
    x->looks = 1;
    x->lookTick = TickCount();
    LogF("the extra room is PROVEN: its %lu words all read back; textures the arena has no room for go there (%lu KB)",
         (unsigned long)o.words, (unsigned long)(x->a.arenaSize >> 10));
    LogFlush(true);
}

static TQAError DrawPrivateNew(TQADrawContext *dc, const TQADevice *d, const TQARect *rect, const TQAClip *clip,
                               unsigned long flags)
{
    PixMapPtr pm;
    RvCtx *c;
    UInt32 rows, zrows;
    int i, swept, bpp;
    const char *flipWhy = NULL;

    if (!dc || !d || !rect) return kQAParamErr;
    if (CurrentExecutionLevel() == kTaskLevel) HeadBack();      /* 3D stopped for a second display: may it go on? */
    if (!DeviceOK(d, &pm)) { (void)EngineCheckDevice(d); return kQANotSupported; }
    bpp = pm->pixelSize;                        /* now: what follows can move memory, and pm is a handle's pointer (read
                                                 * after NewPtrClear it was 0 for a GDevice in the program's own heap, and
                                                 * the context refused: R3xx RAVE Test 4e, 2026-12-27) */
    if (CurrentExecutionLevel() != kTaskLevel) return kQAError;
    if (rect->right - rect->left <= 0 || rect->bottom - rect->top <= 0 || rect->right - rect->left > kMaxCtxDim ||
        rect->bottom - rect->top > kMaxCtxDim) {
        LogF("context refused: rectangle %ld,%ld-%ld,%ld", rect->left, rect->top, rect->right, rect->bottom);
        return kQAParamErr;
    }
    swept = SweepDead();                        /* VRAM of processes that are gone (they quit without deleting) */
    if (!HeadHold()) return kQAOutOfVideoMemory;    /* a second display's memory, before anything of this context's */
    c = (RvCtx *)NewPtrClear(sizeof(RvCtx));
    if (!c) return kQAOutOfMemory;
    RvZRepReset(&c->zr);                        /* F9: nothing remembered (and no draw to try first) */
    c->magic = RV_CTX_MAGIC;
    c->id = ++S->ctxSerial;
    c->dc = dc;
    c->gd = d->device.gDevice;
    c->rect = *rect;
    c->clip = clip && clip->clipType == kQAClipRgn ? clip->clip.clipRgn : NULL;
    c->flags = flags;
    c->w = (int)(rect->right - rect->left);
    c->h = (int)(rect->bottom - rect->top);
    c->bpp = bpp;
    c->dbl = (flags & kQAContext_DoubleBuffer) != 0;
    c->hasZ = !(flags & kQAContext_NoZBuffer);
    c->ati = 1;
    /* P1f: ZSortedHint as R200_3D's defaults (code+0x5021C..0x50230): on with a Z buffer; tag 1000's slot the hint. Tag
     * 29's slot R200_3D never sets, so it holds what its memory held (hardware run 22: a first 29 = 0 was honoured in a
     * fresh block, lost in a reused one). P1g (R7): it starts at the hint, so a first 29 = 0 turns the hint off, as on
     * ATI's first context. The block is cleared, so no list and no snapshot yet */
    c->hint = c->hasZ != 0;
    c->tag1000 = (unsigned long)c->hint;
    c->slot29 = (unsigned long)c->hint;
    c->snapDirty = 1;
    c->tag1027 = 6;                             /* P1g (R5): R200_3D's default (Table B), read through the owner */
    {                                           /* P1g (R4): stage 1 as the defaults give it, on the GPU, and marked */
        RvS1 k;
        S1Of(c, &k);
        RvS1Init(&c->s1, &k);
    }
    gInfo.features = ReadPrefs();
    c->features = gInfo.features;
    UpperProbe();                               /* run 31: once a boot, at the first context with "arena 96" */
    ExtStart();                                 /* 2026-12-22: the extra room, proven once a boot, then watched */
    RvHwFast((c->features & RV_F_NOEIEIO) != 0);
    if (c->features & RV_F_RING) (void)RingAlloc(); /* F5 from the prefs: the ring's VRAM before this context's */
    if (c->features & RV_F_NOWAIT) QdGuardCheck();  /* F8: whether QD Accel lets a swap be queued, logged once */
    /* the back buffer: always (single-buffered contexts are swapped at RenderEnd too); pitch on 64 pixels; Z24S8 at
     * the same pixel pitch (NV34 rave-16: Z24 at 16 bpp too). P1c: F10 and F11 decide the layout (CtxLayout) */
    c->cfmt = c->bpp == 32 ? R3D_COLORFORMAT_ARGB8888 : R3D_COLORFORMAT_ARGB1555;
    flipWhy = CtxLayout(c, &rows, &zrows);
    (void)CtxAlloc(c, rows, zrows, &c->back, &c->z);
    c->tgt = c->back;                           /* P1c: it draws into its back buffer until it flips */
    c->tgtTiled = 0;
    if (!c->back || (c->hasZ && !c->z)) {
        LogF("context refused: no VRAM for %dx%d at %d bpp%s (arena free %lu KB)", c->w, c->h, c->bpp,
             c->hasZ ? " with Z" : "", (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10));
        CtxFree(c);
        c->magic = 0;
        DisposePtr((Ptr)c);
        return kQAOutOfVideoMemory;
    }
    c->backPO = RvPitchOffset(c->back, c->backPitchPx * (UInt32)(c->bpp / 8));
    /* RAVE's defaults (NV34's) */
    for (i = 0; i < kTagMax; i++) { c->si[i] = 0; c->sf[i] = 0.0f; }
    c->si[kQATag_ZSortedHint] = c->slot29;      /* P1g (R7): getInt(29) answers the slot (the review of P1g, finding 2) */
    c->si[kQATag_ZFunction] = c->hasZ ? kQAZFunction_LT : kQAZFunction_None;
    c->si[kQATag_Antialias] = kQAAntiAlias_Fast;
    c->si[kQATag_Blend] = kQABlend_PreMultiply;
    c->si[kQATag_TextureFilter] = kQATextureFilter_Fast;
    c->si[kQATag_TextureOp] = kQATextureOp_None;
    c->si[kQATagGL_BlendSrc] = 0x302;           /* ATI's defaults: GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA (NV34: ONE, ZERO) */
    c->si[kQATagGL_BlendDst] = 0x303;
    c->si[kQATag_ChannelMask] = 0xF;
    c->si[kQATag_ZBufferMask] = kQAZBufferMask_Enable;
    /* P1b: unit 1's state starts at 0 (cleared memory), as R200_3D's 1015/1016 read back 0 until set (independent
     * review: an earlier draft started bilinear) */
    c->sf[kQATag_Width] = 1.0f;
    c->sf[kQATag_ZMinScale] = 1.0f / 16777215.0f;
    c->sf[kQATag_ZMinOffset] = 1.0f / 16777215.0f;
    c->sf[kQATag_BitmapScale_x] = 1.0f;
    c->sf[kQATag_BitmapScale_y] = 1.0f;
    c->sf[kQATagGL_DepthBG] = 1.0f;
    c->tag1027 = 6;                             /* P1d: R200_3D's default (ARM_GetTexCompressLevel decides) */
    c->traceBudget = kTraceFirst;
    RvFogInit(&c->fog);                         /* P1d: R200_3D's fog defaults: off, white, 0 to 1, density 1 */
    HwForget(c);
    c->lastLineTick = TickCount();
    c->openSeen = gRvOpenEpisodes;
    c->closedSeen = gRvOpenClosed;
    c->ringDwSeen = gRvRingDw;
    c->commitsSeen = gRvCommits;
    c->roomSeen = gRvRoomTB;
    c->drainSeen = gRvDrainTB;
    c->fenceSeen = gRvFenceTB;

    dc->drawPrivate = (TQADrawPrivate *)c;
    dc->version = kQAVersion_1_6;
    dc->setFloat = SetFloat;
    dc->setInt = SetInt;
    dc->setPtr = SetPtr;
    dc->getFloat = GetFloat;
    dc->getInt = GetInt;
    dc->getPtr = GetPtr;
    dc->drawPoint = DrawPoint;
    dc->drawLine = DrawLine;
    dc->drawTriGouraud = DrawTriGouraud;
    dc->drawTriTexture = DrawTriTexture;
    dc->drawVGouraud = DrawVGouraud;
    dc->drawVTexture = DrawVTexture;
    dc->drawBitmap = DrawBitmap;
    dc->renderStart = RenderStart;
    dc->renderEnd = RenderEnd;
    dc->renderAbort = RenderAbort;
    dc->flush = Flush;
    dc->sync = Sync;
    dc->submitVerticesGouraud = SubmitVerticesGouraud;
    dc->submitVerticesTexture = SubmitVerticesTexture;
    dc->drawTriMeshGouraud = DrawTriMeshGouraud;
    dc->drawTriMeshTexture = DrawTriMeshTexture;
    dc->setNoticeMethod = SetNoticeMethod;
    dc->getNoticeMethod = GetNoticeMethod;
    dc->submitMultiTextureParams = SubmitMultiTextureParams;
    dc->accessDrawBuffer = AccessDrawBuffer;
    dc->accessDrawBufferEnd = AccessDrawBufferEnd;
    dc->accessZBuffer = AccessZBuffer;
    dc->accessZBufferEnd = AccessZBufferEnd;
    dc->clearDrawBuffer = ClearDrawBuffer;
    dc->clearZBuffer = ClearZBuffer;
    dc->textureFromContext = TextureFromContext;
    dc->bitmapFromContext = BitmapFromContext;
    dc->busy = Busy;
    dc->swapBuffers = SwapBuffers;

    /* the rectangle in the display's own coordinates, and where the display lies on the desktop (its only other use) */
    LogF("ctx %lu: %dx%d at %d bpp, rect (%ld,%ld)-(%ld,%ld) of the display at (%d,%d), flags 0x%lX (%s%s), clip %s, %s; "
         "back VRAM 0x%08lX pitch %lu px, Z24S8 0x%08lX; fast paths 0x%lX%s; arena free %lu KB%s", (unsigned long)c->id,
         c->w, c->h, c->bpp, rect->left, rect->top, rect->right, rect->bottom, (int)(**c->gd).gdRect.left,
         (int)(**c->gd).gdRect.top, flags, c->dbl ? "double-buffered" : "single-buffered",
         c->hasZ ? ", Z" : ", no Z", c->clip ? "a region" : "none", c->ati ? "ATI interface" : "plain RAVE",
         (unsigned long)c->back, (unsigned long)c->backPitchPx, (unsigned long)c->z, (unsigned long)c->features,
         gPrefsFile ? " (from " RV_PREFS ")" : " (no " RV_PREFS ")", (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10),
         swept ? "; VRAM of a process that quit freed" : "");
    CtxLogP1c(c, flipWhy);
    if (flags & kQAContext_Scale)               /* P1d: RAVE's own scaling, two TQARects (r200_scaled_presentation.md 6) */
        LogF("ctx %lu: made with kQAContext_Scale: RAVE's scaled context is not done yet (P1d does ATI's tags 1043-1047); "
             "it draws at its first rectangle and is shown 1:1", (unsigned long)c->id);
    if ((c->features & (RV_F_GL | RV_F_GLCAP)) == (RV_F_GL | RV_F_GLCAP))
        GlTraceStart(c);                        /* phase 2, P2a's capture (P2b: RV_F_GLCAP): every call traced from here */
    /* P1f: the late drawing's first blocks, made here, where an application expects allocation (DeferBlock); a list
     * that outgrows them grows from temporary memory only. None is made when the hint starts off or the prefs turn the
     * late drawing off; a failure here only means the first held triangle asks temporary memory */
    if (c->hint && !(c->features & RV_F_NODEFER)) {
        (void)DeferGrowTo(c, kDeferGrow, 1);
        (void)SnapGrowTo(c, kSnapGrow, 1);
    }
    c->nextCtx = gCtxList;
    gCtxList = c;
    KeepStart(c);                               /* run 33: the second CPU's keeper, if "cpu1" asks and none runs */
    LogFlush(true);
    return kQANoErr;
}

static void DrawPrivateDelete(TQADrawPrivate *p)
{
    RvCtx *c = (RvCtx *)p;
    if (!c || c->magic != RV_CTX_MAGIC) return;
    OwnerDrop(c);                               /* P1d: a deleted context owns nothing */
    DeferDrop(c, 2);                            /* P1f: its held triangles, undrawn, and their lists' blocks */
    DeferFreeAll(c);
    /* its pending triangles could never be shown (no RenderEnd follows): dropped, not drawn into a buffer that goes */
    if (gBatchCtx == c) { gBatchN = gBatchV = 0; gBatchCtx = NULL; }
    if (gLastCtx == c) gLastCtx = NULL;
    if (RvEngineOn() && gInit3D) {              /* no dirty cache line may land in its VRAM once that is reused */
        (void)RvSeqFlushCaches();
        (void)RvWaitIdle();
    }
    RingOff();                                  /* drained just now (a frame left open ends here) */
    if (S) {
        FlipLeave(c, 1, "its context is deleted");      /* P1c: the screen back, its last frame copied to it */
        ZmRelease(c->id, "its context is deleted");
        RingRelease(c);                         /* the last context that used the ring: the CP is stopped */
    }
    if (c->st.frames) StatsLine(c);
    if (LOUD || c->life.ms >= 2000UL) {         /* (a test's context of a few frames: not worth a line in the short log) */
        ShortSay(c, &c->life, 1);
        ShortWhere(c);
    }
    LogF("ctx %lu deleted after %lu frames; this process: %lu draws, %lu triangles, %lu dwords, %lu uploads (%lu KB), "
         "%lu evictions, %lu textures alive, %lu QABusy calls", (unsigned long)c->id, (unsigned long)c->frames,
         (unsigned long)gInfo.draws, (unsigned long)gInfo.triangles, (unsigned long)gRvDwords,
         (unsigned long)gInfo.uploads, (unsigned long)gInfo.uploadKB, (unsigned long)gInfo.evictions,
         (unsigned long)gTexAlive, (unsigned long)gBusyCalls);
    OffLine(c->id);                             /* what this process was answered while the engine was off */
    GestaltLine("at a context's deletion");     /* P1d: what the application asked, how often */
    {                                           /* run 5: the watch (rv_gl.c) */
        char at[48];
        RvFmt(at, (int)sizeof(at), "ctx %lu deleted", (unsigned long)c->id);
        WtCheck(at, 1);
    }
    if (c->features & RV_F_GL) GlCounts(c);     /* phase 2, P2a: the OpenGL table's calls */
    HkContextGone(c);                           /* P2g: the last GL context's deletion puts the TVectors back */
    CtxFree(c);
    {
        RvCtx **pp;
        for (pp = &gCtxList; *pp; pp = &(*pp)->nextCtx)
            if (*pp == c) { *pp = c->nextCtx; break; }
    }
    c->magic = 0;
    DisposePtr((Ptr)c);
    if (!gCtxList) KeepStop("the last context is deleted");    /* run 33 */
    ExtLook("a context is deleted");            /* 2026-12-22: has anyone else written in the extra room? */
    LogFlush(true);
}

static TQAError EngineGetMethod(TQAEngineMethodTag tag, TQAEngineMethod *m)
{
    switch (tag) {
    case kQADrawPrivateNew:         m->drawPrivateNew = DrawPrivateNew; break;
    case kQADrawPrivateDelete:      m->drawPrivateDelete = DrawPrivateDelete; break;
    case kQAEngineCheckDevice:      m->engineCheckDevice = EngineCheckDevice; break;
    case kQAEngineGestalt:          m->engineGestalt = EngineGestalt; break;
    case kQATextureNew:             m->textureNew = TextureNew; break;
    case kQATextureDetach:          m->textureDetach = TextureDetach; break;
    case kQATextureDelete:          m->textureDelete = TextureDelete; break;
    case kQABitmapNew:              m->bitmapNew = BitmapNew; break;
    case kQABitmapDetach:           m->bitmapDetach = BitmapDetach; break;
    case kQABitmapDelete:           m->bitmapDelete = BitmapDelete; break;
    case kQAColorTableNew:          m->colorTableNew = ColorTableNew; break;
    case kQAColorTableDelete:       m->colorTableDelete = ColorTableDelete; break;
    case kQATextureBindColorTable:  m->textureBindColorTable = TextureBindColorTable; break;
    case kQABitmapBindColorTable:   m->bitmapBindColorTable = BitmapBindColorTable; break;
    default:
        return kQANotSupported;
    }
    return kQANoErr;
}

/* The CFM init routine (build.sh: tools/pef-setinit.py): RAVE loads the engine into each application that calls
 * QAInit; this registers the engine when the shared block says the GPU (or a dry run) is usable. */
OSErr R3RaveInit(const CFragInitBlock *ib)
{
    ProcessInfoRec info;
    Boolean created = false;
    TQAError e;
    char sig[5];
    int i;
    (void)ib;
    gFSBusy = (volatile short *)0x0360;
    gT0 = TickCount();
    gLastFlush = gT0;
    memset(&gInfo, 0, sizeof(gInfo));
    gInfo.version = RV_INFO_VER;
    RvFmt(gInfo.build, sizeof(gInfo.build), "%s %s %s", RV_VER, __DATE__, __TIME__);
    gProcName[0] = 0;
    memset(&info, 0, sizeof(info));
    if (GetCurrentProcess(&gPSN) == noErr) {
        info.processInfoLength = sizeof(info);
        info.processName = gProcName;
        if (GetProcessInformation(&gPSN, &info) != noErr) { gProcName[0] = 0; info.processSignature = 0; }
    }
    if (gProcName[0] > 31) gProcName[0] = 31;
    gProcName[gProcName[0] + 1] = 0;
    for (i = 0; i < 4; i++) {
        char ch = (char)(info.processSignature >> (24 - 8 * i));
        sig[i] = ch >= ' ' && ch <= '~' ? ch : '?';
    }
    sig[4] = 0;
    S = SharedGet(&created);
    if (!created) LogLocate(false);
    if (!S) {
        if (gSharedOther)
            LogF("%s %s in \"%s\": this boot's shared block belongs to another build of this engine (it was replaced "
                 "without a restart): NOT REGISTERING until the Mac restarts", RV_NAME, gInfo.build,
                 (const char *)gProcName + 1);
        else
            LogF("no memory for the shared block: not registering");
        LogFlush(true);
        return noErr;
    }
    S->processes++;
    gInfo.me = S->processes;
    gRvFifoOwner = &S->fifoOwner;
    gRvFifoMe = gInfo.me;
    RvHwRingAttach(&S->ring);
#if RV_DIAG32
    gRvWT = &S->wt;                             /* AlBook run 32: this copy's register writes noted in the shared block */
#endif
    gInfo.shared = S;
    gInfo.dryRun = S->dryRun;
    gRvMMIO = (volatile UInt8 *)S->mmio;
    gRvVRAM = (volatile UInt8 *)S->vram;
    gRvDryPll = S->dryRun ? S->clk.dryPll : NULL;   /* AlBook run 31: a dry run's simulated PLL registers (SharedGet) */
    gRvFbBase = S->fbBase;                      /* the AlBook port: this copy's emitters add it (RAVE loads one a process) */
    gRvAudit.lo = S->fbBase;                    /* ... and a dry run checks every ring address against it (Commit) */
    gRvAudit.hi = S->fbBase + (S->vramSize - 1UL);
    TimeCalibrate();
    gDiag = RV_DIAG28 != 0;                     /* DIAG28's build: the window opens: each line to the disk as it is made */
    if (RV_DIAG28 && S->dryRun) {               /* a dry run's test of the window (QEMU); never looked for with a GPU */
        gDiagHang = ExtFilePresent(kDiagHangFile);
        if (ExtFilePresent(kDiagOffFile)) gDiag = false;
#if RV_DIAG29
        gDiagStall = ExtFilePresent(kDiagStallFile);    /* DIAG29: a dry run's test of the stall's capture */
#endif
    }
    if (S->dryRun) gDryTimeout = ExtFilePresent(kDryTimeoutFile);  /* a dry run's test of the answers while off (QEMU);
                                                                   * never looked for with a GPU */
    if (S->dryRun) gDryFwOff = ExtFilePresent(kDryFwOffFile);      /* 1.0b4: a dry run's link with fast writes off
                                                                   * (QEMU); never looked for with a GPU */
    if (S->dryRun) gDryLoss = ExtFilePresent(kDryLossFile);        /* a dry run's test of a bring-up after a loss (QEMU,
                                                                   * iBook run 23); never looked for with a GPU */
    HeadAudit();                                /* what is held for a second display, for a dry run's ring check */
    if (S->dryRun && ExtFilePresent(kDryHeadFile)) {    /* 2026-12-27: a dry run's second display, its pattern (QEMU);
                                                         * never looked for with a GPU */
        RvHead h;
        HeadRead(&h);
        gDryPicLo = h.at;
        gDryPicHi = h.at + h.len;
        if (created) DryHeadCheck("the boot's first program", true);
    }
    HeadBack();                                 /* 3D stopped for a second display: may it go on? (else no engine here) */
    if (S->state == RV_ST_OK) gInfo.features = ReadPrefs();     /* before the gestalts an application asks first */
    LogF("%s %s (built %s %s) loaded into \"%s\" ('%s', %s): shared block %s, state %s%s%s; prefs' fast paths 0x%lX; "
         "timebase %lu.%03lu ticks/us", RV_NAME, RV_VER, __DATE__, __TIME__, (const char *)gProcName + 1, sig,
         "vendor ATI, EngineID 8, ATI's interface", created ? "created" : "found",
         S->state == RV_ST_OK ? "OK" : S->state == RV_ST_OFF ? "OFF" : "no GPU", S->why[0] ? ": " : "", S->why,
         (unsigned long)gInfo.features, (unsigned long)(gUsPerTB > 0.0 ? (UInt32)(long)(1.0 / gUsPerTB) : 0),
         (unsigned long)(gUsPerTB > 0.0 ? (UInt32)(long)(1000.0 / gUsPerTB) % 1000 : 0));
    if (RV_DIAG28)                              /* the default build says nothing of DIAG28 */
        LogF("DIAG28 (AlBook run 28's build of the engine): %s", gDiag ?
             "every line goes to the disk as it is made, every frame is traced, every CP bring-up is logged in full "
             "and D lines mark each step, each logged as the step starts, until this process has ended 4 frames" :
             "the window is SHUT (\"" kDiagOffFile "\": a dry run's control)");
    if (gDiagHang)
        LogF("DIAG28: \"" kDiagHangFile "\" (a dry run's test): this process's second frame hangs for ever after its D line "
             "starting RvSeqInit3D");
    if (gDryTimeout)
        LogF("\"" kDryTimeoutFile "\" (a dry run's test): at the end of this process's second frame the simulated GPU "
             "hangs as run 28's did after the wake, so the next wait times out and the engine goes off; every call after "
             "must be answered as when the engine works");
#if RV_DIAG29                                   /* the default build compiles none of this */
    LogF("DIAG29 (AlBook run 29's build of the engine): after every draw through the ring a fence (SCRATCH_REG0 "
         "0xA21FFkkk, the draw closed, the 3D cache flushed, WAIT_UNTIL 3D idle, SCRATCH_REG0 0xA22FFkkk; after the "
         "flip a mark 0xA23FFkkk), each with an F line in the window; at a timeout, before the CP's stop: its registers "
         "and SCRATCH_REG0 decoded, the last wait for the ring, the ring around the CP decoded, and the call chain's "
         "return addresses");
    if (gDiagStall)
        LogF("DIAG29: \"" kDiagStallFile "\" (a dry run's test): the first frame from this process's second on to reach "
             "a third fence stalls there, as if the 3D pipe hung in that draw");
#endif
#if RV_DIAG35                                   /* AlBook run 35: DIAG32's reads only (it says so instead of DIAG32) */
    LogF("DIAG35 (AlBook run 35's build of the engine): at every CP bring-up at a frame's start, before the microcode, "
         "DIAG32's reads only: the engine idle, the engine clocks forced, the table's %d registers read twice (W1; "
         "rv_w32.h names each one's record), 16 at a time, each block's line on the disk first, judged against what "
         "the engine wrote and against the reference (the first W1 the engine stays idle through), the reads that gave "
         "their own address named; then NOTHING reset or written back; the cache mode after the self-test (the clocks "
         "forced before the microcode, where run 31 forced them after the self-test); re-inits so far this boot %lu",
         kW32N, (unsigned long)S->wt.reInits);
#elif RV_DIAG32                                 /* the default build compiles none of this */
    LogF("DIAG32 (AlBook run 33's build of the engine): at every CP bring-up at a frame's start, before the microcode, "
         "the old drivers' re-init: the engine clocks forced, the table's %d registers read, each one read before on "
         "an RV350 (rv_w32.h names the record), 16 at a time, each block's line on the disk first (W1), the engine "
         "reset (run 31's: HI VAP RE PP E2 RB GA, 500 ms, never the CP), read (W2), what the reset changed put back (a "
         "register the engine never wrote that changed since the boot's first bring-up: to that one's value), the "
         "pipes set up (radeon_init_pipes), the 3D state written again with Mesa's three invariants the 3D init lacks, "
         "read (W3); re-inits so far this boot %lu", kW32N, (unsigned long)S->wt.reInits);
#endif
    if (S->state == RV_ST_OK) {
        e = QARegisterEngine(EngineGetMethod);
        gRegistered = e == kQANoErr;
        LogF("QARegisterEngine -> %d%s", (int)e, gRegistered ? " (registered)" : " (NOT registered)");
    }
    LogFlush(true);
    return noErr;
}

/* The CFM termination routine: the process is quitting. Its VRAM goes back to the arena; the log is written. */
void R3RaveTerm(void)
{
    RvTex *t;
    KeepStop("the process quits");              /* run 33: the keeper's code is this fragment's: it ends first */
    KpClose();
    gBatchN = gBatchV = 0;                      /* nothing pending can be shown any more */
    gBatchCtx = NULL;
    gLastCtx = NULL;
    DryHeadCheck("the process quits", false);   /* 2026-12-27: a dry run's second display only (else no picture is set) */
    if (S && RvEngineOn()) {
        int n;
        if (S->ring.flight) (void)FlightLost(); /* F8: a queued swap and a CP a sleep reset: abandoned, not waited for */
        if (gInit3D) {                          /* it drew: no read of its VRAM may still be pending, and no dirty */
            (void)RvSeqFlushCaches();           /* cache line may land there once that is reused */
            (void)RvWaitIdle();
        }
        RingOff();                              /* the ring empty and off: the next process meets an idle CP */
        AuditSay("the process quits");          /* the AlBook port: a dry run's ring check, its totals */
#if RV_DIAG29
        {                                       /* DIAG29: the fences this process's draws made, the window or not */
            char fv[160];
            DiagValue(gDiagLastVal, fv, (int)sizeof(fv));
            LogF("DIAG29: as the process quits: %lu fence(s) written through the ring in %lu frame(s); the last 0x%08lX "
                 "(%s)", (unsigned long)gDiagMapN, (unsigned long)gInfo.frames, (unsigned long)gDiagLastVal, fv);
        }
#endif
        {                                       /* contexts the application did not delete: the CP stopped if they */
            RvCtx *rc;                          /* were the last that used the ring */
            for (rc = gCtxList; rc; rc = rc->nextCtx) {
                FlipLeave(rc, 1, "its process quits");  /* P1c: the screen back before its back buffer is freed */
                ZmRelease(rc->id, "its process quits");
                RingRelease(rc);
            }
        }
        if (gTexResPeak)                        /* run 31: what its textures needed, against what the arena has */
            LogF("the process quits: its textures and bitmaps at most %lu resident at once and %lu KB of VRAM at most "
                 "(%lu evictions in all; \"evict %lu\": %lu texture(s) found no room when drawn, %lu after a wait for the "
                 "GPU, %lu stayed without); its cap %lu KB (\"arena %s\"; the upper region %s); the arena's peak this boot "
                 "%lu KB of %lu KB, at most %lu of %lu records, %lu failed requests", (unsigned long)gTexResPeak,
                 (unsigned long)(gTexVramPeak >> 10), (unsigned long)gInfo.evictions, (unsigned long)gPrefEvict,
                 (unsigned long)gRoomAll.runs, (unsigned long)gRoomAll.waits, (unsigned long)gRoomAll.white,
                 (unsigned long)((ArenaCap() * RV_PAGE) >> 10), gPrefArena ? "96" : "32",
                 S->upperState == 1 ? "proven" : S->upperState < 0 ? "FAILED" : S->upperTop ? "not probed" : "none",
                 (unsigned long)((S->alloc.peakPages * RV_PAGE) >> 10),
                 (unsigned long)((S->alloc.limitPages * RV_PAGE) >> 10), (unsigned long)S->alloc.peakRecs,
                 (unsigned long)RV_ALLOCS, (unsigned long)S->alloc.fails);
        /* (a process number of 0:0 would be the ring's owner: GetCurrentProcess failed, and nothing is freed) */
        n = gPSN.highLongOfPSN || gPSN.lowLongOfPSN ? RvAllocFreeOwner(&S->alloc, gPSN.highLongOfPSN, gPSN.lowLongOfPSN) : 0;
        if (S->ext && (gPSN.highLongOfPSN || gPSN.lowLongOfPSN)) {      /* 2026-12-22: its textures in the extra room */
            for (t = gTexList; t; t = t->next) ExtTexLook(t);
            n += RvAllocFreeOwner(&S->ext->a, gPSN.highLongOfPSN, gPSN.lowLongOfPSN);
        }
        if (n) LogF("the process quits: %d VRAM allocation(s) freed; arena free %lu KB", n,
                    (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10));
        for (t = gTexList; t; t = t->next) t->vram = 0;         /* (before ExtLook: none of them is there any more) */
        ExtLook("a process quits");
        S->gpuOwner = 0;
    }
    for (t = gTexList; t; t = t->next) t->vram = 0;
    HkTerm();                                   /* P2g: the TVectors back if a GL context was never deleted */
    WtCheck("the process quits", 1);           /* run 5: the watch (rv_gl.c), the last the engine sees */
    if (gEbTook) EbList("the process quits (the Process Manager frees what is left)");
    GestaltLine("the process quits");          /* P1d: the counts since the last deletion's line */
    if (gLogLen && LogSafe()) LogFlush(true);
}
