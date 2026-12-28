/*
 * rv.h -- R3xx RAVE: what the engine's files share (DESIGN.md).
 *
 *   rv_fmt.c   the formatter (QD Accel's)                                     no Toolbox: host-tested
 *   rv_pure.c  vertices, state words, texels, the VRAM allocator, regions     no Toolbox: host-tested
 *   rv_seq.c   register sequences through Fifo/Out/PortData                   host-tested with a recorder
 *   rv_ring.c  the ring's packets, its arithmetic, the CP's registers decoded  no Toolbox: host-tested (ring = MMIO)
 *   rv_hw.c    MMIO, the ring and the CP, waits, the reset, VRAM copies, time  Mac only
 *   rv_main.c  RAVE methods, contexts, textures, the swap, the log, stats     Mac only
 *
 * The RAVE constants the Toolbox-free files need are mirrored here as RV_*; rv_main.c checks each one against RAVE.h at
 * compile time, so a mirror that drifts from Apple's header fails the build.
 */
#ifndef RV_H
#define RV_H

#include "rv_regs.h"

/* The name since 2026-12-27, for people who do not know the inner workings of RAVE and QuickDraw: "ATI R3xx RAVE" from
 * 2026-11-26, "R3xx RAVE" before, which this source's comments still say. What programs are told (RvAtiName) and the
 * Gestalt selectors keep theirs; so do the emulator's marker files ("R3xx RAVE Dry Run", ...) */
#define RV_NAME         "ATI R3xx 3D Accelerator"
#define RV_VER          "1.0"               /* "1.0d1" until 2026-12-23, then "1.0" for AlBook run 57, which went on
                                             * hold untested. 1.0b1: that source plus the 32 MB layout (the iBook's
                                             * Mobility 9550), a build on the way, below 1.0. 1.0b2
                                             * (2026-12-24): BusLog, the bus, memory controller and clocks at the first
                                             * bring-up and the first after each sleep (iBook run 19). 1.0b3
                                             * (2026-12-25): DIAG28's window opens at the boot's first bring-up and the
                                             * first after each loss of the chip's power, in every build (iBook run 23;
                                             * a test build's: build.sh refuses it under a release number). 1.0b4
                                             * (2026-12-25): the ring (F5) only when the GPU's AGP command reads fast
                                             * writes on (rv_main.c FwGate; iBook run 26: no prefs file). 1.0
                                             * (2026-12-25: the three cards' set says 1.0 everywhere): 1.0b4
                                             * without 1.0b3's window, the GPU's config read from its PCI function
                                             * only (PciFunctionReg), and no ring where Sleep Assistant turns fast
                                             * writes off (its Gestalt 'UwFw'). 1.0 of 2026-12-27, after iBook run 29:
                                             * the ring with fast writes off too, each commit's end read back before
                                             * the CP is sent to it (rv_ring.c RvLinkRing); no ring without AGP only */
#ifndef RV_DIAG29
#define RV_DIAG29       0                   /* 1: AlBook run 29's diagnostic engine (build.sh DIAG29=1, which includes
                                             * DIAG28's window): a fence after every draw through the ring, and the CP
                                             * decoded at a timeout (rv_main.c "DIAG29"). 0: none of it is compiled */
#endif
#ifndef RV_DIAG32
#define RV_DIAG32       0                   /* 1: AlBook run 32's diagnostic engine (build.sh DIAG32=1): at every CP
                                             * bring-up at a frame's start, before the CP starts, Linux's old-driver
                                             * re-init (the engine's reset, the pipe set-up, the 3D state with Mesa's
                                             * three invariants it lacks) with the
                                             * engine's registers read before and after it, and a record of every
                                             * register the engine writes (rv_main.c "DIAG32"). 0: none of it */
#endif
#ifndef RV_DIAG35
#define RV_DIAG35       0                   /* 1: AlBook run 35's diagnostic engine (build.sh DIAG35=1, with DIAG32=1):
                                             * DIAG32's reads only: W1 read twice and judged at every such bring-up,
                                             * then the bring-up goes on as run 31's, with nothing reset or written
                                             * back (rv_main.c "DIAG35"). 0: the re-init whole, as run 33's */
#endif
#if RV_DIAG35 && !RV_DIAG32
#error "RV_DIAG35 is DIAG32's reads only: build it with RV_DIAG32 1 (build.sh DIAG32=1 DIAG35=1)"
#endif
#define RV_LOG          "ATI R3xx 3D Log"   /* 31 characters at most, "(previous)" and all */
#define RV_LOG_PREV     "ATI R3xx 3D Log (previous)"
#define RV_PREFS        "ATI R3xx 3D Prefs" /* ../gl-test/r3gl_test.c has its own copy (kPrefsName): build.sh compares them */
#define RV_DRYRUN       "R3xx RAVE Dry Run"
#define RV_DRYRUN_ALBOOK "R3xx RAVE Dry Run AlBook" /* the AlBook port: with RV_DRYRUN, the dry run takes the
                                             * PowerBook5,4's memory map (VRAM at GPU 0xB8000000: rv_main.c SharedGet) */
#define RV_DRYRUN_IBOOK "R3xx RAVE Dry Run iBook" /* 2026-12-23: with RV_DRYRUN, the PowerBook6,7's map instead: 32 MB,
                                             * the arena at 16 MB (rv_main.c LayoutChoose, kRehearseIBook) */
#define RV_GESTALT      0x52337276UL        /* 'R3rv': the shared block (one per boot, system heap) */
#define RV_MAGIC        0x52337276UL
#define RV_SHARED_VER   14UL               /* 2: fifoOwner; 3: the ring (RvRing); 4: the ring's swap in flight (F8);
                                             * 5: the page flip (RvFlip) and the Z mask's owner (P1c); 6: polyMaybe
                                             * (P2c.4); 7: p2dMaybe, the vertex buffers' self-test (P2d); 8: the
                                             * arena's upper region (run 31) and RvAlloc's low region and limit; 9:
                                             * fbBase, VRAM's GPU address (the AlBook: MC_FB starts at 0xB8000000);
                                             * 10: the engine's clocks (RvClk; AlBook run 31); 11: the extra room
                                             * (RvExtra); 12: the layout, chosen at start from CONFIG_MEMSIZE
                                             * (arenaOff, arenaLow, screenRoom: the iBook's 32 MB); 13: the bus,
                                             * memory controller and clocks at the first bring-up (RvBus: iBook
                                             * run 19); 14: a second display's memory held back (holdOff on), the
                                             * ring's base as last programmed (progBase) */
#define RV_TEX_MAGIC    0x52337478UL        /* 'R3tx' */
#define RV_CTX_MAGIC    0x52336378UL        /* 'R3cx' */
#define RV_CLUT_MAGIC   0x5233636CUL        /* 'R3cl' */

/* engine identity (DESIGN.md "Phase 1"): ATI's R200_3D on the Radeon 9000 Pro, for every process. EngineID alone sets
 * the class OpenGLRendererATI gives an engine (8 = "ATI Radeon 9000"); ATI Video Accelerator takes EngineID above 5;
 * UT's dialog wants EngineID x 100 + Revision >= 434. (Before phase 1: our own vendor for everyone but UT.) */
#define RV_VENDOR_ATI   1L
#define RV_ENGINE_ATI   8L                  /* R200_3D's answer on an RV250 (Radeon 9000) */
#define RV_REVISION     9L                  /* R200_3D's Revision gestalt */
#define RV_ATI_CHIP     1442UL              /* getInt(1011): 0x5A2, what R200_3D answers on a Radeon 9000 Pro
                                             * (hardware runs 20 and 21; P1f). 1441 before P1f, read from the PCI
                                             * revision-id where ATI's code reads REVISION_ID (0xF08). Above 772 UT
                                             * draws its lightmaps in one pass on two texture units (DESIGN.md "P1b") */
#define RV_ATI_CHIP_TWOPASS 772UL           /* ... and at 772 in a second pass (before P1b; NV34 minigl-12): prefs bit
                                             * RV_F_TWOPASS, the control */

/* the engine's name (gestalts 5 and 6): the card's own since P1b (2026-11-28), pci.ids's names for the
 * RV350 IDs this build drives. At most 27 characters, the length of ATI's own name, "ATI 3DRage QD3D Rave Engine",
 * so no application's buffer meets a longer one. R3xx RAVE Test checks the engine's answer against this table */
static inline const char *RvEngineNameFor(unsigned long device)
{
    switch (device) {
    case 0x4150: case 0x4151: case 0x4152: case 0x4155: return "ATI Radeon 9600 RAVE Engine";
    case 0x4153: return "ATI Radeon 9550 RAVE Engine";
    case 0x4154: case 0x4157: return "ATI FireGL T2 RAVE Engine";
    /* the AlBook port: the mobility RV350s, named as rv_pure.c's RvGlRendererName names them (27 characters at most:
     * "Mobility" leaves no room for "Engine"); 4E50, the M10 and the M11 alike, the Mobility 9700, which the
     * AlBook has (2026-12-09) */
    case 0x4E51: return "ATI Radeon 9600 RAVE Engine";
    case 0x4E50: return "ATI Mobility 9700 RAVE";
    case 0x4E52: return "ATI Mobility 9500 RAVE";
    case 0x4E54: return "ATI Mobility FireGL RAVE";
    case 0x4E56: return "ATI Mobility 9550 RAVE";
    }
    return "ATI R3xx RAVE Engine";
}

/* private interface for R3xx RAVE Test (engine-specific tags and gestalts are any value >= 1000; these are far from
 * ATI's 1000-1100) */
#define RV_TAG_FEATURES 0x52336674UL        /* 'R3ft' setInt: this context's fast paths, overriding the prefs */
#define RV_TAG_ATI      0x52336174UL        /* 'R3at' setInt: 1 = this context gets the ATI interface */
#define RV_GESTALT_INFO 0x5233696EUL        /* 'R3in' gestalt: a pointer to RvInfo */

/* fast paths (DESIGN.md). Up to AlBook run 56 they were off until R3xx RAVE Test had verified them on a machine and
 * written them into the prefs; since the release build (2026-12-22) RV_F_DEFAULT, below, is on without any prefs */
#define RV_F_LEAN       0x01UL             /* packed colour, FLOAT_3 (s, t, q); position FLOAT_3 (Gouraud) or, since
                                             * P1e, FLOAT_4 with W (textured) */
#define RV_F_PRIMS      0x02UL              /* strips and fans as hardware primitives */
#define RV_F_NOEIEIO    0x04UL              /* no eieio between data stores */
#define RV_F_MIPMAP     0x08UL              /* mipmaps */
#define RV_F_RING       0x10UL              /* a frame's commands through the CP's ring (R3 step 2) */
#define RV_F_OPAQUE     0x20UL              /* F6: no blending, so no destination read, where the result is the source
                                             * alone (opaque draws, and the clears) */
#define RV_F_CLEARS     0x40UL              /* F7: a clear of a buffer nothing was drawn into since its last clear in
                                             * the same frame, to the same value, is not sent again */
#define RV_F_NOWAIT     0x80UL              /* F8: a frame through the ring (F5) ends with its swap queued, not waited
                                             * for; the next call that needs the GPU idle waits (DESIGN.md "F8") */
#define RV_F_ZREP       0x100UL             /* F9: a draw that repeats one of this frame's depth-writing draws, vertex
                                             * for vertex, goes without its depth write, which could only write what is
                                             * there already (UT's lightmap pass; DESIGN.md "F9") */
#define RV_F_FLIP       0x800UL             /* F10 (P1c): a full-screen context that asks for it (ATI's tag 1054) shows
                                             * its frames by moving the CRTC between the screen and its back buffer, as
                                             * R200_3D flips, instead of copying (DESIGN.md "P1c") */
#define RV_F_HYPERZ     0x1000UL            /* F11 (P1c): HyperZ's Z mask: a micro-tiled Z buffer, depth clears by
                                             * 3D_CLEAR_ZMASK and compressed Z, as R200_3D's fast clears (DESIGN.md
                                             * "P1c") */
#define RV_F_ALL        (0x1FFUL | RV_F_FLIP | RV_F_HYPERZ)
#define RV_F_FLAT2D     0x200UL             /* not a fast path: NV34's rule that a 2D primitive (z <= 0, invW 1) of an
                                             * ATI-interface context writes no depth. ATI's engine has no such rule
                                             * (DESIGN.md "Phase 1"); off unless the prefs say "features" with it */
#define RV_F_TWOPASS    0x400UL             /* not a fast path: getInt(1011) answers 772, so UT draws its lightmaps in
                                             * a second pass as before P1b. A same-boot control, and a way back; off
                                             * unless the prefs say "features" with it */
/* P1d (DESIGN.md "P1d"): its three items are on unless the prefs turn one off. Each bit gives back the engine as it was
 * before P1d for that item, so a title that draws wrong can be run again at the same spot without it (hardware run 15).
 * Not fast paths: R3xx RAVE Test's 'R3ft' may set them on a context (a control), and never sets them otherwise */
#define RV_F_NOOWNER    0x2000UL            /* engine gestalt 1000 answers "unknown" again (no device owner) */
#define RV_F_NOFOG      0x4000UL            /* no fog: tags 17-25 only stored, 1002-1009 unknown, the gestalt claims none */
#define RV_F_NOSCALE    0x8000UL            /* tags 1043-1047 unknown again: every frame shown by the 1:1 copy */
#define RV_F_P1D_OFF    (RV_F_NOOWNER | RV_F_NOFOG | RV_F_NOSCALE)
/* Phase 2 (OPENGL.md): ATI's OpenGL renderer may pick the engine: on by default since the release build (RV_F_DEFAULT),
 * off with a prefs line "features" without it. Without BoundToDevice the renderer skips the engine (NV34's Finder
 * failure came from an incomplete table it could reach, so it was off until the GL table was complete: P2e).
 * P2a was the capture alone; P2b (OPENGL.md "P2b as designed") draws: BoundToDevice
 * and ATI's GL gestalts, the frames [23]-[29] and the filled primitives [47]-[60] for real, the rest still logging and
 * drawing nothing. RV_F_GLCAP adds P2a's capture on top: every call of a GL context traced, and [30] handing out vertex
 * buffers (without it [30] refuses, so Apple's engine sends locked arrays through the immediate entries) */
#define RV_F_GL         0x10000UL
#define RV_F_GLCAP      0x20000UL
/* The release build's settings (2026-12-22): what a Mac without "ATI R3xx 3D Prefs" gets, and one whose file has no
 * "features" line: 0x118FF, what the AlBook's prefs file asked for in every run from 25 to 56 (their logs' "prefs read"
 * lines, 2026-12-12 to 12-22): F1 to F8, the page flip, the Z mask and OpenGL. F9 is left out, as it was there. Before
 * this build no file meant 0, the proven paths without OpenGL; a line "features 0" still gives those */
#define RV_F_DEFAULT    (0xFFUL | RV_F_FLIP | RV_F_HYPERZ | RV_F_GL)
/* P1e (DESIGN.md "P1e"): RAVE's textured vertices carry W = invW, as R200_3D's, so their colours, alpha and fog factor
 * interpolate perspective-correctly. This bit gives back W = 1 and TXP (before P1e) for every RAVE textured draw: a
 * control for R3xx RAVE Test's S36, and a way back; not in the default prefs */
#define RV_F_NOTEXW     0x40000UL
/* P1f (DESIGN.md "P1f"): ATI's confirmed rules and its late drawing, on unless a bit turns one off. Each bit gives back
 * the engine as it was before P1f for its item: a control for R3xx RAVE Test, and a way back through the prefs */
#define RV_F_NODEFER    0x80000UL           /* no late drawing: ZSortedHint stored only, every triangle drawn at once */
#define RV_F_NOATIBLEND 0x100000UL          /* Decal's alpha the vertex's, and every primitive blended as the blend tags
                                             * say (not ATI's per-primitive decision); in alpha fog the vertices at
                                             * alpha 1, as P1d sent them with that blending */
#define RV_F_NOOPOR     0x200000UL          /* TextureOp replaced, not ORed into the last, and Decal drawn over Modulate
                                             * (not ATI's combiner order, RvOpAti) */
#define RV_F_NOAFOG     0x400000UL          /* alpha fog as P1d did it: the vertices at alpha 1 */
#define RV_F_NOCL16     0x800000UL          /* CL4 and CL8 textures at ARGB8888, not ARGB1555 */
#define RV_F_P1F_OFF    (RV_F_NODEFER | RV_F_NOATIBLEND | RV_F_NOOPOR | RV_F_NOAFOG | RV_F_NOCL16)
/* P1g (DESIGN.md "P1g"): hardware run 22's answers, as R200_3D 7.0.9 has them; each bit gives its rule back */
#define RV_F_NOPKA      0x1000000UL         /* R1 and R2: colour 0's alpha the vertex's (op None's packed alpha and the
                                             * bitmap's rule off), the texel's alpha always read, and a bitmap's vertex
                                             * alpha not in its blend decision */
#define RV_F_NOADD1     0x2000000UL         /* R3: unit 1's operation 2 (add) drawn with unit 0 alone, as before */
#define RV_F_NOS1GPU    0x4000000UL         /* R4: a held two-unit triangle drawn with its own stage 1 */
#define RV_F_NO16TEX    0x8000000UL         /* R5: 32-bit textures and bitmaps kept at ARGB8888 */
#define RV_F_NOCLKILL   0x10000000UL        /* R6: a colour table's transparent texels drawn with alpha 0, no texel kill */
#define RV_F_P1G_OFF    (RV_F_NOPKA | RV_F_NOADD1 | RV_F_NOS1GPU | RV_F_NO16TEX | RV_F_NOCLKILL)
/* P2d (OPENGL.md "P2d as designed", "P2d step 0's answers"): the engine as before P2d. Gestalt 1002 [7] answers no
 * flag instead of 0xF (R200_3D's 1|2|8, and bit 2, with which Apple's engine writes the buffers in the Radeon's order),
 * and [30] is refused again (Apple's engine then draws locked arrays through the immediate entries) */
#define RV_F_NOVB       0x20000000UL
#define RV_F_NODITHER   0x40000000UL        /* P2d: 16-bit OpenGL output truncated again (RB3D_DITHER_CTL stays 0) */
#define RV_F_VBW1       0x80000000UL        /* P2d: a buffer draw with texture units goes with W = 1 (C2: R200_3D's
                                             * formats 1-2 without TCL, the colour screen-linear) instead of C1 */
#define RV_F_P2D_OFF    (RV_F_NOVB | RV_F_NODITHER)
#define RV_TAG_TRACE    0x52337472UL        /* 'R3tr' setInt: the line budget of this context's frame-3 trace (0: none;
                                             * 2000 unless set). R3xx RAVE Test's contexts take less of the log's cap
                                             * (run 13: its traces were 2.0 MB of the 5 MB) */
#define RV_QD_GUARD     0x52337163UL        /* 'R3qc': QD Accel 1.0b3 and later; 1 = it steps aside while the CP's
                                             * queue is on or the engine is busy, so a queued swap can be left running */
#define RV_QD_GESTALT   0x52337161UL        /* 'R3qa': QD Accel is installed (its statistics) */

/* ---- RAVE's constants, mirrored (RAVE.h) ------------------------------------------------------------------------ */
enum { RV_PIX_ALPHA1 = 0, RV_PIX_RGB16 = 1, RV_PIX_ARGB16 = 2, RV_PIX_RGB32 = 3, RV_PIX_ARGB32 = 4, RV_PIX_CL4 = 5,
       RV_PIX_CL8 = 6, RV_PIX_RGB16_565 = 7, RV_PIX_RGB24 = 8, RV_PIX_RGB8_332 = 9, RV_PIX_ARGB16_4444 = 10,
       RV_PIX_ACL16_88 = 11, RV_PIX_I8 = 12, RV_PIX_AI16_88 = 13 };
enum { RV_BLEND_PREMULTIPLY = 0, RV_BLEND_INTERPOLATE = 1, RV_BLEND_OPENGL = 2 };
enum { RV_Z_NONE = 0, RV_Z_LT = 1, RV_Z_EQ = 2, RV_Z_LE = 3, RV_Z_GT = 4, RV_Z_NE = 5, RV_Z_GE = 6, RV_Z_TRUE = 7,
       RV_Z_FALSE = 8 };
enum { RV_AT_NONE = 0, RV_AT_LT = 1, RV_AT_EQ = 2, RV_AT_LE = 3, RV_AT_GT = 4, RV_AT_NE = 5, RV_AT_GE = 6,
       RV_AT_TRUE = 7 };
enum { RV_FILTER_FAST = 0, RV_FILTER_MID = 1, RV_FILTER_BEST = 2 };
enum { RV_GL_REPEAT = 0, RV_GL_CLAMP = 1 };
enum { RV_VM_POINT = 0, RV_VM_LINE = 1, RV_VM_POLYLINE = 2, RV_VM_TRI = 3, RV_VM_STRIP = 4, RV_VM_FAN = 5 };
#define RV_TOP_MODULATE   0x01UL
#define RV_TOP_HIGHLIGHT  0x02UL
#define RV_TOP_DECAL      0x04UL
#define RV_TOP_ALPHA0     0x80000000UL      /* P1f, internal (never a RAVE value): colour 0's alpha is 0, Decal's on ATI's
                                             * engine (Prepare adds it to the op it hands the vertex writers) */
#define RV_TOP_ONEA       0x40000000UL      /* P1g R1, internal: colour 0's alpha is 1, so the texel's alpha is the
                                             * fragment's alone (op None or Highlight on a texture with alpha) */
#define RV_TOP_A8         0x20000000UL      /* P1g R1, internal: colour 0's alpha is RvAlphaA8 of the vertex's, the top
                                             * byte of its float as R200_3D's packed colour carries it */
#define RV_TEXF_MIPMAP    0x02UL            /* kQATexture_Mipmap */
#define RV_TEXF_FLIP      0x40UL            /* kQATexture_FlipOrigin, kQABitmap_FlipOrigin */
#define RV_ZMASK_DISABLE  0UL               /* kQAZBufferMask_Disable: no depth writes */
#define RV_ZMASK_ENABLE   1UL

/* the vertex structures, field for field (rv_main.c checks size and offsets against TQAVGouraud and TQAVTexture) */
typedef struct { float x, y, z, invW, r, g, b, a; } RvVG;
typedef struct { float x, y, z, invW, r, g, b, a, uOverW, vOverW, kd_r, kd_g, kd_b, ks_r, ks_g, ks_b; } RvVT;

/* ---- phase 2, P2b (OPENGL.md "P2b as designed"): ATI's OpenGL renderer ------------------------------------------ */
/* ATI's own pixel types, which only its OpenGL renderer asks for (caller note section 2): GL's component order */
#define RV_PIX_GL_RGBA4   1005              /* RGBA4444, R in the high nibble of a big-endian halfword */
#define RV_PIX_GL_RGBA8   1006              /* RGBA8888, bytes R, G, B, A */
/* the 128-byte vertex Apple's OpenGLEngine hands [35]-[60] (P2a's capture, 2026-11-29) */
#define RV_GLV_OBJ        0x00              /* T2: x, y, z, w, the object position (TCL.md section 10 item 6: with the
                                             * renderer's TCL bit set Apple's engine fills this, the colour and the
                                             * texture coordinates, and transforms nothing) */
#define RV_GLV_COLOR      0x10              /* r, g, b, a: floats */
#define RV_GLV_WIN        0x30              /* window x, y (top-down), z in [0, 1] */
#define RV_GLV_INVW       0x3C              /* 1/w */
#define RV_GLV_S0         0x40              /* unit 0: s/w, t/w at +0x44, q (1/w for q = 1) at +0x4C */
#define RV_GLV_S1         0x50              /* P2c.4: unit 1, the same: s/w, t/w at +0x54, q at +0x5C */
#define RV_GLV_FOG        0x70              /* GL's fog factor, computed per vertex by Apple's engine */
/* P2c.4: Apple's GL state block, which the renderer's context points to (rctx+0x178) and R200_3D's [20] reads; the
 * tags route does not carry these (caller note section 3; OPENGL.md "Phase 2 resumed"). The renderer's own
 * glrUpdatePolygonOffset (code+0x5300) reads the factor and units as floats and the three enables as bytes. The design
 * took +0x22F for GL_POLYGON_OFFSET_FILL from the order of the renderer's slots; the QEMU dry run measured the opposite:
 * R3xx GL Test's two scenes that enable GL_POLYGON_OFFSET_FILL alone (its state scene's glPolygonOffset(1, 2) and scene
 * 104's (-1, -2)) both set +0x231 and leave +0x22F and +0x230 at 0 (QEMU, 2026-12-01). So +0x231 is fill
 * [measured]; +0x22F and +0x230 are point and line, GL's own order of the three enables [inferred: no scene enables
 * either]. The env block's colour at +0x4..+0x10 is measured too: scenes with GL_TEXTURE_ENV_COLOR show it there */
#define RV_GLS_STATE      0x178             /* rctx+0x178: the GL state block */
#define RV_GLS_OFS_FACTOR 0x214
#define RV_GLS_OFS_UNITS  0x218
#define RV_GLS_OFS_POINT  0x22F
#define RV_GLS_OFS_LINE   0x230
#define RV_GLS_OFS_FILL   0x231
#define RV_GLS_ENV        0x268             /* + 0x18 x unit: the env mode, then its colour as four floats */
#define RV_GLS_ENV_STEP   0x18
/* P2d: GL_DITHER's enable byte, which R200_3D's OpenGL validator reads for its dithering (func_42A60, code+0x457D8:
 * lbz 0x70(state)) [source-verified]; the polygon modes, front and back, which its [20] requires to be GL_FILL (0x1B02)
 * for TCL (engine note section 1) [source-verified]. [31]/[32] are not told the polygon mode: these say it */
#define RV_GLS_OFS_DITHER 0x70
#define RV_GLS_OFS_PMODE_F 0x21C
#define RV_GLS_OFS_PMODE_B 0x220
#define RV_GL_FILL        0x1B02UL
/* GL's base formats (tag 1099) and texture environments (tag 35, ATI's codes; 4 with 1078 = 1 is combine) */
#define RV_GL_ALPHA       0x1906UL
#define RV_GL_RGB         0x1907UL
#define RV_GL_RGBA        0x1908UL
#define RV_GL_LUMINANCE   0x1909UL
#define RV_GL_LUM_ALPHA   0x190AUL
#define RV_GL_INTENSITY   0x8049UL
enum { RV_GLENV_REPLACE = 0, RV_GLENV_MODULATE = 1, RV_GLENV_ADD = 2, RV_GLENV_DECAL = 4, RV_GLENV_BLEND = 0x10 };
/* how RvGlVertex fills RAVE's colour fields for a textured vertex (RvGlEnv's rule): colour 0 = (kd or white or the
 * vertex colour, a), colour 1 = ks (Highlight) */
enum { RV_GLC_MOD = 0,                      /* Modulate: kd = Cf, a = Af */
       RV_GLC_ONE = 1,                      /* None: white, a = 1 (the texel's alpha alone) */
       RV_GLC_ONE_AF = 2,                   /* None: white, a = Af (an opaque texture under Af) */
       RV_GLC_MOD_A1 = 3,                   /* Modulate: kd = Cf, a = 1 (REPLACE of an ALPHA texture) */
       RV_GLC_DECAL = 4,                    /* Decal: r, g, b = Cf, a = Af */
       RV_GLC_ADD = 5 };                    /* Highlight: white, ks = Cf, a = Af */
/* a GL vertex as the engine draws it: RAVE's, its fog factor, and its position's W in the full layouts (P2c.1: 1, or
 * the vertex's 1/w under method C1, so the R300 interpolates perspective-correctly) */
typedef struct { RvVT t; float fog; float w; } RvGlVx;

/* ---- paths ------------------------------------------------------------------------------------------------------- */
/* vertex layouts: L (P1b) = T's with unit 1's coordinates after unit 0's. P1d: GF, TF and HF = G, T and H with one more
 * dword at the end, the fog factor (a FLOAT_1 stream to input 8, out as the next texture coordinate set (f, 0, 0, 1),
 * Gallium's routing of fog). P2c.4: LF, L's fog form, for OpenGL's two units under fog (RAVE's two-unit draws still go
 * unfogged: UT never fogs, and ATI's engine was not measured there) */
enum { RV_LAY_G = 0, RV_LAY_T = 1, RV_LAY_H = 2, RV_LAY_L = 3, RV_LAY_GF = 4, RV_LAY_TF = 5, RV_LAY_HF = 6,
       RV_LAY_LF = 7, RV_LAY_COUNT = 8 };
/* fragment programs. P1b: LM = texel 0 x colour 0 (stage 0), x texel 1 (stage 1); LM2 = stage 1 x2 (UT's, tag 1039);
 * LMM2 = both x2 (Modulate under 1039); TEX2 = TEX x2 (one texture, Modulate under 1039): R200_3D's rules. P1d: the _F
 * forms end with fog: out.rgb = f x (c - F) + F, out.a = c.a (c the program's own result, F the fog colour in
 * constant 0, f the factor as the fog layouts route it). P1g: TEXCA = TEX whose alpha is colour 0's alone (a bitmap's
 * texel alpha that R200_3D does not read), TEXCA_F its fog form; the two-unit programs by stage 0's x2, stage 1's
 * operation (multiply or add, R3) and stage 1's x2: LM (0, x, 0), LM2 (0, x, 1), LMM2 (1, x, 1), LMS0 (1, x, 0), LMA
 * (0, +, 0), LMA2 (0, +, 1), LMSA (1, +, 0), LMMA2 (1, +, 1). R4 can pair any stage 0 with any stage 1. P2c.4: LM_F,
 * LMA_F, LM2_F and LMA2_F, the fog forms of the two-unit programs OpenGL draws with (layout LF; RvFpFogL) */
enum { RV_FP_COL = 0, RV_FP_TEX = 1, RV_FP_HI = 2, RV_FP_DECAL = 3, RV_FP_LM = 4, RV_FP_LM2 = 5, RV_FP_LMM2 = 6,
       RV_FP_TEX2 = 7, RV_FP_COL_F = 8, RV_FP_TEX_F = 9, RV_FP_HI_F = 10, RV_FP_DECAL_F = 11, RV_FP_TEX2_F = 12,
       RV_FP_TEXCA = 13, RV_FP_TEXCA_F = 14, RV_FP_LMS0 = 15, RV_FP_LMA = 16, RV_FP_LMA2 = 17, RV_FP_LMSA = 18,
       RV_FP_LMMA2 = 19, RV_FP_LM_F = 20, RV_FP_LMA_F = 21, RV_FP_LM2_F = 22, RV_FP_LMA2_F = 23, RV_FP_COUNT = 24 };
enum { RV_MT_NONE = 0, RV_MT_MUL = 1, RV_MT_ADD = 2 };                         /* P1g: unit 1's operation, drawn */
/* P1g (R4, DESIGN.md "P1g as built"): stage 1's combiner as R200_3D programs it (tag 1013's operation, 1019's flag as
 * 0 or 1, 1014's factor as bits, 1039's x2), and which one its GPU holds: gpu, the last one a validation programmed;
 * dirty, unit 1's combiner flag, which a change to one of those tags (RvS1MarksInt, RvS1MarksFactor, RvS1Mark), a
 * validation of another draw type than the last (type) or a frame's start (RvS1Frame) sets; en, unit 1's enable flag,
 * which every setInt(1012) (RvS1MarkEnable), a change of draw type or a frame's start sets; blend, PP_CNTL's
 * TEX_BLEND_1_ENABLE as the last validation left it: set only where stage 1 is programmed, cleared where the enable
 * flag is taken without a textured draw under 1012. A validation drops both flags, programming gpu first when 1012 is
 * on (RvS1Validate) */
typedef struct {
    unsigned long op, blendA;
    UInt32  factor;
    int     x2;
} RvS1;
typedef struct {
    RvS1    gpu;
    int     dirty, en, type, blend;
} RvS1State;
enum { RV_DRAW_NONE = 0, RV_DRAW_COL = 1, RV_DRAW_TEX = 2 };   /* R200_3D's validation types: untextured, textured */

/* ---- P1d: fog as R200_3D does it (read in its code; rv_pure.c) ---- */
enum { RV_FOG_NONE = 0, RV_FOG_EXP = 1, RV_FOG_EXP2 = 2, RV_FOG_ALPHA = 3, RV_FOG_LINEAR = 4 };   /* ATI's internal m */
enum { RV_FOGSET_NOT = 0,                   /* not a fog tag */
       RV_FOGSET_STORED = 1,                /* stored (and the derived terms computed again) */
       RV_FOGSET_SAME = 2,                  /* the tag's own slot already held the value: nothing done (R200_3D) */
       RV_FOGSET_LATCHED = 3 };             /* a standard tag 17-24 after ATI's 1002-1009: ignored */
typedef struct {
    UInt32 m;                               /* tag 1002's slot, ATI's internal mode (RV_FOG_*): what the draws read.
                                             * Tag 17's slot, RAVE's FogMode, is always {0, 3, 4, 1, 2}[m] */
    UInt32 latch;                           /* 1 once one of 1002-1009 stored a value: tags 17-24 ignored from then on */
    float  v[8];                            /* the slots of tags 18-25, each pair's two tags alike: colour a, r, g, b,
                                             * start, end, density, max depth (stored, never read: ATI's too) */
    /* as R200_3D's state validation derives them (r200_fog.md section 3) */
    float  slope, kExp, kExp2;
    UInt32 rgb;                             /* the colour as PP_FOG_COLOR holds it: R << 16 | G << 8 | B, each channel
                                             * trunc(255.996 c); its alpha is never read */
} RvFog;
enum { RV_GF_8888 = 0, RV_GF_1555 = 1, RV_GF_4444 = 2 };                       /* texel formats in VRAM */
#define RV_MAX_LEVELS   12                  /* 2048 x 2048 down to 1 x 1 */
#define RV_MAX_DIM      2048UL
#define RV_COORD_MIN    (-1400.0f)          /* the rasterizer's range with X's 1440 offset, with a margin */
#define RV_COORD_MAX    6700.0f

/* ---- the VRAM arena allocator (one per machine, in the shared block) ------------------------------------------ */
#define RV_PAGE         1024UL
#define RV_ARENA_MAX    (96UL << 20)        /* run 31: VRAM 32-128 MB on the 9600 (64 MB until run 30) */
#define RV_PAGES_MAX    (RV_ARENA_MAX / RV_PAGE)
#define RV_ALLOCS       4096
enum { RV_AK_FREE = 0, RV_AK_BACK = 1, RV_AK_Z = 2, RV_AK_TEX = 3, RV_AK_BMP = 4, RV_AK_RING = 5, RV_AK_VB = 6,
       RV_AK_HEAD = 7 };                        /* a second display's memory, held back (owner 0:0; RvHead below) */

typedef struct {
    UInt32 off, size;                       /* VRAM offset (page aligned) and bytes (a page multiple); size 0: free */
    UInt32 ownerHi, ownerLo;                /* the owning process (its ProcessSerialNumber) */
    UInt32 kind, tag;                       /* RV_AK_*, and the owner's id for it */
} RvAllocRec;

/* Run 31: the arena has a low region (its first lowPages: VRAM 32-64 MB, aperture 0's upper half, the whole arena
 * through run 30) and above it an upper region (to 128 MB, through aperture 1) that nothing may use until it is proven:
 * limitPages is lowPages until then (RvAllocRaise), and no page at or above it is ever handed out. RvAllocGet places
 * bottom-up in the low region, as every build through run 30 placed everything; RvAllocGetIn places within a cap of
 * the caller's, bottom-up or from the top (textures and bitmaps, so that they fill the upper region first and the low
 * region keeps its room for the buffers). freePages counts the free pages below limitPages */
typedef struct {
    UInt32 arenaOff, arenaSize, pages;
    UInt32 freePages, recs, peakPages;
    UInt32 fails, freedDead;
    UInt32 lowPages, limitPages;            /* run 31: the low region's pages; the pages any allocation may use */
    UInt32 peakRecs;                        /* run 31: the most records in use at once */
    UInt8  used[RV_PAGES_MAX / 8];
    RvAllocRec rec[RV_ALLOCS];
} RvAlloc;

/* ---- a second display (2026-12-27; rv_main.c "a second display", rv_pure.c RvHeadOf, RvHoldPlan) -------------------
 * ATI's driver keeps a second display's picture in the second head's half of VRAM, 64 KB up with its cursor's image
 * below it: from 0x02000000 on the PowerBook5,4 and from 0x01000000 on the PowerBook6,7, where the arena begins, and
 * from 64 MB on the 9600, in the arena's upper region. That is so for an extended desktop only: mirrored, CRTC2 shows
 * the main screen's own picture and nothing there is used. Through the build of 2026-12-27 00:20 an extended desktop
 * found at the first load turned 3D off until restart, and one found later was only logged. Now the memory is held
 * back while the display is on: one record of the allocator's (RV_AK_HEAD) that no program can be given */
typedef struct {
    UInt32 on;                              /* 1: CRTC2 is on */
    UInt32 gen;                             /* CRTC2_GEN_CNTL as read, for the log */
    UInt32 at, len;                         /* its picture: the first byte as a VRAM offset, and how many */
    UInt32 pitch, rows, bpp;                /* what its registers say, for the log: pixels a row, rows, bits a pixel (0:
                                             * not said, and then len is the most a display takes) */
} RvHead;
typedef struct { UInt32 lo, hi; } RvSpan;   /* VRAM from lo up to, not including, hi */
#define RV_HOLD_STEP    0x00010000UL        /* held in steps of 64 KB, the driver's own distance below the picture */
#define RV_HOLD_MOST    0x00C00000UL        /* what a display may come to take at the next change of its resolution, where
                                             * there is room for it: 2048 x 1536 in Millions, the most of a single link */
#define RV_HOLD_MOST32  0x00400000UL        /* the same on a card of 32 MB: 1152 x 870 in Millions and a little */
#define RV_HOLD_LEAST   0x00400000UL        /* one free piece of the arena this large must be left beside it */

/* ---- making room for a texture (2026-12-22, for RTCW on a 64 MB card; rv_pure.c RvRoomFind) ------------------------
 * Through AlBook run 55 a texture that found no room waited for the GPU, and this process's least recently used
 * textures went one by one, wherever they lay, until a gap happened to be large enough. Run 37: RTCW lost textures with
 * 3 to 6 MB free, in pieces, and once only textures of the frame being drawn were left, it drew without (white). Now
 * the cheapest run of neighbours goes: textures that lie side by side (free pages between them count), so that one gap
 * opens for sure, weighed by what it costs to bring each one back and how soon that is likely. The weights are the best
 * of those tried on an id-Tech-3-like level (hosttest/evict.c, which holds the old way against this one). */
typedef struct RvRes {                      /* a resident texture or bitmap among its region's */
    struct RvRes *next, *prev;              /* by address, the lowest first */
    UInt32 off, size;                       /* its VRAM offset and bytes; size 0: in no list */
    UInt32 lastUse;                         /* the shared block's frame count when a draw last used it */
    UInt32 useIdle;                         /* gRvIdleCount when a draw that may read it was last sent (Drew); TexQuiet */
    UInt32 lo;                              /* RvRoomFind's own: the first free page of the gap that ends at it */
} RvRes;
typedef struct { RvRes *head, *near; UInt32 n; } RvResList;     /* near: the last one put in (RvResAdd starts there) */
typedef struct {
    RvRes *first;                           /* the run to push out: this one and the n - 1 after it in the list */
    int    n;
    int    busy;                            /* 1: a draw still queued may read one of them: wait for idle first */
    UInt32 cost;                            /* in 1/4096 of a KB brought back */
} RvRoom;
#define RV_ROOM_UNIT    4096UL              /* a KB of a texture used in this frame: needed again in the next */
#define RV_ROOM_LAST    4UL                 /* times that: used in the last frame and not yet in this one, so most likely
                                             * needed before this one ends, when it would push out another in turn */
#define RV_ROOM_WAIT    256UL               /* a wait for the GPU, as KB of upload (0.9 ms at the 290 MB/s measured) */

/* ---- the extra room (2026-12-22): on a card whose arena is its low region alone (64 MB: the PowerBook5,4), the VRAM
 * between the screen's 16 MB of room and the arena, 0x01010000-0x01FFFFFF there, holds textures once the arena has no
 * room for one. The display driver has it in its reach (the first display's half of VRAM, by the device tree; the second
 * display's begins at the arena), and whether it ever writes there was not known. So every free page holds a pattern,
 * one word in each 256 bytes, which is read back at the times rv_main.c ExtLook names, and the textures a program
 * deletes, or still has there as it quits, are compared with their RAM copies: a word someone else changed takes the
 * room out of use until restart, and the log says where. A sleep changes words too (VRAM loses its contents), and the
 * chip loses its registers with them: a loss seen since the pattern was written (rv_main.c ChipLosses, CP_RB_BASE) says
 * a sleep took them. Where that cannot say (the ring not programmed yet), the room's last page, the mark, does: it is
 * never handed out and holds nothing but the pattern. While it is whole there was no long sleep; AlBook run 56's of 8
 * seconds left it whole and changed 27% of the other words, which is why the register comes first. Its own allocator:
 * nothing but textures and bitmaps, and only what the arena could not take */
#define RV_EXT_PAGES_MAX 16384UL
typedef struct {
    SInt32 state;                           /* 0 not yet proven, 1 in use, -1 out of use until restart (why) */
    UInt32 looks, lost;                     /* this boot: times the pattern was read back; times VRAM had lost its contents */
    UInt32 losses;                          /* the ring's losses (RvRing) when the pattern was last written */
    UInt32 lookTick, lookAllocs;            /* the last time: TickCount, and allocs then */
    UInt32 allocs;                          /* textures it has taken this boot */
    UInt32 texWords, texBad;                /* textures as they left: words compared with the RAM copy, and changed ones */
    UInt32 texBadOff, texBadGot, texBadWant;    /* the first of those */
    char   why[260];
    UInt8  armed[RV_EXT_PAGES_MAX / 8];     /* bit: the page holds the pattern (free, not handed out since RvExtArm); the
                                             * bit after the allocator's pages is the mark's */
    RvAlloc a;                              /* the room without the mark */
} RvExtra;
typedef struct {
    UInt32 words, bad;                      /* the pattern's words read back, and those that changed */
    UInt32 first, got, last;                /* the first of these, what it held, and the last */
    UInt32 parts, badParts;                 /* the room's 64 KB parts with pattern in half of them or more; those of them
                                             * with a changed word */
    UInt32 mark;                            /* the mark's words that changed, of its RV_EXT_MARK */
} RvExtSeen;
#define RV_EXT_MARK     (RV_PAGE / 4UL)
enum { RV_EXT_SAME = 0, RV_EXT_LOST = 1, RV_EXT_WRITER = 2 };

/* ---- the ring (fast path F5, R3 step 2; DESIGN.md "R3, step 2"): one per boot, its state in the shared block ------ */
#define RV_RING_DWORDS  65536UL             /* 256 KB of the arena (owner 0:0, RV_AK_RING), aligned to its size */
#define RV_RING_ALIGN   16UL                /* every commit padded to 16 dwords, as Linux pads (radeon_ring_commit) */
#define RV_RING_NOP     0x80808080UL        /* the pad: a PACKET2 in every byte order (CP Test v2's kNop) */
#define RV_RING_COMMIT  512UL               /* written but not committed: committed at the next packet boundary */
#define RV_RING_COMMIT_BACK 2048UL          /* the same with the fence that reads VRAM back (RvHwFence): that fence costs
                                             * 1.3 to 3 us (iBook run 29), so fewer and larger commits */
#define RV_KICK_US      150UL               /* and with that fence, a RAVE call that returns commits what waits only this
                                             * long after the last commit (rv_hw.c RvHwKickSoon) */

/* the AGP link's state (rv_main.c LinkNow), and what it allows the ring (rv_ring.c RvLinkRing; iBook run 29):
 * RV_RINGS_FENCE, a commit's fence is a register read (fast writes on: the FW800's and the AlBook's); RV_RINGS_BACK, it
 * reads the commit's last word back (fast writes off, or soon to be); RV_RINGS_NONE, no ring (nothing measured there) */
enum { RV_LINK_FWON = 1, RV_LINK_FWOFF, RV_LINK_AGPOFF, RV_LINK_NOCAP, RV_LINK_READ, RV_LINK_NOGPU, RV_LINK_SA };
enum { RV_RINGS_NONE = 0, RV_RINGS_FENCE, RV_RINGS_BACK };

typedef struct {
    UInt32 up;                              /* 1: the CP is set up with this ring (brought up and self-tested) */
    UInt32 paused;                          /* 1: its primary queue is off between frames (radeon_do_cp_stop's form) */
    UInt32 notClean;                        /* 1: a stop did not leave it clean: never treated as stopped again */
    UInt32 probes;                          /* frames whose first ring write (SCRATCH_REG0) was read back */
    UInt32 foundScratch;                    /* SCRATCH_REG0 as the first bring-up found it (put back at each park) */
    UInt32 failed;                          /* 1: F5 is off until restart (why says why) */
    UInt32 dry;                             /* a dry run: no CP; RB_RPTR follows RB_WPTR at each commit */
    UInt32 off, dwords;                     /* the ring's VRAM offset and size in dwords (off 0: not allocated) */
    UInt32 cntl;                            /* CP_RB_CNTL as programmed */
    UInt32 w;                               /* where the next dword goes; every packet before it is complete */
    UInt32 committed;                       /* RB_WPTR as last written */
    UInt32 done;                            /* the committed index the CP was last seen to have finished */
    UInt32 lastRing;                        /* the FIFO's owner (fifoOwner) wrote through the ring (1) or MMIO (0) */
    UInt32 users;                           /* contexts (every process's) that have drawn through the ring: the CP
                                             * runs while there are any, and is stopped when the last one goes */
    UInt32 bringUps, stops, frames, lost;   /* this boot: CP bring-ups, stops, frames drawn through the ring, and
                                             * times the CP was found no longer running the ring (a sleep, the ndrv) */
    UInt32 losses, baseSet;                 /* this boot: times the chip had lost its registers since the ring was
                                             * programmed, a sleep's power-off (rv_main.c ChipLosses); 1: CP_RB_BASE
                                             * read back as the ring's when last programmed and not found changed yet */
    UInt32 progBase;                        /* version 14: that base, the GPU address last programmed. The ring may have
                                             * been placed anew since (a second display's memory: rv_main.c HeadHold),
                                             * and CP_RB_BASE keeps the old place until the next bring-up */
    char   why[120];                        /* why F5 is off */
    /* version 4, F8: a frame's end left its swap queued in the ring, the queue on, and nobody has yet seen the CP
     * finish it. Whoever next finds it finished owes its tail (rv_main.c FlightTail): the 2D destination cache seen
     * idle, the HDP read buffer invalidated, and the swap's gate read back after the fact */
    UInt32 flight;
    UInt32 flightBy;                        /* the engine copy (RvInfo.me) that queued it */
    UInt32 flightGate;                      /* 1: it holds a copy to the screen, and the 2D engine must hold after it */
    UInt32 flightSO, flightSP, flightDO, flightDP;  /* SRC_OFFSET, SRC_PITCH, DST_OFFSET, DST_PITCH as the copy set them */
    UInt32 flightHand;                      /* handovers when it was queued: another copy wrote since if they differ */
    UInt32 handovers;                       /* every copy's handovers this boot (rv_hw.c Handover) */
    UInt32 queued, abandoned;               /* this boot: swaps queued (F8); flights abandoned (the CP had stopped
                                             * running the ring by the time anyone looked: a sleep) */
    UInt32 f8Off;                           /* 1: F8 is off until restart (its gate after a copy found the 2D engine
                                             * not as the copy set it; f8Why says what it held): every frame waits */
    char   f8Why[200];
} RvRing;

/* RvCpResume's answers (rv_hw.c): a paused CP back on for a frame */
#define RV_RESUME_OK      0
#define RV_RESUME_PROGRAM 1                 /* the ring's registers did not read back as programmed (both pointers 0) */
#define RV_RESUME_START   2                 /* CP_CSQ_CNTL did not read back with the primary queue on */
#define RV_RESUME_FETCH   3                 /* RB_RPTR moved after the start, with nothing committed: queue off again */
#define RV_RESUME_WATCH_US 25UL             /* how long RB_RPTR must stay where it was after the start */

/* the CP's registers at one moment (rv_hw.c RvCpRead; rv_ring.c judges and decodes them) */
typedef struct {
    UInt32 rbbm, csqCntl, csqMode, csqStat, cpStat, meCntl, rbCntl, rbBase, rbRptr, rbWptr, rbWptrDelay, rbRptrAddr;
    UInt32 umsk;
} RvCpRegs;

/* ---- P1c: the page flip (F10) and the Z mask (F11), one each per boot, in the shared block ---------------------- */
/* The flip: while `on`, CRTC1 shows either the screen (`front`, the GDevice's VRAM) or one context's back buffer
 * (`back`), and CRTC_OFFSET_CNTL holds `cntlOurs` in place of the display driver's `cntlOrig`. Whoever leaves it (the
 * context's deletion, its process's end found by any copy, the engine going off) puts the screen back first: the
 * last frame copied to the screen if the back buffer is shown, CRTC_OFFSET at the screen, CRTC_OFFSET_CNTL as found */
typedef struct {
    UInt32 on;                              /* 1: a context flips the screen */
    UInt32 ctx, by;                         /* its id, and the engine copy (RvInfo.me) of its process */
    UInt32 ownerHi, ownerLo;                /* its process */
    UInt32 front, back;                     /* VRAM offsets: the screen, and the context's back buffer */
    UInt32 pitch, width, height, tiled;     /* both buffers' pitch in bytes, width and rows in pixels, and macro tiling
                                             * (the screen's) */
    UInt32 bpp, type;                       /* the screen's depth, and its 2D datatype (the copy back) */
    UInt32 cntlOrig, cntlOurs;              /* CRTC_OFFSET_CNTL as found, and as the flip programs it */
    UInt32 failed;                          /* 1: no flip until restart (why says why) */
    UInt32 enters, leaves, restores, outside;   /* this boot: flips begun and ended; ends that copied the last frame
                                                 * to the screen; ends because the display was found changed */
    UInt32 flips, latchMaxUs, unseen;       /* this boot: flips made; the longest wait for CRTC_OFFSET to take one; flips
                                             * whose CRTC_OFFSET never read as pending (taken before the first read) */
    char   why[120];
} RvFlip;

/* ---- AlBook run 31: the engine's clocks, forced on while the CP runs the ring (rv_main.c ClkForce) --------------- */
typedef struct {
    UInt32 forced;                          /* 1: a bring-up stored the force bits, and they have not been put back */
    UInt32 by;                              /* that bring-up (S->ring.bringUps then) */
    UInt32 sclk, sclk2;                     /* SCLK_CNTL and SCLK_CNTL2 as it found them: their force bits go back so */
    UInt32 forces, putBacks, guards;        /* this boot: forcings, put-backs, and attempts CLOCK_CNTL_INDEX stopped */
    UInt32 halt;                            /* 1: a store's index moved under it: no more PLL stores this boot */
    UInt32 unwedges;                        /* the unwedge after a stop that was not clean: once a boot */
    UInt32 dcSets;                          /* this boot: bring-ups that found RB2D_DSTCACHE_MODE's bits clear and set
                                             * them (rv_main.c CacheModeSet: Linux's per-resume value) */
    UInt32 dryPll[64];                      /* a dry run's PLL registers (rv_hw.c gRvDryPll); unused with a GPU */
} RvClk;

/* ---- iBook run 19 (2026-12-24): the bus, the host path, the memory controller and the clocks (rv_main.c BusLog), read
 * at the boot's first bring-up and at the first after each loss of the chip's power, against the first ------------- */
#define RV_BUS_N        35                  /* the direct registers (rv_main.c kBusReg: its count is checked there) */
#define RV_BUS_PLL      16                  /* the PLL's (kBusPll), at most 32 (RvBus.pllRead's bits) */
typedef struct {
    UInt32 have;                            /* 1: the first log is in first[] and firstPll[] */
    UInt32 losses;                          /* S->ring.losses at the last log: a new loss logs them again */
    UInt32 logs;                            /* this boot: logs made */
    UInt32 pllRead;                         /* the first log's PLL reads that held (bit i: kBusPll[i]) */
    UInt32 refKHz;                          /* the reference clock, the GPU node's ATY,RefCLK (0: not found) */
    UInt32 first[RV_BUS_N];
    UInt32 firstPll[RV_BUS_PLL];
} RvBus;

/* ---- AlBook run 32 (DIAG32 builds only): what the engine wrote, and the registers at the first re-init --------------
 * rv_hw.c notes every register write the engine makes in 0x1000-0x4FFF, by MMIO or through the ring (WtNote): its last
 * value, whether it was ever written this boot, and whether it was written since the last 3D init (RvSeqInit3D clears
 * that, RvWtFrame). rv_main.c's re-init (ReInit32) compares the registers it reads with them, and keeps the table's
 * registers (rv_w32.h) as the first complete read found them, to restore the ones the engine never writes */
#define RV_WT_FIRST     0x1000UL
#define RV_WT_END       0x5000UL
#define RV_WT_N         4096                /* (RV_WT_END - RV_WT_FIRST) / 4 */
#define RV_W32_MAX      512                 /* tools/gen-w32.py refuses a longer table */
typedef struct {
    UInt32 val[RV_WT_N];                    /* the last value written to each register */
    UInt32 ever[RV_WT_N / 32];              /* bit: written at least once this boot */
    UInt32 since[RV_WT_N / 32];             /* bit: written since the last 3D init */
    UInt32 ref[RV_W32_MAX];                 /* the table's registers at the reference read (refBy) */
    UInt8  refStable[RV_W32_MAX];           /* 1: both reads of that read agreed */
    UInt32 refBy;                           /* the bring-up whose read is the reference; 0: none yet */
    UInt32 reInits, resets, skips, restores;    /* this boot: re-inits begun, resets made, re-inits skipped (the
                                                 * engine was not idle, or the clocks not known forced), registers
                                                 * restored to the reference */
    UInt32 us;                              /* this boot: microseconds the re-inits took (hosttest subtracts them
                                             * from its bounds on a frame's start) */
} RvWt;

/* the PLL access's answers (rv_hw.c RvPllRead, RvPllWrite) */
enum { RV_PLL_OK = 0,                       /* made: CLOCK_CNTL_INDEX ours before and after */
       RV_PLL_IDX = 1,                      /* not made: the index did not read back as stored */
       RV_PLL_MOVED = 2,                    /* the index moved during it: a value read is not used; a word stored may
                                             * have gone to the register it then named */
       RV_PLL_LATE = 3 };                   /* stored with the index ours, but it moved before write enable was off */

/* ---- the shared block: one per boot, system heap, Gestalt 'R3rv' ------------------------------------------------- */
enum { RV_ST_OK = 0, RV_ST_OFF = 1, RV_ST_NOGPU = 2 };

typedef struct {
    UInt32 magic, version, size;
    UInt32 state;                           /* RV_ST_*: OFF after a timeout, for every process until restart */
    UInt32 dryRun;                          /* 1: registers and VRAM are simulated in RAM (QEMU) */
    UInt32 mmio;                            /* BAR2's logical address, or the simulated register file */
    UInt32 vram, vramSize;                  /* BAR0's logical address and size, or the simulated VRAM */
    UInt32 device, revision;
    UInt32 frames;                          /* frames rendered, every process */
    UInt32 ctxSerial;
    UInt32 gpuOwner;                        /* the context whose state the GPU holds (0: nobody) */
    UInt32 fifoOwner;                       /* the engine copy (RvInfo.me) that wrote to the FIFO last: a write by
                                             * another copy (RAVE loads one per process) voids this one's credits */
    UInt32 timeouts, processes;
    char   why[120];                        /* why the engine is OFF or has no GPU */
    RvRing ring;                            /* version 3 */
    /* version 5 (P1c) */
    RvFlip flip;
    UInt32 zmOwner, zmOwnerHi, zmOwnerLo;   /* the context (and its process) whose Z buffer the Z mask RAM serves (F11:
                                             * one at a time, as Gallium's HyperZ access); 0: nobody */
    UInt32 zmBw;                            /* 1: the GPU's ZB_BW_CNTL may hold the owner's compression, so a context
                                             * that is not the owner writes it 0 before it draws (Bind) */
    UInt32 zmClears;                        /* this boot: Z mask clears sent */
    /* version 6 (P2c.4) */
    UInt32 polyMaybe;                       /* 1: the GPU's polygon offset enable may be on (an OpenGL context sent it
                                             * on, and nothing has written it 0 since: RvSeqInit3D or a draw without),
                                             * so a context that takes the GPU over must write it (HwForget). 0: it is
                                             * off, and RAVE's contexts send exactly what they sent before P2c.4 */
    /* version 7 (P2d) */
    UInt32 p2dMaybe;                        /* RV_P2D_*: SU_CULL_MODE, GA_COLOR_CONTROL or RB3D_DITHER_CTL may not hold
                                             * the 3D init's value (an OpenGL context sent another, and nothing has
                                             * written the init's since), so a context that takes the GPU over writes
                                             * them (HwForget), as polyMaybe does polygon offset's enable */
    SInt32 vbTest;                          /* the vertex buffers' self-test this boot: 0 not yet, 1 passed, -1 failed */
    UInt32 vbFaceFlip;                      /* 1: SU_CULL_MODE's front face is the other way round from RvGlCull's
                                             * reading. RV_FACE_FLIP from the start (SharedGet); a self-test that
                                             * passed sets what its culled triangle showed. Without the ring there is
                                             * no self-test, so there the start's value is the one drawn with */
    /* version 8 (run 31): the arena's upper region, VRAM kArenaOff + kArenaLow up to upperTop (rv_main.c) */
    UInt32 upperTop;                        /* where it would end; 0: there is none (the card, its apertures or a check
                                             * at startup said so: upperWhy) */
    SInt32 upperState;                      /* 0 not yet probed, 1 proven (the allocator's limit raised to it), -1 the
                                             * probe failed (upperWhy): the arena stays at its low region until restart */
    UInt32 upperBy;                         /* the process that probed it (the low word of its serial number) */
    char   upperWhy[200];
    RvAlloc alloc;
    /* version 9 (the AlBook port): VRAM's GPU address, MC_FB_LOCATION's start as GpuCheck found it. 0 on the MDD,
     * where every VRAM offset was its own GPU address; 0xB8000000 on the PowerBook5,4. Every process copies it into
     * gRvFbBase (rv_seq.c), which the emitters add to each VRAM offset they give the GPU */
    UInt32 fbBase;
    /* version 10 (AlBook run 31) */
    RvClk  clk;
    /* version 11 (2026-12-22) */
    UInt32 extLo, extTop;                   /* the extra room's VRAM as GpuCheck found it free; both 0: there is none */
    RvExtra *ext;                           /* its state and allocator (a system heap block of its own); NULL: none */
    /* version 12 (2026-12-23, the iBook): the layout, as GpuCheck chose it from CONFIG_MEMSIZE (rv_main.c LayoutChoose).
     * Every VRAM offset of the arena, its regions, the extra room and the checks against the screen follows these */
    UInt32 arenaOff;                        /* the arena's first byte, a VRAM offset: 32 MB, or 16 MB on a 32 MB card */
    UInt32 arenaLow;                        /* its low region's size: 32 MB, or 16 MB on a 32 MB card */
    UInt32 screenRoom;                      /* kept free above the screen's start, and a second display's: 16 MB, or 4 MB
                                             * on a 32 MB card */
    /* version 13 (2026-12-24, iBook run 19): the bus, memory controller and clocks at the first bring-up (BusLog) */
    RvBus  bus;
    /* version 14 (2026-12-27): a second display (rv_main.c "a second display") */
    UInt32 holdOff, holdSize;               /* the memory of the arena held back for it now (its RV_AK_HEAD record); 0, 0:
                                             * none */
    UInt32 holds;                           /* this boot: times memory was held back, or the held piece was moved */
    UInt32 headStops;                       /* this boot: times a game was stopped because a display came on over it */
    UInt32 headOff;                         /* 1: state is OFF for that alone: 3D comes back when every program that had
                                             * memory of the engine's has quit or deleted it (HeadBack), without a restart */
    RvHead headNoted;                       /* the picture the log last described (HeadNote: each one once) */
#if RV_DIAG32
    /* AlBook run 32's diagnostic build only, at the end: the same version. SharedGet's size check keeps a DIAG32 copy
     * and another build from sharing one block (the size differs), as it did for every version before */
    RvWt   wt;
#endif
} RvShared;

/* what a pixel of a triangle does to the buffers, as the fill probe prices it (hardware run 7: about 1 ms a 1024x768
 * screen for each read or write of a buffer): the colour written (COPY: blending off) or read and written (BLEND); the
 * depth buffer untouched, read (ZT: tested, not written) or read and written (ZW) */
enum { RV_PX_COPY = 0, RV_PX_COPY_ZT = 1, RV_PX_COPY_ZW = 2, RV_PX_BLEND = 3, RV_PX_BLEND_ZT = 4, RV_PX_BLEND_ZW = 5,
       RV_PX_CLASSES = 6 };

/* F7: what a context knows of its two buffers since their last clears (rv_pure.c RvClear*). A buffer is "as cleared"
 * only inside the frame its clear was sent in, until any triangle of the context is sent */
enum { RV_CLR_COLOR = 0, RV_CLR_DEPTH = 1 };
typedef struct {
    UInt32 frame[2];                        /* the frame (RvCtx.frames, from 1) whose clear the buffer still holds; 0: none */
    UInt32 value[2][4];                     /* what it was cleared to: the colour's r, g, b, a bits; the depth's bits */
} RvClearMem;

/* F9 (DESIGN.md "F9"): what a context remembers of the depth-writing draws of its frame that can be repeated. A draw
 * is remembered only when, after it, the depth buffer is at or nearer than every one of its fragments: it wrote under
 * LESS or LEQUAL (each fragment either wrote its depth or failed against a nearer one, and later ones only move the
 * buffer nearer, so this holds even where the draw covers a pixel twice; ALWAYS does not: the last fragment wins), and
 * no pixel of it can be discarded. The memory holds while every depth write since moves the buffer only nearer (LESS,
 * LEQUAL, EQUAL, NEVER). A later draw with the same vertices (bit for bit; the same count, vertex mode, layout,
 * leanness and vertex call, so the chip sets up the same triangles the same way) under LESS, LEQUAL or EQUAL then
 * passes only where the buffer holds exactly its fragment's depth, so its depth write could only write what is there.
 * Both rings: the oldest draw goes first. */
#define RV_ZR_DRAWS     64
#define RV_ZR_VERTS     1024
enum { RV_ZR_KEEP = 0, RV_ZR_ENTER = 1, RV_ZR_RESET = 2 };
typedef struct {
    UInt32 n, mode, lay, lean;              /* its vertices, RAVE's vertex mode, the layout and leanness it went in */
    UInt32 stride;                          /* the vertex call's (TQAVGouraud or TQAVTexture): which path it took */
    UInt32 hash;                            /* of its positions (RvZRepHash): most draws are told apart by this alone */
    UInt32 at;                              /* its first vertex's place in pos */
} RvZRepDraw;
typedef struct {
    UInt32 first, count;                    /* the oldest remembered draw in d, and how many */
    UInt32 vFirst, vCount;                  /* the oldest remembered vertex in pos, and how many */
    UInt32 next;                            /* the draw after the last one found: UT repeats a surface's draws in order */
    RvZRepDraw d[RV_ZR_DRAWS];
    UInt32 pos[RV_ZR_VERTS][4];             /* x, y, z, invW, as their bits */
} RvZRep;

/* what the 'R3in' gestalt points to (R3xx RAVE Test reads it) */
#define RV_INFO_VER 11UL
typedef struct {
    UInt32 version;                         /* RV_INFO_VER: 3 added texWrites and texWaits; 4 the ring's counts; 5 the
                                             * blend, clear and pixel counts; 6 the queued swaps (F8) */
    RvShared *shared;
    UInt32 features;                        /* the prefs' fast paths, as read at load and at each context creation */
    UInt32 dryRun;
    /* this process's counters since it loaded the engine */
    UInt32 draws, vertices, triangles, dwords, polls, stalls, dropped, uploads, uploadKB, evictions, frames;
    UInt32 timeouts;
    UInt32 me;                              /* this engine copy's number (S->processes when it loaded) */
    char   build[48];                       /* RV_VER and the build's date and time: the test names the engine it ran */
    /* version 3: resident textures replaced or freed (ATI[2], a colour table, a deletion), and how many of those first
     * waited for idle (TexQuiet waits only when a draw that may read the texture went since the engine was last idle) */
    UInt32 texWrites, texWaits;
    /* version 4: this process's frames drawn through the ring, the ring's dwords (packets and pads) and commits */
    UInt32 ringFrames, ringDwords, ringCommits;
    /* version 5, this process's: triangles put to the GPU under a blend word with blending off (RB3D_BLENDCNTL 0,
     * fast path F6) and with it on; clears sent, by buffer, and clears not sent because the buffer was as its last
     * clear left it (F7); and the pixels of every triangle put to the GPU (RvTriArea: its area, no more than the part
     * of its bounding box inside the context; hidden pixels count too), a 64-bit count for each RV_PX_* class */
    UInt32 trisCopy, trisBlend;
    UInt32 clearsColor, clearsDepth, clearsSkipped;
    UInt32 pxHi[RV_PX_CLASSES], pxLo[RV_PX_CLASSES];
    /* version 6, this process's (F8): frames whose swap was queued and not waited for; flights whose tail this copy
     * did (it found the CP done); of those, gates read back after the fact and found as the copy set them, and gates
     * not read because another copy had written since; flights abandoned (the CP no longer ran the ring); and frames
     * that could have been queued but waited, by reason (an application's RenderCompletion method, a QD Accel that
     * does not step aside, F8 gone off this boot); gates read after a queued copy and found NOT as it set them (F8
     * then goes off: RvRing.f8Off); and the same reading made where the CPU waited for the copy (Swap without F8, after
     * RvFinish2D), found as the copy set the 2D engine and not: whether the gate after a queued copy can judge on
     * this card (review 4) */
    UInt32 queued, settled, gateAfter, gateSkipped, abandoned;
    UInt32 waitedNotice, waitedQd, waitedOff;
    UInt32 gateDiffer, gateWaitSame, gateWaitDiffer;
    /* version 7, this process's: draws whose depth write F9 left out (each repeated a remembered draw); QASync calls,
     * and of those, the calls that found a queued swap still in flight (F8) */
    UInt32 zSkipped;
    UInt32 syncs, syncFlights;
    /* version 8 (P1b), this process's: triangles drawn with two texture units (UT's one pass: layout L) */
    UInt32 trisTwo;
    /* version 9 (P1c), this process's: frames shown by a flip (F10), and of those the ones whose CRTC_OFFSET was waited
     * for (MMIO, or the next frame's start) and the longest such wait; flips begun and ended, and ends that copied the
     * last frame back to the screen; depth clears made by the Z mask (F11), and depth clears drawn as a quad while
     * this context held the Z mask (its compression on) */
    UInt32 flips, flipWaits, flipWaitMaxUs;
    UInt32 flipEnters, flipLeaves, flipRestores;
    UInt32 clearsZMask, clearsZQuadHz;
    /* version 10 (P1f), this process's late drawing (DESIGN.md "P1f" 2): triangles held for later, and of those drawn
     * from a list; lists drawn, by cause (RV_DEFER_END, _FLUSH, _SYNC, _DELETE); triangles dropped (no frame open, a
     * RenderAbort, the context deleted); triangles drawn at once because the list could not grow; state snapshots */
    UInt32 deferHeld, deferDrawn;
    UInt32 deferLists[4];
    UInt32 deferDropped, deferNow, deferSnaps;
    /* version 11 (P1g), this process's (DESIGN.md "P1g"): draws whose colour 0 carried R1's packed alpha (A8) and its
     * texel alpha alone (ONEA); bitmaps drawn under R2's rule; two-unit draws through R3's add; lists drawn with a GPU
     * stage 1 that differed from a held two-unit triangle's own (R4); textures and bitmaps stored at 16 bits by R5;
     * draws whose texel kill took a colour table's transparent texels (R6) */
    UInt32 drawsA8, drawsOneA, bmpRule, drawsAdd, listsS1, tex16, drawsClKill;
} RvInfo;
enum { RV_DEFER_END = 0, RV_DEFER_FLUSH = 1, RV_DEFER_SYNC = 2, RV_DEFER_DELETE = 3 };

/* P1f: a held triangle's sort key, as R200_3D's (func_24D50): the average depth ((z0 + z1) + z2) x 0.3333f, the
 * largest z, the record's index. Sorted by RvDeferSort and walked from the last: the farthest first */
typedef struct { float avg, max; UInt32 idx; } RvDeferKey;

/* ---- rv_fmt.c (and on the Mac, memset and memcpy: the engine links with -nostdlib) -------------------------------- */
#include <stdarg.h>
#include <string.h>
int  RvStrLen(const char *s);
int  RvVFmt(char *o, int cap, const char *f, va_list ap);
int  RvFmt(char *o, int cap, const char *f, ...);

/* ---- rv_pure.c --------------------------------------------------------------------------------------------------- */
int     RvLayDwords(int lay, int lean);
UInt32  RvZBits(float z);
UInt32  RvPackColor(float r, float g, float b, float a);
int     RvVertexOK(float x, float y);
UInt32 *RvPutG(UInt32 *d, const RvVG *v, int lean);
UInt32 *RvPutT(UInt32 *d, const RvVT *v, unsigned long op, int lean);
UInt32 *RvPutH(UInt32 *d, const RvVT *v, unsigned long op, int lean);
UInt32 *RvPutL(UInt32 *d, const RvVT *v, unsigned long op, int lean);
void    RvUnit1(const RvVT *v, float *s, float *t);
int     RvTexW(const RvVT *v, int base, RvVT *o);
UInt32 *RvPutTexW(UInt32 *d, int base, int lean, unsigned long op, const RvVT *v, int w);
int     RvMtMultiply(unsigned long op);
int     RvMtKind(unsigned long op, int add);                                    /* P1g R3: RV_MT_* */
int     RvFpLm(int s0x2, int kind, int s1x2);                                   /* P1g: the two-unit program */
int     RvLayFog(int lay);
int     RvLayBase(int lay);
int     RvFpFog(int fp);
int     RvFpHasFog(int fp);
/* P1d: gestalt 1000's decision; the scaled present; fog */
int     RvG1000(int haveResp, int devOurs, int haveOwner);
int     RvDevInVram(UInt32 base, UInt32 vram, UInt32 size, int strict);
UInt32  RvScaleClamp(unsigned long v, UInt32 limit);
int     RvScaleSource(int hasMod, long l, long r, long t, long b, int w, int h, int out[4]);
void    RvScaleQuad(const int src[4], const int dst[4], int w, int h, float q[4][4]);
void    RvFogInit(RvFog *f);
int     RvFogSetInt(RvFog *f, unsigned long tag, unsigned long v);
int     RvFogSetFloat(RvFog *f, unsigned long tag, float v);
int     RvFogGetInt(const RvFog *f, unsigned long tag, unsigned long *v);
int     RvFogGetFloat(const RvFog *f, unsigned long tag, float *v);
float   RvFogExp(UInt32 i);
UInt32  RvFogTrunc(float v);
float   RvFogFactor(const RvFog *f, float invW, float a);
UInt32  RvFogVertex(const RvFog *f, float invW, float a);
void    RvFogColor(const RvFog *f, float *rgb);
UInt32  RvFloat24(float v);
UInt32 *RvPutQuadG(UInt32 *d, float x0, float y0, float x1, float y1, float z, const RvVG *col, int lean);
/* P2b: ATI's OpenGL renderer's vertices and state (OPENGL.md "P2b as designed") */
int     RvGlEnv(unsigned long env, unsigned long combine, unsigned long base, unsigned long *op, int *rule);
void    RvGlVertex(const UInt8 *glv, int textured, int rule, int persp, int two, RvGlVx *out);
void    RvGlFlat(RvGlVx *dst, const RvGlVx *src, int two);
/* P2c.1: perspective-correct colour and fog (OPENGL.md "P2c as designed") */
int     RvGlInvW(float invW);
UInt32 *RvGlPut(UInt32 *q, int lay, int lean, unsigned long op, const RvGlVx *v);
int     RvGlCull(const RvVT *a, const RvVT *b, const RvVT *d, unsigned long front, unsigned long cull);
UInt32  RvGlFogDword(float f);
int     RvGlScissor(const long tag[4], int w, int h, int r[4]);
UInt32  RvGlTexFilter(unsigned long magF, unsigned long minF, unsigned long wrapS, unsigned long wrapT, int levels);
/* P2c.4: OpenGL's second texture unit, polygon offset and the census (OPENGL.md "Phase 2 resumed") */
int     RvFpFogL(int fp);
int     RvGlMt(unsigned long env, unsigned long combine, const unsigned long cw[14], float scaleRGB, float scaleA,
               unsigned long base, int *x2);
int     RvPolyOffset(float factor, float units, int zbits, UInt32 out[4]);
typedef struct {
    int           entry, textured, unit1, two, persp, blendOn, alphaOn, offsetFill;
    unsigned long env[2], combine[2], base[2], fog, blendSrc, blendDst, depthFn, cull;
} RvGlCenIn;
void    RvGlCenKey(const RvGlCenIn *in, UInt32 k[2]);
int     RvGlCenEnv(unsigned long env, unsigned long combine);
int     RvGlCenBase(unsigned long base);
int     RvFlat2DG(const RvVG *v, unsigned long n);
int     RvFlat2DT(const RvVT *v, unsigned long n);
UInt32  RvGLFactor(unsigned long glEnum, int *known);
UInt32  RvBlendCntl(unsigned long blend, unsigned long glSrc, unsigned long glDst, int ati2x, int *srcAlpha);
int     RvBlendIsCopy(UInt32 blendcntl, int alphaOne);
int     RvAlphaOne(int fp, int vertexOpaque, int texOpaque);
/* P1f (DESIGN.md "P1f"): ATI's per-primitive blending and late drawing, and its ZSortedHint */
int     RvAlphaAti(float a);
int     RvTexNeedsBlend(int pixelType, int transparent0, unsigned long op, int mtOn, int clKill);
/* P1g (DESIGN.md "P1g"): op None's packed alpha, R200_3D's "texture has alpha", its texel kill */
float   RvAlphaA8(float a);
int     RvTexAlphaAti(int pixelType, int texelsMayHaveAlpha);
int     RvTexKillAti(int pixelType, int gf, int texelsMayHaveAlpha, unsigned long op0, int mtOn, int clKill);
int     RvS1Same(const RvS1 *a, const RvS1 *b);
void    RvS1Init(RvS1State *s, const RvS1 *k);
void    RvS1Mark(RvS1State *s);
void    RvS1MarkEnable(RvS1State *s);
void    RvS1Frame(RvS1State *s);
int     RvS1MarksInt(const RvS1 *k, unsigned long tag, unsigned long v);
int     RvS1MarksFactor(const RvS1 *k, float v);
void    RvS1Validate(RvS1State *s, const RvS1 *k, int mtOn, int type);
int     RvFpBmp(int fp, int ctxAlpha, int kill);
unsigned long RvOpAti(unsigned long op);
int     RvAtiNeedsBlend(int glBlend, int texNeeds, int anyAlphaLow, int textured, int alphaFog);
void    RvDeferKeyOf(RvDeferKey *k, float z0, float z1, float z2, UInt32 idx);
int     RvDeferCmp(const RvDeferKey *a, const RvDeferKey *b);
void    RvDeferSort(RvDeferKey *k, UInt32 n);
int     RvHintSet(int *hint, unsigned long *slot29, unsigned long *slot1000, unsigned long tag, unsigned long v);
int     RvTexOpaque(int pixelType, int transparent0);
int     RvAlphaIsOne(float a, int lean);
int     RvOpaqueG(const RvVG *v, unsigned long n, int lean);
int     RvOpaqueT(const RvVT *v, unsigned long n, int lean);
int     RvPxClass(UInt32 blendcntl, UInt32 zcntl);
float   RvTriArea(float x0, float y0, float x1, float y1, float x2, float y2, float w, float h);
void    RvClearDrew(RvClearMem *m);
void    RvClearDone(RvClearMem *m, UInt32 frame, int which, const UInt32 *value);
int     RvClearSkip(const RvClearMem *m, UInt32 frame, int inFrame, int which, const UInt32 *value);
/* P1c (DESIGN.md "P1c"): the flip's and the Z mask's arithmetic */
UInt32  RvFlipCntl(UInt32 found, int vsync);
int     RvFlipShown(UInt32 crtcOffset, UInt32 front, UInt32 back);
enum { RV_FLIPFIT_OK = 0, RV_FLIPFIT_SIZE, RV_FLIPFIT_DEPTH, RV_FLIPFIT_SINGLE, RV_FLIPFIT_CLIP, RV_FLIPFIT_PITCH,
       RV_FLIPFIT_COUNT };
int     RvFlipFits(int ctxL, int ctxT, int ctxR, int ctxB, int scrL, int scrT, int scrR, int scrB, int ctxBpp,
                   int scrBpp, int dbl, int clip, UInt32 rowBytes, int tiled);
UInt32  RvZMaskPitch(UInt32 pitchPx);
UInt32  RvZMaskDwords(UInt32 pitchPx, UInt32 h);
UInt32  RvZClearValue(float depth);
UInt32  RvZBwCntl(int inUse, UInt32 zcntl);
UInt32  RvZCntl(unsigned long zfunc, int hasZ, int write, UInt32 *zs);
UInt32  RvAlphaFunc(unsigned long func, float ref, int forceGreater0);
UInt32  RvAlphaFuncAti(unsigned long func, float ref, int forceGreater0, int on);
int     RvAlphaPassesOne(UInt32 alphaFunc);
void    RvZRepReset(RvZRep *r);
int     RvZRepClass(UInt32 zcntl, UInt32 zs, int noDiscard);
int     RvZRepCanSkip(UInt32 zcntl, UInt32 zs);
UInt32  RvZRepHash(const void *v, UInt32 stride, UInt32 n);
int     RvZRepFind(RvZRep *r, const void *v, UInt32 stride, UInt32 n, UInt32 mode, int lay, int lean);
void    RvZRepAdd(RvZRep *r, const void *v, UInt32 stride, UInt32 n, UInt32 mode, int lay, int lean);
UInt32  RvChannelMask(unsigned long raveMask);
UInt32  RvTexFilter0(unsigned long filter, unsigned long wrapU, unsigned long wrapV, int rect, int levels);
UInt32  RvTexFilter1(unsigned long minF, unsigned long magF, unsigned long wrapU, unsigned long wrapV, int rect);
UInt32  RvTexFormat0(UInt32 w, UInt32 h, int levels, int pitchEn);
UInt32  RvTexFormat1(int gf);
UInt32  RvAlign(UInt32 v, UInt32 a);
UInt32  RvLog2(UInt32 v);
int     RvIsPow2(UInt32 v);
int     RvTexGpuFormat(int pixelType, UInt32 *bpp);
int     RvTexGpuFormatCL(int pixelType, int cl16, UInt32 *bpp);
int     RvTexGpuFormatAti(int pixelType, int cl16, int c16, UInt32 *bpp);     /* P1g R5 */
int     RvTexLayout(UInt32 w, UInt32 h, UInt32 bpp, int levels, UInt32 *levelOff, UInt32 *pitch0, UInt32 *size);
UInt32  RvTexelARGB(int pixelType, const UInt8 *row, UInt32 x, const UInt32 *clut, int transparent0);
void    RvTexConvertLevel(int pixelType, const UInt8 *src, long srcRowBytes, UInt32 w, UInt32 h, int flip,
                          const UInt32 *clut, int transparent0, int gf, UInt8 *dst, UInt32 dstPitch);
int     RvTexFlip(int rect, unsigned long flags);

void    RvAllocInit(RvAlloc *a, UInt32 arenaOff, UInt32 arenaSize);
int     RvAllocSetLow(RvAlloc *a, UInt32 lowBytes);
int     RvAllocRaise(RvAlloc *a);
UInt32  RvAllocGet(RvAlloc *a, UInt32 bytes, UInt32 align, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag);
UInt32  RvAllocGetIn(RvAlloc *a, UInt32 bytes, UInt32 align, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag,
                     UInt32 capPages, int fromTop);
int     RvAllocFree(RvAlloc *a, UInt32 off);
int     RvAllocFreeOwner(RvAlloc *a, UInt32 ownerHi, UInt32 ownerLo);
UInt32  RvAllocFreeBytes(const RvAlloc *a);
UInt32  RvAllocFreeBelow(const RvAlloc *a, UInt32 capPages);
int     RvAllocCheck(const RvAlloc *a);
UInt32  RvAllocAt(RvAlloc *a, UInt32 off, UInt32 bytes, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag);
void    RvHeadOf(RvHead *h, UInt32 gen, UInt32 base, UInt32 off, UInt32 pitch, UInt32 vtd, UInt32 fbBase, UInt32 most);
int     RvHoldPlan(UInt32 lo, UInt32 hi, const RvSpan *busy, int n, UInt32 least, RvSpan *hold);
RvSpan  RvHeadBusy(const RvHead *h, UInt32 most);
void    RvResAdd(RvResList *l, RvRes *r);
void    RvResDrop(RvResList *l, RvRes *r);
int     RvRoomFind(const RvAlloc *a, const RvResList *l, UInt32 bytes, UInt32 capPages, UInt32 frame, UInt32 idle,
                   const RvRes *keep, RvRoom *out);
UInt32  RvExtOff(const RvExtra *x, UInt32 block);
UInt32  RvExtWord(UInt32 off);
void    RvExtArm(RvExtra *x, volatile UInt8 *vram);
void    RvExtTaken(RvExtra *x, UInt32 off, UInt32 bytes);
void    RvExtLook(const RvExtra *x, const volatile UInt8 *vram, RvExtSeen *o);
int     RvExtVerdict(const RvExtSeen *o, UInt32 texBad, int gone);

#define RV_ROW_MAX      8192UL              /* the longest row of a screen the engine draws to, in bytes */
/* the screen a swap goes to, as the registers and its pixmap say it (rv_main.c SurfDerive); RvSurfWhy judges it */
typedef struct {
    UInt32 base, rowBytes;                  /* the pixmap's */
    int    bpp, height;
    UInt32 vram, vramSize;                  /* the card's VRAM at the CPU's addresses */
    UInt32 off;                             /* the screen's VRAM offset: base - vram */
    UInt32 scan, crtcTile;                  /* CRTC1's picture (a VRAM offset) and its MACRO_TILE_EN */
    int    flipped;                         /* 1: a context flips this screen, and CRTC1 shows its back buffer now */
    RvHead head;                            /* CRTC2's picture, and its MACRO_TILE_EN */
    UInt32 crtc2Tile;
    int    sn;                              /* the surface that starts at the screen (-1: none), its bounds and info */
    UInt32 slo, shi, sinfo;
    UInt32 aper;                            /* CONFIG_APER_SIZE: a screen from there up (a second display's on the 9600:
                                             * VRAM 0x04010000) is written through aperture 1, whose swap bits are the
                                             * surface's 22-23; below it aperture 0's, 20-21 */
    UInt32 mcfb, fbBase;                    /* MC_FB_LOCATION now; VRAM's GPU address as the engine started with it */
} RvSurfIn;
UInt32 RvSurfSwap(UInt32 info, UInt32 off, UInt32 aper);
const char *RvSurfWhy(const RvSurfIn *in, int *crtc);

typedef struct { short top, left, bottom, right; } RvRect;  /* the layout of a QuickDraw Rect */
#define RV_MAX_RECTS  512
int     RvRegionRects(const short *p, long nShorts, RvRect *out, int max);
int     RvSect(const RvRect *a, const RvRect *b, RvRect *out);

/* ---- rv_ring.c: what goes in the ring, and the CP's registers judged and decoded ------------------------------- */
typedef struct {
    volatile UInt32 *base;                  /* the ring's dword 0 as the CPU addresses it (VRAM; RAM on the host) */
    UInt32 size;                            /* dwords: a power of two */
    UInt32 w;                               /* the next dword's index */
    UInt32 vf;                              /* VAP_VF_CNTL, held for the vertices that follow it */
    int    held;
} RvRingW;

UInt32 RvPkt0(UInt32 reg, UInt32 n);
UInt32 RvPkt3(UInt32 op, UInt32 body);
UInt32 RvRingFree(UInt32 rptr, UInt32 w, UInt32 size);
UInt32 RvRingPadLen(UInt32 w);
UInt32 RvRingL2(UInt32 dwords);
UInt32 RvRingDwords(UInt32 bufL2);
UInt32 RvRingCntl(UInt32 bufL2, UInt32 blkL2, UInt32 maxFetch);
UInt32 RvRingLE(UInt32 v);
void   RvRingPut(RvRingW *r, UInt32 v);
UInt32 RvRingPad(RvRingW *r);
UInt32 RvRingMark(UInt32 n);
UInt32 RvRingPadMark(RvRingW *r, UInt32 mark);
int    RvLinkRing(int link);
int    RvRingOut(RvRingW *r, UInt32 reg, UInt32 v);
int    RvRingVerts(RvRingW *r, const UInt32 *w, UInt32 n);
int    RvRingPkt3(RvRingW *r, UInt32 op, const UInt32 *body, UInt32 n);
const char *RvCpInUse(const RvCpRegs *s);
int    RvCpQuiet(const RvCpRegs *s);
const char *RvCpNotOurs(const RvCpRegs *s, const RvRing *g, UInt32 gpuAddr);
const char *RvCpRunsOurs(const RvCpRegs *s, const RvRing *g, UInt32 gpuAddr);
const char *RvCpLeftovers(const RvCpRegs *s);
int    RvUcodeDiff(UInt32 got[][2], const UInt32 want[][2], int n, int *firstBad, int *zeros);
void   RvDecodeCSQCntl(UInt32 v, char *o, int max);
void   RvDecodeCSQMode(UInt32 v, char *o, int max);
void   RvDecodeCSQStat(UInt32 v, char *o, int max);
void   RvDecodeCPStat(UInt32 v, char *o, int max);
void   RvDecodeMECntl(UInt32 v, char *o, int max);
void   RvDecodeRBCntl(UInt32 v, char *o, int max);
/* AlBook run 31: the clock-gating registers, decoded (rv_ring.c), and the PLL access (rv_hw.c) */
void   RvDecodeSclk(UInt32 v, char *o, int max);
void   RvDecodeSclk2(UInt32 v, char *o, int max);
void   RvDecodePllIndex(UInt32 v, char *o, int max);
void   RvDecodeDstCacheMode(UInt32 v, char *o, int max);
/* AlBook run 32: the re-init's lines (rv_ring.c) */
void   RvDecodeMCStatus(UInt32 v, char *o, int max);
/* iBook run 19: BusLog's registers (rv_ring.c) */
void   RvDecodeBusCntl(UInt32 v, char *o, int max);
void   RvDecodeBusCntl1(UInt32 v, char *o, int max);
void   RvDecodeHostPath(UInt32 v, char *o, int max);
void   RvDecodeMemCntl(UInt32 v, char *o, int max);
void   RvDecodeMclkCntl(UInt32 v, char *o, int max);
void   RvDecodeMclkMisc(UInt32 v, char *o, int max);
void   RvDecodeSpllCntl(UInt32 v, char *o, int max);
void   RvDecodeSpllRefFb(UInt32 v, UInt32 refKHz, UInt32 sclkSel, UInt32 mclkSel, char *o, int max);
void   RvDecodePipeConfig(UInt32 v, char *o, int max);
void   RvDecodeISync(UInt32 v, char *o, int max);
/* and its table's registers that say a state (run 32's review) */
void   RvDecodeDC2D(UInt32 v, char *o, int max);       /* DSTCACHE_CTLSTAT, RB2D_DSTCACHE_CTLSTAT */
void   RvDecodeDC3D(UInt32 v, char *o, int max);       /* RB3D_DSTCACHE_CTLSTAT */
void   RvDecodeZC(UInt32 v, char *o, int max);         /* ZB_ZCACHE_CTLSTAT */
void   RvDecodeVapStatus(UInt32 v, char *o, int max);  /* VAP_CNTL_STATUS */
void   RvDecodePvsIndex(UInt32 v, char *o, int max);   /* VAP_PVS_VECTOR_INDX_REG */
void   RvDecodeHizIndex(UInt32 v, char *o, int max);   /* ZB_HIZ_WRINDEX, ZB_HIZ_RDINDEX */
UInt32 RvPllIndex(void);
UInt32 RvPllIndexPut(UInt32 idx);               /* returns the index as it reads after the put-back */
int    RvPllRead(UInt32 reg, UInt32 *v, UInt32 *idx);
int    RvPllWrite(UInt32 reg, UInt32 v, UInt32 *idx);
extern volatile UInt32 *gRvDryPll;

/* The AlBook port, a dry run's check of the ring (rv_hw.c Commit runs RvRingAudit on what each commit put there; rv_main.c
 * logs it): every GPU address the packets carry must be in [lo, hi], VRAM's GPU addresses, and (2026-12-27) outside
 * [xlo, xhi), the memory held back for a second display */
typedef struct {
    UInt32 lo, hi;                          /* VRAM's first and last GPU address (S->fbBase, + S->vramSize - 1) */
    UInt32 xlo, xhi;                        /* the held memory's first GPU address and the one after its last; 0, 0: none */
    UInt32 commits, checked, bad;           /* commits walked; addresses checked; addresses outside [lo, hi] */
    UInt32 badReg, badVal;                  /* the first bad one: its register (0x10000 | opcode for a PACKET3), value */
    UInt32 broken, brokenAt;                /* walks stopped by a packet that runs past its commit's end; the first's index */
    UInt32 logged;                          /* rv_main.c: the bad and broken counts last logged (bad << 16 | broken) */
} RvAudit;
int    RvRingAudit(const volatile UInt32 *base, UInt32 size, UInt32 from, UInt32 to, RvAudit *a);
extern RvAudit gRvAudit;                    /* rv_hw.c: this process's (a dry run's only) */
#if RV_DIAG32
/* AlBook run 32: the write record (RvWt above; rv_hw.c WtNote in WR and Out). RvWtFrame clears the "since" bits (the
 * 3D init calls it first); RvWtQuiet(1) keeps the re-init's put-back out of the record, until RvWtQuiet(0) */
extern RvWt *gRvWT;
void   RvWtFrame(void);
void   RvWtQuiet(int on);
#endif

/* ---- rv_seq.c: the GPU's side of each operation (Fifo/Out/PortData come from rv_hw.c, or the host's recorder) --- */
Boolean Fifo(int n);
void    Out(UInt32 reg, UInt32 v);
Boolean PortData(const UInt32 *w, UInt32 n);
Boolean Packet3(UInt32 op, const UInt32 *body, UInt32 n);  /* P1c: the ring only (3D_CLEAR_ZMASK); false with it off */
int     RvHwRingReady(void);                /* P1c: the ring on after the claim, so a Packet3 would go */
extern const char *gRvWhere;                /* what the engine is doing: named in a timeout's log line */
extern UInt32 gRvFbBase;                    /* the AlBook port: VRAM's GPU address (S->fbBase), added by every emitter
                                             * that gives the GPU a VRAM address (rv_seq.c); 0 on the MDD */
extern int gRvDrawOpen;                     /* a draw went since the last close: QABusy closes only then (run 3) */

Boolean RvSeqInit3D(void);
Boolean RvSeqLayout(int lay, int lean);
Boolean RvSeqFP(int fp);
Boolean RvSeqFogColor(UInt32 rgb);          /* P1d: the fog colour into fragment-program constant 0 */
Boolean RvSeqPolyOffset(int on, const UInt32 w[4]);   /* P2c.4: SU_POLY_OFFSET (RvPolyOffset's words), on or off */
Boolean RvSeqTarget(UInt32 off, UInt32 pitchPx, UInt32 cfmt, int w, int h);
Boolean RvSeqScissor(int x0, int y0, int x1, int y1);   /* P1d: the 3D scissor to [x0, x1) x [y0, y1) */
Boolean RvSeqZBuffer(UInt32 off, UInt32 pitchPx);
Boolean RvSeqZBufferHz(UInt32 off, UInt32 pitchPx, int zmask, UInt32 zmPitch, UInt32 clearValue);
Boolean RvSeqZMode(UInt32 cntl, UInt32 zs);
Boolean RvSeqZModeBw(UInt32 cntl, UInt32 zs, UInt32 bw);
Boolean RvSeqZBwOff(void);
Boolean RvSeqZMaskClear(UInt32 dwords, UInt32 clearValue);
Boolean RvSeqFlip(UInt32 off);
Boolean RvSeqBlend(UInt32 blendcntl);
Boolean RvSeqAlpha(UInt32 alphaFunc);
Boolean RvSeqMask(UInt32 mask);
Boolean RvSeqTexture(UInt32 off, UInt32 f0, UInt32 f1, UInt32 f2, UInt32 filt0);
Boolean RvSeqTexture1(UInt32 off, UInt32 f0, UInt32 f1, UInt32 f2, UInt32 filt0);
Boolean RvSeqDraw(UInt32 prim, UInt32 n, const UInt32 *w, int dw);
Boolean RvSeqFinish3D(void);
Boolean RvSeqFlushCaches(void);
Boolean RvSeqClose(void);
#if RV_DIAG29
/* DIAG29 (AlBook run 29; rv_main.c "DIAG29"): the fence after a draw, and the hook each draw calls with what it was */
#define RV_FENCE_IMMD   1                   /* a 3D_DRAW_IMMD_2 (RvSeqDraw): n vertices */
#define RV_FENCE_INDX   2                   /* a 3D_DRAW_INDX_2 (RvSeqVbIndexed): n indices */
#define RV_FENCE_ZMASK  3                   /* a 3D_CLEAR_ZMASK (RvSeqZMaskClear): n dwords of the Z mask */
#define RV_FENCE_FLIP   4                   /* the flip's CRTC_OFFSET writes (RvSeqFlip): a mark, no wait */
Boolean RvSeqFence(UInt32 issued, UInt32 done);
Boolean RvSeqMark(UInt32 v);
Boolean RvDiagFence(int kind, UInt32 prim, UInt32 n);   /* rv_main.c: true with the ring off (no fence) */
void    RvDiagRingReset(void);                          /* rv_main.c: rv_hw.c's RvHwRingReset, the map's new start */
/* rv_hw.c's WaitRing, the wait for the CP to finish the ring, as it last ran in this copy */
typedef struct {
    UInt32 startTB, lastTB, endTB;          /* RvTB() at its start, at its last progress, at its end */
    UInt32 r0, s0, f0;                      /* RB_RPTR, SCRATCH_REG0, the FIFO's free count at its start */
    UInt32 lastR, lastF;                    /* RB_RPTR and the FIFO's free count at its last progress (the first poll
                                             * counts as progress) */
    UInt32 polls, waits;                    /* polls in it; WaitRing calls in this copy */
    int    state;                           /* 0 none yet, 1 running, 2 the CP finished, 3 timed out */
} RvWaitTr;
extern RvWaitTr gRvWaitTr;
#endif
Boolean RvSeqCopySetup(UInt32 srcPO, UInt32 dstPO, UInt32 datatype);
Boolean RvSeqCopyRect(int sx, int sy, int dx, int dy, int w, int h);
Boolean RvSeqCopyDone(void);
UInt32  RvPitchOffset(UInt32 gpu, UInt32 pitchBytes);

/* ---- P2d (OPENGL.md "P2d as designed", "P2d step 0's answers"): vertex buffers -------------------------------- */
/* a buffer layout's key, kept in the context's layout shadow (hwLean) as 2 and above, so that every check made for an
 * immediate layout (lean 0 or 1) sees a change: the buffer's format (1-3), C2 (W = 1) and the colour stream's rule */
enum { RV_VBC_ASIS = 0, RV_VBC_A1 = 1, RV_VBC_WHITE = 2, RV_VBC_WHITE_A = 3, RV_VBC_COUNT = 4 };
#define RV_VB_KEY(fmt, c2, col) (2 + ((int)(fmt) - 1) + 3 * (int)(c2) + 6 * (int)(col))
#define RV_VB_FMT(k)    (((k) - 2) % 3 + 1)
#define RV_VB_C2(k)     ((((k) - 2) / 3) & 1)
#define RV_VB_COL(k)    (((k) - 2) / 6)
#define RV_VB_KEYS      (2 + 6 * RV_VBC_COUNT)  /* keys are 2 .. RV_VB_KEYS - 1 */
#define RV_PROG_VB2_AT  58                      /* C1's programs (RvSeqInit3D): one unit at 58-61, two at 62-66 */
#define RV_PROG_VB1_AT  62
#define RV_VB_MAX_IDX   16380UL                 /* indices one 3D_DRAW_INDX_2 carries: its body built in the 8,192-dword
                                                 * batch (a multiple of 3 and of 4: lists split at a whole primitive) */
/* RvShared.vbFaceFlip until the self-test has judged the card, and where it cannot run (no ring) or fails: what it found
 * at every start in the project's hardware logs, 31 of 31 by 2026-12-26 (GPU 0x4150, 0x4E50 and 0x4E56, all RV350s, the
 * only family the engine takes). It was 0 until then, so a Mac without the ring drew the faces OpenGL hides and hid the
 * ones it shows (the iBook with fast writes off, runs 27 and 28) */
#define RV_FACE_FLIP    1UL
/* RvShared.p2dMaybe's bits */
#define RV_P2D_CULL     1UL
#define RV_P2D_COLCTL   2UL
#define RV_P2D_DITHER   4UL
typedef struct { UInt32 off, size, stride; } RvVbArr;  /* one array: its byte offset in the vertex, the dwords fetched
                                                        * of it, the vertex's stride in dwords */
int     RvVbStride(UInt32 fmt);             /* rv_pure.c: a format's vertex in dwords (1: 10, 2: 7, 3: 5), else 0 */
int     RvVbArrays(int lay, int key, RvVbArr a[4]);   /* the arrays a layout fetches from a key's buffer, or 0 */
int     RvVbKeyOK(int lay, int key);        /* the layout can draw from that key's buffer (G any, T 1-2, L 1) */
int     RvVbCol(int rule);                  /* RvGlVertex's rule as the colour stream draws it (RV_VBC_*), -1: ADD */
UInt32  RvVbPrim(UInt32 glMode);            /* GL's mode as the R300's primitive (0: not drawn, points and lines) */
UInt32  RvVbIdx(const void *idx, UInt32 type, UInt32 i);       /* the i-th index of a list (type 0x1401/03/05) */
UInt32  RvVbListPrim(UInt32 prim);          /* what a long draw becomes: a triangle or a quad list */
UInt32  RvVbListCount(UInt32 prim, UInt32 n);   /* how many list primitives a draw of n vertices makes */
UInt32  RvVbTrim(UInt32 prim, UInt32 n);    /* n cut to whole primitives, as Gallium's u_trim_pipe_prim (0: none) */
int     RvVbListAt(UInt32 prim, UInt32 k, UInt32 e[4]);    /* list primitive k's elements (3 or 4, the provoking last) */
UInt32  RvVbCullMode(unsigned long front, unsigned long cull, int flip);   /* tags 1056/1057 as SU_CULL_MODE */
/* P2e (OPENGL.md "P2e as designed"): the grants in RAM, each draw copying what it references into the VRAM region */
#define RV_VB_SLACK     256UL                   /* bytes after each grant that no other grant uses: Apple's dcbz ahead
                                                 * zero at most 104 bytes past a grant's end (the line holding 0x5F past
                                                 * a pointer one 20-byte vertex before it; hosttest CheckP2e), more than
                                                 * doubled for any vertex routine not read */
UInt32  RvVbSpace(UInt32 vbytes);           /* a grant's room in the ring: its vertices to 32 bytes, then the slack */
/* P2e.1 (OPENGL.md "P2e.1"): each vertex copied when a draw first uses it. map: a bit for each 4 bytes of the region
 * (bit (o >> 2) & 7 of byte o >> 5 for region offset o), cleared over a grant's space when it is handed out. The bit at
 * a vertex's first word: a draw has used it; at its second word: this draw's copy takes it */
UInt32  RvVbMarkNew(UInt8 *map, UInt32 at, UInt32 stride, const void *idx, UInt32 type, UInt32 bias, UInt32 cnt,
                    UInt32 *vn, UInt32 *vx);  /* marks for the copy each vertex a draw references (its indices less
                                             * bias, every one inside the grant at region offset at) that no earlier
                                             * draw used: how many, *vn and *vx the lowest and the highest */
UInt32  RvVbNextRun(UInt8 *map, UInt32 at, UInt32 stride, UInt32 *v, UInt32 vx, UInt32 *from);  /* the next run of
                                             * marked vertices from *v to vx, each then marked used: the bytes to copy,
                                             * widened to 8 bytes, *from their region offset, *v past the run; 0 when
                                             * none is left */
UInt32  RvGlDitherCtl(int glDither, int noDither, int bpp, int off);       /* RB3D_DITHER_CTL by R200_3D's GL rule */
Boolean RvSeqVbLayout(int lay, int key);    /* rv_seq.c: the layout's state with the buffer's streams (C1 or C2) */
Boolean RvSeqVbArrays(UInt32 gpuVertex0, const RvVbArr *a, int n);   /* 3D_LOAD_VBPNTR (the ring only) */
Boolean RvSeqVbIndexed(UInt32 prim, UInt32 *body, UInt32 n, UInt32 maxI);    /* 3D_DRAW_INDX_2: body[0] is VF_CNTL's
                                             * slot, body[1..] the index pairs (the ring only) */
/* P2d addition: GL_RENDERER for the card (OPENGL.md "P2d addition: the renderer's name") */
#define RV_GLNAME_BLOCK  236                    /* OpenGLRendererATI 1.3.5's nine names, data+0x478..+0x564 */
#define RV_GLNAME_CLASS7 0x97                   /* class 7's ("ATI Radeon 9000 OpenGL Engine") in the block */
#define RV_GLNAME_MAX    29                     /* characters: with its NUL, class 7's 30 bytes in the block (class 8's
                                                 * starts at +0xB5), inside gldGetString's 32-byte GL_RENDERER buffer at
                                                 * data+0xE10-0xE2F. The next word, data+0xE30, is MSL's
                                                 * __global_destructor_chain, walked when the renderer unloads: "40 bytes"
                                                 * here let a 38-character name overwrite it, and every OpenGL program
                                                 * crashed at its end (AlBook 3D run 1, 2026-12-09) */
extern const char kRvGlNameBlock[RV_GLNAME_BLOCK];
const char *RvGlRendererName(UInt32 device);   /* rv_pure.c: the card's name by its PCI ID, NULL if not listed */
int     RvGlNamePatch(UInt8 *p, const char *name);     /* the name over class 7's where p holds 1.3.5's block */
Boolean RvSeqCull(UInt32 v);                /* SU_CULL_MODE */
Boolean RvSeqColCtl(UInt32 v);              /* GA_COLOR_CONTROL */
Boolean RvSeqDither(UInt32 v);              /* RB3D_DITHER_CTL */

/* ---- TCL's T2 (TCL.md sections 3, 6 and 12): TCL on ---------------------------------------------------------------
 * A TCL layout's key, kept in the layout shadow (hwLean) as RV_TCL_KEY0 and above, past every buffer key (RV_VB_KEYS),
 * so every check made for an immediate or a buffer layout sees a change: where the vertices come from (0 the immediate
 * path's TCL vertex, 1-3 a TCL buffer of that format), the colour stream's rule (RV_VBC_*; the immediate path packs its
 * colour by the rule itself, so 0 there) and the fog formula the vertex program computes (RV_TCL_FOG_*). The layout
 * that goes with it (G, T or L, or GF, TF or LF when it fogs) is the base layout's state with the TCL streams, a TCL
 * program, the viewport transform and the clipper on */
enum { RV_TCL_FOG_NONE = 0, RV_TCL_FOG_LINEAR = 1, RV_TCL_FOG_EXP = 2, RV_TCL_FOG_EXP2 = 3 };
#define RV_TCL_KEY0         32
#define RV_TCL_KEY(src, col, fm) (RV_TCL_KEY0 + 16 * (int)(src) + 4 * (int)(col) + (int)(fm))
#define RV_TCL_SRC(k)       (((k) - RV_TCL_KEY0) / 16)
#define RV_TCL_COL(k)       ((((k) - RV_TCL_KEY0) / 4) & 3)
#define RV_TCL_FOGM(k)      (((k) - RV_TCL_KEY0) & 3)
#define RV_TCL_KEYS         (RV_TCL_KEY0 + 64)     /* keys are RV_TCL_KEY0 .. RV_TCL_KEYS - 1 */
#define RV_PROG_TCL_AT      67                     /* the twelve TCL programs, from the slot after VB1's: loaded at the
                                                    * first TCL layout after each RvSeqInit3D, not by it (rv_seq.c TclLoad) */
#define RV_TCL_NCONST       6                      /* constant vectors: c0-c3 the composite's rows, c4 fog's row of the
                                                    * modelview (scaled), c5 = (fog's B, 0, 0, 0) */
#define RV_TCL_CONST_WORDS  (4 * RV_TCL_NCONST)
#define RV_TCL_VP_WORDS     6                      /* SE_VPORT_XSCALE..ZOFFSET: x scale, x offset, y, y, z, z */
int     RvTclKeyOK(int lay, int key);       /* rv_pure.c: layout lay (G, T, L or their fog forms) can draw key k */
int     RvTclStride(UInt32 fmt);            /* a TCL buffer format's vertex in dwords (1: 8, 2: 6, 3: 4), else 0 */
int     RvTclArrays(int lay, int key, RvVbArr a[4]);  /* the arrays a TCL layout fetches from a key's buffer, or 0 */
int     RvTclConsts(const float comp[16], const float mv[16], int fm, float density, float start, float end,
                    UInt32 w[RV_TCL_CONST_WORDS]);    /* the program's constants from GL's matrices (column order) and
                                             * fog's values; 0 when fog's values give no finite formula */
UInt32 *RvTclPut(UInt32 *q, int lay, unsigned long op, const UInt8 *glv, const RvVT *t);   /* one immediate vertex */
int     RvTclProgLen(int base, int fm);     /* a TCL program's instructions (0: none for that pair) */
Boolean RvSeqTclLayout(int lay, int key);   /* rv_seq.c: the TCL layout (false for a pair RvTclKeyOK refuses) */
Boolean RvSeqTclConsts(const UInt32 w[RV_TCL_CONST_WORDS]);    /* PVS_STATE_FLUSH, then constants 0-5 */
Boolean RvSeqTclViewport(const UInt32 v[RV_TCL_VP_WORDS]);     /* SE_VPORT_XSCALE..ZOFFSET */

/* P2g (OPENGL.md "P2g as designed"): the application's GL calls timed at OpenGLLibrary's door. A timed TVector holds
 * the stub's address and the function's record (its TOC while timed); the stub and the trampoline read the engine's
 * RvHkG (rv_gl.c) at these offsets. RvHkCode writes both for the RvHkG at address g */
#define RV_HK_SP        0                       /* the shadow stack's top: one past the last frame pushed */
#define RV_HK_LIM       4                       /* a call that finds the top at or past this goes untimed (0: every call) */
#define RV_HK_SEQ       8                       /* the frame edges so far */
#define RV_HK_OURS      12                      /* the engine's time so far (ENTER/LEAVE, the per-second lines, the tags) */
#define RV_HK_TRAMP     16                      /* the trampoline's address */
#define RV_HK_ACCT      20                      /* the accounting's TVector */
#define RV_HK_FRAME     32                      /* a shadow-stack frame: return address, record, t0, the second and third
                                                 * arguments, the edges and the engine's time at the call, t1 */
#define RV_HK_REC_G     0                       /* a record: the RvHkG's address, the function's index, its own code and */
#define RV_HK_REC_INDEX 4                       /* TOC (the TVector's two words before it was timed) */
#define RV_HK_REC_CODE  8
#define RV_HK_REC_TOC   12
#define RV_HK_TRAMP_AT  28                      /* the trampoline's first word (the stub is words 0-27) */
#define RV_HK_WORDS     49                      /* the words RvHkCode writes */
#define RV_HK_SAVE      80                      /* the frame the trampoline pushes on the caller's stack: r3 at 56, r4 at
                                                 * 60, f1 at 64 (past the linkage area and the 8 parameter words) */
UInt32  RvHkCode(UInt32 *w, UInt32 g);      /* rv_pure.c: the stub and the trampoline, for the RvHkG at g: RV_HK_WORDS */
/* the kinds a GL function is counted under (RvHkKind, by its name), and its bins (RV_HK_CAT_*: the count each is binned
 * by; RV_HK_CAT_NONE: not binned) */
enum { RV_HK_K_DRAW, RV_HK_K_LOCK, RV_HK_K_UNLOCK, RV_HK_K_IMM, RV_HK_K_CLEAR, RV_HK_K_SWAP, RV_HK_K_FINISH,
       RV_HK_K_TEX, RV_HK_K_ARRAYS, RV_HK_K_PIXELS, RV_HK_K_QUERY, RV_HK_K_STATE, RV_HK_K_AGL, RV_HK_KINDS };
#define RV_HK_K_NONE    RV_HK_KINDS             /* (an engine entry made outside any timed GL call) */
enum { RV_HK_CAT_LOCK, RV_HK_CAT_UNLOCK, RV_HK_CAT_ELEMENTS, RV_HK_CAT_ARRAYS, RV_HK_CATS };
#define RV_HK_CAT_NONE  0xFF
int         RvHkKind(const char *name, int *cat);  /* rv_pure.c: a GL function's kind; -1 for a name not gl* or agl* */
const char *RvHkKindName(int k);                   /* rv_pure.c: the kind's name in the log (RV_HK_K_NONE too) */

#endif
