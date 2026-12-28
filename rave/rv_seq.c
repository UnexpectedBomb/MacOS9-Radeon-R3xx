/*
 * rv_seq.c -- R3xx RAVE: what the GPU is told, in order (DESIGN.md "The GPU, exactly as measured").
 *
 * Fifo(n) waits for n free FIFO slots (n <= 64, X's BEGIN_ACCEL) and returns false after a timeout (the engine is then
 * reset and off); Out() is one queued register write; PortData() sends vertex dwords to VAP_PORT_DATA0 in FIFO-sized
 * pieces. hosttest/ compiles this file with a recorder behind all three and checks: no Out() past its Fifo()
 * reservation; every draw sends exactly NUM_VERTICES x VTX_SIZE dwords (AMD: anything else hangs the VAP); each
 * layout's VAP_OUT_VTX_FMT, RS tables and fragment program agree (Mesa: otherwise it locks up); the proven sequences
 * equal 3D Test v2's write for write.
 *
 * PROVEN on the MDD's 9600 (3D Test v1/v2, two probes of mine): X's init (XInit3D), the pass-through programs, the
 * HyperZ-off set + ZB_DEPTHXY_OFFSET 0, the proven layouts (v2 G, B with C2's TXP, H), the colour, texture and
 * highlight programs, the target, Z24S8, the blend and alpha-test words, the 2D copy. NEW in R1 (each named where it is
 * written): the lean layouts (fast path F1), the Decal program, TRIANGLE_FAN/STRIP (F2), texture wrap, bilinear
 * filtering and mip levels (F4), the per-draw index clamp written before every draw (Gallium's form, v2's DrawG).
 * NEW in P1b (DESIGN.md "P1b"; not yet on hardware): layout L and its program at 32-35 (two texture coordinate sets),
 * texture unit 1, two TEX instructions in a node, and the ALU's x2 output modifier.
 */
#ifndef RV_HOST
#include <MacTypes.h>
#endif
#include "rv.h"

const char *gRvWhere = "idle";
int gRvDrawOpen = 0;                            /* a draw went since the last SC write that closes it (RvSeqClose) */
/* The AlBook port: VRAM's GPU address (S->fbBase: MC_FB_LOCATION's start, which GpuCheck read). The engine keeps VRAM
 * offsets everywhere; the emitters below that give the GPU an address (the colour target, the Z buffer, the two
 * texture units, the 2D pitch/offsets, the vertex arrays) add this to the offset, as radeonfb adds fb_local_base
 * (QD Accel 1.0b4, which ran on the AlBook's map in its run 7). 0 on the MDD, where the result is what it always was;
 * 0xB8000000 on the PowerBook5,4. The ring's own address adds it too (rv_main.c RingGPU). CRTC_OFFSET does not: it is
 * relative to DISPLAY_BASE_ADDR, which the page flip requires to be this same address (rv_main.c FlipScreenWhy) */
UInt32 gRvFbBase = 0;

/* VAP_CNTL as X computes it for an RV350 with the vertex shader on (radeon_commonfuncs.c) */
#define kVapCntlTCL ((5UL << R3D_PVS_NUM_SLOTS_SHIFT) | (5UL << R3D_PVS_NUM_CNTLRS_SHIFT) | \
                     (9UL << R3D_VF_MAX_VTX_NUM_SHIFT) | (2UL << R3D_PVS_NUM_FPUS_SHIFT))

/* a stream's swizzle half-word: X, Y, Z, W selects (0-3 the input's components, 4 = 0, 5 = 1), all four written */
#define SWZ(x, y, z, w) ((UInt32)(x) | ((UInt32)(y) << 3) | ((UInt32)(z) << 6) | ((UInt32)(w) << 9) | (0xFUL << 12))
#define kSwzXYZW  SWZ(0, 1, 2, 3)                           /* X's init: identity (v2's kStreamExt*) */
#define kSwzPos3  SWZ(0, 1, 2, R3D_SWIZZLE_SELECT_FP_ONE)   /* F1: FLOAT_3 position -> (x, y, z, 1) */
#define kSwzBGRA  SWZ(2, 1, 0, 3)                           /* F1: bytes B, G, R, A -> (R, G, B, A) (Gallium B8G8R8A8) */
#define kSwzTex3  SWZ(0, 1, R3D_SWIZZLE_SELECT_FP_ZERO, 2)  /* F1: (s, t, q) -> (s, t, 0, q) for TXP */
/* P2d: a vertex buffer's unit 0, fetched as FLOAT_4 from +12 (q0, the colour's dword, s0, t0): (s0, t0, 0, q0) */
#define kSwzVbTex0 SWZ(2, 3, R3D_SWIZZLE_SELECT_FP_ZERO, 0)
/* P2d: the colour stream by RvVbCol's rule (RV_VBC_*): as written, alpha 1, white with alpha 1, white with its alpha */
#define kSwzOne    R3D_SWIZZLE_SELECT_FP_ONE
static const UInt32 kVbColSwz[RV_VBC_COUNT] = { SWZ(2, 1, 0, 3), SWZ(2, 1, 0, kSwzOne), SWZ(kSwzOne, kSwzOne, kSwzOne, kSwzOne),
                                               SWZ(kSwzOne, kSwzOne, kSwzOne, 3) };
#define kStreamExt0 (kSwzXYZW | (kSwzXYZW << 16))
#define kStreamExt1 kSwzXYZW

/* the target's output swizzle (X, R300PrepareComposite): byte 0 blue, 1 green, 2 red, 3 alpha; the same for ARGB8888
 * and ARGB1555 (Gallium) */
#define kOutFmtARGB (R3D_OUT_FMT_C4_8 | R3D_OUT_FMT_C0_SEL_BLUE | R3D_OUT_FMT_C1_SEL_GREEN | R3D_OUT_FMT_C2_SEL_RED | \
                     R3D_OUT_FMT_C3_SEL_ALPHA)
#define kOutFmtUnused (R3D_OUT_FMT_UNUSED | R3D_OUT_FMT_C0_SEL_BLUE | R3D_OUT_FMT_C1_SEL_GREEN | R3D_OUT_FMT_C2_SEL_RED | \
                       R3D_OUT_FMT_C3_SEL_ALPHA)

/* ---- vertex programs (3D Test v2's, unchanged) ------------------------------------------------------------------- */
#define PVS_DST(op, type, off, we) (R3D_PVS_DST_OPCODE(op) | R3D_PVS_DST_REG_TYPE(type) | R3D_PVS_DST_OFFSET(off) | (we))
#define PVS_SRC(type, off, x, y, z, w) (R3D_PVS_SRC_REG_TYPE(type) | R3D_PVS_SRC_OFFSET(off) | R3D_PVS_SRC_SWIZZLE_X(x) | \
    R3D_PVS_SRC_SWIZZLE_Y(y) | R3D_PVS_SRC_SWIZZLE_Z(z) | R3D_PVS_SRC_SWIZZLE_W(w))
#define PX  R3D_PVS_SRC_SELECT_X
#define PY  R3D_PVS_SRC_SELECT_Y
#define PZ  R3D_PVS_SRC_SELECT_Z
#define PW  R3D_PVS_SRC_SELECT_W
#define P0  R3D_PVS_SRC_SELECT_FORCE_0
#define P1  R3D_PVS_SRC_SELECT_FORCE_1
#define PIN R3D_PVS_SRC_REG_INPUT
#define PCN R3D_PVS_SRC_REG_CONSTANT
#define PTM R3D_PVS_SRC_REG_TEMPORARY
#define WE_ALL (R3D_PVS_DST_WE_X | R3D_PVS_DST_WE_Y | R3D_PVS_DST_WE_Z | R3D_PVS_DST_WE_W)

/* X's EXA composite program (radeon_commonfuncs.c), loaded at 0 by X's init as 3D Test v2 loads it */
static const UInt32 kXExaProg[36] = {
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 0, WE_ALL),
    PVS_SRC(PIN, 0, PX, PY, P0, P1), PVS_SRC(PIN, 0, P0, P0, P0, P0), PVS_SRC(PIN, 0, P0, P0, P0, P0),
    PVS_DST(R3D_VE_DOT_PRODUCT, R3D_PVS_DST_REG_TEMPORARY, 0, R3D_PVS_DST_WE_X),
    PVS_SRC(PIN, 6, PX, PY, P1, P0), PVS_SRC(PCN, 0, PX, PY, PZ, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
    PVS_DST(R3D_VE_DOT_PRODUCT, R3D_PVS_DST_REG_TEMPORARY, 0, R3D_PVS_DST_WE_Y),
    PVS_SRC(PIN, 6, PX, PY, P1, P0), PVS_SRC(PCN, 1, PX, PY, PZ, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
    PVS_DST(R3D_VE_MULTIPLY, R3D_PVS_DST_REG_OUT, 1, R3D_PVS_DST_WE_X),
    PVS_SRC(PTM, 0, PX, P0, P0, P0), PVS_SRC(PCN, 0, PW, P0, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
    PVS_DST(R3D_VE_MULTIPLY, R3D_PVS_DST_REG_OUT, 1, R3D_PVS_DST_WE_Y),
    PVS_SRC(PTM, 0, P0, PY, P0, P0), PVS_SRC(PCN, 1, P0, PW, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
    PVS_DST(R3D_VE_DOT_PRODUCT, R3D_PVS_DST_REG_TEMPORARY, 0, R3D_PVS_DST_WE_Z),
    PVS_SRC(PIN, 7, PX, PY, P1, P0), PVS_SRC(PCN, 2, PX, PY, PZ, P0), PVS_SRC(PIN, 7, P0, P0, P0, P0),
    PVS_DST(R3D_VE_DOT_PRODUCT, R3D_PVS_DST_REG_TEMPORARY, 0, R3D_PVS_DST_WE_W),
    PVS_SRC(PIN, 7, PX, PY, P1, P0), PVS_SRC(PCN, 3, PX, PY, PZ, P0), PVS_SRC(PIN, 7, P0, P0, P0, P0),
    PVS_DST(R3D_VE_MULTIPLY, R3D_PVS_DST_REG_OUT, 2, R3D_PVS_DST_WE_X),
    PVS_SRC(PTM, 0, PZ, P0, P0, P0), PVS_SRC(PCN, 2, PW, P0, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
    PVS_DST(R3D_VE_MULTIPLY, R3D_PVS_DST_REG_OUT, 2, R3D_PVS_DST_WE_Y),
    PVS_SRC(PTM, 0, P0, PW, P0, P0), PVS_SRC(PCN, 3, P0, PW, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
};

/* ours: out0 = in0 (position), out1 = in2 (colour 0), out2 = in6 (texture coordinates); the Gouraud layout runs the
 * first two instructions, the textured one all three */
#define kProgPassAt 16
static const UInt32 kProgPass[12] = {
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 0, WE_ALL),
    PVS_SRC(PIN, 0, PX, PY, PZ, PW), PVS_SRC(PIN, 0, P0, P0, P0, P0), PVS_SRC(PIN, 0, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 1, WE_ALL),
    PVS_SRC(PIN, 2, PX, PY, PZ, PW), PVS_SRC(PIN, 2, P0, P0, P0, P0), PVS_SRC(PIN, 2, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 2, WE_ALL),
    PVS_SRC(PIN, 6, PX, PY, PZ, PW), PVS_SRC(PIN, 6, P0, P0, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
};

/* the highlight layout's: out0 = in0, out1 = in2 (colour 0), out2 = in3 (colour 1), out3 = in6 (texture) */
#define kProgHiAt 24
static const UInt32 kProgHi[16] = {
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 0, WE_ALL),
    PVS_SRC(PIN, 0, PX, PY, PZ, PW), PVS_SRC(PIN, 0, P0, P0, P0, P0), PVS_SRC(PIN, 0, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 1, WE_ALL),
    PVS_SRC(PIN, 2, PX, PY, PZ, PW), PVS_SRC(PIN, 2, P0, P0, P0, P0), PVS_SRC(PIN, 2, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 2, WE_ALL),
    PVS_SRC(PIN, 3, PX, PY, PZ, PW), PVS_SRC(PIN, 3, P0, P0, P0, P0), PVS_SRC(PIN, 3, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 3, WE_ALL),
    PVS_SRC(PIN, 6, PX, PY, PZ, PW), PVS_SRC(PIN, 6, P0, P0, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
};

/* P1b, layout L's: out0 = in0, out1 = in2 (colour 0), out2 = in6 (unit 0's coordinates), out3 = in7 (unit 1's). X's
 * EXA program reads its source's coordinates from 6 and its mask's from 7 (kXExaProg above) */
#define kProgLAt 32
static const UInt32 kProgL[16] = {
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 0, WE_ALL),
    PVS_SRC(PIN, 0, PX, PY, PZ, PW), PVS_SRC(PIN, 0, P0, P0, P0, P0), PVS_SRC(PIN, 0, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 1, WE_ALL),
    PVS_SRC(PIN, 2, PX, PY, PZ, PW), PVS_SRC(PIN, 2, P0, P0, P0, P0), PVS_SRC(PIN, 2, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 2, WE_ALL),
    PVS_SRC(PIN, 6, PX, PY, PZ, PW), PVS_SRC(PIN, 6, P0, P0, P0, P0), PVS_SRC(PIN, 6, P0, P0, P0, P0),
    PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, 3, WE_ALL),
    PVS_SRC(PIN, 7, PX, PY, PZ, PW), PVS_SRC(PIN, 7, P0, P0, P0, P0), PVS_SRC(PIN, 7, P0, P0, P0, P0),
};

/* P1d, the fog layouts' programs (DESIGN.md "P1d"): the base layout's outputs, then input 8 (the fog factor, which its
 * stream's swizzle makes (f, 0, 0, 1)) as the next texture coordinate set. GF: out2 = in8; TF: out3; HF: out4 */
#define PASS(o, i) PVS_DST(R3D_VE_ADD, R3D_PVS_DST_REG_OUT, o, WE_ALL), PVS_SRC(PIN, i, PX, PY, PZ, PW), \
                   PVS_SRC(PIN, i, P0, P0, P0, P0), PVS_SRC(PIN, i, P0, P0, P0, P0)
#define kProgGFAt 40
static const UInt32 kProgGF[12] = { PASS(0, 0), PASS(1, 2), PASS(2, 8) };
#define kProgTFAt 44
static const UInt32 kProgTF[16] = { PASS(0, 0), PASS(1, 2), PASS(2, 6), PASS(3, 8) };
#define kProgHFAt 48
static const UInt32 kProgHF[20] = { PASS(0, 0), PASS(1, 2), PASS(2, 3), PASS(3, 6), PASS(4, 8) };
/* P2c.4, LF's: L's outputs, then the fog factor as the third texture coordinate set (out4 = in8) */
#define kProgLFAt 53
static const UInt32 kProgLF[20] = { PASS(0, 0), PASS(1, 2), PASS(2, 6), PASS(3, 7), PASS(4, 8) };
/* P2d, method C1 for a vertex buffer's draw (OPENGL.md "P2d as designed", 5): Apple's engine writes each unit's s, t
 * and q multiplied by 1/w, and the position's W is 1/w, so the coordinates go out multiplied by w = 1 / W (RCP, the
 * math engine's ME_RECIP_DX on W replicated: Mesa's ei_math1 form) and TXP divides by the interpolated q, exact for a
 * projective q as RvGlVertex's division by 1/w is (dividing by each unit's own q would not be, for unit 1). The
 * reciprocal first, its first use two instructions later. VB2 (T's outputs, one unit) at 58-61, VB1 (L's) at 62-66 */
#define PMATH(op, type, off, we) (R3D_PVS_DST_OPCODE(op) | R3D_PVS_DST_MATH_INST | R3D_PVS_DST_REG_TYPE(type) | \
                                  R3D_PVS_DST_OFFSET(off) | (we))
#define RCPW   PMATH(R3D_ME_RECIP_DX, R3D_PVS_DST_REG_TEMPORARY, 0, R3D_PVS_DST_WE_X), \
               PVS_SRC(PIN, 0, PW, PW, PW, PW), PVS_SRC(PIN, 0, P0, P0, P0, P0), PVS_SRC(PIN, 0, P0, P0, P0, P0)
#define MULW(o, i) PVS_DST(R3D_VE_MULTIPLY, R3D_PVS_DST_REG_OUT, o, WE_ALL), PVS_SRC(PIN, i, PX, PY, PZ, PW), \
                   PVS_SRC(PTM, 0, PX, PX, PX, PX), PVS_SRC(PIN, i, P0, P0, P0, P0)
static const UInt32 kProgVB2[16] = { RCPW, PASS(0, 0), PASS(1, 2), MULW(2, 6) };
static const UInt32 kProgVB1[20] = { RCPW, PASS(0, 0), PASS(1, 2), MULW(2, 6), MULW(3, 7) };

/* TCL's T2 (TCL.md sections 3 and 12), the TCL programs, one for each base layout (G, T, L) and fog formula
 * (RV_TCL_FOG_*), twelve in all, from slot RV_PROG_TCL_AT in the order TclAt gives:
 *   out0 = the clip position, four DP4s of the object position (input 0) with the composite's rows (constants 0-3);
 *   out1 = colour 0 (input 2); in T and L unit 0's coordinates out2 = input 6; in L unit 1's out3 = input 7; passed as
 *   P1d's programs pass them;
 *   with fog, the factor f clamped to [0, 1] as (f, 0, 0, 1) in the output the fog layouts' programs put it in (GF
 *   out2, TF out3, LF out4), so RS and the fragment programs stay P1d's. With t temporary 0's x:
 *     t = in0 . c4                     (DP4: eye z times the formula's factor, RvTclConsts)
 *     LINEAR  t = t + c5.x
 *     EXP     t = 2^t                  (the math engine's full-precision base-2 exponent: Mesa's EX2)
 *     EXP2    t = t x -t, then t = 2^t
 *     then    t = max(t, 0); out = min((t, 0, 0, 1), (1, 1, 1, 1))
 * Encoded as Mesa's r300 compiler encodes the same operations (r300_vertprog.c ei_vector2, ei_math1): a two-operand
 * instruction's third operand is its second's register with every select 0; a math instruction's source is replicated
 * and its other two operands are that register with every select 0. No instruction reads more than one constant or
 * one input register; no MAD (the PVS's macro form) and no saturate. A temporary is never read by the instruction
 * straight after the one that wrote it (X's EXA program and P2d's C1 programs keep the same gap), so the fog steps
 * alternate with the position's DP4s. Sizes: G 5, T 6, L 7; LINEAR and EXP 4 more, EXP2 5 more: 111 slots, 67-177. Not
 * loaded by RvSeqInit3D, whose writes stay those of every earlier phase: the first TCL layout after an init loads them
 * (TclLoad), behind a PVS_STATE_FLUSH, as Gallium uploads a vertex shader between draws */
#define kTclPin0     PVS_SRC(PIN, 0, PX, PY, PZ, PW)        /* the object position */
#define kTclC(k)     PVS_SRC(PCN, k, PX, PY, PZ, PW)
#define kTclC0(k)    PVS_SRC(PCN, k, P0, P0, P0, P0)        /* constant k's register, every select 0 */
#define kTclTx       PVS_SRC(PTM, 0, PX, PX, PX, PX)        /* temporary 0's x, replicated */
#define kTclT0       PVS_SRC(PTM, 0, P0, P0, P0, P0)        /* temporary 0's register, every select 0 */
#define kTclTmp      R3D_PVS_DST_REG_TEMPORARY
#define kTclOut      R3D_PVS_DST_REG_OUT

static int gTclLoaded = 0;                      /* the TCL programs are in the PVS since the last RvSeqInit3D */

/* a TCL program's instructions: 0 for a base layout without one (H) or a formula past EXP2 */
static int TclLen(int base, int fm)
{
    int n = base == RV_LAY_G ? 5 : base == RV_LAY_T ? 6 : base == RV_LAY_L ? 7 : 0;
    if (!n || fm < RV_TCL_FOG_NONE || fm > RV_TCL_FOG_EXP2) return 0;
    return n + (fm == RV_TCL_FOG_NONE ? 0 : fm == RV_TCL_FOG_EXP2 ? 5 : 4);
}

int RvTclProgLen(int base, int fm)
{
    return TclLen(base, fm);
}

/* its first slot: the programs lie in formula order, G, T and L within each; -1 for a pair without one */
static int TclAt(int base, int fm)
{
    static const int kB[3] = { RV_LAY_G, RV_LAY_T, RV_LAY_L };
    int at = RV_PROG_TCL_AT, f, b;
    for (f = RV_TCL_FOG_NONE; f <= RV_TCL_FOG_EXP2; f++)
        for (b = 0; b < 3; b++) {
            if (f == fm && kB[b] == base) return at;
            at += TclLen(kB[b], f);
        }
    return -1;
}

static UInt32 *TclIns(UInt32 *w, UInt32 d, UInt32 s0, UInt32 s1, UInt32 s2)
{
    w[0] = d; w[1] = s0; w[2] = s1; w[3] = s2;
    return w + 4;
}

/* the program for base layout `base` and formula fm into w (4 words an instruction): its instruction count, 0 for none */
static int TclProg(int base, int fm, UInt32 *w)
{
    static const UInt32 kWe[4] = { R3D_PVS_DST_WE_X, R3D_PVS_DST_WE_Y, R3D_PVS_DST_WE_Z, R3D_PVS_DST_WE_W };
    UInt32 f[5][4], *p = w;
    int nf = 0, i, k, n = TclLen(base, fm), fogOut = base == RV_LAY_G ? 2 : base == RV_LAY_T ? 3 : 4;
    if (!n) return 0;
    if (fm != RV_TCL_FOG_NONE) {
        (void)TclIns(f[nf++], PVS_DST(R3D_VE_DOT_PRODUCT, kTclTmp, 0, R3D_PVS_DST_WE_X), kTclPin0, kTclC(4), kTclC0(4));
        if (fm == RV_TCL_FOG_LINEAR)
            (void)TclIns(f[nf++], PVS_DST(R3D_VE_ADD, kTclTmp, 0, R3D_PVS_DST_WE_X), kTclTx,
                         PVS_SRC(PCN, 5, PX, PX, PX, PX), kTclC0(5));
        if (fm == RV_TCL_FOG_EXP2)
            (void)TclIns(f[nf++], PVS_DST(R3D_VE_MULTIPLY, kTclTmp, 0, R3D_PVS_DST_WE_X), kTclTx,
                         kTclTx | R3D_PVS_SRC_NEG_XYZW, kTclT0);
        if (fm == RV_TCL_FOG_EXP || fm == RV_TCL_FOG_EXP2)
            (void)TclIns(f[nf++], PMATH(R3D_ME_EXP_BASE2_FULL_DX, kTclTmp, 0, R3D_PVS_DST_WE_X), kTclTx, kTclT0, kTclT0);
        (void)TclIns(f[nf++], PVS_DST(R3D_VE_MAXIMUM, kTclTmp, 0, R3D_PVS_DST_WE_X), kTclTx, kTclT0, kTclT0);
        (void)TclIns(f[nf++], PVS_DST(R3D_VE_MINIMUM, kTclOut, fogOut, WE_ALL), PVS_SRC(PTM, 0, PX, P0, P0, P1),
                     PVS_SRC(PTM, 0, P1, P1, P1, P1), kTclT0);
    }
    for (i = 0; i < 4 || i < nf; i++) {         /* fog's steps alternate with the position's DP4s */
        if (i < nf) {
            for (k = 0; k < 4; k++) p[k] = f[i][k];
            p += 4;
        }
        if (i < 4) p = TclIns(p, PVS_DST(R3D_VE_DOT_PRODUCT, kTclOut, 0, kWe[i]), kTclPin0, kTclC(i), kTclC0(i));
    }
    p = TclIns(p, PASS(1, 2));
    if (base != RV_LAY_G) p = TclIns(p, PASS(2, 6));
    if (base == RV_LAY_L) p = TclIns(p, PASS(3, 7));
    return (int)(p - w) / 4 == n ? n : 0;
}

static Boolean OutBlock(UInt32 index, const UInt32 *w, int n)
{
    int i;
    if (!Fifo(1 + n)) return false;
    Out(R3D_VAP_PVS_VECTOR_INDX_REG, index);
    for (i = 0; i < n; i++) Out(R3D_VAP_PVS_VECTOR_DATA_REG, w[i]);
    return true;
}

/* ---- the whole 3D state, at every RenderStart: X's RADEONInit3DEngine (R300 branch, RV350, has_tcl) write for write
 * as 3D Test v2's XInit3D, then our two programs, then the HyperZ-off set and ZB_DEPTHXY_OFFSET 0 (v2 ZOff: both power
 * up random on this card) --------------------------------------------------------------------------------------------- */
Boolean RvSeqInit3D(void)
{
    UInt32 gb = R3D_ENABLE_TILING | R3D_TILE_SIZE_16 | R3D_PIPE_COUNT_RV350;
    UInt32 idle2d3d = R3D_WAIT_2D_IDLECLEAN | R3D_WAIT_3D_IDLECLEAN;

    gRvWhere = "the 3D init";
    gTclLoaded = 0;                             /* T2: the TCL programs go again at the first TCL layout (TclLoad) */
#if RV_DIAG32
    RvWtFrame();                                /* AlBook run 32: "written since the 3D init" starts here */
#endif
    if (!Fifo(3)) return false;
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_DC_FLUSH_3D | R3D_DC_FREE_3D);
    Out(R3D_ZB_ZCACHE_CTLSTAT, R3D_ZC_FLUSH | R3D_ZC_FREE);
    Out(R3D_WAIT_UNTIL, idle2d3d);
    if (!Fifo(4)) return false;
    Out(R3D_GB_TILE_CONFIG, gb);
    Out(R3D_WAIT_UNTIL, idle2d3d);
    Out(R3D_GB_SELECT, 0);
    Out(R3D_GB_ENABLE, 0);
    if (!Fifo(3)) return false;
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_DC_FLUSH_3D | R3D_DC_FREE_3D);
    Out(R3D_ZB_ZCACHE_CTLSTAT, R3D_ZC_FLUSH | R3D_ZC_FREE);
    Out(R3D_WAIT_UNTIL, idle2d3d);
    if (!Fifo(3)) return false;
    Out(R3D_GB_AA_CONFIG, 0);
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_DC_FLUSH_3D | R3D_DC_FREE_3D);
    Out(R3D_ZB_ZCACHE_CTLSTAT, R3D_ZC_FLUSH | R3D_ZC_FREE);
    if (!Fifo(3)) return false;
    Out(R3D_GB_MSPOS0, (6UL << R3D_MS_X0_SHIFT) | (6UL << R3D_MS_Y0_SHIFT) | (6UL << R3D_MS_X1_SHIFT) |
                       (6UL << R3D_MS_Y1_SHIFT) | (6UL << R3D_MS_X2_SHIFT) | (6UL << R3D_MS_Y2_SHIFT) |
                       (6UL << R3D_MSBD0_Y_SHIFT) | (6UL << R3D_MSBD0_X_SHIFT));
    Out(R3D_GB_MSPOS1, (6UL << R3D_MS_X3_SHIFT) | (6UL << R3D_MS_Y3_SHIFT) | (6UL << R3D_MS_X4_SHIFT) |
                       (6UL << R3D_MS_Y4_SHIFT) | (6UL << R3D_MS_X5_SHIFT) | (6UL << R3D_MS_Y5_SHIFT) |
                       (6UL << R3D_MSBD1_SHIFT));
    Out(R3D_GA_ENHANCE, R3D_GA_DEADLOCK_CNTL | R3D_GA_FASTSYNC_CNTL);
    if (!Fifo(4)) return false;
    Out(R3D_GA_POLY_MODE, R3D_FRONT_PTYPE_TRIANGE | R3D_BACK_PTYPE_TRIANGE);
    Out(R3D_GA_ROUND_MODE, R3D_GEOMETRY_ROUND_NEAREST | R3D_COLOR_ROUND_NEAREST);
    Out(R3D_GA_COLOR_CONTROL, R3D_RGB0_SHADING_GOURAUD | R3D_ALPHA0_SHADING_GOURAUD | R3D_RGB1_SHADING_GOURAUD |
                              R3D_ALPHA1_SHADING_GOURAUD | R3D_RGB2_SHADING_GOURAUD | R3D_ALPHA2_SHADING_GOURAUD |
                              R3D_RGB3_SHADING_GOURAUD | R3D_ALPHA3_SHADING_GOURAUD);
    Out(R3D_GA_OFFSET, 0);
    if (!Fifo(5)) return false;
    Out(R3D_SU_TEX_WRAP, 0);
    Out(R3D_SU_POLY_OFFSET_ENABLE, 0);
    Out(R3D_SU_CULL_MODE, R3D_FACE_NEG);
    Out(R3D_SU_DEPTH_SCALE, 0x4b7fffffUL);
    Out(R3D_SU_DEPTH_OFFSET, 0);
    if (!Fifo(15)) return false;
    Out(R3D_VAP_VTX_STATE_CNTL, 0);
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    Out(R3D_VAP_CNTL_STATUS, 0);
    Out(R3D_VAP_CNTL, kVapCntlTCL);
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    Out(R3D_VAP_VTE_CNTL, R3D_VTX_XY_FMT | R3D_VTX_Z_FMT);
    Out(R3D_VAP_PSC_SGN_NORM_CNTL, 0);
    Out(R3D_VAP_PROG_STREAM_CNTL_EXT_0, kStreamExt0);
    Out(R3D_VAP_PROG_STREAM_CNTL_EXT_1, kStreamExt1);
    Out(R3D_VAP_PVS_FLOW_CNTL_OPC, 0);
    Out(R3D_VAP_GB_VERT_CLIP_ADJ, 0x3f800000UL);
    Out(R3D_VAP_GB_VERT_DISC_ADJ, 0x3f800000UL);
    Out(R3D_VAP_GB_HORZ_CLIP_ADJ, 0x3f800000UL);
    Out(R3D_VAP_GB_HORZ_DISC_ADJ, 0x3f800000UL);
    Out(R3D_VAP_CLIP_CNTL, R3D_CLIP_DISABLE);
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(0), kXExaProg, 36)) return false;
    if (!Fifo(4)) return false;
    Out(R3D_RS_IP_0, R3D_RS_TEX_PTR(0) | R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_C1) |
                     R3D_RS_SEL_R(R3D_RS_SEL_K0) | R3D_RS_SEL_Q(R3D_RS_SEL_K1));
    Out(R3D_RS_IP_1, R3D_RS_TEX_PTR(2) | R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_C1) |
                     R3D_RS_SEL_R(R3D_RS_SEL_K0) | R3D_RS_SEL_Q(R3D_RS_SEL_K1));
    Out(R3D_RS_INST_0, R3D_RS_INST_TEX_ID(0) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(0));
    Out(R3D_RS_INST_1, R3D_RS_INST_TEX_ID(1) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(1));
    if (!Fifo(4)) return false;
    Out(R3D_US_W_FMT, 0);
    Out(R3D_US_OUT_FMT_1, kOutFmtUnused);
    Out(R3D_US_OUT_FMT_2, kOutFmtUnused);
    Out(R3D_US_OUT_FMT_3, kOutFmtUnused);
    if (!Fifo(3)) return false;
    Out(R3D_FG_DEPTH_SRC, 0);
    Out(R3D_FG_FOG_BLEND, 0);
    Out(R3D_FG_ALPHA_FUNC, 0);
    if (!Fifo(13)) return false;
    Out(R3D_RB3D_ABLENDCNTL, 0);
    Out(R3D_ZB_ZSTENCILCNTL, 0);
    Out(R3D_ZB_ZCACHE_CTLSTAT, R3D_ZC_FLUSH | R3D_ZC_FREE);
    Out(R3D_ZB_BW_CNTL, 0);
    Out(R3D_ZB_CNTL, 0);
    Out(R3D_ZB_ZTOP, 0);
    Out(R3D_RB3D_ROPCNTL, 0);
    Out(R3D_RB3D_AARESOLVE_CTL, 0);
    Out(R3D_RB3D_COLOR_CHANNEL_MASK, R3D_BLUE_MASK_EN | R3D_GREEN_MASK_EN | R3D_RED_MASK_EN | R3D_ALPHA_MASK_EN);
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_DC_FLUSH_3D | R3D_DC_FREE_3D);
    Out(R3D_RB3D_CCTL, 0);
    Out(R3D_RB3D_DITHER_CTL, 0);
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_DC_FLUSH_3D | R3D_DC_FREE_3D);
    if (!Fifo(5)) return false;
    Out(R3D_SC_EDGERULE, 0xA5294A5UL);
    Out(R3D_SC_CLIP_0_A, (1440UL << R3D_CLIP_X_SHIFT) | (1440UL << R3D_CLIP_Y_SHIFT));
    Out(R3D_SC_CLIP_0_B, (4080UL << R3D_CLIP_X_SHIFT) | (4080UL << R3D_CLIP_Y_SHIFT));
    Out(R3D_SC_CLIP_RULE, 0xAAAAUL);
    gRvDrawOpen = 0;
    Out(R3D_SC_SCREENDOOR, 0xffffffUL);
    /* 3D Test v2's LoadOurs: the pass-through programs */
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgPassAt), kProgPass, 12)) return false;
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgHiAt), kProgHi, 16)) return false;
    /* 3D Test v2's ZOff: Gallium's HyperZ-off set, ZB_DEPTHXY_OFFSET 0, the stencil mask 0 */
    if (!Fifo(8)) return false;
    Out(R3D_ZB_CNTL, 0);
    Out(R3D_ZB_ZCACHE_CTLSTAT, R3D_ZC_FLUSH | R3D_ZC_FREE);
    Out(R3D_ZB_BW_CNTL, 0);
    Out(R3D_ZB_DEPTHCLEARVALUE, 0);
    Out(R3D_SC_HYPERZ, R3D_SC_HYPERZ_ADJ_2);
    Out(R3D_GB_Z_PEQ_CONFIG, 0);
    Out(R3D_ZB_DEPTHXY_OFFSET, 0);
    Out(R3D_ZB_STENCILREFMASK, 0);
    /* P1b: layout L's program, after 3D Test v2's whole set, whose writes stay the proven ones in their order */
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgLAt), kProgL, 16)) return false;
    /* P1d: the fog layouts' programs, after everything before them */
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgGFAt), kProgGF, 12)) return false;
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgTFAt), kProgTF, 16)) return false;
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgHFAt), kProgHF, 20)) return false;
    /* P2c.4: LF's, after everything before it */
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(kProgLFAt), kProgLF, 20)) return false;
    /* P2d: C1's programs for vertex buffers, after everything before them */
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(RV_PROG_VB2_AT), kProgVB2, 16)) return false;
    if (!OutBlock(R3D_PVS_VECTOR_INST_INDEX(RV_PROG_VB1_AT), kProgVB1, 20)) return false;
    return true;
}

/* ---- vertex layouts ---------------------------------------------------------------------------------------------- */

/* the VAP block of X's init with the vertex shader on (3D Test v2's VapBlock), the stream swizzles as given. T2, tcl:
 * the viewport transform on (Gallium's VTE_CNTL with TCL: W0 is W, every scale and offset enabled; the six values are
 * RvSeqTclViewport's) and the clipper on with no user plane (Gallium's VAP_CLIP_CNTL with TCL); the guard band's
 * adjusts stay 1.0, as Gallium's are */
static Boolean VapBlock(UInt32 vsm, UInt32 ext0, UInt32 ext1, int tcl)
{
    if (!Fifo(16)) return false;
    Out(R3D_VAP_VTX_STATE_CNTL, 0x5555UL);
    Out(R3D_VAP_VSM_VTX_ASSM, vsm);
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    Out(R3D_VAP_CNTL_STATUS, 0);
    Out(R3D_VAP_CNTL, kVapCntlTCL);
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    Out(R3D_VAP_VTE_CNTL, tcl ? R3D_VTX_W0_FMT | R3D_VPORT_ALL_ENA : R3D_VTX_XY_FMT | R3D_VTX_Z_FMT);
    Out(R3D_VAP_PSC_SGN_NORM_CNTL, 0);
    Out(R3D_VAP_PROG_STREAM_CNTL_EXT_0, ext0);
    Out(R3D_VAP_PROG_STREAM_CNTL_EXT_1, ext1);
    Out(R3D_VAP_PVS_FLOW_CNTL_OPC, 0);
    Out(R3D_VAP_GB_VERT_CLIP_ADJ, 0x3f800000UL);
    Out(R3D_VAP_GB_VERT_DISC_ADJ, 0x3f800000UL);
    Out(R3D_VAP_GB_HORZ_CLIP_ADJ, 0x3f800000UL);
    Out(R3D_VAP_GB_HORZ_DISC_ADJ, 0x3f800000UL);
    Out(R3D_VAP_CLIP_CNTL, tcl ? R3D_PS_UCP_MODE_CLIP_AS_TRIFAN : R3D_CLIP_DISABLE);
    return true;
}

/* one stream's half of VAP_PROG_STREAM_CNTL: float streams as v2 wrote them (SIGNED, X's form), the packed colour
 * unsigned and NORMALIZE'd (Gallium's B8G8R8A8_UNORM vertex element) */
#define SF4(vec) ((R3D_DATA_TYPE_FLOAT_4 << R3D_DATA_TYPE_0_SHIFT) | ((UInt32)(vec) << R3D_DST_VEC_LOC_0_SHIFT) | R3D_SIGNED_0)
#define SF3(vec) ((R3D_DATA_TYPE_FLOAT_3 << R3D_DATA_TYPE_0_SHIFT) | ((UInt32)(vec) << R3D_DST_VEC_LOC_0_SHIFT) | R3D_SIGNED_0)
#define SB4(vec) ((R3D_DATA_TYPE_BYTE << R3D_DATA_TYPE_0_SHIFT) | ((UInt32)(vec) << R3D_DST_VEC_LOC_0_SHIFT) | R3D_NORMALIZE_0)
#define SF1(vec) ((R3D_DATA_TYPE_FLOAT_1 << R3D_DATA_TYPE_0_SHIFT) | ((UInt32)(vec) << R3D_DST_VEC_LOC_0_SHIFT) | R3D_SIGNED_0)
#define SF2(vec) ((R3D_DATA_TYPE_FLOAT_2 << R3D_DATA_TYPE_0_SHIFT) | ((UInt32)(vec) << R3D_DST_VEC_LOC_0_SHIFT) | R3D_SIGNED_0)
#define kSwzTex2 SWZ(0, 1, R3D_SWIZZLE_SELECT_FP_ZERO, R3D_SWIZZLE_SELECT_FP_ONE)  /* T2: a TCL buffer's (s, t) -> (s, t, 0, 1) */
#define LAST     R3D_LAST_VEC_0
#define kSwzFog  SWZ(0, R3D_SWIZZLE_SELECT_FP_ZERO, R3D_SWIZZLE_SELECT_FP_ZERO, R3D_SWIZZLE_SELECT_FP_ONE)  /* P1d: f -> (f, 0, 0, 1) */
/* P1d: RS's swizzle for the fog set, Gallium's SWIZ_X001 (r300_update_rs_block) */
#define kRsX001  (R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_K0) | R3D_RS_SEL_R(R3D_RS_SEL_K0) | \
                  R3D_RS_SEL_Q(R3D_RS_SEL_K1))

/* The layouts. Proven: G = v2 SetupCol (position, colour 0: FLOAT_4 each at inputs 0, 2; program 16-17; one colour to
 * temporary 0), T = v2 SetupPathF (+ texture coordinates FLOAT_4 at input 6; program 16-18; RS: colour to temporary 0,
 * coordinates to temporary 1), H = v2 SetupHi (+ colour 1 at input 3; program 24-27; colour 0, colour 1 and coordinates
 * to temporaries 0, 1 and 2). Lean (F1): the same inputs, routing and programs, the streams FLOAT_3 / BYTE x4 with the
 * swizzles above; since P1e a textured layout's lean position is the proven FLOAT_4 (its W: DESIGN.md "P1e"), and only
 * G's lean position is FLOAT_3 with W = 1. VTX_SIZE last, as v2 wrote it. NEW in P1b: L = T + unit 1's coordinates at input 7 (X's EXA mask's),
 * program 32-35, RS: unit 1's coordinates (interpolator 1, from component 4: X's form for its two sets) to temporary 2,
 * both texture units on. NEW in P1d: GF, TF, HF = G, T, H with the fog factor last: one more stream (FLOAT_1 to input
 * 8, swizzled to (f, 0, 0, 1)), which takes the LAST bit; a program that passes it out as the next texture coordinate
 * set (four components, its VSM_VTX_ASSM bit TC0 << set); RS's next interpolator (Gallium's SWIZ_X001) into the next
 * temporary: GF's 1, TF's 2, HF's 3 (the fog programs read it there). Gallium routes fog the same way. NEW in P2c.4:
 * LF = L with the fog factor the same way: stream 4 (as HF's), the third coordinate set, interpolator 2 into temporary
 * 3, program 53-57. NEW in P2d: a vertex buffer's form of G, T and L (vb, a key RV_VB_KEY: RvSeqVbLayout), the same
 * state with the buffer's arrays as its streams (RvVbArrays' order and sizes) and, under C1, the programs at 58 and 62.
 * NEW in T2: a TCL form of G, T and L and of GF, TF and LF (tcl, a key RV_TCL_KEY: RvSeqTclLayout), the same outputs,
 * routing and RS (a fog layout's fog set included: the program writes the factor where the fog layout's program put it),
 * with the TCL streams (no fog stream), a TCL program, the viewport transform, the clipper, and six constants */
static Boolean Layout(int lay, int lean, int vb, int tcl)
{
    UInt32 c0, c1 = 0, c2 = 0, e0, e1, e2 = 0, ofmt0, ofmt1, vsm, ip0, ip1 = 0, ip2 = 0, in0, in1 = 0, in2 = 0, cnt, icnt,
           prog, last;
    int base = RvLayBase(lay), fog = base != lay, tex = base != RV_LAY_G, two, three = 0, nRs, s1;

    gRvWhere = "a vertex layout";
    if (base < 0 || base >= RV_LAY_COUNT || (fog && RvLayFog(base) != lay)) return false;
    lay = base;                                 /* the base layout first, exactly as before P1d; fog's changes after */
    two = lay == RV_LAY_H || lay == RV_LAY_L;
    if (lay == RV_LAY_G) {
        c0 = (lean ? SF3(0) : SF4(0)) | ((lean ? SB4(2) : SF4(2)) | LAST) << 16;
        e0 = (lean ? kSwzPos3 : kSwzXYZW) | (lean ? kSwzBGRA : kSwzXYZW) << 16;
        e1 = kStreamExt1;
        vsm = R3D_INPUT_CNTL_POS | R3D_INPUT_CNTL_COLOR;
        ofmt0 = R3D_VTX_POS_PRESENT | R3D_VTX_COLOR_0_PRESENT;
        ofmt1 = 0;
        ip0 = R3D_RS_COL_PTR(0) | R3D_RS_COL_FMT(R3D_RS_COL_FMT_RGBA);
        in0 = R3D_RS_INST_COL_ID(0) | R3D_RS_INST_COL_CN_WRITE | R3D_RS_INST_COL_ADDR(0);
        cnt = (0UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (1UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        icnt = R3D_INST_COUNT_RS(0);
        prog = kProgPassAt;
        last = prog + 1;
        nRs = 4;
    } else if (lay == RV_LAY_T) {
        c0 = SF4(0) | (lean ? SB4(2) : SF4(2)) << 16;              /* P1e: the position's W, lean too */
        c1 = (lean ? SF3(6) : SF4(6)) | LAST;
        e0 = kSwzXYZW | (lean ? kSwzBGRA : kSwzXYZW) << 16;
        e1 = lean ? kSwzTex3 : kStreamExt1;
        vsm = R3D_INPUT_CNTL_POS | R3D_INPUT_CNTL_COLOR | R3D_INPUT_CNTL_TC0;
        ofmt0 = R3D_VTX_POS_PRESENT | R3D_VTX_COLOR_0_PRESENT;
        ofmt1 = 4UL << R3D_TEX_0_COMP_CNT_SHIFT;
        ip0 = R3D_RS_TEX_PTR(0) | R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_C1) | R3D_RS_SEL_R(R3D_RS_SEL_C2) |
              R3D_RS_SEL_Q(R3D_RS_SEL_C3) | R3D_RS_COL_PTR(0) | R3D_RS_COL_FMT(R3D_RS_COL_FMT_RGBA);
        in0 = R3D_RS_INST_TEX_ID(0) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(1) |
              R3D_RS_INST_COL_ID(0) | R3D_RS_INST_COL_CN_WRITE | R3D_RS_INST_COL_ADDR(0);
        cnt = (4UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (1UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        icnt = R3D_INST_COUNT_RS(0);
        prog = kProgPassAt;
        last = prog + 2;
        nRs = 4;
    } else if (lay == RV_LAY_L) {
        c0 = SF4(0) | (lean ? SB4(2) : SF4(2)) << 16;              /* P1e: the position's W, lean too */
        c1 = (lean ? SF3(6) : SF4(6)) | ((lean ? SF3(7) : SF4(7)) | LAST) << 16;
        e0 = kSwzXYZW | (lean ? kSwzBGRA : kSwzXYZW) << 16;
        e1 = (lean ? kSwzTex3 : kSwzXYZW) | (lean ? kSwzTex3 : kSwzXYZW) << 16;
        vsm = R3D_INPUT_CNTL_POS | R3D_INPUT_CNTL_COLOR | R3D_INPUT_CNTL_TC0 | R3D_INPUT_CNTL_TC1;
        ofmt0 = R3D_VTX_POS_PRESENT | R3D_VTX_COLOR_0_PRESENT;
        ofmt1 = (4UL << R3D_TEX_0_COMP_CNT_SHIFT) | (4UL << R3D_TEX_1_COMP_CNT_SHIFT);
        ip0 = R3D_RS_TEX_PTR(0) | R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_C1) | R3D_RS_SEL_R(R3D_RS_SEL_C2) |
              R3D_RS_SEL_Q(R3D_RS_SEL_C3) | R3D_RS_COL_PTR(0) | R3D_RS_COL_FMT(R3D_RS_COL_FMT_RGBA);
        ip1 = R3D_RS_TEX_PTR(4) | R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_C1) | R3D_RS_SEL_R(R3D_RS_SEL_C2) |
              R3D_RS_SEL_Q(R3D_RS_SEL_C3);
        in0 = R3D_RS_INST_TEX_ID(0) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(1) |
              R3D_RS_INST_COL_ID(0) | R3D_RS_INST_COL_CN_WRITE | R3D_RS_INST_COL_ADDR(0);
        in1 = R3D_RS_INST_TEX_ID(1) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(2);
        cnt = (8UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (1UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        icnt = R3D_INST_COUNT_RS(1);
        prog = kProgLAt;
        last = prog + 3;
        nRs = 6;
    } else {
        c0 = SF4(0) | (lean ? SB4(2) : SF4(2)) << 16;              /* P1e: the position's W, lean too */
        c1 = (lean ? SB4(3) : SF4(3)) | ((lean ? SF3(6) : SF4(6)) | LAST) << 16;
        e0 = kSwzXYZW | (lean ? kSwzBGRA : kSwzXYZW) << 16;
        e1 = (lean ? kSwzBGRA : kSwzXYZW) | (lean ? kSwzTex3 : kSwzXYZW) << 16;
        vsm = R3D_INPUT_CNTL_POS | R3D_INPUT_CNTL_COLOR | R3D_INPUT_CNTL_TC0;
        ofmt0 = R3D_VTX_POS_PRESENT | R3D_VTX_COLOR_0_PRESENT | R3D_VTX_COLOR_1_PRESENT;
        ofmt1 = 4UL << R3D_TEX_0_COMP_CNT_SHIFT;
        ip0 = R3D_RS_TEX_PTR(0) | R3D_RS_SEL_S(R3D_RS_SEL_C0) | R3D_RS_SEL_T(R3D_RS_SEL_C1) | R3D_RS_SEL_R(R3D_RS_SEL_C2) |
              R3D_RS_SEL_Q(R3D_RS_SEL_C3) | R3D_RS_COL_PTR(0) | R3D_RS_COL_FMT(R3D_RS_COL_FMT_RGBA);
        ip1 = R3D_RS_COL_PTR(1) | R3D_RS_COL_FMT(R3D_RS_COL_FMT_RGBA);
        in0 = R3D_RS_INST_COL_ID(0) | R3D_RS_INST_COL_CN_WRITE | R3D_RS_INST_COL_ADDR(0) |
              R3D_RS_INST_TEX_ID(0) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(2);
        in1 = R3D_RS_INST_COL_ID(1) | R3D_RS_INST_COL_CN_WRITE | R3D_RS_INST_COL_ADDR(1);
        cnt = (4UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (2UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        icnt = R3D_INST_COUNT_RS(1);
        prog = kProgHiAt;
        last = prog + 3;
        nRs = 6;
    }
    if (fog && lay == RV_LAY_G) {               /* GF: stream 2; coordinate set 0 = (f, 0, 0, 1) on interpolator 0 */
        c0 &= ~(LAST << 16);
        c1 = SF1(8) | LAST;
        e1 = kSwzFog;
        vsm |= R3D_INPUT_CNTL_TC0;
        ofmt1 = 4UL << R3D_TEX_0_COMP_CNT_SHIFT;
        ip0 |= R3D_RS_TEX_PTR(0) | kRsX001;
        in0 |= R3D_RS_INST_TEX_ID(0) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(1);
        cnt = (4UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (1UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        prog = kProgGFAt;
        last = prog + 2;
    } else if (fog && lay == RV_LAY_T) {        /* TF: stream 3; set 1 on interpolator 1, from component 4 */
        c1 = (c1 & ~LAST) | (SF1(8) | LAST) << 16;
        e1 = (e1 & 0xFFFFUL) | kSwzFog << 16;
        vsm |= R3D_INPUT_CNTL_TC1;
        ofmt1 |= 4UL << R3D_TEX_1_COMP_CNT_SHIFT;
        ip1 = R3D_RS_TEX_PTR(4) | kRsX001;
        in1 = R3D_RS_INST_TEX_ID(1) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(2);
        cnt = (8UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (1UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        icnt = R3D_INST_COUNT_RS(1);
        prog = kProgTFAt;
        last = prog + 3;
        two = 1;
        nRs = 6;
    } else if (fog && lay == RV_LAY_L) {        /* P2c.4, LF: stream 4 (PROG_STREAM_CNTL_2, as HF's); set 2 on
                                                 * interpolator 2, from component 8, into temporary 3 */
        c1 &= ~(LAST << 16);
        c2 = SF1(8) | LAST;
        e2 = kSwzFog;
        vsm |= R3D_INPUT_CNTL_TC2;
        ofmt1 |= 4UL << R3D_TEX_2_COMP_CNT_SHIFT;
        ip2 = R3D_RS_TEX_PTR(8) | kRsX001;
        in2 = R3D_RS_INST_TEX_ID(2) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(3);
        cnt = (12UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (1UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        icnt = R3D_INST_COUNT_RS(2);
        prog = kProgLFAt;
        last = prog + 4;
        three = 1;
        nRs = 8;
    } else if (fog) {                           /* HF: stream 4 (PROG_STREAM_CNTL_2); set 1 on interpolator 1, beside
                                                 * colour 1 */
        c1 &= ~(LAST << 16);
        c2 = SF1(8) | LAST;
        e2 = kSwzFog;
        vsm |= R3D_INPUT_CNTL_TC1;
        ofmt1 |= 4UL << R3D_TEX_1_COMP_CNT_SHIFT;
        ip1 |= R3D_RS_TEX_PTR(4) | kRsX001;
        in1 |= R3D_RS_INST_TEX_ID(1) | R3D_RS_INST_TEX_CN_WRITE | R3D_RS_INST_TEX_ADDR(3);
        cnt = (8UL << R3D_RS_COUNT_IT_COUNT_SHIFT) | (2UL << R3D_RS_COUNT_IC_COUNT_SHIFT) | R3D_RS_COUNT_HIRES_EN;
        prog = kProgHFAt;
        last = prog + 4;
    }
    if (vb) {                                   /* P2d: the buffer's arrays in place of the embedded vertex */
        int w1 = RV_VB_C2(vb) && lay != RV_LAY_G;
        if (fog || !RvVbKeyOK(lay, vb)) return false;
        c0 = (w1 ? SF3(0) : SF4(0)) | SB4(2) << 16;
        e0 = (w1 ? kSwzPos3 : kSwzXYZW) | (lay == RV_LAY_G ? kSwzBGRA : kVbColSwz[RV_VB_COL(vb)]) << 16;
        if (lay == RV_LAY_G) {
            c0 |= LAST << 16;
        } else if (lay == RV_LAY_T) {
            c1 = SF4(6) | LAST;
            e1 = kSwzVbTex0;
            prog = w1 ? kProgPassAt : RV_PROG_VB2_AT;
            last = prog + (w1 ? 2 : 3);
        } else {
            c1 = SF4(6) | (SF3(7) | LAST) << 16;
            e1 = kSwzVbTex0 | kSwzTex3 << 16;
            prog = w1 ? kProgLAt : RV_PROG_VB1_AT;
            last = prog + (w1 ? 3 : 4);
        }
    }
    s1 = tex || fog;                            /* PROG_STREAM_CNTL_1 holds a stream */
    if (tcl) {                                  /* T2: the immediate TCL vertex (RvTclPut): position FLOAT_4 (x, y, z, w),
                                                 * colour packed, each unit's (s, t, q) FLOAT_3 widened to (s, t, 0, q); a TCL
                                                 * buffer (RvTclArrays): position FLOAT_3 (w = 1), colour by its rule (G: as
                                                 * it is, as P2d's G takes it), each unit's (s, t) FLOAT_2 widened to
                                                 * (s, t, 0, 1). No fog stream */
        int src = RV_TCL_SRC(tcl), fm = RV_TCL_FOGM(tcl);
        UInt32 tc = src ? SF2(6) : SF3(6), tc1 = src ? SF2(7) : SF3(7), swz = src ? kSwzTex2 : kSwzTex3;
        if (vb || (fm != RV_TCL_FOG_NONE) != fog || TclAt(lay, fm) < 0) return false;
        c0 = (src ? SF3(0) : SF4(0)) | SB4(2) << 16;
        e0 = (src ? kSwzPos3 : kSwzXYZW) | (src && lay != RV_LAY_G ? kVbColSwz[RV_TCL_COL(tcl)] : kSwzBGRA) << 16;
        c1 = c2 = e2 = 0;
        e1 = kStreamExt1;
        if (lay == RV_LAY_G) {
            c0 |= LAST << 16;
        } else if (lay == RV_LAY_T) {
            c1 = tc | LAST;
            e1 = swz;
        } else {
            c1 = tc | (tc1 | LAST) << 16;
            e1 = swz | swz << 16;
        }
        s1 = tex;
        prog = (UInt32)TclAt(lay, fm);
        last = prog + (UInt32)TclLen(lay, fm) - 1;
    }
    if (!VapBlock(vsm, e0, e1, tcl != 0)) return false;
    if (!Fifo(s1 ? (c2 ? 12 : 10) : 9)) return false;
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    Out(R3D_VAP_PROG_STREAM_CNTL_0, c0);
    if (s1) Out(R3D_VAP_PROG_STREAM_CNTL_1, c1);
    if (c2) {                                   /* P1d: HF's fifth stream */
        Out(R3D_VAP_PROG_STREAM_CNTL_2, c2);
        Out(R3D_VAP_PROG_STREAM_CNTL_EXT_2, e2);
    }
    Out(R3D_VAP_PVS_CONST_CNTL, R3D_PVS_CONST_BASE_OFFSET(0) | R3D_PVS_MAX_CONST_ADDR(tcl ? RV_TCL_NCONST - 1 : 3));
    Out(R3D_VAP_PVS_CODE_CNTL_0, (prog << R3D_PVS_FIRST_INST_SHIFT) | (last << R3D_PVS_XYZW_VALID_INST_SHIFT) |
                                 (last << R3D_PVS_LAST_INST_SHIFT));
    Out(R3D_VAP_PVS_CODE_CNTL_1, last << R3D_PVS_LAST_VTX_SRC_INST_SHIFT);
    Out(R3D_VAP_OUT_VTX_FMT_0, ofmt0);
    Out(R3D_VAP_OUT_VTX_FMT_1, ofmt1);
    Out(R3D_TX_INVALTAGS, 0);
    Out(R3D_TX_ENABLE, lay == RV_LAY_L ? R3D_TEX_0_ENABLE | R3D_TEX_1_ENABLE : tex ? R3D_TEX_0_ENABLE : 0);
    if (!Fifo(nRs)) return false;
    Out(R3D_RS_IP_0, ip0);
    if (two) Out(R3D_RS_IP_1, ip1);
    if (three) Out(R3D_RS_IP_2, ip2);           /* P2c.4: LF's fog set */
    Out(R3D_RS_INST_0, in0);
    if (two) Out(R3D_RS_INST_1, in1);
    if (three) Out(R3D_RS_INST_2, in2);
    Out(R3D_RS_COUNT, cnt);
    Out(R3D_RS_INST_COUNT, icnt);
    if (!Fifo(1)) return false;
    Out(R3D_VAP_VTX_SIZE, (UInt32)RvLayDwords(fog ? RvLayFog(lay) : lay, tcl ? tcl : lean));
    return true;
}

Boolean RvSeqLayout(int lay, int lean)
{
    return Layout(lay, lean, 0, 0);
}

/* P2d: layout lay (G, T or L) drawing from a vertex buffer of key k: false for a pair RvVbKeyOK refuses */
Boolean RvSeqVbLayout(int lay, int key)
{
    if (key < 2 || key >= RV_VB_KEYS) return false;
    return Layout(lay, 0, key, 0);
}

/* ---- TCL's T2 (TCL.md sections 3, 6 and 12) ------------------------------------------------------------------------ */

/* the twelve TCL programs into the PVS (TclProg, TclAt), behind a PVS_STATE_FLUSH: no vertex of an earlier draw may
 * still be running code while it is replaced (r300_reg.h's note on 0x2284; Gallium flushes before each vertex shader
 * upload) */
static Boolean TclLoad(void)
{
    static const int kB[3] = { RV_LAY_G, RV_LAY_T, RV_LAY_L };
    UInt32 w[4 * 12];
    int f, b, n;
    gRvWhere = "the TCL programs";
    if (!Fifo(1)) return false;
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    for (f = RV_TCL_FOG_NONE; f <= RV_TCL_FOG_EXP2; f++)
        for (b = 0; b < 3; b++) {
            n = TclProg(kB[b], f, w);
            if (!n || !OutBlock(R3D_PVS_VECTOR_INST_INDEX(TclAt(kB[b], f)), w, 4 * n)) return false;
        }
    gTclLoaded = 1;
    return true;
}

/* layout lay (G, T or L, or GF, TF or LF when the key computes fog) for TCL key k: false for a pair RvTclKeyOK refuses.
 * The TCL programs go first when none has gone since the last RvSeqInit3D */
Boolean RvSeqTclLayout(int lay, int key)
{
    if (!RvTclKeyOK(lay, key)) return false;
    if (!gTclLoaded && !TclLoad()) return false;
    return Layout(lay, 0, 0, key);
}

/* the TCL programs' constants (RvTclConsts) into PVS constants 0-5: the PVS state flushed first, as Gallium's pvs_flush
 * atom goes before its vs_constants (so no vertex still in the PVS reads the new values), then PVS_CONST_CNTL as the
 * TCL layouts write it, then the vectors through the index and data registers the programs go through (X's composite
 * loads its constants there, at R300_PVS_VECTOR_CONST_INDEX) */
Boolean RvSeqTclConsts(const UInt32 w[RV_TCL_CONST_WORDS])
{
    gRvWhere = "the TCL constants";
    if (!Fifo(2)) return false;
    Out(R3D_VAP_PVS_STATE_FLUSH_REG, 0);
    Out(R3D_VAP_PVS_CONST_CNTL, R3D_PVS_CONST_BASE_OFFSET(0) | R3D_PVS_MAX_CONST_ADDR(RV_TCL_NCONST - 1));
    return OutBlock(R3D_PVS_VECTOR_CONST_INDEX(0), w, RV_TCL_CONST_WORDS);
}

/* the viewport transform's six values (x scale, x offset, y scale, y offset, z scale, z offset), Gallium's registers in
 * Gallium's order (r300_emit_viewport_state). Read only under a TCL layout's VTE_CNTL */
Boolean RvSeqTclViewport(const UInt32 v[RV_TCL_VP_WORDS])
{
    gRvWhere = "the TCL viewport";
    if (!Fifo(6)) return false;
    Out(R3D_SE_VPORT_XSCALE, v[0]);
    Out(R3D_SE_VPORT_XOFFSET, v[1]);
    Out(R3D_SE_VPORT_YSCALE, v[2]);
    Out(R3D_SE_VPORT_YOFFSET, v[3]);
    Out(R3D_SE_VPORT_ZSCALE, v[4]);
    Out(R3D_SE_VPORT_ZOFFSET, v[5]);
    return true;
}

/* ---- fragment programs (3D Test v2's FProg and LoadFP: Gallium's register order) -------------------------------- */
typedef struct {
    UInt32 config, pixsize, codeOffset, codeAddr3;
    int    nTex;
    UInt32 tex[2];
    int    nAlu;
    UInt32 rgbInst[4], rgbAddr[4], alphaInst[4], alphaAddr[4];     /* P1d: four (DECAL_F's) */
} FProg;

#define kRGB (R3D_ALU_RGB_MASK_R | R3D_ALU_RGB_MASK_G | R3D_ALU_RGB_MASK_B)
#define RGBI(a, b, c) (R3D_ALU_RGB_SEL_A(a) | R3D_ALU_RGB_SEL_B(b) | R3D_ALU_RGB_SEL_C(c) | R3D_ALU_RGB_OP(R3D_ALU_RGB_OP_MAD))
#define ALPI(a, b, c) (R3D_ALU_ALPHA_SEL_A(a) | R3D_ALU_ALPHA_SEL_B(b) | R3D_ALU_ALPHA_SEL_C(c) | \
                       R3D_ALU_ALPHA_OP(R3D_ALU_ALPHA_OP_MAD))
#define RADDR(a0, a1, a2, d) (R3D_ALU_RGB_ADDR0(a0) | R3D_ALU_RGB_ADDR1(a1) | R3D_ALU_RGB_ADDR2(a2) | R3D_ALU_RGB_ADDRD(d))
#define AADDR(a0, a1, a2, d) (R3D_ALU_ALPHA_ADDR0(a0) | R3D_ALU_ALPHA_ADDR1(a1) | R3D_ALU_ALPHA_ADDR2(a2) | \
                              R3D_ALU_ALPHA_ADDRD(d))
#define kOneNode(alu) (R3D_ALU_START(0) | R3D_ALU_SIZE(alu) | R3D_TEX_START(0) | R3D_TEX_SIZE(0) | R3D_RGBA_OUT)
#define kOffs(alu) (R3D_ALU_CODE_OFFSET(0) | R3D_ALU_CODE_SIZE(alu) | R3D_TEX_CODE_OFFSET(0) | R3D_TEX_CODE_SIZE(0))
#define kTexProj(a) (R3D_TEX_SRC_ADDR(a) | R3D_TEX_DST_ADDR(a) | R3D_TEX_ID(0) | R3D_TEX_INST(R3D_TEX_INST_PROJ))
/* P1b: two TEX instructions in the node (sizes are counts - 1, as kOneNode's 0 is one instruction); unit 1's TXP */
#define kNode2(alu) (R3D_ALU_START(0) | R3D_ALU_SIZE(alu) | R3D_TEX_START(0) | R3D_TEX_SIZE(1) | R3D_RGBA_OUT)
#define kOffs2(alu) (R3D_ALU_CODE_OFFSET(0) | R3D_ALU_CODE_SIZE(alu) | R3D_TEX_CODE_OFFSET(0) | R3D_TEX_CODE_SIZE(1))
#define kTexProj1(a) (R3D_TEX_SRC_ADDR(a) | R3D_TEX_DST_ADDR(a) | R3D_TEX_ID(1) | R3D_TEX_INST(R3D_TEX_INST_PROJ))
/* a two-unit program (layout L's routing: colour 0 in temporary 0, unit 0's coordinates in 1, unit 1's in 2):
 *   TEX: temporary 1 = TXP(unit 0, temporary 1); temporary 2 = TXP(unit 1, temporary 2);
 *   ALU 0, stage 0: temporary 0 = texel 0 x colour 0, clamped, colour and alpha (colour 0: white for None, kd for
 *                   Modulate, the vertex's alpha), the colour x2 when s0x2;
 *   ALU 1, stage 1: out = temporary 0 x texel 1, clamped, the colour x2 when s1x2.
 * x2 is the RGB output modifier (MUL2), which the ALU applies before its clamp; alpha is never x2 (R200_3D). P1g (R3):
 * kLmA's stage 1 adds, out = temporary 0 x 1 + texel 1 (R200_3D's operation 2: R0 x (1 - 0) + R1, code+0xB12C), its
 * alpha as kLm's (R0a x R1a: a unit-1 texture without alpha reads 1) */
#define kLmI(s0x2, s1rgb, s1x2) { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 2, kOffs2(1), kNode2(1), 2, \
      { kTexProj(1), kTexProj1(2) }, 2, \
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP | (s0x2), \
        (s1rgb) | R3D_ALU_RGB_CLAMP | (s1x2) }, \
      { RADDR(1, 0, 0, 0) | R3D_ALU_RGB_WMASK(kRGB), RADDR(0, 2, 0, 0) | R3D_ALU_RGB_OMASK(kRGB) }, \
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP, \
        ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP }, \
      { AADDR(1, 0, 0, 0) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), \
        AADDR(0, 2, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } }
#define kLm(s0x2, s1x2)  kLmI(s0x2, RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0), s1x2)
#define kLmA(s0x2, s1x2) kLmI(s0x2, RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_SRC1_RGB), s1x2)
/* P1d: fog's two instructions, after a program whose result (clamped, colour and alpha) it left in temporary r, with
 * the factor (f, 0, 0, 1) in temporary q (the fog layout's RS) and the fog colour F in constant 0 (RvSeqFogColor):
 *   1: r.rgb = r.rgb x 1 + (-F.rgb), not clamped (negative where F is brighter); its alpha half writes nothing
 *   2: out.rgb = q.xxx x r.rgb + F.rgb, clamped; out.a = r.a x 1 + 0, clamped
 * so out.rgb = f x c + (1 - f) x F, GL's fog blend (r200_fog.md section 4, the inferences), and the alpha as without
 * fog: R200_3D fogs the colour after the texture combine and Highlight, before the alpha test and blending */
#define FOG_RGB1      (RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_SRC2_RGB) | \
                       R3D_ALU_RGB_MOD_C(R3D_ALU_RGB_MOD_NEG))
#define FOG_RADDR1(r) (RADDR(r, 0, R3D_ALU_RGB_CONST(0), r) | R3D_ALU_RGB_WMASK(kRGB))
#define FOG_ALP1      ALPI(R3D_ALU_ALPHA_0_0, R3D_ALU_ALPHA_0_0, R3D_ALU_ALPHA_0_0)
#define FOG_AADDR1    AADDR(0, 0, 0, 0)
#define FOG_RGB2      (RGBI(R3D_ALU_RGB_SRC0_RRR, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_SRC2_RGB) | R3D_ALU_RGB_CLAMP)
#define FOG_RADDR2(r, q) (RADDR(q, r, R3D_ALU_RGB_CONST(0), 0) | R3D_ALU_RGB_OMASK(kRGB))
#define FOG_ALP2      (ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP)
#define FOG_AADDR2(r) (AADDR(r, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A))
/* P1d: TEX_F and TEX2_F (TF's routing: colour 0 in temporary 0, the coordinates in 1, the factor in 2): TEX's (or TEX2's)
 * instruction into temporary 1, then fog with r = 1, q = 2. P1g: kTexFA's first alpha instruction is the caller's
 * (TEXCA_F: colour 0's alpha alone, source 1 x 1) */
#define kTexFA(omod, alp0) { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 2, kOffs(2), kOneNode(2), 1, { kTexProj(1) }, 3, \
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP | (omod), FOG_RGB1, \
        FOG_RGB2 }, \
      { RADDR(1, 0, 0, 1) | R3D_ALU_RGB_WMASK(kRGB), FOG_RADDR1(1), FOG_RADDR2(1, 2) }, \
      { (alp0) | R3D_ALU_ALPHA_CLAMP, FOG_ALP1, FOG_ALP2 }, \
      { AADDR(1, 0, 0, 1) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), FOG_AADDR1, FOG_AADDR2(1) } }
#define kTexF(omod) kTexFA(omod, ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0))
/* P2c.4: the two-unit programs' fog forms (LF's routing: colour 0 in temporary 0, unit 0's coordinates in 1, unit 1's
 * in 2, the factor in 3): kLmI's stage 0 into temporary 0 as before; its stage 1 into temporary 1 (texel 0, already
 * read) instead of out, colour and alpha; then fog with r = 1, q = 3. Stage 0 without x2 (OpenGL's unit 0) */
#define kLmFI(s1rgb, s1x2) { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 3, kOffs2(3), kNode2(3), 2, \
      { kTexProj(1), kTexProj1(2) }, 4, \
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP, \
        (s1rgb) | R3D_ALU_RGB_CLAMP | (s1x2), FOG_RGB1, FOG_RGB2 }, \
      { RADDR(1, 0, 0, 0) | R3D_ALU_RGB_WMASK(kRGB), RADDR(0, 2, 0, 1) | R3D_ALU_RGB_WMASK(kRGB), FOG_RADDR1(1), \
        FOG_RADDR2(1, 3) }, \
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP, \
        ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP, FOG_ALP1, FOG_ALP2 }, \
      { AADDR(1, 0, 0, 0) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), \
        AADDR(0, 2, 0, 1) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), FOG_AADDR1, FOG_AADDR2(1) } }
#define kLmMulRGB RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0)
#define kLmAddRGB RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_SRC1_RGB)

static const FProg kFProg[RV_FP_COUNT] = {
    /* COL (v2 kFpCol): out = colour 0 */
    { 0, 0, kOffs(0), kOneNode(0), 0, { 0 }, 1,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP },
      { RADDR(0, 0, 0, 0) | R3D_ALU_RGB_OMASK(kRGB) },
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP },
      { AADDR(0, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } },
    /* TEX (v2 SetupPathF with C2's TXP): temporary 1 = TXP(temporary 1); out = texel x colour 0 */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 1, kOffs(0), kOneNode(0), 1, { kTexProj(1) }, 1,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP },
      { RADDR(1, 0, 0, 0) | R3D_ALU_RGB_OMASK(kRGB) },
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP },
      { AADDR(1, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } },
    /* HI (v2 kFpHi, TXP instead of LD): out.rgb = texel x colour 0 + colour 1, out.a = texel.a x colour 0.a */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 2, kOffs(0), kOneNode(0), 1, { kTexProj(2) }, 1,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_SRC2_RGB) | R3D_ALU_RGB_CLAMP },
      { RADDR(2, 0, 1, 0) | R3D_ALU_RGB_OMASK(kRGB) },
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP },
      { AADDR(2, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } },
    /* DECAL (R1, new; T's routing, v2 H2's encoding rules): temporary 1 = TXP(temporary 1);
     *   0: t2.rgb = texel.rgb x 1 + (-c0.rgb)                 (not clamped: negative where c0 is brighter)
     *   1: out.rgb = texel.aaa x t2 + c0.rgb, out.a = c0.a     (clamped; texel.aaa is source 0 in both lists) */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 2, kOffs(1), kOneNode(1), 1, { kTexProj(1) }, 2,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_SRC1_RGB) | R3D_ALU_RGB_MOD_C(R3D_ALU_RGB_MOD_NEG),
        RGBI(R3D_ALU_RGB_SRC0_AAA, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_SRC2_RGB) | R3D_ALU_RGB_CLAMP },
      { RADDR(1, 0, 0, 2) | R3D_ALU_RGB_WMASK(kRGB),
        RADDR(1, 2, 0, 0) | R3D_ALU_RGB_OMASK(kRGB) },
      { ALPI(R3D_ALU_ALPHA_0_0, R3D_ALU_ALPHA_0_0, R3D_ALU_ALPHA_0_0),
        ALPI(R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP },
      { AADDR(0, 0, 0, 0),
        AADDR(1, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } },
    /* P1b (kLm above). LM: no x2 (tag 1039 off); LM2: stage 1 x2 (UT's lightmaps); LMM2: both stages x2 (Modulate
     * under 1039) */
    kLm(0, 0),
    kLm(0, R3D_ALU_RGB_OMOD_MUL2),
    kLm(R3D_ALU_RGB_OMOD_MUL2, R3D_ALU_RGB_OMOD_MUL2),
    /* TEX2 (P1b): TEX with its colour x2 (one texture, Modulate under 1039: R200_3D's stage 0 rule) */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 1, kOffs(0), kOneNode(0), 1, { kTexProj(1) }, 1,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP | R3D_ALU_RGB_OMOD_MUL2 },
      { RADDR(1, 0, 0, 0) | R3D_ALU_RGB_OMASK(kRGB) },
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP },
      { AADDR(1, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } },
    /* P1d, the fog forms (FOG_* above). COL_F (GF: colour 0 in temporary 0, the factor in 1): temporary 0 = clamp(colour
     * 0), then fog with r = 0, q = 1 */
    { 0, 1, kOffs(2), kOneNode(2), 0, { 0 }, 3,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP, FOG_RGB1, FOG_RGB2 },
      { RADDR(0, 0, 0, 0) | R3D_ALU_RGB_WMASK(kRGB), FOG_RADDR1(0), FOG_RADDR2(0, 1) },
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP, FOG_ALP1, FOG_ALP2 },
      { AADDR(0, 0, 0, 0) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), FOG_AADDR1, FOG_AADDR2(0) } },
    /* TEX_F */
    kTexF(0),
    /* HI_F (HF: colour 0 in 0, colour 1 in 1, the coordinates in 2, the factor in 3): HI's instruction into
     * temporary 2, then fog with r = 2, q = 3 */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 3, kOffs(2), kOneNode(2), 1, { kTexProj(2) }, 3,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_SRC2_RGB) | R3D_ALU_RGB_CLAMP, FOG_RGB1, FOG_RGB2 },
      { RADDR(2, 0, 1, 2) | R3D_ALU_RGB_WMASK(kRGB), FOG_RADDR1(2), FOG_RADDR2(2, 3) },
      { ALPI(R3D_ALU_ALPHA_SRC0_A, R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP, FOG_ALP1, FOG_ALP2 },
      { AADDR(2, 0, 0, 2) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), FOG_AADDR1, FOG_AADDR2(2) } },
    /* DECAL_F (TF: colour 0 in 0, the coordinates in 1, the factor in 2): DECAL's two instructions with temporary 3 as
     * their scratch and result, then fog with r = 3, q = 2 */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 3, kOffs(3), kOneNode(3), 1, { kTexProj(1) }, 4,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_1_0, R3D_ALU_RGB_SRC1_RGB) | R3D_ALU_RGB_MOD_C(R3D_ALU_RGB_MOD_NEG),
        RGBI(R3D_ALU_RGB_SRC0_AAA, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_SRC2_RGB) | R3D_ALU_RGB_CLAMP, FOG_RGB1, FOG_RGB2 },
      { RADDR(1, 0, 0, 3) | R3D_ALU_RGB_WMASK(kRGB),
        RADDR(1, 3, 0, 3) | R3D_ALU_RGB_WMASK(kRGB), FOG_RADDR1(3), FOG_RADDR2(3, 2) },
      { ALPI(R3D_ALU_ALPHA_0_0, R3D_ALU_ALPHA_0_0, R3D_ALU_ALPHA_0_0),
        ALPI(R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP, FOG_ALP1, FOG_ALP2 },
      { AADDR(0, 0, 0, 0),
        AADDR(1, 0, 0, 3) | R3D_ALU_ALPHA_WMASK(R3D_ALU_ALPHA_MASK_A), FOG_AADDR1, FOG_AADDR2(3) } },
    /* TEX2_F: TEX_F with TEX2's x2 */
    kTexF(R3D_ALU_RGB_OMOD_MUL2),
    /* P1g TEXCA: TEX with out.a = colour 0's alpha x 1 (source 1 is colour 0, as TEX's addresses route it): a bitmap
     * whose texel alpha R200_3D's combiner does not read (R2) */
    { (0UL << R3D_NLEVEL_SHIFT) | R3D_FIRST_TEX, 1, kOffs(0), kOneNode(0), 1, { kTexProj(1) }, 1,
      { RGBI(R3D_ALU_RGB_SRC0_RGB, R3D_ALU_RGB_SRC1_RGB, R3D_ALU_RGB_0_0) | R3D_ALU_RGB_CLAMP },
      { RADDR(1, 0, 0, 0) | R3D_ALU_RGB_OMASK(kRGB) },
      { ALPI(R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0) | R3D_ALU_ALPHA_CLAMP },
      { AADDR(1, 0, 0, 0) | R3D_ALU_ALPHA_OMASK(R3D_ALU_ALPHA_MASK_A) } },
    /* TEXCA_F: TEX_F with TEXCA's alpha */
    kTexFA(0, ALPI(R3D_ALU_ALPHA_SRC1_A, R3D_ALU_ALPHA_1_0, R3D_ALU_ALPHA_0_0)),
    /* P1g, the two-unit programs R3 and R4 add (kLm, kLmA): LMS0 stage 0 x2 alone; LMA, LMA2, LMSA, LMMA2 the add */
    kLm(R3D_ALU_RGB_OMOD_MUL2, 0),
    kLmA(0, 0),
    kLmA(0, R3D_ALU_RGB_OMOD_MUL2),
    kLmA(R3D_ALU_RGB_OMOD_MUL2, 0),
    kLmA(R3D_ALU_RGB_OMOD_MUL2, R3D_ALU_RGB_OMOD_MUL2),
    /* P2c.4: LM_F, LMA_F, LM2_F, LMA2_F (kLmFI above: OpenGL's two units under fog) */
    kLmFI(kLmMulRGB, 0),
    kLmFI(kLmAddRGB, 0),
    kLmFI(kLmMulRGB, R3D_ALU_RGB_OMOD_MUL2),
    kLmFI(kLmAddRGB, R3D_ALU_RGB_OMOD_MUL2),
};

/* P1d: the fog colour into fragment-program constant 0, the fog programs' F: X, Y, Z = PP_FOG_COLOR's red, green and
 * blue over 255, W = 0 (never read), each as Gallium writes a constant on R300 (r300_emit_fs_constants: pack_float24) */
Boolean RvSeqFogColor(UInt32 rgb)
{
    gRvWhere = "the fog colour";
    if (!Fifo(4)) return false;
    Out(R3D_PFS_PARAM_0_X, RvFloat24((float)((rgb >> 16) & 0xFFUL) / 255.0f));
    Out(R3D_PFS_PARAM_0_Y, RvFloat24((float)((rgb >> 8) & 0xFFUL) / 255.0f));
    Out(R3D_PFS_PARAM_0_Z, RvFloat24((float)(rgb & 0xFFUL) / 255.0f));
    Out(R3D_PFS_PARAM_0_W, 0);
    return true;
}

/* P2c.4: polygon offset (Gallium r300's rasterizer state): the four words from FRONT_SCALE, then the enable for front
 * and back faces (the kernel's r300_reg.h: "3 when GL_POLYGON_OFFSET_FILL is on"); off, the enable 0 alone (RvSeqInit3D
 * leaves it 0) */
Boolean RvSeqPolyOffset(int on, const UInt32 w[4])
{
    gRvWhere = "the polygon offset";
    if (!Fifo(on ? 5 : 1)) return false;
    if (on) {
        Out(R3D_SU_POLY_OFFSET_FRONT_SCALE, w[0]);
        Out(R3D_SU_POLY_OFFSET_FRONT_OFFSET, w[1]);
        Out(R3D_SU_POLY_OFFSET_BACK_SCALE, w[2]);
        Out(R3D_SU_POLY_OFFSET_BACK_OFFSET, w[3]);
    }
    Out(R3D_SU_POLY_OFFSET_ENABLE, on ? R3D_POLY_OFFSET_FRONT | R3D_POLY_OFFSET_BACK : 0);
    return true;
}

Boolean RvSeqFP(int fp)
{
    const FProg *p = &kFProg[fp];
    int i;
    gRvWhere = "a fragment program";
    if (!Fifo(8 + 4 * p->nAlu + p->nTex)) return false;
    Out(R3D_US_CONFIG, p->config);
    Out(R3D_US_PIXSIZE, p->pixsize);
    Out(R3D_US_CODE_OFFSET, p->codeOffset);
    Out(R3D_US_CODE_ADDR_0, 0);
    Out(R3D_US_CODE_ADDR_1, 0);
    Out(R3D_US_CODE_ADDR_2, 0);
    Out(R3D_US_CODE_ADDR_3, p->codeAddr3);
    for (i = 0; i < p->nAlu; i++) Out(R3D_US_ALU_RGB_INST_0 + 4UL * (UInt32)i, p->rgbInst[i]);
    for (i = 0; i < p->nAlu; i++) Out(R3D_US_ALU_RGB_ADDR_0 + 4UL * (UInt32)i, p->rgbAddr[i]);
    for (i = 0; i < p->nAlu; i++) Out(R3D_US_ALU_ALPHA_INST_0 + 4UL * (UInt32)i, p->alphaInst[i]);
    for (i = 0; i < p->nAlu; i++) Out(R3D_US_ALU_ALPHA_ADDR_0 + 4UL * (UInt32)i, p->alphaAddr[i]);
    for (i = 0; i < p->nTex; i++) Out(R3D_US_TEX_INST_0 + 4UL * (UInt32)i, p->tex[i]);
    Out(R3D_US_OUT_FMT_0, kOutFmtARGB);
    return true;
}

/* ---- the target, Z, and the per-draw state ----------------------------------------------------------------------- */

/* v2's TargetF without its blend write: the scissors (X's 1440 offset) = the whole back buffer, so no 3D write can
 * leave it; RB3D_COLOROFFSET0/COLORPITCH0 (pitch in pixels | format). off: a VRAM offset (the GPU gets it + gRvFbBase) */
Boolean RvSeqTarget(UInt32 off, UInt32 pitchPx, UInt32 cfmt, int w, int h)
{
    gRvWhere = "the target";
    if (!Fifo(4)) return false;
    Out(R3D_SC_SCISSOR0, ((UInt32)R3D_SCISSOR_OFFSET << R3D_SCISSOR_X_SHIFT) | ((UInt32)R3D_SCISSOR_OFFSET << R3D_SCISSOR_Y_SHIFT));
    Out(R3D_SC_SCISSOR1, ((UInt32)(w + R3D_SCISSOR_OFFSET - 1) << R3D_SCISSOR_X_SHIFT) |
                         ((UInt32)(h + R3D_SCISSOR_OFFSET - 1) << R3D_SCISSOR_Y_SHIFT));
    Out(R3D_RB3D_COLOROFFSET0, off + gRvFbBase);
    Out(R3D_RB3D_COLORPITCH0, pitchPx | cfmt);
    return true;
}

/* P1d: the scissors alone, to [x0, x1) x [y0, y1) of the target (inclusive registers, X's 1440 offset, as RvSeqTarget
 * writes them): the scaled present's destination on the screen */
Boolean RvSeqScissor(int x0, int y0, int x1, int y1)
{
    gRvWhere = "the scissor";
    if (x1 <= x0 || y1 <= y0) return false;
    if (!Fifo(2)) return false;
    Out(R3D_SC_SCISSOR0, ((UInt32)(x0 + R3D_SCISSOR_OFFSET) << R3D_SCISSOR_X_SHIFT) |
                         ((UInt32)(y0 + R3D_SCISSOR_OFFSET) << R3D_SCISSOR_Y_SHIFT));
    Out(R3D_SC_SCISSOR1, ((UInt32)(x1 + R3D_SCISSOR_OFFSET - 1) << R3D_SCISSOR_X_SHIFT) |
                         ((UInt32)(y1 + R3D_SCISSOR_OFFSET - 1) << R3D_SCISSOR_Y_SHIFT));
    return true;
}

/* v2's ZBuffer: Z24S8, linear, no swap, pitch in pixels, with Z off until ZMode turns it on; off a VRAM offset */
Boolean RvSeqZBuffer(UInt32 off, UInt32 pitchPx)
{
    gRvWhere = "the Z buffer";
    if (!Fifo(4)) return false;
    Out(R3D_ZB_CNTL, 0);
    Out(R3D_ZB_FORMAT, R3D_DEPTHFORMAT_24BIT_INT_Z_8BIT_STENCIL);
    Out(R3D_ZB_DEPTHOFFSET, off + gRvFbBase);
    Out(R3D_ZB_DEPTHPITCH, pitchPx);
    return true;
}

Boolean RvSeqZMode(UInt32 cntl, UInt32 zs)
{
    if (!Fifo(2)) return false;
    Out(R3D_ZB_CNTL, cntl);
    Out(R3D_ZB_ZSTENCILCNTL, zs);
    return true;
}

/* ---- P1c: HyperZ's Z mask (fast path F11) and the page flip (F10) (DESIGN.md "P1c") ------------------------------ */

/* The Z buffer micro-tiled: compressed Z must be (Gallium's r300_clear, note 1: "If microtiling is disabled, it locks
 * up"; AMD: DEPTHMICROTILE 1, 32-byte tiles). For the context that holds the Z mask, the Z mask's registers too, in
 * Gallium's order (r300_emit_fb_state): its first dword 0 (one owner at a time, as Gallium's single HyperZ access) and
 * its pitch, then the clear value a block whose mask is 0 reads as, which RvSeqInit3D zeroes at every frame's start */
Boolean RvSeqZBufferHz(UInt32 off, UInt32 pitchPx, int zmask, UInt32 zmPitch, UInt32 clearValue)
{
    gRvWhere = "the Z buffer (micro-tiled)";
    if (!Fifo(zmask ? 7 : 4)) return false;
    Out(R3D_ZB_CNTL, 0);
    Out(R3D_ZB_FORMAT, R3D_DEPTHFORMAT_24BIT_INT_Z_8BIT_STENCIL);
    Out(R3D_ZB_DEPTHOFFSET, off + gRvFbBase);
    Out(R3D_ZB_DEPTHPITCH, pitchPx | R3D_DEPTHMICROTILE_TILED);
    if (zmask) {
        Out(R3D_ZB_ZMASK_OFFSET, 0);
        Out(R3D_ZB_ZMASK_PITCH, zmPitch);
        Out(R3D_ZB_DEPTHCLEARVALUE, clearValue);
    }
    return true;
}

/* the Z mode with ZB_BW_CNTL ahead of it, Gallium's order (its hyperz atom precedes its dsa atom) */
Boolean RvSeqZModeBw(UInt32 cntl, UInt32 zs, UInt32 bw)
{
    if (!Fifo(3)) return false;
    Out(R3D_ZB_BW_CNTL, bw);
    Out(R3D_ZB_CNTL, cntl);
    Out(R3D_ZB_ZSTENCILCNTL, zs);
    return true;
}

/* ZB_BW_CNTL 0 alone: a context whose Z buffer is not the Z mask's, after the GPU drew for the one whose is */
Boolean RvSeqZBwOff(void)
{
    if (!Fifo(1)) return false;
    Out(R3D_ZB_BW_CNTL, 0);
    return true;
}

/* A depth clear through the Z mask: every block's mask 0, so every depth reads as clearValue until written. ATI's
 * func_4F8A0 (the Z cache flushed, WAIT_UNTIL 3D idle, 3D_CLEAR_ZMASK (first dword, count, 0), the clear value, WAIT_UNTIL
 * 3D idle) in Gallium's order (its gpu_flush atom, then the clear value in its hyperz atom, then r300_emit_zmask_clear's
 * packet). The ring only: false if the packet could not go (the caller draws the clear instead) */
Boolean RvSeqZMaskClear(UInt32 dwords, UInt32 clearValue)
{
    UInt32 body[3];
    if (!RvHwRingReady()) return false;         /* the packet could not go: nothing written (P1c review 9) */
    if (!RvSeqFlushCaches()) return false;
    gRvWhere = "a Z mask clear";
    if (!Fifo(1)) return false;
    Out(R3D_ZB_DEPTHCLEARVALUE, clearValue);
    body[0] = 0;
    body[1] = dwords;
    body[2] = 0;
    if (!Packet3(CP_3D_CLEAR_ZMASK, body, 3)) return false;
    if (!Fifo(1)) return false;
    Out(R3D_WAIT_UNTIL, R3D_WAIT_3D_IDLECLEAN);
#if RV_DIAG29
    return RvDiagFence(RV_FENCE_ZMASK, 0, dwords);  /* DIAG29: AlBook run 29's fence (rv_main.c) */
#else
    return true;
#endif
}

/* The flip as ATI's func_4B140 writes it, after the frame's close and 3D cache flush (RvSeqFinish3D): the 2D and 3D
 * engines idle and clean, then CRTC_OFFSET three times (ATI's count). ATI then holds its stream with WAIT_UNTIL
 * CRTC_PFLIP; this engine does not (a wait the CP could never leave would wedge it for every process): the CPU reads
 * CRTC_OFFSET before the next frame draws into the buffer that was shown (rv_main.c FlipLatch). With the ring off the
 * CPU has waited for idle first: a CRTC register is not the GUI FIFO's, so nothing would hold this write behind it */
Boolean RvSeqFlip(UInt32 off)
{
    gRvWhere = "the flip";
    if (!Fifo(4)) return false;
    Out(R3D_WAIT_UNTIL, R3D_WAIT_2D_IDLECLEAN | R3D_WAIT_3D_IDLECLEAN);
    Out(R_CRTC_OFFSET, off);
    Out(R_CRTC_OFFSET, off);
    Out(R_CRTC_OFFSET, off);
#if RV_DIAG29
    return RvDiagFence(RV_FENCE_FLIP, 0, 0);    /* DIAG29: a mark after the flip's writes (rv_main.c) */
#else
    return true;
#endif
}

Boolean RvSeqBlend(UInt32 blendcntl)
{
    if (!Fifo(1)) return false;
    Out(R3D_RB3D_BLENDCNTL, blendcntl);
    return true;
}

Boolean RvSeqAlpha(UInt32 alphaFunc)
{
    if (!Fifo(1)) return false;
    Out(R3D_FG_ALPHA_FUNC, alphaFunc);
    return true;
}

Boolean RvSeqMask(UInt32 mask)
{
    if (!Fifo(1)) return false;
    Out(R3D_RB3D_COLOR_CHANNEL_MASK, mask);
    return true;
}

/* texture unit 0 (v2's TexUnitF order), then TX_INVALTAGS so the texture cache forgets what it held (a texture
 * replaced at the same address, ATI[2]); off a VRAM offset */
Boolean RvSeqTexture(UInt32 off, UInt32 f0, UInt32 f1, UInt32 f2, UInt32 filt0)
{
    gRvWhere = "a texture";
    if (!Fifo(8)) return false;
    Out(R3D_TX_FILTER0_0, filt0);
    Out(R3D_TX_FILTER1_0, 0);
    Out(R3D_TX_FORMAT0_0, f0);
    Out(R3D_TX_FORMAT1_0, f1);
    Out(R3D_TX_FORMAT2_0, f2);
    Out(R3D_TX_OFFSET_0, off + gRvFbBase);
    Out(R3D_TX_BORDER_COLOR_0, 0);
    Out(R3D_TX_INVALTAGS, 0);
    return true;
}

/* P1b: texture unit 1 (UT's lightmap), unit 0's order on unit 1's registers; filt0 carries TX_ID 1 (RvTexFilter1) */
Boolean RvSeqTexture1(UInt32 off, UInt32 f0, UInt32 f1, UInt32 f2, UInt32 filt0)
{
    gRvWhere = "texture unit 1";
    if (!Fifo(8)) return false;
    Out(R3D_TX_FILTER0_1, filt0);
    Out(R3D_TX_FILTER1_1, 0);
    Out(R3D_TX_FORMAT0_1, f0);
    Out(R3D_TX_FORMAT1_1, f1);
    Out(R3D_TX_FORMAT2_1, f2);
    Out(R3D_TX_OFFSET_1, off + gRvFbBase);
    Out(R3D_TX_BORDER_COLOR_1, 0);
    Out(R3D_TX_INVALTAGS, 0);
    return true;
}

/* One draw, Gallium's embedded form (v2's DrawG): the index clamp, VAP_VF_CNTL (the initiator), then exactly n x dw
 * dwords. NUM_VERTICES is 16 bits; callers keep n under 65536 and a whole number of their primitive. */
Boolean RvSeqDraw(UInt32 prim, UInt32 n, const UInt32 *w, int dw)
{
    gRvWhere = "a draw";
    if (n == 0) return true;
    if (!Fifo(3)) return false;
    Out(R3D_VAP_VF_MAX_VTX_INDX, n - 1);
    Out(R3D_VAP_VF_MIN_VTX_INDX, 0);
    Out(R3D_VAP_VF_CNTL, prim | R3D_PRIM_WALK_DATA | (n << R3D_NUM_VERTICES_SHIFT));
    gRvDrawOpen = 1;                            /* open from the initiator on, until an SC write closes it */
#if RV_DIAG29
    return PortData(w, n * (UInt32)dw) && RvDiagFence(RV_FENCE_IMMD, prim, n);    /* DIAG29: the draw's fence */
#else
    return PortData(w, n * (UInt32)dw);
#endif
}

/* X's RadeonFinishComposite (v2's Finish3D): an SC write, the 3D cache flushed and freed, WAIT_UNTIL 3D idle. The SC
 * write CLOSES the last draw: until a write reaches SC or a later block, SC and RS never go idle and RBBM_STATUS shows
 * GA busy for ever (AMD R5xx guide 10.2.3). So every wait for idle after drawing comes after this (rv_main.c's
 * WaitIdle3D; hardware run 1's S13 waited without it: 250 ms, GA busy, engine off). */
Boolean RvSeqFinish3D(void)
{
    gRvWhere = "finishing 3D";
    if (!Fifo(3)) return false;
    Out(R3D_SC_CLIP_RULE, 0xAAAAUL);
    gRvDrawOpen = 0;
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_RB3D_DC_FLUSH_ALL);
    Out(R3D_WAIT_UNTIL, R3D_WAIT_3D_IDLECLEAN);
    return true;
}

/* X's SC write alone: closes the last draw without flushing or waiting. QABusy's, before it reads GUI_ACTIVE: the
 * engine leaves its last draw open until it next closes, and an open draw reads as busy for ever (AMD R5xx guide
 * 10.2.3). 0xAAAA is the only value this engine ever writes there (Init3D, Finish3D, FlushCaches), so it changes no
 * state. QABusy calls it only while gRvDrawOpen: hardware run 3 wrote it on every poll, and a status read straight
 * after a write sees that write in flight, so QABusy said busy for 26,543 and 44,910 polls after a 128x128 draw. */
Boolean RvSeqClose(void)
{
    gRvWhere = "closing the last draw";
    if (!Fifo(1)) return false;
    Out(R3D_SC_CLIP_RULE, 0xAAAAUL);
    gRvDrawOpen = 0;
    return true;
}

#if RV_DIAG29
/* DIAG29 (AlBook run 29; rv_main.c "DIAG29"): the fence after a draw. SCRATCH_REG0 = issued (the CP has sent the draw
 * whole: every write before this one has been made), then Finish3D's own three writes (the SC write that closes the
 * draw, the 3D cache flushed and freed, WAIT_UNTIL 3D idle and clean: every frame's end makes them, 20,389 frames of
 * UT before run 28's sleep), then SCRATCH_REG0 = done (the draw has finished). rv_main.c's RvDiagFence makes the values
 * (PACKET2s, should the CP ever take one for a header, as the frame's probe's are) and calls this with the ring on.
 * gRvWhere is left as the draw set it. */
Boolean RvSeqFence(UInt32 issued, UInt32 done)
{
    if (!Fifo(5)) return false;
    Out(R_SCRATCH_REG0, issued);
    Out(R3D_SC_CLIP_RULE, 0xAAAAUL);
    gRvDrawOpen = 0;
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_RB3D_DC_FLUSH_ALL);
    Out(R3D_WAIT_UNTIL, R3D_WAIT_3D_IDLECLEAN);
    Out(R_SCRATCH_REG0, done);
    return true;
}

/* DIAG29: SCRATCH_REG0 = v alone: a point in the stream, no wait (after the flip's writes) */
Boolean RvSeqMark(UInt32 v)
{
    if (!Fifo(1)) return false;
    Out(R_SCRATCH_REG0, v);
    return true;
}
#endif

/* Gallium r300's gpu_flush atom, which it emits on every framebuffer change: the colour and Z caches flushed and
 * freed, then the FIFO held until 3D is idle and clean. Before the GPU's target changes (Bind) and before a context's
 * VRAM is freed, so no dirty line can land in the next target or in memory that has been given to something else.
 * First, X's SC write (as in Finish3D): it closes the last draw, which otherwise keeps SC and RS (GA_BUSY) busy for
 * ever (AMD R5xx guide 10.2.3; hardware run 1). */
Boolean RvSeqFlushCaches(void)
{
    gRvWhere = "flushing the 3D caches";
    if (!Fifo(4)) return false;
    Out(R3D_SC_CLIP_RULE, 0xAAAAUL);
    gRvDrawOpen = 0;
    Out(R3D_RB3D_DSTCACHE_CTLSTAT, R3D_DC_FLUSH_3D | R3D_DC_FREE_3D);
    Out(R3D_ZB_ZCACHE_CTLSTAT, R3D_ZC_FLUSH | R3D_ZC_FREE);
    Out(R3D_WAIT_UNTIL, R3D_WAIT_3D_IDLECLEAN);
    return true;
}

/* ---- the swap: 3D Test v2's Copy2DSetup/Copy2DFire, as QD Accel 1.0b2 writes them; the 2D scissors opened as QD
 * Accel's EngineInit does (with QD Accel installed they already are) --------------------------------------------- */
/* off: a VRAM offset; the field holds its GPU address (+ gRvFbBase) >> 10 in 22 bits, so any 32-bit address fits (QD
 * Accel 1.0b4: the AlBook's screen at 0xB8010000, pitch 5120, gives 0x142E0040, 0x542E0040 with the macro-tile bit) */
UInt32 RvPitchOffset(UInt32 off, UInt32 pitchBytes)
{
    return ((pitchBytes / 64UL) << 22) | ((off + gRvFbBase) >> 10);
}

Boolean RvSeqCopySetup(UInt32 srcPO, UInt32 dstPO, UInt32 datatype)
{
    UInt32 gmc = R2D_GMC_SRC_PITCH_OFFSET_CNTL | R2D_GMC_DST_PITCH_OFFSET_CNTL | R2D_GMC_BRUSH_NONE |
                 (datatype << R2D_GMC_DST_DATATYPE_SHIFT) | R2D_GMC_SRC_DATATYPE_COLOR | R2D_ROP3_S |
                 R2D_DP_SRC_SOURCE_MEMORY | R2D_GMC_CLR_CMP_CNTL_DIS | R2D_GMC_WR_MSK_DIS;
    gRvWhere = "the swap's set-up";
    if (!Fifo(8)) return false;
    Out(R2D_SC_TOP_LEFT, 0);
    Out(R2D_SC_BOTTOM_RIGHT, 0x1FFF1FFFUL);
    Out(R2D_DEFAULT_SC_BOTTOM_RIGHT, 0x1FFF1FFFUL);
    Out(R2D_DP_GUI_MASTER_CNTL, gmc);
    Out(R2D_DP_WRITE_MSK, 0xFFFFFFFFUL);
    Out(R2D_DP_CNTL, R2D_DST_X_LEFT_TO_RIGHT | R2D_DST_Y_TOP_TO_BOTTOM);
    Out(R2D_DST_PITCH_OFFSET, dstPO);
    Out(R2D_SRC_PITCH_OFFSET, srcPO);
    return true;
}

Boolean RvSeqCopyRect(int sx, int sy, int dx, int dy, int w, int h)
{
    gRvWhere = "a swap rectangle";
    if (!Fifo(5)) return false;
    Out(R2D_DSTCACHE_CTLSTAT, R2D_DC_FLUSH_ALL);
    Out(R3D_WAIT_UNTIL, R2D_WAIT_2D_IDLECLEAN | R2D_WAIT_DMA_GUI_IDLE);
    Out(R2D_SRC_Y_X, ((UInt32)sy << 16) | (UInt32)sx);
    Out(R2D_DST_Y_X, ((UInt32)dy << 16) | (UInt32)dx);
    Out(R2D_DST_HEIGHT_WIDTH, ((UInt32)h << 16) | (UInt32)w);
    return true;
}

/* F8: the queued swap's end, in the stream after its last rectangle (each rectangle's own preamble, once more): the 2D
 * destination cache flushed, then the stream held until the 2D engine is idle and clean, so nothing written after the
 * swap (another frame's state, through the ring) can reach the engine while the copy still reads the back buffer.
 * What RvFinish2D did with the CPU waiting, the GPU now does in order; the CPU's part (the cache seen idle, the HDP
 * read buffer invalidated) is done later by whoever finds the CP done (rv_main.c FlightTail). */
Boolean RvSeqCopyDone(void)
{
    gRvWhere = "the queued swap's end";
    if (!Fifo(2)) return false;
    Out(R2D_DSTCACHE_CTLSTAT, R2D_DC_FLUSH_ALL);
    Out(R3D_WAIT_UNTIL, R2D_WAIT_2D_IDLECLEAN | R2D_WAIT_DMA_GUI_IDLE);
    return true;
}

/* ---- P2d (OPENGL.md "P2d as designed", "P2d step 0's answers"): vertex buffers ------------------------------------ */

/* 3D_LOAD_VBPNTR: the arrays one vertex buffer's draws fetch, vertex 0's GPU address plus each array's offset, two to
 * a block (Mesa r300_reg.h's form: sizes and strides in dwords, a byte each; the second address left out for an odd
 * last array). No VC_FORCE_PREFETCH: the draws are indexed. The ring only (false with it off: nothing written).
 * g0: vertex 0's VRAM offset (its GPU address is g0 + gRvFbBase) */
Boolean RvSeqVbArrays(UInt32 g0, const RvVbArr *a, int n)
{
    UInt32 body[7];
    int i, k = 1;
    gRvWhere = "a vertex buffer's arrays";
    if (n < 1 || n > 4 || !RvHwRingReady()) return false;
    body[0] = (UInt32)n;
    g0 += gRvFbBase;
    for (i = 0; i < n; i += 2) {
        UInt32 w = (a[i].size & 0xFFUL) | (a[i].stride & 0xFFUL) << 8;
        if (i + 1 < n) w |= ((a[i + 1].size & 0xFFUL) | (a[i + 1].stride & 0xFFUL) << 8) << 16;
        body[k++] = w;
        body[k++] = g0 + a[i].off;
        if (i + 1 < n) body[k++] = g0 + a[i + 1].off;
    }
    return Packet3(CP_3D_LOAD_VBPNTR, body, (UInt32)k);
}

/* One indexed draw from the arrays above: the index clamp as Gallium writes it (r300_emit_draw_init: the largest index,
 * and 0 for the smallest, which no reference sets otherwise: the independent review of P2d, N1; the caller has checked
 * every index against its grant), then 3D_DRAW_INDX_2 with VAP_VF_CNTL first and n 16-bit indices two to a dword, the
 * first in the low half (body[1..], the caller's; body[0] is VF_CNTL's slot). n at most RV_VB_MAX_IDX, a whole number
 * of the primitive (RvVbTrim). The ring only */
Boolean RvSeqVbIndexed(UInt32 prim, UInt32 *body, UInt32 n, UInt32 maxI)
{
    gRvWhere = "an indexed draw";
    if (n == 0) return true;
    if (n > RV_VB_MAX_IDX || maxI > 0xFFFFUL || !RvHwRingReady()) return false;
    if (!Fifo(2)) return false;
    Out(R3D_VAP_VF_MAX_VTX_INDX, maxI);
    Out(R3D_VAP_VF_MIN_VTX_INDX, 0);
    body[0] = prim | R3D_PRIM_WALK_INDICES | (n << R3D_NUM_VERTICES_SHIFT);
    gRvDrawOpen = 1;                            /* open from the initiator on, until an SC write closes it */
#if RV_DIAG29
    return Packet3(CP_3D_DRAW_INDX_2, body, 1 + (n + 1) / 2) && RvDiagFence(RV_FENCE_INDX, prim, n);    /* DIAG29 */
#else
    return Packet3(CP_3D_DRAW_INDX_2, body, 1 + (n + 1) / 2);
#endif
}

/* P2d: the three registers a buffer draw and dithering set, each the 3D init's value otherwise (rv_main.c's shadows:
 * FACE_NEG with no culling, every colour Gouraud with the first vertex provoking, no dithering) */
Boolean RvSeqCull(UInt32 v)
{
    gRvWhere = "the cull mode";
    if (!Fifo(1)) return false;
    Out(R3D_SU_CULL_MODE, v);
    return true;
}

Boolean RvSeqColCtl(UInt32 v)
{
    gRvWhere = "the shading";
    if (!Fifo(1)) return false;
    Out(R3D_GA_COLOR_CONTROL, v);
    return true;
}

Boolean RvSeqDither(UInt32 v)
{
    gRvWhere = "the dithering";
    if (!Fifo(1)) return false;
    Out(R3D_RB3D_DITHER_CTL, v);
    return true;
}
