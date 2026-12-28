/*
 * vblk.c -- the VBL fix for ATI's Jasper b226 display driver (ATY,Jasper: the AlBook's Mobility Radeon 9700).
 * Written 2026-12-21. patch-jasper-vbl.py compiles this
 * file, appends it to Jasper's code section and points Jasper's own call sites at it.
 *
 * THE PROBLEM (the deep dive, [read]). The frozen cursor at start-up is the VBL interrupt switched off in
 * GEN_INT_CNTL (0x40). Jasper enables each head's VBL once, at Initialize/Replace, and after that only a
 * SetInterrupt call turns it back on. Meanwhile:
 *   D1. SetInterrupt reads its record {csMode, filler} as 16 bits, so an "enable" with a non-zero filler disables.
 *   D2. Nothing re-enables a VBL that something else turned off.
 *   D3. The two heads are two CFM instances that share the register, and three paths write all of it: the chip
 *       init (zero; head A at Initialize/Replace, the first head up at a wake), the last head down at a sleep
 *       (zero), and the second head up at a wake (its own saved copy). The result depends on their order.
 *   D5. The mode path saves and restores the whole register around its change (CE58/CFF4) and never re-enables.
 *   (D4, a guard flag that latches off, is Piton's and Pheonix's; Jasper has none.)
 *
 * WHAT THIS ADDS (F1 to F6 of the design; one deviation, F2, below):
 *   F1  Two words patched in Jasper itself (not here): SetInterrupt reads csMode as a byte (lha -> lbz at 0x7C64),
 *       and GetInterrupt answers {csMode 1, filler 0} for "disabled" instead of {0, 1} (0x9C68), so it no longer
 *       reads "enabled" whatever the state. Initialize/Replace sets Jasper's own "wanted" byte (ctx+0x164) when the
 *       VBL service exists, since its own enable at Initialize never did, so GetInterrupt answers truthfully from
 *       the start.
 *   F3  Every exit that can leave a head's VBL off re-asserts it, if the head wants it: Initialize/Replace, SetMode,
 *       SwitchMode, a wake (power states 0x81 to 0x84) and display power-on (state 3). "Re-assert" is Jasper's own
 *       enabler, B874: it acknowledges the head's pending VBL status, then ORs in the head's enable bit.
 *   F5  A watchdog per head: a DriverServicesLib timer, every VK_TICK_MS at secondary interrupt level. It acts
 *       when the head's VBL is wanted, its service exists, and either the enable bit is off or, with the head's CRTC
 *       on, the head's VBL count (ctx+0x160, which Jasper's handler increments) has not moved, for VK_MISSES ticks
 *       in a row. It writes the record FIRST, then calls B874 (a guard records before it repairs, so the fixed build
 *       is itself the fingerprint). It does not latch: it acts again on the next silent ticks, backing off to every
 *       2 << VK_BACKOFF_MAX ticks while repairs keep failing, so a dead VBL cannot flood the log.
 *   F6  The log: a ring of records in a block both instances share (vblk_shared.h), published as a Name Registry
 *       property on the card's node. A logger at task level reads it and writes the file. Nothing here touches
 *       the File Manager.
 *   F7  (build 2) The rest of GEN_INT_CNTL. Whatever zeroes the register takes three bits Jasper keeps on: head A's
 *       VBL (0x001), head B's (0x200) and FP_DETECT (0x010), the external display's plug detection. Build 1 put
 *       back only a VBL whose CRTC was on, so with no external display 0x210 stayed off (run 54), and the interrupt
 *       that says one was plugged in could not come. Now an enable bit is restored whether or not its CRTC is on, and
 *       head B, whose Initialize enables FP_DETECT and whose handler serves it, keeps that bit too. See wants().
 *   The enabler and disabler (B874, B8F0) are also detoured through vk_note_endis, which records every call, its
 *   member and its caller: a VBL that goes off then names what turned it off.
 *
 * THE DEVIATION FROM F2. The design's F2 kept one shadow of the whole register for the card and had every writer
 * write the shadow. Jasper writes GEN_INT_CNTL in seven places, and a whole-register shadow would also overwrite
 * bits that code outside Jasper might own. So instead each head touches only the bits its own Initialize enables,
 * only through Jasper's own enabler, and the watchdog stands down while any whole-register writer may be running: a
 * chip init or teardown (Initialize/Replace, Finalize/Superseded), a power change (SetPowerState), and the mode
 * path's bracket (CE58 to CFF4). Those set vk_shared.busy, and a hardware sleep sets the head's bit in
 * vk_shared.asleep until its wake returns. A stale whole-register write (D3) is then repaired by the watchdog within
 * VK_MISSES ticks, and logged, instead of being prevented at its source.
 *
 * EXECUTION LEVELS. Every wrapper runs at its caller's level: the Device Manager's Initialize, Finalize and
 * Control calls, normally task level. vkh_attach (the Name Registry and PoolAllocateResident) runs only from
 * vk_init_wrap, which is task level by the driver contract. vk_timer runs at SECONDARY INTERRUPT LEVEL.
 * vk_note_endis runs at the level of whoever calls the enabler or disabler, possibly hardware interrupt level.
 * Below task level this code reads memory and MMIO, calls UpTime, DurationToAbsolute, SetInterruptTimer and
 * Jasper's B874 (MMIO and SynchronizeIO), and nothing else. MMIO is never read while any head is asleep, except
 * by a head whose own wake has just returned.
 *
 * THE TIMER CHAIN. One timer pending per instance at most. vk_timer clears "chain" and re-arms (setting it again)
 * unless the instance is tearing down or its head is asleep. Each chain has a generation, passed as p1; starting a
 * chain cancels the pending timer first, and a timer of an older generation does nothing. Finalize cancels the
 * pending timer before Jasper tears down, so no timer can fire into an unloaded fragment: at task level no
 * secondary interrupt handler is half-run, so "chain" says exactly whether a timer is pending.
 *
 * BUILD RULES (patch-jasper-vbl.py enforces them): no globals, no string literals, no switch tables, no calls to
 * anything but Jasper's code (J_xxxx, at code offset 0xxxxx) and the imports below. Everything this code keeps is
 * reached as r2 + an offset from vblk_layout.h.
 */
#include "vblk_layout.h"
#include "vblk_shared.h"
#include "vblk_inst.h"

typedef unsigned long  u32;
typedef unsigned short u16;
typedef unsigned char  u8;
typedef struct { u32 hi, lo; } AbsT;            /* AbsoluteTime: returned through a hidden pointer, as Jasper's own */

typedef char vk_assert_rec[(sizeof(vk_rec) == 32) ? 1 : -1];
typedef char vk_assert_head[(sizeof(vk_head) == VBLK_HEAD_SIZE) ? 1 : -1];
typedef char vk_assert_shared[(sizeof(vk_shared) == VBLK_SHARED_SIZE) ? 1 : -1];

/* ---- Jasper b226's own code (code-section offsets; the patcher checks each call site's original word) -------- */
extern long J_A8C(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long replace);      /* Initialize/Replace        */
extern long J_12FC(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long superseded);  /* Finalize/Superseded       */
extern long J_7C44(u8 *csParam, char *ctx);       /* cscSetInterrupt (F1 applied inside)                            */
extern long J_8718(u32 *csParam, char *ctx);      /* cscSetPowerState                                               */
extern long J_7674(void *csParam, char *ctx);     /* cscSetMode                                                     */
extern long J_7700(void *csParam, char *ctx);     /* cscSwitchMode                                                  */
extern long J_CE58(char *ctx, long mask);         /* the mode path's bracket: save GEN_INT_CNTL, clear bit 9        */
extern long J_CFF4(char *ctx);                    /* ... and restore the saved copy                                 */
extern void J_B874(long unused, long member);     /* the enabler: ack the member's status, OR its enable bit        */

/* ---- imports: Jasper's own glue, and two the patcher adds (SetInterruptTimer, CancelTimer) -------------------- */
extern AbsT  UpTime(void);
extern AbsT  DurationToAbsolute(long duration);
extern void *PoolAllocateResident(u32 size, u8 clear);
extern long  RegistryCStrEntryToName(const void *entry, void *parent, char *name, u8 *done);
extern long  RegistryPropertyGet(const void *entry, const char *name, void *buf, u32 *size);
extern long  RegistryPropertyCreate(const void *entry, const char *name, const void *buf, u32 size);
extern long  RegistryPropertySet(const void *entry, const char *name, const void *buf, u32 size);
extern long  SetInterruptTimer(const AbsT *when, void *handler, void *p1, u32 *timerID);
extern long  CancelTimer(u32 timerID, AbsT *remaining);

/* ---- Jasper's globals and context (b226, [read] in the deep dive) ---------------------------------------------- */
#define J_CTXPTR        0x34D4          /* data: the context pointer; 0 before Initialize and after teardown      */
#define C_SVC           0x158           /* u8: the VBL interrupt service exists                                   */
#define C_COUNT         0x160           /* u32: VBL interrupts serviced (func_814, from the head's handler)       */
#define C_WANTED        0x164           /* u8: Jasper's own "wanted": SetInterrupt writes it, GetInterrupt reads  */
#define C_MMIO          0xE8            /* the register aperture                                                  */
#define C_HEAD          0xD8F4          /* u8: 1 = head A (ATY,Jasper_A), 2 = head B                              */

/* ---- Radeon registers ------------------------------------------------------------------------------------------ */
#define R_GEN_INT_CNTL      0x040
#define R_GEN_INT_STATUS    0x044
#define R_CRTC_GEN_CNTL     0x050
#define R_CRTC2_GEN_CNTL    0x3F8
#define CRTC_EN             0x02000000UL    /* bit 25 of both CRTC_GEN_CNTL and CRTC2_GEN_CNTL                     */
#define INT_FP_DETECT       0x00000010UL    /* the external display's plug detection, in GEN_INT_CNTL and _STATUS  */
#define M_FP_DETECT         5               /* ... and its number in Jasper's interrupt set (its table, data+0x20C0) */

/* ---- tuning ---------------------------------------------------------------------------------------------------- */
#define VK_TICK_MS          250
#define VK_MISSES           2           /* silent ticks in a row before the watchdog acts                         */
#define VK_BACKOFF_MAX      5           /* while repairs keep failing, wait up to VK_MISSES << 5 ticks (16 s)     */
#define VK_ENDIS_PER_SEC    16          /* enabler/disabler records a second at most; the rest are counted        */
#define VK_WALK_FRAMES      16          /* stack frames walked for SetInterrupt's sender                          */
#define VK_ALL              0xFFFFFFFFUL

/* This instance's state (vk_inst) is in vblk_inst.h: the QEMU harness reads it too. */

typedef struct { u32 cntl, stat, count; } regs3;

/* Each wrapper is "the pre hook; Jasper's own function; the post hook". The hooks are not static and never
 * inlined, so they keep the standard calling convention and the QEMU harness (qtest/vblk_qtest.c) can call them
 * with a fake device, without Jasper's hardware code in between. */
#define HOOK __attribute__((noinline))

static inline char *toc(void)
{
    char *t;
    __asm__ volatile ("mr %0,2" : "=r"(t));
    return t;
}

#define HDR(off)    (toc() + VK_BASE + (off))
#define INST        ((vk_inst *)HDR(VK_OFF_INST))
#define JCTX        (*(char *volatile *)(toc() + J_CTXPTR))
#define HDRW(off)   (*(u32 *)HDR(off))

static inline u32 rd(char *base, u32 reg)
{
    u32 v;
    __asm__ volatile ("lwbrx %0,%1,%2\n\teieio" : "=r"(v) : "b"(base), "r"(reg) : "memory");
    return v;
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

/* GEN_INT_CNTL, GEN_INT_STATUS and this instance's VBL count. The registers stay 0 unless the shared block exists
 * and no head in `mask` is asleep (VK_ALL: none at all; one head's bit: that head's own wake has returned). */
static void snap(vk_inst *g, regs3 *s, u32 mask)
{
    char *ctx = JCTX, *base;

    s->cntl = s->stat = s->count = 0;
    if (!ctx) return;
    s->count = *(volatile u32 *)(ctx + C_COUNT);
    if (!g->sh || (g->sh->asleep & mask)) return;
    base = *(char **)(ctx + C_MMIO);
    if (!base) return;
    s->cntl = rd(base, R_GEN_INT_CNTL);
    s->stat = rd(base, R_GEN_INT_STATUS);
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
    err = RegistryPropertyCreate(g->parent, prop, &p, sizeof p);
    if (err) err = RegistryPropertySet(g->parent, prop, &p, sizeof p);
    g->sh = p;
    g->created = 1;
    rec(p, VKE_SHARED, 0, 1, (u32)p, sizeof(vk_shared), 0, (u32)err);
}

/* Arm one tick. Task level (chain_start) or secondary interrupt level (vk_timer). */
static void arm(vk_inst *g, u32 gen, u32 where)
{
    AbsT now, d, when;
    u32 id = 0;
    long err;

    now = UpTime();
    d = DurationToAbsolute(VK_TICK_MS);
    when.lo = now.lo + d.lo;
    when.hi = now.hi + d.hi + (when.lo < now.lo);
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
 *   - its head's VBL, while that is wanted and its interrupt service exists;
 *   - for head B also FP_DETECT, from an enabler call for it to a disabler call for it, by anyone. Jasper enables it at
 *     the end of head B's Initialize, whose handler (170A0) serves it. Jasper itself switches it off in only two places,
 *     both inside a busy stretch: the chip init (16F54, from Initialize and from each head's wake) and head A's
 *     teardown. While a head sleeps it stays as Jasper left it: the last head to wake puts the saved register back.
 * Nothing for head B once head A was torn down after head B came up: head A's instance made the card's interrupt set,
 * with head B's handlers in it, and deletes it (C098), so a bit set then would raise an interrupt nobody serves. */
static u32 wants(vk_inst *g, char *ctx)
{
    vk_shared *sh = g->sh;
    u32 h = g->head, m = 0;

    if (h == 2 && sh->head[1].finis != g->a_finis) return 0;
    if (*(volatile u8 *)(ctx + C_SVC) && sh->head[h].wanted) m = g->enbit;
    if (h == 2 && sh->fp_wanted && !sh->asleep) m |= INT_FP_DETECT;
    return m;
}

/* TASK LEVEL, at an exit: each bit this instance must keep on and that is off is recorded, then set. */
static void reassert(vk_inst *g, u32 why)
{
    vk_shared *sh = g->sh;
    char *ctx = JCTX, *base;
    u32 h = g->head, off, i, fp;

    if (!sh || !h || !ctx || sh->busy || (sh->asleep & (1UL << h))) return;
    base = *(char **)(ctx + C_MMIO);
    if (!base) return;
    off = wants(g, ctx) & ~rd(base, R_GEN_INT_CNTL);
    for (i = 0; i < 2; i++) {
        fp = i;
        if (!(off & (fp ? INT_FP_DETECT : g->enbit))) continue;
        rec(sh, VKE_REASSERT, h, fp ? why | M_FP_DETECT << 8 : why, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS),
            *(volatile u32 *)(ctx + C_COUNT), fp ? sh->fp_dis_lr : sh->head[h].last_dis_lr);
        sh->head[h].reasserts++;
        J_B874(0, fp ? M_FP_DETECT : g->member);
    }
}

/* One member's look: 1 when it has been bad for VK_MISSES looks in a row, or for twice, four times ... as many while
 * repairs keep failing. The caller then repairs it. */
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
    rec(g->sh, ev, g->head, member, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS),
        *(volatile u32 *)(ctx + C_COUNT), dis_lr);
    J_B874(0, member);
    rec(g->sh, VKE_WD_AFTER, g->head, member, rd(base, R_GEN_INT_CNTL), rd(base, R_GEN_INT_STATUS),
        *(volatile u32 *)(ctx + C_COUNT), 0);
}

/* SECONDARY INTERRUPT LEVEL: one watchdog look. Returns 0 to end the chain. */
static int tick(vk_inst *g)
{
    vk_shared *sh = g->sh;
    vk_head *hs;
    char *ctx, *base;
    u32 h = g->head, want, crtc, cntl, cnt;
    int bitoff, stalled;
    AbsT now;

    if (!sh || !h) return 0;
    hs = &sh->head[h];
    if (sh->asleep & (1UL << h)) return 0;                  /* this head is asleep: its wake starts a new chain */
    hs->ticks++;
    now = UpTime();
    hs->look_tb_lo = now.lo;
    if (sh->busy || sh->asleep) {                           /* a whole-register writer may be running         */
        hs->standdowns++;
        hs->look_state = VKL_STOOD_DOWN;
        g->rebase = 1;
        g->fp_miss = 0;
        return 1;
    }
    ctx = JCTX;
    if (!ctx) return 0;
    want = wants(g, ctx);
    base = *(char **)(ctx + C_MMIO);
    if (!want || !base) {
        hs->look_state = VKL_NOT_WANTED;
        g->rebase = 1;
        g->fp_miss = 0;
        return 1;
    }
    crtc = rd(base, g->crtcreg) & CRTC_EN;
    cntl = rd(base, R_GEN_INT_CNTL);
    cnt = *(volatile u32 *)(ctx + C_COUNT);
    hs->look_cntl = cntl;
    hs->look_stat = rd(base, R_GEN_INT_STATUS);
    hs->look_count = cnt;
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

    /* The external display's plug detection (head B only: wants() never names it for head A). */
    if (due(&g->fp_miss, &g->fp_fails, (want & INT_FP_DETECT & ~cntl) != 0)) {
        hs->rep_fp++;
        repair(g, ctx, base, VKE_WD_BITOFF, M_FP_DETECT, sh->fp_dis_lr);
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

/* ---- the wrappers Jasper's call sites now reach ---------------------------------------------------------------- */

/* Initialize (0x15BC) and Replace (0x15F8). TASK LEVEL. */
HOOK void vkh_init_pre(vk_inst *g, long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long replace)
{
    vkh_attach(g, e0, e1, e2, e3);
    if (g->sh) at_add(&g->sh->busy, 1);
    rec(g->sh, VKE_INIT_BEGIN, 0, replace, (u32)refNum, 0, 0, g->attach_err);
}

HOOK void vkh_init_post(vk_inst *g, long err)
{
    vk_shared *sh = g->sh;
    char *ctx;
    u32 h, svc;
    regs3 s;

    if (sh) at_add(&sh->busy, -1);
    ctx = JCTX;
    if ((short)err != 0 || !ctx || !sh) {
        rec(sh, VKE_INIT_END, 0, err, 0, 0, 0, 0);
        return;
    }
    h = *(volatile u8 *)(ctx + C_HEAD);
    if (h != 1 && h != 2) {
        rec(sh, VKE_INIT_END, h, err, 0, 0, 0, 0xFFFF);
        return;
    }
    g->head = h;
    g->member = h == 1 ? 1 : 8;
    g->enbit = h == 1 ? 0x001 : 0x200;
    g->crtcreg = h == 1 ? R_CRTC_GEN_CNTL : R_CRTC2_GEN_CNTL;
    g->a_finis = sh->head[1].finis;                         /* head B: the interrupt set it is in now (wants())  */
    if (g->created && !sh->creator_head) sh->creator_head = h;
    svc =*(volatile u8 *)(ctx + C_SVC) ? 1 : 0;
    if (svc) *(volatile u8 *)(ctx + C_WANTED) = 1;          /* Jasper's own enable just ran: say so (F1)       */
    sh->head[h].wanted = svc;
    sh->head[h].alive = 1;
    sh->head[h].inits++;
    sh->head[h].code_base = HDRW(VK_OFF_CODE);
    at_andc(&sh->asleep, 1UL << h);                         /* a fresh instance is awake                      */
    snap(g, &s, VK_ALL);
    rec(sh, VKE_INIT_END, h, err, s.cntl, s.stat, s.count, (svc << 8) | svc);
    reassert(g, VKR_INIT);
    chain_start(g);
}

long vk_init_wrap(long refNum, u32 e0, u32 e1, u32 e2, u32 e3, long replace)
{
    vk_inst *g = INST;
    long err;

    vkh_init_pre(g, refNum, e0, e1, e2, e3, replace);
    err = J_A8C(refNum, e0, e1, e2, e3, replace);
    vkh_init_post(g, err);
    return err;
}

/* Finalize (0x1634) and Superseded (0x1670). TASK LEVEL. The timer goes first, while this code still exists. */
HOOK void vkh_fini_pre(vk_inst *g, long refNum, long superseded)
{
    vk_shared *sh = g->sh;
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
    err = J_12FC(refNum, e0, e1, e2, e3, superseded);
    vkh_fini_post(g, err);
    return err;
}

/* cscSetInterrupt (Control 7, 0x18190). Records the record word as sent: 0x0000 is an enable, 0x0100 a disable,
 * anything else a stray filler (which F1 now ignores). Then who sent it. */
HOOK void vkh_setint_post(vk_inst *g, u32 word, long err)
{
    vk_shared *sh = g->sh;
    u32 h = g->head, who[4], n;
    regs3 s;

    if (sh && h && (short)err == 0) {
        vk_head *hs = &sh->head[h];
        hs->wanted = (word >> 8) == 0;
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
    err = J_7C44(csParam, ctx);
    vkh_setint_post(g, word, err);
    return err;
}

/* cscSetPowerState (Control 0x19, 0x18230). Jasper overwrites the record's powerState, so it is read first. */
HOOK void vkh_power_pre(vk_inst *g, u32 st)
{
    vk_shared *sh = g->sh;
    u32 h = g->head, bit = h ? 1UL << h : 0;
    regs3 s;

    snap(g, &s, VK_ALL);
    if (st == 0x80 && sh && bit) at_or(&sh->asleep, bit);  /* from here this head's watchdog ends            */
    if (sh) at_add(&sh->busy, 1);
    rec(sh, VKE_POWER_BEGIN, h, st, s.cntl, s.stat, s.count, 0);
}

HOOK void vkh_power_post(vk_inst *g, u32 st, long err)
{
    vk_shared *sh = g->sh;
    u32 h = g->head, bit = h ? 1UL << h : 0;
    int wake = st >= 0x81 && st <= 0x84;
    regs3 s;

    if (sh) at_add(&sh->busy, -1);
    if (wake && (short)err == 0 && sh && bit) at_andc(&sh->asleep, bit);
    if (st == 0x80) {                                       /* the chip may be down now: no registers          */
        s.cntl = 0;
        s.stat = 0;
        s.count = 0;
    } else {
        snap(g, &s, wake ? bit : VK_ALL);
    }
    rec(sh, VKE_POWER_END, h, st, s.cntl, s.stat, s.count, (u32)err);
    if ((short)err == 0) {
        if (wake) {
            reassert(g, VKR_WAKE);
            chain_start(g);
        } else if (st == 3) {
            reassert(g, VKR_POWERON);
        }
    }
    chain_ensure(g);
}

long vk_power_wrap(u32 *csParam, char *ctx)
{
    vk_inst *g = INST;
    u32 st = csParam ? csParam[0] : 0xFFFFFFFFUL;
    long err;

    vkh_power_pre(g, st);
    err = J_8718(csParam, ctx);
    vkh_power_post(g, st, err);
    return err;
}

HOOK void vkh_mode_post(vk_inst *g, u32 cs, long err)
{
    regs3 s;

    snap(g, &s, VK_ALL);
    rec(g->sh, VKE_MODESET, g->head, cs, s.cntl, s.stat, s.count, (u32)err);
    if ((short)err == 0) reassert(g, VKR_MODESET);
    chain_ensure(g);
}

/* cscSetMode (Control 2, 0x1812C) and cscSwitchMode (Control 10, 0x181CC). */
long vk_setmode_wrap(void *csParam, char *ctx)
{
    long err = J_7674(csParam, ctx);

    vkh_mode_post(INST, 2, err);
    return err;
}

long vk_switchmode_wrap(void *csParam, char *ctx)
{
    long err = J_7700(csParam, ctx);

    vkh_mode_post(INST, 10, err);
    return err;
}

/* The mode path's bracket (E604: 0xE81C and 0xE954 save, 0xE898 and 0xE99C restore). Between them Jasper keeps
 * head B's VBL off on purpose (and, by the look of E584, polls for it), so the watchdog stands down. */
HOOK void vkh_bracket_pre(vk_inst *g, long mask)
{
    regs3 s;

    if (g->sh) at_add(&g->sh->busy, 1);
    snap(g, &s, VK_ALL);
    rec(g->sh, VKE_BRACKET_BEGIN, g->head, mask, s.cntl, s.stat, s.count, 0);
}

HOOK void vkh_bracket_post(vk_inst *g)
{
    regs3 s;

    snap(g, &s, VK_ALL);
    rec(g->sh, VKE_BRACKET_END, g->head, 0, s.cntl, s.stat, s.count, 0);
    if (g->sh) at_add(&g->sh->busy, -1);
}

long vk_ce58_wrap(char *ctx, long mask)
{
    vkh_bracket_pre(INST, mask);
    return J_CE58(ctx, mask);
}

long vk_cff4_wrap(char *ctx)
{
    long r = J_CFF4(ctx);

    vkh_bracket_post(INST);
    return r;
}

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
    } else if (member == M_FP_DETECT) {                     /* before the call acts, so no look can fight it    */
        if (kind) sh->fp_dis_lr = lr;
        sh->fp_wanted = !kind;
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
