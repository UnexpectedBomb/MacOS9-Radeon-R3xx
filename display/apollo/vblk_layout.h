/*
 * vblk_layout.h -- where the fixes live inside ATI's Apollo 1.0.1f87 (ATY,Apollo: the Radeon 9600 built into the 1.42 GHz eMac).
 * One source of truth: vblk.c includes it, and patch-apollo-vbl.py reads these #defines. From the Piton fix's file of the same
 * name (../piton), with Apollo's numbers.
 *
 * Apollo's data section is 0x1A75 bytes in memory. The fix appends its own block after it, at VK_BASE. Every offset here
 * is from the data section's start, which is also Apollo's TOC (r2), so the C code reaches all of it as r2 + offset, with
 * no TOC entries of its own.
 */
#ifndef VBLK_LAYOUT_H
#define VBLK_LAYOUT_H

#define VK_BASE         0x1A80      /* the fix's block in the data section (Apollo's own ends at 0x1A75)         */

/* Written by the patcher (initialised data): */
#define VK_OFF_MAGIC    0x00        /* 'VBLK'                                                                    */
#define VK_OFF_BUILD    0x04        /* the build stamp: fix version, then date and time as BCD-like words        */
#define VK_OFF_DATE     0x08
#define VK_OFF_TIME     0x0C
#define VK_OFF_IMP_SIT  0x10        /* import slot: DriverServicesLib SetInterruptTimer (loader relocation)      */
#define VK_OFF_IMP_CT   0x14        /* import slot: DriverServicesLib CancelTimer                                */
#define VK_OFF_TVEC     0x18        /* the watchdog's TVector {vk_timer, TOC} (RelocTVector8)                    */
#define VK_OFF_CODE     0x20        /* the code section's address (RelocBySectC)                                 */
#define VK_OFF_CODESZ   0x24        /* the code section's size, with the fix                                     */
#define VK_OFF_PROP     0x28        /* the Name Registry property's name, 24 bytes, NUL-terminated               */
#define VK_PROP_LEN     24

/* Zero-filled, used at run time: this instance's state (vk_inst in vblk_inst.h). */
#define VK_OFF_INST     0x40
#define VK_INST_SIZE    0xC0

/* Two words of it that the patcher's counting stubs increment at hardware interrupt level (vblk.c asserts them). */
#define VK_INST_NVBL    0x14        /* the VBL handler, B0B0                                                     */
#define VK_INST_NFP     0x18        /* the FP_DETECT handler, B220                                               */

#define VK_SIZE         0x100       /* the whole block                                                           */

/* The fix's version, in the build stamp and the log's banner. 1: the VBL, the plug loop and the gray screen, as in version 2 of
 * the Piton fix (driver 1.0.1f90). */
#define VK_FIX_VERSION  1

#endif
