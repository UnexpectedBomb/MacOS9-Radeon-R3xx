/*
 * vblk_layout.h -- where the VBL fix lives inside ATI's Jasper b226 (ATY,Jasper, the AlBook's Mobility Radeon
 * 9700 driver). One source of truth: vblk.c includes it, and patch-jasper-vbl.py reads these #defines.
 *
 * Jasper's data section is 0x3C2C bytes in memory (0x34D4 initialised, then zero-filled globals up to 0x3C2C).
 * The fix appends its own block after it, at VK_BASE. Every offset here is from the data section's start, which
 * is also Jasper's TOC (r2), so the C code reaches all of it as r2 + offset, with no TOC entries of its own.
 */
#ifndef VBLK_LAYOUT_H
#define VBLK_LAYOUT_H

#define VK_BASE         0x3C30      /* the fix's block in the data section (Jasper's own ends at 0x3C2C)         */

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

/* Zero-filled, used at run time: this instance's state (vk_inst in vblk.c). */
#define VK_OFF_INST     0x40
#define VK_INST_SIZE    0x80

#define VK_SIZE         0xC0        /* the whole block                                                           */

/* The fix's version, in the build stamp and the log's banner. */
#define VK_FIX_VERSION  1

#endif
