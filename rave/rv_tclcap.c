/* rv_tclcap.c -- TCL's phase T0 (TCL.md sections 6 and 10): the two captures that settle the contract before TCL is
 * built. Included by rv_gl.c just before GlEntry, whose statics it uses (GlPtrOK, GlF, GlV, GlName, gGlCalls, P2d's
 * grants), with rv_main.c's (LogF, RvFmt, Ctx, S, DeferBlock, TickCount). The prefs line "tclcap" (gPrefTclCap) picks:
 * - tclcap 1, capture A, today's route: nothing is answered otherwise than without it. Each GL draw (the immediate
 *   entries [47]-[60]; the buffer draws [12], [13], [31] and [32]) goes into a census of the state TCL depends on, read
 *   from Apple's GL state block (rctx+0x178): lighting and its lights, texture coordinate generation, the clip planes,
 *   the texture matrices, fog, the polygon modes, the point size, the pre-scale, the render mode, the scissor and the
 *   renderer's TCL bit (rctx+0x1A67). Samples of the draws log their vertices whole, with Apple's matrices, window
 *   mapping, pre-scale, viewport, drawable, depth range and fog values, as raw words, for tools/tcl_hostcheck.py.
 * - tclcap 2, capture B, in a dry run only (QEMU, where nothing is drawn): capture A's lines, and gestalt 1005 answers
 *   1, the table's [20] is a stub that answers "TCL" under R200_3D's own conditions, and [30] grants the TCL layouts'
 *   strides, so that Apple's engine takes its TCL path (TCL.md section 1). The [20] calls, the [30] requests and the
 *   first draw from each grant are logged whole; the buffer draws are not drawn. On a card it is refused and capture A
 *   runs instead: the stub sends the card no state, and nothing would transform the vertices. Its log goes to the disk
 *   every 2 s (FlushVol), so a run that Apple's TCL path stops still leaves its lines.
 * Every line starts "T0 ". Nothing here writes Apple's memory, and capture A changes nothing the card is sent. The
 * level is the entries': task level. */

/* Apple's GL state block (state = Apple ctx+0x88), as TCL.md sections 1, 2 and 10 read it */
#define TC_FOG_VALS     0x074   /* fog colour, then density, start and end: tags 1003-1009 (caller note section 3) */
#define TC_FOG_MODE     0x094   /* GL_EXP 0x800, GL_EXP2 0x801, GL_LINEAR 0x2601 */
#define TC_FOG_ON       0x098
#define TC_POINT_SIZE   0x18C
#define TC_SCISSOR      0x234   /* x, y, w, h (Apple ctx+0x2BC); the test's enable at +0x244 */
#define TC_SCISSOR_ON   0x244
#define TC_TEXGEN       0x3B0   /* S, T, R, Q's enables, + 0x94 a unit (Apple ctx+0x438 + 0x94 x unit: glEnable) */
#define TC_MV           0x448   /* the modelview stack's base, 64 bytes an entry; the four depths from +0x460 */
#define TC_PROJ         0x44C   /* the projection stack's */
#define TC_TEX0         0x450   /* the texture stacks', units 0 and 1 */
#define TC_TEX1         0x454
#define TC_INV          0x458   /* the inverse modelview's top */
#define TC_COMP         0x45C   /* the composite */
#define TC_DEPTH        0x460   /* the stacks' depths: modelview, projection, texture 0, texture 1 */
#define TC_UCP_ON       0x474   /* six enables (Apple ctx+0x4FC + i: glEnable) */
#define TC_WINMAP       0x4E8   /* Apple ctx+0x570..0x58C: x, y, z scales, a word, x, y, z offsets, a word */
#define TC_DEPTHRANGE   0x508   /* near, far: doubles (Apple ctx+0x590) */
#define TC_VIEWPORT     0x518   /* x, y, w, h (Apple ctx+0x5A0) */
#define TC_LIGHTS       0x538   /* the light list: a light's enable at +0x68, the next light at +0x64 */
#define TC_LIGHTING     0x54C   /* Apple ctx+0x5D4 */
#define TC_CONFIG       0x550   /* Apple ctx+0x5D8: the config, its flags, then the depth buffer's range */
#define TC_DRAWABLE     0x5BC   /* width, height, then origin x, y (Apple ctx+0x644..0x650) */
#define TC_UNITS        0x6EC   /* Apple ctx+0x774: the units word (TCL.md section 1) */
#define TC_PROJECTIVE   0x71C   /* Apple ctx+0x7A4: the projective nibbles */
#define TC_PRESCALE     0x8DC   /* x scale, x offset, y scale, y offset (Apple ctx+0x964) */
#define TC_RENDERMODE   0x93C   /* Apple ctx+0x9C4: GL_RENDER 0x1C00 */
#define TC_RCTX_TCL     0x1A67  /* the renderer's context: its "renderer clips" byte, TCL in effect */

#define kTcCenN         96      /* distinct states a process */
#define kTcSampleFirst  16      /* immediate draws logged whole: the first 16, */
#define kTcSampleEvery  500     /* then every 500th, */
#define kTcSamples      64      /* to 64 in all; */
#define kTcNewState     48      /* and the first draw of each new state (immediate or not), to 48; */
#define kTcFogSamples   16      /* and fogged immediate draws, to 16, with six vertices */
#define kTcVbFirst      16      /* buffer draws logged whole: capture A's first 16; */
#define kTcVbDumps      64      /* capture B's first draw from each grant, to 64 */
#define kTcGrantLog     48      /* capture B: [30]'s first grants logged whole */
#define kTc20Log        24      /* capture B: [20]'s first calls logged whole, then each change of answer to 48 more */
#define kTcRegion       (2UL << 20)     /* capture B's grants: 2 MB of temporary memory, round which they go */
#define kTcGrants       512

typedef struct { UInt32 k0, k1, n; } RvTcCen;
typedef struct { UInt32 at, end, n, tcl, code, stride, serial, dumped; } RvTcGrant;    /* [at, end): region offsets,
                                                                 * room for n vertices of the larger layout; stride: the
                                                                 * layout the TCL bit picked at the request */

static struct {
    UInt32 refusedSaid, tableSaid;
    RvTcCen cen[kTcCenN];
    int cenN, cenHit;
    UInt32 draws, imm, vb, cenOver, cenLogged, cenNLogged, cenTick;
    UInt32 sid, samples, newState, fogSamples, vbSamples, vbNoGrant;
    long rctx;                              /* the renderer's context of the last entry that brought one */
    UInt8 *region;                          /* capture B's grants */
    Handle regionH;
    UInt32 top, turns, gHead, gN, gSerial, byCode[7], refused, refusedSaid30, kb, bytes;
    RvTcGrant g[kTcGrants];
    UInt32 e20, e20Same, e20Said, e20Changes, e20Or, e20Why[6];
    long ans;                               /* [20]'s last answer */
    void *table[kGlEntries];                /* capture B's table: the OpenGL table, the stub at [20] */
    int tableMade;
} gTc;

/* 0 off, 1 capture A, 2 capture B (the prefs' tclcap 2 in a dry run; refused on a card, once said) */
static int TcModeNow(void)
{
    if (!gPrefTclCap) return 0;
    if (gPrefTclCap != 2) return 1;
    if (S && S->dryRun) return 2;
    if (!gTc.refusedSaid) {
        gTc.refusedSaid = 1;
        LogF("T0: the prefs ask for capture B (tclcap 2), which runs only in a dry run: capture A instead");
    }
    return 1;
}

/* a matrix stack's top: k 0 modelview, 1 projection, 2 and 3 the texture units' (base + 64 x depth, as R200_3D's
 * func_15D0 indexes the modelview's) */
static const UInt8 *TcTop(const UInt8 *s, int base, int k)
{
    const UInt8 *b = *(const UInt8 *const *)(s + base);
    UInt32 d = *(const UInt32 *)(s + TC_DEPTH + 4 * k);
    if (!GlPtrOK(b) || d > 31) return NULL;
    return b + 64UL * d;
}

static int TcIdent(const UInt8 *m)
{
    int i;
    for (i = 0; i < 16; i++)
        if (GlF(m, 4 * i) != ((i % 5) == 0 ? 1.0f : 0.0f)) return 0;
    return 1;
}

static UInt32 TcPm(UInt32 m)                    /* GL_POINT, GL_LINE, GL_FILL: 0-2; else 3 */
{
    return m >= 0x1B00UL && m <= 0x1B02UL ? m - 0x1B00UL : 3UL;
}

/* a draw's census key. k0: bits 0-7 the entry; 8 GL_LIGHTING; 9-12 the lights on; 13-16 unit 0's generation (S, T, R,
 * Q), 17-20 unit 1's; 21-26 the clip planes; 27, 28 a texture matrix not the identity (units 0, 1); 29 the pre-scale
 * not the identity; 30 a render mode not GL_RENDER; 31 a point size over 1. k1: bits 0-2 fog (0 off, 1 EXP, 2 EXP2,
 * 3 LINEAR, 4 another mode); 3-4 and 5-6 the front and back polygon modes; 7 the renderer's TCL bit; 8 the scissor */
static void TcKey(const UInt8 *s, int n, long rctx, UInt32 *k0, UInt32 *k1)
{
    UInt32 a = (UInt32)n & 0xFFUL, b = 0, fm;
    int i, u;
    const UInt8 *m;
    if (s[TC_LIGHTING]) {
        const UInt8 *l = *(const UInt8 *const *)(s + TC_LIGHTS);
        UInt32 on = 0;
        for (i = 0; i < 8 && GlPtrOK(l); i++) {
            if (l[0x68]) on++;
            l = *(const UInt8 *const *)(l + 0x64);
        }
        a |= 0x100UL | (on << 9);
    }
    for (u = 0; u < 2; u++)
        for (i = 0; i < 4; i++)
            if (s[TC_TEXGEN + 0x94 * u + i]) a |= 1UL << (13 + 4 * u + i);
    for (i = 0; i < 6; i++)
        if (s[TC_UCP_ON + i]) a |= 1UL << (21 + i);
    if (!(m = TcTop(s, TC_TEX0, 2)) || !TcIdent(m)) a |= 1UL << 27;
    if (!(m = TcTop(s, TC_TEX1, 3)) || !TcIdent(m)) a |= 1UL << 28;
    if (GlF(s, TC_PRESCALE) != 1.0f || GlF(s, TC_PRESCALE + 4) != 0.0f || GlF(s, TC_PRESCALE + 8) != 1.0f ||
        GlF(s, TC_PRESCALE + 12) != 0.0f)
        a |= 1UL << 29;
    if (*(const UInt32 *)(s + TC_RENDERMODE) != 0x1C00UL) a |= 1UL << 30;
    if (GlF(s, TC_POINT_SIZE) > 1.0f) a |= 1UL << 31;
    if (s[TC_FOG_ON]) {
        fm = *(const UInt32 *)(s + TC_FOG_MODE);
        b |= fm == 0x800UL ? 1UL : fm == 0x801UL ? 2UL : fm == 0x2601UL ? 3UL : 4UL;
    }
    b |= TcPm(*(const UInt32 *)(s + RV_GLS_OFS_PMODE_F)) << 3;
    b |= TcPm(*(const UInt32 *)(s + RV_GLS_OFS_PMODE_B)) << 5;
    if (*(const UInt8 *)(rctx + TC_RCTX_TCL)) b |= 1UL << 7;
    if (s[TC_SCISSOR_ON]) b |= 1UL << 8;
    *k0 = a;
    *k1 = b;
}

/* the draw into the census; its state's index (-1 beyond the table), *isNew when it is the state's first draw */
static int TcCensus(UInt32 k0, UInt32 k1, int *isNew)
{
    int i = gTc.cenHit;
    *isNew = 0;
    gTc.draws++;
    if (i < gTc.cenN && gTc.cen[i].k0 == k0 && gTc.cen[i].k1 == k1) { gTc.cen[i].n++; return i; }
    for (i = 0; i < gTc.cenN; i++)
        if (gTc.cen[i].k0 == k0 && gTc.cen[i].k1 == k1) { gTc.cen[i].n++; gTc.cenHit = i; return i; }
    if (gTc.cenN >= kTcCenN) { gTc.cenOver++; return -1; }
    i = gTc.cenN++;
    gTc.cen[i].k0 = k0;
    gTc.cen[i].k1 = k1;
    gTc.cen[i].n = 1;
    gTc.cenHit = i;
    *isNew = 1;
    return i;
}

static void TcBits(char *o, UInt32 v)           /* "STRQ"'s letters for v's four bits; "-" for none */
{
    int i, n = 0;
    for (i = 0; i < 4; i++)
        if (v & (1UL << i)) o[n++] = "STRQ"[i];
    if (!n) o[n++] = '-';
    o[n] = 0;
}

static void TcCensusLog(const RvCtx *c, const char *when)
{
    static const char *const kFog[5] = { "off", "EXP", "EXP2", "LINEAR", "a mode not GL's" };
    static const char *const kPm[4] = { "point", "line", "fill", "a mode not GL's" };
    int i;
    LogF("T0 census (%s), ctx %lu: %d distinct state(s) in %lu draw(s) (%lu immediate, %lu from buffers); %lu draw(s) "
         "beyond the table", when, c ? (unsigned long)c->id : 0UL, gTc.cenN, (unsigned long)gTc.draws,
         (unsigned long)gTc.imm, (unsigned long)gTc.vb, (unsigned long)gTc.cenOver);
    for (i = 0; i < gTc.cenN; i++) {
        UInt32 a = gTc.cen[i].k0, b = gTc.cen[i].k1;
        char t0[8], t1[8];
        TcBits(t0, (a >> 13) & 15UL);
        TcBits(t1, (a >> 17) & 15UL);
        LogF("T0 census %d: %lu draw(s): GL[%lu] %s; lighting %s, %lu light(s) on; texgen unit 0 %s, unit 1 %s; clip "
             "planes 0x%02lX; texture matrix unit 0 %s, unit 1 %s; fog %s; polygon modes %s, %s; point size %s; "
             "pre-scale %s; render mode %s; scissor %s; TCL bit %lu", i, (unsigned long)gTc.cen[i].n,
             (unsigned long)(a & 0xFFUL), GlName((int)(a & 0xFFUL)), ((a >> 8) & 1) ? "on" : "off",
             (unsigned long)((a >> 9) & 15UL), t0, t1, (unsigned long)((a >> 21) & 0x3FUL),
             ((a >> 27) & 1) ? "NOT the identity" : "the identity", ((a >> 28) & 1) ? "NOT the identity" : "the identity",
             (b & 7UL) < 5 ? kFog[b & 7UL] : "?", kPm[(b >> 3) & 3UL], kPm[(b >> 5) & 3UL],
             ((a >> 31) & 1) ? "over 1" : "1 or less", ((a >> 29) & 1) ? "NOT the identity" : "the identity",
             ((a >> 30) & 1) ? "NOT GL_RENDER" : "GL_RENDER", ((b >> 8) & 1) ? "on" : "off", (unsigned long)((b >> 7) & 1));
    }
}

/* " %08lX" for each of words words: native (big-endian) words as they lie */
static int TcHex(char *o, int cap, const UInt8 *p, int words)
{
    int n = 0, i;
    for (i = 0; i < words && n < cap - 10; i++) n += RvFmt(o + n, cap - n, " %08lX", (unsigned long)*(const UInt32 *)(p + 4 * i));
    return n;
}

static void TcMat(char tag, UInt32 k, const char *what, const UInt8 *m, long depth)
{
    char line[220];
    int n = RvFmt(line, (int)sizeof(line), "T0 %c s%lu %s", tag, (unsigned long)k, what);
    if (depth >= 0) n += RvFmt(line + n, (int)sizeof(line) - n, " d%ld", depth);
    if (!m || !GlPtrOK(m)) { LogF("%s: not read (0x%08lX)", line, (unsigned long)m); return; }
    (void)TcHex(line + n, (int)sizeof(line) - n, m, 16);
    LogF("%s", line);
}

/* a sample's state: the composite, the modelview's and projection's tops, the inverse modelview's top, a texture
 * matrix that is not the identity; then the window mapping, the pre-scale, the viewport, the drawable, the depth range,
 * the config's two words, the render mode and the scissor; then fog, lighting, and [30]'s two words */
static void TcState(char tag, UInt32 k, const UInt8 *s)
{
    char line[420];
    int n, i;
    const UInt8 *cfg = *(const UInt8 *const *)(s + TC_CONFIG);
    const long *vp = (const long *)(s + TC_VIEWPORT), *dw = (const long *)(s + TC_DRAWABLE),
               *sc = (const long *)(s + TC_SCISSOR);
    TcMat(tag, k, "comp", *(const UInt8 *const *)(s + TC_COMP), -1);
    TcMat(tag, k, "mv", TcTop(s, TC_MV, 0), (long)*(const UInt32 *)(s + TC_DEPTH));
    TcMat(tag, k, "proj", TcTop(s, TC_PROJ, 1), (long)*(const UInt32 *)(s + TC_DEPTH + 4));
    TcMat(tag, k, "inv", *(const UInt8 *const *)(s + TC_INV), -1);
    for (i = 0; i < 2; i++) {
        const UInt8 *m = TcTop(s, i ? TC_TEX1 : TC_TEX0, 2 + i);
        if (m && !TcIdent(m)) TcMat(tag, k, i ? "tex1" : "tex0", m, (long)*(const UInt32 *)(s + TC_DEPTH + 8 + 4 * i));
    }
    n = RvFmt(line, (int)sizeof(line), "T0 %c s%lu map", tag, (unsigned long)k);
    n += TcHex(line + n, (int)sizeof(line) - n, s + TC_WINMAP, 8);
    n += RvFmt(line + n, (int)sizeof(line) - n, " pre");
    n += TcHex(line + n, (int)sizeof(line) - n, s + TC_PRESCALE, 4);
    n += RvFmt(line + n, (int)sizeof(line) - n, " vp %ld %ld %ld %ld drawable %ld %ld %ld %ld dr", vp[0], vp[1], vp[2],
               vp[3], dw[0], dw[1], dw[2], dw[3]);
    n += TcHex(line + n, (int)sizeof(line) - n, s + TC_DEPTHRANGE, 4);
    n += RvFmt(line + n, (int)sizeof(line) - n, " cfg");
    if (GlPtrOK(cfg)) n += TcHex(line + n, (int)sizeof(line) - n, cfg, 2);
    else n += RvFmt(line + n, (int)sizeof(line) - n, " - -");
    (void)RvFmt(line + n, (int)sizeof(line) - n, " rm %08lX sc %u %ld %ld %ld %ld",
                (unsigned long)*(const UInt32 *)(s + TC_RENDERMODE), (unsigned)s[TC_SCISSOR_ON], sc[0], sc[1], sc[2], sc[3]);
    LogF("%s", line);
    n = RvFmt(line, (int)sizeof(line), "T0 %c s%lu fog %u %08lX vals", tag, (unsigned long)k, (unsigned)s[TC_FOG_ON],
              (unsigned long)*(const UInt32 *)(s + TC_FOG_MODE));
    n += TcHex(line + n, (int)sizeof(line) - n, s + TC_FOG_VALS, 7);
    (void)RvFmt(line + n, (int)sizeof(line) - n, " lighting %u units %08lX projective %08lX", (unsigned)s[TC_LIGHTING],
                (unsigned long)*(const UInt32 *)(s + TC_UNITS), (unsigned long)*(const UInt32 *)(s + TC_PROJECTIVE));
    LogF("%s", line);
}

static void TcVert(char tag, UInt32 k, int i, const UInt8 *v, UInt32 words, long index)
{
    char line[420];
    int n = RvFmt(line, (int)sizeof(line), "T0 %c s%lu v%d", tag, (unsigned long)k, i);
    if (index >= 0) n += RvFmt(line + n, (int)sizeof(line) - n, " i%ld", index);
    if (!GlPtrOK(v)) { LogF("%s: not read (0x%08lX)", line, (unsigned long)v); return; }
    (void)TcHex(line + n, (int)sizeof(line) - n, v, (int)words);
    LogF("%s", line);
}

/* ---- capture B's [30], as R200_3D's picks a layout: Apple's codes 1-6 at func_3A590's strides (R200_3D's formats 9-14)
 * while the renderer's TCL bit is set, and at today's (func_3D884's: TCL.md section 1) while it is clear, when codes 4-6
 * (fog and specular) are refused, as R200_3D refuses them. Apple's engine picks the layout by its own copy of the bit
 * (Apple ctx+0x579C), so each grant reserves room for the larger layout, today's, and neither can overrun it. In 2 MB
 * of temporary memory round which the grants go; a grant starts a cache line and has RV_VB_SLACK bytes after it
 * (Apple's dcbz ahead, P2e). The records start again when the region comes round: a buffer Apple's engine still holds
 * then has none, and its draws count as "not from a grant" ---- */
static const UInt8 kTcStride[7] = { 0, 32, 24, 16, 44, 32, 20 };       /* TCL on: func_3A590 */
static const UInt8 kTcStrideOff[7] = { 0, 40, 28, 20, 44, 32, 24 };    /* TCL off: today's, the larger of the two */

static Boolean TcRegion(void)
{
    UInt8 *p;
    if (gTc.region) return true;
    p = (UInt8 *)DeferBlock(kTcRegion + 32UL, &gTc.regionH, 0);
    if (!p) return false;
    gTc.region = (UInt8 *)(((UInt32)p + 31UL) & ~31UL);
    gTc.top = 0;
    LogF("T0 B: the grants' 2 MB of temporary memory at 0x%08lX", (unsigned long)gTc.region);
    return true;
}

static RvTcGrant *TcGrantOf(long vb)
{
    UInt32 o, i;
    if (!gTc.region || (UInt32)vb < (UInt32)gTc.region || (UInt32)vb >= (UInt32)gTc.region + kTcRegion) return NULL;
    o = (UInt32)vb - (UInt32)gTc.region;
    for (i = gTc.gN; i > 0; i--) {
        RvTcGrant *g = &gTc.g[(gTc.gHead + i - 1) % kTcGrants];
        if (o >= g->at && o < g->end) return g;
    }
    return NULL;
}

static long TcGrant(RvCtx *c, long rctx, long fmtArg, UInt32 *count)
{
    UInt32 code = (UInt32)fmtArg & 0x7FFFFFFFUL, want = GlPtrOK(count) ? *count : 0, stride = 0, room = 0,
           tcl = GlPtrOK((const void *)rctx) ? *(const UInt8 *)(rctx + TC_RCTX_TCL) : 0;
    const UInt8 *s = GlPtrOK((const void *)rctx) ? *(const UInt8 *const *)(rctx + RV_GLS_STATE) : NULL;
    const char *why = NULL;
    long p = 0;
    if (GlPtrOK(count)) *count = 0;
    if (code >= 1 && code <= 6) {
        stride = tcl ? kTcStride[code] : kTcStrideOff[code];
        room = kTcStrideOff[code];
    }
    if (!c) why = "no context";
    else if (!stride) why = "not a code 1-6";
    else if (!tcl && code >= 4) why = "codes 4-6 with the TCL bit clear (R200_3D refuses them)";
    else if (!want) why = "a count of 0";
    else if (want > kVbMaxGrant / room) why = "over 256 KB";
    else if (CurrentExecutionLevel() != kTaskLevel) why = "below task level";
    else if (!TcRegion()) why = "no 2 MB of temporary memory";
    if (!why) {
        UInt32 bytes = RvVbSpace(want * room), at;
        RvTcGrant *g;
        if (gTc.top + bytes > kTcRegion) {      /* round again: the records start again */
            gTc.top = 0;
            gTc.gHead = gTc.gN = 0;
            gTc.turns++;
        }
        at = gTc.top;
        if (gTc.gN == kTcGrants) { gTc.gHead = (gTc.gHead + 1) % kTcGrants; gTc.gN--; }
        g = &gTc.g[(gTc.gHead + gTc.gN) % kTcGrants];
        g->at = at;
        g->end = at + want * room;
        g->n = want;
        g->tcl = tcl;
        g->code = (UInt32)fmtArg;
        g->stride = stride;
        g->serial = ++gTc.gSerial;
        g->dumped = 0;
        gTc.gN++;
        gTc.top = at + bytes;
        gTc.byCode[code]++;
        GlVbAdd(&gTc.kb, &gTc.bytes, bytes);
        *count = want;
        p = (long)(gTc.region + at);
    } else {
        gTc.refused++;
    }
    if (why ? gTc.refusedSaid30++ < 8 : gTc.gSerial <= kTcGrantLog)
        LogF("T0 B [30] grant %lu, ctx %lu: code 0x%08lX (format %lu; TCL bit %lu: R200_3D's %lu, %lu bytes a vertex), %lu "
             "vertices -> 0x%08lX%s%s; the state's units word 0x%08lX, projective 0x%08lX, fog %u",
             why ? 0UL : (unsigned long)gTc.gSerial, c ? (unsigned long)c->id : 0UL, (unsigned long)fmtArg,
             (unsigned long)code, (unsigned long)tcl, (unsigned long)(tcl ? code + 8 : code), (unsigned long)stride,
             (unsigned long)want, (unsigned long)p, why ? ": refused, " : "", why ? why : "",
             s && GlPtrOK(s) ? (unsigned long)*(const UInt32 *)(s + TC_UNITS) : 0UL,
             s && GlPtrOK(s) ? (unsigned long)*(const UInt32 *)(s + TC_PROJECTIVE) : 0UL,
             s && GlPtrOK(s) ? (unsigned)s[TC_FOG_ON] : 0U);
    return p;
}

/* ---- capture B's [20](dc, dirtyA, state, texParams[2], rctx+0x158, dirtyB): R200_3D's answer (engine note section
 * 1): with nothing in dirtyA but 0x80000, the last answer; otherwise TCL unless the point size is over 1, a polygon
 * mode is not GL_FILL or dirtyA has 0x04000000. func_6C000's checks of texture coordinate generation are not modelled:
 * any generation answers "no" (T2's own rule) ---- */
static long TcE20(long dc, long dirtyA, long st, long texp, long b, long dirtyB, long r9, long r10, double f1)
{
    static const char *const kWhy[6] = { "TCL", "the state block is not readable", "a point size over 1",
        "a polygon mode other than fill", "dirty bit 0x04000000", "texture coordinate generation" };
    RvCtx *c = Ctx((const TQADrawContext *)dc);
    const UInt8 *s = (const UInt8 *)st;
    UInt32 dA = (UInt32)dirtyA, why = 0, i;
    long ans;
    (void)r9;
    (void)r10;
    (void)f1;
    gGlCalls[20]++;
    gTc.e20++;
    gTc.e20Or |= dA;
    if (!(dA & ~0x80000UL)) { gTc.e20Same++; return gTc.ans; }
    if (!GlPtrOK(s)) why = 1;
    else if (GlF(s, TC_POINT_SIZE) > 1.0f) why = 2;
    else if (*(const UInt32 *)(s + RV_GLS_OFS_PMODE_F) != 0x1B02UL || *(const UInt32 *)(s + RV_GLS_OFS_PMODE_B) != 0x1B02UL)
        why = 3;
    else if (dA & 0x04000000UL) why = 4;
    else
        for (i = 0; i < 8; i++)
            if (s[TC_TEXGEN + 0x94 * (i >> 2) + (i & 3)]) { why = 5; break; }
    ans = why ? 0 : 1;
    gTc.e20Why[why]++;
    if (gTc.e20Said < kTc20Log || (ans != gTc.ans && gTc.e20Changes < 48)) {
        const UInt32 *tp = GlPtrOK((const void *)texp) ? (const UInt32 *)texp : NULL;
        const long *bw = GlPtrOK((const void *)b) ? (const long *)b : NULL;
        const UInt8 *rs = GlPtrOK((const void *)gTc.rctx) ? *(const UInt8 *const *)(gTc.rctx + RV_GLS_STATE) : NULL;
        if (gTc.e20Said < kTc20Log) gTc.e20Said++;
        else gTc.e20Changes++;
        LogF("T0 B [20] call %lu, ctx %lu: dirty 0x%08lX and 0x%08lX; the state 0x%08lX (%s); texParams 0x%08lX (0x%08lX "
             "0x%08lX); its fifth 0x%08lX (%ld %ld %ld %ld); point size %ld/1000, polygon modes 0x%lX 0x%lX, lighting %u "
             "-> %ld (%s)", (unsigned long)gTc.e20, c ? (unsigned long)c->id : 0UL, (unsigned long)dA,
             (unsigned long)dirtyB, (unsigned long)st,
             !rs ? "no renderer context seen yet" : rs == s ? "rctx+0x178's" : "NOT rctx+0x178's",
             (unsigned long)texp, tp ? (unsigned long)tp[0] : 0UL, tp ? (unsigned long)tp[1] : 0UL, (unsigned long)b,
             bw ? bw[0] : 0L, bw ? bw[1] : 0L, bw ? bw[2] : 0L, bw ? bw[3] : 0L,
             why == 1 ? 0L : F1000(GlF(s, TC_POINT_SIZE)),
             why == 1 ? 0UL : (unsigned long)*(const UInt32 *)(s + RV_GLS_OFS_PMODE_F),
             why == 1 ? 0UL : (unsigned long)*(const UInt32 *)(s + RV_GLS_OFS_PMODE_B),
             why == 1 ? 0U : (unsigned)s[TC_LIGHTING], ans, kWhy[why]);
    }
    gTc.ans = ans;
    return ans;
}

/* ---- every GL entry, before it draws: the census, and the samples ---- */
static void TcFrame(const RvCtx *c)             /* [29]: the census 30 s after a new state, every 10 minutes else */
{
    int grew;
    if (gTc.draws == gTc.cenLogged) return;
    grew = gTc.cenN != (int)gTc.cenNLogged;
    if (TickCount() - gTc.cenTick >= (grew ? 1800UL : 36000UL)) {
        TcCensusLog(c, grew ? "new states since the last print" : "every 10 minutes");
        gTc.cenLogged = gTc.draws;
        gTc.cenNLogged = (UInt32)gTc.cenN;
        gTc.cenTick = TickCount();
    }
}

static void TcEntry(int n, RvCtx *c, long r3, long r4, long r5, long r6, long r7, long r8, long r9, long r10)
{
    int mode = TcModeNow(), cen, isNew, i;
    char tag = mode == 2 ? 'B' : 'A';
    long rctx;
    const UInt8 *s;
    UInt32 k0, k1, k;
    if (!mode || !c) return;
    if (mode == 2 && TickCount() - gLastFlush >= 120) LogFlush(true);  /* capture B (a dry run): the log to the disk
                                                                        * every 2 s, so a run its TCL path stops keeps
                                                                        * its lines (OS 9's cache dies with QEMU) */
    if (n >= 30) gTc.rctx = r3;
    if (n == 29) { TcFrame(c); return; }
    if (!(n >= 47 && n <= 60) && n != 12 && n != 13 && n != 31 && n != 32) return;
    rctx = n >= 30 ? r3 : gTc.rctx;
    if (!GlPtrOK((const void *)rctx)) return;
    s = *(const UInt8 *const *)(rctx + RV_GLS_STATE);
    if (!GlPtrOK(s)) return;
    TcKey(s, n, rctx, &k0, &k1);
    cen = TcCensus(k0, k1, &isNew);
    if (n >= 47) {                              /* immediate: as GlDraw reads its arguments */
        RvGlSrc src;
        unsigned long cnt, nv;
        long pm;
        int why, verts;
        src.base = src.hub = NULL;
        src.ptrs = NULL;
        if (n == 49 || n == 50) {
            src.hub = (const UInt8 *)r4; src.base = (const UInt8 *)r5; cnt = (unsigned long)r6; pm = r7; nv = cnt + 1;
        } else if (n >= 59) {
            src.ptrs = (const UInt8 *const *)r4; cnt = (unsigned long)r5; pm = r6; nv = cnt;
        } else {
            src.base = (const UInt8 *)r4; cnt = (unsigned long)r5; pm = r6; nv = cnt;
        }
        gTc.imm++;
        if (cnt == 0 || cnt > 0x10000UL || !GlPtrOK(src.ptrs ? (const void *)src.ptrs : (const void *)src.base) ||
            (src.hub && !GlPtrOK(src.hub)))
            return;
        why = gTc.samples < kTcSamples && (gTc.imm <= kTcSampleFirst || gTc.imm % kTcSampleEvery == 0) ? 1 :
              isNew && gTc.newState < kTcNewState ? 2 : (k1 & 7UL) && gTc.fogSamples < kTcFogSamples ? 3 : 0;
        if (!why) return;
        if (why == 1) gTc.samples++;
        else if (why == 2) gTc.newState++;
        else gTc.fogSamples++;
        verts = (k1 & 7UL) ? 6 : 3;
        k = ++gTc.sid;
        LogF("T0 %c s%lu GL[%d] %s, ctx %lu: draw %lu, census %d (%s), %lu vertices, polygon mode %ld, TCL bit %u, the "
             "state at 0x%08lX", tag, (unsigned long)k, n, GlName(n), (unsigned long)c->id, (unsigned long)gTc.draws,
             cen, why == 1 ? "first or periodic" : why == 2 ? "its first draw" : "fogged", nv, pm,
             (unsigned)*(const UInt8 *)(rctx + TC_RCTX_TCL), (unsigned long)s);
        TcState(tag, k, s);
        for (i = 0; i < verts && (unsigned long)i < nv; i++) {
            const UInt8 *v = GlV(&src, (unsigned long)i);
            TcVert(tag, k, i, v, 32, -1);
        }
    } else {                                    /* from a buffer: as GlEntry hands GlVbDraw its arguments */
        long vb = r4, idx = n < 30 ? r5 : r10, bias = r7;
        UInt32 type = (UInt32)(n < 30 ? r6 : r9), cnt = (UInt32)r8, pm = (UInt32)(n < 30 ? r9 : r6), stride = 0, code = 0,
               nvG = 0, serial = 0, sz = type == 0x1405UL ? 4 : type == 0x1403UL ? 2 : 1;
        const UInt8 *base = NULL;
        int first = 0, why;
        gTc.vb++;
        if (mode == 2) {
            RvTcGrant *g = TcGrantOf(vb);
            if (g) {
                base = gTc.region + g->at;
                stride = g->stride;
                code = g->code;
                nvG = g->n;
                serial = g->serial;
                first = !g->dumped;
                g->dumped = 1;
            }
        } else {
            RvVbGrant *g = GlVbGrantOf((UInt32)vb);
            if (g && gVbApp) {
                base = gVbApp + g->at;
                stride = g->stride;
                code = g->fmt;
                nvG = (g->end - g->at) / g->stride;
            }
        }
        if (!base) { gTc.vbNoGrant++; return; }
        why = mode == 2 ? (first && gTc.vbSamples < kTcVbDumps ? 1 : 0) : (gTc.vbSamples < kTcVbFirst ? 1 : 0);
        if (!why && isNew && gTc.newState < kTcNewState) why = 2;
        if (!why) return;
        if (why == 1) gTc.vbSamples++;
        else gTc.newState++;
        k = ++gTc.sid;
        LogF("T0 %c s%lu GL[%d] %s, ctx %lu: draw %lu, census %d (%s), buffer 0x%08lX (grant %lu: code 0x%08lX, %lu bytes "
             "a vertex, %lu vertices), %lu indices of type 0x%lX at 0x%08lX, base %ld, mode %lu, TCL bit %u, the state at "
             "0x%08lX", tag, (unsigned long)k, n, GlName(n), (unsigned long)c->id, (unsigned long)gTc.draws, cen,
             why == 1 ? (mode == 2 ? "its grant's first draw" : "first") : "its first draw", (unsigned long)vb,
             (unsigned long)serial, (unsigned long)code, (unsigned long)stride, (unsigned long)nvG, (unsigned long)cnt,
             (unsigned long)type, (unsigned long)idx, bias, (unsigned long)pm,
             (unsigned)*(const UInt8 *)(rctx + TC_RCTX_TCL), (unsigned long)s);
        TcState(tag, k, s);
        if (!GlPtrOK((const void *)(idx & ~3L)) || (sz > 1 && (idx & (long)(sz - 1))) || cnt > 0x40000UL) {
            LogF("T0 %c s%lu: the index list is not read", tag, (unsigned long)k);
            return;
        }
        for (i = 0; i < 3 && (UInt32)i < cnt; i++) {
            long e = (long)RvVbIdx((const void *)idx, type, (UInt32)i) - bias;
            if (e < 0 || (UInt32)e >= nvG) {
                LogF("T0 %c s%lu v%d: index %ld is outside the grant", tag, (unsigned long)k, i, e);
                continue;
            }
            TcVert(tag, k, i, base + (UInt32)e * stride, stride / 4, e);
        }
    }
}

/* at a context's deletion (GlCounts): the census, and the captures' counts this process */
static void TcLines(const RvCtx *c)
{
    int mode = TcModeNow();
    char tag = mode == 2 ? 'B' : 'A';
    if (!mode) return;
    TcCensusLog(c, "at its deletion");
    LogF("T0 %c, ctx %lu: logged whole: %lu immediate draw(s) first or periodic, %lu fogged, %lu buffer draw(s) first or "
         "first from their grant, %lu draw(s) as a new state's first; %lu buffer draw(s) not from a grant", tag,
         c ? (unsigned long)c->id : 0UL, (unsigned long)gTc.samples, (unsigned long)gTc.fogSamples,
         (unsigned long)gTc.vbSamples, (unsigned long)gTc.newState, (unsigned long)gTc.vbNoGrant);
    if (mode != 2) return;
    LogF("T0 B, ctx %lu: [30] granted %lu (codes 1-6: %lu %lu %lu %lu %lu %lu), %lu KB, refused %lu; the region came "
         "round %lu time(s)", c ? (unsigned long)c->id : 0UL, (unsigned long)gTc.gSerial, (unsigned long)gTc.byCode[1],
         (unsigned long)gTc.byCode[2], (unsigned long)gTc.byCode[3], (unsigned long)gTc.byCode[4],
         (unsigned long)gTc.byCode[5], (unsigned long)gTc.byCode[6], (unsigned long)gTc.kb, (unsigned long)gTc.refused,
         (unsigned long)gTc.turns);
    LogF("T0 B, ctx %lu: [20] called %lu time(s): %lu with nothing in dirtyA but 0x80000 (the last answer again); TCL %lu; "
         "refused for an unreadable state %lu, a point size %lu, a polygon mode %lu, dirty bit 0x04000000 %lu, texture "
         "coordinate generation %lu; dirtyA's bits seen 0x%08lX", c ? (unsigned long)c->id : 0UL, (unsigned long)gTc.e20,
         (unsigned long)gTc.e20Same, (unsigned long)gTc.e20Why[0], (unsigned long)gTc.e20Why[1],
         (unsigned long)gTc.e20Why[2], (unsigned long)gTc.e20Why[3], (unsigned long)gTc.e20Why[4],
         (unsigned long)gTc.e20Why[5], (unsigned long)gTc.e20Or);
}
