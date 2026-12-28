/*
 * rv_hw.c -- R3xx RAVE: the registers and VRAM through the CPU (DESIGN.md). Mac only.
 *
 * Registers are little-endian: lwbrx/stwbrx, then eieio (Engine Test v4's RR/WR, every 3D Test). The FIFO is
 * accounted in credits: a read of RBBM_STATUS (not a queued register: safe at any time) says how many slots are free,
 * and that many writes may follow without another read, because the engine only ever frees slots. QD Accel leaves the
 * engine idle when it returns, so credits held across its calls stay safe. Another copy of this engine does not (RAVE
 * loads one per process, and a process may yield with work queued): the shared block names the copy that wrote last
 * (gRvFifoOwner), and a copy that finds another's name there starts again from zero credits (review 1a).
 *
 * F3 (no eieio between vertex stores): PowerPC performs stores to caching-inhibited, guarded storage in program order
 * without it; the engine keeps an eieio before every status read so the read cannot pass the stores. Off until
 * R3xx RAVE Test has verified it here.
 *
 * Every wait is bounded (kTimeoutUs); a timeout calls RvFail (rv_main.c), which logs, stops the command processor if it
 * runs, resets the engine without it and turns the engine off. In a dry run (QEMU) gRvMMIO and gRvVRAM point at RAM:
 * RBBM_STATUS reads as 64 free and idle because rv_main.c stored it so, and nothing here knows the difference.
 *
 * THE RING (fast path F5, DESIGN.md "R3, step 2"). While rv_main.c has the ring on (inside a frame of an F5 context),
 * Fifo, Out and PortData write the command processor's ring in VRAM instead of the FIFO: rv_ring.c's packets, room
 * counted from RB_RPTR as credits are counted from RBBM_STATUS, committed (padded to 16 dwords, a fence, then RB_WPTR)
 * every RV_RING_COMMIT dwords at a packet boundary and whenever anything waits. The fence is a register read (CP Test
 * v2's sequence) or, with the AGP link's fast writes off, a read-back of what was written last ("the fence" below).
 * RvWaitIdle first lets the CP finish everything committed (RB_RPTR at the commit, its command stream idle, the FIFO
 * empty), then waits for idle as before, so every wait keeps its meaning. The ring's indices are in the shared block:
 * every process's copy continues one stream. A copy that takes the FIFO over from another (Claim) keeps the two
 * streams in order: its ring writes go after the other's MMIO writes have left the FIFO, and its MMIO writes after the
 * CP has finished the ring. In a dry run the CP is simulated: RB_RPTR follows RB_WPTR at each commit.
 *
 * The CP's own registers (RvCp*) are CP Test v2's sequences: the microcode load and read-back, the ring programmed as
 * r100_cp_init, the start, and the stop with its clean check; and the pause between frames with its resume, which
 * sets the ring's pointers again unless they are as left, because turning the queue off moves RB_RPTR on this chip
 * (hardware run 5: to 0 at the stop). Nothing here resets the CP. In a dry run the simulated CP zeroes RB_RPTR at a
 * pause and a stop, as this chip's stop did.
 *
 * HOST TEST (RV_HOST): hosttest/run.sh builds this file unchanged but for the register, VRAM-read and timebase
 * instructions below, against a simulated GPU and CP (hosttest/hwtest.c), and drives the ring path and the MMIO path
 * through the same sequences: the GPU must make the same writes in the same order either way, and the two streams never
 * mix. Its VRAM can land the CPU's stores late, as the iBook's does with fast writes off.
 */
#ifndef RV_HOST
#include <MacTypes.h>
#include <DriverServices.h>
#endif
#include "rv.h"
#include "../cp-test/r3xx_cp_ucode.h"           /* kR300Ucode: AMD's R300 microcode (MIT), checked by cp-test/hosttest */

#define kTimeoutUs 250000UL

volatile UInt8 *gRvMMIO = NULL;
volatile UInt8 *gRvVRAM = NULL;
RvAudit gRvAudit;                               /* the AlBook port: a dry run's ring check (Commit; lo/hi set by rv_main.c) */
UInt32 gRvPolls = 0, gRvStalls = 0, gRvDwords = 0, gRvWrites = 0, gRvTimeouts = 0;
UInt32 gRvIdleCount = 0;                        /* RvWaitIdle's successes in this copy (rv_main.c's TexQuiet) */
UInt32 gRvOpenEpisodes = 0, gRvOpenClosed = 0;  /* open-draw signatures held 1 ms or more; of those, closed */
static int gNoEieio = 0;
static int gCredit = 0;
volatile UInt32 *gRvFifoOwner = NULL;           /* &S->fifoOwner (rv_main.c sets it with the shared block) */
UInt32 gRvFifoMe = 0;                           /* this copy's number (RvInfo.me) */
/* the ring: this copy's dwords through it (packets and pads), its commits, and the time it waited for room and for
 * the CP to finish (timebase ticks) */
UInt32 gRvRingDw = 0, gRvCommits = 0, gRvRoomTB = 0, gRvDrainTB = 0;
#if RV_DIAG29
RvWaitTr gRvWaitTr;                             /* DIAG29: the last WaitRing (rv_main.c's capture at a timeout) */
#endif
#if RV_DIAG32
RvWt *gRvWT = NULL;                             /* AlBook run 32: &S->wt (rv_main.c SharedGet, R3RaveInit); NULL: none */
static int gWtQuiet = 0;                        /* 1: the re-init's put-back, whose writes are not the engine's own */

/* every register write in RV_WT_FIRST..RV_WT_END, by MMIO (WR) or into the ring (Out): its value, and that it was
 * written this boot and since the last 3D init. Vertex dwords (PortData) and PACKET3 bodies name no register */
static void WtNote(UInt32 off, UInt32 v)
{
    RvWt *w = gRvWT;
    UInt32 i, b;
    if (!w || gWtQuiet || off < RV_WT_FIRST || off >= RV_WT_END || (off & 3UL)) return;
    i = (off - RV_WT_FIRST) >> 2;
    b = 1UL << (i & 31UL);
    w->val[i] = v;
    w->ever[i >> 5] |= b;
    w->since[i >> 5] |= b;
}

void RvWtFrame(void)
{
    int i;
    if (!gRvWT) return;
    for (i = 0; i < RV_WT_N / 32; i++) gRvWT->since[i] = 0;
}

void RvWtQuiet(int on)
{
    gWtQuiet = on;
}
#endif
static int     gRing = 0;                       /* 1: Fifo, Out and PortData write the ring */
static RvRing *gR = NULL;                       /* the shared ring state (&S->ring: RvHwRingAttach) */
static RvRingW gRW;                             /* this copy's writer; gRW.w is kept equal to gR->w */
static int     gRingRoom = 0;                   /* ring dwords known free behind the CP's read pointer, less a pad */
/* written but not committed: committed at the next packet boundary once this many wait. RV_RING_COMMIT, or
 * RV_RING_COMMIT_BACK with the fence that reads back (RvHwFence); hosttest/hwtest.c also fills the ring with uncommitted
 * work through it, to see a wait for room commit first */
UInt32 gRvCommitDw = RV_RING_COMMIT;

/* THE FENCE between what the CPU wrote into VRAM and the GPU's reading it: before each RB_WPTR, and after each copy the
 * GPU is about to be sent to (RvHostFence). Two kinds, by the AGP link (rv_main.c FwGate, CpBringUp; rv_ring.c RvLinkRing
 * has the measurements):
 *   gBack 0, a register read (RBBM_STATUS: 3D Test v2, CP Test v2). Right with the link's fast writes on.
 *   gBack 1, what was written last read back through the aperture, the ring's last word and the last copy's. With fast
 *     writes off a register's read is answered while the last words still wait on their way into VRAM, and the CP fetches
 *     what was in their place: the lap before's packets, which stop it (iBook run 23). iBook run 29 [measured, R3xx Ring
 *     Test]: 42% of the commits behind the register read had such words, none of 127,016 behind the read-back.
 * The read-back is compared with what was stored: every commit's last word is its own number (RvRingMark), so a word still
 * on its way, or damaged, shows. It is then read again, up to kBackTries times, and counted (gRvBackLate: it came right;
 * gRvBackWrong: it did not, and the commit goes on as it would have): rv_main.c's last line of a context says so. */
#define kNoCopy     0xFFFFFFFFUL
#define kBackTries  256                         /* some 0.3 ms; after kBackFew wrong words, one more try each */
#define kBackFew    8
static int    gBack = 0;
static UInt32 gKickTicks = 0, gKickTB = 0;      /* RvHwKickSoon's wait in timebase ticks, and the last commit's time */
static UInt32 gCopyAt = kNoCopy, gCopyVal = 0;  /* gBack: the last dword RvCopyToVram stored since a fence: its VRAM
                                                 * offset, and the dword */
UInt32 gRvFenceTB = 0;                          /* the commits' fences and RB_WPTR stores, in timebase ticks */
UInt32 gRvBacks = 0, gRvBackLate = 0, gRvBackWrong = 0;
UInt32 gRvBackAt = 0, gRvBackGot = 0, gRvBackWant = 0;     /* the first wrong word: where, what it read, what was stored */

extern void RvFail(const char *what);           /* rv_main.c */
extern void RvFault(const char *what);          /* rv_main.c: not a timeout; the CP stopped, the engine off */
extern int  RvEngineOn(void);                   /* rv_main.c: the shared state is OK */
/* rv_main.c (F8): a queued swap is pending and the CP no longer runs the ring with its queue off (a sleep resets it):
 * the flight is given up (RvHwRingAbandon) and true returned, so the wait is not made. Asked by the two waits for the
 * CP (RingSettle, RingRoom), which every wait for the ring goes through (review 1) */
extern Boolean RvFlightLost(void);
/* rv_main.c: logs an open-draw episode (RvWaitIdle) with the status decoded */
extern void RvNoteOpenDraw(UInt32 sigSt, UInt32 intoUs, UInt32 heldUs, int how, UInt32 endSt, UInt32 afterUs);

UInt32 RR(UInt32 off);
void   WR(UInt32 off, UInt32 v);
void   RvHwFast(int noEieio);
void   RvHwForget(void);
UInt32 RvTB(void);
UInt32 RvElapsedUs(AbsoluteTime t0);
Boolean RvWaitIdle(void);
Boolean RvFinish2D(void);
void   RvHdpInvalidate(void);
void   RvHostFence(void);
void   RvEngineReset(UInt32 *before, UInt32 *after);
void   RvCopyToVram(UInt32 off, const void *src, UInt32 bytes);
void   RvHwRingAttach(RvRing *g);
void   RvHwRingReset(void);
int    RvHwRing(int on);
int    RvHwRingOn(void);
int    RvHwRingPending(void);
void   RvHwKick(void);
void   RvHwKickSoon(void);
void   RvHwFence(int back, UInt32 kickTicks);
int    RvHwFenceBack(void);
Boolean RvHwRingDrained(UInt32 usLimit);
void   RvHwRingDrop(void);
void   RvHwRingAbandon(void);
Boolean RvHwRingBusy(void);
void   RvCpRead(RvCpRegs *s);
void   RvCpReadLite(RvCpRegs *s);
int    RvCpUcodeLoad(int *firstBad, int *zeros);
Boolean RvCpProgram(UInt32 gpuAddr, UInt32 cntl, RvCpRegs *after);
UInt32 RvCpStart(void);
UInt32 RvCpPause(void);
int    RvCpResume(UInt32 gpuAddr, UInt32 cntl, RvCpRegs *after, int *how, UInt32 *csq, UInt32 *rptr, UInt32 *st);
void   RvCpUcodeWord(int i, UInt32 *gotH, UInt32 *gotL, UInt32 *wantH, UInt32 *wantL);
Boolean RvCpStop(RvCpRegs *after, Boolean *streamIdle);
void   RvRingFill(void);

#ifdef RV_HOST
UInt32 SimRR(UInt32 off);                       /* hosttest/hwtest.c */
UInt32 SimVR(UInt32 off);                       /* a dword of VRAM through the aperture */
void   SimWR(UInt32 off, UInt32 v);
void   SimWR8(UInt32 off, UInt8 v);             /* AlBook run 31: a byte store (CLOCK_CNTL_INDEX's low byte) */
UInt32 SimTB(void);
#endif

UInt32 RR(UInt32 off)
{
#ifdef RV_HOST
    return SimRR(off);
#else
    UInt32 v;
    __asm__ volatile("eieio\n\tlwbrx %0,%1,%2\n\teieio" : "=r"(v) : "b"(gRvMMIO), "r"(off) : "memory");
    return v;
#endif
}

void WR(UInt32 off, UInt32 v)
{
#if RV_DIAG32
    WtNote(off, v);
#endif
#ifdef RV_HOST
    SimWR(off, v);
#else
    __asm__ volatile("stwbrx %0,%1,%2\n\teieio" : : "r"(v), "b"(gRvMMIO), "r"(off) : "memory");
#endif
}

/* a dword of VRAM as the CPU reads it through the aperture, no byte order undone: after every store before it, before
 * every access after it (R3xx Ring Test's VR32 between its eieios) */
static UInt32 VR(UInt32 off)
{
#ifdef RV_HOST
    return SimVR(off);
#else
    UInt32 v;
    __asm__ volatile("eieio\n\tlwzx %0,%1,%2\n\teieio" : "=r"(v) : "b"(gRvVRAM), "r"(off) : "memory");
    return v;
#endif
}

/* AlBook run 31: one byte of a register, the least significant at off (registers are little-endian), as radeonfb's
 * OUTREG8 and Sleep Trace's GpuWr8 store CLOCK_CNTL_INDEX's low byte */
static void WR8(UInt32 off, UInt8 v)
{
#ifdef RV_HOST
    SimWR8(off, v);
#else
    *(gRvMMIO + off) = v;
    __asm__ volatile("eieio" : : : "memory");
#endif
}

void RvHwFast(int noEieio)
{
    gNoEieio = noEieio;
}

/* after anything that may have used the engine without telling us (a reset, an idle wait we did not do ourselves) */
void RvHwForget(void)
{
    gCredit = 0;
}

static void    RingView(void);
static Boolean FifoEmpty(const char *why);
static Boolean RingSettle(const char *why);

/* Another copy of the engine (another process) wrote since this one did. Through MMIO: its writes leave the FIFO before
 * anything of this copy's goes through the ring. Through the ring: this copy's packets continue after its packets, in
 * the same stream; and before this copy writes through MMIO, the CP finishes the ring, committing what the other copy
 * wrote and did not commit (whole packets: the stream stays in order). */
static void Handover(void)
{
    int otherRing = gR && gR->lastRing;
    *gRvFifoOwner = gRvFifoMe;
    gCredit = 0;
    gRingRoom = 0;
    if (gR) gR->handovers++;                    /* F8: a queued swap's gate says nothing after another copy's writes */
    if (gRing) {
        RingView();
        if (!otherRing) (void)FifoEmpty("waiting for another process's register writes to leave the FIFO");
    } else if (gR && gR->up && gR->w != gR->done) {
        (void)RingSettle("waiting for the command processor to finish another process's ring");
    }
    if (gR) gR->lastRing = (UInt32)gRing;
}

/* the credits (and ring room) are this copy's only while no other copy wrote since: claim the FIFO before writing.
 * First: this copy's ring was left on (a frame open, F8's queued swap, QASync between frames) and another copy has
 * since paused the queue or given the ring up (an abandon, a stop): that copy finished the stream first (rv_main.c's
 * RingOff pauses only with nothing pending; an abandon leaves nothing to finish), so this copy goes on through MMIO.
 * Continuing the ring would commit to a queue that is off, and wait for ever; QABusy would read RB_RPTR, which the
 * pause moves, as work never done. Asked at every write, not only at a handover: a pause or an abandon writes nothing
 * through the FIFO, so the copy that made it need not have taken the FIFO over (review 3b) */
static void Claim(void)
{
    if (gRing && gR && (gR->paused || !gR->up)) {
        gRing = 0;
        gRW.held = 0;
        gRingRoom = 0;
    }
    if (gRvFifoOwner && *gRvFifoOwner != gRvFifoMe) Handover();
}

UInt32 RvTB(void)
{
#ifdef RV_HOST
    return SimTB();
#else
    UInt32 t;
    __asm__ volatile("mftb %0" : "=r"(t));
    return t;
#endif
}

/* microseconds since t0 (Driver Services: a positive Duration is milliseconds, a negative one microseconds) */
UInt32 RvElapsedUs(AbsoluteTime t0)
{
    Duration d = AbsoluteDeltaToDuration(UpTime(), t0);
    return d < 0 ? (UInt32)(-d) : (UInt32)d * 1000UL;
}

/* credits until at least n slots are known free; false after a timeout (the engine is then off) */
static Boolean Refill(int n)
{
    AbsoluteTime t0;
    UInt32 st;
    if (!RvEngineOn()) return false;
    st = RR(R_RBBM_STATUS);
    gRvPolls++;
    if ((int)(st & RBBM_FIFO_MASK) >= n) { gCredit = (int)(st & RBBM_FIFO_MASK); return true; }
    gRvStalls++;
    t0 = UpTime();
    for (;;) {
        st = RR(R_RBBM_STATUS);
        gRvPolls++;
        if ((int)(st & RBBM_FIFO_MASK) >= n) { gCredit = (int)(st & RBBM_FIFO_MASK); return true; }
        if (RvElapsedUs(t0) > kTimeoutUs) break;
    }
    gCredit = 0;
    gRvTimeouts++;
    RvFail("waiting for FIFO slots");
    return false;
}

static UInt32  RingPending(void);
static void    Commit(void);
static Boolean RingRoom(UInt32 k);

/* room for n register writes: n FIFO slots, or 2n ring dwords (a PACKET0 and its value each); the ring is committed
 * here, between sequences, once RV_RING_COMMIT dwords wait */
Boolean Fifo(int n)
{
    Claim();
    if (gRing) {
        if (RingPending() >= gRvCommitDw) Commit();
        if (RingRoom(2UL * (UInt32)n)) return true;
        if (gRing || !RvEngineOn()) return false;   /* a timeout: the engine is off */
        /* F8: the wait for room found the CP a sleep had reset, and the ring was given up (RvFlightLost): the
         * sequence goes on through MMIO, as every write after it does */
    }
    if (gCredit < n && !Refill(n)) return false;
    gCredit -= n;
    return true;
}

void Out(UInt32 reg, UInt32 v)
{
    if (gRing) {
        int k = RvRingOut(&gRW, reg, v);
        if (k < 0) { RvFault("a register address the ring's PACKET0 cannot carry"); return; }
        gR->w = gRW.w;
        gRvRingDw += (UInt32)k;
        gRvWrites++;
#if RV_DIAG32
        WtNote(reg, v);                         /* VAP_VF_CNTL too, though the ring holds it for the draw's packet */
#endif
        return;
    }
    if (!RvEngineOn()) return;                  /* a failure in the middle of a sequence: the rest of it is not written */
    WR(reg, v);
    gRvWrites++;
}

/* P1c: a PACKET3 other than a draw (3D_CLEAR_ZMASK), through the ring only: there is no MMIO form of a packet, so with
 * the ring off this writes nothing and says so (the caller draws its clear instead). Room for a held VF_CNTL too */
Boolean Packet3(UInt32 op, const UInt32 *body, UInt32 n)
{
    int k;
    Claim();
    if (!gRing) return false;
    if (!RingRoom(n + 3UL)) return false;
    k = RvRingPkt3(&gRW, op, body, n);
    if (k < 0) { RvFault("a PACKET3 the ring could not take"); return false; }
    gR->w = gRW.w;
    gRvRingDw += (UInt32)k;
    gRvWrites++;
    if (RingPending() >= gRvCommitDw) Commit();
    return true;
}

/* vertex dwords to VAP_PORT_DATA0: as many at a time as the credits allow; through the ring, the whole draw as one
 * 3D_DRAW_IMMD_2 with the VAP_VF_CNTL that Out held */
Boolean PortData(const UInt32 *w, UInt32 n)
{
    volatile UInt8 *m = gRvMMIO;
    UInt32 off = R3D_VAP_PORT_DATA0;
    Claim();
    if (gRing) {
        int k;
        if (n == 0) return true;
        if (!gRW.held || n > CP_IMMD_MAX_VTX_DW) {
            RvFault(gRW.held ? "a draw of more vertex dwords than 3D_DRAW_IMMD_2 carries" :
                    "vertex data with no VAP_VF_CNTL before it");
            return false;
        }
        if (!RingRoom(n + 2UL)) return false;
        k = RvRingVerts(&gRW, w, n);
        if (k < 0) { RvFault("vertex data the ring could not take"); return false; }
        gR->w = gRW.w;
        gRvRingDw += (UInt32)k;
        gRvDwords += n;
        if (RingPending() >= gRvCommitDw) Commit();
        return true;
    }
    while (n) {
        UInt32 k, i;
        if (gCredit <= 0 && !Refill(1)) return false;
        k = n < (UInt32)gCredit ? n : (UInt32)gCredit;
#ifdef RV_HOST
        (void)m;
        for (i = 0; i < k; i++) SimWR(off, w[i]);
#else
        if (gNoEieio) {
            for (i = 0; i < k; i++)
                __asm__ volatile("stwbrx %0,%1,%2" : : "r"(w[i]), "b"(m), "r"(off) : "memory");
        } else {
            for (i = 0; i < k; i++)
                __asm__ volatile("stwbrx %0,%1,%2\n\teieio" : : "r"(w[i]), "b"(m), "r"(off) : "memory");
        }
#endif
        gCredit -= (int)k;
        gRvDwords += k;
        w += k;
        n -= k;
    }
    return true;
}

/* An OPEN DRAW: everything sent, every block idle but GA. AMD (R5xx guide 10.2.3): a draw is closed only by a later
 * write to SC or a block after it; until then SC and RS never go idle and RBBM_STATUS shows GA busy for ever.
 * rv_main.c closes its draws before every wait (WaitIdle3D); this is the net under that: the signature is closed here
 * with X's own SC write (SC_CLIP_RULE's value, as Finish3D writes it) and reported, rather than taken for a hang.
 * Hardware run 1 (S13) met exactly this, RBBM_STATUS 0x84000140, and the reset that followed left the engine wedged
 * (GA and VAP busy) before the Mac froze.
 *
 * Hardware run 2 (UT at 1024x768): the net as it was then (ANY poll showing the signature once the wait was 1 ms old)
 * fired on waits that came straight after Finish3D's close and big draws, and every one ended in idle with no timeout.
 * Either a long draw can read as "only GA busy", or the close had not reached SC: the log could not tell. So the
 * signature must now hold CONTINUOUSLY (an episode): kOpenMinUs and the episode is counted and reported (rv_main.c logs
 * the first few with the status decoded and how they ended); kOpenGraceUs and X's SC write is sent, and the time from
 * that write to idle says which it was. QABusy no longer relies on this: it closes first (RvSeqClose). */
#define kOpenMinUs   1000UL
#define kOpenGraceUs 4000UL

/* (the CP's command stream busy is not an open draw either: the CP still has writes to make) */
static int OpenDraw(UInt32 st)
{
    return (st & RBBM_FIFO_MASK) >= 64 && (st & RBBM_GA_BUSY) && !(st & (RBBM_OTHER_BUSY | RBBM_CP_CMDSTRM));
}

static void CloseDraw(void)
{
    WR(R3D_SC_CLIP_RULE, 0xAAAAUL);             /* one slot of an empty FIFO; the credits are counted again after */
    gCredit = 0;
    gRvDrawOpen = 0;
}

/* an episode is over. how: 0 it ended in idle by itself; 1 it held kOpenGraceUs and was closed (endSt: the first
 * status after the write; afterUs: the write to idle); -1 it ended with other blocks busy again. Short ones are normal
 * moments of a draw and are not counted. */
static void Episode(UInt32 sigSt, UInt32 intoUs, UInt32 heldUs, int how, UInt32 endSt, UInt32 afterUs)
{
    if (heldUs < kOpenMinUs) return;
    gRvOpenEpisodes++;
    if (how == 1) gRvOpenClosed++;
    RvNoteOpenDraw(sigSt, intoUs, heldUs, how, endSt, afterUs);
}

/* the FIFO empty and the engine idle (RBBM_STATUS GUI_ACTIVE clear); with the ring on, the CP has first finished
 * everything written to it (RingSettle commits it). gRvIdleCount counts the successes: a texture drawn before the
 * latest one can no longer be read by the GPU (rv_main.c's TexQuiet). */
Boolean RvWaitIdle(void)
{
    AbsoluteTime t0, ts, tc;
    UInt32 st, sigSt = 0, intoUs = 0, heldUs = 0, afterSt = 0;
    int sig = 0, closed = 0, afterSeen = 0;
    if (!RvEngineOn()) return false;
    Claim();
    if (!RvEngineOn()) return false;            /* the handover's wait failed: the engine is off, nothing more is written */
    if (gRing && gR->w != gR->done && !RingSettle("waiting for the command processor to finish the ring")) return false;
    t0 = ts = tc = UpTime();
    for (;;) {
        st = RR(R_RBBM_STATUS);
        gRvPolls++;
        if (closed && !afterSeen) { afterSt = st; afterSeen = 1; }
        if ((st & RBBM_FIFO_MASK) >= 64 && !(st & RBBM_GUI_ACTIVE)) {
            if (sig) Episode(sigSt, intoUs, closed ? heldUs : RvElapsedUs(ts), closed, closed ? afterSt : st,
                             closed ? RvElapsedUs(tc) : 0);
            gRvIdleCount++;
            gCredit = 64;
            return true;
        }
        if (OpenDraw(st)) {
            if (!sig) {
                sig = 1;
                ts = UpTime();
                sigSt = st;
                intoUs = RvElapsedUs(t0);
            } else if (!closed && (heldUs = RvElapsedUs(ts)) > kOpenGraceUs) {
                CloseDraw();
                closed = 1;
                tc = UpTime();
            }
        } else if (sig && !closed) {            /* the GPU went on with other blocks: not open */
            Episode(sigSt, intoUs, RvElapsedUs(ts), -1, st, 0);
            sig = 0;
        }
        if (RvElapsedUs(t0) > kTimeoutUs) break;
    }
    gCredit = 0;
    gRvTimeouts++;
    RvFail(closed ? "waiting for the engine to go idle, AFTER closing an open draw" : "waiting for the engine to go idle");
    return false;
}

/* QD Accel 1.0b2's Finish (3D Test v2's Finish2D): idle, the 2D destination cache flushed (BUSY polled, only while
 * idle), the HDP read buffer invalidated so the CPU's next VRAM reads see what the engine wrote */
Boolean RvFinish2D(void)
{
    AbsoluteTime t0;
    if (!RvWaitIdle()) return false;
    WR(R2D_DSTCACHE_CTLSTAT, R2D_DC_FLUSH_ALL);
    if (!RvWaitIdle()) return false;
    t0 = UpTime();
    while (RR(R2D_DSTCACHE_CTLSTAT) & R2D_DC_BUSY)
        if (RvElapsedUs(t0) > kTimeoutUs) {
            gRvTimeouts++;
            RvFail("waiting for the 2D destination cache");
            return false;
        }
    RvHdpInvalidate();
    return true;
}

/* DRM's R300 fence: HOST_PATH_CNTL | HDP_READ_BUFFER_INVALIDATE, then the original value (not a queued register) */
void RvHdpInvalidate(void)
{
    UInt32 hp = RR(R_HOST_PATH_CNTL);
    WR(R_HOST_PATH_CNTL, hp | HDP_READ_BUFFER_INVALIDATE);
    (void)RR(R_HOST_PATH_CNTL);
    WR(R_HOST_PATH_CNTL, hp);
    (void)RR(R_HOST_PATH_CNTL);
}

/* gBack's fence: the dword at VRAM offset `off` read back until it reads as it was stored (want, as it stands in VRAM).
 * The branch on what was read also keeps every later store, RB_WPTR's first, behind the read: the PowerPC makes no store
 * before it knows a branch (R3xx Ring Test's read-back does the same) */
static void ReadBack(UInt32 off, UInt32 want)
{
    UInt32 v = VR(off);
    int k;
    gRvBacks++;
    if (v == want) return;
    for (k = gRvBackWrong < kBackFew ? kBackTries : 1; k > 0; k--) {
        v = VR(off);
        if (v == want) { gRvBackLate++; return; }
    }
    if (gRvBackWrong++ == 0) { gRvBackAt = off; gRvBackGot = v; gRvBackWant = want; }
}

/* the last copy's end read back (RvCopyToVram notes it), once a copy */
static void CopyBack(void)
{
    UInt32 at = gCopyAt;
    if (at == kNoCopy) return;
    gCopyAt = kNoCopy;
    ReadBack(at, gCopyVal);
}

/* after the CPU wrote VRAM, before the engine is sent to read it: a register read, so the posted writes are out (3D Test
 * v2), or with fast writes off the copy's end read back */
void RvHostFence(void)
{
    if (gBack && gCopyAt != kNoCopy) {
        CopyBack();
        return;
    }
    (void)RR(R_RBBM_STATUS);
}

/* which fence (rv_main.c, from the link: "the fence" above), and with the read-back how long after a commit the next
 * call's end commits (RvHwKickSoon), in timebase ticks. Asked between packets only. Words written and not committed yet
 * are the next commit's, whose fence covers them whichever it is */
void RvHwFence(int back, UInt32 kickTicks)
{
    back = back != 0;
    if (back != gBack) gCopyAt = kNoCopy;
    gBack = back;
    gKickTicks = back ? kickTicks : 0;
    gRvCommitDw = back ? RV_RING_COMMIT_BACK : RV_RING_COMMIT;
}

int RvHwFenceBack(void)
{
    return gBack;
}

/* 3D Test v2's EngineReset: X's R300 bits WITHOUT the CP (DRM r300.c: resetting it can hard-lock the machine), plus GA,
 * held 500 ms and released as Linux's r300_asic_reset() does, then the HDP soft reset. Judged by the caller from
 * *after's GA_BUSY (26) and VAP_BUSY (20). */
#define kResetBits 0x207EUL                     /* HI(1) VAP(2) RE(3) PP(4) E2(5) RB(6) GA(13) */
void RvEngineReset(UInt32 *before, UInt32 *after)
{
    UInt32 soft = RR(R_RBBM_SOFT_RESET), hp = RR(R_HOST_PATH_CNTL);
    AbsoluteTime t0;
    *before = RR(R_RBBM_STATUS);
    WR(R_RBBM_SOFT_RESET, soft | kResetBits);
    (void)RR(R_RBBM_SOFT_RESET);
    t0 = UpTime();
    while (RvElapsedUs(t0) < 500000UL) { }
    WR(R_RBBM_SOFT_RESET, soft & ~kResetBits);
    (void)RR(R_RBBM_SOFT_RESET);
    t0 = UpTime();
    while (RvElapsedUs(t0) < 1000UL) { }
    WR(R_HOST_PATH_CNTL, hp | HDP_SOFT_RESET);
    (void)RR(R_HOST_PATH_CNTL);
    WR(R_HOST_PATH_CNTL, hp);
    *after = RR(R_RBBM_STATUS);
    gCredit = 0;
}

/* ==== AlBook run 31: the PLL registers (rv_main.c's clocks: ClkForce, ClkPutBack) ==================================
 * The PLL file is behind two registers, an index and a data port, used in the order every driver of this chip uses them
 * (X.Org's RADEONINPLL and RADEONOUTPLL, Linux's __INPLL and __OUTPLL), with the guards that Sleep Trace, a probe of mine,
 * put round them and that ran on the AlBook (its 1.9 to 2.1): CLOCK_CNTL_INDEX's low byte stored and read back, then CLOCK_CNTL_DATA,
 * then the index read again. ATI's display driver uses the index too (Sleep Trace found it on VCLK_ECP_CNTL at launch,
 * on P2PLL_CNTL before a sleep and on CLK_PWRMGT_CNTL after the wake, run 26), and an application cannot hold
 * interrupts off. So: an index that does not read back as stored (bit 6 aside) means the access is not made
 * (RV_PLL_IDX); one that moved during it means a value read is not used, and a word stored may have gone to the
 * register the index then named (RV_PLL_MOVED). A store ends with write enable off again, read back (RV_PLL_LATE if
 * not ours then: the word went where it should, but someone stored to the index after it). *idx: the index as last
 * read. The RV350 needs none of the PLL errata (Linux r100_errata, r300_errata: RV100, RS100, RS200, RV200 and R300
 * A11 only). In a dry run gRvDryPll points at the shared block's simulated PLL file: the index goes to the simulated
 * registers as it would to a card's, the data to that file. */
volatile UInt32 *gRvDryPll = NULL;

UInt32 RvPllIndex(void)
{
    return RR(R_CLOCK_CNTL_INDEX);
}

/* the index's low byte back as found (bits 8-9, the display's PPLL_DIV_SEL, are never stored), then read back: what
 * it reads is returned for the caller to judge (rv_main.c ClkIndexBack, as the guards judge an index: its low byte,
 * bit 6 aside). Discarded, a put-back that did not land, or an access that took the index right after it, would leave
 * no trace (run 31's review, 2026-12-14) */
UInt32 RvPllIndexPut(UInt32 idx)
{
    WR8(R_CLOCK_CNTL_INDEX, (UInt8)(idx & 0xFFUL));
    return RR(R_CLOCK_CNTL_INDEX);
}

static UInt32 PllIdxStore(UInt32 want)
{
    WR8(R_CLOCK_CNTL_INDEX, (UInt8)want);
    return RR(R_CLOCK_CNTL_INDEX);
}

int RvPllRead(UInt32 reg, UInt32 *v, UInt32 *idx)
{
    UInt32 want = reg & PLL_ADDR_MASK, d;
    *idx = PllIdxStore(want);
    if ((*idx & 0xBFUL) != want) return RV_PLL_IDX;
    d = gRvDryPll ? gRvDryPll[want] : RR(R_CLOCK_CNTL_DATA);
    *idx = RR(R_CLOCK_CNTL_INDEX);
    if ((*idx & 0xBFUL) != want) return RV_PLL_MOVED;
    *v = d;
    return RV_PLL_OK;
}

int RvPllWrite(UInt32 reg, UInt32 v, UInt32 *idx)
{
    UInt32 want = (reg & PLL_ADDR_MASK) | PLL_WR_EN;
    *idx = PllIdxStore(want);
    if ((*idx & 0xBFUL) != want) return RV_PLL_IDX;
    if (gRvDryPll) gRvDryPll[reg & PLL_ADDR_MASK] = v;
    else WR(R_CLOCK_CNTL_DATA, v);
    *idx = RR(R_CLOCK_CNTL_INDEX);              /* also makes the store before the next one */
    if ((*idx & 0xBFUL) != want) return RV_PLL_MOVED;
    *idx = PllIdxStore(reg & PLL_ADDR_MASK);
    if ((*idx & 0xBFUL) != (reg & PLL_ADDR_MASK)) return RV_PLL_LATE;
    return RV_PLL_OK;
}

/* RAM to VRAM: 64-bit stores when both sides are 8-byte aligned (one bus transaction each), after one 32-bit store when
 * both start 4 bytes off (P2e.1's runs, which end at their vertices); else 32-bit. The copy is bit-exact (FP loads and
 * stores do not touch the bits) and writes nothing outside [off, off + bytes). The caller fences (RvHostFence, or the
 * commit of the draw that reads it) before the engine reads: with fast writes off that fence reads the copy's last
 * dword back, so it is noted here. */
void RvCopyToVram(UInt32 off, const void *src, UInt32 bytes)
{
    volatile UInt8 *d = gRvVRAM + off;
    UInt32 i, n;
    if (gBack && bytes >= 4 && (off & 3UL) == 0) {
        n = (bytes & ~3UL) - 4UL;
        gCopyAt = off + n;
        gCopyVal = *(const UInt32 *)((const UInt8 *)src + n);
    }
    if (bytes >= 4 && ((UInt32)d & 7) == 4 && ((UInt32)src & 7) == 4) {
        *(volatile UInt32 *)d = *(const UInt32 *)src;
        d += 4;
        src = (const UInt8 *)src + 4;
        bytes -= 4;
    }
    if ((((UInt32)d | (UInt32)src) & 7) == 0) {
        volatile double *dd = (volatile double *)d;
        const double *ss = (const double *)src;
        n = bytes >> 3;
        for (i = 0; i < n; i++) dd[i] = ss[i];
        d += n << 3;
        src = (const UInt8 *)src + (n << 3);
        bytes -= n << 3;
    }
    {
        volatile UInt32 *dw = (volatile UInt32 *)d;
        const UInt32 *sw = (const UInt32 *)src;
        n = bytes >> 2;
        for (i = 0; i < n; i++) dw[i] = sw[i];
        d += n << 2;
        src = (const UInt8 *)src + (n << 2);
        bytes -= n << 2;
    }
    for (i = 0; i < bytes; i++) d[i] = ((const UInt8 *)src)[i];
}


/* ==== the ring (F5) ================================================================================================= */

void RvHwRingAttach(RvRing *g)
{
    gR = g;
    gRing = 0;
    gRingRoom = 0;
    gRW.base = NULL;
    gRW.size = 0;
    gRW.w = 0;
    gRW.held = 0;
}

/* this copy's writer on the shared ring, where the stream stands */
static void RingView(void)
{
    gRW.base = (volatile UInt32 *)(gRvVRAM + gR->off);
    gRW.size = gR->dwords;
    gRW.w = gR->w;
}

/* the ring the CP was just programmed with (RB_RPTR = RB_WPTR = 0): nothing written, committed or pending */
void RvHwRingReset(void)
{
    gR->w = gR->committed = gR->done = 0;
    RingView();
    gRW.held = 0;
    gRingRoom = 0;
    gCopyAt = kNoCopy;                          /* (a copy from before a sleep is no longer there to be read back) */
#if RV_DIAG29
    RvDiagRingReset();                          /* DIAG29: the fence map starts again at offset 0 */
#endif
}

/* every slot a no-op (RV_RING_NOP: a PACKET2 in any byte order), then the CPU's writes out: whatever the CP fetches that
 * the engine did not write is a no-op (CP Test v2's rule). Before the ring is programmed. */
void RvRingFill(void)
{
    volatile UInt32 *b = (volatile UInt32 *)(gRvVRAM + gR->off);
    UInt32 i, nop = RvRingLE(RV_RING_NOP);
    for (i = 0; i < gR->dwords; i++) b[i] = nop;
    if (gBack) ReadBack(gR->off + 4UL * (gR->dwords - 1UL), nop);
    else RvHostFence();
}

static UInt32 RingPending(void)
{
    return (gR->w - gR->committed) & (gR->dwords - 1UL);
}

/* ring dwords free now (RB_RPTR read), less a pad's worth, so a commit's no-ops always fit */
static int RingFreeNow(void)
{
    UInt32 f = RvRingFree(RR(R_CP_RB_RPTR) & RB_PTR_MASK, gRW.w, gRW.size);
    gRvPolls++;
    return f > RV_RING_ALIGN ? (int)(f - RV_RING_ALIGN) : 0;
}

/* What is written goes to the CP: padded with no-ops to 16 dwords (Linux), the CPU's writes in VRAM before RB_WPTR ("the
 * fence" above: a register read, or the last copy's end and this commit's own last word read back), then RB_WPTR. Only
 * between packets (every caller is). CP Test v2's C2c found every slot of a ring in VRAM coherent behind the register
 * read; it ran on the 9600, whose link has fast writes on, and the iBook's with them off does not (run 29). */
static void Commit(void)
{
    UInt32 p, mark, tb0;
    if (gRW.w == gR->committed) return;
    mark = RvRingMark(gRvCommits + 1UL);
    p = gBack ? RvRingPadMark(&gRW, mark) : RvRingPad(&gRW);
    gR->w = gRW.w;
    gRingRoom -= (int)p;
    gRvRingDw += p;
    tb0 = RvTB();
    if (gBack) {
        CopyBack();
        ReadBack(gR->off + 4UL * ((gRW.w - 1UL) & (gRW.size - 1UL)), RvRingLE(mark));
    } else {
        RvHostFence();
    }
    WR(R_CP_RB_WPTR, gRW.w);
    gKickTB = RvTB();
    gRvFenceTB += gKickTB - tb0;
    if (gR->dry) {
        WR(R_CP_RB_RPTR, gRW.w);                    /* the simulated CP takes everything at once */
        (void)RvRingAudit(gRW.base, gRW.size, gR->committed, gRW.w, &gRvAudit);    /* the AlBook port (counted there) */
    }
    gR->committed = gRW.w;
    gRvCommits++;
}

/* room for k dwords and a pad: known, or read from RB_RPTR, or waited for after a commit (the CP frees room only up to
 * the last commit); false after a timeout (the engine is then off), or (F8) when the wait would be for a CP that a
 * sleep reset with a queued swap pending: the ring is then given up (RvFlightLost), and the ring is off when this
 * returns (Fifo goes on through MMIO). The bound is on progress, as Refill's is per FIFO slot: 250 ms in which the CP
 * frees nothing. */
static Boolean RingRoom(UInt32 k)
{
    AbsoluteTime t0;
    UInt32 tb0;
    int last;
    if (gRingRoom >= (int)k) { gRingRoom -= (int)k; return true; }
    if (!RvEngineOn() || !gR->up) return false;     /* another process's failure stopped the CP */
    gRingRoom = RingFreeNow();
    if (gRingRoom >= (int)k) { gRingRoom -= (int)k; return true; }
    if (RvFlightLost()) return false;               /* F8: nothing the reset CP takes will ever free room */
    gRvStalls++;
    Commit();
    tb0 = RvTB();
    t0 = UpTime();
    last = gRingRoom;
    for (;;) {
        gRingRoom = RingFreeNow();
        if (gRingRoom >= (int)k) break;
        if (gRingRoom != last) { last = gRingRoom; t0 = UpTime(); }    /* the CP took more: the bound starts again */
        if (RvElapsedUs(t0) > kTimeoutUs) {
            gRvRoomTB += RvTB() - tb0;
            gRingRoom = 0;
            gRvTimeouts++;
            RvFail("waiting for room in the ring");
            return false;
        }
    }
    gRvRoomTB += RvTB() - tb0;
    gRingRoom -= (int)k;
    return true;
}

/* RB_RPTR at the last commit, the CP's command stream idle and the FIFO empty: the CP has made every write the ring
 * asked for (r100_cp_wait_for_idle polls CP_CMDSTRM_BUSY). Bounded on progress, as Refill is per FIFO slot: usLimit in
 * which neither RB_RPTR nor the FIFO's free count moves (a full ring of queued work may take longer than usLimit in
 * all, and is not a hang). The time counts as draining. */
static Boolean WaitRing(UInt32 usLimit)
{
    AbsoluteTime t0 = UpTime();
    UInt32 tb0 = RvTB(), r, st, lastR = 0xFFFFFFFFUL, lastF = 0xFFFFFFFFUL;
    Boolean ok;
#if RV_DIAG29
    /* DIAG29: where the CP stood as the wait began. SCRATCH_REG0 is read with the engine perhaps busy, as ATI's
     * ATIResManager polls its stamps there (ARMQSTimeStampElapsed)
     * and Linux's radeon its fences on an AGP card, its lockup check included
     * (rv_main.c DiagStall) */
    gRvWaitTr.state = 1;
    gRvWaitTr.waits++;
    gRvWaitTr.polls = 0;
    gRvWaitTr.startTB = gRvWaitTr.lastTB = tb0;
    gRvWaitTr.endTB = 0;
    gRvWaitTr.r0 = gRvWaitTr.lastR = RR(R_CP_RB_RPTR) & RB_PTR_MASK;
    gRvWaitTr.s0 = RR(R_SCRATCH_REG0);
    gRvWaitTr.f0 = gRvWaitTr.lastF = RR(R_RBBM_STATUS) & RBBM_FIFO_MASK;
#endif
    for (;;) {
        r = RR(R_CP_RB_RPTR) & RB_PTR_MASK;
        st = RR(R_RBBM_STATUS);
        gRvPolls++;
#if RV_DIAG29
        gRvWaitTr.polls++;
#endif
        if (r == gR->committed && !(st & RBBM_CP_CMDSTRM) && (st & RBBM_FIFO_MASK) >= 64) { ok = true; break; }
        if (r != lastR || (st & RBBM_FIFO_MASK) != lastF) {
            lastR = r;
            lastF = st & RBBM_FIFO_MASK;
            t0 = UpTime();
#if RV_DIAG29
            gRvWaitTr.lastTB = RvTB();
            gRvWaitTr.lastR = r;
            gRvWaitTr.lastF = lastF;
#endif
        }
        if (RvElapsedUs(t0) > usLimit) { ok = false; break; }
    }
    gRvDrainTB += RvTB() - tb0;
#if RV_DIAG29
    gRvWaitTr.endTB = RvTB();
    gRvWaitTr.state = ok ? 2 : 3;
#endif
    return ok;
}

/* everything written committed, and finished by the CP; a timeout turns the engine off (RvFail). F8: first, a queued
 * swap pending on a CP that a sleep reset is given up (RvFlightLost), and there is then nothing left to wait for:
 * every wait for the ring comes here (RvWaitIdle, the ring off, another copy's handover), so a context's deletion, a
 * dead process's sweep or another process's first write after a wake does not wait 250 ms for a commit the CP will
 * never fetch, and turn the engine off (review 1) */
static Boolean RingSettle(const char *why)
{
    if (RvFlightLost()) return true;
    RingView();
    Commit();
    if (WaitRing(kTimeoutUs)) {
        gR->done = gR->committed;
        return true;
    }
    gRvTimeouts++;
    RvFail(why);
    return false;
}

/* the FIFO empty: every register write made through MMIO has left it (an open draw does not hold the FIFO) */
static Boolean FifoEmpty(const char *why)
{
    AbsoluteTime t0 = UpTime();
    for (;;) {
        UInt32 st = RR(R_RBBM_STATUS);
        gRvPolls++;
        if ((st & RBBM_FIFO_MASK) >= 64) return true;
        if (RvElapsedUs(t0) > kTimeoutUs) break;
    }
    gRvTimeouts++;
    RvFail(why);
    return false;
}

/* The output path: the ring (1) or MMIO (0). On: this copy's MMIO writes have left the FIFO before the ring's are made
 * (whether the CP's writes and the host's share one queue is not documented, so neither may overtake the other). Off:
 * the CP finishes the ring first. Returns whether the ring is on now. */
int RvHwRing(int on)
{
    if (!on) {
        /* the CP finishes the ring first; not when the engine is off or another process's failure stopped the CP (its
         * work is then abandoned, and waiting would only spin) */
        if (gRing && gR->w != gR->done && gR->up && RvEngineOn())
            (void)RingSettle("waiting for the command processor to finish the ring");
        gRing = 0;
        if (gR && gRvFifoOwner && *gRvFifoOwner == gRvFifoMe) gR->lastRing = 0;
        return 0;
    }
    if (gRing) return 1;
    if (!gR || !gR->up || !RvEngineOn()) return 0;
    Claim();
    if (!gR->up || !FifoEmpty("waiting for the FIFO to empty before the ring")) return 0;
    RingView();
    gRW.held = 0;
    gRingRoom = 0;
    gRing = 1;
    gR->lastRing = 1;
    return 1;
}

int RvHwRingOn(void)
{
    return gRing;
}

/* P1c: will a PACKET3 go now? This copy's ring on after the claim every write makes (another copy may have paused it
 * since): a sequence that ends in one asks before it writes anything (rv_seq.c RvSeqZMaskClear) */
int RvHwRingReady(void)
{
    Claim();
    return gRing;
}

/* the ring may hold work the CP has not been seen to finish */
int RvHwRingPending(void)
{
    return gR && gR->up && gR->w != gR->done;
}

/* whatever is written goes to the CP now (rv_main.c, at a frame's end and a flush: nothing may follow for a while) */
void RvHwKick(void)
{
    if (!gRing) return;
    Claim();
    if (gRing && gR->w != gR->committed) Commit();
}

/* as each RAVE call returns, so that the GPU works while the game computes. With the read-back fence, only once a
 * commit's worth waits or RV_KICK_US have passed since the last commit: UT makes some 700 calls a frame, and a commit
 * costs up to 3 us there. What waits goes with a later call's commit, or at the latest with the frame's end (RvHwKick) */
void RvHwKickSoon(void)
{
    if (!gRing) return;
    Claim();
    if (!gRing || gR->w == gR->committed) return;
    if (gBack && RingPending() < gRvCommitDw && RvTB() - gKickTB < gKickTicks) return;
    Commit();
}

/* the bring-up's self-test: committed, then finished by the CP within usLimit; no RvFail (the caller stops the CP) */
Boolean RvHwRingDrained(UInt32 usLimit)
{
    if (!gRing) return false;
    Commit();
    if (!WaitRing(usLimit)) return false;
    gR->done = gR->committed;
    return true;
}

/* a failure: nothing more is written to the ring or committed, and no FIFO credit is trusted */
void RvHwRingDrop(void)
{
    gRing = 0;
    gRingRoom = 0;
    gRW.held = 0;
    gCredit = 0;
}

/* F8: the CP no longer runs the ring (a sleep reset it) while a queued swap was pending: what was written is given up
 * as done (nobody can wait for it), and this copy's output goes back to MMIO. The CP itself is judged and brought up
 * again by the next frame's CpReady (RvCpNotOurs: its RB_WPTR is no longer the last commit). */
void RvHwRingAbandon(void)
{
    if (gR) gR->done = gR->w;
    gRing = 0;
    gRingRoom = 0;
    gRW.held = 0;
    gCredit = 0;
}

/* QABusy with the ring on: what is written committed; busy while the CP has not reached it, its command stream runs,
 * or the engine is busy */
Boolean RvHwRingBusy(void)
{
    UInt32 r, st;
    Claim();
    if (!gRing) return (RR(R_RBBM_STATUS) & RBBM_GUI_ACTIVE) != 0;
    Commit();
    r = RR(R_CP_RB_RPTR) & RB_PTR_MASK;
    st = RR(R_RBBM_STATUS);
    gRvPolls++;
    return r != gR->committed || (st & (RBBM_CP_CMDSTRM | RBBM_GUI_ACTIVE)) != 0;
}


/* ==== the CP's registers (CP Test v2's sequences) ==================================================================== */

/* every register that says what the CP is doing (none of them queued: safe to read at any time) */
void RvCpRead(RvCpRegs *s)
{
    s->rbbm = RR(R_RBBM_STATUS);
    s->csqCntl = RR(R_CP_CSQ_CNTL);
    s->csqMode = RR(R_CP_CSQ_MODE);
    s->csqStat = RR(R_CP_CSQ_STAT);
    s->cpStat = RR(R_CP_STAT);
    s->meCntl = RR(R_CP_ME_CNTL);
    s->rbCntl = RR(R_CP_RB_CNTL);
    s->rbBase = RR(R_CP_RB_BASE);
    s->rbRptr = RR(R_CP_RB_RPTR);
    s->rbWptr = RR(R_CP_RB_WPTR);
    s->rbWptrDelay = RR(R_CP_RB_WPTR_DELAY);
    s->rbRptrAddr = RR(R_CP_RB_RPTR_ADDR);
    s->umsk = RR(R_SCRATCH_UMSK);
}

/* the nine that RvCpNotOurs judges, at each frame of an F5 context */
void RvCpReadLite(RvCpRegs *s)
{
    s->csqCntl = RR(R_CP_CSQ_CNTL);
    s->csqMode = RR(R_CP_CSQ_MODE);
    s->rbBase = RR(R_CP_RB_BASE);
    s->rbCntl = RR(R_CP_RB_CNTL);
    s->rbWptr = RR(R_CP_RB_WPTR);
    s->rbRptr = RR(R_CP_RB_RPTR);
    s->cpStat = RR(R_CP_STAT);
    s->csqStat = RR(R_CP_CSQ_STAT);
    s->meCntl = RR(R_CP_ME_CNTL);
}

static UInt32 gUcodeGot[kUcodeWords][2];

/* the MicroEngine RAM read back (AMD 5.13: RADDR, then DATAH and DATAL in turn, auto-incrementing; a posting read
 * after the address gives the RAM its first transfer before DATAH is read) */
static void UcodeRead(void)
{
    int i;
    WR(R_CP_ME_RAM_RADDR, 0);
    (void)RR(R_RBBM_STATUS);
    for (i = 0; i < kUcodeWords; i++) {
        gUcodeGot[i][0] = RR(R_CP_ME_RAM_DATAH) & 0xFFUL;
        gUcodeGot[i][1] = RR(R_CP_ME_RAM_DATAL);
    }
}

/* The R300 microcode loaded as Linux loads it (CP_ME_RAM_ADDR 0, then DATAH and DATAL in turn; the CP stopped, the
 * engine idle) and read back, a second time before a mismatch counts. Returns the words that differ. */
int RvCpUcodeLoad(int *firstBad, int *zeros)
{
    int i, bad;
    WR(R_CP_ME_RAM_ADDR, 0);
    for (i = 0; i < kUcodeWords; i++) {
        WR(R_CP_ME_RAM_DATAH, kR300Ucode[i][0]);
        WR(R_CP_ME_RAM_DATAL, kR300Ucode[i][1]);
    }
    UcodeRead();
    bad = RvUcodeDiff(gUcodeGot, kR300Ucode, kUcodeWords, firstBad, zeros);
    if (bad) {
        UcodeRead();
        bad = RvUcodeDiff(gUcodeGot, kR300Ucode, kUcodeWords, firstBad, zeros);
    }
    return bad;
}

/* The ring programmed as r100_cp_init programs it, the CP stopped (CP Test v2's CPProgram: WPTR_DELAY 0 first, so the
 * RB_WPTR write cannot wait in its staging register past RB_RPTR_WR_ENA's clear), every register read back. True when
 * each holds what was written. */
Boolean RvCpProgram(UInt32 gpuAddr, UInt32 cntl, RvCpRegs *after)
{
    WR(R_CP_CSQ_CNTL, CSQ_PRIDIS_INDDIS);
    WR(R_CP_CSQ_MODE, 0);
    WR(R_CP_RB_WPTR_DELAY, 0);
    WR(R_CP_RB_CNTL, cntl);
    WR(R_CP_RB_BASE, gpuAddr);
    WR(R_CP_RB_CNTL, cntl | RB_RPTR_WR_ENA);
    WR(R_CP_RB_RPTR_WR, 0);
    WR(R_CP_RB_WPTR, 0);
    WR(R_CP_RB_CNTL, cntl);
    WR(R_SCRATCH_UMSK, 0);
    WR(R_CP_CSQ_MODE, CSQ_MODE_LINUX);
    if (gR && gR->dry) WR(R_CP_RB_RPTR, 0);         /* the simulated CP (RB_RPTR_WR does nothing in RAM) */
    RvCpRead(after);
    return after->rbBase == gpuAddr && after->rbCntl == cntl && (after->rbRptr & RB_PTR_MASK) == 0 &&
           (after->rbWptr & RB_PTR_MASK) == 0 && after->csqMode == CSQ_MODE_LINUX && after->umsk == 0 &&
           after->rbWptrDelay == 0 && (after->csqCntl >> 28) == 0;
}

/* the primary queue bus-mastered from the ring, indirect off (CP Test v2's C2 start; Linux v2.6.30 radeon_do_cp_start
 * after a pause, which it follows with commands, as the engine's per-frame probe does). Returns CP_CSQ_CNTL read back. */
UInt32 RvCpStart(void)
{
    WR(R_CP_CSQ_CNTL, CSQ_PRIBM_INDDIS);
    return RR(R_CP_CSQ_CNTL);
}

/* Between frames: the primary queue off, the ring empty (Linux v2.6.30 radeon_do_cp_stop: CSQ_CNTL PRIDIS_INDDIS
 * alone); the microcode and the ring's registers stay, but RB_RPTR may not (hardware run 5: the stop, this write and
 * CSQ_MODE 0, left it 0 with RB_WPTR at the last commit), so the next frame's resume is RvCpResume, which sets the
 * pointers unless they are as left. Returns CP_CSQ_CNTL read back. */
UInt32 RvCpPause(void)
{
    WR(R_CP_CSQ_CNTL, CSQ_PRIDIS_INDDIS);
    if (gR && gR->dry) WR(R_CP_RB_RPTR, 0);         /* the simulated CP does what this chip does (hardware run 5) */
    return RR(R_CP_CSQ_CNTL);
}

/* A paused CP back on for a frame; the caller waited for idle (as radeon_do_cp_start does) and saw the CP as the last
 * frame left it (RvCpNotOurs). Turning the primary queue off moves RB_RPTR on this chip and keeps RB_WPTR (hardware run
 * 5), so a start alone could make the CP fetch the ring again up to the old RB_WPTR. Linux never restarts a CP whose
 * queue it turned off without setting the pointers first (v2.6.30: the CP_STOP ioctl's engine reset with
 * radeon_do_cp_reset, and radeon_cp_init_ring_buffer, set RB_WPTR to RB_RPTR as read; v6.6 r100_cp_init forces both to
 * 0). Here, by what the CP shows now:
 *   RB_RPTR at the last commit and CSQ_MODE as programmed: the ring is exactly as the last frame left it, and
 *     v2.6.30's re-sync would write RB_WPTR the value it has: the queue is started (*how 0);
 *   anything else: the ring's registers are programmed again as the bring-up programs them (both pointers forced to
 *     0, every register read back: RvCpProgram, the sequence that ran on this card) and the engine's ring starts again
 *     at slot 0 (*how 1).
 * So RB_RPTR is never forced from a place it reads as left, and a start never finds the pointers apart. Then for
 * RV_RESUME_WATCH_US RB_RPTR must stay where it was: nothing was committed, so a CP that fetches now is running old ring
 * contents, and its queue is turned off at once (the caller then stops it). The microcode stays; the caller probes the
 * ring next. Returns RV_RESUME_*; after: the registers as programmed (*how 1); *csq, *rptr, *st: CP_CSQ_CNTL, RB_RPTR
 * and RBBM_STATUS after the start (0 when it did not get that far). */
int RvCpResume(UInt32 gpuAddr, UInt32 cntl, RvCpRegs *after, int *how, UInt32 *csq, UInt32 *rptr, UInt32 *st)
{
    AbsoluteTime t0;
    UInt32 r0, r;
    Boolean ok;
    *csq = *rptr = *st = 0;
    *how = 0;
    r0 = RR(R_CP_RB_RPTR) & RB_PTR_MASK;
    if (r0 != gR->committed || RR(R_CP_CSQ_MODE) != CSQ_MODE_LINUX) {
        *how = 1;
        ok = RvCpProgram(gpuAddr, cntl, after);
        RvHwRingReset();                        /* what was written: both pointers 0 (the stop's log compares them) */
        if (!ok) return RV_RESUME_PROGRAM;
        r0 = 0;
    }
    *csq = RvCpStart();
    if ((*csq >> 28) != (CSQ_PRIBM_INDDIS >> 28)) return RV_RESUME_START;
    t0 = UpTime();
    do {
        r = RR(R_CP_RB_RPTR) & RB_PTR_MASK;
        if (r != r0) {
            WR(R_CP_CSQ_CNTL, CSQ_PRIDIS_INDDIS);   /* the queue off at once: it is fetching what nobody committed */
            *rptr = r;
            *st = RR(R_RBBM_STATUS);
            return RV_RESUME_FETCH;
        }
    } while (RvElapsedUs(t0) < RV_RESUME_WATCH_US);
    *rptr = r;
    *st = RR(R_RBBM_STATUS);
    return RV_RESUME_OK;
}

/* word i of the microcode as last read back, and as it should be (the log of a mismatch) */
void RvCpUcodeWord(int i, UInt32 *gotH, UInt32 *gotL, UInt32 *wantH, UInt32 *wantL)
{
    i &= kUcodeWords - 1;
    *gotH = gUcodeGot[i][0];
    *gotL = gUcodeGot[i][1];
    *wantH = kR300Ucode[i][0];
    *wantL = kR300Ucode[i][1];
}

/* The CP stopped (CP Test v2's CPStop): a bounded wait for its command stream first (r100_cp_fini waits before it
 * disables), then CSQ_CNTL 0 before CSQ_MODE 0 (AMD 5.8 step 1), SCRATCH_UMSK 0, read back. Clean: both took the stop,
 * and within 10 ms no unit of the CP is at work and its queue is empty. Nothing is reset here: a CP that is not clean
 * would resume mid-stream, and resetting it can hard-lock the computer (Linux r300.c). Ring mode ends in this copy;
 * the shared state says the CP is down. */
Boolean RvCpStop(RvCpRegs *after, Boolean *streamIdle)
{
    AbsoluteTime t0 = UpTime();
    Boolean quiet = false;
    *streamIdle = false;
    RvHwRingDrop();
    for (;;) {
        if (!(RR(R_RBBM_STATUS) & RBBM_CP_CMDSTRM)) { *streamIdle = true; break; }
        if (RvElapsedUs(t0) > kTimeoutUs) break;
    }
    WR(R_CP_CSQ_CNTL, CSQ_PRIDIS_INDDIS);
    WR(R_CP_CSQ_MODE, 0);
    WR(R_SCRATCH_UMSK, 0);
    if (gR && gR->dry) WR(R_CP_RB_RPTR, 0);         /* the simulated CP: RB_RPTR 0, RB_WPTR kept (hardware run 5) */
    t0 = UpTime();
    for (;;) {
        RvCpRead(after);
        if (RvCpQuiet(after)) { quiet = true; break; }
        if (RvElapsedUs(t0) > 10000UL) break;
    }
    if (gR) {
        gR->up = 0;
        gR->stops++;
    }
    return quiet && (after->csqCntl >> 28) == 0 && (after->csqMode & 0xA8000000UL) == 0;
}
