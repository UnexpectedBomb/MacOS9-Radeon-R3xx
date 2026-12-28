/*
 * r3qa.c -- ATI R3xx 2D Accelerator: the PowerPC fragment of Phase 2 of the R3xx acceleration project (DESIGN.md).
 * init68k.c loads it into the system heap at
 * startup and calls R3QA_Install(mode), which finds the Radeon R3xx, brings up its 2D engine and patches _CopyBits
 * for the whole system. Screen-to-screen srcCopy copies on the main screen are then done by the engine; every other
 * call goes to QuickDraw exactly as before.
 *
 * NAME. "R3xx QD Accel" up to 2026-11-26, "ATI R3xx QD Accel" up to 2026-12-26, then "ATI R3xx 2D Accelerator"
 * (a name for people who do not know QuickDraw's inner workings), with its log "ATI R3xx 2D Log" (was "R3xx QD Accel Log").
 * "QD Accel" in comments, in the history below and in the other programs' texts is this extension. Unchanged: the Gestalt
 * selectors, the marker files of the QEMU tests, this folder's name.
 *
 * TEMPLATE. NV34 QD Accel, nv34qd/qdpatch.c (matrasoriginal/macos9-nv34-driver@4f5866d, MIT License, Copyright (c)
 * 2026 Martin Stedron): the trap patch, the screen and screenBits tests, region decomposition, cursor shielding and
 * the CPU-time categories are adapted from it ("after NV34" below). The engine half is ours: R3xx Engine Test v3,
 * a probe of mine, whose hardware runs measured every R3xx fact used here, at Millions and Thousands.
 *
 * WHERE THIS DIFFERS FROM NV34 (DESIGN.md has the reasons): QuickDraw's own "destination is the port" test
 * (BOOT3 QuickDraw/BitMaps.a 1325-1349: baseAddr and bounds.topLeft); a port destination only with standard
 * grafProcs, no picture open and pnVis >= 0 (StdBits, BitMaps.a 116+, 694); a rectangle order that is safe for
 * diagonal moves (OrderRects; hosttest proves it); the cursor shielded over source and destination; 16 and 32 bpp
 * only; with a second screen on, only copies wholly on the main one; sampled CPU verification; a log file.
 *
 * MODES (init68k.c reads the keys held at startup): accelerate (none), measure (Option: every call goes to QuickDraw
 * and is timed: the baseline), off (Control: nothing installed). An empty file "R3xx QD Accel Test" in the Extensions
 * folder installs the patch in measure mode even without an R3xx, so QEMU can run the Finder through it.
 *
 * 1.0d2 (d1's run of 2026-11-24: it worked, ~60x per window move, 37 copies
 * verified, but its log had nothing about the depth switches because lines were written only from a later CopyBits).
 * Now: Display Manager notifications (DisplayLib's DMRegisterExtendedNotifyProc, looked up once at install, so a
 * missing library cannot stop the extension loading): nothing is accelerated between "change begins" and "change
 * done"; at "done" the screen is re-derived, logged and the log written at once. The first 8 copies after every
 * screen change are verified (16 after startup), then every 256th (d1: first 32, then every 64th, which cost more than
 * the copies). Statistics lines only when the engine did something new, or every 15 minutes, and none past 1 MB.
 *
 * 1.0b1, the beta for daily use (d2's run of 2026-11-24 met the Phase 2 exit).
 *  - A window dragged partly off the screen is now the engine's. d2 refused every copy whose source rectangle ran past
 *    the source's bounds; QuickDraw itself does not clip the source (MapRects has the BOOT3 references), so the test
 *    is now QuickDraw's own: every clip rectangle's source and destination on the screen. The first copies of this
 *    kind are verified and described.
 *  - Verification: the first 4 copies after startup, the first 2 after every screen change (a change never lowers a
 *    count still due: d2's startup display event cut its 16 to 8), then every 1024th.
 *  - The registers the screen's surface was derived from are read again before every accelerated copy; if anything
 *    rewrote them without a display change (a wake from sleep re-initialises the card), the surface is derived again.
 *  - Statistics at most once a minute for 15 minutes after startup, then every 10 minutes; a log past 256 KB at startup
 *    is kept as QA_LOG_PREV instead of being emptied.
 * 1.0b2: a HARD CAP on the log (no log may grow without end, 10 MB at most). The log and its
 * "(previous)" each stop at 5 MB with a last line saying so; nothing more is written until the next startup.
 * 1.0b3: a copy goes to QuickDraw while R3xx RAVE uses the GPU (GpuInUse; Gestalt 'R3qc').
 * 1.0b4 (the AlBook, PowerBook5,4, Mobility Radeon 9700 under Apple's ATY,Jasper): the screen's GPU address is
 *    MC_FB_LOCATION's start plus its VRAM offset, and CRTC1's scanout is compared in those terms (SurfVerdict). The
 *    MDD's start is 0, so nothing changes there; the AlBook's is 0xB8000000, which 1.0b3 refused. At install the memory
 *    map is checked (MapVerdict: no AGP window over the framebuffer's), and the engine's offsets are read
 *    back whole rather than to 28 bits. hosttest/run.sh runs both machines' measured registers through the code.
 *
 * 1.0b5 (2026-12-22) is 1.0b4 plus the two sleep fixes, nothing else: the code that
 * passed the FW800's run 4 as "1.0b4 sleep fix 2". Get Info shows the number alone, so a build that is staged needs a number
 * of its own.
 *  - "sleep fix 1" (the FW800's run 1, 2026-12-22): nothing is written to
 *    the log while a display change is open (from its "begins", message 4, to its "done", message 2, but at most
 *    kSwitchTicks: a game holds one open until it quits). Mac OS's disk driver stops the hard disk at the end of the sleep
 *    queue, with interrupts on. A sleep begins its display change after that, and up to 1.0b4 message 4 was written to the
 *    log at once: the disk started again (about 3 s on the FW800, in each of four sleeps, against under 0.1 s for the same
 *    write in 30 ordinary changes), and the sleep's own disk step had to stop it a second time, with interrupts off, where
 *    Mac OS waits for the disk without a time limit. In run 1 the FW800 hung in that step.
 *  - "sleep fix 2" (the FW800's run 2, the same day): two things about a wake.
 *    - Until a wake is over, one write of the log takes 1.57 s on the FW800 (FlushVol; from the first event loop on, under
 *      half a second), and there were two in each wake. From the wake's message 0 on ("used in wake before all busses are
 *      awake", Displays.h) the lines wait in RAM, until kWaitAfterTicks (4 s) after its message 2; the next CopyBits after
 *      that writes them, with a line that says so. Both waits end by themselves (30 s after a message 0 without its 2).
 *    - The display change that a sleep begins is open until the wake's message 2, but the 10 s of kSwitchTicks ran out before
 *      that: "never reported done: accelerating again" in each of the six wakes of runs 2 and 3, 1.8 s before the driver was
 *      done (no copy was accelerated in that time). At message 0 the 10 s now start again.
 *
 * 1.0 is 1.0b5's code. TWO SCREENS were added on 2026-12-27, before 1.0 was public (tested with
 * two 20-inch Cinema Displays on the FW800, whose Radeon 9600 has two DVI ports):
 *  - The main screen may be CRTC2's: the display on the card's second connector, alone or with the menu bar on it. Until then
 *    only CRTC1's scanout was compared, so every copy there stayed with QuickDraw. SurfVerdict takes the CRTC that shows the
 *    screen, CRTC1 first, and SurfStill reads that one's registers. On a card with 128 MB that screen lies in the VRAM BAR's
 *    second half, whose byte swapping has bits of its own in the surface's info (AP1): those are checked there.
 *  - With a second screen on (an extended desktop), a copy that lies wholly on the main screen, source and destination, is the
 *    engine's, and one that reaches another screen is QuickDraw's (until then: all of them). The test is in AccelCopy, before
 *    anything is clipped to the main screen: a clip there would leave the other screen's part undrawn. When another screen lies
 *    over the main one, every copy stays QuickDraw's. qtest/ compares the results with QuickDraw's own on two screens, and
 *    shows both mistakes.
 *  - A refused screen is looked at again, once a second at most. Until then one whose registers changed behind it and did not
 *    fit (a game's page flips at the desktop's own size) stayed refused until the next display change. (Never seen: 0 drifts
 *    in every kept log.)
 *
 * SAFETY. Not at task level, re-entered, or any check fails: the original CopyBits. Every rectangle is checked to lie
 * on the screen before it is sent. Every engine wait is bounded (kTimeoutUs); a timeout logs RBBM_STATUS decoded,
 * resets the engine without the CP (HI|E2, radeonfb's R300 path) and turns acceleration off for the session. Before
 * returning: engine idle, destination cache flushed, HDP read buffer invalidated. Logging only at task level and only
 * while the File Manager is not busy.
 */
#include <MacTypes.h>
#include <MacMemory.h>
#include <Quickdraw.h>
#include <Patches.h>
#include <MixedMode.h>
#include <Gestalt.h>
#include <Files.h>
#include <Folders.h>
#include <Script.h>
#include <Events.h>
#include <OSUtils.h>
#include <DateTimeUtils.h>
#include <NameRegistry.h>
#include <DriverServices.h>
#include <LowMem.h>
#include <CodeFragments.h>
#include <Displays.h>
#include <stdarg.h>

#define QA_NAME     "ATI R3xx 2D Accelerator"   /* build.sh checks: the file's name, and init68k.c's copy of it */
#define QA_VER      "1.0"           /* 1.0b5's code under the three cards' 1.0 (2026-12-25), and two screens */
#define QA_LOG      "ATI R3xx 2D Log"           /* build.sh checks: init68k.c's copy of it */
#define QA_LOG_PREV "ATI R3xx 2D Log (previous)"    /* at most 31 characters, or the log could not be kept */
#define QA_TEST     "R3xx QD Accel Test"
#define QA_CAPTEST  "R3xx QD Accel Cap Test"

enum { kModeAccel = 0, kModeMeasure = 1, kModeOff = 2 };

#define kTimeoutUs      250000UL
#define kSummaryEarly   54000UL                 /* for the first 15 minutes after startup ... */
#define kSummaryTicks   3600UL                  /* ... a statistics line at most once a minute, when the engine did more, */
#define kSummaryLater   36000UL                 /* ... then at most every 10 minutes ... */
#define kSummaryIdle    216000UL                /* ... or every hour while other calls happen */
#define kFlushTicks     60UL                    /* pending event lines are written at most once a second */
#define kSwitchTicks    600UL                   /* a display change that never reports "done" is forgotten after 10 s */
#define kLogCap         8192                    /* RAM between writes */
#define kLogMaxEOF      262144L                 /* a log larger than this at startup is kept as QA_LOG_PREV; a new one starts */
#define kLogStatsEOF    1048576L                /* past this, no more statistics lines until the next startup */
#define kLogFileCap     5242880L                /* HARD CAP per file: the log and its "(previous)" stay within 10 MB */
#define kLogFullRoom    256                     /* kept under the cap for the line that says the file is full */
#define kLogTestCap     1024L                   /* the cap with "R3xx QD Accel Cap Test" in Extensions (QEMU proves it) */
#define kRowMax         8192                    /* the widest screen row handled, bytes */
#define kVerifyStart    4                       /* verify the first 4 accelerated copies after startup ... */
#define kVerifyChange   2                       /* ... the first 2 after every screen change ... */
#define kVerifyEvery    1024                    /* ... and every 1024th otherwise; */
#define kVerifyEdge     4                       /* also the first 4 whose source rectangle runs past the screen's edge, */
#define kVerifyEdgeChange 2                     /* and the first 2 of those after every screen change */
#define kVerifyRows     32                      /* rows sampled per verified copy */
#define kDetailStart    4                       /* accelerated copies described in the log after startup ... */
#define kDetailChange   2                       /* ... and after every screen change */
#define kEdgeDetail     3                       /* copies whose source runs past the screen's edge, described */
#define kWhyDetail      3                       /* fallbacks described per reason */
#define kDriftDetail    4                       /* registers changed behind the screen: described per screen change (all counted) */
#define kRetryTicks     60UL                    /* a refused screen is looked at again at most once a second */

#define TRAP_COPYBITS   0xA8EC
#define uppCopyBitsProcInfo 0x0003BFC0UL        /* pascal void (BitMap*, BitMap*, Rect*, Rect*, short, RgnHandle) */


/* ---- no libc (-nostdlib): what the compiler may call, and the little this file needs ------------------------------- */

void *memset(void *d, int c, __SIZE_TYPE__ n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, __SIZE_TYPE__ n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++;
    return d;
}

static int StrLen(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int MemEq(const UInt8 *a, const UInt8 *b, int n)
{
    while (n--) if (*a++ != *b++) return 0;
    return 1;
}

static void C2P(const char *c, unsigned char *p)
{
    int n = 0;
    while (c[n] && n < 255) { p[n + 1] = (unsigned char)c[n]; n++; }
    p[0] = (unsigned char)n;
}

/* The formatter of the Gamma Fix, an earlier extension of mine (gamma_fix.c GfVFmt, host-tested there against snprintf), verbatim
 * but for its name and StrLen. %s %c %d %u %x %X, flag 0, width, l. */
static int PutC(char *o, int cap, int n, char c)
{
    if (n < cap - 1) { o[n] = c; return n + 1; }
    return n;
}

static int QaVFmt(char *o, int cap, const char *f, va_list ap)
{
    int n = 0;
    if (cap <= 0) return 0;
    while (*f) {
        char c = *f++, tmp[12];
        Boolean zero = false, lng = false;
        int width = 0, k = 0, pad;
        if (c != '%') { n = PutC(o, cap, n, c); continue; }
        if (*f == '0') { zero = true; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == 'l') { lng = true; f++; }
        c = *f;
        if (c) f++;
        switch (c) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            pad = width - StrLen(s);
            while (pad-- > 0) n = PutC(o, cap, n, ' ');
            while (*s) n = PutC(o, cap, n, *s++);
            break;
        }
        case 'c':
            n = PutC(o, cap, n, (char)va_arg(ap, int));
            break;
        case 'd': case 'u': case 'X': case 'x': {
            unsigned long v;
            Boolean neg = false;
            unsigned base = (c == 'X' || c == 'x') ? 16 : 10;
            if (c == 'd') {
                long sv = lng ? va_arg(ap, long) : (long)va_arg(ap, int);
                if (sv < 0) { neg = true; v = (unsigned long)(-(sv + 1)) + 1; } else v = (unsigned long)sv;
            } else {
                v = lng ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
            }
            do {
                unsigned d = (unsigned)(v % base);
                tmp[k++] = (char)(d < 10 ? '0' + d : (c == 'X' ? 'A' : 'a') + d - 10);
                v /= base;
            } while (v && k < (int)sizeof(tmp));
            pad = width - k - (neg ? 1 : 0);
            if (!zero) while (pad-- > 0) n = PutC(o, cap, n, ' ');
            if (neg) n = PutC(o, cap, n, '-');
            if (zero) while (pad-- > 0) n = PutC(o, cap, n, '0');
            while (k) n = PutC(o, cap, n, tmp[--k]);
            break;
        }
        case '%':
            n = PutC(o, cap, n, '%');
            break;
        default:
            n = PutC(o, cap, n, '?');
            break;
        }
    }
    o[n] = 0;
    return n;
}

static int QaFmt(char *o, int cap, const char *f, ...)
{
    va_list ap;
    int n;
    va_start(ap, f);
    n = QaVFmt(o, cap, f, ap);
    va_end(ap);
    return n;
}


/* ---- time ---------------------------------------------------------------------------------------------------------- */

/* Microseconds since t0 (Driver Services: a positive Duration is milliseconds, a negative one microseconds). */
static UInt32 ElapsedUs(AbsoluteTime t0)
{
    Duration d = AbsoluteDeltaToDuration(UpTime(), t0);
    return d < 0 ? (UInt32)(-d) : (UInt32)d * 1000UL;
}


/* ---- statistics (Gestalt 'R3qa' returns their address) ------------------------------------------------------------- */

enum { kWhyMode, kWhyNotScreen, kWhyScaled, kWhyOutside, kWhyColors, kWhyPort, kWhySurface, kWhyDepth, kWhyScreens,
       kWhyComplex, kWhyMemory, kWhySwitching, kWhyCount };
static const char *const kWhyName[kWhyCount] = { "mode", "not-screen", "scaled", "outside", "colours", "port",
    "surface", "depth", "screens", "complex", "memory", "switching" };

typedef struct {
    UInt32 magic, version, mode, disabled;
    UInt32 calls, gpuCalls, gpuRects, gpuKpx, gpuUs;                 /* accelerated: copies, rectangles, Kpixels, us */
    UInt32 qdToScr, qdToScrUs, qdFromScr, qdFromScrUs, qdOther, qdOtherUs;   /* QuickDraw's own time, by kind */
    UInt32 why[kWhyCount], whyLevel, whyBusy, whyOff;               /* why a call went to QuickDraw */
    UInt32 timeouts, resets, gateFails, surfaceChanges;
    UInt32 verified, verifyBad;
    UInt32 logDeferred, logDropped, logFails;
    UInt32 oldTrap, myUPP, trapAfterSet;
    UInt32 dmCalls, dmChanges;                                       /* Display Manager notifications; changes done */
    UInt32 edgeCopies, edgeVerified, drifts;     /* 1.0b1 (version 3): accelerated copies whose source rectangle ran
                                                    past the source's bounds, how many were verified; re-derives after
                                                    the card's registers changed without a display change */
    UInt32 whyGpu;                               /* 1.0b3 (version 4): copies left to QuickDraw because the GPU was
                                                    in use (the CP's queue on, or the engine busy: GpuInUse) */
} QAStats;

static QAStats gS;
static long gMode = kModeAccel;
static volatile int gBusy = 0;
static Boolean gEngine = false;                 /* the engine was brought up (accelerate mode, R3xx present) */
static Boolean gHaveGPU = false;                /* an R3xx was found: its registers may be read */
static UInt32 gPxRem = 0;
static volatile Boolean gSwitching = false;     /* between "a display change begins" and "change done" */
static UInt32 gSwitchTick = 0;
static UInt32 gVerifyLeft = 0, gDetailLeft = 0; /* copies still to verify / to describe since the last screen change */
static UInt32 gEdgeVerifyLeft = 0;              /* copies with a source past the screen's edge still to verify */


/* ---- the log: buffered; written only at task level while the File Manager is idle (the Gamma Fix's way) ---------- */
/* HARD CAP (2026-11-24: no log may grow without end; 10 MB at most). The log and its "(previous)"
 * each stop at kLogFileCap, 5 MB, so the two together never pass 10 MB. Lines go in whole; the last one written says
 * the file is full, and nothing more goes into it until the next startup (the statistics stay readable through
 * Gestalt 'R3qa'). At startup a file over the cap, which no capped build can have written, is emptied or deleted. */

static char    gLogBuf[kLogCap];
static long    gLogLen = 0;
static Boolean gLogLoc = false;
static short   gLogVRef = 0;
static long    gLogDir = 0;
static Str255  gLogName;
static UInt32  gSeq = 0, gT0 = 0, gLastFlush = 0;
static OSErr   gLogErr = noErr;
static long    gLogEOF = 0;                     /* the file's size after the last write */
static long    gLogCapNow = kLogFileCap;        /* kLogFileCap; kLogTestCap with the cap test file (QEMU only) */
static Boolean gLogFull = false;                /* the file reached its cap: nothing more is written this session */
static volatile short *gFSBusy = NULL;          /* low memory FSBusy (0x0360; no accessor exists), set at install */

static short FSBusyNow(void)
{
    return gFSBusy ? *gFSBusy : 0;
}

static Boolean LogSafe(void)
{
    return CurrentExecutionLevel() == kTaskLevel && FSBusyNow() == 0;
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

/* HOSTTEST-BEGIN logwait */
/* The log's wait in a wake ("sleep fix 2"; the same text in gamma_fix.c and r3qa.c, a host test checks
 * both). A wake's message 0 starts it and the message 2 after it starts it again, shorter. No other message touches it, a
 * second message 2 included, and each has its own end: a message that never comes, or changes one after the other, cannot
 * keep the lines for good. */
enum { kWaitNone = 0, kWaitWake = 1, kWaitAfter = 2 };
enum { kWaitWakeTicks = 30 * 60, kWaitAfterTicks = 4 * 60 };
enum { kWaitMsgWake = 0, kWaitMsgDone = 2 };         /* Displays.h's numbers, checked at compile time below */

/* Does this Display Manager message start the wait (again)? */
static Boolean WaitStarts(short msg, UInt8 wait)
{
    return msg == kWaitMsgWake || (msg == kWaitMsgDone && wait == kWaitWake);
}

/* Is it over, this many ticks after the message that started it? */
static Boolean WaitOver(UInt8 wait, UInt32 ticks)
{
    if (wait == kWaitWake) return ticks >= kWaitWakeTicks;
    if (wait == kWaitAfter) return ticks >= kWaitAfterTicks;
    return true;
}
/* HOSTTEST-END logwait */
typedef char LogWaitNumbersMatchDisplaysH[((int)kWaitMsgWake == (int)kDMNotifyRequestConnectionProbe &&
                                           (int)kWaitMsgDone == (int)kDMNotifyEvent) ? 1 : -1];

static UInt8  gLogWait = kWaitNone;             /* kWaitWake or kWaitAfter: the lines wait for the end of a wake */
static UInt32 gLogWaitTick = 0;                 /* TickCount at the message that started the wait */

static int LogHead(char *o, int cap)
{
    unsigned long secs = 0, t = (unsigned long)(TickCount() - gT0);
    DateTimeRec dt;
    GetDateTime(&secs);
    SecondsToDate(secs, &dt);
    return QaFmt(o, cap, "[%lu] %02d:%02d:%02d +%lu.%02lu ", (unsigned long)++gSeq, (int)dt.hour, (int)dt.minute,
                 (int)dt.second, t / 60, (t % 60) * 100 / 60);
}

static void LogF(const char *fmt, ...);

static void LogFlush(void)
{
    FSSpec sp;
    short ref;
    long n, eof = 0;
    OSErr e;

    if (gLogLen == 0) return;
    if (!gLogLoc || gLogFull) { gLogLen = 0; return; }
    if (gSwitching && TickCount() - gSwitchTick < kSwitchTicks) return;     /* maybe a sleep, its disk stopped: "sleep fix 1" */
    if (!WaitOver(gLogWait, TickCount() - gLogWaitTick)) return;            /* a wake: "sleep fix 2" */
    if (!LogSafe()) { gS.logDeferred++; return; }
    if (gLogWait) {
        gLogWait = kWaitNone;                   /* (first, so that this line cannot start the wait over) */
        LogF("log: the lines since the wake's message 0 waited in memory and are written now");
    }
    e = FSMakeFSSpec(gLogVRef, gLogDir, gLogName, &sp);
    if (e == fnfErr) e = FSpCreate(&sp, 'ttxt', 'TEXT', smSystemScript);
    if (e == noErr) {
        e = FSpOpenDF(&sp, fsRdWrPerm, &ref);
        if (e == noErr) {
            e = GetEOF(ref, &eof);
            if (e == noErr) e = SetFPos(ref, fsFromLEOF, 0);
            if (e == noErr) {
                n = LogFit(gLogBuf, gLogLen, eof, gLogCapNow - kLogFullRoom);
                if (n > 0) e = FSWrite(ref, &n, gLogBuf);
                if (e == noErr && n < gLogLen) {        /* the rest would pass the cap: one last line, then stop */
                    char note[kLogFullRoom];
                    long m, i;
                    for (i = n; i < gLogLen; i++)
                        if (gLogBuf[i] == '\r') gS.logDropped++;
                    m = LogHead(note, kLogFullRoom - 1);
                    m += QaFmt(note + m, (int)(kLogFullRoom - 1 - m), "LOG FULL: this file has reached its cap of %ld "
                               "bytes (with \"%s\", %ld at most); nothing more is written to it until the next startup",
                               gLogCapNow, QA_LOG_PREV, 2 * gLogCapNow);
                    note[m++] = '\r';
                    gLogFull = true;
                    if (eof + n + m <= gLogCapNow) e = FSWrite(ref, &m, note);
                }
            }
            (void)GetEOF(ref, &gLogEOF);
            (void)FSClose(ref);
            (void)FlushVol(NULL, gLogVRef);
        }
    }
    if (e != noErr) { gS.logFails++; gLogErr = e; }
    gLogLen = 0;
    gLastFlush = TickCount();
}

static void LogF(const char *fmt, ...)
{
    char line[480];
    int n;
    va_list ap;

    if (gLogFull) { gS.logDropped++; return; }
    n = LogHead(line, (int)sizeof(line) - 1);
    va_start(ap, fmt);
    n += QaVFmt(line + n, (int)sizeof(line) - 1 - n, fmt, ap);
    va_end(ap);
    line[n++] = '\r';
    if (gLogLen + n > kLogCap) LogFlush();
    if (gLogFull || gLogLen + n > kLogCap) { gS.logDropped++; return; }
    memcpy(gLogBuf + gLogLen, line, (__SIZE_TYPE__)n);
    gLogLen += n;
}

static long    gPrevEOF = 0;                    /* the log's size at startup, when it was set aside (R3QA_Install logs it) */
static OSErr   gPrevErr = noErr;                /* how setting it aside went */
static Boolean gPrevOver = false;               /* it was over the cap: emptied, not kept */
static long    gOldPrevEOF = 0;                 /* a "(previous)" over the cap, found at startup and deleted */
static OSErr   gOldPrevErr = noErr;

/* At startup (task level, before anything is patched). A "(previous)" over the cap cannot have come from a capped
 * build's rotation: it is deleted. A log past kLogMaxEOF is kept as QA_LOG_PREV, replacing an older one, and a new log
 * starts with this startup; one that cannot be renamed, or is itself over the cap, is emptied instead. */
static void LogOpen(void)
{
    FSSpec sp, prev;
    short ref;
    long eof = 0;
    Str255 prevName;
    OSErr e = noErr;

    C2P(QA_LOG, gLogName);
    C2P(QA_LOG_PREV, prevName);
    if (FindFolder(kOnSystemDisk, kSystemFolderType, kDontCreateFolder, &gLogVRef, &gLogDir) != noErr) return;
    gLogLoc = true;
    if (FSMakeFSSpec(gLogVRef, gLogDir, prevName, &prev) == noErr && FSpOpenDF(&prev, fsRdPerm, &ref) == noErr) {
        if (GetEOF(ref, &eof) != noErr) eof = 0;
        (void)FSClose(ref);
        if (eof > kLogFileCap) {
            gOldPrevEOF = eof;
            gOldPrevErr = FSpDelete(&prev);
        }
    }
    eof = 0;
    if (FSMakeFSSpec(gLogVRef, gLogDir, gLogName, &sp) != noErr || FSpOpenDF(&sp, fsRdPerm, &ref) != noErr) return;
    if (GetEOF(ref, &eof) != noErr) eof = 0;
    (void)FSClose(ref);
    gLogEOF = eof;
    if (eof <= kLogMaxEOF) return;
    gPrevEOF = eof;
    gLogEOF = 0;
    gPrevOver = eof > kLogFileCap;
    if (!gPrevOver) {
        e = FSMakeFSSpec(gLogVRef, gLogDir, prevName, &prev);
        if (e == noErr) e = FSpDelete(&prev);
        else if (e == fnfErr) e = noErr;
        if (e == noErr) e = FSpRename(&sp, prevName);
    }
    if (gPrevOver || e != noErr) {
        OSErr t = FSpOpenDF(&sp, fsRdWrPerm, &ref);
        if (t == noErr) {
            t = SetEOF(ref, 0);
            (void)FSClose(ref);
        }
        if (gPrevOver) e = t;
        if (t != noErr) gLogEOF = eof;          /* still that size: the first flush then finds no room and stops */
    }
    gPrevErr = e;
}


/* ---- the GPU: the Name Registry, then registers through BAR2 (from R3xx Engine Test v3) ---------------------------- */

static volatile UInt8 *gMMIO = NULL;            /* BAR2 (0x18) logical */
static UInt32 gVramLog = 0, gVramSize = 0, gDevice = 0;

static UInt32 BE32(const UInt8 *p)
{
    return ((UInt32)p[0] << 24) | ((UInt32)p[1] << 16) | ((UInt32)p[2] << 8) | (UInt32)p[3];
}

static Boolean IsR3xx(UInt32 dev)
{
    return (dev >= 0x4144 && dev <= 0x4157) || (dev >= 0x4E44 && dev <= 0x4E57);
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

/* The first ATI display controller (vendor 0x1002, class 0x03) with its BARs' logical addresses (AAPL,address). */
static Boolean FindGPU(void)
{
    RegEntryIter cookie;
    RegEntryID e;
    Boolean done = false, found = false;
    OSStatus err;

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
                    if (reg == 0x18) gMMIO = (volatile UInt8 *)al[i];
                    if (reg == 0x10) { gVramLog = al[i]; gVramSize = BE32(aa + 20 * i + 16); }
                }
                gDevice = dev;
                found = true;
            }
        }
        RegistryEntryIDDispose(&e);
    }
    RegistryEntryIterateDispose(&cookie);
    return found && gMMIO != NULL && gVramLog != 0 && gVramSize != 0;
}

/* registers (r3xx_2d_display_registers.md; every one used by R3xx Engine Test v3 on this card) */
#define R_RBBM_SOFT_RESET     0x00F0
#define R_CONFIG_APER_SIZE    0x0108            /* the size of each of the VRAM BAR's two apertures: 64 MB on all three cards */
#define R_HOST_PATH_CNTL      0x0130
#define R_MC_FB_LOCATION      0x0148
#define R_MC_AGP_LOCATION     0x014C            /* 1.0b4: read for the memory-map check (MapVerdict) */
#define R_CRTC_GEN_CNTL       0x0050            /* bit 25: CRTC1 is on */
#define R_CRTC2_GEN_CNTL      0x03F8            /* bit 25: CRTC2 is on */
#define R_CRTC_OFFSET         0x0224            /* these three are CRTC1's; CRTC2's are kCrtc2 further up */
#define R_CRTC_OFFSET_CNTL    0x0228
#define R_DISPLAY_BASE_ADDR   0x023C
#define kCrtc2                0x0100UL
#define R_RBBM_STATUS         0x0E40
#define R_DST_OFFSET          0x1404
#define R_DST_PITCH           0x1408
#define R_SRC_OFFSET          0x15AC
#define R_SRC_PITCH           0x15B0
#define R_SRC_PITCH_OFFSET    0x1428
#define R_DST_PITCH_OFFSET    0x142C
#define R_SRC_Y_X             0x1434
#define R_DST_Y_X             0x1438
#define R_DST_HEIGHT_WIDTH    0x143C
#define R_DP_GUI_MASTER_CNTL  0x146C
#define R_AUX_SC_CNTL         0x1660
#define R_DP_CNTL             0x16C0
#define R_DP_DATATYPE         0x16C4
#define R_DP_WRITE_MSK        0x16CC
#define R_DEFAULT_SC_BOTTOM_RIGHT 0x16E8
#define R_SC_TOP_LEFT         0x16EC
#define R_SC_BOTTOM_RIGHT     0x16F0
#define R_DSTCACHE_CTLSTAT    0x1714
#define R_WAIT_UNTIL          0x1720
#define R_RB2D_DSTCACHE_MODE  0x3428

#define GMC_SRC_PO_CNTL       (1UL << 0)
#define GMC_DST_PO_CNTL       (1UL << 1)
#define GMC_BRUSH_NONE        (15UL << 4)
#define GMC_DST_TYPE(t)       ((UInt32)(t) << 8)
#define GMC_SRC_COLOR         (3UL << 12)
#define GMC_ROP3(r)           ((UInt32)(r) << 16)
#define GMC_SRC_MEMORY        (2UL << 24)
#define GMC_CLR_CMP_CNTL_DIS  (1UL << 28)
#define GMC_WR_MSK_DIS        (1UL << 30)
#define DP_HOST_BIG_ENDIAN_EN (1UL << 29)
#define RBBM_GUI_ACTIVE       0x80000000UL
#define R_CP_CSQ_CNTL         0x0740            /* bits 28-31: the CP's queue mode; 0 = both queues off */
#define DC_BUSY               0x80000000UL
#define DC_FLUSH_ALL          0x0000000FUL
#define DSTCACHE_MODE_BITS    0x00020100UL     /* AUTOFLUSH (8) | DC_DISABLE_IGNORE_PE (17), DRM's R300 init */

#ifdef QA_HARNESS
static UInt32 RR(UInt32 off);                   /* qtest/qa_unit.c's card in software: never in a build that leaves this Mac */
static void WR(UInt32 off, UInt32 v);
#else
static UInt32 RR(UInt32 off)
{
    UInt32 v;
    __asm__ volatile("lwbrx %0,%1,%2\n\teieio" : "=r"(v) : "b"(gMMIO), "r"(off) : "memory");
    return v;
}

static void WR(UInt32 off, UInt32 v)
{
    __asm__ volatile("stwbrx %0,%1,%2\n\teieio" : : "r"(v), "b"(gMMIO), "r"(off) : "memory");
}
#endif

static void DecodeRBBM(UInt32 v, char *o, int max)
{
    QaFmt(o, max, "FIFO free %lu, CP_CMDSTRM %lu E2 %lu RB2D %lu RB3D %lu, GUI_ACTIVE %lu", (unsigned long)(v & 0x7F),
          (unsigned long)((v >> 16) & 1), (unsigned long)((v >> 17) & 1), (unsigned long)((v >> 18) & 1),
          (unsigned long)((v >> 19) & 1), (unsigned long)((v >> 31) & 1));
}

static Boolean WaitFifo(int n)
{
    AbsoluteTime t0 = UpTime();
    for (;;) {
        if ((int)(RR(R_RBBM_STATUS) & 0x7F) >= n) return true;
        if (ElapsedUs(t0) > kTimeoutUs) return false;
    }
}

static Boolean WaitIdle(void)
{
    AbsoluteTime t0 = UpTime();
    if (!WaitFifo(64)) return false;
    for (;;) {
        if (!(RR(R_RBBM_STATUS) & RBBM_GUI_ACTIVE)) return true;
        if (ElapsedUs(t0) > kTimeoutUs) return false;
    }
}

/* DRM's R300 fence: invalidate the host path's read buffer, so the CPU's next VRAM reads see what the engine wrote. */
static void HdpInvalidate(void)
{
    UInt32 hp = RR(R_HOST_PATH_CNTL);
    WR(R_HOST_PATH_CNTL, hp | (1UL << 27));
    (void)RR(R_HOST_PATH_CNTL);
    WR(R_HOST_PATH_CNTL, hp);
    (void)RR(R_HOST_PATH_CNTL);
}

/* After the last copy: idle, destination cache flushed (BUSY polled, only while idle), HDP read buffer invalidated. */
static Boolean Finish(void)
{
    AbsoluteTime t0;
    if (!WaitIdle()) return false;
    WR(R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
    if (!WaitIdle()) return false;
    t0 = UpTime();
    while (RR(R_DSTCACHE_CTLSTAT) & DC_BUSY)
        if (ElapsedUs(t0) > kTimeoutUs) return false;
    HdpInvalidate();
    return true;
}

/* The R300's engine reset in the order that X.Org's RADEONEngineReset (MIT) and Linux's radeonfb have it, without the CP
 * (DRM r300.c: resetting it can hard-lock the machine) and without the MCLK force: HI | E2, destination-cache bit 17, an HDP
 * soft reset. Acceleration is off afterwards. */
static Boolean Fail(const char *where)
{
    UInt32 st = RR(R_RBBM_STATUS), soft, hp, mode;
    char o[160];
    DecodeRBBM(st, o, (int)sizeof(o));
    LogF("TIMEOUT (%lu us) %s: RBBM_STATUS 0x%08lX (%s); resetting the engine (HI|E2, never the CP); acceleration OFF",
         (unsigned long)kTimeoutUs, where, (unsigned long)st, o);
    soft = RR(R_RBBM_SOFT_RESET);
    hp = RR(R_HOST_PATH_CNTL);
    WR(R_RBBM_SOFT_RESET, soft | 0x22UL);
    (void)RR(R_RBBM_SOFT_RESET);
    WR(R_RBBM_SOFT_RESET, 0);
    mode = RR(R_RB2D_DSTCACHE_MODE);
    WR(R_RB2D_DSTCACHE_MODE, mode | (1UL << 17));
    WR(R_HOST_PATH_CNTL, hp | (1UL << 26));
    (void)RR(R_HOST_PATH_CNTL);
    WR(R_HOST_PATH_CNTL, hp);
    st = RR(R_RBBM_STATUS);
    DecodeRBBM(st, o, (int)sizeof(o));
    LogF("  after the reset: RBBM_STATUS 0x%08lX (%s)", (unsigned long)st, o);
    gS.timeouts++;
    gS.resets++;
    gS.disabled = 1;
    return false;
}

/* The 2D engine as R3xx Engine Test v3 left it working: no soft reset (measured idle and untouched at startup),
 * destination-cache mode, host data little-endian, scissors open, write mask all ones. */
static Boolean EngineInit(void)
{
    UInt32 st = RR(R_RBBM_STATUS), mode, dt;
    char o[160];

    DecodeRBBM(st, o, (int)sizeof(o));
    LogF("engine at startup: RBBM_STATUS 0x%08lX (%s), RB2D_DSTCACHE_MODE 0x%08lX, DP_GUI_MASTER_CNTL 0x%08lX",
         (unsigned long)st, o, (unsigned long)RR(R_RB2D_DSTCACHE_MODE), (unsigned long)RR(R_DP_GUI_MASTER_CNTL));
    if (st & RBBM_GUI_ACTIVE) { LogF("the engine is BUSY at startup: something else uses it; not accelerating"); return false; }
    if (!WaitIdle()) { LogF("the engine did not go idle; not accelerating"); return false; }
    mode = RR(R_RB2D_DSTCACHE_MODE);
    dt = RR(R_DP_DATATYPE) & ~DP_HOST_BIG_ENDIAN_EN;
    if (!WaitFifo(8)) { LogF("no FIFO room; not accelerating"); return false; }
    WR(R_RB2D_DSTCACHE_MODE, mode | DSTCACHE_MODE_BITS);
    WR(R_DP_DATATYPE, dt);
    WR(R_SC_TOP_LEFT, 0);
    WR(R_SC_BOTTOM_RIGHT, 0x1FFF1FFFUL);
    WR(R_DEFAULT_SC_BOTTOM_RIGHT, 0x1FFF1FFFUL);
    WR(R_AUX_SC_CNTL, 0);
    WR(R_DP_WRITE_MSK, 0xFFFFFFFFUL);
    if (!WaitIdle()) { LogF("the engine did not go idle after init; not accelerating"); return false; }
    LogF("engine initialised: RB2D_DSTCACHE_MODE 0x%08lX, DEFAULT_SC_BOTTOM_RIGHT 0x%08lX, DP_DATATYPE 0x%08lX",
         (unsigned long)RR(R_RB2D_DSTCACHE_MODE), (unsigned long)RR(R_DEFAULT_SC_BOTTOM_RIGHT),
         (unsigned long)RR(R_DP_DATATYPE));
    return true;
}


/* ---- the screen as an engine surface (R3xx Engine Test v3's preflight, re-derived whenever the screen changes) ------ */

typedef struct {
    Ptr    base;                    /* the main GDevice's pixmap, as last derived */
    UInt32 rowBytes;
    int    bpp, cpp, width, height;
    int    ok, tiled, type;
    UInt32 gpu, po;                 /* GPU address of pixel (0,0); the engine's pitch/offset */
    int    sn;                      /* the registers the verdict rests on (SurfStill reads them again): SURFACEn ... */
    UInt32 slo, shi, sinfo;         /* ... its start, end and info; */
    int    crtc;                    /* the CRTC that shows the screen, 1 or 2 (0: neither, never accelerated), ... */
    UInt32 crtcTile, scan, mcfb;    /* ... its MACRO_TILE_EN and its scanout address; MC_FB_LOCATION */
    UInt32 tick;                    /* TickCount then: a refused screen is looked at again (EnsureSurface) */
} QASurf;

static QASurf gSurf;

/* HOSTTEST-BEGIN surf */
/* ---- the screen's verdict from what SurfDerive read (hosttest/run.sh compiles this region on the Mac too, and runs it
 * on the registers R3xx Info measured on the MDD's Radeon 9600 and on the AlBook's Mobility Radeon 9700) ------------ */

typedef struct {
    UInt32 base, rowBytes;          /* the main GDevice's pixmap */
    int    bpp, height;
    UInt32 vramLog, vramSize;       /* the VRAM BAR's logical address and size */
    UInt32 aper;                    /* CONFIG_APER_SIZE: where the BAR's second aperture begins (0: not known) */
    UInt32 scan;                    /* CRTC1's scanout, a GPU address: DISPLAY_BASE_ADDR + CRTC_OFFSET */
    UInt32 scan2;                   /* CRTC2's */
    UInt32 mcfb;                    /* MC_FB_LOCATION */
    UInt32 crtcTile, crtcTile2;     /* each one's CRTC_OFFSET_CNTL's MACRO_TILE_EN */
    int    on2;                     /* CRTC2 is on: only then its scanout counts (after a display is gone the old one may stay) */
    int    sn;                      /* the SURFACEn that starts at the screen's VRAM offset, -1 for none ... */
    UInt32 slo, shi, sinfo;         /* ... its start, end and info */
} QASurfIn;

typedef struct {
    const char *why;                /* NULL: the engine may copy on this screen */
    UInt32 off, gpu, po;            /* the screen's VRAM offset, its GPU address, the engine's pitch/offset */
    int    tile, swap;
    int    crtc;                    /* the CRTC that shows the screen, 1 or 2; 0: neither */
} QASurfOut;

static UInt32 PitchOffset(UInt32 gpu, UInt32 pitch) { return ((pitch / 64) << 22) | (gpu >> 10); }

/* 1.0b4: the GPU addresses VRAM from MC_FB_LOCATION's start, so the screen's GPU address is that start plus its VRAM
 * offset, and CRTC1's scanout (a GPU address) is compared in the same terms. The MDD's firmware puts the start at 0,
 * so through 1.0b3 the offset served as the address and any other start was refused. The AlBook's (PowerBook5,4)
 * puts it at 0xB8000000, its VRAM BAR's bus address (R3xx Info, a probe of mine, 2026-12-08). radeonfb's engine
 * init does the same: every pitch/offset carries fb_local_base = MC_FB_LOCATION << 16 (DESIGN.md, 1.0b4).
 *
 * Two screens (2026-12-27): the main screen is CRTC1's or CRTC2's. Mirrored displays show one picture, so there both match
 * and CRTC1 is taken. ATI's drivers give the second head memory of its own: from 64 MB on the MDD's 9600, 32 MB on the
 * AlBook, 16 MB on the iBook. On the 9600 that is the BAR's second aperture (CONFIG_APER_SIZE is 64 MB on all three, with
 * HDP_APER_CNTL set, so the two lie end to end), and the CPU's accesses there are swapped by the info's AP1 bits (22-23)
 * instead of AP0's (20-21). */
static void SurfVerdict(const QASurfIn *in, QASurfOut *o)
{
    UInt32 rb = in->rowBytes, mcStart = (in->mcfb & 0xFFFFUL) << 16, mcTop = (in->mcfb & 0xFFFF0000UL) | 0xFFFFUL;

    o->why = NULL;
    o->off = in->base - in->vramLog;
    o->gpu = mcStart + o->off;
    o->tile = (int)((in->sinfo >> 16) & 0xF);
    o->swap = (int)((in->sinfo >> (in->aper != 0 && o->off >= in->aper ? 22 : 20)) & 3);
    o->crtc = in->scan - mcStart == o->off ? 1 : in->on2 && in->scan2 - mcStart == o->off ? 2 : 0;
    if (in->base < in->vramLog || o->off >= in->vramSize) o->why = "the screen is not in this card's VRAM";
    else if (in->bpp == 8) o->why = "8 bpp is not accelerated (never measured on this card)";
    else if (in->bpp != 16 && in->bpp != 32) o->why = "not 16 or 32 bpp";
    else if (o->off & 0x3FF) o->why = "the screen's VRAM offset is not 1 KB aligned";
    else if (mcTop < mcStart) o->why = "MC_FB_LOCATION's top is below its start";
    else if (o->crtc == 0) o->why = "neither CRTC shows the screen";
    else if (in->sn < 0) o->why = "no SURFACEn starts at the screen";
    else if (o->tile != 0 && o->tile != 1) o->why = "the surface's tile field is neither none nor colour macro";
    else if ((int)(o->crtc == 2 ? in->crtcTile2 : in->crtcTile) != o->tile)
        o->why = "the CRTC's MACRO_TILE_EN and the surface disagree";
    else if ((in->sinfo & 0xFFF) * 8 != rb) o->why = "the surface's pitch is not rowBytes";
    else if (o->swap != (in->bpp == 32 ? 2 : 1)) o->why = "the surface does not swap in pixel-sized units";
    else if (rb % (o->tile ? 256 : 64) != 0 || rb / 64 > 255 || rb > kRowMax) o->why = "rowBytes is not a usable pitch";
    else if (in->height <= 0 || in->shi + 1 < in->slo + rb * (UInt32)in->height)
        o->why = "the surface does not cover the whole screen";
    else if (o->off > mcTop - mcStart || rb * (UInt32)in->height - 1 > mcTop - mcStart - o->off)
        o->why = "the screen runs past MC_FB_LOCATION's top";
    o->po = PitchOffset(o->gpu, rb) | (o->tile == 1 ? (1UL << 30) : 0);
}

/* 1.0b4: the memory map the engine runs on. MC_FB_LOCATION must be a range, and an AGP window must not
 * overlap it (radeonfb: the map some firmware leaves "tends to cause lockups when enabling the engine"). A window
 * whose top is below its start is off. Both measured maps pass: FB 0x00000000-0x07FFFFFF on the MDD and
 * 0xB8000000-0xBFFFFFFF on the AlBook, AGP 0xE0000000-0xFFFFFFFF on both. */
static const char *MapVerdict(UInt32 mcfb, UInt32 agp)
{
    UInt32 fbLo = (mcfb & 0xFFFFUL) << 16, fbHi = (mcfb & 0xFFFF0000UL) | 0xFFFFUL;
    UInt32 agLo = (agp & 0xFFFFUL) << 16, agHi = (agp & 0xFFFF0000UL) | 0xFFFFUL;

    if (fbHi < fbLo) return "MC_FB_LOCATION's top is below its start";
    if (agHi >= agLo && agLo <= fbHi && fbLo <= agHi) return "the AGP window overlaps the framebuffer's (radeonfb's lockup map)";
    return NULL;
}
/* HOSTTEST-END surf */

/* One CRTC's scanout, as a GPU address, and its macro tiling. d: 0 for CRTC1, kCrtc2 for CRTC2. */
static UInt32 ScanAddr(UInt32 d) { return RR(R_DISPLAY_BASE_ADDR + d) + (RR(R_CRTC_OFFSET + d) & 0x07FFFFFFUL); }
static UInt32 ScanTile(UInt32 d) { return (RR(R_CRTC_OFFSET_CNTL + d) >> 15) & 1; }
static int    Crtc2On(void)      { return (int)((RR(R_CRTC2_GEN_CNTL) >> 25) & 1); }

/* say: count and describe the screen, and check and describe the next copies. EnsureSurface derives without that when the
 * registers keep changing behind one screen, and when it looks at a refused screen again. */
static void SurfDerive(PixMapPtr pm, Boolean say)
{
    QASurfIn in;
    QASurfOut o;
    int i;

    memset(&gSurf, 0, sizeof(gSurf));
    memset(&in, 0, sizeof(in));
    gSurf.base = pm->baseAddr;
    gSurf.rowBytes = (UInt32)(pm->rowBytes & 0x3FFF);
    gSurf.bpp = pm->pixelSize;
    gSurf.cpp = pm->pixelSize / 8;
    gSurf.width = pm->bounds.right - pm->bounds.left;
    gSurf.height = pm->bounds.bottom - pm->bounds.top;
    in.base = (UInt32)pm->baseAddr;
    in.rowBytes = gSurf.rowBytes;
    in.bpp = gSurf.bpp;
    in.height = gSurf.height;
    in.vramLog = gVramLog;
    in.vramSize = gVramSize;
    in.aper = RR(R_CONFIG_APER_SIZE);
    in.scan = ScanAddr(0);
    in.scan2 = ScanAddr(kCrtc2);
    in.mcfb = RR(R_MC_FB_LOCATION);
    in.crtcTile = ScanTile(0);
    in.crtcTile2 = ScanTile(kCrtc2);
    in.on2 = Crtc2On();
    in.sn = -1;
    for (i = 0; i < 8 && in.sn < 0; i++) {
        UInt32 l = RR(0x0B04 + 16 * i), h = RR(0x0B08 + 16 * i), f = RR(0x0B0C + 16 * i);
        if ((f != 0 || h > 0x1F) && l == in.base - in.vramLog) { in.sn = i; in.slo = l; in.shi = h; in.sinfo = f; }
    }
    SurfVerdict(&in, &o);
    gSurf.tiled = o.tile == 1;
    gSurf.type = gSurf.bpp == 32 ? 6 : 3;
    gSurf.gpu = o.gpu;                                  /* 1.0b4: MC_FB start + the VRAM offset */
    gSurf.po = o.po;
    gSurf.sn = in.sn;
    gSurf.slo = in.slo;
    gSurf.shi = in.shi;
    gSurf.sinfo = in.sinfo;
    gSurf.crtc = o.crtc;
    gSurf.crtcTile = o.crtc == 2 ? in.crtcTile2 : in.crtcTile;
    gSurf.scan = o.crtc == 2 ? in.scan2 : in.scan;
    gSurf.mcfb = in.mcfb;
    gSurf.ok = o.why == NULL;
    gSurf.tick = TickCount();
    if (!say) return;
    gS.surfaceChanges++;
    /* every new screen gets its own readback checks and its first copies described; a change never lowers a count
     * still due (d2: the startup display event cut the startup's 16 verified copies to 8) */
    if (gVerifyLeft < kVerifyChange) gVerifyLeft = kVerifyChange;
    if (gEdgeVerifyLeft < kVerifyEdgeChange) gEdgeVerifyLeft = kVerifyEdgeChange;
    if (gDetailLeft < kDetailChange) gDetailLeft = kDetailChange;
    LogF("screen %dx%d at %d bpp, rowBytes %lu, VRAM 0x%08lX (GPU 0x%08lX); SURFACE%d 0x%08lX-0x%08lX info 0x%08lX "
         "(tile %d, swap %d); CRTC1 %s, scanout 0x%08lX, tile %lu; CRTC2 %s, scanout 0x%08lX, tile %lu; MC_FB_LOCATION "
         "0x%08lX: %s%s; engine pitch/offset 0x%08lX, datatype %d", gSurf.width, gSurf.height, gSurf.bpp,
         (unsigned long)in.rowBytes, (unsigned long)o.off, (unsigned long)o.gpu, in.sn, (unsigned long)in.slo,
         (unsigned long)in.shi, (unsigned long)in.sinfo, o.tile, o.swap, (RR(R_CRTC_GEN_CNTL) >> 25) & 1 ? "on" : "off",
         (unsigned long)in.scan, (unsigned long)in.crtcTile, in.on2 ? "on" : "off", (unsigned long)in.scan2,
         (unsigned long)in.crtcTile2, (unsigned long)in.mcfb,
         !gSurf.ok ? "not accelerated: " : gSurf.crtc == 2 ? "ACCELERATED on CRTC2" : "ACCELERATED on CRTC1",
         o.why ? o.why : "", (unsigned long)gSurf.po, gSurf.type);
    if (in.sn < 0) {                                    /* none starts at the screen: then what they hold is the question */
        char t[320];
        int n = 0;
        t[0] = 0;
        for (i = 0; i < 8; i++) {
            UInt32 l = RR(0x0B04 + 16 * i), h = RR(0x0B08 + 16 * i), f = RR(0x0B0C + 16 * i);
            if (f != 0 || h > 0x1F)
                n += QaFmt(t + n, (int)sizeof(t) - n, " %d: 0x%08lX-0x%08lX 0x%08lX;", i, (unsigned long)l, (unsigned long)h,
                           (unsigned long)f);
        }
        LogF("  the surfaces in use (start, end, info):%s", n ? t : " none");
    }
}

/* The registers an accelerated verdict rests on, read again. Something other than a GDevice change can rewrite them
 * (a wake from sleep re-initialises the card through its driver; so might another program), and a copy addressed by
 * stale values would draw in the wrong place or layout. Seven register reads, a few microseconds, per accelerated copy. */
static Boolean SurfStill(void)
{
    UInt32 s = 16UL * (UInt32)gSurf.sn, d = gSurf.crtc == 2 ? kCrtc2 : 0;
    return RR(0x0B04 + s) == gSurf.slo && RR(0x0B08 + s) == gSurf.shi && RR(0x0B0C + s) == gSurf.sinfo &&
           ScanTile(d) == gSurf.crtcTile && ScanAddr(d) == gSurf.scan && RR(R_MC_FB_LOCATION) == gSurf.mcfb;
}

static UInt32 gDriftSaid = 0;                   /* register changes described since the last screen change */

static Boolean EnsureSurface(PixMapPtr pm)
{
    if (pm->baseAddr != gSurf.base || (UInt32)(pm->rowBytes & 0x3FFF) != gSurf.rowBytes || pm->pixelSize != gSurf.bpp ||
        pm->bounds.right - pm->bounds.left != gSurf.width || pm->bounds.bottom - pm->bounds.top != gSurf.height) {
        gDriftSaid = 0;
        SurfDerive(pm, true);
    } else if (gSurf.ok && !SurfStill()) {
        Boolean say = gDriftSaid < kDriftDetail;
        gS.drifts++;
        if (say) {
            gDriftSaid++;
            LogF("the card's registers behind the screen changed with no display change reported (#%lu); they were "
                 "SURFACE%d 0x%08lX-0x%08lX info 0x%08lX, CRTC%d macro tile %lu, scanout 0x%08lX, MC_FB_LOCATION 0x%08lX: "
                 "deriving again%s", (unsigned long)gS.drifts, gSurf.sn, (unsigned long)gSurf.slo,
                 (unsigned long)gSurf.shi, (unsigned long)gSurf.sinfo, gSurf.crtc, (unsigned long)gSurf.crtcTile,
                 (unsigned long)gSurf.scan, (unsigned long)gSurf.mcfb,
                 gDriftSaid == kDriftDetail ? " (more of these are only counted)" : "");
        }
        SurfDerive(pm, say);
    } else if (!gSurf.ok && gSurf.bpp >= 16 && TickCount() - gSurf.tick >= kRetryTicks) {
        /* maybe the registers had not settled when it was refused, or a game's page flips are over */
        SurfDerive(pm, false);
        if (gSurf.ok && gDriftSaid < kDriftDetail) {
            gDriftSaid++;
            SurfDerive(pm, true);
        }
    }
    return gSurf.ok;
}

/* The other screens that are on: beside the main one (an extended desktop), or over it. Over it means that QuickDraw itself
 * draws the same coordinates on both (its own mirroring; ATI's drivers mirror in the card, with one screen for Mac OS), so a
 * copy done on the main one alone would leave the other's picture old. */
enum { kOthersNone = 0, kOthersBeside = 1, kOthersOver = 2 };

static int OtherScreens(GDHandle mainGD)
{
    GDHandle g;
    int n = kOthersNone;
    for (g = GetDeviceList(); g != NULL; g = GetNextDevice(g))
        if (g != mainGD && TestDeviceAttribute(g, screenDevice) && TestDeviceAttribute(g, screenActive)) {
            Rect a = (**g).gdRect, m = (**mainGD).gdRect;
            if (a.left < m.right && m.left < a.right && a.top < m.bottom && m.top < a.bottom) return kOthersOver;
            n = kOthersBeside;
        }
    return n;
}

/* One line for each of them. */
static void LogOtherScreens(void)
{
    GDHandle mainGD = GetMainDevice(), g;
    Boolean over = mainGD != NULL && OtherScreens(mainGD) == kOthersOver;
    for (g = GetDeviceList(); g != NULL; g = GetNextDevice(g))
        if (g != mainGD && TestDeviceAttribute(g, screenDevice) && TestDeviceAttribute(g, screenActive) &&
            (**g).gdPMap != NULL) {
            PixMapPtr pm = *(**g).gdPMap;
            LogF("  another screen is on: %dx%d at %d bpp, at (%d,%d), base 0x%08lX: %s",
                 pm->bounds.right - pm->bounds.left, pm->bounds.bottom - pm->bounds.top, pm->pixelSize,
                 (**g).gdRect.left, (**g).gdRect.top, (unsigned long)pm->baseAddr,
                 over ? "screens lie over each other, so every copy is QuickDraw's" : "copies that reach it are QuickDraw's");
        }
}


/* HOSTTEST-BEGIN rgn */
/* ---- regions to rectangles, and the order to copy them in (hosttest/run.sh compiles this region on the Mac too) ---- */

typedef struct { short top, left, bottom, right; } QRect;      /* the layout of a QuickDraw Rect */

#define kMaxRects 512
#define kMaxXs    256

/* after NV34: the inside/outside boundaries of the current band, kept sorted; x toggles one */
static int ToggleX(short *xs, int n, short x)
{
    int i, j;
    for (i = 0; i < n && xs[i] < x; i++)
        ;
    if (i < n && xs[i] == x) {
        for (j = i; j < n - 1; j++) xs[j] = xs[j + 1];
        return n - 1;
    }
    if (n >= kMaxXs) return -1;
    for (j = n; j > i; j--) xs[j] = xs[j - 1];
    xs[i] = x;
    return n + 1;
}

/* A classic QuickDraw region (p points at rgnSize; nShorts = the handle's size / 2) as rectangles: bands top to
 * bottom, left to right within a band (after NV34's region_rects; the data is inversion points per scan line,
 * 0x7FFF-terminated). Returns the count, or -1 when it does not fit or the data runs past the handle. */
static int RegionRects(const short *p, long nShorts, QRect *out, int max)
{
    short xs[kMaxXs], y, prevY = 0;
    int n = 0, i, count = 0;
    long k = 5;

    if (nShorts < 5) return -1;
    if (p[1] >= p[3] || p[2] >= p[4]) return 0;
    if ((unsigned short)p[0] == 10) {
        if (max < 1) return -1;
        out[0].top = p[1]; out[0].left = p[2]; out[0].bottom = p[3]; out[0].right = p[4];
        return 1;
    }
    for (;;) {
        if (k >= nShorts) return -1;
        y = p[k++];
        if (y == 0x7FFF) break;
        if (n > 0 && y > prevY) {
            for (i = 0; i + 1 < n; i += 2) {
                if (count >= max) return -1;
                out[count].top = prevY; out[count].bottom = y; out[count].left = xs[i]; out[count].right = xs[i + 1];
                count++;
            }
        }
        for (;;) {
            short x;
            if (k >= nShorts) return -1;
            x = p[k++];
            if (x == 0x7FFF) break;
            n = ToggleX(xs, n, x);
            if (n < 0) return -1;
        }
        prevY = y;
    }
    return count;
}

/* The order to copy one region's rectangles in when the content moves by (dx,dy) on one surface: no rectangle may be
 * written before every rectangle whose SOURCE it covers has been read. RegionRects gives bands top to bottom, left
 * to right; so bands go bottom-up when moving down (top-down otherwise) and, inside a band, right to left when moving
 * right (left to right otherwise). NV34 reverses the whole list when moving down or right, which is wrong for diagonal
 * moves with several rectangles in a band (hosttest shows both). Each rectangle's own overlap is the engine's DP_CNTL. */
static void OrderRects(const QRect *r, int n, int dx, int dy, short *order)
{
    short bands[kMaxRects + 1];
    int nb = 0, b0 = 0, i, j, k = 0;
    while (b0 < n && nb < kMaxRects) {
        int b1 = b0 + 1;
        while (b1 < n && r[b1].top == r[b0].top) b1++;
        bands[nb++] = (short)b0;
        b0 = b1;
    }
    bands[nb] = (short)n;
    for (i = 0; i < nb; i++) {
        int b = dy > 0 ? nb - 1 - i : i, s = bands[b], e = bands[b + 1];
        for (j = 0; j < e - s; j++) order[k++] = (short)(dx > 0 ? e - 1 - j : s + j);
    }
}

/* QuickDraw's rule for a source rectangle that runs past its bitmap's bounds, read from BOOT3 (the System 7.1-era tree in
 * Elliot Nunn's boot3). A copy that touches the screen goes through the device loop (BitMaps.a: CopyBits' UseDevLoop, StdBits'
 * BitsDevLoop). With ONE device in the device list (this Mac: R3xx Info lists exactly one GDevice) that calls
 * StretchBits with srcRect as given, and an unscaled copy at one depth goes on to BitBlt or RgnBlt (Stretch.a BlitCase,
 * NOTSTR). Those clip only the DESTINATION (MINRECT = dstRect, the destination's bounds and the three regions' boxes)
 * and read every destination pixel's source at the offset dstRect has from srcRect (BitBlt.a "CLIP SRCRECT TO MATCH
 * MINRECT", RgnBlt.a "CALC STARTING SRCADDR"), inside srcBits.bounds or not. So the engine does exactly QuickDraw's
 * copy when every clip rectangle's destination and source lie on the screen; a clip rectangle whose source is off the
 * screen would make QuickDraw read memory outside the bitmap, and QuickDraw keeps that copy. With more devices in the
 * list, BitsDevLoop's other path (MANYVIDI) works in global coordinates and draws each pair of active source and
 * destination devices by itself, each clipped to its own screen. The same test leaves the engine exactly the copies whose
 * sources and destinations all lie on the main one, and there the two come out the same (AccelCopy; qtest/ compares
 * them on two screens). The copies this accepts come out the same under either rule, source clipped or not: none of their
 * clip pixels reads off the screen. So a QuickDraw later than BOOT3 that clipped the source would not make them wrong.
 * r: rectangles in the destination's local coordinates; local + (dxo,dyo) is a screen pixel, local + (sxo,syo) the
 * screen pixel it reads. Returns -1 when every one maps onto the W x H screen, with their destinations' bounding box
 * in *box; otherwise the index of the first that does not (an empty rectangle counts as not). */
static int MapRects(const QRect *r, int n, int sxo, int syo, int dxo, int dyo, int W, int H, QRect *box)
{
    int i, x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
    for (i = 0; i < n; i++) {
        int l = r[i].left, t = r[i].top, rt = r[i].right, b = r[i].bottom;
        if (rt <= l || b <= t || l + dxo < 0 || t + dyo < 0 || rt + dxo > W || b + dyo > H ||
            l + sxo < 0 || t + syo < 0 || rt + sxo > W || b + syo > H)
            return i;
        if (l + dxo < x0) x0 = l + dxo;
        if (t + dyo < y0) y0 = t + dyo;
        if (rt + dxo > x1) x1 = rt + dxo;
        if (b + dyo > y1) y1 = b + dyo;
    }
    box->left = (short)x0;
    box->top = (short)y0;
    box->right = (short)x1;
    box->bottom = (short)y1;
    return -1;
}
/* HOSTTEST-END rgn */


/* ---- the patch ------------------------------------------------------------------------------------------------------ */

static UniversalProcPtr gOldCopyBits = NULL, gMyUPP = NULL;
static QRect gRects[kMaxRects];
static short gOrder[kMaxRects];
static UInt32 gWhyShown[kWhyCount];
static UInt32 gLastSum = 0, gLastCalls = 0;
static Boolean gFirstCall = true;

static void CallOld(BitMap *src, BitMap *dst, Rect *sr, Rect *dr, short mode, RgnHandle mask)
{
    CallUniversalProc(gOldCopyBits, uppCopyBitsProcInfo, src, dst, sr, dr, (long)mode, mask);
}

/* after NV34: the PixMap a CopyBits BitMap* stands for (a CGrafPort's portBits holds its PixMapHandle, rowBytes
 * 0xC000; a PixMap has bit 15), or NULL for an old-style BitMap. */
static PixMapPtr AsPixMap(const BitMap *b)
{
    short rb = b->rowBytes;
    if ((rb & 0xC000) == 0xC000) return *(PixMapHandle)b->baseAddr;
    if (rb & 0x8000) return (PixMapPtr)b;
    return NULL;
}

/* QuickDraw's _BitsToMap: the BitMap or PixMap actually addressed (both begin baseAddr, rowBytes, bounds). */
static const BitMap *BitsToMap(const BitMap *b)
{
    PixMapPtr pm = AsPixMap(b);
    return pm ? (const BitMap *)pm : b;
}

typedef struct { Rect bounds; CTabHandle ct; } QASide;

/* after NV34: a side is the main screen when it is a PixMap equal to the screen's (baseAddr, rowBytes, depth), or a
 * 1-bit BitMap with the screen's baseAddr (screenBits, through which the Window Manager drags windows: QuickDraw then
 * works on the device's own pixels); its bounds give the coordinates. */
static Boolean ResolveScreen(const BitMap *b, PixMapPtr scr, QASide *s)
{
    PixMapPtr pm = AsPixMap(b);
    if (pm) {
        if (pm->baseAddr != scr->baseAddr || (pm->rowBytes & 0x3FFF) != (scr->rowBytes & 0x3FFF) ||
            pm->pixelSize != scr->pixelSize)
            return false;
        s->bounds = pm->bounds;
        s->ct = pm->pmTable;
        return true;
    }
    if (b->baseAddr == scr->baseAddr) {
        s->bounds = b->bounds;
        s->ct = NULL;
        return true;
    }
    return false;
}

/* after NV34: black foreground, white background (RGB in a colour port), so srcCopy is a plain copy. */
static Boolean PlainColors(GrafPtr port)
{
    if (port == NULL) return true;
    if ((port->portBits.rowBytes & 0xC000) == 0xC000) {
        CGrafPtr c = (CGrafPtr)port;
        return c->rgbFgColor.red == 0 && c->rgbFgColor.green == 0 && c->rgbFgColor.blue == 0 &&
               c->rgbBkColor.red == 0xFFFF && c->rgbBkColor.green == 0xFFFF && c->rgbBkColor.blue == 0xFFFF;
    }
    return port->fgColor == blackColor && port->bkColor == whiteColor;
}

/* QuickDraw's own test (BitMaps.a 1325-1349): the destination is the current port when its map has the port map's
 * baseAddr AND bounds.topLeft. Then CopyBits clips to visRgn and clipRgn and goes through the port's bitsProc. */
static Boolean ToPort(GrafPtr port, const BitMap *dst)
{
    const BitMap *d, *m;
    if (port == NULL || ((UInt32)port & 1)) return false;
    d = BitsToMap(dst);
    m = BitsToMap(&port->portBits);
    return d->baseAddr == m->baseAddr && d->bounds.top == m->bounds.top && d->bounds.left == m->bounds.left;
}

static void BitsInfo(const BitMap *b, UInt32 *base, UInt32 *rb, UInt32 *depth)
{
    PixMapPtr pm = AsPixMap(b);
    if (pm) { *base = (UInt32)pm->baseAddr; *rb = (UInt32)(pm->rowBytes & 0x3FFF); *depth = (UInt32)pm->pixelSize; }
    else { *base = (UInt32)b->baseAddr; *rb = (UInt32)(b->rowBytes & 0x3FFF); *depth = 1; }
}

/* Why a call goes to QuickDraw: counted always, described the first few times per reason. */
/* 1.0b3: is someone else using the GPU? R3xx RAVE draws its frames through the CP's ring (its F5), and from its F8 a
 * frame's swap is queued there and left running after RenderEnd returns, the CP's queue on until the engine's next
 * call. While the queue is on, or the engine is busy, an MMIO copy here could mix its register writes with that
 * stream (whether the CP's writes and the host's share one queue is not documented: R3xx RAVE's DESIGN.md, "Two
 * streams, one GPU"), so the copy is QuickDraw's. Two register reads, only for a copy that would otherwise go to the
 * GPU. R3xx RAVE queues a swap only when this QD Accel says it steps aside (Gestalt 'R3qc', set at startup). */
static Boolean GpuInUse(void)
{
    return (RR(R_CP_CSQ_CNTL) >> 28) != 0 || (RR(R_RBBM_STATUS) & RBBM_GUI_ACTIVE) != 0;
}

static UInt32 gGpuShown = 0;

static int WhyGpu(BitMap *src, BitMap *dst, Rect *sr, Rect *dr, short mode, RgnHandle mask)
{
    gS.whyGpu++;
    if (gGpuShown < kWhyDetail) {
        UInt32 csq = RR(R_CP_CSQ_CNTL), st = RR(R_RBBM_STATUS);
        gGpuShown++;
        LogF("to QuickDraw (gpu in use, #%lu): CP_CSQ_CNTL 0x%08lX (queue mode %lu), RBBM_STATUS 0x%08lX (%s); mode %d, "
             "%dx%d", (unsigned long)gS.whyGpu, (unsigned long)csq, (unsigned long)(csq >> 28), (unsigned long)st,
             (st & RBBM_GUI_ACTIVE) ? "busy" : "idle", (int)mode, sr->right - sr->left, sr->bottom - sr->top);
    }
    (void)src; (void)dst; (void)dr; (void)mask;
    return 0;
}

static int Why(int k, BitMap *src, BitMap *dst, Rect *sr, Rect *dr, short mode, RgnHandle mask)
{
    gS.why[k]++;
    if (gWhyShown[k] < kWhyDetail) {
        UInt32 sb, srb, sd, db, drb, dd;
        gWhyShown[k]++;
        BitsInfo(src, &sb, &srb, &sd);
        BitsInfo(dst, &db, &drb, &dd);
        LogF("to QuickDraw (%s, #%lu): mode %d, src 0x%08lX/%lu/%lu bpp, dst 0x%08lX/%lu/%lu bpp, %dx%d to %dx%d%s",
             kWhyName[k], (unsigned long)gS.why[k], (int)mode, (unsigned long)sb, (unsigned long)srb, (unsigned long)sd,
             (unsigned long)db, (unsigned long)drb, (unsigned long)dd, sr->right - sr->left, sr->bottom - sr->top,
             dr->right - dr->left, dr->bottom - dr->top, mask ? ", mask region" : "");
    }
    return 0;
}

/* ---- sampled verification: CPU reads through the screen's surface, before and after ------------------------------- */

static volatile UInt8 *gScrCPU = NULL;           /* the screen's CPU view (its pixmap's baseAddr) */
static UInt8 *gVBuf = NULL;                       /* kVerifyRows x 2 x kRowMax, system heap */
static UInt8 gRowTmp[kRowMax + 8], gRowNow[kRowMax + 8];
static short gVRow[kVerifyRows];
static int gVRows = 0;

/* Pixels [x0,x1) of screen row y, cpp bytes each, in memory order: whole aligned words read through the surface. */
static void ReadPix(int y, int x0, int x1, UInt8 *out)
{
    UInt32 cpp = (UInt32)gSurf.cpp, b0 = (UInt32)x0 * cpp, b1 = (UInt32)x1 * cpp, a = b0 & ~3UL, e = (b1 + 3) & ~3UL, k;
    volatile UInt8 *row = gScrCPU + (UInt32)y * gSurf.rowBytes;
    for (k = a; k < e; k += 4) {
        UInt32 w = *(volatile UInt32 *)(row + k);
        gRowTmp[k - a] = (UInt8)(w >> 24); gRowTmp[k - a + 1] = (UInt8)(w >> 16);
        gRowTmp[k - a + 2] = (UInt8)(w >> 8); gRowTmp[k - a + 3] = (UInt8)w;
    }
    memcpy(out, gRowTmp + (b0 - a), (__SIZE_TYPE__)(b1 - b0));
}

/* Before the engine copies: the chosen destination rows, and the source rows they must receive. */
static void VerifyBefore(int bx0, int by0, int bx1, int by1, int dxl, int dyl)
{
    int i, h = by1 - by0;
    gVRows = h < kVerifyRows ? h : kVerifyRows;
    for (i = 0; i < gVRows; i++)
        gVRow[i] = (short)(gVRows == h ? by0 + i : by0 + (int)((long)i * (h - 1) / (kVerifyRows - 1)));
    HdpInvalidate();
    for (i = 0; i < gVRows; i++) {
        UInt8 *d = gVBuf + (UInt32)i * 2 * kRowMax, *s = d + kRowMax;
        ReadPix(gVRow[i], bx0, bx1, d);
        ReadPix(gVRow[i] - dyl, bx0 - dxl, bx1 - dxl, s);
    }
}

/* After: every pixel of every chosen row must be the source's (inside the clip) or unchanged (outside). */
static void VerifyAfter(int n, int dxo, int dyo, int bx0, int bx1, int dxl, int dyl)
{
    int i, x, j, bad = 0, cpp = gSurf.cpp, shown = 0;
    for (i = 0; i < gVRows; i++) {
        int y = gVRow[i];
        UInt8 *d = gVBuf + (UInt32)i * 2 * kRowMax, *s = d + kRowMax;
        ReadPix(y, bx0, bx1, gRowNow);
        for (x = bx0; x < bx1; x++) {
            Boolean in = false;
            const UInt8 *want;
            for (j = 0; j < n && !in; j++) {
                const QRect *q = &gRects[j];
                in = y >= q->top + dyo && y < q->bottom + dyo && x >= q->left + dxo && x < q->right + dxo;
            }
            want = (in ? s : d) + (x - bx0) * cpp;
            if (!MemEq(gRowNow + (x - bx0) * cpp, want, cpp)) {
                if (shown < 4) {
                    UInt32 got = 0, exp = 0;
                    int b;
                    for (b = 0; b < cpp; b++) {
                        got = (got << 8) | gRowNow[(x - bx0) * cpp + b];
                        exp = (exp << 8) | want[b];
                    }
                    LogF("  VERIFY MISMATCH at screen (%d,%d) %s the clip: reads 0x%08lX, expected 0x%08lX (shift %d,%d)",
                         x, y, in ? "inside" : "outside", (unsigned long)got, (unsigned long)exp, dxl, dyl);
                    shown++;
                }
                bad++;
            }
        }
    }
    gS.verified++;
    if (bad) {
        gS.verifyBad++;
        gS.disabled = 1;
        LogF("VERIFY FAILED: %d wrong pixel(s) in %d sampled rows; acceleration OFF for this session", bad, gVRows);
    }
}

/* The engine does the copies: X's register order (GMC, write mask, DP_CNTL, DST then SRC pitch/offset), the registers
 * behind the pitch/offsets read back before anything is drawn, then one copy per rectangle in the safe order, each
 * after a destination-cache flush and a 2D-idle wait (radeonfb), started at the far corner when it runs backwards. */
static Boolean GpuCopies(int n, int sxo, int syo, int dxo, int dyo, int dxl, int dyl)
{
    UInt32 gmc = GMC_SRC_PO_CNTL | GMC_DST_PO_CNTL | GMC_BRUSH_NONE | GMC_DST_TYPE(gSurf.type) | GMC_SRC_COLOR |
                 GMC_ROP3(0xCC) | GMC_SRC_MEMORY | GMC_CLR_CMP_CNTL_DIS | GMC_WR_MSK_DIS;
    UInt32 dpc = (dxl <= 0 ? 1UL : 0) | (dyl <= 0 ? 2UL : 0), m;
    int i;

    if (!WaitIdle()) return Fail("before a copy");
    m = RR(R_RB2D_DSTCACHE_MODE);
    if ((m & DSTCACHE_MODE_BITS) != DSTCACHE_MODE_BITS) WR(R_RB2D_DSTCACHE_MODE, m | DSTCACHE_MODE_BITS);
    if (!WaitFifo(7)) return Fail("waiting for FIFO room");
    WR(R_DEFAULT_SC_BOTTOM_RIGHT, 0x1FFF1FFFUL);
    WR(R_DP_GUI_MASTER_CNTL, gmc);
    WR(R_DP_WRITE_MSK, 0xFFFFFFFFUL);
    WR(R_DP_CNTL, dpc);                         /* before the pitch/offsets: DST_PITCH_OFFSET sets DP_CNTL's tile bits */
    WR(R_DST_PITCH_OFFSET, gSurf.po);
    WR(R_SRC_PITCH_OFFSET, gSurf.po);
    if (!WaitIdle()) return Fail("after setting up a copy");
    /* 1.0b4: the offsets are compared whole, no longer to 28 bits, since the screen's GPU address can be above 256 MB
     * (the AlBook's is 0xB8010000). On the MDD they read back exactly what was written (0x00010000, 0x03000000 in
     * R3xx Engine Test v3's logs). A register that kept only 28 bits would address the wrong place: refused here */
    if (RR(R_DST_OFFSET) != gSurf.gpu || (RR(R_DST_PITCH) & 0x3FFFUL) != gSurf.rowBytes ||
        RR(R_SRC_OFFSET) != gSurf.gpu || (RR(R_SRC_PITCH) & 0x3FFFUL) != gSurf.rowBytes) {
        gS.gateFails++;
        gS.disabled = 1;
        LogF("GATE: the engine does not hold the screen's address and pitch (DST 0x%08lX/0x%lX SRC 0x%08lX/0x%lX); nothing "
             "drawn; acceleration OFF", (unsigned long)RR(R_DST_OFFSET), (unsigned long)RR(R_DST_PITCH),
             (unsigned long)RR(R_SRC_OFFSET), (unsigned long)RR(R_SRC_PITCH));
        return false;
    }
    for (i = 0; i < n; i++) {
        const QRect *q = &gRects[gOrder[i]];
        int w = q->right - q->left, h = q->bottom - q->top;
        int sx = q->left + sxo, sy = q->top + syo, dx = q->left + dxo, dy = q->top + dyo;
        if (dxl > 0) { sx += w - 1; dx += w - 1; }
        if (dyl > 0) { sy += h - 1; dy += h - 1; }
        if (!WaitFifo(5)) return Fail("waiting for FIFO room between rectangles");
        WR(R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL);
        WR(R_WAIT_UNTIL, (1UL << 16) | (1UL << 9));         /* 2D_IDLECLEAN | DMA_GUI_IDLE */
        WR(R_SRC_Y_X, ((UInt32)sy << 16) | (UInt32)sx);
        WR(R_DST_Y_X, ((UInt32)dy << 16) | (UInt32)dx);
        WR(R_DST_HEIGHT_WIDTH, ((UInt32)h << 16) | (UInt32)w);    /* fires */
        gS.gpuRects++;
        gPxRem += (UInt32)(w * h);
        gS.gpuKpx += gPxRem >> 10;
        gPxRem &= 1023;
    }
    if (!Finish()) return Fail("finishing the copies");
    return true;
}

/* One CopyBits by the engine. 1 = done (or nothing to draw); 0 = QuickDraw must do it (nothing was drawn, or the engine
 * timed out and was reset). After NV34's accel_copy, with the differences listed at the top. */
static int AccelCopy(BitMap *src, BitMap *dst, Rect *sr, Rect *dr, short mode, RgnHandle mask)
{
    GDHandle gd = GetMainDevice();
    PixMapPtr scr;
    QASide ss, ds;
    GrafPtr port = NULL;
    Boolean toPort, verify, edge;
    int others;
    RgnHandle clip = NULL, tmp = NULL;
    Rect shield, rb0;
    QRect box;
    Point zero = { 0, 0 };
    int n, bad, ok = 0, sxo, syo, dxo, dyo, dxl, dyl, bx0, by0, bx1, by1, W, H;
    AbsoluteTime t0 = UpTime();

    if (gSwitching) {                                   /* a display change is under way: QuickDraw does everything */
        if (TickCount() - gSwitchTick < kSwitchTicks) return Why(kWhySwitching, src, dst, sr, dr, mode, mask);
        gSwitching = false;
        LogF("a display change began %lu s ago and never reported done: accelerating again", (unsigned long)(kSwitchTicks / 60));
    }
    if (mode != srcCopy) return Why(kWhyMode, src, dst, sr, dr, mode, mask);
    if (gd == NULL || (**gd).gdPMap == NULL) return Why(kWhyNotScreen, src, dst, sr, dr, mode, mask);
    scr = *(**gd).gdPMap;
    if (!ResolveScreen(src, scr, &ss) || !ResolveScreen(dst, scr, &ds)) return Why(kWhyNotScreen, src, dst, sr, dr, mode, mask);
    if (sr->right - sr->left != dr->right - dr->left || sr->bottom - sr->top != dr->bottom - dr->top)
        return Why(kWhyScaled, src, dst, sr, dr, mode, mask);
    /* a source rectangle past the source's bounds is QuickDraw's to read as it is (MapRects): only the clip decides */
    edge = sr->left < ss.bounds.left || sr->top < ss.bounds.top || sr->right > ss.bounds.right ||
           sr->bottom > ss.bounds.bottom;
    GetPort(&port);
    if (!PlainColors(port) || (ss.ct && ds.ct && (**ss.ct).ctSeed != (**ds.ct).ctSeed))
        return Why(kWhyColors, src, dst, sr, dr, mode, mask);
    toPort = ToPort(port, dst);
    if (toPort && (port->grafProcs != NULL || port->picSave != NULL || port->pnVis < 0))
        return Why(kWhyPort, src, dst, sr, dr, mode, mask);
    if (!toPort && port != NULL && !((UInt32)port & 1) && BitsToMap(&port->portBits)->baseAddr == LMGetROMBase())
        return Why(kWhyPort, src, dst, sr, dr, mode, mask);            /* a printing port: QuickDraw's ROMBase case */
    others = OtherScreens(gd);
    if (others == kOthersOver) return Why(kWhyScreens, src, dst, sr, dr, mode, mask);
    if (!EnsureSurface(scr)) return Why(scr->pixelSize == 8 ? kWhyDepth : kWhySurface, src, dst, sr, dr, mode, mask);
    if (GpuInUse()) return WhyGpu(src, dst, sr, dr, mode, mask);    /* 1.0b3: before anything is written to the GPU */

    /* the clip, in the destination's local coordinates (StdBits: visRgn and clipRgn for the port; always maskRgn) */
    clip = NewRgn();
    tmp = NewRgn();
    if (clip == NULL || tmp == NULL) { Why(kWhyMemory, src, dst, sr, dr, mode, mask); goto out; }
    RectRgn(clip, dr);
    if (others == kOthersNone) {
        RectRgn(tmp, &ds.bounds);
        SectRgn(clip, tmp, clip);
    }
    if (toPort) {
        SectRgn(clip, port->visRgn, clip);
        SectRgn(clip, port->clipRgn, clip);
    }
    if (mask) SectRgn(clip, mask, clip);
    if (QDError() != noErr) { Why(kWhyMemory, src, dst, sr, dr, mode, mask); goto out; }
    /* With a second screen on, ds.bounds is only the main one's rectangle, and the clip may reach past it: the part on the
     * other screen is QuickDraw's to draw, so all of the copy is. Clipping to ds.bounds here as above would drop that part
     * and call the copy done (qtest/ has that mistake as its control). */
    if (others != kOthersNone && !EmptyRgn(clip)) {
        const Rect *b = &(**clip).rgnBBox;
        if (b->left < ds.bounds.left || b->top < ds.bounds.top || b->right > ds.bounds.right || b->bottom > ds.bounds.bottom) {
            Why(kWhyScreens, src, dst, sr, dr, mode, mask);
            goto out;
        }
    }
    HLock((Handle)clip);
    n = RegionRects((const short *)*clip, GetHandleSize((Handle)clip) / 2, gRects, kMaxRects);
    HUnlock((Handle)clip);
    if (n < 0) { Why(kWhyComplex, src, dst, sr, dr, mode, mask); goto out; }
    ok = 1;
    if (n == 0) goto out;

    /* local -> screen pixels; every rectangle, source and destination, must lie on the screen (QuickDraw's rule) */
    W = scr->bounds.right - scr->bounds.left;
    H = scr->bounds.bottom - scr->bounds.top;
    dxo = -ds.bounds.left;
    dyo = -ds.bounds.top;
    sxo = sr->left - dr->left - ss.bounds.left;
    syo = sr->top - dr->top - ss.bounds.top;
    dxl = dxo - sxo;
    dyl = dyo - syo;
    bad = MapRects(gRects, n, sxo, syo, dxo, dyo, W, H, &box);
    if (bad >= 0) {
        const QRect *q = &gRects[bad];
        int why = others != kOthersNone ? kWhyScreens : kWhyOutside;       /* with a second screen on: read from there, mostly */
        Boolean say = gWhyShown[why] < kWhyDetail;
        ok = 0;
        Why(why, src, dst, sr, dr, mode, mask);
        if (say)
            LogF("  clip rectangle %d of %d: (%d,%d)-(%d,%d) on the screen, read from (%d,%d)-(%d,%d), and the screen is "
                 "%dx%d; srcRect (%d,%d)-(%d,%d) in source bounds (%d,%d)-(%d,%d)", bad + 1, n, q->left + dxo,
                 q->top + dyo, q->right + dxo, q->bottom + dyo, q->left + sxo, q->top + syo, q->right + sxo,
                 q->bottom + syo, W, H, sr->left, sr->top, sr->right, sr->bottom, ss.bounds.left, ss.bounds.top,
                 ss.bounds.right, ss.bounds.bottom);
        goto out;
    }
    bx0 = box.left;
    by0 = box.top;
    bx1 = box.right;
    by1 = box.bottom;
    OrderRects(gRects, n, dxl, dyl, gOrder);

    /* the cursor shielded over the destination and the source (global = screen + the device's top-left) */
    SetRect(&shield, (short)bx0, (short)by0, (short)bx1, (short)by1);
    SetRect(&rb0, (short)(bx0 - dxl), (short)(by0 - dyl), (short)(bx1 - dxl), (short)(by1 - dyl));
    UnionRect(&shield, &rb0, &shield);
    OffsetRect(&shield, (**gd).gdRect.left, (**gd).gdRect.top);
    ShieldCursor(&shield, zero);

    gScrCPU = (volatile UInt8 *)gSurf.base;
    verify = gVBuf != NULL && (gVerifyLeft > 0 || (edge && gEdgeVerifyLeft > 0) || (gS.gpuCalls % kVerifyEvery) == 0);
    if (verify && gVerifyLeft > 0) gVerifyLeft--;
    if (verify && edge && gEdgeVerifyLeft > 0) gEdgeVerifyLeft--;
    if (verify) VerifyBefore(bx0, by0, bx1, by1, dxl, dyl);
    if (!GpuCopies(n, sxo, syo, dxo, dyo, dxl, dyl)) {
        ShowCursor();
        ok = 0;                                 /* QuickDraw does it; acceleration is off now */
        goto out;
    }
    ShowCursor();
    if (verify) VerifyAfter(n, dxo, dyo, bx0, bx1, dxl, dyl);
    gS.gpuCalls++;
    if (edge) {
        gS.edgeCopies++;
        if (verify) gS.edgeVerified++;
    }
    if (gDetailLeft > 0 || (edge && gS.edgeCopies <= kEdgeDetail)) {
        if (gDetailLeft > 0) gDetailLeft--;
        LogF("GPU copy #%lu at %d bpp: %d rectangle(s), destination (%d,%d)-(%d,%d), shift (%d,%d), %s, %s%s, %lu us",
             (unsigned long)gS.gpuCalls, gSurf.bpp, n, bx0, by0, bx1, by1, dxl, dyl, toPort ? "to the port" : "not to the port",
             mask ? "mask region" : "no mask", verify ? ", verified" : "", (unsigned long)ElapsedUs(t0));
        if (edge)
            LogF("  (edge #%lu) its source rectangle (%d,%d)-(%d,%d) runs past the source's bounds (%d,%d)-(%d,%d); every "
                 "clip rectangle reads on the screen", (unsigned long)gS.edgeCopies, sr->left, sr->top, sr->right,
                 sr->bottom, ss.bounds.left, ss.bounds.top, ss.bounds.right, ss.bounds.bottom);
    }

out:
    if (clip) DisposeRgn(clip);
    if (tmp) DisposeRgn(tmp);
    return ok;
}

/* after NV34: QuickDraw's own CopyBits, timed by kind: from the screen (VRAM reads), to the screen, anything else. */
static void TimedOld(BitMap *src, BitMap *dst, Rect *sr, Rect *dr, short mode, RgnHandle mask, AbsoluteTime t0)
{
    GDHandle gd = GetMainDevice();
    PixMapPtr scr = (gd && (**gd).gdPMap) ? *(**gd).gdPMap : NULL;
    QASide s;
    Boolean fromScr = scr && ResolveScreen(src, scr, &s), toScr = scr && ResolveScreen(dst, scr, &s);
    UInt32 us;
    CallOld(src, dst, sr, dr, mode, mask);
    us = ElapsedUs(t0);
    if (fromScr) { gS.qdFromScr++; gS.qdFromScrUs += us; }
    else if (toScr) { gS.qdToScr++; gS.qdToScrUs += us; }
    else { gS.qdOther++; gS.qdOtherUs += us; }
}

static int ScreenBpp(void)
{
    GDHandle gd = GetMainDevice();
    return (gd != NULL && (**gd).gdPMap != NULL) ? (**(**gd).gdPMap).pixelSize : 0;
}

static void Summary(void)
{
    UInt32 t = (TickCount() - gT0) / 60;
    LogF("stats +%lu s, screen at %d bpp: CopyBits %lu | GPU %lu copies (%lu with the source past the edge, %lu of those "
         "verified), %lu rects, %lu Kpx, %lu ms | QuickDraw: to screen %lu (%lu ms), from screen %lu (%lu ms), other %lu "
         "(%lu ms)", (unsigned long)t, ScreenBpp(), (unsigned long)gS.calls, (unsigned long)gS.gpuCalls,
         (unsigned long)gS.edgeCopies, (unsigned long)gS.edgeVerified, (unsigned long)gS.gpuRects,
         (unsigned long)gS.gpuKpx, (unsigned long)(gS.gpuUs / 1000), (unsigned long)gS.qdToScr,
         (unsigned long)(gS.qdToScrUs / 1000), (unsigned long)gS.qdFromScr, (unsigned long)(gS.qdFromScrUs / 1000),
         (unsigned long)gS.qdOther, (unsigned long)(gS.qdOtherUs / 1000));
    LogF("  why QuickDraw: mode %lu, not-screen %lu, scaled %lu, outside %lu, colours %lu, port %lu, surface %lu, depth %lu, "
         "screens %lu, complex %lu, memory %lu, switching %lu, level %lu, busy %lu, off %lu, gpu in use %lu | verified %lu "
         "(bad %lu) | timeouts %lu, gate %lu, surfaces %lu (drifts %lu), display changes %lu | log deferred %lu, dropped "
         "%lu, failed %lu",
         (unsigned long)gS.why[kWhyMode], (unsigned long)gS.why[kWhyNotScreen], (unsigned long)gS.why[kWhyScaled],
         (unsigned long)gS.why[kWhyOutside], (unsigned long)gS.why[kWhyColors], (unsigned long)gS.why[kWhyPort],
         (unsigned long)gS.why[kWhySurface], (unsigned long)gS.why[kWhyDepth], (unsigned long)gS.why[kWhyScreens],
         (unsigned long)gS.why[kWhyComplex], (unsigned long)gS.why[kWhyMemory], (unsigned long)gS.why[kWhySwitching],
         (unsigned long)gS.whyLevel, (unsigned long)gS.whyBusy, (unsigned long)gS.whyOff, (unsigned long)gS.whyGpu,
         (unsigned long)gS.verified,
         (unsigned long)gS.verifyBad, (unsigned long)gS.timeouts, (unsigned long)gS.gateFails,
         (unsigned long)gS.surfaceChanges, (unsigned long)gS.drifts, (unsigned long)gS.dmChanges,
         (unsigned long)gS.logDeferred, (unsigned long)gS.logDropped, (unsigned long)gS.logFails);
}

/* A statistics line at most once a minute for the first 15 minutes after startup, then at most every 10 minutes:
 * when there were copies the engine does or would do (engine copies, or QuickDraw copies from the screen: in measure
 * mode those are the baseline), or after an hour of other calls; never once the file has passed kLogStatsEOF (events
 * are still written). */
static UInt32 gLastGpu = 0, gLastFromScr = 0;
static Boolean gStatsCapped = false;

static void MaybeSummary(UInt32 now)
{
    UInt32 every = now - gT0 < kSummaryEarly ? kSummaryTicks : kSummaryLater;
    if (now - gLastSum < every || gS.calls == gLastCalls || gStatsCapped) return;
    if (gS.gpuCalls == gLastGpu && gS.qdFromScr == gLastFromScr && now - gLastSum < kSummaryIdle) return;
    if (!LogSafe()) return;
    if (gLogEOF > kLogStatsEOF) {
        gStatsCapped = true;
        LogF("the log has passed %ld bytes: no more statistics lines until the next startup (events are still written)",
             (long)kLogStatsEOF);
        Summary();
        return;
    }
    Summary();
    gLastSum = now;
    gLastCalls = gS.calls;
    gLastGpu = gS.gpuCalls;
    gLastFromScr = gS.qdFromScr;
}

static void MyCopyBits(BitMap *src, BitMap *dst, Rect *sr, Rect *dr, short mode, RgnHandle mask)
{
    AbsoluteTime t0;
    UInt32 now;

    gS.calls++;
    if (gBusy) { gS.whyBusy++; CallOld(src, dst, sr, dr, mode, mask); return; }
    if (CurrentExecutionLevel() != kTaskLevel) { gS.whyLevel++; CallOld(src, dst, sr, dr, mode, mask); return; }
    gBusy = 1;
    t0 = UpTime();
    if (gFirstCall) {
        gFirstCall = false;
        LogF("first CopyBits through the patch (the patch is live)");
    }
    if (gMode == kModeAccel && gEngine && !gS.disabled && AccelCopy(src, dst, sr, dr, mode, mask)) {
        gS.gpuUs += ElapsedUs(t0);
    } else {
        if (gMode == kModeAccel && gEngine && gS.disabled) gS.whyOff++;
        TimedOld(src, dst, sr, dr, mode, mask, t0);
    }
    now = TickCount();
    MaybeSummary(now);
    if (gLogLen > 0 && (now - gLastFlush >= kFlushTicks || gLogLen > kLogCap / 2)) LogFlush();
    gBusy = 0;
}


/* ---- Display Manager notifications (task level; the R3xx Gamma Fix registers the same way, from 68K) ------------- */

static DMExtendedNotificationUPP gDMUPP = NULL;

/* "A display change begins" (4): nothing is accelerated until "change done" (2). A sleep's change stays open until its
 * wake's 2, so the wake's message 0 starts that wait again. At "done" the screen is re-derived from the main GDevice
 * (registers read only: safe at any time) and the log written at once, so every depth switch is on record even if no copy
 * follows it; a wake's lines are written a little later, by the next copy. */
static void DMNotify(void *userData, short msg, void *notifyData)
{
    GDHandle gd;
    (void)userData;
    (void)notifyData;
    gS.dmCalls++;
    if (WaitStarts(msg, gLogWait)) {
        gLogWait = msg == kDMNotifyEvent ? kWaitAfter : kWaitWake;
        gLogWaitTick = TickCount();
    }
    switch (msg) {
    case kDMNotifyRequestConnectionProbe:
        gSwitching = true;
        gSwitchTick = TickCount();
        LogF("Display Manager: a wake (message 0): QuickDraw does every copy until its change is done");
        break;
    case kDMNotifyInstalled:
        LogF("Display Manager: notifications arrive (message 1)");
        break;
    case kDMNotifyPrep:
        gSwitching = true;
        gSwitchTick = TickCount();
        LogF("Display Manager: a display change begins (message 4): QuickDraw does every copy until it is done");
        break;
    case kDMNotifyEvent:
        gSwitching = false;
        gS.dmChanges++;
        gd = GetMainDevice();
        if (gd != NULL && (**gd).gdPMap != NULL) {
            PixMapPtr pm = *(**gd).gdPMap;
            LogF("Display Manager: display change done (message 2), #%lu: main screen %dx%d at %d bpp, base 0x%08lX",
                 (unsigned long)gS.dmChanges, pm->bounds.right - pm->bounds.left, pm->bounds.bottom - pm->bounds.top,
                 pm->pixelSize, (unsigned long)pm->baseAddr);
            if (gHaveGPU) {
                gDriftSaid = 0;
                SurfDerive(pm, true);
                /* not accelerated: maybe the card's registers had not settled yet. Do not keep that verdict against
                 * this GDevice: the next copy derives again (as 1.0d1 did, and it worked). */
                if (!gSurf.ok) gSurf.base = NULL;
            }
            LogOtherScreens();
        }
        break;
    default:
        break;
    }
    if (!gBusy) LogFlush();             /* LogFlush itself checks task level and the File Manager, and holds a sleep's and a wake's lines */
}

/* DMRegisterExtendedNotifyProc lives in DisplayLib, not InterfaceLib: looked up here, once, at startup, so a missing
 * library costs only the notifications, never the extension's loading (a hard import would fail GetMemFragment). */
static void RegisterDM(void)
{
    typedef OSErr (*RegFn)(DMExtendedNotificationUPP, void *, unsigned short, ProcessSerialNumberPtr);
    CFragConnectionID conn;
    CFragSymbolClass cls;
    Ptr mainAddr = NULL, sym = NULL;
    Str255 errName, lib, name;
    THz oldZone = GetZone();
    OSErr e;

    C2P("DisplayLib", lib);
    e = GetSharedLibrary(lib, kPowerPCCFragArch, kLoadCFrag, &conn, &mainAddr, errName);
    if (e == noErr) {
        C2P("DMRegisterExtendedNotifyProc", name);
        e = FindSymbol(conn, name, &sym, &cls);
    }
    if (e == noErr) {
        SetZone(SystemZone());
        gDMUPP = NewDMExtendedNotificationUPP(DMNotify);
        SetZone(oldZone);
        e = gDMUPP != NULL ? ((RegFn)sym)(gDMUPP, NULL, kFullNotify, NULL) : memFullErr;
    }
    LogF("Display Manager notifications: %s (%d)", e == noErr ? "registered (system-wide)" : "NOT registered", (int)e);
}


/* ---- install (called once, at startup, by init68k.c) ---------------------------------------------------------------- */

/* A file of this name in the Extensions folder (the QEMU test switches). */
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

long R3QA_Install(long mode)
{
    THz oldZone = GetZone();
    GDHandle gd;
    Boolean gpu, test;
    OSErr ge, gq;

    gT0 = TickCount();
    gLastSum = gT0;
    gLastFlush = gT0;
    gFSBusy = (volatile short *)0x0360;
    memset(&gS, 0, sizeof(gS));
    gS.magic = 'R3qa';
    gS.version = 4;                             /* 1.0b3: whyGpu at the end */
    gMode = (mode == kModeMeasure || mode == kModeOff) ? mode : kModeAccel;
    gS.mode = (UInt32)gMode;
    LogOpen();
    if (ExtFilePresent(QA_CAPTEST)) gLogCapNow = kLogTestCap;
    LogF("%s %s (built %s %s) at startup: mode %s", QA_NAME, QA_VER, __DATE__, __TIME__,
         gMode == kModeAccel ? "ACCELERATE" : gMode == kModeMeasure ? "MEASURE ONLY (Option held)" : "OFF (Control held)");
    if (gLogCapNow != kLogFileCap)
        LogF("CAP TEST (\"%s\" in the Extensions folder): this log stops at %ld bytes", QA_CAPTEST, gLogCapNow);
    if (gOldPrevEOF > 0)
        LogF("an old \"%s\" of %ld bytes was over the %ld-byte cap: deleted (%d)", QA_LOG_PREV, gOldPrevEOF,
             kLogFileCap, (int)gOldPrevErr);
    if (gPrevEOF > 0 && gPrevOver)
        LogF("the log had reached %ld bytes, over its %ld-byte cap: emptied, not kept (%d)", gPrevEOF, kLogFileCap,
             (int)gPrevErr);
    else if (gPrevEOF > 0 && gPrevErr == noErr)
        LogF("the log had reached %ld bytes: kept as \"%s\" (replacing an older one); this log starts here",
             gPrevEOF, QA_LOG_PREV);
    else if (gPrevEOF > 0)
        LogF("the log had reached %ld bytes and could not be kept as \"%s\" (error %d): emptied instead", gPrevEOF,
             QA_LOG_PREV, (int)gPrevErr);
    ge = NewGestaltValue('R3qa', (long)&gS);
    /* 1.0b3: R3xx RAVE may leave a frame's swap queued on the CP only if every QD Accel steps aside while the CP's queue
     * is on (GpuInUse). Said in every mode: off and measuring do not touch the engine at all */
    gq = NewGestaltValue('R3qc', 1);
    if (gMode == kModeOff) { LogF("nothing installed"); LogFlush(); return 0; }

    gpu = FindGPU();
    test = ExtFilePresent(QA_TEST);
    if (gpu) {
        UInt32 expect = (gDevice << 16) | 0x1002, le = RR(0x0F00), fb = RR(R_MC_FB_LOCATION), agp = RR(R_MC_AGP_LOCATION);
        const char *map = MapVerdict(fb, agp);
        LogF("GPU device 0x%04lX%s, VRAM BAR logical 0x%08lX (%lu MB), registers 0x%08lX; oracle 0xF00 = 0x%08lX (%s); "
             "MC_FB_LOCATION 0x%08lX (GPU 0x%08lX-0x%08lX), MC_AGP_LOCATION 0x%08lX", (unsigned long)gDevice,
             IsR3xx(gDevice) ? " (R3xx)" : " (NOT R3xx)", (unsigned long)gVramLog, (unsigned long)(gVramSize >> 20),
             (unsigned long)gMMIO, (unsigned long)le, le == expect ? "PASS" : "FAIL", (unsigned long)fb,
             (unsigned long)((fb & 0xFFFFUL) << 16), (unsigned long)((fb & 0xFFFF0000UL) | 0xFFFFUL), (unsigned long)agp);
        if (le != expect || !IsR3xx(gDevice)) gpu = false;
        else if (map != NULL) { LogF("memory map: %s; the engine is not touched", map); gpu = false; }
    }
    if (!gpu) {
        if (!test) { LogF("no usable R3xx: nothing installed"); LogFlush(); return 1; }
        LogF("TEST MODE (\"%s\" in the Extensions folder): no R3xx, so the patch goes in, measuring only", QA_TEST);
        gMode = kModeMeasure;
        gS.mode = (UInt32)gMode;
    } else {
        gHaveGPU = true;
        gd = GetMainDevice();
        if (gd != NULL && (**gd).gdPMap != NULL) (void)EnsureSurface(*(**gd).gdPMap);
        LogOtherScreens();
        gVerifyLeft = kVerifyStart;                     /* after the startup derive, which armed the per-change counts */
        gEdgeVerifyLeft = kVerifyEdge;
        gDetailLeft = kDetailStart;
        if (gMode == kModeAccel) {
            gEngine = EngineInit();
            if (gEngine) {
                gVBuf = (UInt8 *)NewPtrSys((Size)kVerifyRows * 2 * kRowMax);
                if (gVBuf)
                    LogF("verification: the first %d accelerated copies, the first %d after every screen change, the first "
                         "%d whose source runs past the screen's edge (%d after a change), then every %d; %d rows each",
                         kVerifyStart, kVerifyChange, kVerifyEdge, kVerifyEdgeChange, kVerifyEvery, kVerifyRows);
                else
                    LogF("verification: OFF (no system-heap memory for its buffer)");
            } else {
                LogF("the engine was not brought up: measuring only");
            }
        }
    }

    SetZone(SystemZone());                      /* the routine descriptor must outlive every application */
    gMyUPP = NewRoutineDescriptor((ProcPtr)(void (*)(void))MyCopyBits, uppCopyBitsProcInfo, kPowerPCISA);
    SetZone(oldZone);
    if (gMyUPP == NULL) { LogF("no routine descriptor: nothing installed"); LogFlush(); return 3; }
    gOldCopyBits = NGetTrapAddress(TRAP_COPYBITS, kToolboxTrapType);
    NSetTrapAddress(gMyUPP, TRAP_COPYBITS, kToolboxTrapType);
    gS.oldTrap = (UInt32)gOldCopyBits;
    gS.myUPP = (UInt32)gMyUPP;
    gS.trapAfterSet = (UInt32)NGetTrapAddress(TRAP_COPYBITS, kToolboxTrapType);
    LogF("CopyBits patched: was 0x%08lX, now 0x%08lX (ours 0x%08lX)%s; %s; Gestalt 'R3qa' %d, 'R3qc' %d (steps aside "
         "while the CP's queue is on); FSBusy %d", (unsigned long)gS.oldTrap, (unsigned long)gS.trapAfterSet,
         (unsigned long)gS.myUPP, gS.trapAfterSet == gS.myUPP ? "" : " MISMATCH",
         gMode == kModeAccel && gEngine ? "ACCELERATING" : "MEASURING ONLY", (int)ge, (int)gq, (int)FSBusyNow());
    RegisterDM();
    LogFlush();
    return 0;
}
