/* rv_tclapply.c -- TCL's phase T1 (TCL.md sections 4, 6 and 11): glrVendorUpdateHardwareState's groups (ATI's
 * OpenGLRendererATI 1.3.5, code+0x8CD0..0x9D74) from Apple's GL state block, as a template two builds compile:
 * - rv_tcl.c includes it in the engine, where the reads are loads and the tags go to the engine's handlers;
 * - hosttest/tl_diff.c includes it on this Mac, where the reads come from a model of Apple's memory and the tags are
 *   recorded, to be compared with the renderer's own code run on a model of the PowerPC (hosttest/tl_diff.py).
 * The includer defines, before including it:
 *   TL_RD8(a), TL_RD16(a), TL_RD32(a)  a byte, halfword or word of Apple's memory at the 32-bit address a (UInt32)
 *   TL_PTROK(a)                        the address may be read (rv_gl.c GlPtrOK's rule)
 *   TL_I(t, v), TL_F(t, b), TL_P(t, a) setInt t = v; setFloat t = the float whose bits are b; setPtr t = the address a
 *   TL_WIDE(rctx)                      rctx+0x17C = -1, the one store into Apple's memory
 * with the types UInt8, UInt16, UInt32 and SInt32, and the name d for TlApply's first argument (the tags' context).
 * Floats travel as their bits. The two conversions done here (the clear depth's double to a float; the scissor's
 * single-precision sums and truncations) give the PowerPC's results on either machine: the integer arithmetic wraps at
 * 32 bits as the PowerPC's add does, and TlFctiwz is fctiwz, saturation and NaN included */

/* the groups of code+0x8CD0, in its order, by their dirty bits */
enum { TL_G_CLEAR, TL_G_TEX, TL_G_ALPHA, TL_G_BLEND, TL_G_FOG, TL_G_DEPTH, TL_G_LOGIC, TL_G_MASK, TL_G_DITHER, TL_G_SHADE,
       TL_G_STIPPLE, TL_G_POLY, TL_G_SCISSOR, TL_G_BUFFERS, TL_G_WIDTH, TL_G_N };
static const UInt32 kTlGroupBit[TL_G_N] = { 0x4UL, 0x20000UL, 0x1UL, 0x2UL, 0x40UL, 0x10UL, 0x200UL, 0x400UL, 0x20UL,
                                            0x8000UL, 0x100UL, 0x2000UL, 0x4000UL, 0x8UL, 0x1100UL };
/* the branches the groups took: which conversions a run exercised (a comparison proves only those) */
enum { TL_B_NOTEX0, TL_B_UNIT1, TL_B_NOUNIT1, TL_B_MOD, TL_B_DECAL, TL_B_BLENDENV, TL_B_ADD, TL_B_COMBINE, TL_B_OTHERENV,
       TL_B_BLENDON, TL_B_FOGOFF, TL_B_EXP, TL_B_EXP2, TL_B_LINEAR, TL_B_FOGOTHER, TL_B_DEPTHOFF, TL_B_DEPTHBAD,
       TL_B_LOGICON, TL_B_DITHEROFF, TL_B_DITHERBLEND, TL_B_FLAT, TL_B_STIPPLEON, TL_B_PSTIPPLEON, TL_B_CULLON,
       TL_B_SCISSORON, TL_B_SCISSORCLAMP, TL_B_BACK, TL_B_N };
static const char *const kTlBranch[TL_B_N] = { "no unit 0 texture", "unit 1 textured", "unit 1 not", "MODULATE", "DECAL",
    "BLEND", "ADD", "COMBINE", "another env (REPLACE)", "blending on", "fog off", "EXP", "EXP2", "LINEAR",
    "another fog mode", "depth test off", "a depth func out of range", "logic op on", "dither off",
    "dither with blending", "flat shading", "line stipple on", "polygon stipple on", "culling on", "scissor on",
    "scissor clamped", "a back draw buffer" };

typedef struct {
    UInt32 ran[TL_G_N], br[TL_B_N];
    UInt32 skipped;                         /* groups (or a unit) left out for a check that failed */
    UInt32 depthFns;                        /* bit f: GL's depth func 0x200 + f seen */
} RvTlCount;

/* the renderer's context and texture objects, as code+0x3E20 and code+0x8CD0 read them */
#define TL_RCTX_W       0x140UL     /* the drawable's width and height: the scissor's clamp (ints) */
#define TL_RCTX_H       0x144UL
#define TL_RCTX_X       0x150UL     /* floats: added to the scissor box's x; its y is subtracted from the second */
#define TL_RCTX_Y       0x154UL
#define TL_RCTX_TEX     0x19A0UL    /* units 0 and 1's texture objects, as code+0x53B0 validated them */
#define TL_TEX_BASE     0x028UL     /* a texture object's base format: tag 1099 */
#define TL_TEX_PARAMS   0x034UL     /* its parameter block: wrap S and T, mag and min filters, the border colour */
#define TL_TEX_ENGINE   0x250UL     /* the engine's texture: setPtr 26 */
#define TL_ENV          0x268UL     /* the state block's texture environments, 0x18 a unit (rv.h RV_GLS_ENV) */
#define TL_ENV_STEP     0x18UL
#define TL_CB           0x298UL     /* its combine blocks, 0x44 a unit: 14 words, the two scales, the LOD bias */
#define TL_CB_STEP      0x44UL

#define TL_S8(o)        ((UInt32)TL_RD8(s + (UInt32)(o)))
#define TL_S32(o)       ((UInt32)TL_RD32(s + (UInt32)(o)))

static SInt32 TlFctiwz(float f)                 /* fctiwz: toward zero; NaN and below -2^31: 0x80000000; 2^31 up: 0x7FFFFFFF */
{
    if (f != f || f <= -2147483648.0f) return (SInt32)0x80000000UL;
    if (f >= 2147483648.0f) return (SInt32)0x7FFFFFFFUL;
    return (SInt32)f;
}

static float TlBitsF(UInt32 b)
{
    union { UInt32 u; float f; } x;
    x.u = b;
    return x.f;
}

static UInt32 TlFBitsOf(float f)
{
    union { UInt32 u; float f; } x;
    x.f = f;
    return x.u;
}

static UInt32 TlDoubleToFloatBits(UInt32 hi, UInt32 lo)    /* frsp of the double whose words are hi, lo */
{
    union { unsigned long long u; double v; } x;
    x.u = ((unsigned long long)hi << 32) | lo;
    return TlFBitsOf((float)x.v);
}

static UInt32 TlBuffer(UInt32 b)                /* GL_BACK_LEFT, _RIGHT, GL_BACK, GL_FRONT_AND_BACK: 0xC; else 3 */
{
    return b == 0x402UL || b == 0x403UL || b == 0x405UL || b == 0x408UL ? 0xCUL : 3UL;
}

/* code+0x8CD0's groups from the state block at s, under dirty, as the includer's tags. rctx: the renderer's context,
 * checked by the caller, or 0 when a check failed: the groups that need it (the textures, the scissor and the fallback's
 * reset) are then left out, and counted. Returns the dirty bits as the last group saw them (with the two ORs) */
static UInt32 TlApply(void *d, UInt32 dirty, UInt32 s, UInt32 rctx, RvTlCount *k)
{
    UInt32 u, i;
    if (dirty & 0x4UL) {                        /* the clear values: colour a, r, g, b; depth, a double (code+0x8D80) */
        k->ran[TL_G_CLEAR]++;
        TL_F(1, TL_S32(0x54));
        TL_F(2, TL_S32(0x48));
        TL_F(3, TL_S32(0x4C));
        TL_F(4, TL_S32(0x50));
        TL_F(112, TlDoubleToFloatBits(TL_S32(0x30), TL_S32(0x34)));
    }
    if (dirty & 0x20000UL) {                    /* the textures (code+0x8E20) */
        k->ran[TL_G_TEX]++;
        if (!rctx) k->skipped++;
        else if (!TL_RD32(rctx + TL_RCTX_TEX)) {   /* code+0x53B0 answered 0: unit 0 alone, off */
            k->br[TL_B_NOTEX0]++;
            TL_I(34, 0xFFFFFFFFUL);
            TL_I(33, 0);
        } else
            for (u = 0; u < 2; u++) {           /* code+0x8E84..0x934C */
                UInt32 t = TL_RD32(rctx + TL_RCTX_TEX + 4 * u), p = 0, cb = s + TL_CB + TL_CB_STEP * u;
                UInt32 env = TL_S32(TL_ENV + TL_ENV_STEP * u);
                if (t && TL_PTROK(t)) p = TL_RD32(t + TL_TEX_PARAMS);
                if (!t || !TL_PTROK(t) || !TL_PTROK(p)) {
                    if (u) k->br[TL_B_NOUNIT1]++;
                    if (t) k->skipped++;        /* (a texture object code+0x53B0 kept is always readable) */
                    TL_I(34, 0xFFFFFFFFUL);
                    TL_I(33, 0);
                    continue;
                }
                if (u) k->br[TL_B_UNIT1]++;
                TL_I(34, u - 1);
                TL_I(33, u);
                TL_I(36, 0);
                TL_I(40, TL_RD32(p + 0x8));     /* min filter */
                TL_I(39, TL_RD32(p + 0xC));     /* mag filter */
                TL_I(37, TL_RD32(p + 0x0) == 0x2901UL ? 0 : 1);  /* wrap S and T: GL_REPEAT 0, any other 1 */
                TL_I(38, TL_RD32(p + 0x4) == 0x2901UL ? 0 : 1);
                TL_F(48, TL_RD32(p + 0x10));    /* the border colour */
                TL_F(49, TL_RD32(p + 0x14));
                TL_F(50, TL_RD32(p + 0x18));
                TL_F(47, TL_RD32(p + 0x1C));
                TL_I(1099, TL_RD32(t + TL_TEX_BASE));
                TL_P(26, TL_RD32(t + TL_TEX_ENGINE));
                TL_I(35, 0);
                TL_F(42, TL_RD32(cb + 0x40));   /* the LOD bias */
                switch (env) {                  /* code+0x903C */
                case 0x2100UL: k->br[TL_B_MOD]++; TL_I(1078, 0); TL_I(35, 1); break;
                case 0x2101UL: k->br[TL_B_DECAL]++; TL_I(1078, 0); TL_I(35, 4); break;
                case 0xBE2UL: k->br[TL_B_BLENDENV]++; TL_I(1078, 0); TL_I(35, 0x10); break;
                case 0x104UL: k->br[TL_B_ADD]++; TL_I(1078, 0); TL_I(35, 2); break;
                case 0x8570UL: {                /* GL_COMBINE: its block, in the renderer's order */
                    static const UInt8 kCw[14] = { 0x0, 0x4, 0x8, 0xC, 0x10, 0x20, 0x24, 0x28, 0x14, 0x18, 0x1C, 0x2C,
                                                   0x30, 0x34 };
                    k->br[TL_B_COMBINE]++;
                    TL_I(1078, 1);
                    TL_I(35, 4);
                    for (i = 0; i < 14; i++) TL_I(1079 + i, TL_RD32(cb + kCw[i]));
                    TL_F(1093, TL_RD32(cb + 0x38));
                    TL_F(1094, TL_RD32(cb + 0x3C));
                    break;
                }
                default: k->br[TL_B_OTHERENV]++; break;    /* GL_REPLACE among them: nothing more (1078 kept) */
                }
            }
        dirty |= 0x40UL;                        /* code+0x9350: fog follows the textures */
    }
    if (dirty & 0x1UL) {                        /* the alpha test: reference, function, enable (code+0x9354) */
        k->ran[TL_G_ALPHA]++;
        TL_F(1025, TL_S32(0x08));
        TL_I(1026, TL_S32(0x04));
        TL_I(1024, TL_S8(0x0C));
    }
    if (dirty & 0x2UL) {                        /* blending (code+0x93B4) */
        k->ran[TL_G_BLEND]++;
        if (TL_S8(0x2C)) {
            k->br[TL_B_BLENDON]++;
            TL_I(109, TL_S32(0x10));
            TL_I(110, TL_S32(0x14));
            TL_I(9, 2);
            TL_I(1052, 1);
        } else {
            TL_I(9, 0);
            TL_I(1052, 0);
        }
        dirty |= 0x20UL;                        /* code+0x9468: dither follows blending */
    }
    if (dirty & 0x40UL) {                       /* fog: colour, then density, start, end; mode (code+0x946C) */
        k->ran[TL_G_FOG]++;
        for (i = 0; i < 6; i++) TL_F(1003 + i, TL_S32(0x74 + 4 * i));
        if (TL_S8(0x98)) {
            switch (TL_S32(0x94)) {             /* 1009 before 1002; 1.0 is code+0x62188's constant */
            case 0x800UL: k->br[TL_B_EXP]++; TL_F(1009, 0x3F800000UL); TL_I(1002, 1); break;
            case 0x801UL: k->br[TL_B_EXP2]++; TL_F(1009, 0x3F800000UL); TL_I(1002, 2); break;
            case 0x2601UL: k->br[TL_B_LINEAR]++; TL_F(1009, TL_S32(0x8C)); TL_I(1002, 4); break;
            default: k->br[TL_B_FOGOTHER]++; break;
            }
        } else {
            k->br[TL_B_FOGOFF]++;
            TL_F(1009, 0x3F800000UL);
            TL_I(1002, 0);
        }
    }
    if (dirty & 0x10UL) {                       /* the depth test: GL's 0x200-0x207 as data+0x840's table (code+0x9624) */
        static const UInt8 kZ[8] = { 8, 1, 2, 3, 4, 5, 6, 7 };
        k->ran[TL_G_DEPTH]++;
        if (TL_S8(0x6C)) {
            UInt32 f = TL_S32(0x68) - 0x200UL;
            if (f <= 7) { k->depthFns |= 1UL << f; TL_I(0, kZ[f]); }
            else k->br[TL_B_DEPTHBAD]++;       /* (nothing sent: code+0x964C) */
        } else {
            k->br[TL_B_DEPTHOFF]++;
            TL_I(0, 0);
        }
    }
    if (dirty & 0x200UL) {                      /* the logic op (code+0x975C) */
        k->ran[TL_G_LOGIC]++;
        if (TL_S8(0xC5)) k->br[TL_B_LOGICON]++;
        TL_I(1023, TL_S8(0xC5) ? TL_S32(0xC0) : 0x1503UL);
    }
    if (dirty & 0x400UL) {                      /* the depth and colour masks (code+0x97AC) */
        k->ran[TL_G_MASK]++;
        TL_I(1022, TL_S8(0xD4));
        TL_I(1034, TL_S8(0xD3));
        TL_I(1035, TL_S8(0xD0));
        TL_I(1036, TL_S8(0xD1));
        TL_I(1037, TL_S8(0xD2));
    }
    if (dirty & 0x20UL) {                       /* GL_DITHER (code+0x9844) */
        k->ran[TL_G_DITHER]++;
        if (!TL_S8(0x70)) k->br[TL_B_DITHEROFF]++;
        else if (TL_S8(0x2C)) k->br[TL_B_DITHERBLEND]++;
        TL_I(1040, !TL_S8(0x70) ? 0 : TL_S8(0x2C) ? 1 : 2);
    }
    if (dirty & 0x8000UL) {                     /* the shade model (code+0x98BC) */
        k->ran[TL_G_SHADE]++;
        if (TL_S32(0x248) != 0x1D01UL) k->br[TL_B_FLAT]++;
        TL_I(1051, TL_S32(0x248) == 0x1D01UL ? 2 : 1);
    }
    if (dirty & 0x100UL) {                      /* the line stipple (code+0x990C) */
        k->ran[TL_G_STIPPLE]++;
        if (TL_S8(0xBC)) {
            UInt32 h = (UInt32)TL_RD16(s + 0xB8UL);
            k->br[TL_B_STIPPLEON]++;
            TL_I(149, TL_S32(0xB4));
            TL_I(111, h | (h << 16));
            TL_I(1059, 1);
        } else {
            TL_I(149, 1);
            TL_I(111, 0xFFFFFFFFUL);
            TL_I(1059, 0);
        }
    }
    if (dirty & 0x2000UL) {                     /* the polygon stipple, front face and culling (code+0x99C8; its call of
                                                 * code+0x5300 is left out: rv_tcl.c says why) */
        k->ran[TL_G_POLY]++;
        if (TL_S8(0x22C)) k->br[TL_B_PSTIPPLEON]++;
        for (i = 0; i < 32; i++) TL_I(117 + i, TL_S8(0x22C) ? TL_S32(0x194 + 4 * i) : 0xFFFFFFFFUL);
        if (TL_S8(0x22E)) {
            k->br[TL_B_CULLON]++;
            TL_I(1056, TL_S32(0x224) == 0x901UL ? 0x900UL : 0x901UL);
            TL_I(1057, TL_S32(0x228));
        } else {
            TL_I(1056, 0);
            TL_I(1057, 0);
        }
        TL_I(1060, TL_S8(0x22C) ? 1 : 0);
    }
    if (dirty & 0x4000UL) {                     /* the scissor box, in single precision as code+0x9B38 computes it */
        k->ran[TL_G_SCISSOR]++;
        if (!rctx) k->skipped++;
        else {
            SInt32 x0, y0, x1, y1, w = (SInt32)TL_RD32(rctx + TL_RCTX_W), h = (SInt32)TL_RD32(rctx + TL_RCTX_H);
            if (TL_S8(0x244)) {
                SInt32 bx = (SInt32)TL_S32(0x234), by = (SInt32)TL_S32(0x238);
                UInt32 bw = TL_S32(0x23C), bh = TL_S32(0x240);
                float fx = TlBitsF(TL_RD32(rctx + TL_RCTX_X)) + (float)bx;                  /* fadds */
                float fy = TlBitsF(TL_RD32(rctx + TL_RCTX_Y)) - (float)(SInt32)((UInt32)by + bh);  /* fsubs */
                k->br[TL_B_SCISSORON]++;
                x0 = TlFctiwz(fx);
                y0 = TlFctiwz(fy);
                x1 = (SInt32)((UInt32)x0 + bw); /* from the unclamped corner, wrapping as add does */
                y1 = (SInt32)((UInt32)y0 + bh);
                if (x0 < 0 || y0 < 0 || x1 > w || y1 > h) k->br[TL_B_SCISSORCLAMP]++;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 > w) x1 = w;
                if (y1 > h) y1 = h;
            } else {
                x0 = y0 = 0;
                x1 = w;
                y1 = h;
            }
            TL_I(105, (UInt32)x0);
            TL_I(106, (UInt32)y0);
            TL_I(107, (UInt32)x1);
            TL_I(108, (UInt32)y1);
        }
    }
    if (dirty & 0x8UL) {                        /* the draw and read buffers (code+0x9C58) */
        k->ran[TL_G_BUFFERS]++;
        if (TlBuffer(TL_S32(0x64)) == 0xCUL) k->br[TL_B_BACK]++;
        TL_I(100, TlBuffer(TL_S32(0x64)));
        TL_I(1068, TlBuffer(TL_S32(0x60)));
    }
    if (dirty & 0x1100UL) {                     /* the width (code+0x9D34), and the fallback's cache reset */
        k->ran[TL_G_WIDTH]++;
        TL_F(5, TL_S32(0x18C));
        if (rctx) TL_WIDE(rctx);
        else k->skipped++;
    }
    return dirty;
}
