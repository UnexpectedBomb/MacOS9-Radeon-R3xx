/*
 * rv_regs.h -- R3xx RAVE: every register and field the engine writes or reads.
 *
 * The 3D list is R3xx 3D Test v2's (a probe of mine: r3xx_3d2.c, region "regs"), whose every value its hosttest
 * checked against xf86-video-ati 6.14.6's radeon_reg.h (X) and Mesa 24.0.0's r300_reg.h (M) and whose sequences ran
 * on the MDD's 9600. The names after R3D_ are theirs. R1's additions (marked "R1") are new to this card: hosttest/
 * checks each against the same two headers. Registers outside the 3D engine are
 * QD Accel 1.0b2's and Engine Test v3's list (r3xx_2d_display_registers.md).
 */
#ifndef RV_REGS_H
#define RV_REGS_H

/* ---- outside the 3D engine ---------------------------------------------------------------------------------- */
#define R_RBBM_SOFT_RESET     0x00F0UL
#define R_CONFIG_MEMSIZE      0x00F8UL
#define R_CONFIG_APER_0_BASE  0x0100UL
#define R_CONFIG_APER_SIZE    0x0108UL
#define R_HOST_PATH_CNTL      0x0130UL
#define R_MC_FB_LOCATION      0x0148UL
#define R_MC_AGP_LOCATION     0x014CUL
#define R_MC_STATUS           0x0150UL      /* AlBook run 32: logged decoded at the re-init (X, L RADEON_MC_STATUS) */
#define MC_MEM_PWRUP_COMPL    0x0000000FUL  /* X, L R300_MEM_PWRUP_COMPLETE: channels A B C D */
#define MC_IDLE_R300          0x00000010UL  /* X, L R300_MC_IDLE. Reads 0 on the AlBook even idle at UT's launch (Sleep
                                             * Trace, run 28: MC_STATUS 0x00000003), so nothing waits on it */
#define R_CRTC_GEN_CNTL       0x0050UL
#define R_CRTC_OFFSET         0x0224UL
#define R_CRTC_OFFSET_CNTL    0x0228UL
#define R_DISPLAY_BASE_ADDR   0x023CUL
#define R_CUR_OFFSET          0x0260UL
#define R_CRTC2_OFFSET        0x0324UL
#define R_CRTC2_DISPLAY_BASE_ADDR 0x033CUL  /* the AlBook port: CRTC2_OFFSET is relative to it (radeon_reg.h) */
#define R_CRTC2_GEN_CNTL      0x03F8UL
#define R_SURFACE_CNTL        0x0B00UL
#define R_SURFACE0_LOWER      0x0B04UL      /* SURFACEn: +16n lower, +16n+4 upper, +16n+8 info */
/* P1c, the page flip (fast path F10; DESIGN.md "P1c"): the CRTC's offset and its control as ATI's R200_3D flips
 * (func_4B140, func_4A170) and as Linux v6.6's radeon_reg.h (L) and X's (X) name them; hosttest checks each */
#define R_CRTC_TILE_X0_Y0     0x0350UL      /* R300: a tiled scanout's x, y origin (X, L R300_CRTC_TILE_X0_Y0) */
#define CRTC_OFFSET_MASK      0x07FFFFFFUL  /* CRTC_OFFSET's offset, as SurfDerive reads the scanout */
#define CRTC_OFFSET_PENDING   (1UL << 30)   /* CRTC_OFFSET: written and not yet taken (X, L ..._GUI_TRIG_OFFSET; Linux's
                                             * r100_page_flip_pending reads it) */
#define CRTC_MACRO_TILE_EN    (1UL << 15)   /* CRTC_OFFSET_CNTL (X, L R300_CRTC_MACRO_TILE_EN) */
#define CRTC_OFFSET_FLIP_CNTL (1UL << 16)   /* CRTC_OFFSET_CNTL (X, L RADEON_CRTC_OFFSET_FLIP_CNTL): ATI sets it with VSync
                                             * off (tag 1053 0) and clears it with VSync on */
#define CRTC_GUI_TRIG_OFFSET_LEFT_EN (1UL << 28)   /* CRTC_OFFSET_CNTL (L): ATI and Linux set it for a flip */
#define CRTC2_EN              (1UL << 25)   /* CRTC2_GEN_CNTL (X, L RADEON_CRTC2_EN) */
/* 2026-12-27, a second display (rv_main.c, "a second display"): how much VRAM CRTC2's picture takes, and whether it is
 * tiled. R3xx Info has read all three on an RV350 (iBook run 10); hosttest checks each against X */
#define R_CRTC2_V_TOTAL_DISP  0x0308UL
#define CRTC2_V_DISP_MASK     0x07FF0000UL  /* its rows, less one (X RADEON_CRTC2_V_DISP) */
#define CRTC2_V_DISP_SHIFT    16
#define R_CRTC2_OFFSET_CNTL   0x0328UL      /* CRTC_MACRO_TILE_EN's bit, as CRTC1's (X RADEON_CRTC2_TILE_EN) */
#define R_CRTC2_PITCH         0x032CUL
#define CRTC2_PITCH_MASK      0x000007FFUL  /* its pitch in units of 8 pixels (bits 16 up: the right eye's in stereo) */
#define CRTC2_PIX_WIDTH_MASK  0x00000F00UL  /* CRTC2_GEN_CNTL (X RADEON_CRTC2_PIX_WIDTH_MASK): 2 an 8-bit pixel, 3 and 4 */
#define CRTC2_PIX_WIDTH_SHIFT 8             /* a 16-bit one (555, 565), 5 a 24-bit one, 6 a 32-bit one (radeon_legacy_
                                             * crtc.c, radeon_set_base's format) */
#define R_CRTC_CRNT_FRAME     0x0214UL     /* CRTC1's frame counter (X, L RADEON_CRTC_CRNT_FRAME; 21 bits, Linux's
                                             * max_vblank_count): 60 a second on the 9600 (R3xx Info v3, 2026-11-24).
                                             * R3xx RAVE Test counts a VSync-on flip run's frames by it */
#define CRTC_CRNT_FRAME_MASK  0x001FFFFFUL
#define R_RBBM_STATUS         0x0E40UL
#define R_PCI_CFG_MIRROR      0x0F00UL      /* the MMIO oracle: byte-reversed (device << 16) | vendor */
#define RBBM_FIFO_MASK        0x7FUL
#define RBBM_GUI_ACTIVE       0x80000000UL
#define RBBM_GA_BUSY          0x04000000UL      /* bit 26: also SC/RS while a draw is open (AMD R5xx guide 10.2.3) */
#define RBBM_VAP_BUSY         0x00100000UL      /* bit 20 (Linux r100d.h S_000E40_VAP_BUSY): with GA_BUSY, what
                                                 * r300_asic_reset judges its reset by; AlBook run 31's unwedge too */
#define RBBM_OTHER_BUSY       0x0BFE0000UL      /* bits 17-25, 27: E2 RB2D RB3D VAP RE TAM TDM PB TIM CBA2D */
#define HDP_READ_BUFFER_INVALIDATE (1UL << 27)
#define HDP_SOFT_RESET        (1UL << 26)
#define HDP_APER_CNTL         (1UL << 23)   /* HOST_PATH_CNTL: aperture 1 reaches the VRAM above aperture 0's (Linux
                                             * r100_get_accessible_vram: twice CONFIG_APER_SIZE on an RV350); run 31 */
/* AlBook run 31: the engine's clocks. The PLL registers are reached through CLOCK_CNTL_INDEX's low byte (the address
 * 5:0, PLL_WR_EN 7; its bits 8-9 are PLL_DIV_SEL, the display's, so the index is stored a byte at a time, as radeonfb's
 * __INPLL and __OUTPLL do) and CLOCK_CNTL_DATA. X's and Linux v6.6's names; hosttest checks each */
#define R_CLOCK_CNTL_INDEX    0x0008UL      /* X, L RADEON_CLOCK_CNTL_INDEX */
#define R_CLOCK_CNTL_DATA     0x000CUL      /* X RADEON_CLOCK_CNTL_DATA */
#define PLL_ADDR_MASK         0x3FUL
#define PLL_WR_EN             0x80UL        /* X, L RADEON_PLL_WR_EN */
#define PLL_SCLK_CNTL         0x0DUL        /* X, L RADEON_SCLK_CNTL: SCLK_SRC_SEL 2:0, DYN_STOP_LAT 14:3, and 31:15 a
                                             * FORCE bit per block (set: its clock always on; clear: gated when idle) */
#define PLL_SCLK_CNTL2        0x1EUL        /* X, L R300_SCLK_CNTL2: the TCL's, CBA's and GA's gating */
#define SCLK_SRC_SEL_MASK     0x00000007UL  /* X RADEON_SCLK_SRC_SEL_MASK */
#define SCLK_DYN_STOP_LAT_MASK 0x00007FF8UL /* X RADEON_DYN_STOP_LAT_MASK */
#define SCLK_FORCE_MASK       0xFFFF8000UL  /* X RADEON_SCLK_FORCEON_MASK: every FORCE bit the register has */
#define SCLK_FORCE_ENGINE     0xFEFF8000UL  /* the sixteen radeonfb's RV350 radeon_pm_disable_dynamic_mode sets (DISP2
                                             * CP HDP DISP1 TOP E2 VAP IDCT VIP SR PX TX US TV_SCLK SU OV0: all of 31:15
                                             * but 24), as ATI's own driver sets them before the AlBook sleeps (SCLK_CNTL
                                             * 0xFEFFFFF8 in Sleep Trace's run 30 S snapshot) */
#define SCLK2_MAX_DYN_STOP_LAT 0x00001C00UL /* X R300_SCLK_TCL_ (10), _GA_ (11), _CBA_MAX_DYN_STOP_LAT (12) */
#define SCLK2_FORCE_ENGINE    0x0000E000UL  /* X, L R300_SCLK_FORCE_TCL (13), _CBA (14), _GA (15): radeonfb's RV350
                                             * radeon_pm_disable_dynamic_mode sets all three */

/* iBook run 19 (2026-12-24): the bus, the host path, the memory controller and the clocks, read at the boot's first
 * bring-up and at the first after each loss of the chip's power (rv_main.c BusLog). After run 18's wake the engine drew
 * at 28 fps where it drew 73 before, and the CPU's wide writes into VRAM came out damaged while its 4-byte ring writes
 * did not; radeonfb's radeon_reinitialize_M10 (ATY,SnowyParent and ATY,JasperParent) puts back after a laptop's sleep
 * what most of these hold. Offsets: X's and Linux v6.6's radeon_reg.h where they name the register (hosttest/regs_x.c,
 * regs_l.c check each), radeonfb's include/video/radeon.h for the rest (rd). Every one has a record of a read on an
 * RV350, Sleep Trace's wide read on the AlBook (run 31), which hosttest/audit_reads.py holds BusLog's reads to */
#define R_BUS_CNTL            0x0030UL      /* X, L RADEON_BUS_CNTL */
#define R_BUS_CNTL1           0x0034UL      /* X, L RADEON_BUS_CNTL1 */
#define R_CONFIG_CNTL         0x00E0UL      /* X, L RADEON_CONFIG_CNTL */
#define R_RBBM_CNTL           0x00ECUL      /* rd RBBM_CNTL */
#define R_FW_CNTL             0x0118UL      /* rd FW_CNTL: the AGP fast writes' control; no source names a field */
#define R_HDP_DEBUG           0x0138UL      /* rd HDP_DEBUG */
#define R_MEM_CNTL            0x0140UL      /* X, L RADEON_MEM_CNTL */
#define R_MC_TIMING_CNTL      0x0144UL      /* rd MC_TIMING_CNTL */
#define R_MC_INIT_GFX_LAT_TIMER 0x0154UL    /* rd MC_INIT_GFX_LAT_TIMER */
#define R_MEM_SDRAM_MODE_REG  0x0158UL      /* X, L RADEON_MEM_SDRAM_MODE_REG */
#define R_AGP_CNTL            0x0174UL      /* X, L RADEON_AGP_CNTL */
#define R_MEM_REFRESH_CNTL    0x0178UL      /* rd MEM_REFRESH_CNTL */
#define R_MC_READ_CNTL_AB     0x017CUL      /* X, L R300_MC_READ_CNTL_AB */
#define R_MC_INIT_MISC_LAT_TIMER 0x0180UL   /* X, L R300_MC_INIT_MISC_LAT_TIMER */
#define R_MC_IOPAD_CNTL       0x0184UL      /* rd MC_IOPAD_CNTL */
#define R_MC_DEBUG            0x0188UL      /* rd MC_DEBUG */
#define R_MC_CHIP_IO_OE_CNTL_AB 0x018CUL    /* rd MC_CHIP_IO_OE_CNTL_AB */
#define R_MPP_TB_CONFIG       0x01C0UL      /* X, L RADEON_MPP_TB_CONFIG */
#define R_GRPH_BUFFER_CNTL    0x02F0UL      /* X, L RADEON_GRPH_BUFFER_CNTL */
#define R_GRPH2_BUFFER_CNTL   0x03F0UL      /* X, L RADEON_GRPH2_BUFFER_CNTL */
#define R_FCP_CNTL            0x0910UL      /* X, L RADEON_FCP_CNTL */
#define R_PAMAC0_DLY_CNTL     0x0A94UL      /* rd PAMAC0_DLY_CNTL */
#define R_PAMAC1_DLY_CNTL     0x0A98UL      /* rd PAMAC1_DLY_CNTL */
#define R_PAMAC2_DLY_CNTL     0x0A9CUL      /* rd PAMAC2_DLY_CNTL */
#define R_PAD_CTLR_MISC       0x0AA0UL      /* rd PAD_CTLR_MISC */
#define R_DISP_MISC_CNTL      0x0D00UL      /* X, L RADEON_DISP_MISC_CNTL */
#define R_DISP_PWR_MAN        0x0D08UL      /* L RADEON_DISP_PWR_MAN */
#define R_DISP_HW_DEBUG       0x0D14UL      /* X, L RADEON_DISP_HW_DEBUG */
#define PLL_CLK_PIN_CNTL      0x01UL        /* X, L RADEON_CLK_PIN_CNTL */
#define PLL_M_SPLL_REF_FB_DIV 0x0AUL        /* X, L RADEON_M_SPLL_REF_FB_DIV */
#define PLL_AGP_PLL_CNTL      0x0BUL        /* X, L RADEON_AGP_PLL_CNTL */
#define PLL_SPLL_CNTL         0x0CUL        /* X, L RADEON_SPLL_CNTL */
#define PLL_MPLL_CNTL         0x0EUL        /* X, L RADEON_MPLL_CNTL */
#define PLL_MDLL_CKO          0x0FUL        /* rd MDLL_CKO */
#define PLL_MDLL_RDCKA        0x10UL        /* rd MDLL_RDCKA */
#define PLL_MDLL_RDCKB        0x11UL        /* rd MDLL_RDCKB */
#define PLL_MCLK_CNTL         0x12UL        /* X, L RADEON_MCLK_CNTL */
#define PLL_CLK_PWRMGT_CNTL   0x14UL        /* X, L RADEON_CLK_PWRMGT_CNTL */
#define PLL_PLL_PWRMGT_CNTL   0x15UL        /* X, L RADEON_PLL_PWRMGT_CNTL */
#define PLL_MCLK_MISC         0x1FUL        /* X, L RADEON_MCLK_MISC */
#define PLL_SPLL_AUX_CNTL     0x24UL        /* rd SPLL_AUX_CNTL */
#define PLL_MPLL_AUX_CNTL     0x25UL        /* rd MPLL_AUX_CNTL */
#define PLL_SCLK_MORE_CNTL    0x35UL        /* X, L RADEON_SCLK_MORE_CNTL */
/* fields BusLog names (rv_ring.c's decoders; hosttest checks each against X's or Linux's name). radeonfb's own
 * REG__FIELD definitions are not used: they describe the R100's registers (its MC_STATUS__MC_IDLE is bit 2, the R300's
 * bit 4: X, L R300_MC_IDLE), so a register without a field here is logged as a number, and a change as the bits that
 * changed */
#define SPLL_REF_DIV_MASK     0x000000FFUL  /* X, L RADEON_M_SPLL_REF_DIV_MASK (shift 0) */
#define MPLL_FB_DIV_SHIFT     8             /* X, L RADEON_MPLL_FB_DIV_SHIFT (mask 0xFF) */
#define SPLL_FB_DIV_SHIFT     16            /* X, L RADEON_SPLL_FB_DIV_SHIFT (mask 0xFF) */
#define MCLKA_SRC_SEL_MASK    0x00000007UL  /* L RADEON_MCLKA_SRC_SEL_MASK: DRM's post divider for the memory clock */

/* ---- the command processor (R3 step 2, fast path F5): CP Test v2's list (a probe of mine: r3xx_cp2.c), which ran on
 * the MDD's 9600. hosttest/regs_l.c checks each against Linux v6.6's radeon_reg.h and r100d.h, regs_x.c the ones X's
 * radeon_reg.h also has -------------------------------------------------------------------------------------------- */
#define R_CP_RB_BASE          0x0700UL
#define R_CP_RB_CNTL          0x0704UL
#define R_CP_RB_RPTR_ADDR     0x070CUL
#define R_CP_RB_RPTR          0x0710UL
#define R_CP_RB_WPTR          0x0714UL
#define R_CP_RB_WPTR_DELAY    0x0718UL
#define R_CP_RB_RPTR_WR       0x071CUL
#define R_CP_CSQ_CNTL         0x0740UL
#define R_CP_CSQ_MODE         0x0744UL
#define R_SCRATCH_UMSK        0x0770UL
#define R_CP_STAT             0x07C0UL
#define R_CP_ME_CNTL          0x07D0UL      /* AMD R5xx guide only (CP:CP_ME_CNTL, MMReg 0x7d0) */
#define R_CP_ME_RAM_ADDR      0x07D4UL
#define R_CP_ME_RAM_RADDR     0x07D8UL
#define R_CP_ME_RAM_DATAH     0x07DCUL
#define R_CP_ME_RAM_DATAL     0x07E0UL
#define R_CP_CSQ_STAT         0x07F8UL
#define R_SCRATCH_REG0        0x15E0UL      /* queued (AMD: 0x1400-0x1EFF before R5xx); the CP test read it only idle,
                                             * but ATI's ATIResManager and Linux's radeon on AGP (no write-back) read
                                             * it busy: gpu_wait_and_depth_prior_art.md section 3 (2026-12-14) */
#define RBBM_CP_CMDSTRM       (1UL << 16)   /* S_000E40_CP_CMDSTRM_BUSY: what r100_cp_wait_for_idle polls */
#define RB_BUFSZ_SHIFT        0
#define RB_BLKSZ_SHIFT        8
#define MAX_FETCH_SHIFT       18
#define RB_NO_UPDATE          (1UL << 27)   /* no read-pointer writeback: the CP never writes to memory */
#define RB_RPTR_WR_ENA        (1UL << 31)
#define RB_PTR_MASK           0x7FFFFFUL    /* RB_RPTR and RB_WPTR: the dword index (CP Test v2) */
#define CSQ_PRIDIS_INDDIS     (0UL << 28)   /* CP_CSQ_CNTL: both queues off (the stop) */
#define CSQ_PRIBM_INDDIS      (2UL << 28)   /* the primary queue bus-mastered from the ring, indirect off (the run) */
#define CSQ_MODE_LINUX        0x00004D4DUL  /* r100_cp_init's last CP_CSQ_MODE: a 616-dword primary queue */
#define CP_STAT_WORK          0x7000FE0BUL  /* CP_STAT's work bits. Not RSIU (2) or CP_BUSY (31): CP Test v2 read them set
                                             * at rest, as found and after its own ring had drained and stopped */
/* the packet types (X's RADEON_CP_PACKETn; named CP_PKTn here: Linux and Mesa each define CP_PACKETn otherwise) */
#define CP_PKT0               0x00000000UL  /* COUNT 29:16 = n - 1, ONE_REG_WR 15, BASE_INDEX 12:0 = reg >> 2 (AMD 6.1) */
#define CP_PKT2               0x80000000UL  /* a one-dword no-op: only bits 31:30 matter (AMD 6.1.3) */
#define CP_PKT3               0xC0000000UL  /* COUNT 29:16 = body dwords - 1, IT_OPCODE 15:8 */
#define CP_3D_DRAW_IMMD_2     0x35UL        /* IT_OPCODE: VAP_VF_CNTL, then the vertices (X R200_CP_PACKET3_3D_DRAW_IMMD_2) */
#define CP_3D_CLEAR_ZMASK     0x32UL        /* P1c: IT_OPCODE: the Z mask's first dword, how many, the value (M
                                             * R300_PACKET3_3D_CLEAR_ZMASK; Gallium's r300_emit_zmask_clear) */
#define CP_IMMD_MAX_VTX_DW    16381UL       /* AMD R5xx guide 6.2: 3D_DRAW_IMMD_2 carries at most this many vertex dwords */
#define CP_3D_LOAD_VBPNTR     0x2FUL        /* P2d: IT_OPCODE: the arrays' count, then per two arrays their sizes and
                                             * strides in dwords (byte by byte: size 0, stride 0, size 1, stride 1), the
                                             * first's address, the second's (M R300_PACKET3_3D_LOAD_VBPNTR 0x2F00) */
#define CP_3D_DRAW_INDX_2     0x36UL        /* P2d: IT_OPCODE: VAP_VF_CNTL, then 16-bit indices two to a dword, the first
                                             * in the low half (M R300_PACKET3_3D_DRAW_INDX_2 0x3600; Gallium's
                                             * r300_draw_elements_immediate) */

/* ---- the 2D engine (the swap): QD Accel 1.0b2's writes, each X's RADEON_ name and value ------------------------ */
#define R2D_DST_OFFSET                0x1404UL
#define R2D_DST_PITCH                 0x1408UL
#define R2D_SRC_PITCH_OFFSET          0x1428UL
#define R2D_DST_PITCH_OFFSET          0x142CUL
#define R2D_SRC_Y_X                   0x1434UL
#define R2D_DST_Y_X                   0x1438UL
#define R2D_DST_HEIGHT_WIDTH          0x143CUL
#define R2D_DP_GUI_MASTER_CNTL        0x146CUL
#define R2D_SRC_OFFSET                0x15ACUL
#define R2D_SRC_PITCH                 0x15B0UL
#define R2D_AUX_SC_CNTL               0x1660UL
#define R2D_DP_CNTL                   0x16C0UL
#define R2D_DP_DATATYPE               0x16C4UL
#define R2D_DP_WRITE_MSK              0x16CCUL
#define R2D_DEFAULT_SC_BOTTOM_RIGHT   0x16E8UL
#define R2D_SC_TOP_LEFT               0x16ECUL
#define R2D_SC_BOTTOM_RIGHT           0x16F0UL
#define R2D_DSTCACHE_CTLSTAT          0x1714UL
#define R2D_RB2D_DSTCACHE_CTLSTAT     0x342CUL      /* run 32's review: its R100-era address (X's R300_ name: "use
                                                     * DSTCACHE_CTLSTAT instead"), read and decoded by the re-init */
/* AlBook run 32: the pipe and sync settings of Linux's old drivers. radeon_init_pipes (v2.6.30 radeon_cp.c, after every
 * engine reset on an R300 or later) sets DST_PIPE_CONFIG's AUTO_CONFIG, read-modify-write; radeon_cp_init_ring_buffer
 * writes ISYNC_CNTL ANY2D_IDLE3D | ANY3D_IDLE2D | WAIT_IDLEGUI | CPSCRATCH_IDLEGUI (0x33). The engine sets the first
 * and logs the second, which reads 0 at launch and after the wake alike (Sleep Trace, runs 28 to 31) */
#define R2D_DST_PIPE_CONFIG           0x170CUL      /* X, L R300_DST_PIPE_CONFIG */
#define R2D_PIPE_AUTO_CONFIG          (1UL << 31)   /* X, L R300_PIPE_AUTO_CONFIG */
#define R2D_ISYNC_CNTL                0x1724UL      /* L v2.6.30 radeon_drv.h RADEON_ISYNC_CNTL (X, L v6.6: CACHE_CNTL) */
#define R2D_ISYNC_ANY2D_IDLE3D        (1UL << 0)    /* the five below: L v2.6.30 radeon_drv.h RADEON_ISYNC_*, as read */
#define R2D_ISYNC_ANY3D_IDLE2D        (1UL << 1)    /* 2026-12-15 (no local copy: hosttest cannot check them) */
#define R2D_ISYNC_TRIG2D_IDLE3D       (1UL << 2)
#define R2D_ISYNC_TRIG3D_IDLE2D       (1UL << 3)
#define R2D_ISYNC_WAIT_IDLEGUI        (1UL << 4)
#define R2D_ISYNC_CPSCRATCH_IDLEGUI   (1UL << 5)
#define R2D_ISYNC_LINUX               0x00000033UL  /* radeon_cp_init_ring_buffer's value */
#define R2D_RB2D_DSTCACHE_MODE        0x3428UL
#define R2D_GMC_SRC_PITCH_OFFSET_CNTL (1UL << 0)
#define R2D_GMC_DST_PITCH_OFFSET_CNTL (1UL << 1)
#define R2D_GMC_BRUSH_NONE            (15UL << 4)
#define R2D_GMC_DST_DATATYPE_SHIFT    8
#define R2D_GMC_SRC_DATATYPE_COLOR    (3UL << 12)
#define R2D_ROP3_S                    0x00CC0000UL
#define R2D_DP_SRC_SOURCE_MEMORY      (2UL << 24)
#define R2D_GMC_CLR_CMP_CNTL_DIS      (1UL << 28)
#define R2D_GMC_WR_MSK_DIS            (1UL << 30)
#define R2D_DST_X_LEFT_TO_RIGHT       1UL
#define R2D_DST_Y_TOP_TO_BOTTOM       2UL
#define R2D_DST_TILE_MACRO            (1UL << 30)   /* in DST_PITCH_OFFSET (Engine Test v3: sets DP_CNTL's tile bits) */
#define R2D_SRC_TILE_MACRO            (1UL << 30)   /* P1c: the same bit in SRC_PITCH_OFFSET: X gives a tiled pixmap
                                                     * this bit in either (RADEONGetPixmapOffsetPitch) */
#define R2D_DC_FLUSH_ALL              0xFUL
#define R2D_DC_BUSY                   0x80000000UL
#define R2D_WAIT_2D_IDLECLEAN         (1UL << 16)
#define R2D_WAIT_DMA_GUI_IDLE         (1UL << 9)
#define R2D_DSTCACHE_MODE_BITS        0x00020100UL  /* AUTOFLUSH (8) | DC_DISABLE_IGNORE_PE (17): DRM's R300 init */
#define R2D_DP_HOST_BIG_ENDIAN_EN     (1UL << 29)

/* ---- the 3D engine (3D Test v2's list) ------------------------------------------------------------------------ */
#define R3D_WAIT_UNTIL                0x1720UL
#define R3D_WAIT_2D_IDLECLEAN         (1UL << 16)
#define R3D_WAIT_3D_IDLECLEAN         (1UL << 17)
#define R3D_VAP_PORT_DATA0            0x2000UL
#define R3D_VAP_CNTL                  0x2080UL
#define R3D_VAP_VF_CNTL               0x2084UL
#define R3D_VAP_OUT_VTX_FMT_0         0x2090UL
#define R3D_VAP_OUT_VTX_FMT_1         0x2094UL
#define R3D_VAP_VTE_CNTL              0x20B0UL
#define R3D_VAP_VTX_SIZE              0x20B4UL
#define R3D_VAP_VF_MAX_VTX_INDX       0x2134UL
#define R3D_VAP_VF_MIN_VTX_INDX       0x2138UL
#define R3D_VAP_CNTL_STATUS           0x2140UL
#define R3D_VAP_PROG_STREAM_CNTL_0    0x2150UL
#define R3D_VAP_PROG_STREAM_CNTL_1    0x2154UL
#define R3D_VAP_PROG_STREAM_CNTL_2    0x2158UL      /* P1d: M R300_VAP_PROG_STREAM_CNTL_2 (streams 4-5: H's fog) */
#define R3D_VAP_VTX_STATE_CNTL        0x2180UL
#define R3D_VAP_VSM_VTX_ASSM          0x2184UL
#define R3D_VAP_PSC_SGN_NORM_CNTL     0x21DCUL
#define R3D_VAP_PROG_STREAM_CNTL_EXT_0 0x21E0UL
#define R3D_VAP_PROG_STREAM_CNTL_EXT_1 0x21E4UL
#define R3D_VAP_PROG_STREAM_CNTL_EXT_2 0x21E8UL     /* P1d: M R300_VAP_PROG_STREAM_CNTL_EXT_2 */
#define R3D_VAP_PVS_VECTOR_INDX_REG   0x2200UL
#define R3D_VAP_PVS_VECTOR_DATA_REG   0x2204UL
#define R3D_VAP_CLIP_CNTL             0x221CUL
#define R3D_VAP_GB_VERT_CLIP_ADJ      0x2220UL
#define R3D_VAP_GB_VERT_DISC_ADJ      0x2224UL
#define R3D_VAP_GB_HORZ_CLIP_ADJ      0x2228UL
#define R3D_VAP_GB_HORZ_DISC_ADJ      0x222CUL
#define R3D_VAP_PVS_STATE_FLUSH_REG   0x2284UL
/* AlBook run 32: the three registers of Mesa's invariant state that the engine's 3D init (X's set) does not write.
 * M VAP_PVS_VTX_TIMEOUT_REG: "the number of core clocks to wait for a vertex to be received by the VAP input
 * controller (while the primitive path is backed up) before forcing any accumulated vertices to be submitted to the
 * vertex processing path", R300_2288_RV350 0x0000FFFF (R300_2288_R300 0x00750000); Gallium's r300_init_states writes
 * 0xFFFF on every chip (its VAP invariant state; run 32's review). The discard thresholds: Gallium r300's invariant
 * state writes them 0x01010101 and 0xFEFEFEFE when is_rv350 (its family RV350 or later; the values are its code's,
 * not the header's) */
#define R3D_VAP_PVS_VTX_TIMEOUT       0x2288UL
#define R3D_VTX_TIMEOUT_RV350         0x0000FFFFUL
#define R3D_RB3D_DISCARD_LTE          0x4EA0UL      /* M R500_RB3D_DISCARD_SRC_PIXEL_LTE_THRESHOLD */
#define R3D_RB3D_DISCARD_GTE          0x4EA4UL      /* M R500_RB3D_DISCARD_SRC_PIXEL_GTE_THRESHOLD */
#define R3D_DISCARD_LTE_RV350         0x01010101UL
#define R3D_DISCARD_GTE_RV350         0xFEFEFEFEUL
#define R3D_VAP_PVS_CODE_CNTL_0       0x22D0UL
#define R3D_VAP_PVS_CONST_CNTL        0x22D4UL
/* T2 (TCL.md section 12): the viewport transform's six floats, X, Y, Z scale and offset, where Gallium r300 writes them
 * with hardware TCL (r300_emit_viewport_state: OUT_CS_REG_SEQ(R300_SE_VPORT_XSCALE, 6), in the order below, then
 * VAP_VTE_CNTL). r300_reg.h also names VAP_VPORT_XSCALE..ZOFFSET at 0x2098-0x20AC, which nothing in Gallium writes
 * (TCL.md section 3 named those until T2) */
#define R3D_SE_VPORT_XSCALE           0x1D98UL
#define R3D_SE_VPORT_XOFFSET          0x1D9CUL
#define R3D_SE_VPORT_YSCALE           0x1DA0UL
#define R3D_SE_VPORT_YOFFSET          0x1DA4UL
#define R3D_SE_VPORT_ZSCALE           0x1DA8UL
#define R3D_SE_VPORT_ZOFFSET          0x1DACUL
#define R3D_VAP_PVS_CODE_CNTL_1       0x22D8UL
#define R3D_VAP_PVS_FLOW_CNTL_OPC     0x22DCUL
#define R3D_GB_ENABLE                 0x4008UL
#define R3D_GB_MSPOS0                 0x4010UL
#define R3D_GB_MSPOS1                 0x4014UL
#define R3D_GB_TILE_CONFIG            0x4018UL
#define R3D_GB_SELECT                 0x401CUL
#define R3D_GB_AA_CONFIG              0x4020UL
#define R3D_GB_Z_PEQ_CONFIG           0x4028UL
#define R3D_TX_INVALTAGS              0x4100UL
#define R3D_TX_ENABLE                 0x4104UL
#define R3D_GA_ENHANCE                0x4274UL
#define R3D_GA_COLOR_CONTROL          0x4278UL
#define R3D_GA_POLY_MODE              0x4288UL
#define R3D_GA_ROUND_MODE             0x428CUL
#define R3D_GA_OFFSET                 0x4290UL
#define R3D_SU_TEX_WRAP               0x42A0UL
/* P2c.4: polygon offset, Gallium's names (r300_state.c writes the four from FRONT_SCALE as one sequence; the
 * kernel's r300_reg.h has them as RE_ZBIAS_T/W_FACTOR/CONSTANT, "3 when GL_POLYGON_OFFSET_FILL is on") */
#define R3D_SU_POLY_OFFSET_FRONT_SCALE  0x42A4UL
#define R3D_SU_POLY_OFFSET_FRONT_OFFSET 0x42A8UL
#define R3D_SU_POLY_OFFSET_BACK_SCALE   0x42ACUL
#define R3D_SU_POLY_OFFSET_BACK_OFFSET  0x42B0UL
#define R3D_SU_POLY_OFFSET_ENABLE     0x42B4UL
#define R3D_POLY_OFFSET_FRONT         0x1UL         /* P2c.4: Gallium's R300_FRONT_ENABLE */
#define R3D_POLY_OFFSET_BACK          0x2UL         /* P2c.4: R300_BACK_ENABLE */
#define R3D_SU_CULL_MODE              0x42B8UL
#define R3D_SU_DEPTH_SCALE            0x42C0UL
#define R3D_SU_DEPTH_OFFSET           0x42C4UL
#define R3D_RS_COUNT                  0x4300UL
#define R3D_RS_INST_COUNT             0x4304UL
#define R3D_RS_IP_0                   0x4310UL
#define R3D_RS_IP_1                   0x4314UL
#define R3D_RS_IP_2                   0x4318UL      /* P2c.4: M R300_RS_IP_2 (LF's fog set) */
#define R3D_RS_INST_0                 0x4330UL
#define R3D_RS_INST_1                 0x4334UL
#define R3D_RS_INST_2                 0x4338UL      /* P2c.4: M R300_RS_INST_2 */
#define R3D_SC_HYPERZ                 0x43A4UL
#define R3D_SC_EDGERULE               0x43A8UL
#define R3D_SC_CLIP_0_A               0x43B0UL
#define R3D_SC_CLIP_0_B               0x43B4UL
#define R3D_SC_CLIP_RULE              0x43D0UL
#define R3D_SC_SCISSOR0               0x43E0UL
#define R3D_SC_SCISSOR1               0x43E4UL
#define R3D_SC_SCREENDOOR             0x43E8UL
#define R3D_TX_FILTER0_0              0x4400UL
#define R3D_TX_FILTER1_0              0x4440UL
#define R3D_TX_FORMAT0_0              0x4480UL
#define R3D_TX_FORMAT1_0              0x44C0UL
#define R3D_TX_FORMAT2_0              0x4500UL
#define R3D_TX_OFFSET_0               0x4540UL
#define R3D_TX_BORDER_COLOR_0         0x45C0UL
/* P1b: texture unit 1 (UT's lightmap): each unit's registers are 4 bytes after the last's (M R300_TX_*_1) */
#define R3D_TX_FILTER0_1              0x4404UL
#define R3D_TX_FILTER1_1              0x4444UL
#define R3D_TX_FORMAT0_1              0x4484UL
#define R3D_TX_FORMAT1_1              0x44C4UL
#define R3D_TX_FORMAT2_1              0x4504UL
#define R3D_TX_OFFSET_1               0x4544UL
#define R3D_TX_BORDER_COLOR_1         0x45C4UL
#define R3D_US_CONFIG                 0x4600UL
#define R3D_US_PIXSIZE                0x4604UL
#define R3D_US_CODE_OFFSET            0x4608UL
#define R3D_US_CODE_ADDR_0            0x4610UL
#define R3D_US_CODE_ADDR_1            0x4614UL
#define R3D_US_CODE_ADDR_2            0x4618UL
#define R3D_US_CODE_ADDR_3            0x461CUL
#define R3D_US_TEX_INST_0             0x4620UL
#define R3D_US_OUT_FMT_0              0x46A4UL
#define R3D_US_OUT_FMT_1              0x46A8UL
#define R3D_US_OUT_FMT_2              0x46ACUL
#define R3D_US_OUT_FMT_3              0x46B0UL
#define R3D_US_W_FMT                  0x46B4UL
#define R3D_US_ALU_RGB_ADDR_0         0x46C0UL
#define R3D_US_ALU_ALPHA_ADDR_0       0x47C0UL
#define R3D_US_ALU_RGB_INST_0         0x48C0UL
#define R3D_US_ALU_ALPHA_INST_0       0x49C0UL
#define R3D_FG_FOG_BLEND              0x4BC0UL
#define R3D_FG_ALPHA_FUNC             0x4BD4UL
#define R3D_FG_DEPTH_SRC              0x4BD8UL
#define R3D_PFS_PARAM_0_X             0x4C00UL      /* fragment-program constant 0 (7.16 floating point: M's comment) */
#define R3D_PFS_PARAM_0_Y             0x4C04UL      /* P1d: M R300_PFS_PARAM_0_Y (the fog colour, constant 0) */
#define R3D_PFS_PARAM_0_Z             0x4C08UL      /* P1d: M */
#define R3D_PFS_PARAM_0_W             0x4C0CUL      /* P1d: M */
#define R3D_RB3D_CCTL                 0x4E00UL
#define R3D_RB3D_BLENDCNTL            0x4E04UL
#define R3D_RB3D_ABLENDCNTL           0x4E08UL
#define R3D_RB3D_COLOR_CHANNEL_MASK   0x4E0CUL
#define R3D_RB3D_ROPCNTL              0x4E18UL
#define R3D_RB3D_COLOROFFSET0         0x4E28UL
#define R3D_RB3D_COLORPITCH0          0x4E38UL
#define R3D_RB3D_DSTCACHE_CTLSTAT     0x4E4CUL
#define R3D_RB3D_DITHER_CTL           0x4E50UL
#define R3D_RB3D_AARESOLVE_CTL        0x4E88UL
#define R3D_ZB_CNTL                   0x4F00UL
#define R3D_ZB_ZSTENCILCNTL           0x4F04UL
#define R3D_ZB_STENCILREFMASK         0x4F08UL
#define R3D_ZB_FORMAT                 0x4F10UL
#define R3D_ZB_ZTOP                   0x4F14UL
#define R3D_ZB_ZCACHE_CTLSTAT         0x4F18UL
#define R3D_ZB_BW_CNTL                0x4F1CUL
#define R3D_ZB_DEPTHOFFSET            0x4F20UL
#define R3D_ZB_DEPTHPITCH             0x4F24UL
#define R3D_ZB_DEPTHCLEARVALUE        0x4F28UL
#define R3D_ZB_HIZ_WRINDEX            0x4F48UL      /* run 32's review: HiZ RAM indices, bits 16:2 (AMD's R3xx 3D */
#define R3D_ZB_HIZ_RDINDEX            0x4F50UL      /* reference), read and decoded by the re-init */
#define R3D_ZB_HIZ_INDEX(v)           (((v) >> 2) & 0x7FFFUL)
#define R3D_ZB_ZMASK_OFFSET           0x4F30UL      /* P1c: M R300_ZB_ZMASK_OFFSET (the Z mask RAM's first dword) */
#define R3D_ZB_ZMASK_PITCH            0x4F34UL      /* P1c: M R300_ZB_ZMASK_PITCH (in pixels) */
#define R3D_ZB_DEPTHXY_OFFSET         0x4F60UL

/* fields (3D Test v2's) */
#define R3D_DC_FLUSH_3D               0x2UL
#define R3D_DC_FREE_3D                0x8UL
#define R3D_RB3D_DC_FLUSH_ALL         (R3D_DC_FLUSH_3D | R3D_DC_FREE_3D)
#define R3D_ZC_FLUSH                  0x1UL
#define R3D_ZC_FREE                   0x2UL
#define R3D_ENABLE_TILING             0x1UL
#define R3D_TILE_SIZE_16              0x10UL
#define R3D_PIPE_COUNT_RV350          0x0UL
#define R3D_MS_X0_SHIFT               0
#define R3D_MS_Y0_SHIFT               4
#define R3D_MS_X1_SHIFT               8
#define R3D_MS_Y1_SHIFT               12
#define R3D_MS_X2_SHIFT               16
#define R3D_MS_Y2_SHIFT               20
#define R3D_MSBD0_Y_SHIFT             24
#define R3D_MSBD0_X_SHIFT             28
#define R3D_MS_X3_SHIFT               0
#define R3D_MS_Y3_SHIFT               4
#define R3D_MS_X4_SHIFT               8
#define R3D_MS_Y4_SHIFT               12
#define R3D_MS_X5_SHIFT               16
#define R3D_MS_Y5_SHIFT               20
#define R3D_MSBD1_SHIFT               24
#define R3D_GA_DEADLOCK_CNTL          0x1UL
#define R3D_GA_FASTSYNC_CNTL          0x2UL
#define R3D_FRONT_PTYPE_TRIANGE       0x20UL
#define R3D_BACK_PTYPE_TRIANGE        0x100UL
#define R3D_GEOMETRY_ROUND_NEAREST    0x1UL
#define R3D_COLOR_ROUND_NEAREST       0x4UL
#define R3D_RGB0_SHADING_GOURAUD      0x2UL
#define R3D_ALPHA0_SHADING_GOURAUD    0x8UL
#define R3D_RGB1_SHADING_GOURAUD      0x20UL
#define R3D_ALPHA1_SHADING_GOURAUD    0x80UL
#define R3D_RGB2_SHADING_GOURAUD      0x200UL
#define R3D_ALPHA2_SHADING_GOURAUD    0x800UL
#define R3D_RGB3_SHADING_GOURAUD      0x2000UL
#define R3D_ALPHA3_SHADING_GOURAUD    0x8000UL
#define R3D_FACE_NEG                  0x4UL
#define R3D_GA_GOURAUD_ALL            0xAAAAUL      /* P2d: every colour's RGB and alpha Gouraud (the init's GA_COLOR_CONTROL) */
#define R3D_GA_FLAT_ALL               0x5555UL      /* P2d: every colour's RGB and alpha FLAT (M R300_GA_COLOR_CONTROL_*_FLAT) */
#define R3D_PROVOKING_VERTEX_LAST     (3UL << 16)   /* P2d: M R300_GA_COLOR_CONTROL_PROVOKING_VERTEX_LAST */
#define R3D_CULL_FRONT                0x1UL         /* P2d: M R300_CULL_FRONT (SU_CULL_MODE) */
#define R3D_CULL_BACK                 0x2UL         /* P2d: M R300_CULL_BACK; R3D_FACE_NEG is M R300_FRONT_FACE_CW */
#define R3D_DITHER_MODE_LUT           0x2UL         /* P2d: M R300_RB3D_DITHER_CTL_DITHER_MODE_LUT (alpha: TRUNCATE, 0) */
#define R3D_PVS_NUM_SLOTS_SHIFT       0
#define R3D_PVS_NUM_CNTLRS_SHIFT      4
#define R3D_PVS_NUM_FPUS_SHIFT        8
#define R3D_VF_MAX_VTX_NUM_SHIFT      18
#define R3D_VTX_XY_FMT                0x100UL
#define R3D_VTX_Z_FMT                 0x200UL
/* T2: VTE_CNTL with hardware TCL, Gallium's r300_set_viewport_states: W0 is W (the VTE divides and keeps 1/W for the
 * interpolators), and each scale and offset enabled (M R300_VPORT_*_ENA, R300_VTX_W0_FMT) */
#define R3D_VTX_W0_FMT                0x400UL
#define R3D_VPORT_ALL_ENA             0x3FUL        /* X scale 0x1, X offset 0x2, Y 0x4/0x8, Z 0x10/0x20 */
#define R3D_SWIZZLE_SELECT_X          0UL
#define R3D_SWIZZLE_SELECT_Y          1UL
#define R3D_SWIZZLE_SELECT_Z          2UL
#define R3D_SWIZZLE_SELECT_W          3UL
#define R3D_SWIZZLE_SELECT_FP_ZERO    4UL           /* R1: M R300_SWIZZLE_SELECT_FP_ZERO */
#define R3D_SWIZZLE_SELECT_FP_ONE     5UL           /* R1: M R300_SWIZZLE_SELECT_FP_ONE */
#define R3D_SWIZZLE_SELECT_X_0_SHIFT  0
#define R3D_SWIZZLE_SELECT_Y_0_SHIFT  3
#define R3D_SWIZZLE_SELECT_Z_0_SHIFT  6
#define R3D_SWIZZLE_SELECT_W_0_SHIFT  9
#define R3D_WRITE_ENA_0_SHIFT         12
#define R3D_SWIZZLE_SELECT_X_1_SHIFT  16
#define R3D_WRITE_ENA_1_SHIFT         28
#define R3D_WRITE_ENA_X               1UL
#define R3D_WRITE_ENA_Y               2UL
#define R3D_WRITE_ENA_Z               4UL
#define R3D_WRITE_ENA_W               8UL
#define R3D_CLIP_DISABLE              0x10000UL
#define R3D_PS_UCP_MODE_CLIP_AS_TRIFAN (3UL << 14)  /* T2: VAP_CLIP_CNTL with hardware TCL, no user planes (Gallium's
                                                     * r300_create_rs_state: (planes & 63) | this) */
#define R3D_VE_DOT_PRODUCT            1UL
#define R3D_VE_MULTIPLY               2UL
#define R3D_VE_ADD                    3UL
#define R3D_VE_MAXIMUM                7UL           /* T2: M VE_MAXIMUM */
#define R3D_VE_MINIMUM                8UL           /* T2: M VE_MINIMUM */
#define R3D_PVS_DST_MATH_INST         (1UL << 6)    /* P2d: a math-engine instruction (M PVS_DST_MATH_INST_SHIFT 6) */
#define R3D_ME_RECIP_DX               6UL           /* P2d: 1 / x of its source's first select (M ME_RECIP_DX; Mesa's RCP) */
#define R3D_ME_EXP_BASE2_FULL_DX      11UL          /* T2: 2^x of its source's first select (M; Mesa's EX2 on R300) */
#define R3D_PVS_SRC_NEG_XYZW          (0xFUL << 25) /* T2: all four of a source's components negated (X's R300_PVS_SRC_NEG_X..W) */
#define R3D_PVS_VECTOR_CONST_INDEX(x) ((UInt32)(x) + 512UL)    /* T2: X's R300_PVS_VECTOR_CONST_INDEX (R300_PVS_CONST_START) */
#define R3D_PVS_DST_REG_TEMPORARY     0UL
#define R3D_PVS_DST_REG_OUT           2UL
#define R3D_PVS_SRC_REG_TEMPORARY     0UL
#define R3D_PVS_SRC_REG_INPUT         1UL
#define R3D_PVS_SRC_REG_CONSTANT      2UL
#define R3D_PVS_SRC_SELECT_X          0UL
#define R3D_PVS_SRC_SELECT_Y          1UL
#define R3D_PVS_SRC_SELECT_Z          2UL
#define R3D_PVS_SRC_SELECT_W          3UL
#define R3D_PVS_SRC_SELECT_FORCE_0    4UL
#define R3D_PVS_SRC_SELECT_FORCE_1    5UL
#define R3D_PVS_DST_OPCODE(x)         ((UInt32)(x) << 0)
#define R3D_PVS_DST_REG_TYPE(x)       ((UInt32)(x) << 8)
#define R3D_PVS_DST_OFFSET(x)         ((UInt32)(x) << 13)
#define R3D_PVS_DST_WE_X              (1UL << 20)
#define R3D_PVS_DST_WE_Y              (1UL << 21)
#define R3D_PVS_DST_WE_Z              (1UL << 22)
#define R3D_PVS_DST_WE_W              (1UL << 23)
#define R3D_PVS_SRC_REG_TYPE(x)       ((UInt32)(x) << 0)
#define R3D_PVS_SRC_OFFSET(x)         ((UInt32)(x) << 5)
#define R3D_PVS_SRC_SWIZZLE_X(x)      ((UInt32)(x) << 13)
#define R3D_PVS_SRC_SWIZZLE_Y(x)      ((UInt32)(x) << 16)
#define R3D_PVS_SRC_SWIZZLE_Z(x)      ((UInt32)(x) << 19)
#define R3D_PVS_SRC_SWIZZLE_W(x)      ((UInt32)(x) << 22)
#define R3D_PVS_VECTOR_INST_INDEX(x)  ((UInt32)(x) + 0)
#define R3D_PVS_FIRST_INST_SHIFT      0
#define R3D_PVS_XYZW_VALID_INST_SHIFT 10
#define R3D_PVS_LAST_INST_SHIFT       20
#define R3D_PVS_LAST_VTX_SRC_INST_SHIFT 0
#define R3D_PVS_CONST_BASE_OFFSET(x)  ((UInt32)(x) << 0)
#define R3D_PVS_MAX_CONST_ADDR(x)     ((UInt32)(x) << 16)
#define R3D_DATA_TYPE_FLOAT_1         0UL           /* P1d: M R300_DATA_TYPE_FLOAT_1 (the fog factor) */
#define R3D_DATA_TYPE_FLOAT_2         1UL           /* T2: M R300_DATA_TYPE_FLOAT_2 (a TCL buffer's s, t) */
#define R3D_DATA_TYPE_FLOAT_3         2UL           /* R1: M R300_DATA_TYPE_FLOAT_3 */
#define R3D_DATA_TYPE_FLOAT_4         3UL
#define R3D_DATA_TYPE_BYTE            4UL           /* R1: M R300_DATA_TYPE_BYTE */
#define R3D_DATA_TYPE_0_SHIFT         0
#define R3D_DST_VEC_LOC_0_SHIFT       8
#define R3D_LAST_VEC_0                (1UL << 13)
#define R3D_SIGNED_0                  (1UL << 14)
#define R3D_NORMALIZE_0               (1UL << 15)   /* R1: M R300_NORMALIZE */
#define R3D_DATA_TYPE_1_SHIFT         16
#define R3D_DST_VEC_LOC_1_SHIFT       24
#define R3D_LAST_VEC_1                (1UL << 29)
#define R3D_SIGNED_1                  (1UL << 30)
#define R3D_NORMALIZE_1               (1UL << 31)   /* R1: M R300_NORMALIZE << 16 */
#define R3D_VTX_POS_PRESENT           0x1UL
#define R3D_VTX_COLOR_0_PRESENT       0x2UL
#define R3D_VTX_COLOR_1_PRESENT       0x4UL
#define R3D_TEX_0_COMP_CNT_SHIFT      0
#define R3D_TEX_1_COMP_CNT_SHIFT      3             /* P1b: M R300_VAP_OUTPUT_VTX_FMT_1__TEX_1_COMP_CNT_SHIFT */
#define R3D_TEX_2_COMP_CNT_SHIFT      6             /* P1d: M R300_VAP_OUTPUT_VTX_FMT_1__TEX_2_COMP_CNT_SHIFT */
#define R3D_INPUT_CNTL_POS            0x1UL
#define R3D_INPUT_CNTL_COLOR          0x4UL
#define R3D_INPUT_CNTL_TC0            0x400UL
#define R3D_INPUT_CNTL_TC1            0x800UL       /* P1b: M R300_INPUT_CNTL_TC1 */
#define R3D_INPUT_CNTL_TC2            0x1000UL      /* P1d: M R300_INPUT_CNTL_TC2 (M's "GUESS"; Gallium's r300_update_rs_block
                                                     * sets TC0 << n for texture coordinate set n, fog's included) */
#define R3D_PRIM_TRIANGLES            4UL
#define R3D_PRIM_TRIANGLE_FAN         5UL           /* R1: M R300_VAP_VF_CNTL__PRIM_TRIANGLE_FAN */
#define R3D_PRIM_TRIANGLE_STRIP       6UL           /* R1: M R300_VAP_VF_CNTL__PRIM_TRIANGLE_STRIP */
#define R3D_PRIM_QUADS                13UL          /* P2d: M R300_VAP_VF_CNTL__PRIM_QUADS */
#define R3D_PRIM_QUAD_STRIP           14UL          /* P2d: M R300_VAP_VF_CNTL__PRIM_QUAD_STRIP */
#define R3D_PRIM_POLYGON              15UL          /* P2d: M R300_VAP_VF_CNTL__PRIM_POLYGON */
#define R3D_PRIM_WALK_INDICES         0x10UL        /* P2d: M R300_VAP_VF_CNTL__PRIM_WALK_INDICES */
#define R3D_PRIM_WALK_DATA            0x30UL
#define R3D_NUM_VERTICES_SHIFT        16
#define R3D_RS_COUNT_IT_COUNT_SHIFT   0
#define R3D_RS_COUNT_IC_COUNT_SHIFT   7
#define R3D_RS_COUNT_HIRES_EN         (1UL << 18)
#define R3D_RS_TEX_PTR(x)             ((UInt32)(x) << 0)
#define R3D_RS_COL_PTR(x)             ((UInt32)(x) << 6)
#define R3D_RS_COL_FMT(x)             ((UInt32)(x) << 9)
#define R3D_RS_COL_FMT_RGBA           0UL
#define R3D_RS_SEL_S(x)               ((UInt32)(x) << 13)
#define R3D_RS_SEL_T(x)               ((UInt32)(x) << 16)
#define R3D_RS_SEL_R(x)               ((UInt32)(x) << 19)
#define R3D_RS_SEL_Q(x)               ((UInt32)(x) << 22)
#define R3D_RS_SEL_C0                 0UL
#define R3D_RS_SEL_C1                 1UL
#define R3D_RS_SEL_C2                 2UL
#define R3D_RS_SEL_C3                 3UL
#define R3D_RS_SEL_K0                 4UL
#define R3D_RS_SEL_K1                 5UL
#define R3D_RS_INST_TEX_ID(x)         ((UInt32)(x) << 0)
#define R3D_RS_INST_TEX_CN_WRITE      (1UL << 3)
#define R3D_RS_INST_TEX_ADDR(x)       ((UInt32)(x) << 6)
#define R3D_RS_INST_COL_ID(x)         ((UInt32)(x) << 11)
#define R3D_RS_INST_COL_CN_WRITE      (1UL << 14)
#define R3D_RS_INST_COL_ADDR(x)       ((UInt32)(x) << 17)
#define R3D_INST_COUNT_RS(x)          ((UInt32)(x) << 0)
#define R3D_NLEVEL_SHIFT              0
#define R3D_FIRST_TEX                 (1UL << 3)
#define R3D_ALU_CODE_OFFSET(x)        ((UInt32)(x) << 0)
#define R3D_ALU_CODE_SIZE(x)          ((UInt32)(x) << 6)
#define R3D_TEX_CODE_OFFSET(x)        ((UInt32)(x) << 13)
#define R3D_TEX_CODE_SIZE(x)          ((UInt32)(x) << 18)
#define R3D_ALU_START(x)              ((UInt32)(x) << 0)
#define R3D_ALU_SIZE(x)               ((UInt32)(x) << 6)
#define R3D_TEX_START(x)              ((UInt32)(x) << 12)
#define R3D_TEX_SIZE(x)               ((UInt32)(x) << 17)
#define R3D_RGBA_OUT                  (1UL << 22)
#define R3D_TEX_SRC_ADDR(x)           ((UInt32)(x) << 0)
#define R3D_TEX_DST_ADDR(x)           ((UInt32)(x) << 6)
#define R3D_TEX_ID(x)                 ((UInt32)(x) << 11)
#define R3D_TEX_INST(x)               ((UInt32)(x) << 15)
#define R3D_TEX_INST_LD               1UL
#define R3D_TEX_INST_PROJ             3UL           /* TXP */
#define R3D_OUT_FMT_C4_8              0UL
#define R3D_OUT_FMT_UNUSED            0xFUL
#define R3D_OUT_FMT_C0_SEL_BLUE       0x300UL
#define R3D_OUT_FMT_C1_SEL_GREEN      0x800UL
#define R3D_OUT_FMT_C2_SEL_RED        0x1000UL
#define R3D_OUT_FMT_C3_SEL_ALPHA      0x0UL
#define R3D_ALU_RGB_ADDR0(x)          ((UInt32)(x) << 0)
#define R3D_ALU_RGB_ADDR1(x)          ((UInt32)(x) << 6)
#define R3D_ALU_RGB_ADDR2(x)          ((UInt32)(x) << 12)
#define R3D_ALU_RGB_ADDRD(x)          ((UInt32)(x) << 18)
#define R3D_ALU_RGB_WMASK(x)          ((UInt32)(x) << 23)
#define R3D_ALU_RGB_OMASK(x)          ((UInt32)(x) << 26)
#define R3D_ALU_RGB_MASK_R            1UL
#define R3D_ALU_RGB_MASK_G            2UL
#define R3D_ALU_RGB_MASK_B            4UL
#define R3D_ALU_RGB_SEL_A(x)          ((UInt32)(x) << 0)
#define R3D_ALU_RGB_SEL_B(x)          ((UInt32)(x) << 7)
#define R3D_ALU_RGB_SEL_C(x)          ((UInt32)(x) << 14)
#define R3D_ALU_RGB_MOD_C(x)          ((UInt32)(x) << 19)
#define R3D_ALU_RGB_OP(x)             ((UInt32)(x) << 23)
#define R3D_ALU_RGB_CLAMP             (1UL << 30)
#define R3D_ALU_RGB_OMOD_MUL2         (1UL << 27)   /* P1b: M R300_ALU_OUTC_MOD_MUL2: the result x2, before the clamp */
#define R3D_ALU_RGB_OP_MAD            0UL
#define R3D_ALU_RGB_MOD_NEG           1UL
#define R3D_ALU_RGB_SRC0_RGB          0UL
#define R3D_ALU_RGB_SRC0_RRR          1UL           /* P1d: M R300_ALU_ARGC_SRC0C_XXX (the fog factor, a coordinate's s) */
#define R3D_ALU_RGB_SRC1_RGB          4UL
#define R3D_ALU_RGB_SRC2_RGB          8UL
#define R3D_ALU_RGB_SRC0_AAA          12UL          /* R1: X R300_ALU_RGB_SRC0_AAA (v2 used SRC2_AAA, 14) */
#define R3D_ALU_RGB_SRC1_AAA          13UL          /* R1: X R300_ALU_RGB_SRC1_AAA */
#define R3D_ALU_RGB_SRC2_AAA          14UL
#define R3D_ALU_RGB_0_0               0x14UL
#define R3D_ALU_RGB_1_0               0x15UL
#define R3D_ALU_RGB_CONST(x)          ((UInt32)(x) | (1UL << 5))
#define R3D_ALU_ALPHA_ADDR0(x)        ((UInt32)(x) << 0)
#define R3D_ALU_ALPHA_ADDR1(x)        ((UInt32)(x) << 6)
#define R3D_ALU_ALPHA_ADDR2(x)        ((UInt32)(x) << 12)
#define R3D_ALU_ALPHA_ADDRD(x)        ((UInt32)(x) << 18)
#define R3D_ALU_ALPHA_WMASK(x)        ((UInt32)(x) << 23)
#define R3D_ALU_ALPHA_OMASK(x)        ((UInt32)(x) << 24)
#define R3D_ALU_ALPHA_MASK_A          1UL
#define R3D_ALU_ALPHA_SEL_A(x)        ((UInt32)(x) << 0)
#define R3D_ALU_ALPHA_SEL_B(x)        ((UInt32)(x) << 7)
#define R3D_ALU_ALPHA_SEL_C(x)        ((UInt32)(x) << 14)
#define R3D_ALU_ALPHA_OP(x)           ((UInt32)(x) << 23)
#define R3D_ALU_ALPHA_CLAMP           (1UL << 30)
#define R3D_ALU_ALPHA_OP_MAD          0UL
#define R3D_ALU_ALPHA_SRC0_A          9UL
#define R3D_ALU_ALPHA_SRC1_A          10UL
#define R3D_ALU_ALPHA_SRC2_A          11UL          /* R1: X R300_ALU_ALPHA_SRC2_A */
#define R3D_ALU_ALPHA_0_0             0x10UL
#define R3D_ALU_ALPHA_1_0             0x11UL
#define R3D_TX_ID_SHIFT               28
#define R3D_TX_CLAMP_S(x)             ((UInt32)(x) << 0)
#define R3D_TX_CLAMP_T(x)             ((UInt32)(x) << 3)
#define R3D_TX_REPEAT                 0UL           /* R1: M R300_TX_REPEAT (RAVE's default: textures wrap) */
#define R3D_TX_CLAMP_TO_EDGE          2UL           /* R1: M R300_TX_CLAMP_TO_EDGE */
#define R3D_TX_MAG_FILTER_NEAREST     0x200UL
#define R3D_TX_MAG_FILTER_LINEAR      0x400UL       /* R1: M R300_TX_MAG_FILTER_LINEAR (2 << 9) */
#define R3D_TX_MIN_FILTER_NEAREST     0x800UL
#define R3D_TX_MIN_FILTER_LINEAR      0x1000UL      /* R1: M R300_TX_MIN_FILTER_LINEAR (2 << 11) */
#define R3D_TX_MIN_FILTER_MIP_NEAREST 0x2000UL      /* R1: M (1 << 13) */
#define R3D_TX_MIN_FILTER_MIP_LINEAR  0x4000UL      /* R1: M (2 << 13) */
#define R3D_TX_MAX_MIP_LEVEL(x)       ((UInt32)(x) << 17)   /* R1: M R300_TX_MAX_MIP_LEVEL */
#define R3D_TXWIDTH_SHIFT             0
#define R3D_TXHEIGHT_SHIFT            11
#define R3D_TX_NUM_LEVELS(x)          ((UInt32)(x) << 26)   /* R1: M R300_TX_NUM_LEVELS */
#define R3D_TXPITCH_EN                (1UL << 31)
#define R3D_TX_FORMAT_X               0UL
#define R3D_TX_FORMAT_Y               1UL
#define R3D_TX_FORMAT_Z               2UL
#define R3D_TX_FORMAT_W               3UL
#define R3D_TX_FORMAT_ONE             5UL
#define R3D_TX_FORMAT_B_SHIFT         18
#define R3D_TX_FORMAT_G_SHIFT         15
#define R3D_TX_FORMAT_R_SHIFT         12
#define R3D_TX_FORMAT_A_SHIFT         9
#define R3D_TX_FORMAT_W8Z8Y8X8        0xCUL
#define R3D_TX_FORMAT_W4Z4Y4X4        0xAUL
#define R3D_TX_FORMAT_W1Z5Y5X5        0xBUL
#define R3D_TEX_0_ENABLE              1UL
#define R3D_TEX_1_ENABLE              2UL           /* P1b: M R300_TX_ENABLE_1 */
/* P1b: TX_FORMAT1's texture cache region (bits 27-31). X on R300-class chips (radeon_exa_render.c L1240-1245) and
 * Gallium (r300_assign_texture_cache_region) give each of two bound textures half the cache */
#define R3D_TX_CACHE_WHOLE            (0UL << 27)   /* P1b: M R300_TX_CACHE(R300_TX_CACHE_WHOLE) */
#define R3D_TX_CACHE_HALF_0           (2UL << 27)   /* P1b: M R300_TX_CACHE(R300_TX_CACHE_HALF_0), X ..._HALF_REGION_0 */
#define R3D_TX_CACHE_HALF_1           (3UL << 27)   /* P1b: M R300_TX_CACHE(R300_TX_CACHE_HALF_1), X ..._HALF_REGION_1 */
#define R3D_COLORFORMAT_ARGB1555      (3UL << 21)
#define R3D_COLORFORMAT_ARGB8888      (6UL << 21)
#define R3D_DEPTHFORMAT_24BIT_INT_Z_8BIT_STENCIL 2UL
#define R3D_STENCIL_ENABLE            (1UL << 0)    /* P1c: M R300_STENCIL_ENABLE (never set: RvZBwCntl reads it) */
#define R3D_Z_ENABLE                  (1UL << 1)
#define R3D_Z_WRITE_ENABLE            (1UL << 2)
#define R3D_ZS_NEVER                  0UL           /* R1: M R300_ZS_* (v2 used LESS and ALWAYS) */
#define R3D_ZS_LESS                   1UL
#define R3D_ZS_LEQUAL                 2UL
#define R3D_ZS_EQUAL                  3UL
#define R3D_ZS_GEQUAL                 4UL
#define R3D_ZS_GREATER                5UL
#define R3D_ZS_NOTEQUAL               6UL
#define R3D_ZS_ALWAYS                 7UL
#define R3D_Z_FUNC_SHIFT              0
#define R3D_SC_HYPERZ_ADJ_2           (7UL << 2)
/* P1c: HyperZ's Z mask (fast path F11) and the tiled colour buffer (F10), each M's */
#define R3D_FAST_FILL_ENABLE          (1UL << 2)    /* ZB_BW_CNTL: a block whose mask is 0 reads as ZB_DEPTHCLEARVALUE */
#define R3D_RD_COMP_ENABLE            (1UL << 3)    /* ZB_BW_CNTL: compressed Z read */
#define R3D_WR_COMP_ENABLE            (1UL << 4)    /* ZB_BW_CNTL: compressed Z written */
#define R3D_DEPTHMICROTILE_TILED      (1UL << 17)   /* ZB_DEPTHPITCH: 32-byte micro tiles (compressed Z must be) */
#define R3D_COLOR_TILE_ENABLE         (1UL << 16)   /* RB3D_COLORPITCH0: macro tiled, as the screen and the CRTC are */
#define RV_ZMASK_RAM_DWORDS           5120UL        /* RV350's Z mask RAM (Gallium r300_chipset.h RV3xx_ZMASK_SIZE) */
#define RV_ZMASK_BLOCK                16            /* pixels each way a Z mask dword covers: 16 tiles of 4x4, one pipe
                                                     * (Gallium r300_setup_hyperz_properties, the 4x4 mode) */
#define R3D_FG_ALPHA_FUNC_SHIFT       8             /* R1: M R300_FG_ALPHA_FUNC_* = n << 8, n as RAVE's AlphaTest 1-7 */
#define R3D_FG_ALPHA_FUNC_GREATER     (4UL << 8)
#define R3D_FG_ALPHA_FUNC_ENABLE      (1UL << 11)
#define R3D_COMB_FCN_ADD_CLAMP        (0UL << 12)
#define R3D_SRC_BLEND_SHIFT           16            /* X RADEON_SRC_BLEND_GL_* = code << 16 */
#define R3D_DST_BLEND_SHIFT           24            /* X RADEON_DST_BLEND_GL_* = code << 24 */
#define R3D_BLEND_GL_ZERO             32UL
#define R3D_BLEND_GL_ONE              33UL
#define R3D_BLEND_GL_SRC_COLOR        34UL
#define R3D_BLEND_GL_ONE_MINUS_SRC_COLOR 35UL
#define R3D_BLEND_GL_DST_COLOR        36UL
#define R3D_BLEND_GL_ONE_MINUS_DST_COLOR 37UL
#define R3D_BLEND_GL_SRC_ALPHA        38UL
#define R3D_BLEND_GL_ONE_MINUS_SRC_ALPHA 39UL
#define R3D_BLEND_GL_DST_ALPHA        40UL
#define R3D_BLEND_GL_ONE_MINUS_DST_ALPHA 41UL
#define R3D_BLEND_GL_SRC_ALPHA_SATURATE 42UL
#define R3D_ALPHA_BLEND_ENABLE        1UL
#define R3D_READ_ENABLE               4UL
#define R3D_BLUE_MASK_EN              1UL
#define R3D_GREEN_MASK_EN             2UL
#define R3D_RED_MASK_EN               4UL
#define R3D_ALPHA_MASK_EN             8UL
#define R3D_CLIP_X_SHIFT              0
#define R3D_CLIP_Y_SHIFT              13
#define R3D_SCISSOR_X_SHIFT           0
#define R3D_SCISSOR_Y_SHIFT           13
#define R3D_SCISSOR_OFFSET            1440          /* X: R300 scissor and clip coordinates are offset by 1440 */

#endif
