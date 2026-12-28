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
    volatile unsigned long dying;       /* set at teardown: no new timer                                          */
    volatile unsigned long gen;         /* the current timer chain's generation                                   */
    volatile unsigned long chain;       /* 1 while a timer of this generation is pending                          */
    unsigned long timer_id;
    unsigned long last_count, miss, rebase, fails;
    unsigned long attach_err, created;
    unsigned long parent[4];            /* the card's node (both heads' parent): a RegEntryID                     */
    unsigned long ref;                  /* 1 when last_count was taken with the CRTC on: a stall can be judged    */
    unsigned long fp_miss, fp_fails;    /* head B: miss and fails for FP_DETECT                                   */
    unsigned long a_finis;              /* head B: head A's teardowns when this instance came up                  */
    unsigned long spare[9];
} vk_inst;

typedef char vk_assert_inst[(sizeof(vk_inst) <= VK_INST_SIZE) ? 1 : -1];

#endif
