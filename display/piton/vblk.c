/*
 * vblk.c -- three fixes for ATI's Piton 1.0.1f88 display driver (ATY,Piton: the Radeon 9600 in the MDD): the VBL that gets
 * lost (the frozen cursor), the display-connection loop (the slow start-ups), and the grey screen after a change of depth or
 * resolution. Written 2026-12-22; the third 2026-12-26.
 * patch-piton-vbl.py compiles this file, appends it to Piton's code section and points Piton's own call sites at it.
 *
 * The first half is the Jasper fix (../jasper/jasper-vbl/vblk.c, which ships on the AlBook), carried over with
 * Piton's numbers. The second half is new; it stands on a reading of Piton's connection checks and on the logs of three slow
 * start-ups.
 *
 * 1. THE FROZEN CURSOR ([read] unless noted). It is the VBL interrupt switched off in GEN_INT_CNTL (0x40).
 *   D1. SetInterrupt reads its record {csMode, filler} as 16 bits, so an "enable" with a non-zero filler disables.
 *   D2. Nothing re-enables a VBL that something else turned off.
 *   D3. The two heads are two CFM instances that share the register, and three paths write all of it: the chip init
 *       (zero; head A at Initialize/Replace, the first head up at a wake), the last head down at a sleep (zero), and the
 *       second head up at a wake (its own saved copy).
 *   D4. A flag, 0x40 in ctx+4, gates every enable and disable. The last head down at a sleep clears it, and only Open or
 *       the second head up sets it again, so after a wake head A has neither a working SetInterrupt nor plug detection
 *       [measured 2026-11-28 and 2026-12-11: head A's flags 21021023].
 *   D5. Every mode set turns the VBL off, and back on only if the driver's "wanted" flag still says so.
 *
 *   What this adds:
 *   F1  Two words patched in Piton itself: SetInterrupt reads csMode as a byte (0x3724), and GetInterrupt answers
 *       {csMode 1, filler 0} for "disabled" (0x46BC).
 *   F3  Every exit that can leave a wanted bit off sets it again: Initialize/Replace, Open, SetMode, SwitchMode,
 *       mirroring, display power-on, and a wake once both heads are up. Through Piton's own enabler, 7F18.
 *   F4  After a sleep the watchdog puts the 0x40 flag back if this instance had it.
 *   F5  A watchdog per head: a DriverServicesLib timer, every VK_TICK_MS at secondary interrupt level. It acts when
 *       a wanted enable bit is off or, with the head's CRTC on, when the VBL count has not moved, for VK_MISSES looks in
 *       a row. It writes the record FIRST, then repairs (a guard records before it repairs, so the fixed driver is its own
 *       fingerprint). It does not latch: it acts again, backing off while repairs keep failing.
 *   F6  The log: a ring of records in a block both instances share (vblk_shared.h), published as a Name Registry property
 *       on the card's node. A logger at task level reads it and writes the file. Nothing here touches the File Manager.
 *   F7  Head A also keeps the three bits both heads' Opens enable: FP_DETECT (member 5), FP2_DETECT (10) and SW_INT (19).
 *
 *   THE ODD STATE. In all the MDD's logged slow start-ups GEN_INT_CNTL read 0x37 or 0x837 [measured]: bits 9, 10 and 25
 *   off, and bits 1, 2, 5 and 11 on, which the driver never enables; it looks like the status register's own value. None
 *   of the driver's five writers explains it, and its register helpers are plain loads and stores [read]. So the watchdog
 *   records it (WD_STRAY) and then clears those bits: the driver's handler serves none of them, each costs an interrupt a
 *   frame, and while one is pending the handler does not pass a plug event on to head B (8048: only a round that ends with
 *   nothing pending returns member 0x30 or 0x31).
 *
 * 2. THE PLUG LOOP. A plug interrupt (FP_DETECT, FP2_DETECT) sets the driver's pending byte and flag 0x80 and signals the
 *   Display Manager, which calls cscGetConnection. With an event pending that waits 200 ms, re-arms both detects, clears
 *   the pending byte and then runs its 4.45-second check (3148), which switches outputs off and on. So an interrupt the
 *   check itself raises counts as a new event, and the next call checks again. In slow start-up #3 an event was
 *   outstanding at 33 samples of 33, and at 0 of 284 in all other start-ups [measured]. Plug detection stays, on
 *   purpose. The driver's own sequence stays too, step for step. What this adds:
 *   P1  While a check runs, and for VK_AFTER_MS after it, plug interrupts are dropped, for both heads (a "hold"). The
 *       driver's own handler still flips the detect's polarity.
 *   P2  Nothing real is lost. When a hold ends, the two sense bits are compared with what they were when the check began;
 *       if they differ, both heads raise a fresh plug event. (Not at the end of the check: a monitor may drop its line
 *       while the outputs are off, and need a moment to raise it again.) The watchdog also watches the bits during a
 *       check: if they moved for a second and came back, which is what a quick swap of two displays looks like, one more
 *       check follows, but only after the first of a row.
 *   P3  VK_FRUITLESS checks in a row that change nothing, or VK_ROW of any kind, mean a noisy line: the hold is then 15
 *       seconds, and 30, 60 and 120 if it goes on. Such a hold ends early once the sense has stayed different for an
 *       eighth of its length. "In a row": less than VK_QUIET_MS between the end of one hold and the next check.
 *   P4  Open and a wake switch the outputs on, so each starts with a hold of VK_SETTLE_MS: a line that bounces then costs no
 *       check, unless it ends up different from what it was.
 *   Detect Displays (cscProbeConnection) is never held off.
 *
 * 3. THE GREY SCREEN (added 2026-12-26; until then a separate extension, ATI R3xx Gamma Fix). Every mode set fills the head's
 *   colour table with one grey (func_114), and nothing puts the gamma table back: in Thousands and Millions the screen stays
 *   grey [measured: 54 of 54 changes logged on the FW800]. ATI's later drivers fill the table the same
 *   way, but their cscGrayPage, which paints the page for the new mode, ends by loading the gamma table (Jasper 7B70..7B84,
 *   Snowy 72B8..72CC), and so does Piton's own first Open (CBF8..CC0C) [read]. Piton's cscGrayPage lacks that step.
 *   G1  cscGrayPage (Control 5) ends with it here too. Mac OS 9 sends cscGrayPage after the last mode call of every change
 *       [measured, qtest/call-order: SetDepth, DMSetDisplayMode, and a change held open as a game does]. In 256 colours the
 *       table is left alone, as before: Mac OS sends its own right after (cscSetEntries).
 *
 * WHO WRITES THE REGISTER. Each head touches only the bits its own Open enables, only through Piton's own enabler (the stray
 * bits apart), and the watchdog stands down while any whole-register writer may be running: Initialize/Replace, Open,
 * Finalize/Superseded, SetPowerState and the mode sets. Those raise vk_shared.busy; a hardware sleep sets the head's bit in
 * vk_shared.asleep until its wake returns.
 *
 * EXECUTION LEVELS. The wrappers run at their caller's level: the Device Manager's Initialize, Finalize, Open, Control and
 * Status calls, task level. vkh_attach (the Name Registry and PoolAllocateResident) runs only from vk_init_wrap.
 * vk_plug_wrap and vk_probe_wrap wait (B3A0 calls DelayFor), as the driver does in the same places; vk_graypage_wrap waits up to
 * 80 ms for the vertical blank (03FC, polling), as every cscSetGamma does. vk_timer runs at SECONDARY
 * INTERRUPT LEVEL. vk_event_wrap and the patcher's three counting stubs run at HARDWARE INTERRUPT LEVEL. vk_note_endis runs at
 * the level of whoever calls the enabler or disabler. Below task level this code reads memory and MMIO, writes GEN_INT_CNTL,
 * calls UpTime, DurationToAbsolute, SetInterruptTimer, Piton's 7F18 (MMIO only) and Piton's B940 (memory, then
 * VSLDoInterruptService, as at hardware interrupt level in the original), and nothing else. MMIO is never read while any
 * head is asleep, except by a head whose own wake has just returned.
 *
 * THE TIMER CHAIN. One timer pending per instance at most. vk_timer clears "chain" and re-arms (setting it again)
 * unless the instance is tearing down or its head is asleep. Each chain has a generation, passed as p1; starting a
 * chain cancels the pending timer first, and a timer of an older generation does nothing. Finalize cancels the
 * pending timer before Piton tears down, so no timer can fire into an unloaded fragment: at task level no
 * secondary interrupt handler is half-run, so "chain" says exactly whether a timer is pending.
 *
 * BUILD RULES (patch-piton-vbl.py enforces them): no globals, no string literals, no switch tables, no calls to
 * anything but Piton's code (J_xxxx, at code offset 0xxxxx) and the imports below. Everything this code keeps is
 * reached as r2 + an offset from vblk_layout.h.
 */
#include "vblk_layout.h"
#include "vblk_shared.h"
#include "vblk_inst.h"

typedef unsigned long  u32;
typedef unsigned short u16;
typedef unsigned char  u8;
typedef struct { u32 hi, lo; } AbsT;            /* AbsoluteTime: returned through a hidden pointer, as Piton's own */

typedef char vk_assert_rec[(sizeof(vk_rec) == 32) ? 1 : -1];
typedef char vk_assert_head[(sizeof(vk_head) == VBLK_HEAD_SIZE) ? 1 : -1];
typedef char vk_assert_shared[(sizeof(vk_shared) == VBLK_SHARED_SIZE) ? 1 : -1];

/* ---- Piton f88's own code (code-section offsets; the patcher checks each call site's original word) ----------- */
extern long J_CE30(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long replace);     /* Initialize/Replace        */
extern long J_D104(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long superseded);  /* Finalize/Superseded       */
extern long J_CD88(void *contents);               /* Open: counts it, and at the first one enables the interrupts   */
extern long J_36FC(u8 *csParam, char *ctx);       /* cscSetInterrupt (F1 applied inside)                            */
extern long J_3EE0(u32 *csParam, char *ctx);      /* cscSetPowerState                                               */
extern long J_3344(void *csParam, char *ctx);     /* cscSetMode                                                     */
extern long J_3398(void *csParam, char *ctx);     /* cscSwitchMode                                                  */
extern long J_3698(void *csParam, char *ctx);     /* cscGrayPage: paints the page, nothing else                      */
extern void J_03FC(char *ctx, void *gamma);       /* load a gamma table into the head's colour table                */
extern long J_4118(void *csParam, char *ctx);     /* csCode 0x25, mirroring: can end in a mode set                  */
extern long J_4270(void *csParam, char *ctx);     /* cscProbeConnection (Detect Displays)                           */
extern long J_3148(char *ctx, long force);        /* the connection check; the low byte says whether anything changed */
extern void J_B3A0(long ms);                      /* wait: DelayFor from 20 ms on                                   */
extern void J_8258(long ack);                     /* re-arm FP_DETECT: ack its status, polarity against the sense   */
extern void J_82B0(long ack);                     /* ... and FP2_DETECT                                             */
extern void J_B940(char *ctx);                    /* raise a plug event, if the driver's own gate takes it          */
extern void J_7F18(long unused, long member);     /* the enabler: ack the member's status, OR its enable bit        */
#ifdef VK_SLEEP_TEST
extern void J_C864(char *ctx);                    /* a head's outputs off                                           */
extern void J_8924(char *ctx, long head);         /* a head's output power, after the ctx's own state               */
extern long J_3F74(u32 *csParam, char *ctx);      /* cscDoCommunication: a DDC message to the monitor               */
extern long J_3B7C(u8 *csParam, char *ctx);       /* cscSetSync                                                     */
#endif

/* ---- imports: Piton's own glue, and two the patcher adds (SetInterruptTimer, CancelTimer) --------------------- */
extern AbsT  UpTime(void);
extern AbsT  DurationToAbsolute(long duration);
extern void *PoolAllocateResident(u32 size, u8 clear);
extern long  RegistryCStrEntryToName(const void *entry, void *parent, char *name, u8 *done);
extern long  RegistryPropertyGet(const void *entry, const char *name, void *buf, u32 *size);
extern long  RegistryPropertyCreate(const void *entry, const char *name, const void *buf, u32 size);
extern long  RegistryPropertySet(const void *entry, const char *name, const void *buf, u32 size);
extern long  SetInterruptTimer(const AbsT *when, void *handler, void *p1, u32 *timerID);
extern long  CancelTimer(u32 timerID, AbsT *remaining);

/* ---- Piton's globals and context (1.0.1f88, [read]) ------------------------------------------------------------ */
#define P_CTXPTR        0x1CC0          /* data: the context pointer; 0 before Initialize and after teardown      */
#define C_OPENS         0x000           /* u32: how many times it is open                                         */
#define C_FLAGS         0x004           /* u32: the flag word                                                     */
#define   CF_WANTED     0x20000000UL    /*   SetInterrupt's "on": this head's VBL is wanted                       */
#define   CF_DISPON     0x00001000UL    /*   display on; clear during a sleep                                     */
#define   CF_PLUG       0x00000080UL    /*   a plug event is outstanding                                          */
#define   CF_ENABLED    0x00000040UL    /*   interrupts on: gates every enable, disable and plug event            */
#define   CF_INTSET     0x00000020UL    /*   the interrupt set exists                                             */
#define C_MMIO          0x0E0           /* the register aperture                                                  */
#define C_VBLSVC        0x1E0           /* u32: the 'vbl ' interrupt service's ID, 0 if there is none             */
#define C_PENDING       0x1E4           /* u8: a plug event is pending, or a probe is running                     */
#define C_DEPTH         0x210           /* u32: bits per pixel of the current mode (8, 16 or 32)                  */
#define C_GAMMA         0x254           /* -> the driver's own copy of the last cscSetGamma table                 */
#define C_HEAD          0xCAF1          /* u8: 0 = head A (ATY,Piton_A), 1 = head B                               */
#define C_CONN          0xCB5E          /* u8: 4 = FP_DETECT is used, 8 = FP2_DETECT is used                      */

/* ---- Radeon registers ------------------------------------------------------------------------------------------ */
#define R_GEN_INT_CNTL      0x040
#define R_GEN_INT_STATUS    0x044
#define R_CRTC_GEN_CNTL     0x050
#define R_CRTC2_GEN_CNTL    0x3F8
#define R_FP_GEN_CNTL       0x284
#define R_FP2_GEN_CNTL      0x288
#define CRTC_EN             0x02000000UL    /* bit 25 of both CRTC_GEN_CNTL and CRTC2_GEN_CNTL                     */
#define FP_SENSE            0x00000100UL    /* FP_GEN_CNTL and FP2_GEN_CNTL: the plug line's level                 */
#define INT_FP              0x00000010UL    /* GEN_INT_CNTL and _STATUS: FP_DETECT, the driver's member 5          */
#define INT_FP2             0x00000400UL    /* FP2_DETECT, member 10                                               */
#define INT_SW              0x02000000UL    /* SW_INT, member 19                                                   */
#define INT_AUX             (INT_FP | INT_FP2 | INT_SW)
#define INT_VSYNC           0x00000004UL    /* CRTC_VSYNC: member 3, which the driver itself never enables         */
#define INT_STRAY           0x00000826UL    /* CRTC_VLINE, CRTC_VSYNC, CRTC2_VLINE and bit 11: never enabled by it */
#define M_FP                5
#define M_FP2               10
#define M_SW                19

/* ---- tuning ---------------------------------------------------------------------------------------------------- */
#define VK_TICK_MS          250
#define VK_MISSES           2           /* bad looks in a row before the watchdog acts                            */
#define VK_BACKOFF_MAX      5           /* while repairs keep failing, wait up to VK_MISSES << 5 ticks (16 s)     */
#define VK_ENDIS_PER_SEC    16          /* enabler/disabler records a second at most; the rest are counted        */
#define VK_WALK_FRAMES      16          /* stack frames walked for SetInterrupt's sender                          */
#define VK_ALL              0xFFFFFFFFUL
#define VK_PLUG_WAIT        200         /* ms before a check: the driver's own                                    */
#define VK_AFTER_MS         4000UL      /* the hold after every check                                             */
#define VK_SETTLE_MS        10000UL     /* the hold after Open and after a wake                                   */
#define VK_FRUITLESS        3           /* event checks in a row that change nothing before a long hold ...        */
#define VK_ROW              6           /* ... or of any kind                                                     */
#define VK_HOLD_MS          15000UL     /* the first long hold; each further one in a row twice as long ...       */
#define VK_HOLD_MAX         120000UL    /* ... up to this                                                         */
#define VK_EARLY_MS         5000UL      /* a long hold lasts at least this, whatever the sense does               */
#define VK_QUIET_MS         60000UL     /* this long after a hold without a check, and the row is over            */
#define VK_CHK_LOOKS        4           /* looks in a row (1 s) with another sense during a check that count      */
#define VK_GATE_RECS        4           /* records of the flag's repair after one sleep; the rest are counted     */

/* This instance's state (vk_inst) is in vblk_inst.h: the QEMU harness reads it too. */

typedef struct { u32 cntl, stat, count; } regs3;

/* Each wrapper is "the pre hook; Piton's own function; the post hook". The hooks are not static and never
 * inlined, so they keep the standard calling convention and the QEMU harness (qtest/vblk_qtest.c) can call them
 * with a fake device, without Piton's hardware code in between. */
#define HOOK __attribute__((noinline))

static inline char *toc(void)
{
    char *t;
    __asm__ volatile ("mr %0,2" : "=r"(t));
    return t;
}

#define HDR(off)    (toc() + VK_BASE + (off))
#define INST        ((vk_inst *)HDR(VK_OFF_INST))
#define PCTX        (*(char *volatile *)(toc() + P_CTXPTR))
#define HDRW(off)   (*(u32 *)HDR(off))
#define FLAGS(ctx)  (*(volatile u32 *)((ctx) + C_FLAGS))

static inline u32 rd(char *base, u32 reg)
{
    u32 v;
    __asm__ volatile ("lwbrx %0,%1,%2\n\teieio" : "=r"(v) : "b"(base), "r"(reg) : "memory");
    return v;
}

static inline void wr(char *base, u32 reg, u32 v)
{
    __asm__ volatile ("stwbrx %0,%1,%2\n\teieio" : : "r"(v), "b"(base), "r"(reg) : "memory");
}

static inline u32 at_add(volatile u32 *p, long d)          /* returns the new value */
{
    u32 v;
    __asm__ volatile ("1: lwarx %0,0,%1\n\tadd %0,%0,%2\n\tstwcx. %0,0,%1\n\tbne- 1b"
                      : "=&r"(v) : "r"(p), "r"(d) : "cc", "memory");
    return v;
}

static inline void at_or(volatile u32 *p, u32 m)
{
    u32 v;
    __asm__ volatile ("1: lwarx %0,0,%1\n\tor %0,%0,%2\n\tstwcx. %0,0,%1\n\tbne- 1b"
                      : "=&r"(v) : "r"(p), "r"(m) : "cc", "memory");
}

static inline void at_andc(volatile u32 *p, u32 m)
{
    u32 v;
    __asm__ volatile ("1: lwarx %0,0,%1\n\tandc %0,%0,%2\n\tstwcx. %0,0,%1\n\tbne- 1b"
                      : "=&r"(v) : "r"(p), "r"(m) : "cc", "memory");
}

static inline char *mmio(char *ctx)
{
    return ctx ? *(char **)(ctx + C_MMIO) : 0;
}

/* One record into the ring. Any level: the slot is reserved atomically and its seq written last. */
static void rec(vk_shared *sh, u32 ev, u32 head, u32 aux, u32 a, u32 b, u32 c, u32 d)
{
    vk_rec *r;
    u32 idx;
    AbsT t;

    if (!sh) return;
    idx = at_add(&sh->widx, 1) - 1;
    r = &sh->ring[idx & (VBLK_NREC - 1)];
    r->seq = 0;
    __asm__ volatile ("eieio" ::: "memory");
    t = UpTime();
    r->tb_hi = t.hi;
    r->tb_lo = t.lo;
    r->ev = (u8)ev;
    r->head = (u8)head;
    r->aux = (u16)aux;
    r->a = a;
    r->b = b;
    r->c = c;
    r->d = d;
    __asm__ volatile ("eieio" ::: "memory");
    r->seq = idx + 1;
}

/* The driver's own state, beside the record before it. Any level; the chip must be up. */
static void rec_flags(vk_inst *g, char *ctx, char *base)
{
    rec(g->sh, VKE_FLAGS, g->head, *(volatile u8 *)(ctx + C_PENDING), FLAGS(ctx), rd(base, R_FP_GEN_CNTL),
        rd(base, R_FP2_GEN_CNTL), *(volatile u32 *)(ctx + C_OPENS) << 16 | *(volatile u8 *)(ctx + C_CONN));
}

/* GEN_INT_CNTL, GEN_INT_STATUS and this instance's VBL count. The registers stay 0 unless the shared block exists
 * and no head in `mask` is asleep (VK_ALL: none at all; one head's bit: that head's own wake has returned). */
static void snap(vk_inst *g, regs3 *s, u32 mask)
{
    char *base = mmio(PCTX);

    s->cntl = s->stat = 0;
    s->count = g->n_vbl;
    if (!base || !g->sh || (g->sh->asleep & mask)) return;
    s->cntl = rd(base, R_GEN_INT_CNTL);
    s->stat = rd(base, R_GEN_INT_STATUS);
}

/* The two plug lines' levels: 1 = FP, 2 = FP2. */
static u32 sense(char *base)
{
    return ((rd(base, R_FP_GEN_CNTL) & FP_SENSE) ? 1 : 0) | ((rd(base, R_FP2_GEN_CNTL) & FP_SENSE) ? 2 : 0);
}

/* Which of the two this card uses, by the driver's own account (C_CONN's bits 4 and 8): the other one says nothing. */
static u32 lines(char *ctx)
{
    return (*(volatile u8 *)(ctx + C_CONN) >> 2) & 3;
}

/* ---- time: any level -------------------------------------------------------------------------------------------- */

static AbsT plus_ms(u32 hi, u32 lo, u32 ms)
{
    AbsT d, t;

    d = DurationToAbsolute((long)ms);
    t.lo = lo + d.lo;
    t.hi = hi + d.hi + (t.lo < lo);
    return t;
}

static AbsT in_ms(u32 ms)
{
    AbsT now;

    now = UpTime();
    return plus_ms(now.hi, now.lo, ms);
}

static int later(u32 hi, u32 lo, u32 hi2, u32 lo2)
{
    return hi > hi2 || (hi == hi2 && lo > lo2);
}

static int reached(u32 hi, u32 lo)
{
    AbsT now;

    now = UpTime();
    return !later(hi, lo, now.hi, now.lo);
}

/* TASK LEVEL (from vkh_init_pre only): find the shared block on the card's node, or make and publish it. */
HOOK void vkh_attach(vk_inst *g, u32 e0, u32 e1, u32 e2, u32 e3)
{
    u32 me[4];
    char name[64];
    u8 done = 0;
    vk_shared *p = 0;
    u32 sz = sizeof p;
    long err;
    const char *prop = HDR(VK_OFF_PROP);
    AbsT sec;

    if (g->sh) return;
    me[0] = e0;
    me[1] = e1;
    me[2] = e2;
    me[3] = e3;
    err = RegistryCStrEntryToName(me, g->parent, name, &done);
    if (err) {
        g->attach_err = (u32)err;
        return;
    }
    err = RegistryPropertyGet(g->parent, prop, &p, &sz);
    if (err == 0 && sz == sizeof p && p && p->magic == VBLK_MAGIC_SHARED && p->layout == VBLK_LAYOUT &&
        p->size == sizeof(vk_shared)) {
        g->sh = p;
        rec(p, VKE_SHARED, 0, 0, (u32)p, sizeof(vk_shared), 0, 0);
        return;
    }
    p = (vk_shared *)PoolAllocateResident(sizeof(vk_shared), 1);
    if (!p) {
        g->attach_err = (u32)-108;
        return;
    }
    p->magic = VBLK_MAGIC_SHARED;
    p->layout = VBLK_LAYOUT;
    p->size = sizeof(vk_shared);
    p->nrec = VBLK_NREC;
    sec = DurationToAbsolute(1000);
    p->tb_per_sec = sec.lo;
    p->build = HDRW(VK_OFF_BUILD);
    p->date = HDRW(VK_OFF_DATE);
    p->time = HDRW(VK_OFF_TIME);
    p->code_base = HDRW(VK_OFF_CODE);
    p->code_size = HDRW(VK_OFF_CODESZ);
#ifdef VK_SLEEP_TEST
    p->can_keep_lit = 1;
#endif
    err = RegistryPropertyCreate(g->parent, prop, &p, sizeof p);
    if (err) err = RegistryPropertySet(g->parent, prop, &p, sizeof p);
    g->sh = p;
    g->created = 1;
    rec(p, VKE_SHARED, 0, 1, (u32)p, sizeof(vk_shared), 0, (u32)err);
}

/* Arm one tick. Task level (chain_start) or secondary interrupt level (vk_timer). */
static void arm(vk_inst *g, u32 gen, u32 where)
{
    AbsT when;
    u32 id = 0;
    long err;

    when = in_ms(VK_TICK_MS);
    err = SetInterruptTimer(&when, HDR(VK_OFF_TVEC), (void *)gen, &id);
    if (err == 0) {
        g->timer_id = id;
        g->chain = 1;
        return;
    }
    g->chain = 0;
    if (g->sh && g->head) g->sh->head[g->head].timer_errs++;
    rec(g->sh, VKE_TIMER_ERR, g->head, where, 0, 0, 0, (u32)err);
}

/* TASK LEVEL: start a new chain, cancelling the pending timer first. */
static void chain_start(vk_inst *g)
{
    AbsT rem;
    long err;
    u32 gen;

    if (g->dying || !g->head || !g->sh) return;
    if (g->chain) {
        err = CancelTimer(g->timer_id, &rem);
        g->chain = 0;
        if (err) rec(g->sh, VKE_TIMER_ERR, g->head, 3, 0, 0, 0, (u32)err);
    }
    gen = ++g->gen;
    g->rebase = 1;
    g->miss = 0;
    g->fails = 0;
    arm(g, gen, 0);
    rec(g->sh, VKE_WD_START, g->head, 0, gen, 0, 0, g->chain ? 0 : 1);
}

/* TASK LEVEL: restart the chain if a failed re-arm stopped it (never while this head is asleep). */
static void chain_ensure(vk_inst *g)
{
    if (!g->chain && !g->dying && g->sh && g->head && !(g->sh->asleep & (1UL << g->head))) chain_start(g);
}

/* The GEN_INT_CNTL bits this instance must keep on now. Any level.
 *   - its head's VBL, while the driver's flag says it is wanted and its interrupt service exists;
 *   - for head A also what every Open enables: SW_INT, and FP_DETECT and FP2_DETECT as far as this card uses them. Nothing
 *     but a teardown switches those off, and a teardown is a busy stretch that ends in `dying`.
 * Nothing before the first Open (which sets CF_ENABLED) or without an interrupt set. After a sleep head A lacks CF_ENABLED
 * until gate() puts it back, so "seen on" counts as on. Nothing for head B once head A was torn down after head B came up:
 * head A's instance made the card's interrupt set, with head B's handlers in it, and deletes it (B3D4), so a bit
 * set then would raise an interrupt nobody serves. */
static u32 wants(vk_inst *g, char *ctx)
{
    u32 fl = FLAGS(ctx), m = 0, conn;

    if (!(fl & CF_INTSET) || !((fl & CF_ENABLED) || g->had_on)) return 0;
    if (g->head == 2 && g->sh->head[1].finis != g->a_finis) return 0;
    if ((fl & CF_WANTED) && *(volatile u32 *)(ctx + C_VBLSVC)) m = g->enbit;
    if (g->head == 1) {
        conn = *(volatile u8 *)(ctx + C_CONN);
        m |= INT_SW;
        if (conn & 4) m |= INT_FP;
        if (conn & 8) m |= INT_FP2;
    }
    return m;
}

/* TASK LEVEL, at an exit: each bit this instance must keep on and that is off is recorded, then set. Not while a head is
 * asleep: the last head to wake puts the saved register back itself, after acknowledging the status. */
static void reassert(vk_inst *g, u32 why)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX, *base = mmio(ctx);
    u32 h = g->head, off, i, bit, member;

    if (!sh || !h || !base || sh->busy || sh->asleep) return;
    off = wants(g, ctx) & ~rd(base, R_GEN_INT_CNTL);
    for (i = 0; i < 4; i++) {
        bit = i == 0 ? g->enbit : i == 1 ? INT_FP : i == 2 ? INT_FP2 : INT_SW;
        member = i == 0 ? g->member : i == 1 ? M_FP : i == 2 ? M_FP2 : M_SW;
        if (!(off & bit)) continue;
        rec(sh, VKE_REASSERT, h, why | member << 8, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS), g->n_vbl,
            i ? sh->aux_dis_lr : sh->head[h].last_dis_lr);
        sh->head[h].reasserts++;
        J_7F18(0, (long)member);
    }
}

/* One look at a condition: 1 when it has been bad for VK_MISSES looks in a row, or for twice, four times ... as many
 * while repairs keep failing. The caller then repairs it. */
static int due(unsigned long *miss, unsigned long *fails, int bad)
{
    if (!bad) {
        *miss = 0;
        *fails = 0;
        return 0;
    }
    if (++*miss < (u32)VK_MISSES << (*fails < VK_BACKOFF_MAX ? *fails : VK_BACKOFF_MAX)) return 0;
    *miss = 0;
    ++*fails;
    return 1;
}

/* SECONDARY INTERRUPT LEVEL: record what is about to be repaired, repair it, record the result. */
static void repair(vk_inst *g, char *ctx, char *base, u32 ev, u32 member, u32 dis_lr)
{
    rec(g->sh, ev, g->head, member, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS), g->n_vbl, dis_lr);
    rec_flags(g, ctx, base);
    J_7F18(0, (long)member);
    rec(g->sh, VKE_WD_AFTER, g->head, member, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS), g->n_vbl, 0);
}

/* ---- plug events ------------------------------------------------------------------------------------------------ */

/* Any level: are plug events being held off? The deadline is looked at here too, so a stopped watchdog cannot make a
 * hold last for ever. */
static int held(vk_shared *sh)
{
    return sh->hold && !reached(sh->hold_hi, sh->hold_lo);
}

/* TASK LEVEL: hold plug events off for `ms`; `ref` is the sense its end is compared with. A hold that is on already keeps its
 * reference, the later of the two ends, and its kind if that is VKH_NOISE. One whose time is over but which nobody has closed
 * yet (it ran out during the check that calls this) keeps only the reference: the other head's check may count on it. An
 * event that arrives between these stores is judged by one stale word at worst: passed on, or dropped and then found by the
 * sense. */
static void hold_start(vk_inst *g, u32 kind, u32 ms, u32 ref)
{
    vk_shared *sh = g->sh;
    u32 on = held(sh) ? sh->hold : 0;
    AbsT end, early;

    end = in_ms(ms);
    if (!sh->hold) sh->hold_sense = ref;
    if (on && later(sh->hold_hi, sh->hold_lo, end.hi, end.lo)) {
        end.hi = sh->hold_hi;
        end.lo = sh->hold_lo;
    }
    if (on == VKH_NOISE) {
        kind = on;
    } else if (kind == VKH_NOISE) {                         /* may end early, but not at once and not on a flicker */
        early = in_ms(VK_EARLY_MS);
        sh->early_hi = early.hi;
        sh->early_lo = early.lo;
        sh->early_looks = ms / (8 * VK_TICK_MS);            /* an eighth of its length */
    }
    sh->hold_hi = end.hi;
    sh->hold_lo = end.lo;
    __asm__ volatile ("eieio" ::: "memory");
    sh->hold = kind;
    sh->holds++;
    rec(sh, VKE_HOLD, g->head, kind, ms, sh->hold_sense, sh->ev_in_hold, sh->holds);
}

/* End a hold. Events pass again first, and only then is the sense read: a change at this very moment shows in one or the
 * other. If the lines this card uses are not what they were, both heads' watchdogs raise a plug event. TASK LEVEL (why 3,
 * a sleep: the wake compares instead; why 1, a check that begins once the time is over) or SECONDARY INTERRUPT LEVEL. */
static void hold_end(vk_inst *g, char *ctx, char *base, u32 why)
{
    vk_shared *sh = g->sh;
    u32 kind = sh->hold, raise;

    sh->hold = 0;
    __asm__ volatile ("eieio" ::: "memory");
    g->hold_diff = 0;
    raise = why != 3 && ((sense(base) ^ sh->hold_sense) & lines(ctx)) != 0;
    if (raise) at_add(&sh->raise_gen, 1);
    rec(sh, VKE_HOLD_END, g->head, why, rd(base, R_FP_GEN_CNTL), rd(base, R_FP2_GEN_CNTL), sh->ev_in_hold,
        kind << 8 | raise);
}

/* SECONDARY INTERRUPT LEVEL, head A, awake and not busy: watch the sense bits during a check, and otherwise during a hold.
 * A hold is not judged while a check is switching the outputs. */
static void plug_look(vk_inst *g, char *ctx, char *base)
{
    vk_shared *sh = g->sh;
    u32 s = sense(base), used = lines(ctx);

    if (sh->checking) {
        g->hold_diff = 0;
        g->chk_diff = ((s ^ sh->chk_sense) & used) ? g->chk_diff + 1 : 0;
        if (g->chk_diff >= VK_CHK_LOOKS) sh->chk_moved = 1;
        return;
    }
    g->chk_diff = 0;
    if (!sh->hold) {
        g->hold_diff = 0;
        return;
    }
    g->hold_diff = ((s ^ sh->hold_sense) & used) ? g->hold_diff + 1 : 0;
    if (reached(sh->hold_hi, sh->hold_lo)) hold_end(g, ctx, base, 1);
    else if (sh->hold == VKH_NOISE && g->hold_diff >= sh->early_looks && reached(sh->early_hi, sh->early_lo))
        hold_end(g, ctx, base, 2);
}

/* HARDWARE INTERRUPT LEVEL: the plug handlers (B8F0, B918) call this at 0x8240 in place of B940. By then the driver has
 * already set the detect's polarity against the new level. */
void vk_event_wrap(char *ctx)
{
    vk_inst *g = INST;
    vk_shared *sh = g->sh;
    char *base;

    if (sh && ctx) {
        if (sh->checking) {
            at_add(&sh->ev_in_check, 1);
            return;
        }
        if (held(sh)) {
            at_add(&sh->ev_in_hold, 1);
            return;
        }
        at_add(&sh->ev_passed, 1);
        base = mmio(ctx);
        /* One record for each event the driver will take, so a noisy line cannot flood the ring. */
        if (base && !*(volatile u8 *)(ctx + C_PENDING) && (FLAGS(ctx) & (CF_ENABLED | CF_PLUG)) == CF_ENABLED)
            rec(sh, VKE_EVENT, g->head, 0, rd(base, R_FP_GEN_CNTL), rd(base, R_FP2_GEN_CNTL),
                g->n_fp << 16 | (g->n_fp2 & 0xFFFF), FLAGS(ctx));
    }
    J_B940(ctx);
}

/* TASK LEVEL: from here on plug interrupts are dropped, on both heads. The watchdog does not judge a hold while a check runs, so
 * one whose time is over is closed here; left alone, it would keep this check from starting the next one, and checks could
 * follow each other for as long as the watchdog's looks fell into them (the harness's bouncing line, T14, showed it). */
HOOK void vkh_check_pre(vk_inst *g)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX, *base = ctx ? mmio(ctx) : 0;

    at_add(&sh->checking, 1);
    if (base && sh->hold && !held(sh)) hold_end(g, ctx, base, 1);
}

/* TASK LEVEL, right before the check looks: the sense bits it starts from. */
HOOK u32 vkh_check_begin(vk_inst *g, char *ctx, u32 kind)
{
    vk_shared *sh = g->sh;
    char *base = mmio(ctx);
    u32 s = base ? sense(base) : 0;

    sh->chk_sense = s;
    sh->chk_moved = 0;
    if (base)
        rec(sh, VKE_CHECK_BEGIN, g->head, kind, rd(base, R_FP_GEN_CNTL), rd(base, R_FP2_GEN_CNTL), sh->ev_in_check,
            FLAGS(ctx));
    return s;
}

/* TASK LEVEL, right after the check. `changed`: 0 nothing, 1 something, 2 not known (a probe). The hold starts before
 * `checking` ends, so no plug interrupt slips through in between. */
HOOK void vkh_check_post(vk_inst *g, char *ctx, u32 kind, u32 before, u32 changed)
{
    vk_shared *sh = g->sh;
    char *base = mmio(ctx);
    u32 noisy = 0, ms;
    AbsT q;

    sh->checks++;
    if (changed == 1) sh->checks_changed++;
    if (kind == VKC_EVENT) {
        if (g->row && reached(g->quiet_hi, g->quiet_lo)) {  /* long enough ago: a new row */
            g->row = 0;
            g->fruitless = 0;
            g->hold_ms = 0;
        }
        g->row++;
        g->fruitless = changed ? 0 : g->fruitless + 1;
        noisy = g->fruitless >= VK_FRUITLESS || g->row >= VK_ROW;
    }
    if (base)
        rec(sh, VKE_CHECK_END, g->head, kind | changed << 8, rd(base, R_FP_GEN_CNTL), rd(base, R_FP2_GEN_CNTL),
            sh->ev_in_check, before << 28 | sense(base) << 24 | sh->chk_moved << 16 |
            (g->row < 255 ? g->row : 255) << 8 | (g->fruitless < 255 ? g->fruitless : 255));
    if (!noisy) {
        hold_start(g, VKH_SETTLE, VK_AFTER_MS, before);
    } else if (sh->hold != VKH_NOISE || !held(sh)) {        /* one at a time: the other head's serves both */
        ms = g->hold_ms ? g->hold_ms * 2 : VK_HOLD_MS;
        if (ms > VK_HOLD_MAX) ms = VK_HOLD_MAX;
        g->hold_ms = ms;
        hold_start(g, VKH_NOISE, ms, before);
    }
    if (kind == VKC_EVENT) {
        q = plus_ms(sh->hold_hi, sh->hold_lo, VK_QUIET_MS);
        g->quiet_hi = q.hi;
        g->quiet_lo = q.lo;
        if (sh->chk_moved && g->row == 1) at_add(&sh->raise_gen, 1);    /* raised when the hold is over */
    }
    at_add(&sh->checking, -1);
}

/* cscGetConnection with a plug event pending: the driver's own steps, 0x4C90 to 0x4CD8, with the hooks around its check. As
 * there, only head A re-arms the two detects: one pair serves both heads. TASK LEVEL. */
void vk_plug_wrap(char *ctx)
{
    vk_inst *g = INST;
    u32 before = 0, changed;

    if (g->sh) vkh_check_pre(g);
    J_B3A0(VK_PLUG_WAIT);
    if (*(volatile u8 *)(ctx + C_HEAD) == 0) {
        J_8258(1);
        J_82B0(1);
    }
    --*(volatile u8 *)(ctx + C_PENDING);
    at_andc(&FLAGS(ctx), CF_PLUG);
    if (g->sh) before = vkh_check_begin(g, ctx, VKC_EVENT);
    changed = (J_3148(ctx, 1) & 0xFF) != 0;
    if (g->sh) vkh_check_post(g, ctx, VKC_EVENT, before, changed);
}

/* cscProbeConnection (Control 0x22, 0x7B80): Detect Displays. TASK LEVEL. The driver ignores it while an event is pending. */
long vk_probe_wrap(void *csParam, char *ctx)
{
    vk_inst *g = INST;
    u32 before;
    long err;

    if (!g->sh || *(volatile u8 *)(ctx + C_PENDING)) return J_4270(csParam, ctx);
    vkh_check_pre(g);
    before = vkh_check_begin(g, ctx, VKC_PROBE);
    err = J_4270(csParam, ctx);
    vkh_check_post(g, ctx, VKC_PROBE, before, 2);
    return err;
}

/* ---- the watchdog ----------------------------------------------------------------------------------------------- */

/* SECONDARY INTERRUPT LEVEL, no head asleep, not busy: put the interrupts-on flag back if a sleep took it (D4). The driver's
 * task-level code changes the flag word without a lock, so an update it had begun can undo this one: the next look then does
 * it again. Returns the flag word. */
static u32 gate(vk_inst *g, char *ctx, vk_head *hs)
{
    u32 fl = FLAGS(ctx);

    if (fl & CF_ENABLED) {
        g->had_on = 1;
        return fl;
    }
    if (!g->had_on || (fl & (CF_INTSET | CF_DISPON)) != (CF_INTSET | CF_DISPON)) return fl;
    at_or(&FLAGS(ctx), CF_ENABLED);
    hs->gates++;
    if (++g->gate_n <= VK_GATE_RECS) rec(g->sh, VKE_GATE, g->head, 0, fl, g->gate_n, 0, 0);
    return FLAGS(ctx);
}

/* SECONDARY INTERRUPT LEVEL: one watchdog look. Returns 0 to end the chain. */
static int tick(vk_inst *g)
{
    vk_shared *sh = g->sh;
    vk_head *hs;
    char *ctx, *base;
    u32 h = g->head, fl, want, crtc, cntl, cnt, miss, stray, gen;
    int bitoff, stalled;
    AbsT now;

    if (!sh || !h) return 0;
    hs = &sh->head[h];
    if (sh->asleep & (1UL << h)) return 0;                  /* this head is asleep: its wake starts a new chain */
    hs->ticks++;
    now = UpTime();
    hs->look_tb_lo = now.lo;
    hs->n_fp = g->n_fp;
    hs->n_fp2 = g->n_fp2;
    if (sh->busy || sh->asleep) {                           /* a whole-register writer may be running         */
        hs->standdowns++;
        hs->look_state = VKL_STOOD_DOWN;
        g->rebase = 1;
        g->aux_miss = 0;
        g->stray_miss = 0;
        return 1;
    }
    ctx = PCTX;
    if (!ctx) return 0;
    base = mmio(ctx);
    if (!base) return 1;
    fl = gate(g, ctx, hs);
    want = wants(g, ctx);
    crtc = rd(base, g->crtcreg) & CRTC_EN;
    cntl = rd(base, R_GEN_INT_CNTL);
    cnt = g->n_vbl;
    hs->look_cntl = cntl;
    hs->look_stat = rd(base, R_GEN_INT_STATUS);
    hs->look_count = cnt;
    hs->look_flags = fl;
    hs->look_pend = *(volatile u8 *)(ctx + C_PENDING);
    hs->look_fp = rd(base, R_FP_GEN_CNTL);
    hs->look_fp2 = rd(base, R_FP2_GEN_CNTL);
    hs->wanted = (want & g->enbit) != 0;
    hs->look_state = !(want & g->enbit) ? VKL_NOT_WANTED : crtc ? VKL_SEEN : VKL_CRTC_OFF;

    /* This head's VBL. The first look after a stretch it could not judge only takes the count's reference; with the
     * CRTC off there is no VBL to expect, so only the enable bit is looked at. */
    if (!(want & g->enbit)) {
        g->rebase = 1;
    } else if (g->rebase) {
        g->rebase = 0;
        g->miss = 0;
    } else {
        bitoff = !(cntl & g->enbit);
        stalled = crtc && g->ref && cnt == g->last_count;
        if (due(&g->miss, &g->fails, bitoff || stalled)) {
            if (bitoff) hs->rep_bitoff++;
            else hs->rep_stall++;
            repair(g, ctx, base, bitoff ? VKE_WD_BITOFF : VKE_WD_STALL, g->member, hs->last_dis_lr);
            g->rebase = 1;
        }
    }
    g->last_count = cnt;
    g->ref = crtc != 0;

    if (h == 1) {
        /* The three bits every Open enables. */
        miss = want & ~cntl & INT_AUX;
        if (due(&g->aux_miss, &g->aux_fails, miss != 0)) {
            hs->rep_aux++;
            if (miss & INT_FP) repair(g, ctx, base, VKE_WD_BITOFF, M_FP, sh->aux_dis_lr);
            if (miss & INT_FP2) repair(g, ctx, base, VKE_WD_BITOFF, M_FP2, sh->aux_dis_lr);
            if (miss & INT_SW) repair(g, ctx, base, VKE_WD_BITOFF, M_SW, sh->aux_dis_lr);
        }
        /* And bits nobody in this driver enables ("THE ODD STATE" above). */
        stray = want ? cntl & (sh->m3_on ? INT_STRAY & ~INT_VSYNC : INT_STRAY) : 0;
        if (due(&g->stray_miss, &g->stray_fails, stray != 0)) {
            hs->rep_stray++;
            rec(sh, VKE_WD_STRAY, h, 0, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS), cnt, stray);
            rec_flags(g, ctx, base);
            wr(base, R_GEN_INT_CNTL, rd(base, R_GEN_INT_CNTL) & ~stray);
            rec(sh, VKE_WD_AFTER, h, 0xFFFF, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS), g->n_vbl, 0);
        }
        plug_look(g, ctx, base);
    }

    /* A plug event to raise after all (P2): each head raises its own, as each has its own interrupt service. The driver's
     * gate refuses while the interrupts-on flag is off (just after a wake, say); then the next look tries again. */
    gen = sh->raise_gen;
    if (g->raise_seen != gen && !sh->checking && !held(sh)) {
        J_B940(ctx);
        if (*(volatile u8 *)(ctx + C_PENDING)) {            /* taken, or one was outstanding already */
            g->raise_seen = gen;
            rec(sh, VKE_RAISE, h, gen, FLAGS(ctx), *(volatile u8 *)(ctx + C_PENDING), 0, 0);
        }
    }
    return 1;
}

/* SECONDARY INTERRUPT LEVEL: the timer's handler, through the TVector at VK_OFF_TVEC. */
long vk_timer(void *p1, void *p2)
{
    vk_inst *g = INST;
    u32 gen = (u32)p1;

    if (gen != g->gen) return 0;                            /* a superseded chain: let it end (p2 unused)     */
    g->chain = 0;
    if (g->dying) return 0;
    if (tick(g)) arm(g, gen, 1);
    return 0;
}

/* Up to `max` return addresses outside the driver's code, nearest first: who sent this SetInterrupt. */
static u32 walk(u32 *out, u32 max)
{
    u32 lo = HDRW(VK_OFF_CODE), hi = lo + HDRW(VK_OFF_CODESZ);
    u32 fp, next, lr, n = 0, i;

    for (i = 0; i < max; i++) out[i] = 0;
    __asm__ volatile ("mr %0,1" : "=r"(fp));
    for (i = 0; i < VK_WALK_FRAMES && n < max; i++) {
        next = *(volatile u32 *)fp;
        if (next <= fp || next - fp > 0x10000 || (next & 3)) break;
        fp = next;
        lr = ((volatile u32 *)fp)[2];                       /* the LR saved in this frame: a return into its owner */
        if (lr && (lr < lo || lr >= hi)) out[n++] = lr;
    }
    return n;
}

/* ---- the wrappers Piton's call sites now reach ----------------------------------------------------------------- */

/* Initialize (0xD254) and Replace (0xD290). TASK LEVEL. The two words are set only if this same instance was up and torn down
 * before: Mac OS puts a driver back when its replacement fails. Left set, they would keep the watchdog stopped for good, and
 * let it enable interrupts before the new Open. */
HOOK void vkh_init_pre(vk_inst *g, long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long replace)
{
    g->dying = 0;
    g->had_on = 0;
    vkh_attach(g, e0, e1, e2, e3);
    if (g->sh) at_add(&g->sh->busy, 1);
    rec(g->sh, VKE_INIT_BEGIN, 0, replace, (u32)refNum, 0, 0, g->attach_err);
}

HOOK void vkh_init_post(vk_inst *g, long err)
{
    vk_shared *sh = g->sh;
    char *ctx, *base;
    u32 h;
    regs3 s;

    if (sh) at_add(&sh->busy, -1);
    ctx = PCTX;
    if ((short)err != 0 || !ctx || !sh) {
        rec(sh, VKE_INIT_END, 0, err, 0, 0, 0, 0);
        return;
    }
    h = *(volatile u8 *)(ctx + C_HEAD) + 1UL;
    if (h != 1 && h != 2) {
        rec(sh, VKE_INIT_END, 0, err, 0, 0, 0, 0xFFFF);
        return;
    }
    g->head = h;
    g->member = h == 1 ? 1 : 8;
    g->enbit = h == 1 ? 0x001 : 0x200;
    g->crtcreg = h == 1 ? R_CRTC_GEN_CNTL : R_CRTC2_GEN_CNTL;
    g->a_finis = sh->head[1].finis;                         /* head B: the interrupt set it is in now (wants())  */
    g->raise_seen = sh->raise_gen;
    if (g->created && !sh->creator_head) sh->creator_head = h;
    sh->head[h].alive = 1;
    sh->head[h].inits++;
    sh->head[h].code_base = HDRW(VK_OFF_CODE);
    at_andc(&sh->asleep, 1UL << h);                         /* a fresh instance is awake                      */
    snap(g, &s, VK_ALL);
    rec(sh, VKE_INIT_END, h, err, s.cntl, s.stat, s.count, *(volatile u32 *)(ctx + C_VBLSVC) ? 1 : 0);
    base = mmio(ctx);
    if (base && !sh->asleep) rec_flags(g, ctx, base);
    reassert(g, VKR_INIT);
    chain_start(g);
}

long vk_init_wrap(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long replace)
{
    vk_inst *g = INST;
    long err;

    vkh_init_pre(g, refNum, e0, e1, e2, e3, replace);
    err = J_CE30(refNum, e0, e1, e2, e3, replace);
    vkh_init_post(g, err);
    return err;
}

/* Finalize (0xD2CC) and Superseded (0xD308). TASK LEVEL. The timer goes first, while this code still exists. */
HOOK void vkh_fini_pre(vk_inst *g, long refNum, long superseded)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX, *base = mmio(ctx);
    long err;
    AbsT rem;
    regs3 s;

    g->dying = 1;
    if (g->chain) {
        err = CancelTimer(g->timer_id, &rem);
        g->chain = 0;
        if (err) rec(sh, VKE_TIMER_ERR, g->head, 2, 0, 0, 0, (u32)err);
    }
    snap(g, &s, VK_ALL);
    if (sh) at_add(&sh->busy, 1);
    rec(sh, VKE_FINI_BEGIN, g->head, superseded, s.cntl, s.stat, s.count, (u32)refNum);
    if (sh && base && !sh->asleep) rec_flags(g, ctx, base);
}

HOOK void vkh_fini_post(vk_inst *g, long err)
{
    vk_shared *sh = g->sh;
    u32 h = g->head;

    if (sh) at_add(&sh->busy, -1);
    if (sh && h) {
        sh->head[h].alive = 0;
        sh->head[h].wanted = 0;
        sh->head[h].finis++;
    }
    rec(sh, VKE_FINI_END, h, err, 0, 0, 0, 0);
}

long vk_fini_wrap(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long superseded)
{
    vk_inst *g = INST;
    long err;

    vkh_fini_pre(g, refNum, superseded);
    err = J_D104(refNum, e0, e1, e2, e3, superseded);
    vkh_fini_post(g, err);
    return err;
}

/* TASK LEVEL: a whole-register writer begins (Open and the mode sets); its post hook takes this back. */
HOOK void vkh_busy_pre(vk_inst *g)
{
    if (g->sh) at_add(&g->sh->busy, 1);
}

/* Open (0xD3F4). TASK LEVEL. The first one sets the start-up mode and enables this head's interrupts. */
HOOK void vkh_open_post(vk_inst *g, long err)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX, *base = mmio(ctx);
    u32 opens = ctx ? *(volatile u32 *)(ctx + C_OPENS) : 0;
    regs3 s;

    if (sh) at_add(&sh->busy, -1);
    snap(g, &s, VK_ALL);
    rec(sh, VKE_OPEN, g->head, opens, s.cntl, s.stat, s.count, (u32)err);
    if (sh && base && !sh->asleep) {
        rec_flags(g, ctx, base);
        if ((short)err == 0) {
            reassert(g, VKR_OPEN);
            if (opens == 1) hold_start(g, VKH_SETTLE, VK_SETTLE_MS, sense(base));
        }
    }
    chain_ensure(g);
}

long vk_open_wrap(void *contents)
{
    vk_inst *g = INST;
    long err;

    vkh_busy_pre(g);
    err = J_CD88(contents);
    vkh_open_post(g, err);
    return err;
}

/* cscSetInterrupt (Control 7, 0x7AD8). Records the record word as sent: 0x0000 is an enable, 0x0100 a disable,
 * anything else a stray filler (which F1 now ignores). Then who sent it. */
HOOK void vkh_setint_post(vk_inst *g, u32 word, long err)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX;
    u32 h = g->head, who[4], n;
    regs3 s;

    if (sh && h && ctx && (short)err == 0) {
        vk_head *hs = &sh->head[h];
        hs->wanted = (FLAGS(ctx) & CF_WANTED) != 0;
        if ((word >> 8) == 0) hs->si_on++;
        else hs->si_off++;
        if (word != 0x0000 && word != 0x0100) hs->si_stray++;
    }
    snap(g, &s, VK_ALL);
    rec(sh, VKE_SETINT, h, word, s.cntl, s.stat, s.count, (u32)err);
    n = walk(who, 4);
    rec(sh, VKE_SETINT_WHO, h, n, who[0], who[1], who[2], who[3]);
}

long vk_setint_wrap(u8 *csParam, char *ctx)
{
    vk_inst *g = INST;
    u32 word = 0xFFFF;
    long err;

    if (csParam) word = *(volatile u16 *)csParam;
    err = J_36FC(csParam, ctx);
    vkh_setint_post(g, word, err);
    return err;
}

#ifdef VK_SLEEP_TEST
/* TASK LEVEL: tell the sleep tracer how far the driver has got. */
static void step(vk_inst *g, u32 what)
{
    vk_shared *sh = g->sh;

    if (sh) sh->step = (sh->step & 0xFFFF0000UL) | g->head << 8 | what;
}
#endif

/* cscSetPowerState (Control 0x19, 0x7B2C). Piton overwrites the record's powerState, so it is read first. Its only error
 * for a sleep or a wake is -17, "already in that state", so the state asked for is the state it is in either way. */
HOOK void vkh_power_pre(vk_inst *g, u32 st)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX, *base = mmio(ctx);
    u32 h = g->head, bit = h ? 1UL << h : 0;
    regs3 s;

    snap(g, &s, VK_ALL);
    if (st == 0x80 && sh && bit) {
        if (ctx && (FLAGS(ctx) & CF_ENABLED)) g->had_on = 1;
        g->gate_n = 0;
        g->row = 0;
        g->fruitless = 0;
        g->hold_ms = 0;
        if (base && !sh->asleep) {                          /* the first head down: the chip is still up     */
            sh->slept_sense = (sh->hold ? sh->hold_sense : sense(base)) | 0x100;
            if (sh->hold) hold_end(g, ctx, base, 3);
        }
        at_or(&sh->asleep, bit);                            /* from here this head's watchdog ends            */
    }
    if (sh) at_add(&sh->busy, 1);
    rec(sh, VKE_POWER_BEGIN, h, st, s.cntl, s.stat, s.count, 0);
#ifdef VK_SLEEP_TEST
    step(g, VKT_POWER);
#endif
}

HOOK void vkh_power_post(vk_inst *g, u32 st, long err)
{
    vk_shared *sh = g->sh;
    char *ctx = PCTX, *base = mmio(ctx);
    u32 h = g->head, bit = h ? 1UL << h : 0;
    int wake = st >= 0x81 && st <= 0x84;
    regs3 s;

#ifdef VK_SLEEP_TEST
    step(g, VKT_POWER_DONE);
#endif
    if (sh) at_add(&sh->busy, -1);
    if (wake && sh && bit) at_andc(&sh->asleep, bit);
    if (st == 0x80) {                                       /* the chip may be down now: no registers          */
        s.cntl = 0;
        s.stat = 0;
        s.count = g->n_vbl;
    } else {
        snap(g, &s, wake ? bit : VK_ALL);
    }
    rec(sh, VKE_POWER_END, h, st, s.cntl, s.stat, s.count, (u32)err);
    if (wake && sh && base) {
        rec_flags(g, ctx, base);
        if (!sh->asleep) {                                  /* the last head up                                */
            hold_start(g, VKH_SETTLE, VK_SETTLE_MS, sh->slept_sense & 0x100 ? sh->slept_sense & 3 : sense(base));
            sh->slept_sense = 0;
        }
        reassert(g, VKR_WAKE);
        chain_start(g);
    } else if (st == 3 && (short)err == 0) {
        reassert(g, VKR_POWERON);
    }
    chain_ensure(g);
}

long vk_power_wrap(u32 *csParam, char *ctx)
{
    vk_inst *g = INST;
    u32 st = csParam ? csParam[0] : 0xFFFFFFFFUL;
    long err;

    vkh_power_pre(g, st);
    err = J_3EE0(csParam, ctx);
    vkh_power_post(g, st, err);
    return err;
}

HOOK void vkh_mode_post(vk_inst *g, u32 cs, long err)
{
    regs3 s;

    if (g->sh) at_add(&g->sh->busy, -1);
    snap(g, &s, VK_ALL);
    rec(g->sh, VKE_MODESET, g->head, cs, s.cntl, s.stat, s.count, (u32)err);
    if ((short)err == 0) reassert(g, VKR_MODESET);
    chain_ensure(g);
}

/* cscSetMode (Control 2, 0x7AA8), cscSwitchMode (Control 10, 0x7AFC) and mirroring (Control 0x25, 0x7B68). */
long vk_setmode_wrap(void *csParam, char *ctx)
{
    long err;

    vkh_busy_pre(INST);
    err = J_3344(csParam, ctx);
    vkh_mode_post(INST, 2, err);
    return err;
}

long vk_switchmode_wrap(void *csParam, char *ctx)
{
    long err;

    vkh_busy_pre(INST);
    err = J_3398(csParam, ctx);
    vkh_mode_post(INST, 10, err);
    return err;
}

long vk_mirror_wrap(void *csParam, char *ctx)
{
    long err;

    vkh_busy_pre(INST);
    err = J_4118(csParam, ctx);
    vkh_mode_post(INST, 0x25, err);
    return err;
}

/* cscGrayPage (Control 5, 0x7ACC): "THE GREY SCREEN" above. Piton paints the page; then the gamma table goes back into the
 * colour table in the direct modes, as at the end of the driver's own first Open: the same test, the same table. */
long vk_graypage_wrap(void *csParam, char *ctx)
{
    vk_inst *g = INST;
    u32 depth = *(volatile u32 *)(ctx + C_DEPTH), load;
    void *gamma = *(void *volatile *)(ctx + C_GAMMA);
    long err;

    err = J_3698(csParam, ctx);
    load = (short)err == 0 && depth > 8;
    if (load) J_03FC(ctx, gamma);
    rec(g->sh, VKE_GRAYPAGE, g->head, depth, load, (u32)gamma, 0, (u32)err);
    return err;
}

#ifdef VK_SLEEP_TEST
/* The sleep test only (patch-piton-vbl.py --sleep-test): what darkens the screen is skipped while vk_shared.keep_lit is set,
 * so that a step further on can still show itself. Here the two steps of the driver's own sleep (0xDB7C, 0xDBA0), and the
 * one of a doze, in which the PMU plug-in asks for power state 0 through the Display Manager (0x6FB0) [read]. */
void vk_lit_c864_wrap(char *ctx)
{
    vk_shared *sh = INST->sh;

    step(INST, VKT_OUTPUTS);
    if (sh && sh->keep_lit) {
        sh->step |= VKT_HELD_OUTPUTS;
        return;
    }
    J_C864(ctx);
}

void vk_lit_8924_wrap(char *ctx, long head)
{
    vk_shared *sh = INST->sh;

    step(INST, VKT_OUT_POWER);
    if (sh && sh->keep_lit) {
        sh->step |= VKT_HELD_POWER;
        return;
    }
    J_8924(ctx, head);
}

/* cscDoCommunication (Control 0x21, 0x7B74). TASK LEVEL. Before the driver's own sleep the PMU plug-in may tell the monitor
 * itself, over DDC/CI, to switch off ("Set VCP feature D6": 51 84 03 D6 00 04 and a checksum) [read]. That would
 * darken the screen as well, so it is not sent while keep_lit is set. Everything else goes to Piton as it is. */
long vk_ddc_wrap(u32 *csParam, char *ctx)
{
    vk_shared *sh = INST->sh;
    const u8 *b = csParam ? (const u8 *)csParam[6] : 0;      /* csSendBuffer; [7] is csSendSize                 */
    long err = 0;

    step(INST, VKT_DDC);
    if (sh && sh->keep_lit && b && csParam[7] >= 4 && b[2] == 0x03 && b[3] == 0xD6) {
        sh->step |= VKT_HELD_DDC;
    } else {
        if (sh) sh->step |= VKT_SEEN_DDC;
        err = J_3F74(csParam, ctx);
    }
    step(INST, VKT_DDC_DONE);
    return err;
}

/* cscSetSync (Control 0xB, 0x7B08), the other way to darken a display. {csMode, csFlags}: bits 0 to 2 of csMode switch a sync
 * signal off, for those that csFlags names; Piton takes 0 there as 3 [read]. Everything else goes to Piton as it is. */
long vk_sync_wrap(u8 *csParam, char *ctx)
{
    vk_shared *sh = INST->sh;

    if (sh && csParam && (csParam[0] & (csParam[1] ? csParam[1] : 3) & 7)) {
        step(INST, VKT_SYNC);
        if (sh->keep_lit) {
            sh->step |= VKT_HELD_SYNC;
            return 0;
        }
    }
    return J_3B7C(csParam, ctx);
}
#endif

/* ANY LEVEL: from the detours at the top of the enabler (kind 0) and the disabler (kind 1), before they run. */
void vk_note_endis(long kind, long member, u32 lr, long r3)
{
    vk_inst *g = INST;
    vk_shared *sh = g->sh;
    regs3 s;
    u32 h, t, ev = kind ? VKE_DISABLE : VKE_ENABLE;
    AbsT now;

    if (!sh) return;
    h = member == 1 ? 1 : member == 8 ? 2 : 0;
    if (h) {
        if (kind) {
            sh->head[h].endis_dis++;
            sh->head[h].last_dis_lr = lr;
        } else {
            sh->head[h].endis_en++;
        }
    } else if (member == 3) {
        sh->m3_on = !kind;
    } else if (kind && (member == M_FP || member == M_FP2 || member == M_SW)) {
        sh->aux_dis_lr = lr;
    }
    now = UpTime();
    t = now.lo;
    if (t - sh->endis_win > sh->tb_per_sec) {
        if (sh->endis_dropped) {
            rec(sh, VKE_ENDIS_DROPPED, g->head, 0, sh->endis_dropped, 0, 0, 0);
            sh->endis_dropped = 0;
        }
        sh->endis_win = t;
        sh->endis_n = 0;
    }
    if (sh->endis_n >= VK_ENDIS_PER_SEC) {
        sh->endis_dropped++;
        return;
    }
    sh->endis_n++;
    snap(g, &s, VK_ALL);
    rec(sh, ev, g->head, member, s.cntl, s.stat, lr, (u32)r3);
}
