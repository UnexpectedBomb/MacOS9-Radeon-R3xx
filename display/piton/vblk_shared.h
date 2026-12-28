/*
 * vblk_shared.h -- the block the patched Piton's two instances share, and the logger reads.
 *
 * Each of the card's two heads (ATY,Piton_A and ATY,Piton_B) is its own CFM instance of the driver, with its own globals.
 * They share the interrupt registers and the plug-detect lines, so they need one place to say "a sleep, a chip init or a
 * mode set is under way: leave the registers alone" and "a connection check is running: plug events are its own doing".
 * The first instance up allocates this block (PoolAllocateResident: resident, safe at any execution level) and publishes
 * its address as a 4-byte Name Registry property, VBLK_PROP, on the card's node (the two heads' parent); the second finds
 * it there. It is never freed, so a reader can never see it go away.
 *
 * The ring holds the log's records. Writers reserve a slot with lwarx/stwcx. (any execution level), fill it, and
 * write its seq last. The reader (the logger, at task level) takes a record only if its seq is the one it expects.
 *
 * The layout is the same for the PowerPC driver and the 68K logger: every field is a 32-bit word except the two
 * bytes and the halfword at offset 12 of a record, so no compiler pads anything. Both builds assert the sizes.
 *
 * It started as the Jasper fix's block (../jasper/jasper-vbl/vblk_shared.h). The magic, the property and the
 * event numbers differ, so neither fix's logger can mistake the other's block for its own.
 */
#ifndef VBLK_SHARED_H
#define VBLK_SHARED_H

#define VBLK_MAGIC_SHARED   0x56424C70UL     /* 'VBLp' */
#define VBLK_LAYOUT         1
#define VBLK_NREC           256              /* records in the ring; a power of two */
#define VBLK_PROP           "piton-vblk-shared"

/* Events (vk_rec.ev). a, b, c, d are GEN_INT_CNTL, GEN_INT_STATUS, the head's VBL count and an extra word unless
 * noted. "No registers" means a and b are 0 because the chip may be powered down at that point. */
enum {
    VKE_SHARED = 1,     /* aux 1 created, 0 found; a = block address, b = its size, d = the Registry error        */
    VKE_INIT_BEGIN,     /* aux = Replace (1) or Initialize (0); a = refNum. No registers.                         */
    VKE_INIT_END,       /* aux = the result; d = 1 if the VBL service exists, 0xFFFF for a bad head byte          */
    VKE_FINI_BEGIN,     /* aux = Superseded (1) or Finalize (0); d = refNum                                       */
    VKE_FINI_END,       /* aux = the result. No registers (the driver's globals are gone).                       */
    VKE_OPEN,           /* Open returned; aux = the open count; registers after; d = the result                  */
    VKE_SETINT,         /* aux = the record word as sent ({csMode, filler}); registers after; d = the result     */
    VKE_SETINT_WHO,     /* aux = how many; a..d = return addresses outside the driver, nearest first              */
    VKE_POWER_BEGIN,    /* aux = the power state asked for. Registers only when the chip is known to be up.      */
    VKE_POWER_END,      /* aux = the power state; d = the result. Registers only when the chip is known to be up. */
    VKE_MODESET,        /* aux = the csCode (2 SetMode, 10 SwitchMode, 0x25 mirroring); registers after; d = the
                           result                                                                                */
    VKE_ENABLE,         /* the enabler 7F18 was called; aux = member; registers before; c = caller; d = r3        */
    VKE_DISABLE,        /* the disabler 7FAC was called; the same fields                                          */
    VKE_WD_BITOFF,      /* WATCHDOG, before it acts: a member this head must keep enabled has its bit off; aux = the
                           member (the head's VBL, or for head A also 5, 10 or 19); d = the last disabler call's
                           caller for it                                                                          */
    VKE_WD_STALL,       /* WATCHDOG, before it acts: the enable bit is on but the VBL count has not moved         */
    VKE_WD_STRAY,       /* WATCHDOG, before it acts: bits the driver never enables are on; d = which              */
    VKE_WD_AFTER,       /* WATCHDOG: the registers right after its action; aux = the member, or 0xFFFF: stray bits */
    VKE_REASSERT,       /* an exit (init, open, mode set, wake, power-on) found a member's enable bit off and set it;
                           aux = the reason (VKR_*) in the low byte and the member in the high byte; registers
                           before; d = the last disabler call's caller for it                                    */
    VKE_TIMER_ERR,      /* SetInterruptTimer or CancelTimer failed; aux = where (0 start, 1 re-arm, 2 teardown, 3
                           restart); d = the error                                                               */
    VKE_WD_START,       /* the watchdog's timer chain started; a = its generation; d = the error                  */
    VKE_ENDIS_DROPPED,  /* enabler/disabler records were dropped (more than VK_ENDIS_PER_SEC a second); a = how many */
    VKE_FLAGS,          /* the driver's own state, beside the record before it: aux = its pending byte; a = the flag
                           word ctx+4; b = FP_GEN_CNTL; c = FP2_GEN_CNTL; d = the open count << 16 | connection bits  */
    VKE_GATE,           /* the interrupts-on flag 0x40, lost in a sleep, was put back; a = the flag word before, b =
                           how many times since that sleep                                                       */
    VKE_EVENT,          /* a plug interrupt was handed to the driver, which had none outstanding; a = FP_GEN_CNTL, b =
                           FP2_GEN_CNTL, c = FP interrupts << 16 | FP2 interrupts, d = the flag word             */
    VKE_CHECK_BEGIN,    /* a connection check begins; aux = VKC_*; a = FP_GEN_CNTL, b = FP2_GEN_CNTL; c = events
                           dropped during checks so far; d = the flag word                                       */
    VKE_CHECK_END,      /* ... and ended; aux = VKC_* | what changed << 8 (0 nothing, 1 something, 2 not known); a, b as
                           above; c = events dropped during checks so far; d = the sense bits before << 28 | after << 24
                           | 1 if they moved for a second meanwhile << 16 | event checks in a row << 8 | those of them
                           in a row that changed nothing                                                         */
    VKE_HOLD,           /* plug events are held off; aux = VKH_*; a = for how many ms; b = the sense bits its end is
                           compared with; c = events dropped by holds so far; d = holds so far                   */
    VKE_HOLD_END,       /* aux = why (1 the time is over, 2 the sense has stayed different, 3 a sleep); a, b as in
                           CHECK_BEGIN; c = events dropped by holds so far; d = VKH_* << 8 | 1 if a plug event is
                           raised after all, because the sense is not what it was                                */
    VKE_RAISE,          /* the watchdog raises a plug event itself (both heads do); aux = the generation; a = the flag
                           word; b = the pending byte                                                            */
    VKE_GRAYPAGE,       /* cscGrayPage returned; aux = the depth in bits; a = 1 if the gamma table went back into the colour
                           table; b = the gamma table's address; d = the result. No registers.                   */
    VKE_COUNT
};

enum { VKR_INIT = 1, VKR_MODESET, VKR_WAKE, VKR_POWERON, VKR_OPEN };
enum { VKC_EVENT = 1, VKC_PROBE };      /* cscGetConnection served a plug event; cscProbeConnection (Detect Displays)     */
enum { VKH_NOISE = 1, VKH_SETTLE };     /* too many checks in a row; the driver itself has just switched the outputs      */

/* vk_shared.step, for the sleep tracer: what a driver built with --sleep-test did last in cscSetPowerState or in the
 * plug-in's DDC/CI exchange, in the low byte; the head (1 or 2) in the next; and the VKT_HELD_ bits, which only the tracer
 * clears. */
enum {
    VKT_POWER = 1,      /* cscSetPowerState was called                                                            */
    VKT_OUTPUTS,        /* a sleep (func_DA9C), or a doze (states 0 to 2), is at switching the outputs off, C864   */
    VKT_OUT_POWER,      /* ... and a sleep at switching their power off, 8924                                     */
    VKT_POWER_DONE,     /* cscSetPowerState has returned                                                          */
    VKT_DDC,            /* cscDoCommunication was called: a message to the monitor over DDC                       */
    VKT_DDC_DONE,       /* ... and has returned                                                                   */
    VKT_SYNC            /* cscSetSync was called, to switch a sync signal off                                     */
};
#define VKT_HELD_OUTPUTS   0x00010000UL     /* C864 was skipped                                                  */
#define VKT_HELD_POWER     0x00020000UL     /* 8924 was skipped                                                  */
#define VKT_HELD_DDC       0x00040000UL     /* "switch yourself off" was not sent to the monitor                 */
#define VKT_SEEN_DDC       0x00080000UL     /* some other DDC message was passed on                              */
#define VKT_HELD_SYNC      0x00100000UL     /* no sync signal was switched off                                   */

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
    VKL_SEEN,           /* the look_ words are this tick's                                                        */
    VKL_CRTC_OFF,       /* the head's CRTC is off: no VBL to expect (head B without a second display); the look_
                           words are this tick's too                                                             */
    VKL_NOT_WANTED,     /* the VBL is not wanted, or its service or interrupt set does not exist                  */
    VKL_STOOD_DOWN      /* busy, or a head asleep: no registers read                                              */
};

typedef struct vk_head {                /* 128 bytes: one head's state and tallies */
    volatile unsigned long alive;       /* 1 from a successful Initialize/Replace to its teardown                  */
    volatile unsigned long wanted;      /* 1 while the driver's own flag says this head's VBL is wanted            */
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
    volatile unsigned long look_flags, look_pend;   /* the driver's flag word ctx+4 and its pending byte           */
    volatile unsigned long look_fp, look_fp2;       /* FP_GEN_CNTL, FP2_GEN_CNTL                                   */
    volatile unsigned long n_fp, n_fp2; /* interrupts this instance's two plug-detect handlers served              */
    unsigned long rep_aux, rep_stray;   /* head A: watchdog repairs of members 5, 10 and 19; stray bits cleared    */
    unsigned long gates;                /* the interrupts-on flag put back after a sleep                           */
    unsigned long spare[1];
} vk_head;

typedef struct vk_shared {
    unsigned long magic, layout, size, nrec;
    unsigned long tb_per_sec;           /* DurationToAbsolute(1000 ms), low word: timebase ticks per second         */
    unsigned long build;                /* the creator's build stamp (VK_FIX_VERSION << 16 | the patcher's build)  */
    unsigned long date, time;           /* the creator's build date and time                                      */
    unsigned long code_base, code_size; /* the driver's code section, to name the addresses in records             */
    volatile unsigned long busy;        /* > 0 while an init, an open, a mode set, a power change or a teardown runs */
    volatile unsigned long asleep;      /* bit (1 << head) from a hardware sleep until that head's wake returns     */
    volatile unsigned long widx;        /* records reserved so far                                                 */
    unsigned long creator_head;         /* 0: the creator did not know its head yet (always, at Initialize)        */
    volatile unsigned long endis_win;   /* the enabler/disabler record budget: the window's start (tb_lo)           */
    volatile unsigned long endis_n;     /* ... records in the window                                               */
    volatile unsigned long endis_dropped;
    unsigned long aux_dis_lr;           /* the caller of the last disabler call for members 5, 10 and 19           */
    volatile unsigned long m3_on;       /* 1 while member 3 (VSYNC A, bit 2) was enabled through the driver        */

    /* Plug events. Dropped ones are not lost: the sense bits are compared afterwards (vblk.c, "THE PLUG LOOP"). */
    volatile unsigned long checking;    /* > 0 while a connection check runs                                       */
    volatile unsigned long chk_sense, chk_moved;  /* the sense bits before it; 1 once they stayed different for 1 s */
    volatile unsigned long ev_passed;   /* plug interrupts handed to the driver's own gate                         */
    volatile unsigned long ev_in_check, ev_in_hold;   /* ... and dropped, by a check and by a hold                  */
    volatile unsigned long raise_gen;   /* bumped to make both heads' watchdogs raise a plug event                 */
    volatile unsigned long hold;        /* VKH_* while plug events are held off, else 0                            */
    volatile unsigned long hold_hi, hold_lo;  /* UpTime() at which it ends                                         */
    volatile unsigned long hold_sense;  /* the sense bits it is compared with at its end                           */
    volatile unsigned long early_hi, early_lo;    /* a VKH_NOISE hold: UpTime() from which it may end early ...     */
    volatile unsigned long early_looks; /* ... once the sense has been different for this many looks in a row      */
    unsigned long holds;
    unsigned long checks, checks_changed;
    unsigned long slept_sense;          /* the sense bits at the last sleep | 0x100 (0: none taken)                */
    volatile unsigned long keep_lit;    /* the sleep test only: nonzero keeps the outputs on through a sleep. Only a
                                           driver built with the patcher's --sleep-test reads it ...               */
    unsigned long can_keep_lit;         /* ... and only that one sets this to 1 ...                                */
    volatile unsigned long step;        /* ... or writes this: how far the driver's own sleep has got (VKT_*)      */
    vk_head head[3];                    /* [1] head A (ATY,Piton_A), [2] head B; [0] unused                        */
    vk_rec ring[VBLK_NREC];
} vk_shared;

#define VBLK_HEAD_SIZE     128
#define VBLK_SHARED_SIZE   (40 * 4 + 3 * VBLK_HEAD_SIZE + VBLK_NREC * 32)

#endif
