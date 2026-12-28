/*
 * rv_pure.c -- R3xx RAVE: everything that needs neither the Toolbox nor the GPU (DESIGN.md). hosttest/ compiles this
 * file unchanged on the Mac host and checks every function here against its definition.
 *
 *   vertices      the four layouts (Gouraud, textured, highlight, and P1b's two textures), proven and lean (F1)
 *   UT's rules    NV34's "2D primitive" test; R200_3D's unit-1 rules (P1b)
 *   state words   blend, Z, alpha test, channel mask, texture filter and formats
 *   texels        every RAVE pixel type into the card's VRAM byte order (little-endian: the card ignores its own
 *                 swaps, 3D Test v2 T/F), RAVE's bottom-left origin, rows on 32 bytes (Mesa's r300 layout)
 *   allocator     the VRAM arena, 1 KB pages, each allocation tagged with its process
 *   regions       QD Accel's RegionRects (after NV34's region_rects), and rectangle intersection
 */
#ifndef RV_HOST
#include <MacTypes.h>
#endif
#include "rv.h"

static UInt32 FBits(float f)
{
    union { float f; UInt32 u; } x;
    x.f = f;
    return x.u;
}

#define kOneBits 0x3F800000UL                /* 1.0f */

/* ---- vertices ---------------------------------------------------------------------------------------------------- */

/* dwords a vertex: proven G 8 (position 4, colour 4), T 12 (+ texture 4), H 16 (+ colour 1), L 16 (T + unit 1's
 * texture 4); lean (F1) G 4 (position 3, packed colour 1), T 8 (position 4, packed colour 1, texture 3), H 9 (+ packed
 * colour 1), L 11 (T + unit 1's texture 3). P1d: GF, TF and HF are G, T and H with the fog factor's dword after the
 * rest. P1e: a lean textured layout's position has its W, as the proven layouts' does (one dword more than before) */
int RvLayDwords(int lay, int lean)
{
    static const int k[2][RV_LAY_COUNT] = { { 8, 12, 16, 16, 9, 13, 17, 17 }, { 4, 8, 9, 11, 5, 9, 10, 12 } };
    if (lay < 0 || lay >= RV_LAY_COUNT) return 0;
    if (lean >= RV_TCL_KEY0) {                  /* T2: a TCL layout's immediate vertex (RvTclPut): G 5 (position 4, packed
                                                 * colour 1), T 8 (+ unit 0's s, t, q), L 11 (+ unit 1's); a fog form as its
                                                 * base (the program computes the factor); H has no TCL form */
        int base = RvLayBase(lay);
        return base == RV_LAY_G ? 5 : base == RV_LAY_T ? 8 : base == RV_LAY_L ? 11 : 0;
    }
    return k[lean ? 1 : 0][lay];
}

/* P1d: a layout's fog form, and a fog layout's base (any other layout is its own). P2c.4: L's is LF (OpenGL's two
 * units under fog; Prepare takes it for GL contexts only) */
int RvLayFog(int lay)
{
    return lay == RV_LAY_G || lay == RV_LAY_GF ? RV_LAY_GF : lay == RV_LAY_T || lay == RV_LAY_TF ? RV_LAY_TF :
           lay == RV_LAY_H || lay == RV_LAY_HF ? RV_LAY_HF : lay == RV_LAY_L || lay == RV_LAY_LF ? RV_LAY_LF : -1;
}

int RvLayBase(int lay)
{
    return lay == RV_LAY_GF ? RV_LAY_G : lay == RV_LAY_TF ? RV_LAY_T : lay == RV_LAY_HF ? RV_LAY_H :
           lay == RV_LAY_LF ? RV_LAY_L : lay;
}

/* P1d: a fragment program's fog form (-1: none, the two-unit programs'), and whether a program ends with fog */
int RvFpFog(int fp)
{
    switch (fp) {
    case RV_FP_COL: case RV_FP_COL_F: return RV_FP_COL_F;
    case RV_FP_TEX: case RV_FP_TEX_F: return RV_FP_TEX_F;
    case RV_FP_HI: case RV_FP_HI_F: return RV_FP_HI_F;
    case RV_FP_DECAL: case RV_FP_DECAL_F: return RV_FP_DECAL_F;
    case RV_FP_TEX2: case RV_FP_TEX2_F: return RV_FP_TEX2_F;
    case RV_FP_TEXCA: case RV_FP_TEXCA_F: return RV_FP_TEXCA_F;         /* P1g: a bitmap's, fogged as TEX's */
    }
    return -1;
}

int RvFpHasFog(int fp)
{
    return (fp >= RV_FP_COL_F && fp <= RV_FP_TEX2_F) || fp == RV_FP_TEXCA_F || (fp >= RV_FP_LM_F && fp <= RV_FP_LMA2_F);
}

/* P2c.4: the fog form of a two-unit program OpenGL draws with (unit 0's stage without x2: LM and LMA, x2 or not on
 * stage 1), -1 for any other. RvFpFog keeps -1 for every two-unit program, so RAVE's two-unit draws go unfogged as
 * before (UT never fogs; ATI's engine was not measured there) */
int RvFpFogL(int fp)
{
    switch (fp) {
    case RV_FP_LM: case RV_FP_LM_F: return RV_FP_LM_F;
    case RV_FP_LMA: case RV_FP_LMA_F: return RV_FP_LMA_F;
    case RV_FP_LM2: case RV_FP_LM2_F: return RV_FP_LM2_F;
    case RV_FP_LMA2: case RV_FP_LMA2_F: return RV_FP_LMA2_F;
    }
    return -1;
}

/* z clamped to [0, 1] on its bits: negative (and -0, and a negative NaN) to 0, above 1 (and +inf, a positive NaN) to 1.
 * NV34 clamps below at 0 (UT: z = 1 - 1/w goes negative near the eye); above 1 the depth scale would overflow 24 bits. */
UInt32 RvZBits(float z)
{
    UInt32 u = FBits(z);
    if (u & 0x80000000UL) return 0;          /* the sign bit, not a signed compare: long is 64 bits on the host */
    if (u > kOneBits) return kOneBits;
    return u;
}

static UInt32 Byte01(float f)
{
    if (!(f > 0.0f)) return 0;               /* also NaN */
    if (f >= 1.0f) return 255;
    return (UInt32)(int)(f * 255.0f + 0.5f);
}

/* A<<24 | R<<16 | G<<8 | B: the GPU reads it little-endian, so its bytes are B, G, R, A; the lean layouts' stream
 * swizzle (rv_seq.c) takes R from byte 2, G 1, B 0, A 3 (Gallium's B8G8R8A8 vertex format) */
UInt32 RvPackColor(float r, float g, float b, float a)
{
    return (Byte01(a) << 24) | (Byte01(r) << 16) | (Byte01(g) << 8) | Byte01(b);
}

/* inside the rasterizer's range (X's 1440 offset, 13-bit coordinates) with a margin; NaN fails */
int RvVertexOK(float x, float y)
{
    return x >= RV_COORD_MIN && x <= RV_COORD_MAX && y >= RV_COORD_MIN && y <= RV_COORD_MAX;
}

UInt32 *RvPutG(UInt32 *d, const RvVG *v, int lean)
{
    d[0] = FBits(v->x);
    d[1] = FBits(v->y);
    d[2] = RvZBits(v->z);
    if (lean) {
        d[3] = RvPackColor(v->r, v->g, v->b, v->a);
        return d + 4;
    }
    d[3] = kOneBits;
    d[4] = FBits(v->r);
    d[5] = FBits(v->g);
    d[6] = FBits(v->b);
    d[7] = FBits(v->a);
    return d + 8;
}

/* colour 0 of a textured vertex: RAVE's texture operations (RAVE.h's TQAVTexture comments). Decal: the vertex colour
 * shows where the texel is transparent; Modulate: the texel times kd; otherwise the texel itself (times 1). Alpha is
 * the vertex's (NV34 vtx_t), or 0 under RV_TOP_ALPHA0: P1f, Decal's on ATI's engine (hardware runs 20 and 21: alpha 0
 * under every blend, texel alpha and vertex alpha). The DECAL program puts out colour 0's alpha. P1g (R1): 1 under
 * RV_TOP_ONEA (the texel's alpha alone), and the packed alpha R200_3D's op None emitter makes of the vertex's under
 * RV_TOP_A8 (RvAlphaA8) */
static void Color0(const RvVT *v, unsigned long op, float *c)
{
    if (op & RV_TOP_DECAL) { c[0] = v->r; c[1] = v->g; c[2] = v->b; }
    else if (op & RV_TOP_MODULATE) { c[0] = v->kd_r; c[1] = v->kd_g; c[2] = v->kd_b; }
    else { c[0] = 1.0f; c[1] = 1.0f; c[2] = 1.0f; }
    c[3] = (op & RV_TOP_ALPHA0) ? 0.0f : (op & RV_TOP_ONEA) ? 1.0f : (op & RV_TOP_A8) ? RvAlphaA8(v->a) : v->a;
}

/* textured: position (x, y, z, 1), colour 0, and (u/w, v/w, 0, 1/w) for TXP (3D Test v1's C2: W stays 1, so v2's Z
 * results apply as measured); lean: (x, y, z, 1), packed colour 0, (u/w, v/w, 1/w) which the stream swizzle widens to
 * (u/w, v/w, 0, 1/w). The position's W (dword 3, proven and lean) is 1 here: RvPutTexW and RvGlPut put a vertex's W
 * there (P1e, P2c.1) */
UInt32 *RvPutT(UInt32 *d, const RvVT *v, unsigned long op, int lean)
{
    float c[4];
    Color0(v, op, c);
    d[0] = FBits(v->x);
    d[1] = FBits(v->y);
    d[2] = RvZBits(v->z);
    d[3] = kOneBits;
    if (lean) {
        d[4] = RvPackColor(c[0], c[1], c[2], c[3]);
        d[5] = FBits(v->uOverW);
        d[6] = FBits(v->vOverW);
        d[7] = FBits(v->invW);
        return d + 8;
    }
    d[4] = FBits(c[0]);
    d[5] = FBits(c[1]);
    d[6] = FBits(c[2]);
    d[7] = FBits(c[3]);
    d[8] = FBits(v->uOverW);
    d[9] = FBits(v->vOverW);
    d[10] = 0;
    d[11] = FBits(v->invW);
    return d + 12;
}

/* highlight: T's vertex with colour 1 = (ks, 0) between colour 0 and the texture (3D Test v2 H's stream order) */
UInt32 *RvPutH(UInt32 *d, const RvVT *v, unsigned long op, int lean)
{
    float c[4];
    Color0(v, op, c);
    d[0] = FBits(v->x);
    d[1] = FBits(v->y);
    d[2] = RvZBits(v->z);
    d[3] = kOneBits;
    if (lean) {
        d[4] = RvPackColor(c[0], c[1], c[2], c[3]);
        d[5] = RvPackColor(v->ks_r, v->ks_g, v->ks_b, 0.0f);
        d[6] = FBits(v->uOverW);
        d[7] = FBits(v->vOverW);
        d[8] = FBits(v->invW);
        return d + 9;
    }
    d[4] = FBits(c[0]);
    d[5] = FBits(c[1]);
    d[6] = FBits(c[2]);
    d[7] = FBits(c[3]);
    d[8] = FBits(v->ks_r);
    d[9] = FBits(v->ks_g);
    d[10] = FBits(v->ks_b);
    d[11] = 0;
    d[12] = FBits(v->uOverW);
    d[13] = FBits(v->vOverW);
    d[14] = 0;
    d[15] = FBits(v->invW);
    return d + 16;
}

static int Finite(float f) { return (FBits(f) & 0x7F800000UL) != 0x7F800000UL; }

/* P1b: unit 1's coordinates at a vertex, times its 1/w, for TXP (DESIGN.md "P1b"). R200_3D's emitter makes unit 1's
 * (s, t) = (ks_r/ks_b, ks_g/ks_b) and lets the vertex's W correct them for perspective (audit section 5); TXP gets the
 * same from (s x invW, t x invW, 0, invW). UT stores its 1/w in ks_b (ks_r, ks_g are its lightmap's u and v times it),
 * so when ks_b IS invW, bit for bit, they go as they are, with no division. A ks_b of 0, or a ks_b or a result that is
 * not finite, gives (0, 0): no NaN or infinity reaches the GPU. */
void RvUnit1(const RvVT *v, float *s, float *t)
{
    float k;
    if (FBits(v->ks_b) == FBits(v->invW)) { *s = v->ks_r; *t = v->ks_g; return; }
    *s = 0.0f;
    *t = 0.0f;
    if ((FBits(v->ks_b) & 0x7FFFFFFFUL) == 0 || !Finite(v->ks_b)) return;
    k = v->invW / v->ks_b;
    if (!Finite(k) || !Finite(v->ks_r * k) || !Finite(v->ks_g * k)) return;
    *s = v->ks_r * k;
    *t = v->ks_g * k;
}

/* P1b: layout L, T's vertex with unit 1's (s x invW, t x invW, 0, invW) after unit 0's; lean: (.., invW) widened by the
 * stream swizzle as unit 0's */
UInt32 *RvPutL(UInt32 *d, const RvVT *v, unsigned long op, int lean)
{
    float s1, t1;
    UInt32 *e = RvPutT(d, v, op, lean);
    RvUnit1(v, &s1, &t1);
    e[0] = FBits(s1);
    e[1] = FBits(t1);
    if (lean) {
        e[2] = FBits(v->invW);
        return e + 3;
    }
    e[2] = 0;
    e[3] = FBits(v->invW);
    return e + 4;
}

/* P1e (DESIGN.md "P1e"): a RAVE textured vertex as R200_3D's emitter sends it (audit section 5, code+0x36854..0x36930):
 * W = invW, unit 0's (uOverW/invW, vOverW/invW) with q 1, and in L unit 1's (ks_r/ks_b, ks_g/ks_b) with q 1, so the
 * R300 interpolates every attribute perspective-correctly (hardware runs 17 and 18). o is v with those coordinates and
 * q = 1 (invW 1), for RvPutT, RvPutH and RvPutL as they are; the W itself is the caller's (RvPutTexW). In L, unit 1's
 * (s, t) go in ks_r and ks_g with ks_b 1, which RvUnit1 then passes through unchanged (ks_b equals the invW of 1 bit for
 * bit); UT's ks_b is its invW, so its (s, t) are ks_r and ks_g times the one reciprocal. H keeps ks: Highlight's colour.
 * Returns what RvGlInvW does for invW: 0 exactly 1 (o = v: the vertex as before), 1 a finite positive number (o made),
 * -1 any other (o = v; the caller sends the draw with W = 1, as before P1e) */
int RvTexW(const RvVT *v, int base, RvVT *o)
{
    int k = RvGlInvW(v->invW);
    float r;
    *o = *v;
    if (k <= 0) return k;
    r = 1.0f / v->invW;
    o->uOverW = v->uOverW * r;
    o->vOverW = v->vOverW * r;
    o->invW = 1.0f;
    if (base == RV_LAY_L) {
        float s = 0.0f, t = 0.0f;
        if (FBits(v->ks_b) == FBits(v->invW)) { s = v->ks_r * r; t = v->ks_g * r; }
        else if ((FBits(v->ks_b) & 0x7FFFFFFFUL) != 0 && Finite(v->ks_b)) {
            float q = 1.0f / v->ks_b;
            if (Finite(q) && Finite(v->ks_r * q) && Finite(v->ks_g * q)) { s = v->ks_r * q; t = v->ks_g * q; }
        }
        o->ks_r = s;
        o->ks_g = t;
        o->ks_b = 1.0f;
    }
    return 1;
}

/* P1e: a textured vertex in base layout T, H or L, proven or lean: with w (the caller found every invW of its draw a
 * finite positive number) as R200_3D sends it, RvTexW's coordinates and W = invW in the position's dword 3; without w,
 * as before P1e (W = 1, TXP's (u/w, v/w, 0, 1/w)). A vertex whose invW is exactly 1 comes out the same either way */
UInt32 *RvPutTexW(UInt32 *d, int base, int lean, unsigned long op, const RvVT *v, int w)
{
    RvVT o;
    UInt32 *e;
    if (w && RvTexW(v, base, &o) > 0) {
        e = base == RV_LAY_H ? RvPutH(d, &o, op, lean) : base == RV_LAY_L ? RvPutL(d, &o, op, lean) :
            RvPutT(d, &o, op, lean);
        d[3] = FBits(v->invW);
        return e;
    }
    return base == RV_LAY_H ? RvPutH(d, v, op, lean) : base == RV_LAY_L ? RvPutL(d, v, op, lean) : RvPutT(d, v, op, lean);
}

/* P1b: R200_3D's unit-1 operations that multiply (tag 1013, stored raw): 1 and its default case (7 and up), 6 and
 * GL_MODULATE (0x2100); its dispatch takes GL_ADD, GL_DECAL, GL_BLEND and GL_REPLACE first (engine note) */
int RvMtMultiply(unsigned long op)
{
    return op == 1 || op == 6 || (op >= 7 && op != 0x104 && op != 0x2101 && op != 0xBE2 && op != 0x1E01);
}

/* P1g (R3): unit 1's operation as this engine draws it (tag 1013, raw; r200_part4_mechanisms.md section 3): MUL for
 * R200_3D's multiplying ones (RvMtMultiply); ADD for 2 and GL_ADD (0x104), stage 1 = R0 x (1 - 0) + R1 there
 * (code+0xB12C), when add (RV_F_NOADD1 not set); NONE, unit 0 alone, for the rest (blends by a factor or by alpha,
 * replace, and GL's DECAL, BLEND and REPLACE: not measured, as before) */
int RvMtKind(unsigned long op, int add)
{
    if (RvMtMultiply(op)) return RV_MT_MUL;
    if (add && (op == 2 || op == 0x104)) return RV_MT_ADD;
    return RV_MT_NONE;
}

/* P1g: the two-unit program for stage 0's x2 (Modulate under 1039), stage 1's operation (RV_MT_MUL or RV_MT_ADD) and
 * stage 1's x2. R200_3D's TXCBLEND2_1 scales stage 1's colour under 1039 before its clamp, as the ALU's MUL2 does */
int RvFpLm(int s0x2, int kind, int s1x2)
{
    if (kind == RV_MT_ADD) return s0x2 ? (s1x2 ? RV_FP_LMMA2 : RV_FP_LMSA) : (s1x2 ? RV_FP_LMA2 : RV_FP_LMA);
    return s0x2 ? (s1x2 ? RV_FP_LMM2 : RV_FP_LMS0) : (s1x2 ? RV_FP_LM2 : RV_FP_LM);
}

/* a rectangle as two Gouraud triangles in one colour: (x0,y0) (x1,y0) (x1,y1), then (x0,y0) (x1,y1) (x0,y1). The clears
 * and the points and lines (which the engine draws as quads: never a hardware point or line, both unmeasured). */
UInt32 *RvPutQuadG(UInt32 *d, float x0, float y0, float x1, float y1, float z, const RvVG *col, int lean)
{
    static const int kx[6] = { 0, 1, 1, 0, 1, 0 }, ky[6] = { 0, 0, 1, 0, 1, 1 };
    RvVG v = *col;
    int i;
    v.z = z;
    v.invW = 1.0f;
    for (i = 0; i < 6; i++) {
        v.x = kx[i] ? x1 : x0;
        v.y = ky[i] ? y1 : y0;
        d = RvPutG(d, &v, lean);
    }
    return d;
}

/* ---- phase 2, P2b: ATI's OpenGL renderer (OPENGL.md "P2b as designed") ----------------------------------------- */

/* a float of the 128-byte vertex: native, as Apple's engine wrote it (big-endian on the Mac; the host test's are its
 * own) */
static float RdF(const UInt8 *p, int off)
{
    union { UInt32 u; float f; } x;
    x.u = *(const UInt32 *)(p + off);
    return x.f;
}

/* GL's texture environment for unit 0 (tag 35, ATI's codes; combine = tag 1078) with its texture's base format (tag
 * 1099) as one of RAVE's programs and how the vertex's colour fields fill colour 0 and 1 (RvGlVertex's rule). GL's
 * table (GL 1.3 section 3.8.13), with the texel as the engine samples each base format of the renderer's conversions
 * (P2a analysis item 6): ALPHA (1, 1, 1, A), LUMINANCE (L, L, L, 1), LUMINANCE_ALPHA (L, L, L, A), INTENSITY (I, I, I,
 * I), RGB (R, G, B, 1), RGBA. Through TEX (texel x colour 0), HI (texel x colour 0 + colour 1, alpha texel x colour 0)
 * and DECAL (colour 0 blended toward the texel by its alpha, alpha colour 0's):
 *   REPLACE   RGB, L: white, Af; RGBA, LA, I: white, 1; ALPHA: Cf, 1 (C = Cf, A = At)
 *   MODULATE  Cf, Af for every format
 *   DECAL     RGB, L: as REPLACE (white, Af); RGBA: Decal with Cf, Af (GL leaves A, LA and I undefined: Decal too)
 *   ADD       Highlight: white, Af, colour 1 = Cf (C = Cf + Ct, A = Af At); ALPHA: as MODULATE (C = Cf); INTENSITY's
 *             alpha is Af It here, where GL adds (one difference, kept)
 * BLEND (and an ALPHA texture's BLEND is MODULATE exactly) and combine are P2c's: drawn as MODULATE, returning 1 */
int RvGlEnv(unsigned long env, unsigned long combine, unsigned long base, unsigned long *op, int *rule)
{
    int alphaOnly = base == RV_GL_ALPHA, opaque = base == RV_GL_RGB || base == RV_GL_LUMINANCE, approx = 0;
    if (combine || (env != RV_GLENV_REPLACE && env != RV_GLENV_MODULATE && env != RV_GLENV_ADD &&
                    env != RV_GLENV_DECAL)) {
        approx = !(env == RV_GLENV_BLEND && alphaOnly && !combine);
        env = RV_GLENV_MODULATE;
    }
    switch (env) {
    case RV_GLENV_REPLACE:
        if (alphaOnly) { *op = RV_TOP_MODULATE; *rule = RV_GLC_MOD_A1; }
        else { *op = 0; *rule = opaque ? RV_GLC_ONE_AF : RV_GLC_ONE; }
        break;
    case RV_GLENV_DECAL:
        if (opaque) { *op = 0; *rule = RV_GLC_ONE_AF; }
        else { *op = RV_TOP_DECAL; *rule = RV_GLC_DECAL; }
        break;
    case RV_GLENV_ADD:
        if (alphaOnly) { *op = RV_TOP_MODULATE; *rule = RV_GLC_MOD; }
        else { *op = RV_TOP_HIGHLIGHT; *rule = RV_GLC_ADD; }
        break;
    default:
        *op = RV_TOP_MODULATE;
        *rule = RV_GLC_MOD;
        break;
    }
    return approx;
}

/* one 128-byte vertex as RAVE's: window x, y, z; untextured, 1/w and the colour; textured, unit 0's (s/w, t/w) and q
 * as uOverW, vOverW and invW (TXP divides by q, so a texture coordinate's own q stays exact), and the colour fields by
 * the environment's rule (RvGlEnv); the fog factor beside it. P2c.1, persp (method C1: the vertex's 1/w goes in the
 * position's W, out->w, and the R300 interpolates every input perspective-correctly): the texture coordinates go back
 * multiplied by w, (s, t, q), each one division by 1/w (RvGlInvW has checked it is a finite positive number); TXP's
 * divide by the interpolated q stays exact. Without it out->w is 1 and the coordinates go as they came (C2). P2c.4,
 * two: unit 1's (s/w, t/w, q) from +0x50, +0x54, +0x5C into ks_r, ks_g, ks_b, layout L's unit-1 fields, divided by 1/w
 * under C1 as unit 0's are (RvUnit1 then passes them through, or rescales a projective q onto unit 0's). The caller
 * never pairs two with RV_GLC_ADD, whose colour 1 uses the same fields */
void RvGlVertex(const UInt8 *glv, int textured, int rule, int persp, int two, RvGlVx *out)
{
    RvVT *t = &out->t;
    float r = RdF(glv, RV_GLV_COLOR), g = RdF(glv, RV_GLV_COLOR + 4), b = RdF(glv, RV_GLV_COLOR + 8),
          a = RdF(glv, RV_GLV_COLOR + 12), iw = RdF(glv, RV_GLV_INVW);
    t->x = RdF(glv, RV_GLV_WIN);
    t->y = RdF(glv, RV_GLV_WIN + 4);
    t->z = RdF(glv, RV_GLV_WIN + 8);
    t->invW = textured ? RdF(glv, RV_GLV_S0 + 12) : iw;
    t->uOverW = textured ? RdF(glv, RV_GLV_S0) : 0.0f;
    t->vOverW = textured ? RdF(glv, RV_GLV_S0 + 4) : 0.0f;
    out->w = 1.0f;
    if (persp) {
        out->w = iw;
        if (textured) {
            t->uOverW /= iw;
            t->vOverW /= iw;
            t->invW /= iw;
        }
    }
    t->r = r; t->g = g; t->b = b; t->a = a;
    t->kd_r = t->kd_g = t->kd_b = 0.0f;
    t->ks_r = t->ks_g = t->ks_b = 0.0f;
    if (textured) {
        switch (rule) {
        case RV_GLC_MOD: t->kd_r = r; t->kd_g = g; t->kd_b = b; break;
        case RV_GLC_ONE: t->a = 1.0f; break;
        case RV_GLC_MOD_A1: t->kd_r = r; t->kd_g = g; t->kd_b = b; t->a = 1.0f; break;
        case RV_GLC_ADD: t->ks_r = r; t->ks_g = g; t->ks_b = b; break;
        default: break;                         /* RV_GLC_ONE_AF, RV_GLC_DECAL: the colour as it is */
        }
        if (two) {
            t->ks_r = RdF(glv, RV_GLV_S1);
            t->ks_g = RdF(glv, RV_GLV_S1 + 4);
            t->ks_b = RdF(glv, RV_GLV_S1 + 12);
            if (persp) {
                t->ks_r /= iw;
                t->ks_g /= iw;
                t->ks_b /= iw;
            }
        }
    }
    out->fog = RdF(glv, RV_GLV_FOG);
}

/* flat shading: the provoking vertex's colour fields on another vertex of its primitive (its position, texture
 * coordinates and fog stay its own). P2c.4, two: ks holds unit 1's coordinates (RvGlVertex), which stay the vertex's */
void RvGlFlat(RvGlVx *dst, const RvGlVx *src, int two)
{
    dst->t.r = src->t.r; dst->t.g = src->t.g; dst->t.b = src->t.b; dst->t.a = src->t.a;
    dst->t.kd_r = src->t.kd_r; dst->t.kd_g = src->t.kd_g; dst->t.kd_b = src->t.kd_b;
    if (two) return;
    dst->t.ks_r = src->t.ks_r; dst->t.ks_g = src->t.ks_g; dst->t.ks_b = src->t.ks_b;
}

/* face culling (tags 1056 and 1057, GL's enums): 1 = the triangle goes. The renderer sends the front face already
 * swapped for top-down y (P2a: GL_CW arrived as 0x901), so in window coordinates a triangle is front-facing when its
 * area's sign is 1056's: positive (counter-clockwise in the y-down numbers) for 0x901 GL_CCW, negative otherwise. Cull
 * 0x404 GL_FRONT, 0x405 GL_BACK, 0x408 GL_FRONT_AND_BACK; anything else is no culling. With culling on, a triangle with
 * no area (or a NaN) goes too: it has no pixels either way */
int RvGlCull(const RvVT *a, const RvVT *b, const RvVT *d, unsigned long front, unsigned long cull)
{
    float z;
    int isFront;
    if (cull != 0x404UL && cull != 0x405UL && cull != 0x408UL) return 0;
    if (cull == 0x408UL) return 1;
    z = (b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y);
    if (!(z > 0.0f) && !(z < 0.0f)) return 1;
    isFront = front == 0x901UL ? z > 0.0f : z < 0.0f;
    return cull == 0x404UL ? isFront : !isFront;
}

/* the fog layouts' last dword for GL: the vertex's factor in [0, 1] (NaN 0), as RvFogVertex's */
UInt32 RvGlFogDword(float f)
{
    return FBits(f > 0.0f ? (f < 1.0f ? f : 1.0f) : 0.0f);
}

/* P2c.1: what a vertex's 1/w (+0x3C) asks of its draw: 0 exactly 1 (no perspective: W = 1 is exact, and the lean
 * layouts may stay); 1 a finite positive number other than 1 (method C1: the full layouts, W = 1/w); -1 anything else,
 * NaN, zero, negative, infinite or out of a float's useful range (Apple's engine clips first, so none is expected: the
 * draw goes as before, W = 1) */
int RvGlInvW(float invW)
{
    if (invW == 1.0f) return 0;
    if (!(invW > 1.0e-20f && invW < 1.0e20f)) return -1;
    return 1;
}

/* P2c.1: one GL vertex in the layout Prepare chose (RvLayBase: G, T or H, written by RAVE's own RvPutG, RvPutH or RvPutT;
 * a fog layout's last dword is the vertex's own fog factor, Apple's engine's, where RAVE's draws compute theirs). The full
 * layouts' position is (x, y, z, W) with W the vertex's w field: 1, or its 1/w under method C1 (RvGlVertex); the lean
 * layouts have no W. P2c.4: L and LF by RAVE's RvPutL, unit 1's coordinates from ks (RvGlVertex's two). Returns the
 * dword after the vertex */
UInt32 *RvGlPut(UInt32 *q, int lay, int lean, unsigned long op, const RvGlVx *v)
{
    UInt32 *q0 = q;
    int base = RvLayBase(lay);
    if (base == RV_LAY_G) q = RvPutG(q, (const RvVG *)&v->t, lean);     /* RvVG is RvVT's first eight fields */
    else if (base == RV_LAY_H) q = RvPutH(q, &v->t, op, lean);
    else if (base == RV_LAY_L) q = RvPutL(q, &v->t, op, lean);
    else q = RvPutT(q, &v->t, op, lean);
    if (!lean || base != RV_LAY_G) q0[3] = FBits(v->w);     /* P1e: lean textured layouts have the W dword too */
    if (base != lay) *q++ = RvGlFogDword(v->fog);
    return q;
}

/* GL's scissor (tags 105-108: x min, y min, x max, y max, in window pixels, max exclusive) as [r0, r2) x [r1, r3) of a
 * w x h context, clamped to it. y is top-down: the renderer flips it (caller note section 3, source-verified: "y
 * flipped and clamped"), as it does the clears' rectangles (P2a: Quake III's (0, 0, 640, 120), its menu banner's view
 * at the top); R3xx GL Test's asymmetric scissor scene checks it. Returns 0 when no pixel is inside */
int RvGlScissor(const long tag[4], int w, int h, int r[4])
{
    long x0 = tag[0], y0 = tag[1], x1 = tag[2], y1 = tag[3];
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (long)w) x1 = w;
    if (y1 > (long)h) y1 = h;
    r[0] = (int)x0; r[1] = (int)y0; r[2] = (int)x1; r[3] = (int)y1;
    return x1 > x0 && y1 > y0;
}

/* ---- P2c.4 (OPENGL.md "Phase 2 resumed"): OpenGL's second texture unit, polygon offset, the census ------------- */

/* GL's own values in the combine block (EXT_texture_env_combine, GL 1.3's names) */
#define kGlModulate   0x2100UL
#define kGlAdd        0x0104UL
#define kGlReplace    0x1E01UL
#define kGlTexture    0x1702UL
#define kGlPrevious   0x8578UL
#define kGlSrcColor   0x0300UL
#define kGlSrcAlpha   0x0302UL

/* unit 1's environment as the two-unit programs draw it: RV_MT_MUL (stage 1 multiplies: LM), RV_MT_ADD (adds: LMA), or
 * RV_MT_NONE, the draw going with unit 0 alone (the caller logs it); *x2 the stage's RGB x2. GL's table for a second
 * unit (GL 1.3 section 3.8.13, Cp and Ap the previous stage's): MODULATE C = Cp Cs, A = Ap As; ADD C = Cp + Cs, A = Ap
 * As. Through the renderer's conversions every base format's texel has its missing channels at 1 (RvGlEnv), which
 * makes LM's and LMA's arithmetic GL's for every format but two: ADD of an ALPHA texture (GL: C = Cp; the white would be
 * added), which is NONE, and ADD of an INTENSITY texture, whose alpha GL adds (Ap + I) where LMA multiplies (Ap x I):
 * drawn, its colour GL's and its alpha approximate. Combine (tag 35 = 4 with 1078 = 1; 1079-1092 the RGB and alpha
 * functions, three RGB sources, three RGB operands, three alpha sources, three alpha operands; 1093/1094 the two
 * scales: P2a's capture): MODULATE or ADD of TEXTURE and PREVIOUS (either order, SRC_COLOR each) at an RGB scale of 1
 * or 2, its alpha MODULATE of the two (SRC_ALPHA each) or REPLACE of PREVIOUS where the texture has no alpha (As = 1:
 * the same), at an alpha scale of 1, on any base format but ALPHA: combine's TEXTURE source is (0, 0, 0) for an ALPHA
 * texture (GL 1.3 Table 3.21), so MODULATE would be black and ADD Cp, where LM and LMA see the renderer's white
 * (independent review, finding 5). Everything else (REPLACE, DECAL and BLEND among them) is NONE */
int RvGlMt(unsigned long env, unsigned long combine, const unsigned long cw[14], float scaleRGB, float scaleA,
           unsigned long base, int *x2)
{
    int kind, rgbSrc, rgbOp, aMod, aRep, noAlpha = base == RV_GL_RGB || base == RV_GL_LUMINANCE;
    *x2 = 0;
    if (!combine) {
        if (env == RV_GLENV_MODULATE) return RV_MT_MUL;
        if (env == RV_GLENV_ADD && base != RV_GL_ALPHA) return RV_MT_ADD;
        return RV_MT_NONE;
    }
    if (!cw) return RV_MT_NONE;
    kind = cw[0] == kGlModulate ? RV_MT_MUL : cw[0] == kGlAdd ? RV_MT_ADD : RV_MT_NONE;
    rgbSrc = (cw[2] == kGlTexture && cw[3] == kGlPrevious) || (cw[2] == kGlPrevious && cw[3] == kGlTexture);
    rgbOp = cw[5] == kGlSrcColor && cw[6] == kGlSrcColor;
    aMod = cw[1] == kGlModulate && ((cw[8] == kGlTexture && cw[9] == kGlPrevious) ||
                                    (cw[8] == kGlPrevious && cw[9] == kGlTexture)) &&
           cw[11] == kGlSrcAlpha && cw[12] == kGlSrcAlpha;
    aRep = cw[1] == kGlReplace && cw[8] == kGlPrevious && cw[11] == kGlSrcAlpha && noAlpha;
    if (kind == RV_MT_NONE || !rgbSrc || !rgbOp || !(aMod || aRep) || !(scaleA == 1.0f)) return RV_MT_NONE;
    if (base == RV_GL_ALPHA) return RV_MT_NONE;     /* combine's ALPHA texture: colour (0, 0, 0), not the white */
    if (scaleRGB == 2.0f) *x2 = 1;
    else if (!(scaleRGB == 1.0f)) return RV_MT_NONE;
    return kind;
}

/* SU_POLY_OFFSET's four words (front scale, front offset, back scale, back offset, from 0x42A4) for GL's polygon
 * offset, as Gallium r300 writes them (r300_state.c, r300_create_rs_state: scale = factor x 12; offset = units x 4 on a
 * 16-bit depth buffer, x 2 on a 24-bit one), as floats. 0 (offset off) when both are 0 or either is not finite */
int RvPolyOffset(float factor, float units, int zbits, UInt32 out[4])
{
    float s, o;
    if (!Finite(factor) || !Finite(units) || (factor == 0.0f && units == 0.0f)) return 0;
    s = factor * 12.0f;
    o = units * (zbits == 16 ? 4.0f : 2.0f);
    if (!Finite(s) || !Finite(o)) return 0;
    out[0] = out[2] = FBits(s);
    out[1] = out[3] = FBits(o);
    return 1;
}

/* the census (step 0): a GL draw's state as two words, the key of the engine's table of distinct states. k[0]: the
 * entry (0-7), unit 0 textured (8), its env (9-11) and base format (12-14), unit 1 on (15), its env (16-18) and base
 * format (19-21), the fog mode (22-24), blending (25), the alpha test (26), polygon offset for fill (27), C1's W (28),
 * drawn with two units (29); k[1]: GL's blend source (0-11) and destination (12-23), the depth function (24-27), the
 * cull mode (28-29: front, back, both) */
int RvGlCenEnv(unsigned long env, unsigned long combine)
{
    if (combine) return 6;
    switch (env) {
    case RV_GLENV_REPLACE: return 0;
    case RV_GLENV_MODULATE: return 1;
    case RV_GLENV_ADD: return 2;
    case RV_GLENV_DECAL: return 3;
    case RV_GLENV_BLEND: return 4;
    }
    return 5;
}

int RvGlCenBase(unsigned long base)
{
    switch (base) {
    case RV_GL_ALPHA: return 0;
    case RV_GL_RGB: return 1;
    case RV_GL_RGBA: return 2;
    case RV_GL_LUMINANCE: return 3;
    case RV_GL_LUM_ALPHA: return 4;
    case RV_GL_INTENSITY: return 5;
    }
    return 6;
}

void RvGlCenKey(const RvGlCenIn *in, UInt32 k[2])
{
    UInt32 cull = in->cull == 0x404UL ? 1 : in->cull == 0x405UL ? 2 : in->cull == 0x408UL ? 3 : 0,
           u0 = 0, u1 = 0;
    /* a unit's environment and format only while it is on: a unit that is off prints as "off" (or "untextured"), so
     * what it last held must not split one printed state into several (independent review, finding 6) */
    if (in->textured) u0 = (1UL << 8) | ((UInt32)RvGlCenEnv(in->env[0], in->combine[0]) << 9) |
                           ((UInt32)RvGlCenBase(in->base[0]) << 12);
    if (in->unit1) u1 = (1UL << 15) | ((UInt32)RvGlCenEnv(in->env[1], in->combine[1]) << 16) |
                        ((UInt32)RvGlCenBase(in->base[1]) << 19);
    k[0] = ((UInt32)in->entry & 0xFFUL) | u0 | u1 | (((UInt32)in->fog & 7UL) << 22) | (in->blendOn ? 1UL << 25 : 0) |
           (in->alphaOn ? 1UL << 26 : 0) | (in->offsetFill ? 1UL << 27 : 0) | (in->persp ? 1UL << 28 : 0) |
           (in->two ? 1UL << 29 : 0);
    k[1] = ((UInt32)in->blendSrc & 0xFFFUL) | (((UInt32)in->blendDst & 0xFFFUL) << 12) |
           (((UInt32)in->depthFn & 0xFUL) << 24) | (cull << 28);
}

/* ---- P1d: engine gestalt 1000 (as read in R200_3D's code) ---------------------------------------------- */

/* the answer: 0 = the owner's context (kQANoErr); otherwise why it is error 1, *response untouched: 1 a NULL response,
 * 2 a device that is not this card's, 3 no frame open (no owner). In that order, as R200_3D tests them */
int RvG1000(int haveResp, int devOurs, int haveOwner)
{
    return !haveResp ? 1 : !devOurs ? 2 : !haveOwner ? 3 : 0;
}

/* a device's pixels on this card: a GDevice's screen inside VRAM (from its first byte); a memory device's strictly
 * inside, as R200_3D accepts one (item 2) */
int RvDevInVram(UInt32 base, UInt32 vram, UInt32 size, int strict)
{
    if (strict ? base <= vram : base < vram) return 0;
    return base - vram < size;
}

/* ---- P1d: the scaled present, ATI's 1043-1047 (as read in R200_3D's code) ---------------------------------------- */

/* a 1044-1047 value as R200_3D stores it: unsigned min(v, the screen's width for 1044/1045, its height for 1046/1047,
 * as the screen is at the call) */
UInt32 RvScaleClamp(unsigned long v, UInt32 limit)
{
    return v < (unsigned long)limit ? (UInt32)v : limit;
}

/* the present's source in the back buffer (out: left, top, right, bottom): RenderEnd's modified rect (RAVE's TQARect
 * order: left, right, top, bottom; relative to the context) clamped to the context's w x h, or the whole context.
 * 0 when it holds no pixel */
int RvScaleSource(int hasMod, long l, long r, long t, long b, int w, int h, int out[4])
{
    if (!hasMod) { l = 0; t = 0; r = w; b = h; }
    out[0] = (int)(l < 0 ? 0 : l > w ? w : l);
    out[1] = (int)(t < 0 ? 0 : t > h ? h : t);
    out[2] = (int)(r < 0 ? 0 : r > w ? w : r);
    out[3] = (int)(b < 0 ? 0 : b > h ? h : b);
    return out[2] > out[0] && out[3] > out[1];
}

/* the present's quad: the destination's corners (dst: left, top, right, bottom on the screen) with the source's
 * texture coordinates (src likewise, in a w x h texture, normalized: TXPITCH textures take [0, 1] as the bitmaps do),
 * x, y, s, t for top-left, top-right, bottom-right, bottom-left. The source is stretched over the whole destination
 * (R200_3D: a partial modified rect too). Corners at whole pixels and the GPU's sample point at each pixel's centre
 * (GB_MSPOS 6/12) put a 1:1 present's samples on texel centres, and a 2x present's on quarters.
 *
 * Every sample is moved half a filter step on, RV_SCALE_HALF_STEP texels in s and in t. The R300's bilinear filter
 * keeps the sub-texel position to 1/64, truncated, and the projective path's rounding (TXP, q = 1) puts about half the
 * samples a hair below their exact place, which costs them a whole 1/64 step: hardware run 15's S35 at 32 bpp, 0x3C =
 * 255 x 15/64 where 0x40 = 255 x 16/64 was due. Half a step on, a rounding
 * of either sign under 1/128 texel still truncates to the exact weight, so a 1:1 present is an exact copy again. ATI's
 * R200_3D sends the exact positions; its own filter's rounding is not known */
#define RV_SCALE_HALF_STEP (1.0f / 128.0f)
void RvScaleQuad(const int src[4], const int dst[4], int w, int h, float q[4][4])
{
    static const int kx[4] = { 0, 1, 1, 0 }, ky[4] = { 0, 0, 1, 1 };
    int i;
    for (i = 0; i < 4; i++) {
        q[i][0] = (float)(kx[i] ? dst[2] : dst[0]);
        q[i][1] = (float)(ky[i] ? dst[3] : dst[1]);
        q[i][2] = ((float)(kx[i] ? src[2] : src[0]) + RV_SCALE_HALF_STEP) / (float)w;
        q[i][3] = ((float)(ky[i] ? src[3] : src[1]) + RV_SCALE_HALF_STEP) / (float)h;
    }
}

/* ---- P1d: fog, as R200_3D does it (read in its code) ------------------------------------------------------------- */
#include "rv_fogtab.h"

/* RAVE's FogMode and ATI's internal mode, each to the other: T is its own inverse (RAVE None 0, Alpha 1, Linear 2,
 * Exponential 3, ExponentialSquared 4 <-> internal 0, 3, 4, 1, 2; R200_3D's data+0x12BC) */
static const UInt8 kFogT[5] = { 0, 3, 4, 1, 2 };

/* a float tag's slot in RvFog.v: RAVE's 18-25 (a, r, g, b, start, end, density, max depth) and ATI's 1003-1009, each
 * the same slot as its RAVE pair (both of a pair write both slots in R200_3D, so they always agree) */
static int FogSlot(unsigned long tag)
{
    if (tag >= 18 && tag <= 25) return (int)(tag - 18);
    switch (tag) {
    case 1003: return 1;                        /* r */
    case 1004: return 2;                        /* g */
    case 1005: return 3;                        /* b */
    case 1006: return 0;                        /* a */
    case 1007: return 6;                        /* density */
    case 1008: return 4;                        /* start */
    case 1009: return 5;                        /* end */
    }
    return -1;
}

/* float to unsigned by truncation, as R200_3D's func_D930: below 0 gives 0, 2^32 and up 0xFFFFFFFF (NaN: 0 here) */
UInt32 RvFogTrunc(float v)
{
    if (!(v >= 0.0f)) return 0;
    if (v >= 4294967296.0f) return 0xFFFFFFFFUL;
    return (UInt32)v;
}

/* R200_3D's table entry i (wrapped to 0-2047): (float)exp(-i/256) */
float RvFogExp(UInt32 i)
{
    union { UInt32 u; float f; } x;
    x.u = kRvFogExp[i & 2047UL];
    return x.f;
}

/* the terms R200_3D's state validation derives (code+0xC2E8..0xC428), in its precisions: the linear slope from a
 * double division of the float difference (9.9999997e-6 when start = end); exp's and exp2's coefficients 256 x
 * density/end and 256 x (density/end)^2, in float, clamped to [0, 255]; the colour, trunc(255.996 c) a channel */
static void FogDerive(RvFog *f)
{
    float es = f->v[5] - f->v[4], r = f->v[6] / f->v[5], k;
    int i;
    f->slope = es != 0.0f ? (float)(1.0 / (double)es) : 9.9999997e-6f;
    k = 256.0f * r;
    f->kExp = k > 0.0f ? (k < 255.0f ? k : 255.0f) : 0.0f;
    k = 256.0f * (r * r);
    f->kExp2 = k > 0.0f ? (k < 255.0f ? k : 255.0f) : 0.0f;
    f->rgb = 0;
    for (i = 1; i <= 3; i++) f->rgb = (f->rgb << 8) | (RvFogTrunc(255.996f * f->v[i]) & 0xFFUL);
}

/* R200_3D's defaults (func_4FF70): no fog, white, start 0, end 1, density 1, max depth 1, the latch open */
void RvFogInit(RvFog *f)
{
    int i;
    f->m = RV_FOG_NONE;
    f->latch = 0;
    for (i = 0; i < 4; i++) f->v[i] = 1.0f;
    f->v[4] = 0.0f;
    f->v[5] = 1.0f;
    f->v[6] = 1.0f;
    f->v[7] = 1.0f;
    FogDerive(f);
}

/* setInt 17 (FogMode) and ATI's 1002 (the caller passes 1002 only for a context with ATI's interface). A value equal
 * to the tag's own slot does nothing, latch included (R200_3D's setInt returns first: code+0x4686C); 17 is ignored
 * once the latch is set (code+0x4726C); 1002 sets the latch whatever its value (code+0x472F8). Values above 4 are 4 */
int RvFogSetInt(RvFog *f, unsigned long tag, unsigned long v)
{
    UInt32 m4 = v < 4 ? (UInt32)v : 4;
    if (tag == 17) {
        if ((unsigned long)kFogT[f->m] == v) return RV_FOGSET_SAME;
        if (f->latch) return RV_FOGSET_LATCHED;
        f->m = kFogT[m4];
        return RV_FOGSET_STORED;
    }
    if (tag == 1002) {
        if ((unsigned long)f->m == v) return RV_FOGSET_SAME;
        f->latch = 1;
        f->m = m4;
        return RV_FOGSET_STORED;
    }
    return RV_FOGSET_NOT;
}

/* setFloat 18-25 and ATI's 1003-1009 (code+0x50C00..0x50FE4), the clamps on both: the colour to [0, 1]; start and
 * density at least 0; end at least 1e-4; NaN as the low bound; max depth as given. A value equal to the slot does
 * nothing (code+0x50950); 18-24 are ignored once the latch is set, and 1003-1009 set it */
int RvFogSetFloat(RvFog *f, unsigned long tag, float v)
{
    int k = FogSlot(tag);
    float x;
    if (k < 0) return RV_FOGSET_NOT;
    if (f->v[k] == v) return RV_FOGSET_SAME;
    if (tag >= 1000) f->latch = 1;
    else if (tag != 25 && f->latch) return RV_FOGSET_LATCHED;
    if (k <= 3) x = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
    else if (k == 4 || k == 6) x = v >= 0.0f ? v : 0.0f;
    else if (k == 5) x = v >= 1.0e-4f ? v : 9.9999997e-5f;
    else x = v;
    f->v[k] = x;
    FogDerive(f);
    return RV_FOGSET_STORED;
}

/* getInt and getFloat: the slots (R200_3D's getters return them for these tags) */
int RvFogGetInt(const RvFog *f, unsigned long tag, unsigned long *v)
{
    if (tag == 17) { *v = kFogT[f->m]; return 1; }
    if (tag == 1002) { *v = f->m; return 1; }
    return 0;
}

int RvFogGetFloat(const RvFog *f, unsigned long tag, float *v)
{
    int k = FogSlot(tag);
    if (k < 0) return 0;
    *v = f->v[k];
    return 1;
}

/* The factor R200_3D's emitters put in a vertex (r200_fog.md section 4; 1 = unfogged, 0 = the fog colour): alpha fog,
 * the vertex's alpha as it is; else w = 1/invW (a double division, rounded to float; 1e7 when invW is 1e-8 or less,
 * zero, negative or NaN), and linear 1 nearer than start, 0 beyond end, (end - w) x slope between; exp and exp2 the
 * table at trunc(kExp x w) and trunc(kExp2 x w x w), wrapping at 2048. No fog: 1 */
float RvFogFactor(const RvFog *f, float invW, float a)
{
    float w;
    if (f->m == RV_FOG_ALPHA) return a;
    if (f->m != RV_FOG_LINEAR && f->m != RV_FOG_EXP && f->m != RV_FOG_EXP2) return 1.0f;
    w = invW > 1e-8 ? (float)(1.0 / (double)invW) : 1.0e7f;
    if (f->m == RV_FOG_LINEAR) return w < f->v[4] ? 1.0f : w > f->v[5] ? 0.0f : (f->v[5] - w) * f->slope;
    if (f->m == RV_FOG_EXP) return RvFogExp(RvFogTrunc(f->kExp * w));
    return RvFogExp(RvFogTrunc(f->kExp2 * (w * w)));
}

/* the fog layouts' last dword: the factor in [0, 1] (NaN 0), as a fixed-function fog unit takes GL's factor; only an
 * alpha-fog vertex's alpha, or a rounding at start (where (end - start) x slope can come to just over 1), is outside */
UInt32 RvFogVertex(const RvFog *f, float invW, float a)
{
    float x = RvFogFactor(f, invW, a);
    return FBits(x > 0.0f ? (x < 1.0f ? x : 1.0f) : 0.0f);
}

/* the fog colour F the fog programs blend toward: PP_FOG_COLOR's bytes over 255 */
void RvFogColor(const RvFog *f, float *rgb)
{
    rgb[0] = (float)((f->rgb >> 16) & 0xFFUL) / 255.0f;
    rgb[1] = (float)((f->rgb >> 8) & 0xFFUL) / 255.0f;
    rgb[2] = (float)(f->rgb & 0xFFUL) / 255.0f;
}

/* a fragment-program constant (R300: 7.16 floating point, M's comment on PFS_PARAM) as Gallium's pack_float24 makes
 * one: the sign, the exponent rebiased from 127 to 63, the mantissa's top 16 bits (truncated); 0 and -0 give 0. Below
 * 2^-63 (0) and from 2^65 (the largest), NaN and infinities included, the format has no room: never a fog colour */
UInt32 RvFloat24(float v)
{
    UInt32 u = FBits(v), s = (u >> 8) & 0x800000UL, e = (u >> 23) & 0xFFUL;
    if ((u & 0x7FFFFFFFUL) == 0 || e < 64) return 0;
    if (e > 191) return s | 0x7FFFFFUL;
    return s | ((e - 64) << 16) | ((u & 0x7FFFFFUL) >> 7);
}

/* ---- UT's rules (NV34) ------------------------------------------------------------------------------------------ */

/* NV34 rave-11/12: UT's 2D elements (menu background, HUD) come at z <= 0 with invW = 1 and must not write depth */
int RvFlat2DG(const RvVG *v, unsigned long n)
{
    unsigned long i;
    for (i = 0; i < n; i++)
        if (v[i].z > 0.0f) return 0;
    return n > 0;
}

int RvFlat2DT(const RvVT *v, unsigned long n)
{
    unsigned long i;
    for (i = 0; i < n; i++)
        if (v[i].z > 0.0f || v[i].invW != 1.0f) return 0;
    return n > 0;
}

/* ---- state words ------------------------------------------------------------------------------------------------- */

/* an OpenGL blend factor (RAVE's kQATagGL_BlendSrc/Dst carry GL's enums) as the R300 code (X's RADEON_*_BLEND_GL_*) */
UInt32 RvGLFactor(unsigned long e, int *known)
{
    *known = 1;
    switch (e) {
    case 0:      return R3D_BLEND_GL_ZERO;
    case 1:      return R3D_BLEND_GL_ONE;
    case 0x0300: return R3D_BLEND_GL_SRC_COLOR;
    case 0x0301: return R3D_BLEND_GL_ONE_MINUS_SRC_COLOR;
    case 0x0302: return R3D_BLEND_GL_SRC_ALPHA;
    case 0x0303: return R3D_BLEND_GL_ONE_MINUS_SRC_ALPHA;
    case 0x0304: return R3D_BLEND_GL_DST_ALPHA;
    case 0x0305: return R3D_BLEND_GL_ONE_MINUS_DST_ALPHA;
    case 0x0306: return R3D_BLEND_GL_DST_COLOR;
    case 0x0307: return R3D_BLEND_GL_ONE_MINUS_DST_COLOR;
    case 0x0308: return R3D_BLEND_GL_SRC_ALPHA_SATURATE;
    }
    *known = 0;
    return R3D_BLEND_GL_ONE;
}

/* RB3D_BLENDCNTL (Gallium's r300_create_blend_state form, as 3D Test v2 L measured): PreMultiply = ONE,
 * ONE_MINUS_SRC_ALPHA; Interpolate = SRC_ALPHA, ONE_MINUS_SRC_ALPHA; OpenGL = the GL factors. ati2x (NV34 rave-22:
 * DST_COLOR x ZERO drawn as DST_COLOR x SRC_COLOR) is not ATI's and the engine passes 0 since phase 1: UT's lightmap
 * pass already blends DST_COLOR x SRC_COLOR (hardware run 10's trace). ONE x ZERO is X's op Src, the value every 3D
 * Test draw used. *srcAlpha: the source factor is SRC_ALPHA. */
UInt32 RvBlendCntl(unsigned long blend, unsigned long glSrc, unsigned long glDst, int ati2x, int *srcAlpha)
{
    UInt32 s, d;
    int k1, k2;
    if (blend == RV_BLEND_OPENGL) {
        s = RvGLFactor(glSrc, &k1);
        d = RvGLFactor(glDst, &k2);
        if (!k1) s = R3D_BLEND_GL_ONE;
        if (!k2) d = R3D_BLEND_GL_ZERO;
        if (ati2x && s == R3D_BLEND_GL_DST_COLOR && d == R3D_BLEND_GL_ZERO) d = R3D_BLEND_GL_SRC_COLOR;
    } else if (blend == RV_BLEND_INTERPOLATE) {
        s = R3D_BLEND_GL_SRC_ALPHA;
        d = R3D_BLEND_GL_ONE_MINUS_SRC_ALPHA;
    } else {
        s = R3D_BLEND_GL_ONE;
        d = R3D_BLEND_GL_ONE_MINUS_SRC_ALPHA;
    }
    *srcAlpha = s == R3D_BLEND_GL_SRC_ALPHA;
    return R3D_ALPHA_BLEND_ENABLE | R3D_READ_ENABLE | R3D_COMB_FCN_ADD_CLAMP | (s << R3D_SRC_BLEND_SHIFT) |
           (d << R3D_DST_BLEND_SHIFT);
}

/* ---- F6: draws whose result is their source alone go without blending ------------------------------------------- */
/* Hardware run 7: a pass costs about 1 ms a 1024x768 screen for each read or write of a buffer, and RvBlendCntl's
 * words all have blending and the destination read on, so every pixel reads the colour buffer before it writes it.
 * Mesa's Gallium r300 (r300_state.c, r300_create_blend_state and blend_read_enable; read 2026-11-26 from Android's
 * mirror of Mesa main) writes RB3D_CBLEND 0 while blending is disabled, and sets READ_ENABLE only when a factor uses
 * the destination. This engine takes the first half: where blending cannot change the result, it is turned off.
 *
 * RvBlendIsCopy: under blend word b (one of RvBlendCntl's), is the result the source alone, whatever the destination
 * holds? The source's factor must be 1 and the destination's 0 at every pixel: ONE, or SRC_ALPHA where the source's
 * alpha is 1 at every pixel of the draw (alphaOne); ZERO, or ONE_MINUS_SRC_ALPHA where it is 1. So: OpenGL's ONE,
 * ZERO at any alpha (UT sets it for its opaque surfaces, but under kQABlend_PreMultiply, where the tags do not count);
 * PreMultiply and Interpolate at alpha 1. A word with anything but the two enables, ADD_CLAMP and the two factors is
 * not judged (0). */
int RvBlendIsCopy(UInt32 b, int alphaOne)
{
    UInt32 s = (b >> R3D_SRC_BLEND_SHIFT) & 63UL, d = (b >> R3D_DST_BLEND_SHIFT) & 63UL;
    int sOne, dZero;
    if (!(b & R3D_ALPHA_BLEND_ENABLE)) return 0;
    if (b & ~(R3D_ALPHA_BLEND_ENABLE | R3D_READ_ENABLE | (63UL << R3D_SRC_BLEND_SHIFT) | (63UL << R3D_DST_BLEND_SHIFT)))
        return 0;
    sOne = s == R3D_BLEND_GL_ONE || (alphaOne && s == R3D_BLEND_GL_SRC_ALPHA);
    dZero = d == R3D_BLEND_GL_ZERO || (alphaOne && d == R3D_BLEND_GL_ONE_MINUS_SRC_ALPHA);
    return sOne && dZero;
}

/* Is the alpha a fragment program puts out 1 at every pixel of a draw? rv_seq.c's programs: COL and DECAL put out
 * colour 0's alpha, the vertex's (RvPutG, Color0); TEX and HI the texel's alpha times it. vertexOpaque: every vertex
 * of the draw has alpha >= 1 (the rasterizer's colours and the programs' outputs are clamped to 1). texOpaque: every
 * texel of the bound texture has alpha 1 (RvTexOpaque), so every filtered sample has (the border is never sampled:
 * RvTexFilter0 wraps or clamps to the edge). P1b: TEX2 puts out TEX's alpha (its x2 is the colour's alone); LM, LM2
 * and LMM2 texel 0's alpha times the vertex's times texel 1's, so for them texOpaque must say BOTH textures are. P1g:
 * TEXCA and TEXCA_F put out colour 0's alpha alone; every two-unit program (the add's too) LM's alpha. Colour 0's
 * alpha under RV_TOP_A8 or RV_TOP_ONEA is not the vertex's: the caller decides those (Prepare) */
int RvAlphaOne(int fp, int vertexOpaque, int texOpaque)
{
    if (!vertexOpaque) return 0;
    if (fp == RV_FP_COL || fp == RV_FP_DECAL || fp == RV_FP_COL_F || fp == RV_FP_DECAL_F || fp == RV_FP_TEXCA ||
        fp == RV_FP_TEXCA_F) return 1;                                                         /* P1d: fog keeps */
    if (fp == RV_FP_TEX || fp == RV_FP_HI || fp == RV_FP_TEX2 || fp == RV_FP_LM || fp == RV_FP_LM2 || fp == RV_FP_LMM2 ||
        fp == RV_FP_TEX_F || fp == RV_FP_HI_F || fp == RV_FP_TEX2_F || fp == RV_FP_LMS0 || fp == RV_FP_LMA ||
        fp == RV_FP_LMA2 || fp == RV_FP_LMSA || fp == RV_FP_LMMA2 ||                                 /* the alpha */
        (fp >= RV_FP_LM_F && fp <= RV_FP_LMA2_F))                   /* P2c.4: the fog forms keep LM's alpha */
        return texOpaque != 0;
    return 0;
}

/* ---- P1f (DESIGN.md "P1f"): ATI's per-primitive blending and its late drawing ------------------------------------ */

/* a vertex alpha R200_3D's emitters take for opaque: not under 255/256 (code+0x7198C, 0.99609375). A NaN is not under
 * it either (fcmpu unordered: the emitter's blt is not taken) */
int RvAlphaAti(float a)
{
    return !(a < 0.99609375f);
}

/* the bound texture makes a draw need blending, as R200_3D's unit-0 bind decides (func_DAA0; ati_faithfulness_audit.md
 * (a)): a pixel type that carries alpha, whatever its texels hold (hardware run 21's S43: an ARGB32 texture of alpha
 * 255 was drawn late), except where ATI's texel kill takes it instead: ARGB16 (ARGB1555) without Decal and without a
 * second unit. A colour table's types count when their texels have a transparent index (transparent0: the engine
 * passes what the converted texels hold, which outlives a deleted table). P1g (R6): with clKill (such a texture stored
 * as ARGB1555 and RV_F_NOCLKILL off) the texel kill takes it as it takes ARGB16 (hardware run 22's S52), so it needs
 * blending only where the kill does not apply; without, as P1f left it */
int RvTexNeedsBlend(int t, int transparent0, unsigned long op, int mtOn, int clKill)
{
    switch (t) {
    case RV_PIX_ARGB16:
        return (op & RV_TOP_DECAL) != 0 || mtOn;
    case RV_PIX_ARGB32: case RV_PIX_ARGB16_4444: case RV_PIX_ACL16_88: case RV_PIX_AI16_88: case RV_PIX_ALPHA1:
    case RV_PIX_GL_RGBA4: case RV_PIX_GL_RGBA8:
        return 1;
    case RV_PIX_CL4: case RV_PIX_CL8:
        if (!transparent0) return 0;
        return clKill ? ((op & RV_TOP_DECAL) != 0 || mtOn) : 1;
    }
    return 0;
}

/* ---- P1g (DESIGN.md "P1g"; r200_part4_mechanisms.md) ---------------------------------------------------------- */

/* R1: the alpha R200_3D's packed colour gives the vertex's a under op None and Highlight. Its emitter stores the float
 * unconverted in a PK_RGBA dword (code+0x36884), and the R200 reads the top byte, the float's sign and its seven high
 * exponent bits, as the alpha: 0x3F (63/255) for any a in [0.5, 1], 0x3E in [0.125, 0.5), 0x3D below that to 2^-5,
 * 0 at 0; whatever byte a negative a, a NaN or a large a has (hardware run 22's S48: 62/255 at 0.25, 63/255 at 0.5) */
float RvAlphaA8(float a)
{
    return (float)(FBits(a) >> 24) / 255.0f;
}

/* R200_3D's "texture has alpha" (its texture flags bit 0, which the unit-0 combiner and func_DAA0 read): a pixel type
 * that carries alpha, whatever its texels hold, or a colour table's type whose converted texels have a transparent
 * index (texelsMayHaveAlpha: F6's alphaLevels, which outlives a deleted table; hardware run 22's S52) */
int RvTexAlphaAti(int t, int texelsMayHaveAlpha)
{
    switch (t) {
    case RV_PIX_ARGB16: case RV_PIX_ARGB32: case RV_PIX_ARGB16_4444: case RV_PIX_ACL16_88: case RV_PIX_AI16_88:
    case RV_PIX_ALPHA1: case RV_PIX_GL_RGBA4: case RV_PIX_GL_RGBA8:
        return 1;
    case RV_PIX_CL4: case RV_PIX_CL8:
        return texelsMayHaveAlpha != 0;
    }
    return 0;
}

/* whether R200_3D's texel kill takes a texture's alpha-0 texels (func_DAA0, code+0xDB88..0xDC90): the texture has
 * alpha, it is stored as ARGB1555, the TextureOp has no Decal (op0, the raw ORed bits) and no second unit is on (tag
 * 1012). ARGB16 always (since phase 1); R6: a colour table's type with a transparent index stored as ARGB1555 (P1f's
 * R4) when clKill */
int RvTexKillAti(int t, int gf, int texelsMayHaveAlpha, unsigned long op0, int mtOn, int clKill)
{
    if ((op0 & RV_TOP_DECAL) || mtOn) return 0;
    if (t == RV_PIX_ARGB16) return 1;
    return clKill && (t == RV_PIX_CL4 || t == RV_PIX_CL8) && gf == RV_GF_1555 && texelsMayHaveAlpha;
}

/* R4 (r200_part4_mechanisms.md section 4, as corrected while building P1g): which stage 1 R200_3D's GPU holds. A
 * validation (an immediate draw's, a held triangle's, a bitmap's, RenderEnd's before its list; QAFlush and QASync
 * validate nothing) sends what it programs at once: func_9D40 ends in the emitter, func_49980. It programs stage 1 when
 * unit 1's combiner flag is set and 1012 is on; with 1012 off it drops the flag unprogrammed (code+0xAF58, 0xC098).
 * The flag is set by 1013, 1019, 1014 and 1039 when their values change (RvS1MarksInt, RvS1MarksFactor), by a
 * validation of another draw type than the last one (untextured, textured: func_9D40's start, code+0x9D58..0x9D9C)
 * and by a frame's start (func_9B20 marks every state and forgets the type: RvS1Frame); 1012 does not set it. A late
 * list's replay sends no stage 1 (its restore leaves bit 10 out), so a held two-unit triangle draws with the GPU's:
 * the last one programmed. And it draws with stage 1 at all only where its validation left PP_CNTL's
 * TEX_BLEND_1_ENABLE on (blend): unit 1's enable flag (every setInt(1012), a change of draw type, a frame) turns
 * TEX_1_ENABLE on alone for a textured draw under 1012 and clears both bits otherwise (code+0xAE80..0xAED8), and only
 * programming stage 1 sets TEX_BLEND_1_ENABLE (code+0xAFD0..0xB000). So 1012 turned off and on again with nothing
 * marking stage 1 since draws unit 0 alone (the review of P1g's revision, finding 1: hardware run 21's S29 i) */
int RvS1Same(const RvS1 *a, const RvS1 *b)
{
    return a->op == b->op && a->blendA == b->blendA && a->factor == b->factor && a->x2 == b->x2;
}

/* a frame's start: both flags set, no draw type yet (func_9B20: every flag, priv+0x14D4 = 0) */
void RvS1Frame(RvS1State *s)
{
    s->dirty = 1;
    s->en = 1;
    s->type = RV_DRAW_NONE;
}

/* a new context: k (its defaults) on the GPU, TEX_BLEND_1_ENABLE off, the rest as a frame's start (context creation
 * resets the same way) */
void RvS1Init(RvS1State *s, const RvS1 *k)
{
    s->gpu = *k;
    s->blend = 0;
    RvS1Frame(s);
}

void RvS1Mark(RvS1State *s)
{
    s->dirty = 1;
}

/* every setInt(1012), whatever its value (its slot holds 0xDEADBEEF, so setInt never returns first): unit 1's enable
 * flag (code+0x46E28..0x46E30) */
void RvS1MarkEnable(RvS1State *s)
{
    s->en = 1;
}

/* whether setInt(tag, v) sets the flag, k being the context's stage 1 before the call: 1013 when the value changes
 * (its handler compares it with its own slot, code+0x46E38); 1019 and 1039 when it differs from their slots, which
 * hold 0 or 1 (1019's handler compares the raw value with its stored v != 0, code+0x46E70..0x46E88; 1039 by setInt's
 * early return, code+0x4686C), so a 2 sets it every time and a 1 after a 2 does not; 1012 never (bit 0 only) */
int RvS1MarksInt(const RvS1 *k, unsigned long tag, unsigned long v)
{
    switch (tag) {
    case 1013: return v != k->op;
    case 1019: return v != k->blendA;
    case 1039: return v != (unsigned long)k->x2;
    }
    return 0;
}

/* whether setFloat(1014, v) sets it: setFloat's early return compares v with the slot, which holds the clamped factor
 * (code+0x50950, 0x5148C), so an out-of-range value sets it every time, and a NaN too */
int RvS1MarksFactor(const RvS1 *k, float v)
{
    union { float f; UInt32 u; } x;
    x.u = k->factor;
    return !(v == x.f);
}

/* a validation: k is the stage 1 the context's tags give, mtOn its 1012, type the draw's (RV_DRAW_COL, RV_DRAW_TEX).
 * Unit 1's part of func_9D40's loop: the enable flag first, then, under 1012, the combiner; both flags dropped */
void RvS1Validate(RvS1State *s, const RvS1 *k, int mtOn, int type)
{
    if (type != s->type) {
        s->type = type;
        s->dirty = 1;
        s->en = 1;
    }
    if (s->en && !(type == RV_DRAW_TEX && mtOn)) s->blend = 0;
    if (s->dirty && mtOn) {
        s->gpu = *k;
        s->blend = 1;
    }
    s->dirty = 0;
    s->en = 0;
}

/* R2 (r200_part4_mechanisms.md section 2): a bitmap's program under R200_3D's alpha rule, from fp (TEX or TEX_F as the
 * draw chose it). Where the context's texture has no alpha, R200_3D does not read the bitmap's own (TEXCA: colour 0's
 * alpha alone), except where its texel kill takes the bitmap's alpha-0 texels: that kill is the texture unit's
 * (func_DAA0's ALPHA_MASK_ENABLE), whatever the combiner reads, and ours tests the fragment's alpha, so the texel's must
 * reach it. TEX's alpha is then the texel's (0 or 1: the kill's types are stored as ARGB1555) times colour 0's, the same
 * as TEXCA's where a texel survives (the review of P1g, finding 1) */
int RvFpBmp(int fp, int ctxAlpha, int kill)
{
    if (ctxAlpha || kill) return fp;
    return fp == RV_FP_TEX_F ? RV_FP_TEXCA_F : fp == RV_FP_TEX ? RV_FP_TEXCA : fp;
}

/* the texture operation R200_3D's unit-0 combiner draws (code+0xA128..0xA198): Decal's arguments, then Modulate's over
 * them, so Modulate | Decal is Modulate; Highlight adds ks to either (hardware run 21's S44: Highlight, then Modulate,
 * then Decal, ORed, drew Modulate and Highlight). The texel kill and the need to blend read the raw Decal bit */
unsigned long RvOpAti(unsigned long op)
{
    return (op & RV_TOP_MODULATE) ? op & ~RV_TOP_DECAL : op;
}

/* whether R200_3D draws a primitive blended (r200_fog.md section 5; code+0x36440..0x364F8): with the GL blend on
 * (Blend = OpenGL, any factors), with a texture that needs blending (a textured primitive), or with a vertex alpha
 * under 255/256. A Gouraud primitive does not count the texture. In alpha fog no vertex alpha counts, and the state's
 * own (the GL blend or the bound texture) decides for every primitive, a Gouraud one too */
int RvAtiNeedsBlend(int glBlend, int texNeeds, int anyAlphaLow, int textured, int alphaFog)
{
    if (alphaFog) return glBlend || texNeeds;
    if (textured) return glBlend || texNeeds || anyAlphaLow;
    return glBlend || anyAlphaLow;
}

/* a held triangle's key as func_24D50 computes it: the average depth (z0 + z1) + z2 times 0.3333f (float 0x3EAAA64C,
 * code+0x718FC; not a third), and the largest z as its compare chain picks it */
void RvDeferKeyOf(RvDeferKey *k, float z0, float z1, float z2, UInt32 idx)
{
    union { UInt32 u; float f; } third;
    float m01, s;
    third.u = 0x3EAAA64CUL;
    s = z0 + z1;
    s = z2 + s;
    k->avg = third.f * s;
    m01 = z0 > z1 ? z0 : z1;
    k->max = m01 > z2 ? m01 : z2;
    k->idx = idx;
}

/* R200_3D's comparator (code+0x66740): the largest z; within 1e-8 of each other (a double), the average depth. It never
 * answers "equal" (a tie is -1), so equal keys come out of the sort in the order the heapsort leaves them */
int RvDeferCmp(const RvDeferKey *a, const RvDeferKey *b)
{
    float d = a->max - b->max;
    if (d <= 0.0f) d = -d;
    if ((double)d <= 1e-8) return a->avg > b->avg ? 1 : -1;
    return a->max > b->max ? 1 : -1;
}

/* MSL's qsort as R200_3D links it (code+0x667B0): a heapsort over 1-based indices. The same comparisons and swaps in
 * the same order, so the same result for keys the comparator cannot order (hardware run 21's S28 C; defersim.py) */
void RvDeferSort(RvDeferKey *k, UInt32 n)
{
    UInt32 l, r, j, i;
    RvDeferKey t;
    if (n < 2) return;
    r = n;
    l = n / 2 + 1;
    for (;;) {
        if (l > 1) {
            l--;
        } else {
            t = k[0]; k[0] = k[r - 1]; k[r - 1] = t;
            if (--r == 1) return;
        }
        j = l;
        while (j * 2 <= r) {
            i = j;
            j *= 2;
            if (j < r && RvDeferCmp(&k[j - 1], &k[j]) < 0) j++;
            if (RvDeferCmp(&k[i - 1], &k[j - 1]) < 0) {
                t = k[i - 1]; k[i - 1] = k[j - 1]; k[j - 1] = t;
            } else {
                break;
            }
        }
    }
}

/* setInt 29 (ZSortedHint) and 1000, as R200_3D's shared handler (code+0x46C1C) behind setInt's early return
 * (code+0x4686C): nothing when the tag's own slot already holds v; otherwise the hint and both slots become v != 0.
 * Tag 29's slot starts at 0 and tag 1000's at the hint (on with a Z buffer), so a first setInt(29, 0) is lost
 * (hardware run 21) and setInt(1000, 0) is not. Returns 1 when it stored */
int RvHintSet(int *hint, unsigned long *slot29, unsigned long *slot1000, unsigned long tag, unsigned long v)
{
    unsigned long b = v != 0;
    if (tag == 29) { if (v == *slot29) return 0; }
    else if (tag == 1000) { if (v == *slot1000) return 0; }
    else return 0;
    *hint = (int)b;
    *slot29 = b;
    *slot1000 = b;
    return 1;
}

/* Does every texel RvTexelARGB makes of this pixel type have alpha 1? The types without an alpha channel; a colour
 * table's types unless index 0 is transparent. (UT's world textures are RGB16; its masked ones ARGB16.) */
int RvTexOpaque(int t, int transparent0)
{
    switch (t) {
    case RV_PIX_RGB16: case RV_PIX_RGB32: case RV_PIX_RGB16_565: case RV_PIX_RGB24: case RV_PIX_RGB8_332: case RV_PIX_I8:
        return 1;
    case RV_PIX_CL4: case RV_PIX_CL8:
        return !transparent0;
    }
    return 0;
}

/* Is a vertex's alpha 1 as the GPU receives it? The proven layouts send the float: 1 or more (a NaN is not). The lean
 * layouts (F1) pack it to a byte (RvPackColor), and whatever packs to 255 IS 1 there, 0.999 as much as 1.0: an exact
 * test of the float would let an application's rounding decide whether F6 does anything, for nothing (review). */
int RvAlphaIsOne(float a, int lean)
{
    if (a >= 1.0f) return 1;
    return lean && (RvPackColor(0.0f, 0.0f, 0.0f, a) >> 24) == 255UL;
}

/* every vertex's alpha is 1 as the GPU receives it */
int RvOpaqueG(const RvVG *v, unsigned long n, int lean)
{
    unsigned long i;
    for (i = 0; i < n; i++)
        if (!RvAlphaIsOne(v[i].a, lean)) return 0;
    return n > 0;
}

int RvOpaqueT(const RvVT *v, unsigned long n, int lean)
{
    unsigned long i;
    for (i = 0; i < n; i++)
        if (!RvAlphaIsOne(v[i].a, lean)) return 0;
    return n > 0;
}

/* ---- the pixel count (the engine's per-second line; RvInfo version 5) ------------------------------------------- */
/* the RV_PX_* class of a triangle sent under this blend word and this ZB_CNTL */
int RvPxClass(UInt32 blendcntl, UInt32 zcntl)
{
    int z = !(zcntl & R3D_Z_ENABLE) ? 0 : (zcntl & R3D_Z_WRITE_ENABLE) ? 2 : 1;
    return ((blendcntl & R3D_ALPHA_BLEND_ENABLE) ? RV_PX_BLEND : RV_PX_COPY) + z;
}

/* The pixels a triangle can cover in a w x h context: its area, but no more than the part of its bounding box inside
 * the context (a triangle that hangs off an edge would count too much by its area alone). An upper estimate of what
 * the rasterizer fills, for adding a frame up against the fill probe's costs: hidden pixels count, and so do pixels
 * the alpha test rejects. 0 for a triangle outside the context, without area, or with a NaN. */
float RvTriArea(float x0, float y0, float x1, float y1, float x2, float y2, float w, float h)
{
    float a = ((x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)) * 0.5f, box;
    float minx = x0 < x1 ? x0 : x1, maxx = x0 > x1 ? x0 : x1, miny = y0 < y1 ? y0 : y1, maxy = y0 > y1 ? y0 : y1;
    if (x2 < minx) minx = x2;
    if (x2 > maxx) maxx = x2;
    if (y2 < miny) miny = y2;
    if (y2 > maxy) maxy = y2;
    if (a < 0.0f) a = -a;
    if (minx < 0.0f) minx = 0.0f;
    if (miny < 0.0f) miny = 0.0f;
    if (maxx > w) maxx = w;
    if (maxy > h) maxy = h;
    if (!(maxx > minx) || !(maxy > miny) || !(a > 0.0f)) return 0.0f;      /* also a NaN anywhere */
    box = (maxx - minx) * (maxy - miny);
    return a < box ? a : box;
}

/* ---- F7: a clear of a buffer that is still as its last clear left it is not sent again -------------------------- */
/* Hardware run 7: UT's ATI[1] (clear Z) is the first call of every frame traced, straight after RenderStart's own
 * clear: 1,039 us of GPU work a 1024x768 frame for nothing. A context remembers, per buffer, the frame whose clear the
 * buffer still holds and the value it was cleared to. Any triangle put to the GPU for the context forgets both buffers
 * (whatever its depth and colour state: nothing is assumed about what a draw leaves alone). A clear is skipped only
 * inside a frame, when the buffer's clear was sent in that same frame, to the same bits. So nothing that happens
 * between frames (a sleep, another application, a context's first use) can make a stale buffer pass for a clear one:
 * a frame's first clear of a buffer is always sent, RenderStart's (never skipped) or, under ATI's tag 1020, where
 * RenderStart clears nothing, the application's own. */
void RvClearDrew(RvClearMem *m)
{
    m->frame[RV_CLR_COLOR] = m->frame[RV_CLR_DEPTH] = 0;
}

void RvClearDone(RvClearMem *m, UInt32 frame, int which, const UInt32 *value)
{
    int i;
    if (which != RV_CLR_COLOR && which != RV_CLR_DEPTH) return;
    m->frame[which] = frame;
    for (i = 0; i < 4; i++) m->value[which][i] = value[i];
}

int RvClearSkip(const RvClearMem *m, UInt32 frame, int inFrame, int which, const UInt32 *value)
{
    int i;
    if (which != RV_CLR_COLOR && which != RV_CLR_DEPTH) return 0;
    if (!inFrame || frame == 0 || m->frame[which] != frame) return 0;
    for (i = 0; i < 4; i++)
        if (m->value[which][i] != value[i]) return 0;
    return 1;
}

/* ---- P1c: the page flip (F10) and HyperZ's Z mask (F11) (DESIGN.md "P1c") ------------------------------------- */

/* CRTC_OFFSET_CNTL while a context flips, from the value the display driver left: GUI_TRIG_OFFSET_LEFT_EN set (ATI's
 * func_4A170 sets it, and Linux's legacy CRTC code), OFFSET_FLIP_CNTL set with VSync off and clear with it on (ATI's
 * rule, from tag 1053), every other bit as found (the tiling the driver chose). ATI also forces bit 31, which neither
 * Linux's nor X's header names: left as found (DESIGN.md "P1c") */
UInt32 RvFlipCntl(UInt32 found, int vsync)
{
    UInt32 v = (found & ~CRTC_OFFSET_FLIP_CNTL) | CRTC_GUI_TRIG_OFFSET_LEFT_EN;
    return vsync ? v : v | CRTC_OFFSET_FLIP_CNTL;
}

/* which buffer CRTC_OFFSET names: 1 the screen, 2 the back buffer, 0 neither (the display driver moved it: a display
 * change, a wake). The offset's bits only: not PENDING (30) or LOCK (31) */
int RvFlipShown(UInt32 crtcOffset, UInt32 front, UInt32 back)
{
    UInt32 o = crtcOffset & CRTC_OFFSET_MASK;
    if (o == (front & CRTC_OFFSET_MASK)) return 1;
    if (o == (back & CRTC_OFFSET_MASK)) return 2;
    return 0;
}

/* may a context flip the screen (F10)? ATI's func_49F70 flips a context the size of its GDevice, with no scaled back
 * buffer and no mirroring. Here too: the context exactly the screen's rectangle (both in the display's own coordinates,
 * rv_main.c Swap; QuickDraw's order) at the screen's depth, double-buffered, with no clip region (a flip shows the whole
 * buffer), and a screen pitch the back buffer can take and the CRTC can show (a multiple of 256 bytes tiled, 64 linear,
 * at least a row). The first reason it may not, or RV_FLIPFIT_OK */
int RvFlipFits(int ctxL, int ctxT, int ctxR, int ctxB, int scrL, int scrT, int scrR, int scrB, int ctxBpp, int scrBpp,
               int dbl, int clip, UInt32 rowBytes, int tiled)
{
    if (ctxL != scrL || ctxT != scrT || ctxR != scrR || ctxB != scrB || scrR <= scrL || scrB <= scrT)
        return RV_FLIPFIT_SIZE;
    if (ctxBpp != scrBpp || (scrBpp != 16 && scrBpp != 32)) return RV_FLIPFIT_DEPTH;
    if (!dbl) return RV_FLIPFIT_SINGLE;
    if (clip) return RV_FLIPFIT_CLIP;
    if (rowBytes == 0 || rowBytes % (tiled ? 256UL : 64UL) != 0 ||
        rowBytes < (UInt32)(scrR - scrL) * (UInt32)(scrBpp / 8) || rowBytes / (UInt32)(scrBpp / 8) > 4096UL)
        return RV_FLIPFIT_PITCH;
    return RV_FLIPFIT_OK;
}

/* the Z mask for a Z buffer of this pitch and height: its pitch in pixels, and its size in dwords. A dword covers
 * 16 x 16 pixels (sixteen 4 x 4 tiles, 2 bits each, one pipe: the 4x4 mode, which needs a micro-tiled Z buffer and no
 * macro tiling); pitch and rows each on 16. Gallium's r300_setup_hyperz_properties with zcomp 4 */
UInt32 RvZMaskPitch(UInt32 pitchPx)
{
    return RvAlign(pitchPx, RV_ZMASK_BLOCK);
}

UInt32 RvZMaskDwords(UInt32 pitchPx, UInt32 h)
{
    return (RvAlign(pitchPx, RV_ZMASK_BLOCK) / RV_ZMASK_BLOCK) * (RvAlign(h, RV_ZMASK_BLOCK) / RV_ZMASK_BLOCK);
}

/* ZB_DEPTHCLEARVALUE for the Z24S8 buffer: the depth as 24 bits in bits 31:8 (the layout 3D Test v2 read back on the
 * 9600; Gallium's util_pack_z_stencil for S8_UINT_Z24_UNORM: lrint(z x 0xFFFFFF) << 8), the stencil byte 0 (the engine
 * never uses stencil). Clamped to [0, 1] as RvZBits clamps a vertex's z; 1 is 0xFFFFFF00 exactly */
UInt32 RvZClearValue(float depth)
{
    double z;
    UInt32 u;
    if (!(depth > 0.0f)) return 0;           /* also NaN and -0 */
    if (depth >= 1.0f) return 0xFFFFFF00UL;
    z = (double)depth * 16777215.0 + 0.5;
    u = (UInt32)z;
    if (u > 0xFFFFFFUL) u = 0xFFFFFFUL;
    return u << 8;
}

/* ZB_BW_CNTL: fast fill and both compressions while the Z mask is in use (the buffer was cleared through it) and the
 * depth or stencil test is on; 0 otherwise. Gallium's r300_update_hyperz without HiZ (an RV350 has no HiZ RAM) */
UInt32 RvZBwCntl(int inUse, UInt32 zcntl)
{
    if (!inUse || !(zcntl & (R3D_Z_ENABLE | R3D_STENCIL_ENABLE))) return 0;
    return R3D_FAST_FILL_ENABLE | R3D_RD_COMP_ENABLE | R3D_WR_COMP_ENABLE;
}

/* ZB_CNTL (returned) and ZB_ZSTENCILCNTL (*zs). RAVE: None = neither tested nor written; True always passes; False
 * never. Unknown functions as LEQUAL (ATI's R200_3D; NV34 drew them LESS). */
UInt32 RvZCntl(unsigned long zfunc, int hasZ, int write, UInt32 *zs)
{
    UInt32 f;
    if (!hasZ || zfunc == RV_Z_NONE) { *zs = 0; return 0; }
    switch (zfunc) {
    case RV_Z_LT:    f = R3D_ZS_LESS; break;
    case RV_Z_EQ:    f = R3D_ZS_EQUAL; break;
    case RV_Z_LE:    f = R3D_ZS_LEQUAL; break;
    case RV_Z_GT:    f = R3D_ZS_GREATER; break;
    case RV_Z_NE:    f = R3D_ZS_NOTEQUAL; break;
    case RV_Z_GE:    f = R3D_ZS_GEQUAL; break;
    case RV_Z_TRUE:  f = R3D_ZS_ALWAYS; break;
    case RV_Z_FALSE: f = R3D_ZS_NEVER; break;
    /* R200_3D also takes GL's own codes, GL_NEVER 0x200 to GL_ALWAYS 0x207 (review of P1a) */
    case 0x200:      f = R3D_ZS_NEVER; break;
    case 0x201:      f = R3D_ZS_LESS; break;
    case 0x202:      f = R3D_ZS_EQUAL; break;
    case 0x203:      f = R3D_ZS_LEQUAL; break;
    case 0x204:      f = R3D_ZS_GREATER; break;
    case 0x205:      f = R3D_ZS_NOTEQUAL; break;
    case 0x206:      f = R3D_ZS_GEQUAL; break;
    case 0x207:      f = R3D_ZS_ALWAYS; break;
    default:         f = R3D_ZS_LEQUAL; break;  /* an unknown function: ATI's engine draws it as LEQUAL (Phase 1) */
    }
    *zs = f << R3D_Z_FUNC_SHIFT;
    return R3D_Z_ENABLE | (write ? R3D_Z_WRITE_ENABLE : 0);
}

/* FG_ALPHA_FUNC: RAVE's AlphaTest 1-7 are the R300 function codes 1-7 (LESS ... ALWAYS); the reference as a byte.
 * forceGreater0: ATI's texel kill for an ARGB16 texture (its alpha-0 texels are discarded), as a GREATER 0 test on the
 * fragment's alpha (DESIGN.md "Phase 1"; NV34 forced it for every RAVE blend). */
UInt32 RvAlphaFunc(unsigned long func, float ref, int forceGreater0)
{
    if (func >= RV_AT_LT && func <= RV_AT_TRUE)
        return R3D_FG_ALPHA_FUNC_ENABLE | ((UInt32)func << R3D_FG_ALPHA_FUNC_SHIFT) | Byte01(ref);
    if (forceGreater0) return R3D_FG_ALPHA_FUNC_ENABLE | R3D_FG_ALPHA_FUNC_GREATER;
    return 0;
}

/* The application's alpha test as ATI's R200_3D gates it (since 2026-11-27; DESIGN.md "Phase 1"): it runs
 * only while ATI's tag 1024 is set (R200_3D sets PP_CNTL's ALPHA_TEST_ENABLE from tag 1024's slot alone; tag 31 only
 * stores the function). R200_3D keeps the function as GL's 0x200 + v, so None is GL_NEVER: with 1024 set and None,
 * nothing passes (FG_ALPHA_FUNC function 0 = NEVER). The texel kill (forceGreater0) is not gated. */
UInt32 RvAlphaFuncAti(unsigned long func, float ref, int forceGreater0, int on)
{
    if (!on) return RvAlphaFunc(RV_AT_NONE, ref, forceGreater0);
    if (func == RV_AT_NONE) return R3D_FG_ALPHA_FUNC_ENABLE;                /* GL_NEVER */
    return RvAlphaFunc(func, ref, forceGreater0);
}

/* ---- F9 (DESIGN.md "F9"): the depth writes of a frame's repeated draws ------------------------------------------- */

/* whether FG_ALPHA_FUNC lets every fragment whose alpha is exactly 1 through, with a code to spare: it must pass an
 * alpha of 254 as well as 255, so that no decision rests on 1.0 landing on 255 exactly (review). Off and ALWAYS
 * always; GEQUAL with a reference up to 254; GREATER and NOTEQUAL up to 253. EQUAL and LEQUAL pass 1 only at 255
 * exactly, and NEVER and LESS never: no. (ATI's texel kill is GREATER 0.) */
int RvAlphaPassesOne(UInt32 alphaFunc)
{
    UInt32 f, ref;
    if (!(alphaFunc & R3D_FG_ALPHA_FUNC_ENABLE)) return 1;
    f = (alphaFunc >> R3D_FG_ALPHA_FUNC_SHIFT) & 7;
    ref = alphaFunc & 255;
    switch (f) {
    case 4:                                     /* GREATER */
    case 5: return ref <= 253;                  /* NOTEQUAL */
    case 6: return ref <= 254;                  /* GEQUAL */
    case 7: return 1;                           /* ALWAYS */
    default: return 0;                          /* NEVER, LESS, EQUAL, LEQUAL */
    }
}

void RvZRepReset(RvZRep *r)
{
    r->first = r->count = r->vFirst = r->vCount = 0;
    r->next = RV_ZR_DRAWS;                      /* none */
}

/* What a draw about to go under this depth state does to the memory (zcntl and zs as RvZCntl made them; noDiscard: no
 * alpha test can reject one of its pixels):
 *   no depth write, or one that can only move the buffer nearer or leave it (LESS, LEQUAL, EQUAL, NEVER): the memory
 *     holds (KEEP). With LESS or LEQUAL and noDiscard the draw itself may be remembered (ENTER): each of its fragments
 *     either wrote its depth or failed against a nearer one, and every later fragment only moves the buffer nearer, so
 *     afterwards the buffer is at or nearer than every one of its fragments, even where it covers a pixel twice;
 *   ALWAYS: the buffer takes the depth of whatever fragment came last, so every remembered draw may now be behind it:
 *     forget them all (RESET). It is not remembered itself: where it covers a pixel twice the last fragment, not the
 *     nearest, stays (review 1: two triangles at 0.3 then 0.6 leave 0.6, and its repeat under LEQUAL would write 0.3);
 *   GREATER, GEQUAL, NOTEQUAL, or a write without the test (RvZCntl never makes one): the buffer may move away: RESET. */
int RvZRepClass(UInt32 zcntl, UInt32 zs, int noDiscard)
{
    UInt32 f;
    if (!(zcntl & R3D_Z_WRITE_ENABLE)) return RV_ZR_KEEP;
    if (!(zcntl & R3D_Z_ENABLE)) return RV_ZR_RESET;
    f = (zs >> R3D_Z_FUNC_SHIFT) & 7;
    switch (f) {
    case R3D_ZS_LESS:
    case R3D_ZS_LEQUAL:  return noDiscard ? RV_ZR_ENTER : RV_ZR_KEEP;
    case R3D_ZS_EQUAL:
    case R3D_ZS_NEVER:   return RV_ZR_KEEP;
    default:             return RV_ZR_RESET;    /* ALWAYS, GREATER, GEQUAL, NOTEQUAL */
    }
}

/* whether a draw under this depth state may go without its depth write if it repeats a remembered draw: it writes,
 * and passes only where the buffer is at its depth or farther (LESS, LEQUAL, EQUAL). Over a remembered draw's pixels
 * the buffer is at that draw's depth or nearer, so such a draw passes only where the buffer holds exactly its depth. */
int RvZRepCanSkip(UInt32 zcntl, UInt32 zs)
{
    UInt32 f;
    if (!(zcntl & R3D_Z_WRITE_ENABLE) || !(zcntl & R3D_Z_ENABLE)) return 0;
    f = (zs >> R3D_Z_FUNC_SHIFT) & 7;
    return f == R3D_ZS_LESS || f == R3D_ZS_LEQUAL || f == R3D_ZS_EQUAL;
}

/* vertex i's x, y, z, invW (the first four floats of TQAVGouraud and TQAVTexture alike), as their bits: read as the
 * floats they are and turned to bits through FBits's union (the engine is built without -fno-strict-aliasing, and its
 * memcpy is a byte loop: review 8) */
static void ZRepPos(const void *v, UInt32 stride, UInt32 i, UInt32 out[4])
{
    const float *f = (const float *)((const UInt8 *)v + (unsigned long)i * stride);
    out[0] = FBits(f[0]);
    out[1] = FBits(f[1]);
    out[2] = FBits(f[2]);
    out[3] = FBits(f[3]);
}

/* a hash of a draw's positions: compared before the positions themselves, so that telling a draw from 64 remembered
 * ones costs 64 word compares (review 8: UT's opaque pass is never a repeat, and is searched in full). Any value would
 * be right: a match is always confirmed position by position */
UInt32 RvZRepHash(const void *v, UInt32 stride, UInt32 n)
{
    UInt32 i, k, p[4], h = 2166136261UL;
    for (i = 0; i < n; i++) {
        ZRepPos(v, stride, i, p);
        for (k = 0; k < 4; k++) h = (h ^ p[k]) * 16777619UL;
    }
    return h;
}

static int ZRepSame(const RvZRep *r, const RvZRepDraw *e, const void *v, UInt32 stride, UInt32 n, UInt32 mode, int lay,
                    int lean, UInt32 hash)
{
    UInt32 i, p[4];
    const UInt32 *q;
    if (e->hash != hash || e->n != n || e->mode != mode || e->lay != (UInt32)lay || e->lean != (UInt32)lean ||
        e->stride != stride)
        return 0;
    for (i = 0; i < n; i++) {
        ZRepPos(v, stride, i, p);
        q = r->pos[(e->at + i) % RV_ZR_VERTS];
        if (p[0] != q[0] || p[1] != q[1] || p[2] != q[2] || p[3] != q[3]) return 0;
    }
    return 1;
}

/* 1 if this draw repeats a remembered one: the same vertex count, mode, layout, leanness and vertex call (stride: a
 * DrawVGouraud fan goes to the chip as a fan under F2, a DrawVTexture one whose texture is missing as a list of
 * triangles, review 2), every position bit for bit. The draw after the last one found is tried first (UT repeats a
 * surface's draws in the order it drew them), then every draw remembered, newest first. */
int RvZRepFind(RvZRep *r, const void *v, UInt32 stride, UInt32 n, UInt32 mode, int lay, int lean)
{
    UInt32 k, slot, h;
    if (!r->count || !v || n == 0) return 0;
    h = RvZRepHash(v, stride, n);
    if (r->next < RV_ZR_DRAWS && (r->next + RV_ZR_DRAWS - r->first) % RV_ZR_DRAWS < r->count &&
        ZRepSame(r, &r->d[r->next], v, stride, n, mode, lay, lean, h)) {
        r->next = (r->next + 1) % RV_ZR_DRAWS;
        return 1;
    }
    for (k = r->count; k > 0; k--) {
        slot = (r->first + k - 1) % RV_ZR_DRAWS;
        if (ZRepSame(r, &r->d[slot], v, stride, n, mode, lay, lean, h)) {
            r->next = (slot + 1) % RV_ZR_DRAWS;
            return 1;
        }
    }
    return 0;
}

/* remember a draw (after it went to the GPU whole). The oldest go first when either ring is full; a draw with more
 * vertices than the ring holds is not remembered (that is never wrong: it only finds nothing to repeat). */
void RvZRepAdd(RvZRep *r, const void *v, UInt32 stride, UInt32 n, UInt32 mode, int lay, int lean)
{
    UInt32 i, slot;
    RvZRepDraw *e;
    if (!v || n == 0 || n > RV_ZR_VERTS) return;
    while (r->count && (r->count == RV_ZR_DRAWS || r->vCount + n > RV_ZR_VERTS)) {
        e = &r->d[r->first];
        r->vFirst = (r->vFirst + e->n) % RV_ZR_VERTS;
        r->vCount -= e->n;
        if (r->next == r->first) r->next = RV_ZR_DRAWS;     /* it was the draw to try first */
        r->first = (r->first + 1) % RV_ZR_DRAWS;
        r->count--;
    }
    if (!r->count) r->vFirst = r->vCount = 0;
    slot = (r->first + r->count) % RV_ZR_DRAWS;
    e = &r->d[slot];
    e->n = n;
    e->mode = mode;
    e->lay = (UInt32)lay;
    e->lean = (UInt32)lean;
    e->stride = stride;
    e->hash = RvZRepHash(v, stride, n);
    e->at = (r->vFirst + r->vCount) % RV_ZR_VERTS;
    for (i = 0; i < n; i++) ZRepPos(v, stride, i, r->pos[(e->at + i) % RV_ZR_VERTS]);
    r->vCount += n;
    r->count++;
    if (r->next == slot) r->next = RV_ZR_DRAWS;     /* a slot reused: not the draw that followed the last one found */
}

/* RAVE's channel mask (r 1, g 2, b 4, a 8) as RB3D_COLOR_CHANNEL_MASK (blue 1, green 2, red 4, alpha 8) */
UInt32 RvChannelMask(unsigned long m)
{
    return ((m & 1) ? R3D_RED_MASK_EN : 0) | ((m & 2) ? R3D_GREEN_MASK_EN : 0) | ((m & 4) ? R3D_BLUE_MASK_EN : 0) |
           ((m & 8) ? R3D_ALPHA_MASK_EN : 0);
}

/* TX_FILTER0 for unit 0: RAVE textures wrap (GL tags may clamp); bitmaps clamp to the edge. Fast = nearest; Mid and
 * Best = bilinear, and between mip levels nearest (Mid) or linear (Best) (NV34's mapping). */
UInt32 RvTexFilter0(unsigned long filter, unsigned long wrapU, unsigned long wrapV, int rect, int levels)
{
    UInt32 s = rect || wrapU == RV_GL_CLAMP ? R3D_TX_CLAMP_TO_EDGE : R3D_TX_REPEAT;
    UInt32 t = rect || wrapV == RV_GL_CLAMP ? R3D_TX_CLAMP_TO_EDGE : R3D_TX_REPEAT;
    UInt32 f = (0UL << R3D_TX_ID_SHIFT) | R3D_TX_CLAMP_S(s) | R3D_TX_CLAMP_T(t);
    if (rect || filter == RV_FILTER_FAST) {
        f |= R3D_TX_MAG_FILTER_NEAREST | R3D_TX_MIN_FILTER_NEAREST;
        if (levels > 1) f |= R3D_TX_MIN_FILTER_MIP_NEAREST;
    } else {
        f |= R3D_TX_MAG_FILTER_LINEAR | R3D_TX_MIN_FILTER_LINEAR;
        if (levels > 1) f |= filter == RV_FILTER_BEST ? R3D_TX_MIN_FILTER_MIP_LINEAR : R3D_TX_MIN_FILTER_MIP_NEAREST;
    }
    /* MAX_MIP_LEVEL is the FINEST level the GPU may use, not the last one: Mesa's r300_state_derived.c writes
     * R300_TX_MAX_MIP_LEVEL(min_level) under "the MAX_MIP level is the largest (finest) one"; the last level is
     * TX_FORMAT0's NUM_LEVELS. 0 = every level. Hardware run 2 had levels - 1 here: S15 drew the 1x1 level (white) at
     * every size. */
    f |= R3D_TX_MAX_MIP_LEVEL(0);
    return f;
}

/* P1b: TX_FILTER0 for unit 1, as R200_3D sets its unit 1 from tags 1015 (min) and 1016 (mag): 0 nearest, any other
 * value bilinear, and no mip filter, so a mipmapped texture is read at its level 0 (UT sets 1, "bilinear, base level
 * only"); wrap as unit 0's (from 1030/1031 once set, else the context's GL tags); the unit's ID in TX_ID (X's
 * R300TextureSetup: unit << R300_TX_ID_SHIFT) */
UInt32 RvTexFilter1(unsigned long minF, unsigned long magF, unsigned long wrapU, unsigned long wrapV, int rect)
{
    UInt32 s = rect || wrapU == RV_GL_CLAMP ? R3D_TX_CLAMP_TO_EDGE : R3D_TX_REPEAT;
    UInt32 t = rect || wrapV == RV_GL_CLAMP ? R3D_TX_CLAMP_TO_EDGE : R3D_TX_REPEAT;
    return (1UL << R3D_TX_ID_SHIFT) | R3D_TX_CLAMP_S(s) | R3D_TX_CLAMP_T(t) |
           (magF ? R3D_TX_MAG_FILTER_LINEAR : R3D_TX_MAG_FILTER_NEAREST) |
           (minF ? R3D_TX_MIN_FILTER_LINEAR : R3D_TX_MIN_FILTER_NEAREST) | R3D_TX_MAX_MIP_LEVEL(0);
}

/* P2b: TX_FILTER0 for unit 0 of a GL context, from GL's own filters (tags 39 mag and 40 min: GL_NEAREST 0x2600,
 * GL_LINEAR 0x2601, the mipmap filters 0x2700-0x2703) and wraps (37/38: 0 repeat, 1 clamp; ATI's renderer sends GL_CLAMP
 * and GL_CLAMP_TO_EDGE alike, so both clamp to the edge). A mip filter only when the texture has levels (one level and
 * a mipmap filter: that level, as RvTexFilter0); an unknown min filter as GL_LINEAR */
UInt32 RvGlTexFilter(unsigned long magF, unsigned long minF, unsigned long wrapS, unsigned long wrapT, int levels)
{
    UInt32 s = wrapS == RV_GL_CLAMP ? R3D_TX_CLAMP_TO_EDGE : R3D_TX_REPEAT;
    UInt32 t = wrapT == RV_GL_CLAMP ? R3D_TX_CLAMP_TO_EDGE : R3D_TX_REPEAT;
    UInt32 f = (0UL << R3D_TX_ID_SHIFT) | R3D_TX_CLAMP_S(s) | R3D_TX_CLAMP_T(t) |
               (magF == 0x2600UL ? R3D_TX_MAG_FILTER_NEAREST : R3D_TX_MAG_FILTER_LINEAR);
    switch (minF) {
    case 0x2600UL: f |= R3D_TX_MIN_FILTER_NEAREST; break;
    case 0x2700UL: f |= R3D_TX_MIN_FILTER_NEAREST | (levels > 1 ? R3D_TX_MIN_FILTER_MIP_NEAREST : 0); break;
    case 0x2701UL: f |= R3D_TX_MIN_FILTER_LINEAR | (levels > 1 ? R3D_TX_MIN_FILTER_MIP_NEAREST : 0); break;
    case 0x2702UL: f |= R3D_TX_MIN_FILTER_NEAREST | (levels > 1 ? R3D_TX_MIN_FILTER_MIP_LINEAR : 0); break;
    case 0x2703UL: f |= R3D_TX_MIN_FILTER_LINEAR | (levels > 1 ? R3D_TX_MIN_FILTER_MIP_LINEAR : 0); break;
    default: f |= R3D_TX_MIN_FILTER_LINEAR; break;
    }
    return f | R3D_TX_MAX_MIP_LEVEL(0);
}

/* TX_FORMAT0: width - 1, height - 1, the last level (Gallium: NUM_LEVELS = last_level), TXPITCH_EN for bitmaps */
UInt32 RvTexFormat0(UInt32 w, UInt32 h, int levels, int pitchEn)
{
    return ((w - 1) << R3D_TXWIDTH_SHIFT) | ((h - 1) << R3D_TXHEIGHT_SHIFT) | R3D_TX_NUM_LEVELS((UInt32)(levels - 1)) |
           (pitchEn ? R3D_TXPITCH_EN : 0);
}

/* TX_FORMAT1: X's R300TexFormats, blue from the lowest bits, alpha from the highest (3D Test v2 T: exact) */
UInt32 RvTexFormat1(int gf)
{
    UInt32 sw = (R3D_TX_FORMAT_X << R3D_TX_FORMAT_B_SHIFT) | (R3D_TX_FORMAT_Y << R3D_TX_FORMAT_G_SHIFT) |
                (R3D_TX_FORMAT_Z << R3D_TX_FORMAT_R_SHIFT) | (R3D_TX_FORMAT_W << R3D_TX_FORMAT_A_SHIFT);
    if (gf == RV_GF_1555) return sw | R3D_TX_FORMAT_W1Z5Y5X5;
    if (gf == RV_GF_4444) return sw | R3D_TX_FORMAT_W4Z4Y4X4;
    return sw | R3D_TX_FORMAT_W8Z8Y8X8;
}

/* ---- texels -------------------------------------------------------------------------------------------------------- */

UInt32 RvAlign(UInt32 v, UInt32 a)
{
    return (v + a - 1) & ~(a - 1);
}

UInt32 RvLog2(UInt32 v)
{
    UInt32 n = 0;
    while ((1UL << n) < v && n < 31) n++;
    return n;
}

int RvIsPow2(UInt32 v)
{
    return v && !(v & (v - 1));
}

/* the texel format in VRAM: 16-bit RAVE types stay 16-bit (NV34 rave-5: UT ran out of VRAM at 32), everything else
 * becomes ARGB8888. YUV is not taken. */
int RvTexGpuFormat(int t, UInt32 *bpp)
{
    switch (t) {
    case RV_PIX_RGB16: case RV_PIX_ARGB16:
        *bpp = 2;
        return RV_GF_1555;
    case RV_PIX_ARGB16_4444:
        *bpp = 2;
        return RV_GF_4444;
    case RV_PIX_ALPHA1: case RV_PIX_RGB32: case RV_PIX_ARGB32: case RV_PIX_CL4: case RV_PIX_CL8: case RV_PIX_RGB16_565:
    case RV_PIX_RGB24: case RV_PIX_RGB8_332: case RV_PIX_ACL16_88: case RV_PIX_I8: case RV_PIX_AI16_88:
    case RV_PIX_GL_RGBA8: case RV_PIX_GL_RGBA4:         /* P2b: ATI's own, GL's component order */
        *bpp = 4;
        return RV_GF_8888;
    }
    *bpp = 0;
    return -1;
}

/* P1f: as RvTexGpuFormat, but CL4 and CL8 as ARGB1555 when cl16 (R200_3D's: hardware run 20's S6, every texel at 5 bits
 * a channel even with kQATexture_NoCompression; audit (e4) for CL4). RvTexConvertLevel packs their table's colours */
int RvTexGpuFormatCL(int t, int cl16, UInt32 *bpp)
{
    if (cl16 && (t == RV_PIX_CL4 || t == RV_PIX_CL8)) {
        *bpp = 2;
        return RV_GF_1555;
    }
    return RvTexGpuFormat(t, bpp);
}

/* P1g (R5): as RvTexGpuFormatCL, and with c16 ARGB32 as ARGB4444 and RGB32 as ARGB1555: R200_3D's default for a
 * texture or bitmap made without NoCompression while its device's owner has tag 1027 other than 4 (func_3030,
 * code+0x3030..0x3094; hardware run 22's S52). RvTexConvertLevel packs them */
int RvTexGpuFormatAti(int t, int cl16, int c16, UInt32 *bpp)
{
    if (c16 && t == RV_PIX_ARGB32) {
        *bpp = 2;
        return RV_GF_4444;
    }
    if (c16 && t == RV_PIX_RGB32) {
        *bpp = 2;
        return RV_GF_1555;
    }
    return RvTexGpuFormatCL(t, cl16, bpp);
}

/* Mesa's r300 layout for a linear texture: each row on 32 bytes, each level after the last, on 32 bytes. Returns the
 * number of levels laid out (levels, or fewer if 1 x 1 comes first). */
int RvTexLayout(UInt32 w, UInt32 h, UInt32 bpp, int levels, UInt32 *levelOff, UInt32 *pitch0, UInt32 *size)
{
    UInt32 off = 0;
    int i;
    for (i = 0; i < levels && i < RV_MAX_LEVELS; i++) {
        UInt32 lw = w >> i, lh = h >> i, pitch;
        if (lw == 0) lw = 1;
        if (lh == 0) lh = 1;
        pitch = RvAlign(lw * bpp, 32);
        if (i == 0) *pitch0 = pitch;
        levelOff[i] = off;
        off += RvAlign(pitch * lh, 32);
        if (lw == 1 && lh == 1) { i++; break; }
    }
    *size = off;
    return i;
}

static UInt32 RdBE16(const UInt8 *p) { return ((UInt32)p[0] << 8) | p[1]; }
static UInt32 RdBE32(const UInt8 *p) { return ((UInt32)p[0] << 24) | ((UInt32)p[1] << 16) | ((UInt32)p[2] << 8) | p[3]; }

static UInt32 Rep5(UInt32 v) { return (v << 3) | (v >> 2); }

/* one source texel as ARGB32 (NV34's texel(), extended): a colour table maps CL4/CL8/ACL16 (no table: a grey ramp),
 * transparent0 makes index 0 transparent */
UInt32 RvTexelARGB(int t, const UInt8 *row, UInt32 x, const UInt32 *clut, int transparent0)
{
    UInt32 v, i, r, g, b;
    switch (t) {
    case RV_PIX_ARGB32:
        return RdBE32(row + 4 * x);
    case RV_PIX_RGB32:
        return RdBE32(row + 4 * x) | 0xFF000000UL;
    case RV_PIX_RGB24:
        return 0xFF000000UL | ((UInt32)row[3 * x] << 16) | ((UInt32)row[3 * x + 1] << 8) | row[3 * x + 2];
    case RV_PIX_RGB16: case RV_PIX_ARGB16:
        v = RdBE16(row + 2 * x);
        return ((t == RV_PIX_RGB16 || (v & 0x8000)) ? 0xFF000000UL : 0) | (Rep5((v >> 10) & 31) << 16) |
               (Rep5((v >> 5) & 31) << 8) | Rep5(v & 31);
    case RV_PIX_RGB16_565:
        v = RdBE16(row + 2 * x);
        r = (v >> 11) & 31;
        g = (v >> 5) & 63;
        b = v & 31;
        return 0xFF000000UL | (Rep5(r) << 16) | (((g << 2) | (g >> 4)) << 8) | Rep5(b);
    case RV_PIX_ARGB16_4444:
        v = RdBE16(row + 2 * x);
        return (((v >> 12) & 15) * 0x11UL << 24) | (((v >> 8) & 15) * 0x11UL << 16) | (((v >> 4) & 15) * 0x11UL << 8) |
               ((v & 15) * 0x11UL);
    case RV_PIX_GL_RGBA8:                       /* P2b: bytes R, G, B, A (GL's RGBA, UNSIGNED_BYTE) */
        return ((UInt32)row[4 * x + 3] << 24) | ((UInt32)row[4 * x] << 16) | ((UInt32)row[4 * x + 1] << 8) |
               row[4 * x + 2];
    case RV_PIX_GL_RGBA4:                       /* P2b: R, G, B, A nibbles from the top of a big-endian halfword */
        v = RdBE16(row + 2 * x);
        return ((v & 15) * 0x11UL << 24) | (((v >> 12) & 15) * 0x11UL << 16) | (((v >> 8) & 15) * 0x11UL << 8) |
               (((v >> 4) & 15) * 0x11UL);
    case RV_PIX_RGB8_332:
        v = row[x];
        r = (v >> 5) & 7;
        g = (v >> 2) & 7;
        b = v & 3;
        return 0xFF000000UL | (((r << 5) | (r << 2) | (r >> 1)) << 16) | (((g << 5) | (g << 2) | (g >> 1)) << 8) | (b * 0x55UL);
    case RV_PIX_I8:
        v = row[x];
        return 0xFF000000UL | (v * 0x010101UL);
    case RV_PIX_AI16_88:
        v = RdBE16(row + 2 * x);
        return ((v >> 8) << 24) | ((v & 0xFF) * 0x010101UL);
    case RV_PIX_CL8: case RV_PIX_CL4: case RV_PIX_ACL16_88:
        if (t == RV_PIX_CL8) i = row[x];
        else if (t == RV_PIX_CL4) i = (row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15;
        else i = row[2 * x + 1];
        if (transparent0 && i == 0) return 0;
        v = clut ? (clut[i] | 0xFF000000UL) : 0xFF000000UL | ((t == RV_PIX_CL4 ? i * 17 : i) * 0x010101UL);
        if (t == RV_PIX_ACL16_88) v = (v & 0x00FFFFFFUL) | ((UInt32)row[2 * x] << 24);
        return v;
    case RV_PIX_ALPHA1:
        return (row[x >> 3] & (0x80 >> (x & 7))) ? 0xFFFFFFFFUL : 0;
    }
    return 0xFFFF00FFUL;
}

/* RAVE's origin: (u, v) = (0, 0) is the image's BOTTOM-left unless kQATexture_FlipOrigin (NV34 rave-5: UT's menu and
 * text upside down otherwise); bitmaps draw top-down unless kQABitmap_FlipOrigin. The GPU's row 0 is t = 0. */
int RvTexFlip(int rect, unsigned long flags)
{
    return rect ? (flags & RV_TEXF_FLIP) != 0 : (flags & RV_TEXF_FLIP) == 0;
}

/* One level into the RAM copy, in VRAM's byte order: the GPU reads a 32-bit texel's bytes as B, G, R, A and a 16-bit
 * texel's as low, high (3D Test v2 T1/T3/T5/T7: exact with no swap). dst row y holds source row (flip ? h-1-y : y);
 * the bytes after a row's texels, up to dstPitch, are 0. */
void RvTexConvertLevel(int t, const UInt8 *src, long srcRowBytes, UInt32 w, UInt32 h, int flip, const UInt32 *clut,
                       int transparent0, int gf, UInt8 *dst, UInt32 dstPitch)
{
    UInt32 x, y, used = w * (gf == RV_GF_8888 ? 4 : 2);
    for (y = 0; y < h; y++) {
        const UInt8 *row = src + (long)(flip ? h - 1 - y : y) * srcRowBytes;
        UInt8 *d = dst + y * dstPitch;
        if (gf == RV_GF_8888) {
            for (x = 0; x < w; x++) {
                UInt32 v = RvTexelARGB(t, row, x, clut, transparent0);
                d[4 * x] = (UInt8)v;
                d[4 * x + 1] = (UInt8)(v >> 8);
                d[4 * x + 2] = (UInt8)(v >> 16);
                d[4 * x + 3] = (UInt8)(v >> 24);
            }
        } else if (t == RV_PIX_CL4 || t == RV_PIX_CL8 || t == RV_PIX_ARGB32 || t == RV_PIX_RGB32) {
            /* P1f: a colour table's texel stored as ARGB1555 (RvTexGpuFormatCL): each channel's top 5 bits, alpha 1
             * where the table's alpha is 128 or more (a transparent index: 0). P1g (R5): ARGB32 as ARGB4444 and RGB32
             * as ARGB1555 the same way, each channel's top bits (hardware run 22's S52: R200_3D's, within one unit
             * once the GPU widens them by repeating their bits) */
            for (x = 0; x < w; x++) {
                UInt32 a = RvTexelARGB(t, row, x, clut, transparent0), v;
                if (gf == RV_GF_4444)
                    v = ((a >> 28) << 12) | (((a >> 20) & 15) << 8) | (((a >> 12) & 15) << 4) | ((a >> 4) & 15);
                else
                    v = ((a >> 31) << 15) | (((a >> 19) & 31) << 10) | (((a >> 11) & 31) << 5) | ((a >> 3) & 31);
                d[2 * x] = (UInt8)v;
                d[2 * x + 1] = (UInt8)(v >> 8);
            }
        } else {
            UInt32 set = t == RV_PIX_RGB16 ? 0x8000UL : 0;     /* RGB16's bit 15 is not alpha: opaque (NV34) */
            for (x = 0; x < w; x++) {
                UInt32 v = RdBE16(row + 2 * x) | set;
                d[2 * x] = (UInt8)v;
                d[2 * x + 1] = (UInt8)(v >> 8);
            }
        }
        for (x = used; x < dstPitch; x++) d[x] = 0;
    }
}

/* ---- the VRAM allocator ------------------------------------------------------------------------------------------ */

static int PageUsed(const RvAlloc *a, UInt32 p) { return (a->used[p >> 3] >> (p & 7)) & 1; }

static void PageMark(RvAlloc *a, UInt32 p, int on)
{
    if (on) a->used[p >> 3] |= (UInt8)(1 << (p & 7));
    else a->used[p >> 3] &= (UInt8)~(1 << (p & 7));
}

void RvAllocInit(RvAlloc *a, UInt32 arenaOff, UInt32 arenaSize)
{
    UInt8 *p = (UInt8 *)a;
    UInt32 i;
    for (i = 0; i < sizeof(*a); i++) p[i] = 0;
    if (arenaSize > RV_ARENA_MAX) arenaSize = RV_ARENA_MAX;
    a->arenaOff = arenaOff;
    a->pages = arenaSize / RV_PAGE;
    a->arenaSize = a->pages * RV_PAGE;
    a->freePages = a->pages;
    a->lowPages = a->limitPages = a->pages;             /* the whole arena is the low region until RvAllocSetLow */
}

/* Run 31, right after RvAllocInit: the arena's first lowBytes are its low region, and the limit comes down to it (the
 * upper region waits for RvAllocRaise). Returns 0, changing nothing, once anything is allocated or if lowBytes is not
 * within the arena. */
int RvAllocSetLow(RvAlloc *a, UInt32 lowBytes)
{
    UInt32 low = lowBytes / RV_PAGE;
    if (a->recs || low == 0 || low > a->pages) return 0;
    a->lowPages = a->limitPages = low;
    a->freePages = low;
    return 1;
}

/* Run 31: the upper region proven: the limit up to the whole arena. Its pages are all free (no allocation could reach
 * them). Returns whether the limit moved. */
int RvAllocRaise(RvAlloc *a)
{
    if (a->limitPages >= a->pages) return 0;
    a->freePages += a->pages - a->limitPages;
    a->limitPages = a->pages;
    return 1;
}

/* the lowest used page in [p, p + n), or p + n when they are all free; a whole free byte of the map at a time where it
 * can (run 31: 96 MB is 98304 pages) */
static UInt32 LowestUsed(const RvAlloc *a, UInt32 p, UInt32 n)
{
    UInt32 q = p, end = p + n;
    while (q < end) {
        if ((q & 7) == 0 && end - q >= 8 && a->used[q >> 3] == 0) { q += 8; continue; }
        if (PageUsed(a, q)) return q;
        q++;
    }
    return end;
}

/* the highest used page in [p, p + n), or p + n when they are all free */
static UInt32 HighestUsed(const RvAlloc *a, UInt32 p, UInt32 n)
{
    UInt32 q = p + n;
    while (q > p) {
        if ((q & 7) == 0 && q - p >= 8 && a->used[(q >> 3) - 1] == 0) { q -= 8; continue; }
        q--;
        if (PageUsed(a, q)) return q;
    }
    return p + n;
}

/* the n free pages from p become record `slot` (empty): marked, counted; returns their VRAM offset */
static UInt32 TakeRun(RvAlloc *a, UInt32 slot, UInt32 p, UInt32 n, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag)
{
    UInt32 q, used;
    for (q = p; q < p + n; q++) PageMark(a, q, 1);
    a->rec[slot].off = a->arenaOff + p * RV_PAGE;
    a->rec[slot].size = n * RV_PAGE;
    a->rec[slot].ownerHi = ownerHi;
    a->rec[slot].ownerLo = ownerLo;
    a->rec[slot].kind = kind;
    a->rec[slot].tag = tag;
    a->freePages -= n;
    a->recs++;
    used = a->limitPages - a->freePages;
    if (used > a->peakPages) a->peakPages = used;
    if (a->recs > a->peakRecs) a->peakRecs = a->recs;
    return a->rec[slot].off;
}

/* Placement on page runs below capPages (no higher than limitPages); align is in bytes (a power of two; up to a page
 * is a page). The arena's own offset is aligned to anything asked here (32 MB), so page alignment within it is VRAM
 * alignment. Bottom-up (fromTop 0) is first fit, exactly as every build through run 30 placed (hosttest checks it
 * against that code); from the top it is the highest aligned run that fits. Returns 0 when it does not fit or the
 * record table is full (the arena never starts at 0, so 0 is never an allocation). */
UInt32 RvAllocGetIn(RvAlloc *a, UInt32 bytes, UInt32 align, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag,
                    UInt32 capPages, int fromTop)
{
    UInt32 n, step, p, q, slot;
    if (capPages > a->limitPages) capPages = a->limitPages;
    if (bytes == 0 || bytes > capPages * RV_PAGE) { a->fails++; return 0; }
    n = (bytes + RV_PAGE - 1) / RV_PAGE;
    step = align > RV_PAGE ? align / RV_PAGE : 1;
    for (slot = 0; slot < RV_ALLOCS && a->rec[slot].size; slot++)
        ;
    if (slot == RV_ALLOCS || n > a->freePages) { a->fails++; return 0; }
    if (!fromTop) {
        p = 0;
        while (p + n <= capPages) {
            q = LowestUsed(a, p, n);
            if (q == p + n) goto found;
            q++;                                        /* past the used page q and any whole used bytes after it */
            while ((q & 7) == 0 && q + 8 <= capPages && a->used[q >> 3] == 0xFF) q += 8;
            p = (q + step - 1) / step * step;           /* back on the alignment */
        }
    } else {
        p = (capPages - n) / step * step;               /* the highest aligned start that ends within the cap */
        for (;;) {
            q = HighestUsed(a, p, n);
            if (q == p + n) goto found;
            while ((q & 7) == 0 && q >= 8 && a->used[(q >> 3) - 1] == 0xFF) q -= 8;   /* whole used bytes below q */
            if (q < n) break;                           /* a run must now end at or below q: none fits */
            p = (q - n) / step * step;
        }
    }
    a->fails++;
    return 0;
found:
    return TakeRun(a, slot, p, n, ownerHi, ownerLo, kind, tag);
}

/* 2026-12-27: exactly the pages [off, off + bytes), which must be whole, inside the arena below its limit and all free;
 * otherwise 0 and nothing is changed (not a failed allocation: fails counts those a program asked for). For memory
 * whose place is not the allocator's to choose: a second display's picture (RV_AK_HEAD) */
UInt32 RvAllocAt(RvAlloc *a, UInt32 off, UInt32 bytes, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag)
{
    UInt32 p, n, slot;
    if (off == 0 || bytes == 0 || off % RV_PAGE || bytes % RV_PAGE || off < a->arenaOff) return 0;
    p = (off - a->arenaOff) / RV_PAGE;
    n = bytes / RV_PAGE;
    if (p >= a->limitPages || n > a->limitPages - p || LowestUsed(a, p, n) != p + n) return 0;
    for (slot = 0; slot < RV_ALLOCS && a->rec[slot].size; slot++)
        ;
    if (slot == RV_ALLOCS) return 0;
    return TakeRun(a, slot, p, n, ownerHi, ownerLo, kind, tag);
}

/* first fit in the low region: the ring, the vertex buffers, the back and Z buffers, and every texture of a process
 * that keeps to the low region (rv_main.c's "arena 32") */
UInt32 RvAllocGet(RvAlloc *a, UInt32 bytes, UInt32 align, UInt32 ownerHi, UInt32 ownerLo, UInt32 kind, UInt32 tag)
{
    return RvAllocGetIn(a, bytes, align, ownerHi, ownerLo, kind, tag, a->lowPages, 0);
}

static void FreeSlot(RvAlloc *a, UInt32 slot)
{
    UInt32 p0 = (a->rec[slot].off - a->arenaOff) / RV_PAGE, n = a->rec[slot].size / RV_PAGE, p;
    for (p = p0; p < p0 + n; p++) PageMark(a, p, 0);
    a->freePages += n;
    a->recs--;
    a->rec[slot].size = 0;
    a->rec[slot].kind = RV_AK_FREE;
}

int RvAllocFree(RvAlloc *a, UInt32 off)
{
    UInt32 slot;
    if (off == 0) return 0;
    for (slot = 0; slot < RV_ALLOCS; slot++)
        if (a->rec[slot].size && a->rec[slot].off == off) { FreeSlot(a, slot); return 1; }
    return 0;
}

int RvAllocFreeOwner(RvAlloc *a, UInt32 ownerHi, UInt32 ownerLo)
{
    UInt32 slot;
    int n = 0;
    for (slot = 0; slot < RV_ALLOCS; slot++)
        if (a->rec[slot].size && a->rec[slot].ownerHi == ownerHi && a->rec[slot].ownerLo == ownerLo) {
            FreeSlot(a, slot);
            n++;
        }
    a->freedDead += (UInt32)n;
    return n;
}

UInt32 RvAllocFreeBytes(const RvAlloc *a)
{
    return a->freePages * RV_PAGE;
}

/* run 31: the free bytes below capPages (no higher than limitPages): what one process may still use (rv_main.c's per
 * second "arena free") */
UInt32 RvAllocFreeBelow(const RvAlloc *a, UInt32 capPages)
{
    UInt32 p = 0, used = 0, b;
    if (capPages > a->limitPages) capPages = a->limitPages;
    while (p < capPages) {
        if ((p & 7) == 0 && p + 8 <= capPages) {
            b = a->used[p >> 3];
            b = b - ((b >> 1) & 0x55);
            b = (b & 0x33) + ((b >> 2) & 0x33);
            used += (b + (b >> 4)) & 0x0F;
            p += 8;
        } else {
            used += (UInt32)PageUsed(a, p);
            p++;
        }
    }
    return (capPages - used) * RV_PAGE;
}

/* 0 when consistent: every record inside the arena below its limit on whole pages, no two overlapping, the page map
 * exactly the records' pages (and nothing marked at or above the limit), the counts right. Otherwise a code naming the
 * first breach (hosttest). */
int RvAllocCheck(const RvAlloc *a)
{
    UInt32 slot, p, recs = 0, usedPages = 0, owned, met = 0, n;
    if (a->lowPages > a->limitPages || a->limitPages > a->pages || a->pages * RV_PAGE != a->arenaSize) return 7;
    for (slot = 0; slot < RV_ALLOCS; slot++) {
        const RvAllocRec *r = &a->rec[slot];
        if (!r->size) continue;
        recs++;
        if (r->off < a->arenaOff || r->off + r->size > a->arenaOff + a->limitPages * RV_PAGE) return 1;
        if ((r->off - a->arenaOff) % RV_PAGE || r->size % RV_PAGE) return 2;
        for (p = (r->off - a->arenaOff) / RV_PAGE; p < (r->off - a->arenaOff + r->size) / RV_PAGE; p++)
            if (!PageUsed(a, p)) return 3;
    }
    /* the used pages from record to record: where one ends the next starts, or a free page. A page with no record, two
     * records at one page, or one that starts inside another (never met here) is a breach */
    for (p = 0; p < a->pages; p += n) {
        n = 1;
        if (!PageUsed(a, p)) continue;
        if (p >= a->limitPages) return 8;
        owned = 0;
        for (slot = 0; slot < RV_ALLOCS; slot++)
            if (a->rec[slot].size && a->rec[slot].off == a->arenaOff + p * RV_PAGE) {
                owned++;
                n = a->rec[slot].size / RV_PAGE;
            }
        if (owned != 1) return 4;
        met++;
        usedPages += n;
    }
    if (met != recs) return 4;
    if (recs != a->recs) return 5;
    if (usedPages + a->freePages != a->limitPages) return 6;
    if (a->recs > a->peakRecs || a->limitPages - a->freePages > a->peakPages) return 9;
    return 0;
}

/* ---- a second display's memory (2026-12-27; rv.h RvHead) ----------------------------------------------------------- */

/* CRTC2 as its registers say it: gen CRTC2_GEN_CNTL, base CRTC2_DISPLAY_BASE_ADDR (a GPU address), off CRTC2_OFFSET
 * (from that base), pitch CRTC2_PITCH, vtd CRTC2_V_TOTAL_DISP; fbBase: VRAM's GPU address. The rows are rounded up to a
 * macro tile's 16, as ATI's driver rounds its surface up. A size the registers do not say (a pixel width no display
 * uses, no pitch, or no rows) counts as `most` */
void RvHeadOf(RvHead *h, UInt32 gen, UInt32 base, UInt32 off, UInt32 pitch, UInt32 vtd, UInt32 fbBase, UInt32 most)
{
    static const UInt8 kBits[16] = { 0, 0, 8, 16, 16, 24, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    UInt32 rows = (vtd & CRTC2_V_DISP_MASK) >> CRTC2_V_DISP_SHIFT;
    h->on = (gen & CRTC2_EN) != 0;
    h->gen = gen;
    h->at = base + (off & 0x07FFFFFFUL) - fbBase;
    h->bpp = kBits[(gen & CRTC2_PIX_WIDTH_MASK) >> CRTC2_PIX_WIDTH_SHIFT];
    h->pitch = (pitch & CRTC2_PITCH_MASK) * 8UL;
    h->rows = rows ? rows + 1UL : 0;
    if (h->bpp && h->pitch && h->rows) h->len = h->pitch * (h->bpp / 8UL) * ((h->rows + 15UL) & ~15UL);
    else h->len = most;
}

/* What the display may use: its picture, from the 64 KB step just below it, where the driver keeps the display's
 * cursor image (its start + 0x4000 or so), and `most` bytes on when the picture itself takes less. Empty when CRTC2 is
 * off */
RvSpan RvHeadBusy(const RvHead *h, UInt32 most)
{
    RvSpan b;
    UInt32 n = h->len > most ? h->len : most;
    b.lo = b.hi = 0;
    if (!h->on) return b;
    b.lo = h->at ? (h->at - 1UL) & ~(RV_HOLD_STEP - 1UL) : 0;
    b.hi = n > 0xFFFFFFFFUL - h->at ? 0xFFFFFFFFUL : h->at + n;
    return b;
}

/* The one piece of the arena [lo, hi) to hold back so that no program is given any of the n busy ranges: from the first
 * busy byte in it to the last, out to 64 KB steps, never outside the arena. Returns 0 when nothing in the arena is busy
 * (*hold empty), 1 when *hold is the piece, -1 when beside it no free piece of at least `least` bytes would be left
 * (*hold is it all the same). A range whose end is not above its start is none */
int RvHoldPlan(UInt32 lo, UInt32 hi, const RvSpan *busy, int n, UInt32 least, RvSpan *hold)
{
    UInt32 a = hi, b = lo, l, h;
    int i;
    hold->lo = hold->hi = 0;
    for (i = 0; i < n; i++) {
        l = busy[i].lo > lo ? busy[i].lo : lo;
        h = busy[i].hi < hi ? busy[i].hi : hi;
        if (l >= h) continue;
        if (l < a) a = l;
        if (h > b) b = h;
    }
    if (a >= b) return 0;
    a &= ~(RV_HOLD_STEP - 1UL);
    b = (b + RV_HOLD_STEP - 1UL) & ~(RV_HOLD_STEP - 1UL);
    hold->lo = a > lo ? a : lo;
    hold->hi = b < hi ? b : hi;
    return hold->lo - lo >= least || hi - hold->hi >= least ? 1 : -1;
}

/* ---- the screen a swap goes to (rv.h RvSurfIn) ---------------------------------------------------------------------- */

/* a surface's byte swapping (0 none, 1 in 16-bit units, 2 in 32-bit ones) for VRAM at off: aperture 0's, or from
 * CONFIG_APER_SIZE up aperture 1's */
UInt32 RvSurfSwap(UInt32 info, UInt32 off, UInt32 aper)
{
    return (info >> (aper && off >= aper ? 22 : 20)) & 3UL;
}

/* NULL when the engine can put a finished frame on this screen, else why not. The checks of QD Accel 1.0b2's
 * SurfDerive, in its order. *crtc: the CRTC that shows it: 1, or (2026-12-27) 2, for a main screen on the second
 * display: the menu bar moved there, or the one display on a card's other connector. Through the build of 2026-12-27
 * 00:20 only CRTC1's was taken, and a game there ran with nothing shown. Mirrored, both show it and CRTC1 is named */
const char *RvSurfWhy(const RvSurfIn *in, int *crtc)
{
    UInt32 tile = (in->sinfo >> 16) & 0xF, swap = RvSurfSwap(in->sinfo, in->off, in->aper), rb = in->rowBytes;
    *crtc = in->off == in->scan || in->flipped ? 1 : in->head.on && in->off == in->head.at ? 2 : 0;
    if (in->base < in->vram || in->base >= in->vram + in->vramSize) return "the screen is not in this card's VRAM";
    if (in->bpp != 16 && in->bpp != 32) return "not 16 or 32 bpp";
    if (in->off & 0x3FF) return "the screen's VRAM offset is not 1 KB aligned";
    if (*crtc == 0)
        return in->head.on ? "the screen is neither CRTC1's scanout nor CRTC2's" : "the screen is not CRTC1's scanout";
    if (in->sn < 0) return "no SURFACEn starts at the screen";
    if (tile != 0 && tile != 1) return "the surface's tile field is neither none nor colour macro";
    if ((*crtc == 2 ? in->crtc2Tile : in->crtcTile) != tile) return "the CRTC's MACRO_TILE_EN and the surface disagree";
    if ((in->sinfo & 0xFFF) * 8 != rb) return "the surface's pitch is not rowBytes";
    if (swap != (UInt32)(in->bpp == 32 ? 2 : 1)) return "the surface does not swap in pixel-sized units";
    if (rb % (tile ? 256 : 64) != 0 || rb / 64 > 255 || rb > RV_ROW_MAX) return "rowBytes is not a usable pitch";
    if (in->shi + 1 < in->slo + rb * (UInt32)in->height) return "the surface does not cover the whole screen";
    if (((in->mcfb & 0xFFFF) << 16) != in->fbBase) return "MC_FB's start is not the one the engine started with";
    return NULL;
}

/* ---- making room for a texture (rv.h RvRes) ----------------------------------------------------------------------- */

/* r into its region's list, by its VRAM offset. The search starts at the last one put in: a level's textures come one
 * after another, so it is short */
void RvResAdd(RvResList *l, RvRes *r)
{
    RvRes *p = l->near ? l->near : l->head;
    while (p && p->off > r->off) p = p->prev;       /* p: the last one below r, or none */
    if (p) {
        while (p->next && p->next->off < r->off) p = p->next;
    }
    r->prev = p;
    r->next = p ? p->next : l->head;
    if (r->next) r->next->prev = r;
    if (p) p->next = r;
    else l->head = r;
    l->near = r;
    l->n++;
}

void RvResDrop(RvResList *l, RvRes *r)
{
    if (l->near == r) l->near = r->prev ? r->prev : r->next;
    if (r->prev) r->prev->next = r->next;
    else l->head = r->next;
    if (r->next) r->next->prev = r->prev;
    r->next = r->prev = NULL;
    r->size = 0;
    l->n--;
}

/* what pushing r out costs, in 1/4096 of a KB: its size, more the sooner it is likely to be drawn again (rv.h) */
static UInt32 RoomWeight(const RvRes *r, UInt32 frame)
{
    UInt32 kb = (r->size + RV_PAGE - 1) / RV_PAGE, age = frame - r->lastUse, w;
    w = age == 0 ? RV_ROOM_UNIT : age == 1 ? RV_ROOM_LAST * RV_ROOM_UNIT : RV_ROOM_UNIT / age;
    return kb * (w ? w : 1);
}

/* The cheapest run of neighbours in the list whose going leaves `bytes` free in one piece below capPages; keep, if it
 * is resident there, never goes. frame and idle are the counts lastUse and useIdle are stamped with now. One walk
 * over the list: for each texture as the run's last, the shortest run that ends with it. Returns 0 when there is none
 * (everything else in the region is not this process's textures, or the texture is too large for it). The cost cannot
 * overflow: a run holds less than twice `bytes` and one texture more, at most 3 x 22 MB x 16,384. */
int RvRoomFind(const RvAlloc *a, const RvResList *l, UInt32 bytes, UInt32 capPages, UInt32 frame, UInt32 idle,
               const RvRes *keep, RvRoom *out)
{
    UInt32 need = (bytes + RV_PAGE - 1) / RV_PAGE, sum = 0, end = 0, c;
    RvRes *i = NULL, *j;
    int n = 0, busy = 0, kept = 0;

    out->first = NULL;
    out->n = out->busy = 0;
    out->cost = 0xFFFFFFFFUL;
    if (capPages > a->limitPages) capPages = a->limitPages;
    if (need == 0 || need > capPages) return 0;
    for (j = l->head; j; j = j->next) {
        UInt32 s = (j->off - a->arenaOff) / RV_PAGE, e = s + (j->size + RV_PAGE - 1) / RV_PAGE, q, hi;
        if (e > capPages) break;
        q = HighestUsed(a, end, s - end);           /* the gap before j: all free, or something else's from q down */
        if (q == s) {
            j->lo = end;
        } else {
            j->lo = q + 1;
            i = NULL;                               /* no run can reach across it */
        }
        if (!i) {
            i = j;
            sum = 0;
            n = busy = kept = 0;
        }
        sum += RoomWeight(j, frame);
        n++;
        busy += j->useIdle == idle;
        kept += j == keep;
        q = j->next ? (j->next->off - a->arenaOff) / RV_PAGE : capPages;
        if (q > capPages) q = capPages;
        hi = LowestUsed(a, e, q - e);               /* the free pages after j */
        while (i && hi - i->lo >= need) {
            c = sum + (busy ? RV_ROOM_WAIT * RV_ROOM_UNIT : 0);
            if (!kept && c < out->cost) {
                out->first = i;
                out->n = n;
                out->busy = busy != 0;
                out->cost = c;
            }
            sum -= RoomWeight(i, frame);            /* the same run without its first: enough still? */
            n--;
            busy -= i->useIdle == idle;
            kept -= i == keep;
            i = i == j ? NULL : i->next;
        }
        end = e;
    }
    return out->n;
}

/* ---- the extra room's pattern (rv.h RvExtra) ---------------------------------------------------------------------- */

/* the VRAM offset of the pattern's word in the room's block (256 bytes) of this number. Its place moves from block to
 * block, so no picture's columns miss it; whoever writes 512 bytes in a row or more meets at least one */
UInt32 RvExtOff(const RvExtra *x, UInt32 block)
{
    return x->a.arenaOff + block * 256UL + ((block * 7UL) & 63UL) * 4UL;
}

/* what it holds: its own offset, so no two are alike */
UInt32 RvExtWord(UInt32 off)
{
    return 0xA5000000UL ^ off;
}

/* the pattern's words in the room's page p: one in each 256 bytes; the mark, after the last page, is all pattern */
static UInt32 ExtWords(const RvExtra *x, UInt32 p)
{
    return p < x->a.pages ? RV_PAGE / 256UL : RV_EXT_MARK;
}

static UInt32 ExtOff(const RvExtra *x, UInt32 p, UInt32 k)
{
    return p < x->a.pages ? RvExtOff(x, p * (RV_PAGE / 256UL) + k) : x->a.arenaOff + p * RV_PAGE + k * 4UL;
}

/* the pattern into every free page and the mark. vram: where VRAM offset 0 is for the CPU */
void RvExtArm(RvExtra *x, volatile UInt8 *vram)
{
    UInt32 p, k, off;
    for (p = 0; p <= x->a.pages; p++) {
        if (p < x->a.pages && PageUsed(&x->a, p)) {
            x->armed[p >> 3] &= (UInt8)~(1 << (p & 7));
            continue;
        }
        for (k = 0; k < ExtWords(x, p); k++) {
            off = ExtOff(x, p, k);
            *(volatile UInt32 *)(vram + off) = RvExtWord(off);
        }
        x->armed[p >> 3] |= (UInt8)(1 << (p & 7));
    }
}

/* the pages of an allocation just made hold something else from now on, also once they are free again */
void RvExtTaken(RvExtra *x, UInt32 off, UInt32 bytes)
{
    UInt32 p = (off - x->a.arenaOff) / RV_PAGE, end = p + (bytes + RV_PAGE - 1) / RV_PAGE;
    for (; p < end; p++) x->armed[p >> 3] &= (UInt8)~(1 << (p & 7));
}

/* the pattern read back in every page that holds it */
void RvExtLook(const RvExtra *x, const volatile UInt8 *vram, RvExtSeen *o)
{
    UInt32 p, k, off, v, n = 0, hit = 0;        /* this 64 KB part's pages with pattern in them; 1: a word changed */
    o->words = o->bad = o->first = o->got = o->last = o->parts = o->badParts = o->mark = 0;
    for (p = 0; p <= x->a.pages; p++) {
        if (p % 64 == 0 || p == x->a.pages) {   /* the part before is done; (the mark is in none) */
            if (n >= 32) {
                o->parts++;
                o->badParts += hit;
            }
            n = hit = 0;
        }
        if (!((x->armed[p >> 3] >> (p & 7)) & 1)) continue;
        n++;
        for (k = 0; k < ExtWords(x, p); k++) {
            off = ExtOff(x, p, k);
            v = *(const volatile UInt32 *)(vram + off);
            o->words++;
            if (v == RvExtWord(off)) continue;
            if (p == x->a.pages) o->mark++;
            hit = 1;
            if (!o->bad++) {
                o->first = off;
                o->got = v;
            }
            o->last = off;
        }
    }
}

/* what the reading says, with the changed words found in textures. gone: the chip lost its registers since the pattern
 * was written (rv_main.c ChipLosses), so VRAM lost its contents with them, however few words changed and wherever
 * (AlBook run 56: 8 s of sleep, 17,858 of 65,532 words, none of the mark's); someone else's writing in that time too
 * would show at the next reading. Without it: the mark whole, VRAM kept its contents, so someone else wrote what
 * changed. The mark changed too, and VRAM lost its contents, in a sleep, when words changed in every 64 KB part that is
 * at least half free (or fewer than 16 parts are); a short sleep leaves many words whole, so with fewer than half of the
 * words changed four parts in five will do. A second screen leaves some parts alone and changes most words of the
 * others */
int RvExtVerdict(const RvExtSeen *o, UInt32 texBad, int gone)
{
    if (!o->bad && !texBad) return RV_EXT_SAME;
    if (gone) return RV_EXT_LOST;
    if (!o->mark) return RV_EXT_WRITER;
    if (o->parts < 16 || o->badParts == o->parts) return RV_EXT_LOST;
    return o->bad < o->words / 2 && o->badParts >= o->parts - o->parts / 5 ? RV_EXT_LOST : RV_EXT_WRITER;
}

/* ---- regions (QD Accel 1.0b2's RegionRects, after NV34's region_rects) ------------------------------------------- */

#define kMaxXs 256

static int ToggleX(short *xs, int n, short x)
{
    int i, j;
    for (i = 0; i < n && xs[i] < x; i++)
        ;
    if (i < n && xs[i] == x) {
        for (j = i; j < n - 1; j++) xs[j] = xs[j + 1];
        return n - 1;
    }
    if (n >= kMaxXs) return -1;
    for (j = n; j > i; j--) xs[j] = xs[j - 1];
    xs[i] = x;
    return n + 1;
}

/* A classic QuickDraw region (p points at rgnSize; nShorts = the handle's size / 2) as rectangles: bands top to
 * bottom, left to right within a band. Returns the count, or -1 when it does not fit or the data runs past the handle. */
int RvRegionRects(const short *p, long nShorts, RvRect *out, int max)
{
    short xs[kMaxXs], y, prevY = 0;
    int n = 0, i, count = 0;
    long k = 5;

    if (nShorts < 5) return -1;
    if (p[1] >= p[3] || p[2] >= p[4]) return 0;
    if ((unsigned short)p[0] == 10) {
        if (max < 1) return -1;
        out[0].top = p[1]; out[0].left = p[2]; out[0].bottom = p[3]; out[0].right = p[4];
        return 1;
    }
    for (;;) {
        if (k >= nShorts) return -1;
        y = p[k++];
        if (y == 0x7FFF) break;
        if (n > 0 && y > prevY) {
            for (i = 0; i + 1 < n; i += 2) {
                if (count >= max) return -1;
                out[count].top = prevY; out[count].bottom = y; out[count].left = xs[i]; out[count].right = xs[i + 1];
                count++;
            }
        }
        for (;;) {
            short x;
            if (k >= nShorts) return -1;
            x = p[k++];
            if (x == 0x7FFF) break;
            n = ToggleX(xs, n, x);
            if (n < 0) return -1;
        }
        prevY = y;
    }
    return count;
}

/* *out = a and b's intersection; returns whether it is non-empty */
int RvSect(const RvRect *a, const RvRect *b, RvRect *out)
{
    out->left = a->left > b->left ? a->left : b->left;
    out->top = a->top > b->top ? a->top : b->top;
    out->right = a->right < b->right ? a->right : b->right;
    out->bottom = a->bottom < b->bottom ? a->bottom : b->bottom;
    return out->left < out->right && out->top < out->bottom;
}

/* ==== P2d (OPENGL.md "P2d as designed", "P2d step 0's answers"): vertex buffers ==================================== */

/* a buffer format's vertex in dwords: 1 (two units) 10, 2 (one unit) 7, 3 (untextured) 5. Formats 4-6 (fog and
 * specular) are refused, as R200_3D refuses them without TCL (engine note section 1). Bit 31 is gestalt 1002 [7]'s
 * bit 2: the buffer in the Radeon's order (step 0) */
int RvVbStride(UInt32 fmt)
{
    fmt &= 0x7FFFFFFFUL;
    return fmt == 1 ? 10 : fmt == 2 ? 7 : fmt == 3 ? 5 : 0;
}

/* can layout lay draw from a buffer of key k: G (untextured) from any format, T (one unit) from 1 or 2, L (two) from 1 */
int RvVbKeyOK(int lay, int key)
{
    int f;
    if (key < 2 || key >= RV_VB_KEYS) return 0;
    f = RV_VB_FMT(key);
    return lay == RV_LAY_G || (lay == RV_LAY_T && f <= 2) || (lay == RV_LAY_L && f == 1);
}

/* the arrays layout lay fetches from a buffer of key k, in its streams' order (RvSeqVbLayout): the position at +0
 * (FLOAT_4 x, y, z, 1/w; FLOAT_3 under C2, its W 1 by the swizzle), the colour at +16 (one dword, the bytes B, G, R,
 * A), unit 0 at +12 (FLOAT_4 q0, the colour's dword, s0, t0: swizzled to (s0, t0, 0, q0)), unit 1 at +28 (FLOAT_3 s1,
 * t1, q1). An untextured draw is always C1: R200_3D's format 3 has W (and a textured buffer drawn without its texture
 * keeps the position's 1/w too) */
int RvVbArrays(int lay, int key, RvVbArr a[4])
{
    int n = 0, c2;
    UInt32 stride;
    if (!RvVbKeyOK(lay, key)) return 0;
    stride = (UInt32)RvVbStride((UInt32)RV_VB_FMT(key));
    c2 = RV_VB_C2(key) && lay != RV_LAY_G;
    a[n].off = 0; a[n].size = c2 ? 3 : 4; a[n].stride = stride; n++;
    a[n].off = 16; a[n].size = 1; a[n].stride = stride; n++;
    if (lay == RV_LAY_T || lay == RV_LAY_L) { a[n].off = 12; a[n].size = 4; a[n].stride = stride; n++; }
    if (lay == RV_LAY_L) { a[n].off = 28; a[n].size = 3; a[n].stride = stride; n++; }
    return n;
}

/* RvGlVertex's colour rule as the colour stream's swizzle draws it: colour 0 as RvPutT makes it under the op RvGlEnv
 * pairs with the rule (Color0). MOD and DECAL: the colour as written; MOD_A1: alpha 1; ONE: white, alpha 1; ONE_AF:
 * white, the vertex's alpha. ADD puts the colour in colour 1 (layout H): -1, drawn by the read-back path */
int RvVbCol(int rule)
{
    switch (rule) {
    case RV_GLC_MOD: case RV_GLC_DECAL: return RV_VBC_ASIS;
    case RV_GLC_MOD_A1: return RV_VBC_A1;
    case RV_GLC_ONE: return RV_VBC_WHITE;
    case RV_GLC_ONE_AF: return RV_VBC_WHITE_A;
    }
    return -1;
}

/* GL's mode (0-9) as the R300's primitive, as R200_3D's map at data+0x17A0 sends it (quads, quad strips and polygons
 * as the hardware's own: engine note section 2). Points and lines (0-3) are not drawn yet (P2c's): 0 */
UInt32 RvVbPrim(UInt32 glMode)
{
    switch (glMode) {
    case 4: return R3D_PRIM_TRIANGLES;
    case 5: return R3D_PRIM_TRIANGLE_STRIP;
    case 6: return R3D_PRIM_TRIANGLE_FAN;
    case 7: return R3D_PRIM_QUADS;
    case 8: return R3D_PRIM_QUAD_STRIP;
    case 9: return R3D_PRIM_POLYGON;
    }
    return 0;
}

/* the i-th index of an index list of GL type 0x1401 (bytes), 0x1403 (shorts) or 0x1405 (ints) */
UInt32 RvVbIdx(const void *idx, UInt32 type, UInt32 i)
{
    return type == 0x1405UL ? ((const UInt32 *)idx)[i] : type == 0x1403UL ? ((const UInt16 *)idx)[i] :
           ((const UInt8 *)idx)[i];
}

/* a draw longer than one packet carries (RV_VB_MAX_IDX) goes as a list of whole primitives (RvVbListAt): quads and
 * quad strips as quads, the rest as triangles */
UInt32 RvVbListPrim(UInt32 prim)
{
    return prim == R3D_PRIM_QUADS || prim == R3D_PRIM_QUAD_STRIP ? R3D_PRIM_QUADS : R3D_PRIM_TRIANGLES;
}

UInt32 RvVbListCount(UInt32 prim, UInt32 n)
{
    switch (prim) {
    case R3D_PRIM_TRIANGLES: return n / 3;
    case R3D_PRIM_QUADS: return n / 4;
    case R3D_PRIM_QUAD_STRIP: return n >= 4 ? (n - 2) / 2 : 0;
    case R3D_PRIM_TRIANGLE_STRIP: case R3D_PRIM_TRIANGLE_FAN: case R3D_PRIM_POLYGON: return n >= 3 ? n - 2 : 0;
    }
    return 0;
}

/* a draw's count cut to whole primitives, as Gallium cuts every r300 draw's (r300_render.c's u_trim_pipe_prim, whose
 * table in u_prim.h is { minimum, step }: triangles { 3, 3 }, strips and fans { 3, 1 }, quads { 4, 4 }, quad strips
 * { 4, 2 }, polygons { 3, 1 }); 0 below a primitive's minimum. GL draws only the whole primitives of a count, and what
 * the R300 does with a partial one is in no reference (the independent review of P2d, F2) */
UInt32 RvVbTrim(UInt32 prim, UInt32 n)
{
    switch (prim) {
    case R3D_PRIM_TRIANGLES: return n - n % 3;
    case R3D_PRIM_QUADS: return n - n % 4;
    case R3D_PRIM_QUAD_STRIP: return n >= 4 ? n - n % 2 : 0;
    case R3D_PRIM_TRIANGLE_STRIP: case R3D_PRIM_TRIANGLE_FAN: case R3D_PRIM_POLYGON: return n >= 3 ? n : 0;
    }
    return 0;
}

/* P2e (OPENGL.md "P2e as designed", 2): a grant's room in the ring of offsets, its vertices rounded up to 32 bytes, so
 * every grant starts a cache line, then RV_VB_SLACK bytes that Apple's dcbz ahead may zero and no other grant uses */
UInt32 RvVbSpace(UInt32 vbytes)
{
    return ((vbytes + 31UL) & ~31UL) + RV_VB_SLACK;
}

/* P2e.1 (OPENGL.md "P2e.1"): what a buffer draw copies from its grant's RAM into the VRAM region: each vertex it
 * references that no earlier draw of the grant used, and nothing else. P2e's copy ran from where the grant's copies had
 * reached to the highest vertex a draw referenced, and so took the slots of clipper vertices Apple's engine had not
 * written yet (it writes them past the lock's vertices, out of order: QEMU, 2026-12-02). Over
 * q3dm1 no vertex was written after a draw had used it, but over demo four Apple's clipper reused its
 * slots after draws had used them (OPENGL.md "P2e.1's stale vertices, traced"). So a vertex's copy, made at its first
 * use, is never written again, since a draw the GPU has not fetched yet may read it: no later draw copies it again
 * here, and a run is exactly its vertices. What a later draw references of a used vertex is P2e.2's (rv_gl.c
 * GlVbSpill), from a fresh copy.
 * The map has a bit for each 4 bytes of the region. The bit at a vertex's first word says a draw has used it; the bit at
 * its second word marks it for this draw's copy (every stride is at least 20 bytes, so that bit is the vertex's own), and
 * RvVbNextRun moves it to the first. The indices are the caller's to check: every one, less bias, inside the grant */
static int VbMapGet(const UInt8 *m, UInt32 o)
{
    return (m[o >> 5] >> ((o >> 2) & 7UL)) & 1;
}

static void VbMapSet(UInt8 *m, UInt32 o)
{
    m[o >> 5] |= (UInt8)(1U << ((o >> 2) & 7UL));
}

static void VbMapClr(UInt8 *m, UInt32 o)
{
    m[o >> 5] &= (UInt8)~(1U << ((o >> 2) & 7UL));
}

/* the draw's references: each vertex no earlier draw used, and not marked yet, marked for the copy. Returns how many,
 * *vn and *vx the lowest and the highest (*vn above *vx when none) */
UInt32 RvVbMarkNew(UInt8 *map, UInt32 at, UInt32 stride, const void *idx, UInt32 type, UInt32 bias, UInt32 cnt,
                   UInt32 *vn, UInt32 *vx)
{
    UInt32 i, n = 0, lo = 0xFFFFFFFFUL, hi = 0;
    for (i = 0; i < cnt; i++) {
        UInt32 v = RvVbIdx(idx, type, i) - bias, o = at + v * stride;
        if (VbMapGet(map, o) || VbMapGet(map, o + 4)) continue;    /* used by an earlier draw, or marked already */
        VbMapSet(map, o + 4);
        n++;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    *vn = lo;
    *vx = hi;
    return n;
}

/* from vertex *v to vx, the next run of marked vertices: each marked used instead. Returns the run's bytes, *from their
 * region offset, and moves *v past the run; 0 when no marked vertex is left. The run is its vertices and no byte more:
 * P2e.1 once widened it to 8-byte boundaries, which wrote up to 4 bytes of the vertex before it and after it, and a
 * used neighbour's RAM may have been rewritten since its copy, which an earlier draw may still read. RvCopyToVram
 * keeps its 64-bit stores by one 32-bit store first at a start 4 bytes off (the RAM and the region are aligned alike) */
UInt32 RvVbNextRun(UInt8 *map, UInt32 at, UInt32 stride, UInt32 *v, UInt32 vx, UInt32 *from)
{
    UInt32 a = *v, b;
    while (a <= vx && !VbMapGet(map, at + a * stride + 4)) a++;
    if (a > vx) {
        *v = a;
        return 0;
    }
    for (b = a; b <= vx && VbMapGet(map, at + b * stride + 4); b++) {
        VbMapClr(map, at + b * stride + 4);
        VbMapSet(map, at + b * stride);
    }
    *v = b;
    *from = at + a * stride;
    return (b - a) * stride;
}

/* list primitive k's elements (positions in the draw's own index list), in an order that keeps the primitive's facing
 * and puts GL's provoking vertex last, where PROVOKING_VERTEX_LAST takes it under flat shading, as GlDraw's triangles
 * do: a strip's odd triangles turned back to the strip's facing; a fan's from element 0; a polygon's triangles ending
 * with its first vertex (GL's provoking vertex for a polygon); a quad strip's quad k around from 2k + 2, ending with
 * 2k + 3. Returns 3 or 4 */
int RvVbListAt(UInt32 prim, UInt32 k, UInt32 e[4])
{
    switch (prim) {
    case R3D_PRIM_QUADS:
        e[0] = 4 * k; e[1] = 4 * k + 1; e[2] = 4 * k + 2; e[3] = 4 * k + 3;
        return 4;
    case R3D_PRIM_QUAD_STRIP:
        e[0] = 2 * k + 2; e[1] = 2 * k; e[2] = 2 * k + 1; e[3] = 2 * k + 3;
        return 4;
    case R3D_PRIM_TRIANGLE_STRIP:
        if (k & 1) { e[0] = k + 1; e[1] = k; } else { e[0] = k; e[1] = k + 1; }
        e[2] = k + 2;
        return 3;
    case R3D_PRIM_TRIANGLE_FAN:
        e[0] = 0; e[1] = k + 1; e[2] = k + 2;
        return 3;
    case R3D_PRIM_POLYGON:
        e[0] = k + 1; e[1] = k + 2; e[2] = 0;
        return 3;
    }
    e[0] = 3 * k; e[1] = 3 * k + 1; e[2] = 3 * k + 2;
    return 3;
}

/* tags 1056 (the front face, sent swapped for top-down y) and 1057 (the cull mode) as SU_CULL_MODE, so that the SU
 * culls what RvGlCull would: with 0x901 (GL_CCW) a triangle is front-facing when RvGlCull's area is positive, read as
 * the SU's counter-clockwise (FACE_NEG clear); flip (the self-test's finding: RvShared.vbFaceFlip) reads it the other
 * way round. A cull mode RvGlCull does not know culls nothing */
UInt32 RvVbCullMode(unsigned long front, unsigned long cull, int flip)
{
    UInt32 v = ((front == 0x901UL) ^ (flip != 0)) ? 0 : R3D_FACE_NEG;
    if (cull == 0x404UL) v |= R3D_CULL_FRONT;
    else if (cull == 0x405UL) v |= R3D_CULL_BACK;
    else if (cull == 0x408UL) v |= R3D_CULL_FRONT | R3D_CULL_BACK;
    return v;
}

/* R200_3D's OpenGL dithering (func_42A60, code+0x457CC..0x45860): with GL_DITHER on (the state block's +0x70), no
 * kQAContext_NoDither and a colour format other than ARGB8888, DITHER_ENABLE and SCALE_DITHER_ENABLE. Here DITHER_MODE
 * LUT, the alpha truncated as before (a 16-bit buffer's one alpha bit is never shown); otherwise 0, the 3D init's.
 * off: RV_F_NODITHER */
UInt32 RvGlDitherCtl(int glDither, int noDither, int bpp, int off)
{
    return glDither && !noDither && bpp == 16 && !off ? R3D_DITHER_MODE_LUT : 0;
}

/* ==== TCL's T2 (TCL.md sections 3, 6 and 12): TCL on =============================================================== */

/* a TCL buffer format's vertex in dwords. With the renderer's TCL bit set, Apple's engine writes XYZ as three floats, a
 * 4-byte packed colour, then (s, t) for each unit, all little-endian (TCL.md section 10 item 6, capture B: 48 of 48
 * grants): 1 (two units) 32 bytes, 2 (one unit) 24, 3 (untextured) 16. Codes 4-6 (projective) were never asked for
 * and are refused. Bit 31 is gestalt 1002 [7]'s bit 2, as RvVbStride's */
int RvTclStride(UInt32 fmt)
{
    fmt &= 0x7FFFFFFFUL;
    return fmt == 1 ? 8 : fmt == 2 ? 6 : fmt == 3 ? 4 : 0;
}

/* can layout lay draw key k: lay G, T or L, or its fog form exactly when the key computes fog; from the immediate
 * source with colour rule 0 (the CPU packs that colour by its rule) under any of the three; from a buffer as P2d draws
 * one (RvVbKeyOK): G from any format, T from 1 or 2, L from 1. H has no TCL form (TCL refuses GL_ADD: rv_tcl.c) */
int RvTclKeyOK(int lay, int key)
{
    int base = RvLayBase(lay), src;
    if (key < RV_TCL_KEY0 || key >= RV_TCL_KEYS) return 0;
    if (base != RV_LAY_G && base != RV_LAY_T && base != RV_LAY_L) return 0;
    if ((RV_TCL_FOGM(key) != RV_TCL_FOG_NONE) != (base != lay)) return 0;
    src = RV_TCL_SRC(key);
    if (src == 0) return RV_TCL_COL(key) == 0;
    return base == RV_LAY_G || (base == RV_LAY_T && src <= 2) || (base == RV_LAY_L && src == 1);
}

/* the arrays a TCL layout fetches from a buffer of key k, in its streams' order (RvSeqTclLayout): the position at +0
 * (three floats, w = 1 by the stream swizzle), the colour at +12 (one dword, the bytes B, G, R, A), unit 0's (s, t) at
 * +16 and unit 1's at +24 (two floats each, (s, t, 0, 1) by the swizzle), each with the format's stride. 0 for the
 * immediate source or a pair the layout cannot draw */
int RvTclArrays(int lay, int key, RvVbArr a[4])
{
    int n = 0, base = RvLayBase(lay);
    UInt32 stride;
    if (!RvTclKeyOK(lay, key) || RV_TCL_SRC(key) == 0) return 0;
    stride = (UInt32)RvTclStride((UInt32)RV_TCL_SRC(key));
    a[n].off = 0; a[n].size = 3; a[n].stride = stride; n++;
    a[n].off = 12; a[n].size = 1; a[n].stride = stride; n++;
    if (base == RV_LAY_T || base == RV_LAY_L) { a[n].off = 16; a[n].size = 2; a[n].stride = stride; n++; }
    if (base == RV_LAY_L) { a[n].off = 24; a[n].size = 2; a[n].stride = stride; n++; }
    return n;
}

/* the constants of a TCL program (rv_seq.c TclProg), from GL's matrices in GL's column order (m[4c + r] is row r of
 * column c) and fog's values:
 *   c0-c3: the composite's rows (row r: m[r], m[4 + r], m[8 + r], m[12 + r]), so out0 = the clip position in four DP4s;
 *   c4:    fog's exponent or factor as one DP4 of the object position: the modelview's row 2 (eye z) times k. Fog's
 *          distance is d = -eye z, the planar distance Apple's CPU fog uses (TCL.md section 10 item 6, the card too):
 *            LINEAR f = (end - d) / (end - start) = eye z x A + B, with A = 1 / (end - start), B = end / (end - start)
 *            EXP    f = e^(-density x d) = 2^(eye z x density x log2 e)
 *            EXP2   f = e^(-(density x d)^2) = 2^(-(eye z x density x sqrt(log2 e))^2)
 *          so k = A, density x log2 e, or density x sqrt(log2 e);
 *   c5:    (B, 0, 0, 0) under LINEAR, 0 otherwise.
 * Without fog c4 and c5 are 0. Returns 0, and nothing may be drawn with them, when a value is not a finite float: a
 * matrix's, or fog's under LINEAR with end = start (GL's formula divides by zero there: rv_tcl.c refuses TCL for it) */
int RvTclConsts(const float comp[16], const float mv[16], int fm, float density, float start, float end,
                UInt32 w[RV_TCL_CONST_WORDS])
{
    float k, b = 0.0f;
    int r, c;
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++) {
            if (!Finite(comp[4 * c + r])) return 0;
            w[4 * r + c] = FBits(comp[4 * c + r]);
        }
    for (c = 16; c < RV_TCL_CONST_WORDS; c++) w[c] = 0;
    if (fm == RV_TCL_FOG_NONE) return 1;
    if (fm == RV_TCL_FOG_LINEAR) {
        float range = end - start;
        if (!(range != 0.0f) || !Finite(range)) return 0;
        k = 1.0f / range;
        b = end / range;
    } else if (fm == RV_TCL_FOG_EXP) {
        k = density * 1.4426950408889634f;
    } else if (fm == RV_TCL_FOG_EXP2) {
        k = density * 1.2011224087864498f;
    } else {
        return 0;
    }
    if (!Finite(k) || !Finite(b)) return 0;
    for (c = 0; c < 4; c++) {
        float v = mv[4 * c + 2] * k;
        if (!Finite(mv[4 * c + 2]) || !Finite(v)) return 0;
        w[16 + c] = FBits(v);
    }
    w[20] = FBits(b);
    return 1;
}

/* one immediate vertex for a TCL layout (RvSeqTclLayout, source 0), from Apple's 128-byte vertex as its engine fills it
 * with the renderer's TCL bit set (TCL.md section 10 item 6): the object position (x, y, z, w) from +0x00, as it is;
 * colour 0 packed as the lean layouts pack it (G: the vertex's colour; T and L: Color0 under op, t holding the colour
 * fields by the environment's rule, RvGlVertex); unit 0's (s, t, q) from +0x40, +0x44, +0x4C and in L unit 1's from
 * +0x50, +0x54, +0x5C, which the stream swizzle widens to (s, t, 0, q) for TXP. No fog dword: the program computes
 * the factor. G 5 dwords, T 8, L 11 (RvLayDwords). Returns the dword after the vertex */
UInt32 *RvTclPut(UInt32 *q, int lay, unsigned long op, const UInt8 *glv, const RvVT *t)
{
    int base = RvLayBase(lay);
    float c[4];
    q[0] = *(const UInt32 *)(glv + RV_GLV_OBJ);
    q[1] = *(const UInt32 *)(glv + RV_GLV_OBJ + 4);
    q[2] = *(const UInt32 *)(glv + RV_GLV_OBJ + 8);
    q[3] = *(const UInt32 *)(glv + RV_GLV_OBJ + 12);
    if (base == RV_LAY_G) {
        q[4] = RvPackColor(t->r, t->g, t->b, t->a);
        return q + 5;
    }
    Color0(t, op, c);
    q[4] = RvPackColor(c[0], c[1], c[2], c[3]);
    q[5] = *(const UInt32 *)(glv + RV_GLV_S0);
    q[6] = *(const UInt32 *)(glv + RV_GLV_S0 + 4);
    q[7] = *(const UInt32 *)(glv + RV_GLV_S0 + 12);
    if (base != RV_LAY_L) return q + 8;
    q[8] = *(const UInt32 *)(glv + RV_GLV_S1);
    q[9] = *(const UInt32 *)(glv + RV_GLV_S1 + 4);
    q[10] = *(const UInt32 *)(glv + RV_GLV_S1 + 12);
    return q + 11;
}

/* ==== P2d addition (OPENGL.md "P2d addition: the renderer's name"): GL_RENDERER for the card in the machine ======== */

/* ATI's OpenGLRendererATI 1.3.5 names an engine by its class (gldGetString, code+0x5ED60) from these nine strings in its
 * data, data+0x478..+0x564 [source-verified dump]; class 7 (EngineID 8, this engine's answer) is "ATI Radeon 9000
 * OpenGL Engine" at +0x97, class 8's after it at +0xB5. One array, so the block is one span of this engine's memory
 * too: the scan for the renderer's copy passes over it */
const char kRvGlNameBlock[RV_GLNAME_BLOCK] =
    "Rage II OpenGL Engine\0Rage Pro OpenGL Engine\0Rage Mobility OpenGL Engine\0Rage 128 OpenGL Engine\0"
    "ATI Radeon OpenGL Engine\0ATI Radeon 8500 OpenGL Engine\0ATI Radeon 9000 OpenGL Engine\0"
    "ATI Radeon 9200 OpenGL Engine\0ATI 3DRage OpenGL Engine";

/* the card's name by its PCI device ID, the R300 family's as the PCI ID database names them (pci.ids, version
 * 2026.12.02: 4144-4157, 4E44-4E56), in ATI's form "<name> OpenGL Engine" wherever that fits RV_GLNAME_MAX (29
 * characters), the name alone where it does not (the Mobility parts, the Pro, TX and XT; 2026-12-09, after AlBook 3D
 * run 1); where one ID is several cards, the first the database names, and 4E50 (the PowerBooks' M10 and M11 alike)
 * the Mobility 9700, which the AlBook has (2026-12-09). NULL: an ID not listed, ATI's name left */
const char *RvGlRendererName(UInt32 device)
{
    switch (device) {
    case 0x4144: return "ATI Radeon 9500 OpenGL Engine";
    case 0x4146: return "ATI Radeon 9700 Pro";
    case 0x4147: return "ATI FireGL Z1 OpenGL Engine";
    case 0x4148: return "ATI Radeon 9800 OpenGL Engine";
    case 0x4150: case 0x4151: case 0x4152: case 0x4155: case 0x4E51: return "ATI Radeon 9600 OpenGL Engine";
    case 0x4153: return "ATI Radeon 9550 OpenGL Engine";
    case 0x4154: case 0x4157: return "ATI FireGL T2 OpenGL Engine";
    case 0x4E44: return "ATI Radeon 9700 OpenGL Engine";
    case 0x4E45: return "ATI Radeon 9500 Pro";
    case 0x4E46: return "ATI Radeon 9600 TX";
    case 0x4E47: return "ATI FireGL X1 OpenGL Engine";
    case 0x4E48: case 0x4E49: return "ATI Radeon 9800 OpenGL Engine";
    case 0x4E4A: return "ATI Radeon 9800 XT";
    case 0x4E4B: return "ATI FireGL X2 OpenGL Engine";
    case 0x4E50: return "ATI Mobility Radeon 9700";
    case 0x4E52: return "ATI Mobility Radeon 9500";
    case 0x4E54: return "ATI Mobility FireGL T2";
    case 0x4E56: return "ATI Mobility Radeon 9550";
    }
    return NULL;
}

/* name over class 7's string in the renderer's block at p, only where p holds 1.3.5's block byte for byte (else 0,
 * nothing written). The renderer sprintf's the class's string into its GL_RENDERER buffer, 32 bytes at data+0xE10
 * (gldGetString's addi r31,r2,0xE10; class 7's case passes the string as the format). The word after the buffer,
 * data+0xE30, is MSL's __global_destructor_chain, walked by __destroy_global_chain when the renderer unloads. So a
 * name of at most RV_GLNAME_MAX (29) characters with no '%', which also keeps it inside class 7's slot, class 8's
 * name ("ATI Radeon 9200 OpenGL Engine", at +0xB5) whole. Until 2026-12-09 this allowed 39 ("a 40-byte buffer"): the
 * AlBook's 38-character name put "Engi" on the chain's head and crashed every OpenGL program at its end (AlBook 3D
 * run 1; QEMU had shown it) */
int RvGlNamePatch(UInt8 *p, const char *name)
{
    int i, n;
    for (n = 0; name[n]; n++)
        if (name[n] == '%' || n >= RV_GLNAME_MAX) return 0;
    for (i = 0; i < RV_GLNAME_BLOCK; i++)
        if (p[i] != (UInt8)kRvGlNameBlock[i]) return 0;
    for (i = 0; i <= n; i++) p[RV_GLNAME_CLASS7 + i] = (UInt8)name[i];
    return 1;
}

/* ---- P2g: the GL call stub and its trampoline (OPENGL.md "P2g as designed") -------------------------------------- */

/* PowerPC instructions, as the 32-bit Book I encodes them */
#define kPpcD(op, rt, ra, d) (((UInt32)(op) << 26) | ((UInt32)(rt) << 21) | ((UInt32)(ra) << 16) | ((UInt32)(d) & 0xFFFFUL))
#define kPpcLwz(rt, d, ra)   kPpcD(32, rt, ra, d)
#define kPpcStw(rs, d, ra)   kPpcD(36, rs, ra, d)
#define kPpcStwu(rs, d, ra)  kPpcD(37, rs, ra, d)
#define kPpcLfd(ft, d, ra)   kPpcD(50, ft, ra, d)
#define kPpcStfd(fs, d, ra)  kPpcD(54, fs, ra, d)
#define kPpcAddi(rt, ra, si) kPpcD(14, rt, ra, si)          /* ra is never 0 here (0 would read as the literal 0) */
#define kPpcLis(rt, si)      kPpcD(15, rt, 0, si)
#define kPpcOri(ra, rs, ui)  kPpcD(24, rs, ra, ui)
#define kPpcMflr(rt)         (0x7C0802A6UL | ((UInt32)(rt) << 21))     /* mfspr rt, 8 */
#define kPpcMtlr(rs)         (0x7C0803A6UL | ((UInt32)(rs) << 21))     /* mtspr 8, rs */
#define kPpcMtctr(rs)        (0x7C0903A6UL | ((UInt32)(rs) << 21))     /* mtspr 9, rs */
#define kPpcMftb(rt)         (0x7C0C42E6UL | ((UInt32)(rt) << 21))     /* mftb rt, 268 (the time base's low word) */
#define kPpcCmplw(ra, rb)    (0x7C000040UL | ((UInt32)(ra) << 16) | ((UInt32)(rb) << 11))     /* cr0 */
#define kPpcBge(disp)        (0x40800000UL | ((UInt32)(disp) & 0xFFFCUL))   /* bc 4, cr0.lt: taken when not less */
#define kPpcBctr             0x4E800420UL
#define kPpcBctrl            0x4E800421UL
#define kPpcBlr              0x4E800020UL

/* The stub (words 0-27) is entered from the caller's call through the TVector, with r2 the function's record and the
 * arguments in r3-r10, f1-f13 and the caller's parameter area as the caller left them. It pushes a frame on the shadow
 * stack, sets the return address to the trampoline, reads the time base last and jumps to the original with its own
 * TOC; it touches only r0, r11, r12, CTR, cr0 and LR, which the calling convention leaves to a callee, and no stack
 * frame is made, so the original finds every argument where the caller put it. A full stack (or a limit of 0) sends
 * the call to the original untimed, the return address as it was (words 24-27). The trampoline (words 28-48) is
 * entered by the original's return, its results in r3, r4 and f1: it reads the time base into the frame, pushes a
 * frame on the caller's stack, saves the results there and calls the accounting through its TVector with the shadow
 * frame (r3); the accounting pops the shadow stack and returns the caller's return address, which the trampoline
 * returns to with the results put back */
UInt32 RvHkCode(UInt32 *w, UInt32 g)
{
    w[0]  = kPpcLwz(11, RV_HK_REC_G, 2);            /* r11 = the RvHkG */
    w[1]  = kPpcLwz(12, RV_HK_SP, 11);              /* r12 = the shadow stack's top */
    w[2]  = kPpcLwz(0, RV_HK_LIM, 11);
    w[3]  = kPpcCmplw(12, 0);
    w[4]  = kPpcBge((24 - 4) * 4);                  /* full, or the instrument going: untimed (word 24) */
    w[5]  = kPpcMflr(0);
    w[6]  = kPpcStw(0, 0, 12);                      /* the frame: the caller's return address */
    w[7]  = kPpcStw(2, 4, 12);                      /* the record */
    w[8]  = kPpcStw(4, 12, 12);                     /* the second and third arguments (a lock's or a draw's count) */
    w[9]  = kPpcStw(5, 16, 12);
    w[10] = kPpcLwz(0, RV_HK_SEQ, 11);
    w[11] = kPpcStw(0, 20, 12);                     /* the frame edges at the call */
    w[12] = kPpcLwz(0, RV_HK_OURS, 11);
    w[13] = kPpcStw(0, 24, 12);                     /* the engine's time at the call */
    w[14] = kPpcAddi(0, 12, RV_HK_FRAME);
    w[15] = kPpcStw(0, RV_HK_SP, 11);               /* pushed */
    w[16] = kPpcLwz(0, RV_HK_TRAMP, 11);
    w[17] = kPpcMtlr(0);                            /* the original returns to the trampoline */
    w[18] = kPpcLwz(0, RV_HK_REC_CODE, 2);
    w[19] = kPpcMtctr(0);
    w[20] = kPpcLwz(2, RV_HK_REC_TOC, 2);           /* the original's own TOC */
    w[21] = kPpcMftb(0);
    w[22] = kPpcStw(0, 8, 12);                      /* t0, the last thing before the original */
    w[23] = kPpcBctr;
    w[24] = kPpcLwz(0, RV_HK_REC_CODE, 2);          /* untimed: straight to the original */
    w[25] = kPpcMtctr(0);
    w[26] = kPpcLwz(2, RV_HK_REC_TOC, 2);
    w[27] = kPpcBctr;
    w[28] = kPpcLis(11, g >> 16);                   /* the trampoline: r11 = the RvHkG */
    w[29] = kPpcOri(11, 11, g & 0xFFFFUL);
    w[30] = kPpcMftb(0);
    w[31] = kPpcLwz(12, RV_HK_SP, 11);
    w[32] = kPpcStw(0, -4, 12);                     /* t1, the frame's last word */
    w[33] = kPpcStwu(1, -RV_HK_SAVE, 1);            /* a frame on the caller's stack, its back chain the caller's */
    w[34] = kPpcStw(3, 56, 1);                      /* the original's results */
    w[35] = kPpcStw(4, 60, 1);
    w[36] = kPpcStfd(1, 64, 1);
    w[37] = kPpcAddi(3, 12, -RV_HK_FRAME);          /* the accounting's argument: the shadow frame */
    w[38] = kPpcLwz(12, RV_HK_ACCT, 11);            /* the accounting's TVector: its code and the engine's TOC */
    w[39] = kPpcLwz(0, 0, 12);
    w[40] = kPpcLwz(2, 4, 12);
    w[41] = kPpcMtctr(0);
    w[42] = kPpcBctrl;
    w[43] = kPpcMtlr(3);                            /* it returned the caller's return address */
    w[44] = kPpcLwz(3, 56, 1);
    w[45] = kPpcLwz(4, 60, 1);
    w[46] = kPpcLfd(1, 64, 1);
    w[47] = kPpcAddi(1, 1, RV_HK_SAVE);
    w[48] = kPpcBlr;
    return RV_HK_WORDS;
}

/* A GL function's kind, by its name, the first match in this order winning: the exact names and the narrower
 * prefixes before the prefixes that would take them (glTexCoord before glTex, glColorMask before glColor, glPixelStore
 * before glPixel, every *Pointer before its family, the queries before *Pointer for glGetPointerv). how: 0 the whole
 * name, 1 its start, 2 anywhere in it. cat: what its bins count (RV_HK_CAT_*), for glLockArraysEXT (first, count),
 * glUnlockArraysEXT (its lock's count), glDrawElements (mode, count, ...) and glDrawArrays (mode, first, count) */
typedef struct { const char *s; UInt8 how, kind, cat; } RvHkMatch;
static const RvHkMatch kHkMatch[] = {
    { "glDrawElements", 0, RV_HK_K_DRAW, RV_HK_CAT_ELEMENTS }, { "glDrawArrays", 0, RV_HK_K_DRAW, RV_HK_CAT_ARRAYS },
    { "glDrawRangeElements", 1, RV_HK_K_DRAW, RV_HK_CAT_NONE },
    { "glLockArrays", 1, RV_HK_K_LOCK, RV_HK_CAT_LOCK }, { "glUnlockArrays", 1, RV_HK_K_UNLOCK, RV_HK_CAT_UNLOCK },
    { "glClear", 0, RV_HK_K_CLEAR, RV_HK_CAT_NONE }, { "aglSwapBuffers", 0, RV_HK_K_SWAP, RV_HK_CAT_NONE },
    { "glFinish", 0, RV_HK_K_FINISH, RV_HK_CAT_NONE }, { "glFlush", 0, RV_HK_K_FINISH, RV_HK_CAT_NONE },
    { "glGet", 1, RV_HK_K_QUERY, RV_HK_CAT_NONE }, { "glIs", 1, RV_HK_K_QUERY, RV_HK_CAT_NONE },
    { "glAreTexturesResident", 1, RV_HK_K_QUERY, RV_HK_CAT_NONE },
    { "Pointer", 2, RV_HK_K_ARRAYS, RV_HK_CAT_NONE }, { "glInterleavedArrays", 0, RV_HK_K_ARRAYS, RV_HK_CAT_NONE },
    { "glEnableClientState", 0, RV_HK_K_ARRAYS, RV_HK_CAT_NONE },
    { "glDisableClientState", 0, RV_HK_K_ARRAYS, RV_HK_CAT_NONE },
    { "glClientActiveTexture", 1, RV_HK_K_ARRAYS, RV_HK_CAT_NONE },
    { "glColorMask", 0, RV_HK_K_STATE, RV_HK_CAT_NONE }, { "glColorMaterial", 0, RV_HK_K_STATE, RV_HK_CAT_NONE },
    { "glIndexMask", 0, RV_HK_K_STATE, RV_HK_CAT_NONE }, { "glEndList", 0, RV_HK_K_STATE, RV_HK_CAT_NONE },
    { "glColorTable", 1, RV_HK_K_TEX, RV_HK_CAT_NONE }, { "glColorSubTable", 1, RV_HK_K_TEX, RV_HK_CAT_NONE },
    { "glPixelStore", 1, RV_HK_K_TEX, RV_HK_CAT_NONE },
    { "glTexCoord", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glBegin", 0, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glEnd", 0, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glVertex", 1, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glColor", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glMultiTexCoord", 1, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glNormal", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glArrayElement", 1, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glRect", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glCallList", 1, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glEdgeFlag", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glIndex", 1, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glEvalCoord", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glEvalPoint", 1, RV_HK_K_IMM, RV_HK_CAT_NONE }, { "glFogCoord", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glSecondaryColor", 1, RV_HK_K_IMM, RV_HK_CAT_NONE },
    { "glTex", 1, RV_HK_K_TEX, RV_HK_CAT_NONE }, { "glBindTexture", 1, RV_HK_K_TEX, RV_HK_CAT_NONE },
    { "glDeleteTextures", 1, RV_HK_K_TEX, RV_HK_CAT_NONE }, { "glGenTextures", 1, RV_HK_K_TEX, RV_HK_CAT_NONE },
    { "glCopyTex", 1, RV_HK_K_TEX, RV_HK_CAT_NONE }, { "glPrioritizeTextures", 1, RV_HK_K_TEX, RV_HK_CAT_NONE },
    { "glCompressedTex", 1, RV_HK_K_TEX, RV_HK_CAT_NONE }, { "glActiveTexture", 1, RV_HK_K_TEX, RV_HK_CAT_NONE },
    { "glDrawPixels", 0, RV_HK_K_PIXELS, RV_HK_CAT_NONE }, { "glReadPixels", 0, RV_HK_K_PIXELS, RV_HK_CAT_NONE },
    { "glCopyPixels", 0, RV_HK_K_PIXELS, RV_HK_CAT_NONE }, { "glBitmap", 0, RV_HK_K_PIXELS, RV_HK_CAT_NONE },
    { "glRasterPos", 1, RV_HK_K_PIXELS, RV_HK_CAT_NONE }, { "glPixel", 1, RV_HK_K_PIXELS, RV_HK_CAT_NONE },
    { "agl", 1, RV_HK_K_AGL, RV_HK_CAT_NONE }, { "gl", 1, RV_HK_K_STATE, RV_HK_CAT_NONE }
};

static int HkMatches(const char *name, const RvHkMatch *m)
{
    int i, k;
    if (m->how == 2) {
        for (i = 0; name[i]; i++) {
            for (k = 0; m->s[k] && name[i + k] == m->s[k]; k++) {}
            if (!m->s[k]) return 1;
        }
        return 0;
    }
    for (k = 0; m->s[k] && name[k] == m->s[k]; k++) {}
    return !m->s[k] && (m->how == 1 || !name[k]);
}

int RvHkKind(const char *name, int *cat)
{
    UInt32 i;
    *cat = RV_HK_CAT_NONE;
    for (i = 0; i < sizeof(kHkMatch) / sizeof(kHkMatch[0]); i++)
        if (HkMatches(name, &kHkMatch[i])) {
            *cat = kHkMatch[i].cat;
            return kHkMatch[i].kind;
        }
    return -1;
}

const char *RvHkKindName(int k)
{
    static const char *const kName[RV_HK_KINDS + 1] = { "draws", "locks", "unlocks", "immediate", "clears", "swap",
        "finish/flush", "textures", "arrays", "pixels", "queries", "state", "agl", "none" };
    return k >= 0 && k <= RV_HK_KINDS ? kName[k] : "?";
}
