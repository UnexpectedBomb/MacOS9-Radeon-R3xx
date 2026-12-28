/*
 * vblk_inst.h -- one instance's state, in the driver's data section at VK_BASE + VK_OFF_INST (vblk_layout.h).
 * vblk.c keeps it; the QEMU harness (qtest/vblk_qtest.c) reads it to check what the hooks did. Zero at load.
 */
#ifndef VBLK_INST_H
#define VBLK_INST_H

#include "vblk_layout.h"
#include "vblk_shared.h"

typedef struct vk_inst {
    vk_shared *sh;                      /* the shared block, once found or made                                   */
    unsigned long head, member, enbit, crtcreg;   /* 0 until Initialize/Replace returns                           */
    volatile unsigned long n_vbl;       /* VBL interrupts served (counted by the patcher's stub at B780)          */
    volatile unsigned long n_fp, n_fp2; /* plug interrupts served (the stubs at B8F0 and B918)                    */
    volatile unsigned long dying;       /* set at teardown: no new timer                                          */
    volatile unsigned long gen;         /* the current timer chain's generation                                   */
    volatile unsigned long chain;       /* 1 while a timer of this generation is pending                          */
    unsigned long timer_id;
    unsigned long last_count, miss, rebase, fails;
    unsigned long ref;                  /* 1 when last_count was taken with the CRTC on: a stall can be judged    */
    unsigned long attach_err, created;
    unsigned long parent[4];            /* the card's node (both heads' parent): a RegEntryID                     */
    unsigned long aux_miss, aux_fails;  /* head A: miss and fails for members 5, 10 and 19                        */
    unsigned long stray_miss, stray_fails;        /* head A: and for the bits the driver never enables            */
    unsigned long a_finis;              /* head B: head A's teardowns when this instance came up                  */
    unsigned long had_on;               /* the driver's interrupts-on flag 0x40 has been seen on                  */
    unsigned long gate_n;               /* times it was put back since the last sleep                             */
    unsigned long raise_seen;           /* the last raise_gen this instance acted on                              */
    unsigned long row, fruitless;       /* event checks in a row; the last of them in a row that changed nothing  */
    unsigned long quiet_hi, quiet_lo;   /* UpTime() after which the next one starts a new row                     */
    unsigned long hold_ms;              /* the length of this row's last VKH_NOISE hold, 0 before the first       */
    unsigned long hold_diff, chk_diff;  /* head A: looks in a row with the sense unlike the hold's; the check's   */
    unsigned long spare[6];
} vk_inst;

typedef char vk_assert_inst[(sizeof(vk_inst) <= VK_INST_SIZE) ? 1 : -1];
typedef char vk_assert_nvbl[(__builtin_offsetof(vk_inst, n_vbl) == VK_INST_NVBL) ? 1 : -1];
typedef char vk_assert_nfp[(__builtin_offsetof(vk_inst, n_fp) == VK_INST_NFP) ? 1 : -1];
typedef char vk_assert_nfp2[(__builtin_offsetof(vk_inst, n_fp2) == VK_INST_NFP2) ? 1 : -1];

#endif
