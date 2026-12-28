/* rv_tcl.c -- TCL's phase T1 (TCL.md sections 4, 6 and 11): the OpenGL table's [20] as an adapter that answers "no TCL",
 * and the state log that compares it with today's route. Included by rv_gl.c just after rv_tclcap.c, before GlEntry,
 * whose statics it uses (GlPtrOK, GlF, gGlCalls), with rv_main.c's (SetIntB, SetFloatB, SetPtr: the handlers the
 * renderer's tags reach today; Ctx, TexValid, LogF, RvFmt, RvTB, gHk). The prefs line "tcl" (gPrefTcl) picks the route:
 * - tcl 0 (or no line): today's route. [20] is NULL, so ATI's renderer (OpenGLRendererATI 1.3.5) sends its GL state as
 *   some 120 tags from glrVendorUpdateHardwareState (code+0x8CD0..0x9D74), which its dispatch function (code+0x3E20)
 *   calls with the dirty word.
 * - tcl 1: the [20] route. For class 4 and above (ours is 7) with [20] non-NULL, the dispatch function no longer calls
 *   code+0x8CD0 [read from the binary, code+0x3E58..0x41BC]. Instead it:
 *   - sends VSync 1053 and page flip 1054 when their flags are set, and clears the flags (code+0x3E70..0x3EEC), as
 *     code+0x8CD0 does at its start;
 *   - under dirty bit 0x20000 validates the textures (code+0x53B0: it leaves units 0 and 1's texture objects at
 *     rctx+0x19A0 and +0x19A4, and returns non-zero exactly when unit 0's is set);
 *   - for each unit sends 34 = the unit - 1, then the unit's texture: 1099 = tex+0x28 and 26 = tex+0x250, or 26 = NULL
 *     when it has none (code+0x4068..0x4168). It does this on every call, whatever the dirty word;
 *   - calls [20](dc, dirty, state, texParams[2], rctx+0x158, dirty2) and keeps bit 0 of the answer at rctx+0x1A67, the
 *     "renderer clips" byte: TCL in effect when it is set (code+0x416C..0x41AC).
 *   The rest of the dispatch function (the draw entries it puts in the renderer's dispatch table) is common to both
 *   routes. TlE20 below replays code+0x8CD0 from the state block (rv_tclapply.c, a template hosttest/tl_diff.py checks
 *   against the renderer's own code), group by group under the same dirty bits, with the same ORs (0x40 after the
 *   textures, 0x20 after blending), through the same handlers, and answers 0. Gestalt 1005 stays 0 (rv_gl.c
 *   GlGestalt), so the renderer's TCL bit stays clear, and Apple's engine transforms, clips and fogs as today.
 * - tcl 2: TCL on, phase T2 (TCL.md section 6): the [20] route as tcl 1, and [20] answers 1 when the state is in T2's
 *   scope (TlScope), which sets the renderer's TCL bit: Apple's engine then hands the vertices over untransformed and
 *   unclipped, and rv_gl.c draws them through the TCL layouts (GlDraw, GlVbDraw). Gestalt 1005 stays 0: the bit
 *   follows [20]'s answers from the first call.
 * The [20] route is taken only with OpenGLRendererATI 1.3.5 (TCL.md section 8): before the table with [20] goes out,
 * TlGateNow checks the code of the renderer that asked for it (below). Any other version keeps today's route.
 * What TlE20 leaves out of code+0x8CD0, and why [read from the binary]:
 * - 1053 and 1054: the dispatch function sent them and cleared their flags just before.
 * - getInt 1058 into rctx+0x104 (the depth buffer's bits, which glReadPixels's depth conversion reads): code+0x8CD0
 *   reads it on every call; code+0x1AF0 reads it when a drawable is attached, and this engine always answers 24
 *   (rv_main.c GetIntV). The state log watches rctx+0x104.
 * - code+0x5300 under 0x2000: the polygon offset into rctx+0x184..0x18C. Nothing in the renderer reads those words
 *   (every load or store with those displacements in its code is a store), and this engine reads the polygon offset from
 *   the block (rv_gl.c GlStateBlock).
 * It writes one word of Apple's: rctx+0x17C = -1 after tag 5, as code+0x9D5C does. That word is the wide point and line
 * fallback's mode cache (code+0x4A40..0x5200), so -1 makes the fallback send its own tags 5 and 8 again.
 * The prefs line "tclstate 1" (gPrefTclState) logs the engine's state at every GL call that draws, clears or presents,
 * as a digest of what those calls read (TlDigest), whichever the route: two runs, tcl 0 and tcl 1, must log the same
 * "T1 S" lines (T1's finish line in QEMU). With it, a line "tclwin <hex call>" (gPrefTclWin) logs kTlWin calls from
 * that state-log call one by one ("T1 W" lines: TlWin), for finding where two runs' state logs part. Every line here
 * starts "T1 ". Nothing is logged with none of the lines. Task level only, as the entries are: [20] is called from the
 * renderer's dispatch function, at a GL call's validation. */

/* the renderer's context, as code+0x3E20 and code+0x8CD0 read it (the rest: rv_tclapply.c) */
#define TL_RCTX_B       0x158UL     /* [20]'s fifth argument is rctx + 0x158 (code+0x4184) */
#define TL_RCTX_DC      0x008       /* the engine's TQADrawContext *, which the tags go to */
#define TL_RCTX_DEPTH   0x104       /* getInt 1058's answer: code+0x8D84 on every call, code+0x1BEC at an attach */
#define TL_RCTX_WIDE    0x17C       /* the wide point and line fallback's mode cache: -1 sends its tags 5 and 8 again */
#define TL_RCTX_TCL     0x1A67      /* bit 0 of [20]'s answer (and gestalt 1005's bit 0 at the context's creation) */

/* code+0x8CD0's groups (rv_tclapply.c): Apple's memory read where it is, the tags to the handlers today's reach */
#define TL_RD8(a)       (*(const UInt8 *)(a))
#define TL_RD16(a)      (*(const UInt16 *)(a))
#define TL_RD32(a)      (*(const UInt32 *)(a))
#define TL_PTROK(a)     GlPtrOK((const void *)(a))
#define TL_I(t, v)      SetIntB((TQADrawContext *)d, (TQATagInt)(t), (unsigned long)(v))
#define TL_F(t, b)      SetFloatB((TQADrawContext *)d, (TQATagFloat)(t), TlBitsF(b))
#define TL_P(t, a)      SetPtr((TQADrawContext *)d, (TQATagPtr)(t), (const void *)(a))
#define TL_WIDE(r)      (*(long *)((r) + TL_RCTX_WIDE) = -1L)
#include "rv_tclapply.c"

#define kTlLog          24          /* [20]'s first calls logged whole */
#define kTlStates       256         /* the state log's distinct states, a process */
#define kTlStateDumps   64          /* of them dumped whole when first seen */
#define kTlEvery        1024UL      /* the state log's running line: every 1024 calls */

static struct {
    UInt32 calls, said, orA, orB, notGl, badRctx, badTexp;
    RvTlCount k;                            /* the groups and branches TlApply took */
    UInt32 refusedSaid, t2Said, tableSaid, badSaid;
    void *table[kGlEntries];                /* the OpenGL table with [20] TlE20 (rv_gl.c GlTableFor) */
    int tableMade;
    UInt32 ra;                              /* the gate: the return address of the getPtr being answered (GetPtr) */
    UInt32 code, gateSaid;                  /* the code start that passed; the refusals said */
    /* the state log, and its window (tclwin) */
    UInt32 sCalls, sHash, sChanges, sLast, sOver, sDumped, winSaid;
    UInt32 st[kTlStates];
    int sN;
    /* T2: [20]'s answers by TlScope's reason (kTlT2*), the calls whose dirtyA held nothing but 0x80000, the answers
     * logged (the first ones and each change), and the last answer's reason (read once t2Logged is not 0) */
    UInt32 t2Why[16], t2Only8, t2Logged;
    int t2Last;
} gTl;

static int TlWinOn(void);                   /* below: the state log's window (tclwin) */

/* the route: 0 today's, 1 the [20] route answering "no", 2 TCL on (T2: TlE20 answers by TlScope). Any other value is
 * the [20] route answering "no", said once */
static int TlModeNow(void)
{
    if (!gPrefTcl) return 0;
    if (gPrefTcl == 2) return 2;
    if (gPrefTcl != 1 && !gTl.t2Said) {
        gTl.t2Said = 1;
        LogF("T1: the prefs ask for tcl %lu, which is no route (0 today's, 1 the [20] route, 2 TCL on): the [20] route "
             "answering \"no\" (tcl 1) instead", (unsigned long)gPrefTcl);
    }
    return 1;
}

/* ---- T2's answer (TCL.md section 6): TCL when the state is in T2's scope. R200_3D's own conditions, as capture B's
 * stub models them (rv_tclcap.c TcE20): a point size over 1, a polygon mode other than fill, dirty bit 0x04000000;
 * plus "no" for what T2 does not draw: texture coordinate generation, GL_LIGHTING, a clip plane, a texture matrix
 * other than the identity (T3's), unit 0's GL_ADD while it has a texture (layout H has no TCL form: RvTclKeyOK), alpha
 * fog, and LINEAR fog with end = start (GL's formula divides by zero there: RvTclConsts). Each call is judged whole:
 * R200_3D keeps its last answer when dirtyA holds nothing but 0x80000, but T2's own conditions read more of the state
 * than R200_3D's, so the shortcut is not taken here (capture B never saw such a call: TCL.md section 10 item 6). Read
 * after TlApply, so the context's units and fog are this call's. The state block was checked readable (TlE20) ---- */
enum { kTlT2Tcl, kTlT2Rctx, kTlT2Point, kTlT2Poly, kTlT2Dirty, kTlT2Gen, kTlT2Light, kTlT2Ucp, kTlT2TexMat, kTlT2Add,
       kTlT2Fog, kTlT2N };
static const char *const kTlT2Why[kTlT2N] = { "TCL", "rctx or texParams not checked", "a point size over 1",
    "a polygon mode other than fill", "dirty bit 0x04000000", "texture coordinate generation", "GL_LIGHTING",
    "a clip plane", "a texture matrix not the identity", "unit 0's GL_ADD (no TCL form)",
    "alpha fog, or LINEAR fog with end = start" };

static int TlScope(const RvCtx *c, const UInt8 *s, UInt32 dA, int checked)
{
    const UInt8 *m;
    unsigned long op = 0;
    int i, rule = RV_GLC_MOD, fm;
    if (!checked) return kTlT2Rctx;
    if (GlF(s, TC_POINT_SIZE) > 1.0f) return kTlT2Point;
    if (*(const UInt32 *)(s + RV_GLS_OFS_PMODE_F) != RV_GL_FILL || *(const UInt32 *)(s + RV_GLS_OFS_PMODE_B) != RV_GL_FILL)
        return kTlT2Poly;
    if (dA & 0x04000000UL) return kTlT2Dirty;
    for (i = 0; i < 8; i++)
        if (s[TC_TEXGEN + 0x94 * (i >> 2) + (i & 3)]) return kTlT2Gen;
    if (s[TC_LIGHTING]) return kTlT2Light;
    for (i = 0; i < 6; i++)
        if (s[TC_UCP_ON + i]) return kTlT2Ucp;
    if (!(m = TcTop(s, TC_TEX0, 2)) || !TcIdent(m) || !(m = TcTop(s, TC_TEX1, 3)) || !TcIdent(m)) return kTlT2TexMat;
    if (TexValid(c->glu[0].tex, RV_TEX_MAGIC)) {
        (void)RvGlEnv(c->glu[0].env, c->glu[0].combine, c->glu[0].base, &op, &rule);
        if (rule == RV_GLC_ADD || (op & RV_TOP_HIGHLIGHT)) return kTlT2Add;
    }
    fm = GlTclFogM(c);
    if (fm < 0) return kTlT2Fog;
    if (fm == RV_TCL_FOG_LINEAR) {              /* (a range of 0, NaN or infinite: RvTclConsts would refuse each draw) */
        float range = c->fog.v[5] - c->fog.v[4];
        if (!(range != 0.0f) || (FBitsOf(range) & 0x7F800000UL) == 0x7F800000UL) return kTlT2Fog;
    }
    return kTlT2Tcl;
}

/* ---- the gate (TCL.md section 8): the [20] route for OpenGLRendererATI 1.3.5 alone, the renderer whose routine the
 * adapter reproduces (hosttest/tl_diff.py). 1.3.5 asks for the table in its context's set-up, by getPtr 1021 at
 * code+0x1DFC, so the return address the engine's getPtr sees (rv_main.c GetPtr keeps it in gTl.ra) is its code+0x1E00.
 * Before the table with [20] goes out, the code there is checked: first code+0x1DB0..0x1E04, the words beside the
 * return address (inside the caller's code, so readable whoever called), then, only when those are 1.3.5's, what the
 * route depends on: the dispatch function, code+0x5300, code+0x53B0, glrVendorUpdateHardwareState and the call glue.
 * They are FNV-1a hashes of the file's bytes, which tl_diff.py recomputes from the renderer and checks against these (a
 * PEF code section has no relocations, so its bytes in memory are the file's). Once a code start has passed, a getInt
 * 1021 (no return address) reads back the same table. Another caller or version gets today's table, said once a
 * reason ---- */
#define TL_RET_1021     0x1E00UL    /* 1.3.5's getPtr 1021 returns to code+0x1E00 */

static const struct { UInt32 lo, hi, fnv; } kTlCode[] = {
    { 0x01DB0UL, 0x01E04UL, 0x95748A86UL },     /* the context's set-up, to the call: checked first */
    { 0x03E20UL, 0x043B4UL, 0xCEC1A3D0UL },     /* the dispatch function */
    { 0x05300UL, 0x05384UL, 0x82CBE26EUL },     /* the polygon offset, which the route leaves out */
    { 0x053B0UL, 0x054FCUL, 0x4D514AE9UL },     /* the textures' validation */
    { 0x08CD0UL, 0x09D78UL, 0xEDBBC32BUL },     /* glrVendorUpdateHardwareState */
    { 0x61790UL, 0x617A4UL, 0xC38FE05AUL }      /* the call glue */
};
#define kTlCodeN ((int)(sizeof kTlCode / sizeof kTlCode[0]))

static UInt32 TlFnv(const UInt8 *p, UInt32 n)
{
    UInt32 h = 2166136261UL;
    while (n--) h = (h ^ *p++) * 16777619UL;
    return h;
}

/* 1 when the table with [20] may go to whoever asked: the caller of this getPtr 1021, or for a getInt 1021 (gTl.ra 0)
 * a code start that has passed already */
static int TlGateNow(const RvCtx *c)
{
    UInt32 ra = gTl.ra, code = ra - TL_RET_1021;
    int i = 0, why;
    if (!ra) {
        if (gTl.code) return 1;
        why = 0;
    } else if (gTl.code && code == gTl.code) {
        return 1;
    } else if (ra <= TL_RET_1021 || !GlPtrOK((const void *)code)) {
        why = 1;
    } else {
        for (; i < kTlCodeN; i++)
            if (TlFnv((const UInt8 *)(code + kTlCode[i].lo), kTlCode[i].hi - kTlCode[i].lo) != kTlCode[i].fnv) break;
        if (i == kTlCodeN) {
            gTl.code = code;
            LogF("ctx %lu: T1: the renderer's code at 0x%08lX is OpenGLRendererATI 1.3.5's (its getPtr 1021, which returns "
                 "to 0x%08lX, and the %d ranges the [20] route depends on): the [20] route", c ? (unsigned long)c->id : 0UL,
                 (unsigned long)code, (unsigned long)ra, kTlCodeN);
            return 1;
        }
        why = i ? 2 : 1;
    }
    if (!(gTl.gateSaid & (1UL << why))) {
        gTl.gateSaid |= 1UL << why;
        if (why == 0)
            LogF("ctx %lu: T1: the prefs ask for the [20] route, but the table was asked for by getInt 1021 before a "
                 "renderer's code passed the check: today's route", c ? (unsigned long)c->id : 0UL);
        else
            LogF("ctx %lu: T1: the prefs ask for the [20] route, but the getPtr 1021 returning to 0x%08lX is not "
                 "OpenGLRendererATI 1.3.5's (%s): today's route", c ? (unsigned long)c->id : 0UL, (unsigned long)ra,
                 why == 1 ? "the words at its call are not 1.3.5's" : "its call is 1.3.5's, but code it depends on is not");
    }
    return 0;
}

#define TL_W(p, o) (*(const UInt32 *)((const UInt8 *)(p) + (o)))
#define TL_L(p, o) (*(const long *)((const UInt8 *)(p) + (o)))

/* ---- [20](dc, dirty, state, texParams[2], rctx+0x158, dirty2): code+0x8CD0's tags, then "no TCL" ----
 * Before it trusts rctx = the fifth argument - 0x158, it checks that rctx+8 holds the dc it was given, rctx+0x178 the
 * state block, and texParams what the dispatch function put there from rctx+0x19A0 (code+0x40C0..0x4168). Timed as the
 * tag setters are (gHk.ours, gHk.setTB): it is the tags' time now */
static long TlE20(long dc, long dirtyA, long st, long texp, long b, long dirtyB, long r9, long r10, double f1)
{
    UInt32 t0 = RvTB(), dt, ran, dA = (UInt32)dirtyA;
    RvCtx *c = Ctx((const TQADrawContext *)dc);
    const UInt8 *s = (const UInt8 *)st;
    UInt8 *rctx = (UInt8 *)((UInt32)b - TL_RCTX_B);
    const UInt32 *tp = (const UInt32 *)texp;
    UInt32 want[2] = { 0, 0 };
    int rOK, tOK = 0, u, why = -1;
    long ans = 0;
    (void)r9;
    (void)r10;
    (void)f1;
    gGlCalls[20]++;
    gTl.calls++;
    gTl.orA |= dA;
    gTl.orB |= (UInt32)dirtyB;
    if (gPrefTclWin && TlWinOn())
        LogF("T1 W %lu [20] dirty 0x%08lX 0x%08lX", (unsigned long)gTl.sCalls, (unsigned long)dA,
             (unsigned long)dirtyB);
    if (!c || !c->gl || !GlPtrOK(s)) {          /* never seen: [20] is only in an OpenGL context's table */
        gTl.notGl++;
        if (gTl.badSaid++ < 8)
            LogF("T1 [20] call %lu: dc 0x%08lX is %s, the state 0x%08lX: nothing done", (unsigned long)gTl.calls,
                 (unsigned long)dc, !c ? "not a context of ours" : !c->gl ? "not an OpenGL context" : "ours",
                 (unsigned long)st);
        return 0;
    }
    if (LOUDWORK) WtArm(c, (UInt32)s);          /* run 5: the watch (rv_gl.c), from the first state seen (not armed
                                                 * by the window a bring-up opens, iBook run 23: it scans each frame
                                                 * after) */
    rOK = GlPtrOK(rctx) && TL_L(rctx, TL_RCTX_DC) == dc && *(const UInt8 *const *)(rctx + RV_GLS_STATE) == s;
    if (rOK) {
        for (u = 0; u < 2; u++) {
            UInt32 t = TL_W(rctx, TL_RCTX_TEX + 4 * u);
            want[u] = (dA & 0x20000UL) && !TL_W(rctx, TL_RCTX_TEX) ? 0 : t && GlPtrOK((const void *)t) ?
                      TL_W(t, TL_TEX_PARAMS) : 0;
        }
        tOK = GlPtrOK(tp) && tp[0] == want[0] && tp[1] == want[1];
    }
    if (!rOK) gTl.badRctx++;
    else if (!tOK) gTl.badTexp++;
    if ((!rOK || !tOK) && gTl.badSaid++ < 8)
        LogF("T1 [20] call %lu, ctx %lu: %s: the textures and the scissor are left out of this call", (unsigned long)gTl.calls,
             (unsigned long)c->id, !rOK ? "rctx (the fifth argument less 0x158) does not hold this dc and this state" :
             "texParams are not what rctx+0x19A0 gives");
    ran = TlApply((void *)dc, dA, (UInt32)s, rOK && tOK ? (UInt32)rctx : 0UL, &gTl.k);
    if (TlModeNow() == 2) {                     /* T2: TCL when the state is in its scope (TlScope) */
        why = TlScope(c, s, dA, rOK && tOK);
        ans = why == kTlT2Tcl;
        gTl.t2Why[why]++;
        if (!(dA & ~0x80000UL)) gTl.t2Only8++;
        if ((LOUD && (gTl.t2Logged < kTlLog || (why != gTl.t2Last && gTl.t2Logged < kTlLog + 48))) ||
            (gPrefTclSamp && gTl.t2Logged < 4000)) {    /* (T2's samples: every call, with its swap, to 4000) */
            gTl.t2Logged++;
            LogF("T2 [20] call %lu, ctx %lu, swap %lu: dirty 0x%08lX and 0x%08lX -> %ld (%s)%s; units 0x%08lX, "
                 "projective 0x%08lX", (unsigned long)gTl.calls, (unsigned long)c->id, (unsigned long)gTs.swap,
                 (unsigned long)dA, (unsigned long)dirtyB, ans, kTlT2Why[why],
                 gTl.t2Logged > 1 && why != gTl.t2Last ? ", a change" : "", (unsigned long)*(const UInt32 *)(s + TC_UNITS),
                 (unsigned long)*(const UInt32 *)(s + TC_PROJECTIVE));
        }
        gTl.t2Last = why;
    }
    if (LOUD && gTl.said < kTlLog) {
        gTl.said++;
        LogF("T1 [20] call %lu, ctx %lu: dirty 0x%08lX (0x%08lX with the ORs) and 0x%08lX; the state 0x%08lX; rctx "
             "0x%08lX (%s); texParams 0x%08lX 0x%08lX (%s); rctx+0x104 %ld, +0x17C %ld, +0x1A67 %u -> %ld",
             (unsigned long)gTl.calls, (unsigned long)c->id, (unsigned long)dA, (unsigned long)ran,
             (unsigned long)dirtyB, (unsigned long)st, (unsigned long)rctx, rOK ? "its +8 the dc, its +0x178 the state" :
             "NOT checked", GlPtrOK(tp) ? (unsigned long)tp[0] : 0UL, GlPtrOK(tp) ? (unsigned long)tp[1] : 0UL,
             tOK ? "as rctx+0x19A0 gives them" : "NOT checked", rOK ? TL_L(rctx, TL_RCTX_DEPTH) : 0L,
             rOK ? TL_L(rctx, TL_RCTX_WIDE) : 0L, rOK ? (unsigned)rctx[TL_RCTX_TCL] : 0U, ans);
    }
    dt = RvTB() - t0;
    gHk.ours += dt;
    gHk.setTB += dt;
    return ans;
}

/* ---- the state log ("tclstate 1"): a digest of what a GL call that draws, clears or presents reads of the engine's
 * state, at each such call, before it runs. Route-blind by construction: the cursor tag 34 sets (glUnit) is left out,
 * and a texture unit's record counts only when the call uses it: unit 0 at a textured entry (the even entries
 * [32]-[60] and [13], as GlDraw and GlVbDraw decide) with a texture, unit 1 when tag 33 has it on with a texture
 * (GlUnits). The [20] route sends 26 = NULL for an unused unit where today's leaves the last texture: neither is read.
 * Textures are named by their serial number (RvTex id), so two runs compare. With it, from the renderer's context, the
 * three words of Apple's the routes touch: rctx+0x104, +0x17C and +0x1A67 ---- */
#define TL_MIX(h, w) ((h) = ((h) ^ (UInt32)(w)) * 16777619UL)

static UInt32 TlTexId(const void *t)
{
    return TexValid(t, RV_TEX_MAGIC) ? ((const RvTex *)t)->id : t ? 0xFFFFFFFFUL : 0UL;
}

static int TlTextured(int n)
{
    return (n >= 31 && n <= 60 && !(n & 1)) || n == 13;
}

/* the digest; dump: also log every field it covers, as "T1 S #k" lines a run can be compared by field */
static UInt32 TlDigest(const RvCtx *c, int n, long rctx, int dump, int k)
{
    UInt32 h = 2166136261UL;
    int i, u, use[2], rOK = GlPtrOK((const void *)rctx);
    char line[600];
    int m;
    for (i = 0; i < kTagMax; i++) TL_MIX(h, c->si[i]);
    for (i = 0; i < kTagMax; i++) TL_MIX(h, TlFBitsOf(c->sf[i]));
    TL_MIX(h, c->fog.m);
    TL_MIX(h, c->fog.latch);
    for (i = 0; i < 8; i++) TL_MIX(h, TlFBitsOf(c->fog.v[i]));
    TL_MIX(h, TlFBitsOf(c->fog.slope));
    TL_MIX(h, TlFBitsOf(c->fog.kExp));
    TL_MIX(h, TlFBitsOf(c->fog.kExp2));
    TL_MIX(h, c->fog.rgb);
    TL_MIX(h, c->alphaOn);
    TL_MIX(h, c->noClear);
    TL_MIX(h, c->vsync);
    TL_MIX(h, c->pageFlip);
    TL_MIX(h, c->scale);
    for (i = 0; i < 4; i++) TL_MIX(h, c->dst[i]);
    TL_MIX(h, c->tag1027);
    TL_MIX(h, c->tag1000);
    TL_MIX(h, c->mtOn);
    TL_MIX(h, c->x2);
    TL_MIX(h, c->mtWrapSet);
    TL_MIX(h, c->mtOp);
    TL_MIX(h, c->mtMin);
    TL_MIX(h, c->mtMag);
    TL_MIX(h, c->mtBlendA);
    TL_MIX(h, c->mtWrapU);
    TL_MIX(h, c->mtWrapV);
    TL_MIX(h, TlFBitsOf(c->mtFactor));
    TL_MIX(h, TlTexId(c->mtTex));
    TL_MIX(h, TlTexId(c->tex));
    TL_MIX(h, c->glUnits);
    TL_MIX(h, c->glShade);
    TL_MIX(h, c->glBlendOn);
    TL_MIX(h, c->glFront);
    TL_MIX(h, c->glCull);
    TL_MIX(h, c->gl1040);
    TL_MIX(h, c->glDither);
    TL_MIX(h, c->glPolyOn);
    for (i = 0; i < 4; i++) TL_MIX(h, c->glPoly[i]);
    use[0] = TlTextured(n) && TexValid(c->glu[0].tex, RV_TEX_MAGIC);
    use[1] = c->glUnits >= 1 && TexValid(c->glu[1].tex, RV_TEX_MAGIC);
    for (u = 0; u < 2; u++) {
        TL_MIX(h, use[u]);
        if (!use[u]) continue;
        TL_MIX(h, TlTexId(c->glu[u].tex));
        TL_MIX(h, c->glu[u].env);
        TL_MIX(h, c->glu[u].combine);
        TL_MIX(h, c->glu[u].base);
        TL_MIX(h, c->glu[u].wrapS);
        TL_MIX(h, c->glu[u].wrapT);
        TL_MIX(h, c->glu[u].magF);
        TL_MIX(h, c->glu[u].minF);
        for (i = 0; i < 14; i++) TL_MIX(h, c->glu[u].cw[i]);
        TL_MIX(h, TlFBitsOf(c->glu[u].scale[0]));
        TL_MIX(h, TlFBitsOf(c->glu[u].scale[1]));
    }
    TL_MIX(h, rOK);
    if (rOK) {
        TL_MIX(h, TL_W(rctx, TL_RCTX_DEPTH));
        TL_MIX(h, TL_W(rctx, TL_RCTX_WIDE));
        TL_MIX(h, ((const UInt8 *)rctx)[TL_RCTX_TCL]);
    }
    if (!dump) return h;
    /* the dump: the int and float tag slots that are not 0, 24 a line, then the rest */
    for (u = 0; u < 2; u++)
        for (i = 0; i < kTagMax;) {
            int j = 0;
            m = RvFmt(line, (int)sizeof(line), "T1 S #%d %s:", k, u ? "sf" : "si");
            for (; i < kTagMax && j < 24; i++) {
                UInt32 v = u ? TlFBitsOf(c->sf[i]) : c->si[i];
                if (v) { m += RvFmt(line + m, (int)sizeof(line) - m, " %d=%08lX", i, (unsigned long)v); j++; }
            }
            if (j) LogF("%s", line);
        }
    LogF("T1 S #%d fog: m %lu latch %lu v %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX slope %08lX exp %08lX exp2 %08lX "
         "rgb %06lX; alphaOn %d noClear %d vsync %d flip %d scale %d dst %lu %lu %lu %lu; 1027 %lu 1000 %lu", k,
         (unsigned long)c->fog.m, (unsigned long)c->fog.latch, (unsigned long)TlFBitsOf(c->fog.v[0]),
         (unsigned long)TlFBitsOf(c->fog.v[1]), (unsigned long)TlFBitsOf(c->fog.v[2]),
         (unsigned long)TlFBitsOf(c->fog.v[3]), (unsigned long)TlFBitsOf(c->fog.v[4]),
         (unsigned long)TlFBitsOf(c->fog.v[5]), (unsigned long)TlFBitsOf(c->fog.v[6]),
         (unsigned long)TlFBitsOf(c->fog.v[7]), (unsigned long)TlFBitsOf(c->fog.slope),
         (unsigned long)TlFBitsOf(c->fog.kExp), (unsigned long)TlFBitsOf(c->fog.kExp2), (unsigned long)c->fog.rgb,
         c->alphaOn, c->noClear, c->vsync, c->pageFlip, c->scale, (unsigned long)c->dst[0], (unsigned long)c->dst[1],
         (unsigned long)c->dst[2], (unsigned long)c->dst[3], c->tag1027, c->tag1000);
    LogF("T1 S #%d gl: units %lu shade %d blend %d front 0x%lX cull 0x%lX 1040 %ld dither %d offset %d %08lX %08lX %08lX "
         "%08lX; tex %lu; unit 1 of RAVE: on %d op 0x%lX min 0x%lX mag 0x%lX blendA %lu wrap %lu %lu (%d) x2 %d factor "
         "%08lX tex %lu; rctx %s +0x104 %ld +0x17C %ld +0x1A67 %u", k, c->glUnits, c->glShade, c->glBlendOn, c->glFront,
         c->glCull, c->gl1040, c->glDither, c->glPolyOn, (unsigned long)c->glPoly[0], (unsigned long)c->glPoly[1],
         (unsigned long)c->glPoly[2], (unsigned long)c->glPoly[3], (unsigned long)TlTexId(c->tex), c->mtOn, c->mtOp,
         c->mtMin, c->mtMag, c->mtBlendA, c->mtWrapU, c->mtWrapV, c->mtWrapSet, c->x2,
         (unsigned long)TlFBitsOf(c->mtFactor), (unsigned long)TlTexId(c->mtTex), rOK ? "read:" : "not readable",
         rOK ? TL_L(rctx, TL_RCTX_DEPTH) : 0L, rOK ? TL_L(rctx, TL_RCTX_WIDE) : 0L,
         rOK ? (unsigned)((const UInt8 *)rctx)[TL_RCTX_TCL] : 0U);
    for (u = 0; u < 2; u++) {
        if (!use[u]) { LogF("T1 S #%d unit %d: not used by GL[%d]", k, u, n); continue; }
        m = RvFmt(line, (int)sizeof(line), "T1 S #%d unit %d: tex %lu env 0x%lX combine %lu base 0x%lX wrap 0x%lX 0x%lX "
                  "mag 0x%lX min 0x%lX scales %08lX %08lX cw", k, u, (unsigned long)TlTexId(c->glu[u].tex),
                  c->glu[u].env, c->glu[u].combine, c->glu[u].base, c->glu[u].wrapS, c->glu[u].wrapT, c->glu[u].magF,
                  c->glu[u].minF, (unsigned long)TlFBitsOf(c->glu[u].scale[0]),
                  (unsigned long)TlFBitsOf(c->glu[u].scale[1]));
        for (i = 0; i < 14; i++) m += RvFmt(line + m, (int)sizeof(line) - m, " %lX", c->glu[u].cw[i]);
        LogF("%s", line);
    }
    return h;
}

/* GL entry n's call, before it runs (rv_gl.c GlEntry): every call but [19] and [30], which neither draw nor clear */
static void TlState(int n, const RvCtx *c, long rctx)
{
    UInt32 dg;
    int i, isNew = 1;
    if (!c || !c->gl || n == 19 || n == 30) return;
    dg = TlDigest(c, n, rctx, 0, 0);
    gTl.sCalls++;
    TL_MIX(gTl.sHash, (UInt32)n);
    TL_MIX(gTl.sHash, dg);
    if (gTl.sCalls > 1 && dg != gTl.sLast) gTl.sChanges++;
    gTl.sLast = dg;
    for (i = 0; i < gTl.sN; i++)
        if (gTl.st[i] == dg) { isNew = 0; break; }
    if (isNew) {
        if (gTl.sN < kTlStates) gTl.st[gTl.sN++] = dg;
        else gTl.sOver++;
        if (gTl.sDumped < kTlStateDumps) {
            gTl.sDumped++;
            LogF("T1 S #%d: a new state %08lX at call %lu, GL[%d], ctx %lu", gTl.sN - 1, (unsigned long)dg,
                 (unsigned long)gTl.sCalls, n, (unsigned long)c->id);
            (void)TlDigest(c, n, rctx, 1, gTl.sN - 1);
        }
    }
    if (!(gTl.sCalls % kTlEvery))
        LogF("T1 S at call %lu: sequence %08lX, %lu change(s), %d distinct state(s) (%lu beyond the table)",
             (unsigned long)gTl.sCalls, (unsigned long)gTl.sHash, (unsigned long)gTl.sChanges, gTl.sN,
             (unsigned long)gTl.sOver);
}

/* ---- the state log's window ("tclwin <hex call>", gPrefTclWin, with "tclstate 1"): from that state-log call, for
 * kTlWin calls, a "T1 W <call>" line for every GL entry (its digest, as TlState took it, and its arguments; [30] with
 * what it granted), every tag the engine is sent (SetFloatB, SetIntB, SetPtr: the renderer's and the [20] route's
 * alike), every [20] call (TlE20) and every getInt 1058 (code+0x8CD0 asks it on each of its calls, so on today's route
 * it marks them). <call> is the number of state-log calls so far ---- */
#define kTlWin          2048UL

static int TlWinOn(void)
{
    if (!gPrefTclWin || gTl.sCalls < gPrefTclWin || gTl.sCalls >= gPrefTclWin + kTlWin) return 0;
    if (!gTl.winSaid) {
        gTl.winSaid = 1;
        LogF("T1 W: the window opens at state-log call %lu, for %lu calls: every GL entry, tag, [20] call and getInt "
             "1058, a line each", (unsigned long)gTl.sCalls, (unsigned long)kTlWin);
    }
    return 1;
}

/* kind: 'f' setFloat (the value's bits), 'i' setInt, 'p' setPtr (with the texture's serial number), 'g' getInt */
static void TlWinTag(int kind, unsigned long tag, unsigned long v)
{
    if (!TlWinOn()) return;
    if (kind == 'p')
        LogF("T1 W %lu p %lu 0x%08lX (tex %lu)", (unsigned long)gTl.sCalls, tag, v,
             GlPtrOK((const void *)v) ? (unsigned long)TlTexId((const void *)v) : 0UL);
    else
        LogF("T1 W %lu %c %lu 0x%08lX", (unsigned long)gTl.sCalls, kind, tag, v);
}

/* GL entry n (rv_gl.c GlEntry, after TlState): [30] with the grant and the count it left; the others with the digest
 * TlState took ([19], which TlState passes over, with the last call's) and r4-r10 */
static void TlWin(int n, long r4, long r5, long r6, long r7, long r8, long r9, long r10, long ret)
{
    if (!TlWinOn()) return;
    if (n == 30)
        LogF("T1 W %lu GL[30] format 0x%lX -> 0x%08lX, count %lu", (unsigned long)gTl.sCalls, r4, (unsigned long)ret,
             GlPtrOK((const void *)r5) ? (unsigned long)*(const UInt32 *)r5 : 0UL);
    else
        LogF("T1 W %lu GL[%d] %08lX: 0x%lX 0x%lX 0x%lX 0x%lX 0x%lX 0x%lX 0x%lX", (unsigned long)gTl.sCalls, n,
             (unsigned long)gTl.sLast, r4, r5, r6, r7, r8, r9, r10);
}

/* at a context's deletion (rv_gl.c GlCounts): the state log's line, and what [20] did this process */
static void TlLines(const RvCtx *c)
{
    char line[600];
    int m, i;
    if (gPrefTclState && gTl.sCalls)
        LogF("T1 S at ctx %lu's deletion, call %lu: sequence %08lX, %lu change(s), %d distinct state(s) (%lu beyond the "
             "table)", c ? (unsigned long)c->id : 0UL, (unsigned long)gTl.sCalls, (unsigned long)gTl.sHash,
             (unsigned long)gTl.sChanges, gTl.sN, (unsigned long)gTl.sOver);
    if (!gTl.calls) return;
    LogF("T1 [20], ctx %lu: %lu call(s), %lu answered TCL (T2); dirty words ORed 0x%08lX, second words 0x%08lX; %lu "
         "call(s) not from an OpenGL context, %lu with rctx not checked, %lu with texParams not matched, %lu group(s) "
         "left out", c ? (unsigned long)c->id : 0UL, (unsigned long)gTl.calls, (unsigned long)gTl.t2Why[kTlT2Tcl],
         (unsigned long)gTl.orA, (unsigned long)gTl.orB, (unsigned long)gTl.notGl, (unsigned long)gTl.badRctx,
         (unsigned long)gTl.badTexp, (unsigned long)gTl.k.skipped);
    if (gTl.t2Logged) {                         /* T2: every reason with its count */
        m = RvFmt(line, (int)sizeof(line), "T2 [20] answers (%lu call(s) with nothing in dirtyA but 0x80000):",
                  (unsigned long)gTl.t2Only8);
        for (i = 0; i < kTlT2N; i++)
            m += RvFmt(line + m, (int)sizeof(line) - m, " %s %lu%s", kTlT2Why[i], (unsigned long)gTl.t2Why[i],
                       i < kTlT2N - 1 ? "," : "");
        LogF("%s", line);
    }
    m = RvFmt(line, (int)sizeof(line), "T1 [20] groups run:");
    for (i = 0; i < TL_G_N; i++)
        m += RvFmt(line + m, (int)sizeof(line) - m, " 0x%lX %lu%s", (unsigned long)kTlGroupBit[i],
                   (unsigned long)gTl.k.ran[i], i < TL_G_N - 1 ? "," : "");
    m += RvFmt(line + m, (int)sizeof(line) - m, "; depth funcs seen 0x%02lX (bit f: GL 0x200 + f)",
               (unsigned long)gTl.k.depthFns);
    LogF("%s", line);
    m = RvFmt(line, (int)sizeof(line), "T1 [20] branches:");
    for (i = 0; i < TL_B_N; i++) {              /* (a new line past 400 characters: LogF's line holds 720) */
        if (m > 400) {
            LogF("%s", line);
            m = RvFmt(line, (int)sizeof(line), "T1 [20] branches, continued:");
        }
        m += RvFmt(line + m, (int)sizeof(line) - m, " %s %lu%s", kTlBranch[i], (unsigned long)gTl.k.br[i],
                   i < TL_B_N - 1 ? "," : "");
    }
    LogF("%s", line);
}
