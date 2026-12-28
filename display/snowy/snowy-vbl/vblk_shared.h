/*
 * vblk_shared.h -- the block the patched Snowy's two instances share, and the logger reads.
 *
 * Each of the card's two heads (ATY,Snowy_A and ATY,Snowy_B) is its own CFM instance of the driver, with its own
 * globals. They share one register, GEN_INT_CNTL, so they need one place to say "a sleep, a chip init or a
 * power change is under way: leave the register alone". The first instance up allocates this block
 * (PoolAllocateResident: resident, safe at any execution level) and publishes its address as a 4-byte Name Registry
 * property, VBLK_PROP, on the card's node (the two heads' parent); the second finds it there. It is never freed, so a
 * reader can never see it go away.
 *
 * The ring holds the log's records. Writers reserve a slot with lwarx/stwcx. (any execution level), fill it, and
 * write its seq last. The reader (the logger, at task level) takes a record only if its seq is the one it expects.
 *
 * The layout is the same for the PowerPC driver and the 68K logger: every field is a 32-bit word except the two
 * bytes and the halfword at offset 12 of a record, so no compiler pads anything. Both builds assert the sizes.
 *
 * The layout and the event numbers are the Jasper fix's layout 2 (../../jasper/jasper-vbl/vblk_shared.h, build 2), word
 * for word. Only the property's name differs, so a logger for one driver never picks up the other's block.
 */
#ifndef VBLK_SHARED_H
#define VBLK_SHARED_H

#define VBLK_MAGIC_SHARED   0x56424C73UL     /* 'VBLs' */
#define VBLK_LAYOUT         2                /* 2: vk_head gained the code base and the watchdog's last look */
#define VBLK_NREC           256              /* records in the ring; a power of two */
#define VBLK_PROP           "snowy-vblk-shared"

/* Not the driver's: a 4-byte property through which the QEMU harness asks the logger for its self-test, and where the
 * logger leaves its verdict. On a Mac nobody makes it. */
#define VBLK_SELFTEST       "snowy-vblk-selftest"
enum { VKT_NONE = 0, VKT_ASKED, VKT_PASSED, VKT_FAILED, VKT_NOT_RUN };

/* Events (vk_rec.ev). a, b, c, d are GEN_INT_CNTL, GEN_INT_STATUS, the head's VBL count and an extra word unless
 * noted. "No registers" means a and b are 0 because the chip may be powered down at that point. */
enum {
    VKE_SHARED = 1,     /* aux 1 created, 0 found; a = block address, b = its size, d = the Registry error        */
    VKE_INIT_BEGIN,     /* aux = Replace (1) or Initialize (0); a = refNum. No registers.                         */
    VKE_INIT_END,       /* aux = the result; d = (service exists << 8) | wanted                                   */
    VKE_FINI_BEGIN,     /* aux = Superseded (1) or Finalize (0)                                                   */
    VKE_FINI_END,       /* aux = the result. No registers (the driver's globals are gone).                       */
    VKE_SETINT,         /* aux = the record word as sent ({csMode, filler}); registers after; d = the result     */
    VKE_SETINT_WHO,     /* aux = how many; a..d = return addresses outside the driver, nearest first              */
    VKE_POWER_BEGIN,    /* aux = the power state asked for. Registers only when the chip is known to be up.      */
    VKE_POWER_END,      /* aux = the power state; d = the result. Registers only when the chip is known to be up. */
    VKE_MODESET,        /* aux = the csCode (2 SetMode, 10 SwitchMode); registers after; d = the result           */
    VKE_BRACKET_BEGIN,  /* never written here: Jasper's mode path saves and restores GEN_INT_CNTL, Snowy's does not. */
    VKE_BRACKET_END,    /* ... Both stay in the list so that every event keeps Jasper's number                    */
    VKE_ENABLE,         /* the enabler B138 was called; aux = member; registers before; c = caller; d = r3         */
    VKE_DISABLE,        /* the disabler B1B4 was called; the same fields                                          */
    VKE_WD_BITOFF,      /* WATCHDOG, before it acts: a member this head must keep enabled has its bit off; aux = the
                           member (the head's VBL, or 5 = FP_DETECT); d = the last disabler call's caller for it   */
    VKE_WD_STALL,       /* WATCHDOG, before it acts: the enable bit is on but the VBL count has not moved         */
    VKE_WD_AFTER,       /* WATCHDOG: the registers right after its enable call; aux = the member                  */
    VKE_REASSERT,       /* an exit (init, mode set, wake, power-on) found a member's enable bit off and set it; aux =
                           the reason (VKR_*) in the low byte, and in the high byte 0 for the head's VBL or 5 for
                           FP_DETECT; registers before; d = the last disabler call's caller for it               */
    VKE_TIMER_ERR,      /* SetInterruptTimer failed; aux = where (0 start, 1 re-arm); d = the error              */
    VKE_WD_START,       /* the watchdog's timer chain started; a = its generation; d = the error                  */
    VKE_ENDIS_DROPPED,  /* enabler/disabler records were dropped (more than VK_ENDIS_PER_SEC a second); a = how many */
    VKE_COUNT
};

enum { VKR_INIT = 1, VKR_MODESET, VKR_WAKE, VKR_POWERON };

typedef struct vk_rec {                 /* 32 bytes */
    volatile unsigned long seq;         /* the reserve index + 1, written last; 0 while the record is being written */
    unsigned long tb_hi, tb_lo;         /* UpTime() when it was written                                            */
    unsigned char ev, head;             /* the event; the head of the instance that wrote it (0 before it knows)   */
    unsigned short aux;
    unsigned long a, b, c, d;
} vk_rec;

/* What the watchdog's last tick saw (vk_head.look_state). */
enum {
    VKL_NONE = 0,       /* no tick has looked yet                                                                 */
    VKL_SEEN,           /* look_cntl, look_stat and look_count are this tick's                                    */
    VKL_CRTC_OFF,       /* the head's CRTC is off: no VBL to expect (head B without an external display). The three
                           look_ words are this tick's too, from build 2 on                                       */
    VKL_NOT_WANTED,     /* the VBL is not wanted, or its service does not exist (head B's goes with head A)       */
    VKL_STOOD_DOWN      /* busy, or a head asleep: no registers read                                              */
};

typedef struct vk_head {                /* 96 bytes: one head's state and tallies */
    volatile unsigned long alive;       /* 1 from a successful Initialize/Replace to its teardown                  */
    volatile unsigned long wanted;      /* 1 while this head's VBL interrupt is wanted (Init on, SetInterrupt)     */
    unsigned long inits, finis;
    unsigned long ticks, standdowns;    /* watchdog ticks; ticks it stood down (busy or another head asleep)       */
    unsigned long rep_bitoff, rep_stall;/* watchdog repairs of the VBL: bit found off; bit on, count stalled       */
    unsigned long reasserts;            /* exits that found a bit off                                              */
    unsigned long si_on, si_off, si_stray; /* SetInterrupt calls: enable, disable, a record word other than 0x0000/0x0100 */
    unsigned long timer_errs;
    unsigned long last_dis_lr;          /* the caller of the last disabler call for this head's VBL member         */
    unsigned long endis_en, endis_dis;  /* enabler / disabler calls for this head's VBL member                     */
    unsigned long code_base;            /* this instance's code section (both heads may share one)                 */
    volatile unsigned long look_state;  /* VKL_*: what the last tick saw                                           */
    volatile unsigned long look_cntl, look_stat, look_count;  /* GEN_INT_CNTL, GEN_INT_STATUS, the VBL count       */
    volatile unsigned long look_tb_lo;  /* UpTime()'s low word at that tick                                        */
    unsigned long rep_fp;               /* head B: watchdog repairs of FP_DETECT (build 2 on)                      */
    unsigned long spare[1];
} vk_head;

typedef struct vk_shared {
    unsigned long magic, layout, size, nrec;
    unsigned long tb_per_sec;           /* DurationToAbsolute(1000 ms), low word: timebase ticks per second         */
    unsigned long build;                /* the creator's build stamp (VK_FIX_VERSION << 16 | the patcher's build)  */
    unsigned long date, time;           /* the creator's build date and time                                      */
    unsigned long code_base, code_size; /* the driver's code section, to name the addresses in records             */
    volatile unsigned long busy;        /* > 0 while an init, a power change or a teardown runs                     */
    volatile unsigned long asleep;      /* bit (1 << head) from a hardware sleep until that head's wake returns     */
    volatile unsigned long widx;        /* records reserved so far                                                 */
    unsigned long creator_head;         /* 0: the creator did not know its head yet (always, at Initialize)        */
    volatile unsigned long endis_win;   /* the enabler/disabler record budget: the window's start (tb_lo)           */
    volatile unsigned long endis_n;     /* ... records in the window                                               */
    volatile unsigned long endis_dropped;
    volatile unsigned long fp_wanted;   /* 1 from an enabler call for FP_DETECT to a disabler call for it (build 2 on) */
    unsigned long fp_dis_lr;            /* the caller of the last disabler call for FP_DETECT                      */
    unsigned long spare[1];
    vk_head head[3];                   /* [1] head A (ATY,Snowy_A), [2] head B; [0] unused                        */
    vk_rec ring[VBLK_NREC];
} vk_shared;

#define VBLK_HEAD_SIZE     96
#define VBLK_SHARED_SIZE   (20 * 4 + 3 * VBLK_HEAD_SIZE + VBLK_NREC * 32)

#endif
