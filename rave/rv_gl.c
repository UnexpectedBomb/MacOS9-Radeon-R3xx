/* rv_gl.c -- phase 2 (OPENGL.md): the OpenGL side of ATI's private interface. Included by rv_main.c, whose statics it
 * uses (LogF, TRACE, Ctx, F1000, S, gInfo, the batch, Prepare, the frames and the swap).
 *
 * With RV_F_GL in the prefs the engine answers what ATI's OpenGL renderer (OpenGLRendererATI 1.3.5) needs before it
 * picks an engine: BoundToDevice, gestalts 1001, 1002 and 1005, and ATI's texture types (GlGestalt). getPtr 1021 then
 * hands it GlTable, whose [16] and [20] are NULL: the renderer recreates textures, and sends all its GL state as tags
 * (OPENGL.md "The route"). Every entry logs its first calls with their vertices. TCL's phase T0 (rv_tclcap.c, the
 * prefs' tclcap line) adds its captures; only its capture B, in a dry run, puts a stub at [20].
 *
 * P2b (OPENGL.md "P2b as designed"): a context whose setInt 1050 is 1 is a GL context. The frames [23]-[29] and the
 * filled primitives [47]-[60] draw for real; the unit tags are kept per unit; face culling, flat shading and the
 * scissor are the engine's. [30] hands out vertex buffers only under P2a's capture (RV_F_GLCAP, which also traces every
 * call); otherwise it refuses, and Apple's engine sends locked arrays through the immediate entries. Points, lines,
 * the polygon modes, the vertex-buffer draws and the pixel entries only log (P2c, P2d).
 *
 * The argument shapes were read in the callers' code and in R200_3D's own (my notes on ATI's private interface: "caller
 * note" for the OpenGL side, "engine note" for R200_3D, in the comments below). Each entry is declared with eight
 * integer registers and one double: under the PowerPC calling convention it then reads r3-r10 and f1 whatever the
 * caller's shape, since a call's first floating-point argument is always in f1. */

#define kGlEntries    80                        /* GlTable's size, as gAtiTable's (the renderer reads [0]-[60]) */
#define kGlShow       4                         /* calls of each entry logged whole: registers and vertices */
#define kGlShowTri    48                        /* GL_TRIANGLES ([47]/[48]): every scene of R3xx GL Test's that draws them */
#define kGlTraceLines 20000UL                   /* the capture's trace (RV_F_GLCAP): every call from a context's creation.
                                                 * 20,000 since P2d's step 0: P2a's 40,000 took 2.7 MB of Quake III's log,
                                                 * so a game's run and its summary at quit could pass the 5 MiB cap */
#define kGlVbBytes    (256UL * 1024UL)          /* [30]'s buffer: R200_3D's size (engine note section 2) */
#define kGlVbRecs     1024                      /* P2d step 0: every grant between the capture buffer's wraps */

static UInt32 gGlCalls[kGlEntries], gGlShown[kGlEntries], gGlEngCalls[9];
static UInt8 *gGlVb = NULL;                     /* [30]'s buffer: RAM, handed out from its start again when full */
static UInt32 gGlVbUsed = 0;
typedef struct { UInt32 at, end, fmt, stride; } RvGlVbRec;
static RvGlVbRec gGlVbRec[kGlVbRecs];           /* what [30] handed out, so [31]/[32] know a buffer's format */
static int gGlVbRecN = 0;
static UInt32 gGlEng7 = 0xFFFFFFFFUL;           /* what gestalt 1002 [7] answered in this process (all ones: not asked);
                                                 * bit 2: Apple's engine writes the buffers in the Radeon's order (P2d) */

/* P2d's vertex buffers (their code: "P2d" below GlDraw) */
/* HOSTTEST-BEGIN vbdefs */
#define kVbRegion     (2UL << 20)               /* the process's region (R200_3D keeps 18 x 256 KB) */
#define kVbTestBytes  8192UL                    /* its last 8 KB: the self-test's vertices, then its target */
#define kVbGrantsMax  1024                      /* grant records: a full table drops its oldest */
#define kVbMaxGrant   (256UL * 1024UL)          /* R200_3D's limit, 0x10000 dwords (engine note section 1) */
#define kVbRbVerts    384                       /* the read-back path's chunk: 128 triangles of 128-byte vertices */
typedef struct { UInt32 at, end, stride, fmt, idle, drawn, top, tcl; } RvVbGrant;  /* [at, end): region offsets (end
                                                 * 0: given up); stride in bytes; idle: gRvIdleCount at its last draw; top:
                                                 * the end of the space its draws may read, end or past P2e.2's fresh
                                                 * copies (GlVbSpill); tcl (T2): the renderer's TCL bit was set at the
                                                 * request, so Apple's engine writes the TCL layout (RvTclStride) */
/* HOSTTEST-END vbdefs */
static UInt32 gVbOff = 0;                       /* the region's arena offset (0: none yet) */
static UInt8 *gVbCpu = NULL;                    /* its CPU address (aperture 0) */
static UInt8 *gVbRam = NULL;                    /* P2e: 2 MB of temporary memory mirroring the region offset for offset,
                                                 * its start on 32 bytes; NULL: the grants are VRAM (P2d's) */
static Handle gVbRamH = NULL;                   /* its handle, locked; freed with the process (tracked temporary
                                                 * memory, as gVbRbH) */
static UInt8 *gVbApp = NULL;                    /* what [30] hands Apple's engine: gVbRam, else gVbCpu */
static UInt8 *gVbUsed = NULL;                   /* P2e.1: the copy's map with gVbRam, a bit for each 4 bytes of the region
                                                 * (RvVbMarkNew): the bit at a vertex's first word set once a draw has
                                                 * used it, so copied it; cleared over each grant's space when it is
                                                 * handed out. 64 KB of temporary memory, freed with the process */
static Handle gVbUsedH = NULL;
static UInt8 *gVbRef = NULL;                    /* P2e's check, dry runs only: a bit for each 4 bytes of the region, set
                                                 * once a draw has referenced the vertex that starts there, cleared at
                                                 * each grant (temporary memory, freed with the process) */
static Handle gVbRefH = NULL;
static UInt8 *gVbShadow = NULL;                 /* with it: each referenced vertex as the last draw that used it found
                                                 * it, offset for offset with the region */
static Handle gVbShadowH = NULL;
static double gVbCopyTicks = 0.0;               /* P2e: the copies' time this process, in timebase ticks */
static UInt32 gVbCostSink = 0;                  /* the instrument's loads, kept so no compiler drops them */
static UInt32 gVbTop = 0, gVbFrameBytes = 0;    /* the next grant's offset; bytes granted since the last swap */
static RvVbGrant gVbG[kVbGrantsMax];            /* the grants in grant order, a ring: gVbHead the oldest */
static int gVbHead = 0, gVbN = 0;
static UInt32 gVbWalk = 1, gVbWalkChk = 0;      /* P2e.2's walk, this process (the prefs' vbwalk, read with the region):
                                                 * 0 every record, as built through 6b4be7a; else the short walk, and
                                                 * gVbWalkChk its check in a dry run (vbwalk 2) */
static double gVbWalkRead = 0.0;                /* the records its walks read, this process */
static int gVbTestImm = 0;                      /* T2's immediate path has asked for the self-test, this process (run
                                                 * 32): once, as the region it needs may have no room */
static int gVbTestNoRing = 0;                   /* ... and has said that without the ring it cannot, this process */
static UInt8 *gVbRb = NULL;                     /* the read-back path's 128-byte vertices, at its first use: temporary
                                                 * memory only, locked (DeferBlock's rule inside a draw call) */
static Handle gVbRbH = NULL;
static struct {
    UInt32 grants, refused, kb, bytes, usedKb, usedBytes, turns, waits, drops, draws, indices, packets, lists, stale,
           beyond, notFill, fog, lines, rbAdd, rbRing, rbTest, unit1Fmt2, frameMax, older, negBase, trimmed;
    UInt32 copies, copyKb, copyBytes, chkDraws, chkRefs, chkDiff;     /* P2e: the copies; the dry run's check */
    UInt32 copyVerts, copyDraws;                /* P2e.1: the vertices copied, and the draws that copied any */
    UInt32 spills, spillDraws, spillKb, spillBytes, rbSpill;    /* P2e.2: the references drawn from fresh copies, the
                                                 * draws with any, their bytes; the draws sent by the read-back path for
                                                 * want of room */
    UInt32 tclGrants, tclDraws, tclFog, tclRb, tclRefused;      /* T2: grants and draws in the TCL layout; of the draws,
                                                 * fogged ones (by the program), ones sent by the read-back path, ones
                                                 * Prepare or the constants refused */
    UInt32 walks, walkMax, recMax, gaveUp, left;    /* P2e.2's walk (GlVbReclaim): its calls, the most records one read,
                                                 * the most records the table held, the records given up, of them at
                                                 * the turns (GlVbRoom) */
    UInt32 chkWalks, chkMiss, chkTop, chkOrder; /* its dry run's check (vbwalk 2, GlVbWalkCheck): the calls checked, the
                                                 * records the walk as built would have given up too, the calls whose
                                                 * space did not start at the ring's top, the calls that found the
                                                 * table out of the ring's order */
} gVb;
/* T2 (TCL.md section 6): the immediate path's TCL draws, this process (GlDraw; the buffer draws' are gVb's) */
static struct {
    UInt32 draws, fog, two, hw, clip, refused, noState, logged;
} gTcl;
/* T2's samples ("tclsamp N": GlTsDraw, below): the swaps so far ([29], this process), the draws seen since the last,
 * the draws sampled, and whether the cap was said */
#define kTsMax 4096                             /* draws sampled, a process */
static struct { UInt32 swap, k, n, full; } gTs;
static void GlVbLine(const RvCtx *c);
static RvVbGrant *GlVbGrantOf(UInt32 vb);
static void *DeferBlock(UInt32 bytes, Handle *h, int atCreate);     /* rv_main.c */
static void DeferBlockFree(void *p, Handle h);                      /* rv_main.c */

/* P2g (OPENGL.md "P2g as designed"; its code: "P2g" at the end of this file). The stub and trampoline are rv_pure.c's
 * RvHkCode, gHk (rv_main.c) the words they read. One block of temporary memory, locked, holds the code, the shadow
 * stack, a record for each timed transition vector (its TOC while timed: the RvHkG, its index, its own code and TOC),
 * and the process's totals; it goes with the process */
#define kHkFns        512                       /* OpenGLLibrary 1.2.5 exports 473 transition vectors */
#define kHkStack      16                        /* the shadow stack's frames (GL calls nest two or three deep) */
#define kHkName       28                        /* a function's name, cut there, for the deletion's table */
#define kHkBins       12                        /* a count's bins: 0-1, 2-3, 4-7, ..., 2048 and over */
typedef struct { UInt32 g, index, code, toc; } RvHkRec;                     /* RV_HK_REC_* */
typedef struct { UInt32 lr, rec, t0, a2, a3, seq, ours, t1; } RvHkFrame;    /* the stub's frame (RV_HK_FRAME bytes) */
typedef struct { double tb, ours; UInt32 calls, nested; } RvHkFn;
typedef struct {
    UInt32    code[64];                         /* RvHkCode's RV_HK_WORDS: the stub, then the trampoline */
    RvHkFrame stack[kHkStack];
    RvHkRec   rec[kHkFns];
    UInt32   *tv[kHkFns];                       /* each timed transition vector */
    RvHkFn    fn[kHkFns];                       /* the process's totals by function (time base ticks; nested calls apart) */
    UInt8     kind[kHkFns], cat[kHkFns];        /* RV_HK_K_*, RV_HK_CAT_* */
    char      name[kHkFns][kHkName];
    UInt32    where[kGlEntries][RV_HK_KINDS + 1];   /* the engine's table entries by the GL call they came in */
    UInt32    n, exports, tvs, skipped, symErr, built;  /* timed; the library's exports; its gl/agl TVectors; not timed;
                                                 * GetIndSymbol's errors; the code written */
} RvHkBlock;
RV_ASSERT(hk1, sizeof(RvHkFrame) == RV_HK_FRAME && offsetof(RvHkRec, g) == RV_HK_REC_G &&
               offsetof(RvHkRec, index) == RV_HK_REC_INDEX && offsetof(RvHkRec, code) == RV_HK_REC_CODE &&
               offsetof(RvHkRec, toc) == RV_HK_REC_TOC && RV_HK_WORDS <= 64 && RV_HK_TRAMP_AT < RV_HK_WORDS);
static RvHkBlock *gHkB = NULL;
static Handle gHkH = NULL;
static UInt32 gHkLastLock = 0;                  /* the last lock's count, for its unlock's bin */
typedef struct { UInt32 calls, tb, ours; } RvHkKindSec;
typedef struct { UInt32 calls, apple, ours, sum; } RvHkBin;
static struct {                                 /* since the last P2g line (HkSecondLines), in time base ticks */
    UInt32 lineTB, oursLine, setLine, edgeLast; /* that line's time, gHk.ours and gHk.setTB then; the last edge's time */
    UInt32 frames, wallIn, wallOut;             /* frames ended; the time inside frames and between them */
    UInt32 glIn, glOut, oursIn, oursOut;        /* the outermost GL calls' time, and ours inside them */
    UInt32 calls, nested, edgeCalls, multiEdge, selfTB, deepest, grantsIn, grantsOut;
    RvHkKindSec k[RV_HK_KINDS];
    RvHkBin bin[RV_HK_CATS][kHkBins];
} gHkSec;
static void HkInstall(RvCtx *c);
static void HkWhere(int n);
static void HkEdge(UInt32 tb, int open);

/* P2e.1's stale vertices traced (OPENGL.md "P2e.1's stale vertices, traced"): the prefs line "vbtrace 1", in a dry run
 * whose check has its map and shadow (gVbRef, gVbShadow). Each draw the check sees gets a serial and a record in a ring:
 * the GL call it came in by P2g's shadow stack ("gltime 1" too; else none): that call's function, its time base at
 * entry, which names the call, and its second argument; the lock then (P2g's glLockArraysEXT and glUnlockArraysEXT);
 * the GL calls returned so far, by P2g's kinds. Each referenced vertex keeps the serial of the draw that last used it.
 * A reference to a vertex rewritten since that draw, and a vertex written over after its last draw (at its grant's
 * end), is then sorted by the two draws' GL calls, the calls returned between them, the lock, the vertex's index
 * against the lock's count, the words that changed and the window's edges (GlVbTrSort). Temporary memory, with the
 * process; dry runs only, so nothing here runs on a card */
#define kVbTrRing     4096                      /* the draws a record is kept for */
#define kVbTrShow     12                        /* the events of each sort logged whole */
typedef struct {
    UInt32 serial, t0, j, a2, lockSeq, lockCnt, locked, cnt, mn, mx, newv, at, mode, stride;
    long bias;
    UInt32 done[RV_HK_KINDS + 1];               /* the GL calls returned before this draw, by P2g's kind */
} RvVbTrDraw;
typedef struct {
    UInt32 slot[kVbRegion / 4];                 /* the serial of the draw that last used the vertex starting there */
    RvVbTrDraw ring[kVbTrRing];
    UInt32 serial, lockSeq, lockCnt, locked;    /* the draws so far; the locks so far, the last one's count, one held */
    UInt32 done[RV_HK_KINDS + 1];               /* the GL calls returned so far, by kind (HkAcct) */
    /* by sort, [0] the references rewritten since their last draw, [1] the vertices written over at their grant's end */
    UInt32 n[2], old[2], cls[2][2][3][3], dd[2][4], dl[2][3], edge[2][4], z0[2][2], z1[2][2], cnt[2][2][5],
           bias[2][4], sameIdx[2], mask[2][1024], fn[2][2][kHkFns + 1], streams;
    /* what the stale copies draw (GlVbTrArea): the draws and triangles with a vertex the copy holds otherwise than
     * Apple's engine left it, their areas in pixels as the copies draw them and as Apple's engine meant them, the
     * largest, and by frame (P2g's edges: "gltime 1") */
    UInt32 aDraws, aTris, aFrames, aSeq;
    double aOld, aNew, aFrame, aFrameMax;
    float aMax;
    /* and by the draw's sort, [0] every stale reference rewritten in the same GL call as its last draw (the clipper's
     * slots reused), [1] any other (another call, or a difference carried): with the pixels covered by one of the two
     * triangles but not both, whose overlap may still differ in texture or colour; curSame and curOther count the
     * draw's references as GlVbTrSort sorts them */
    UInt32 xDraws[2], xTris[2], xBin[2][4], xBad, curSame, curOther;
    double xOld[2], xNew[2], xDiff[2], xFrame, xFrameMax;
    float xMax[2];
} RvVbTrace;
static RvVbTrace *gVbTr = NULL;
static Handle gVbTrH = NULL;

/* P2g's accounting tells the trace each GL call that returns (HkAcct; arithmetic only) */
static void GlVbTrCall(const RvHkBlock *B, UInt32 j, const RvHkFrame *f)
{
    RvVbTrace *T = gVbTr;
    T->done[B->kind[j] < RV_HK_KINDS ? B->kind[j] : RV_HK_KINDS]++;
    if (B->cat[j] == RV_HK_CAT_LOCK) {
        T->lockSeq++;
        T->lockCnt = f->a2;
        T->locked = 1;
    } else if (B->cat[j] == RV_HK_CAT_UNLOCK) {
        T->locked = 0;
    }
}

/* the R200 compact vertex formats (caller note 4.3; engine note section 2): bytes a vertex, 0 for any other code.
 * Bit 31 is gestalt 1002 [7]'s bit 2, which this engine never sets */
static UInt32 GlVbStride(UInt32 fmt)
{
    switch (fmt & 0x7FFFFFFFUL) {
    case 1: return 40;                          /* XYZ, 1/w, ARGB, s0 t0, s1 t1 q1 */
    case 2: return 28;                          /* XYZ, 1/w, ARGB, s0 t0 */
    case 3: return 20;                          /* XYZ, 1/w, ARGB */
    case 4: return 44;                          /* 1 + specular and fog */
    case 5: return 32;                          /* 2 + specular and fog */
    case 6: return 24;                          /* 3 + specular and fog */
    }
    return 0;
}

static Boolean GlPtrOK(const void *p)
{
    UInt32 a = (UInt32)p;
    return a >= 0x1000UL && !(a & 3);
}

/* the renderer's context: its +8 holds the TQADrawContext* (caller note 4.3) */
static RvCtx *GlCtxOf(long rctx)
{
    if (!GlPtrOK((const void *)rctx)) return NULL;
    return Ctx(*(TQADrawContext * const *)(rctx + 8));
}

/* raw words, eight to a line: glcap.py decodes them (native big-endian floats, as P2a found) */
static void GlWords(const char *what, const void *p, UInt32 words)
{
    const UInt32 *w = (const UInt32 *)p;
    UInt32 i, k;
    if (!GlPtrOK(p)) { LogF("    %s: at 0x%08lX, not read", what, (unsigned long)p); return; }
    for (i = 0; i < words; i += 8) {
        char line[160];
        int n = RvFmt(line, (int)sizeof(line), "    %s +0x%02lX:", what, (unsigned long)(i * 4));
        for (k = i; k < words && k < i + 8; k++) n += RvFmt(line + n, (int)sizeof(line) - n, " %08lX", (unsigned long)w[k]);
        LogF("%s", line);
    }
}

static void GlV128(int i, const void *v)        /* one 128-byte GL vertex */
{
    char what[24];
    (void)RvFmt(what, (int)sizeof(what), "GLv %d", i);
    GlWords(what, v, 32);
}

/* [30]'s record of the buffer an address is in: its format and stride */
static const RvGlVbRec *GlVbFind(long p)
{
    int i;
    for (i = gGlVbRecN - 1; i >= 0; i--)
        if ((UInt32)p >= gGlVbRec[i].at && (UInt32)p < gGlVbRec[i].end) return &gGlVbRec[i];
    return NULL;
}

/* a buffer's vertices in the first calls' trace: the capture's records, else P2d's and P2e's grants (a grant in VRAM
 * is read uncached: slow, but the trace shows only an entry's first calls) */
static void GlVbDump(long vb, long first, int n)
{
    const RvGlVbRec *r = GlVbFind(vb);
    const RvVbGrant *g = r ? NULL : GlVbGrantOf((UInt32)vb);
    UInt32 fmt = r ? r->fmt : g ? g->fmt : 0, stride = r ? r->stride : g ? g->stride : 0;
    int i;
    if (!stride) { LogF("    vertex buffer 0x%08lX: not one [30] handed out", (unsigned long)vb); return; }
    for (i = 0; i < n; i++) {
        char what[32];
        (void)RvFmt(what, (int)sizeof(what), "vb[%ld] fmt %lu", first + i, (unsigned long)fmt);
        GlWords(what, (const UInt8 *)vb + (first + i) * (long)stride, stride / 4);
    }
}

/* [30](rctx, format, UInt32 *count): space for *count vertices of the format, *count set to what fits. Formats 1-3
 * only: R200_3D without TCL refuses 4-6 and the TCL formats (OPENGL.md "The route"). The capture's only (RV_F_GLCAP) */
static long GlVbAlloc(long fmt, UInt32 *count, Boolean show)
{
    UInt32 stride = GlVbStride((UInt32)fmt), want = GlPtrOK(count) ? *count : 0, n, bytes;
    long p;
    if (!stride || ((UInt32)fmt & 0x7FFFFFFFUL) > 3 || !want) {
        if (show) LogF("    [30] format %lu, %lu vertices: refused (%s)", (unsigned long)fmt, (unsigned long)want,
                       !stride ? "not a format" : !want ? "no count" : "4-6 need TCL");
        if (GlPtrOK(count)) *count = 0;
        return 0;
    }
    if (!gGlVb) gGlVb = (UInt8 *)NewPtrClear((Size)kGlVbBytes);
    if (!gGlVb) { if (show) LogF("    [30]: no memory for the buffer"); *count = 0; return 0; }
    n = want;
    if (n * stride > kGlVbBytes) n = kGlVbBytes / stride;
    bytes = n * stride;
    if (gGlVbUsed + bytes > kGlVbBytes) { gGlVbUsed = 0; gGlVbRecN = 0; }     /* from the start again */
    p = (long)(gGlVb + gGlVbUsed);
    gGlVbUsed += (bytes + 31) & ~31UL;
    if (gGlVbRecN < kGlVbRecs) {
        gGlVbRec[gGlVbRecN].at = (UInt32)p;
        gGlVbRec[gGlVbRecN].end = (UInt32)p + bytes;
        gGlVbRec[gGlVbRecN].fmt = (UInt32)fmt;
        gGlVbRec[gGlVbRecN].stride = stride;
        gGlVbRecN++;
    }
    *count = n;
    if (show) LogF("    [30] format %lu (%lu bytes a vertex), %lu asked, %lu given at 0x%08lX", (unsigned long)fmt,
                   (unsigned long)stride, (unsigned long)want, (unsigned long)n, (unsigned long)p);
    return p;
}

/* P2d step 0 (OPENGL.md "P2d as designed"): under the capture, every reference of every [12], [13], [31] and [32] call
 * read from its buffer, the vertex's position both ways. Apple's engine writes a buffer in one byte order: a position
 * is plausible in an order when x and y read in it lie within +-100000, z in [-1, 2] and 1/w in (1e-12, 1e8), none of
 * them a nonzero magnitude below 1e-30 (a byte-swapped float is mostly a denormal: the first runs counted those as
 * plausible); NaN fails each test. RvVertexOK's range (the rasterizer's) is judged in the big-endian reading where that
 * is plausible, else in the little-endian one. Counted for the process with the grants' sizes (per frame between
 * [29]s) and what [19] reports; its first anomalies and the first draws' first vertex logged both ways */
typedef struct {
    UInt32 draws, refs, be, le, both, neither, outside, beyond, noBuf, notStart, badIdx, shown, notes;
    UInt32 fmt[5];                              /* [30]'s calls by format: 1, 2, 3, 4-6, other */
    UInt32 grantB, grantMax, frameB, frameMax, frames, usedB, usedUnknown;
} RvGlVbStats;
static RvGlVbStats gGlVbSt;
#define kGlVbNotes 24

static float GlRdF(const UInt8 *p, int swap)
{
    union { UInt32 u; float f; } v;
    UInt32 w = *(const UInt32 *)p;
    v.u = swap ? (w >> 24) | ((w >> 8) & 0xFF00UL) | ((w << 8) & 0xFF0000UL) | (w << 24) : w;
    return v.f;
}

static int GlFIn(float v, float lo, float hi)
{
    return v >= lo && v <= hi && (v == 0.0f || v > 1e-30f || v < -1e-30f);
}

static int GlPosPlausible(const UInt8 *p, int swap)
{
    float x = GlRdF(p, swap), y = GlRdF(p + 4, swap), z = GlRdF(p + 8, swap), iw = GlRdF(p + 12, swap);
    return GlFIn(x, -1e5f, 1e5f) && GlFIn(y, -1e5f, 1e5f) && GlFIn(z, -1.0f, 2.0f) && iw > 1e-12f && iw < 1e8f;
}

/* the grants' sizes ([30] given), a frame's at each [29], and [19]'s count in bytes by its grant's stride */
static void GlVbSizes(int n, long r4, long r5, long ret)
{
    if (n == 30 && ret && GlPtrOK((void *)r5)) {
        const RvGlVbRec *r = GlVbFind(ret);
        UInt32 b = r ? r->end - r->at : 0;
        gGlVbSt.grantB += b;
        gGlVbSt.frameB += b;
        if (b > gGlVbSt.grantMax) gGlVbSt.grantMax = b;
    } else if (n == 19) {
        const RvGlVbRec *r = GlVbFind(r4);
        if (r && r5 >= 0 && (UInt32)r5 <= (r->end - r->at) / r->stride) gGlVbSt.usedB += (UInt32)r5 * r->stride;
        else gGlVbSt.usedUnknown++;
    } else if (n == 29) {
        if (gGlVbSt.frameB > gGlVbSt.frameMax) gGlVbSt.frameMax = gGlVbSt.frameB;
        gGlVbSt.frameB = 0;
        gGlVbSt.frames++;
    }
}

/* one vertex as each order reads it, and its words */
static void GlVbBoth(const char *what, const UInt8 *p, UInt32 stride)
{
    LogF("    %s: big-endian %ld %ld %ld %ld, little-endian %ld %ld %ld %ld (x, y, z, 1/w, in 1/1000)", what,
         F1000(GlRdF(p, 0)), F1000(GlRdF(p + 4, 0)), F1000(GlRdF(p + 8, 0)), F1000(GlRdF(p + 12, 0)),
         F1000(GlRdF(p, 1)), F1000(GlRdF(p + 4, 1)), F1000(GlRdF(p + 8, 1)), F1000(GlRdF(p + 12, 1)));
    GlWords(what, p, stride / 4);
}

static void GlVbFmtCount(long fmt)
{
    UInt32 f = (UInt32)fmt & 0x7FFFFFFFUL;
    gGlVbSt.fmt[f >= 1 && f <= 3 ? f - 1 : f >= 4 && f <= 6 ? 3 : 4]++;
}

/* (dc, vb, indices, type, bias, count, prim) for 12 and 13; (rctx, vb, -, prim, bias, count, type, indices) for 31, 32 */
static void GlVbCheck(int n, long r4, long r5, long r6, long r7, long r8, long r9, long r10)
{
    long vb = r4, idx = n < 30 ? r5 : r10, type = n < 30 ? r6 : r9, bias = r7, cnt = r8, i;
    const RvGlVbRec *r = GlVbFind(vb);
    UInt32 sz = type == 0x1405 ? 4UL : type == 0x1403 ? 2UL : 1UL, nv;
    char what[64];
    gGlVbSt.draws++;
    if (!r) {
        gGlVbSt.noBuf++;
        if (gGlVbSt.notes++ < kGlVbNotes)
            LogF("    step 0: GL[%d]'s buffer 0x%08lX is no grant of [30]'s", n, (unsigned long)vb);
        return;
    }
    if ((UInt32)vb != r->at) {
        gGlVbSt.notStart++;
        if (gGlVbSt.notes++ < kGlVbNotes)
            LogF("    step 0: GL[%d]'s buffer 0x%08lX is inside the grant at 0x%08lX, not its start", n,
                 (unsigned long)vb, (unsigned long)r->at);
    }
    if ((UInt32)idx < 0x1000UL || ((UInt32)idx & (sz - 1)) || cnt <= 0 || cnt > 0x40000L) {
        gGlVbSt.badIdx++;
        if (gGlVbSt.notes++ < kGlVbNotes)
            LogF("    step 0: GL[%d]'s index list not read (at 0x%08lX, type 0x%lX, count %ld)", n, (unsigned long)idx,
                 (unsigned long)type, cnt);
        return;
    }
    nv = (r->end - (UInt32)vb) / r->stride;
    for (i = 0; i < cnt; i++) {
        long k = (sz == 4 ? (long)((const UInt32 *)idx)[i] : sz == 2 ? (long)((const UInt16 *)idx)[i] :
                  (long)((const UInt8 *)idx)[i]) - bias;
        const UInt8 *p;
        int be, le;
        gGlVbSt.refs++;
        if (k < 0 || (UInt32)k >= nv) {
            gGlVbSt.beyond++;
            if (gGlVbSt.notes++ < kGlVbNotes)
                LogF("    step 0: GL[%d]'s index %ld (bias %ld) is beyond its grant's %lu vertices", n, k + bias, bias,
                     (unsigned long)nv);
            continue;
        }
        p = (const UInt8 *)vb + k * (long)r->stride;
        be = GlPosPlausible(p, 0);
        le = GlPosPlausible(p, 1);
        if (i == 0 && gGlVbSt.shown < 6) {
            gGlVbSt.shown++;
            (void)RvFmt(what, (int)sizeof(what), "step 0: GL[%d] vb[%ld] fmt %lu", n, k, (unsigned long)r->fmt);
            GlVbBoth(what, p, r->stride);
        }
        if (be && le) gGlVbSt.both++;
        else if (be) gGlVbSt.be++;
        else if (le) gGlVbSt.le++;
        else {
            gGlVbSt.neither++;
            if (gGlVbSt.notes++ < kGlVbNotes) {
                (void)RvFmt(what, (int)sizeof(what), "step 0: GL[%d] vb[%ld], neither order", n, k);
                GlVbBoth(what, p, r->stride);
            }
            continue;
        }
        if (!RvVertexOK(GlRdF(p, !be), GlRdF(p + 4, !be))) {
            gGlVbSt.outside++;
            if (gGlVbSt.notes++ < kGlVbNotes) {
                (void)RvFmt(what, (int)sizeof(what), "step 0: GL[%d] vb[%ld], outside the range", n, k);
                GlVbBoth(what, p, r->stride);
            }
        }
    }
}

static void GlRect(const char *what, const TQARect *r)
{
    if (!r) LogF("    %s: NULL (all)", what);
    else if (GlPtrOK(r)) LogF("    %s: left %ld right %ld top %ld bottom %ld", what, (long)r->left, (long)r->right,
                              (long)r->top, (long)r->bottom);
}

static const char *GlName(int n)
{
    static const char *const k[61] = {
        "clear colour", "clear Z", "texture replace", "colour table", "read buffer", "swap", "triangle", "triangle T",
        "GL prim", "GL prim T", "-", "-", "DrawElements dc", "DrawElements dc T", "line", "line T", "TexSubImage",
        "DrawArrays dc", "DrawArrays dc T", "vb done", "GL state", "depth DrawPixels", "stencil DrawPixels", "begin",
        "end", "flush", "finish", "clear colour GL", "clear Z GL", "swap GL", "vb alloc", "DrawElements",
        "DrawElements T", "DrawArrays", "DrawArrays T", "points", "points T", "points ptrs", "points ptrs T", "lines",
        "lines T", "line strip", "line strip T", "line loop", "line loop T", "lines ptrs", "lines ptrs T", "triangles",
        "triangles T", "fan", "fan T", "strip", "strip T", "quads", "quads T", "quad strip", "quad strip T", "polygon",
        "polygon T", "clipped polygon", "clipped polygon T" };
    return n >= 0 && n < 61 ? k[n] : "beyond 60";
}

/* the vertices an entry was given, by its shape (Table A, caller note 4.3) */
static void GlDump(int n, long r3, long r4, long r5, long r6, long r7, long r8, long r9, long r10)
{
    int i;
    (void)r3;
    switch (n) {
    case 6: case 7: GlV128(0, (void *)r4); GlV128(1, (void *)r5); GlV128(2, (void *)r6); break;
    case 8: case 9:                             /* (dc, n, GL prim, -, vertices, -, flag, f1) */
        for (i = 0; i < 3 && i < r4; i++) GlV128(i, (const UInt8 *)r7 + 128 * i);
        break;
    case 12: case 13:                           /* (dc, vb, indices, type, bias, count, prim) */
    case 31: case 32:                           /* (rctx, vb, -, prim, bias, count, type, indices) */
    {
        long vb = r4, idx = n < 30 ? r5 : r10, type = n < 30 ? r6 : r9, bias = r7, cnt = r8;
        long v[3];
        int k = cnt < 3 ? (int)cnt : 3;
        if ((UInt32)idx < 0x1000UL || ((UInt32)idx & (type == 0x1405 ? 3UL : type == 0x1403 ? 1UL : 0UL))) {
            LogF("    indices at 0x%08lX, not read", (unsigned long)idx);
            break;
        }
        for (i = 0; i < k; i++)
            v[i] = type == 0x1405 ? (long)((const UInt32 *)idx)[i] : type == 0x1403 ? (long)((const UInt16 *)idx)[i] :
                   (long)((const UInt8 *)idx)[i];
        LogF("    indices (type 0x%lX, bias %ld): %ld %ld %ld", (unsigned long)type, bias, k > 0 ? v[0] : -1L,
             k > 1 ? v[1] : -1L, k > 2 ? v[2] : -1L);
        for (i = 0; i < k; i++) GlVbDump(vb, v[i] - bias, 1);
        break;
    }
    case 14: case 15: GlV128(0, (void *)r4); GlV128(1, (void *)r5); break;
    case 17: case 18: GlVbDump(r4, 0, r5 < 3 ? (int)r5 : 3); break;           /* (dc, vb, count, prim) */
    case 21: case 22:                           /* (dc, raster position, w, h, values) */
        GlV128(0, (void *)r4);
        GlWords(n == 21 ? "depth values" : "stencil values", (void *)r7, 4);
        break;
    case 27: case 28: case 29: GlRect("rect", (const TQARect *)r4); break;
    case 33: case 34: GlVbDump(r4, 0, r7 < 3 ? (int)r7 : 3); break;           /* (rctx, vb, -, prim, count) */
    case 35: case 36: case 39: case 40: case 41: case 42: case 43: case 44:
    case 47: case 48: case 51: case 52: case 53: case 54: case 55: case 56: case 57: case 58:
        for (i = 0; i < 3 && i < r5; i++) GlV128(i, (const UInt8 *)r4 + 128 * i);   /* (rctx, vertices, n, ...) */
        break;
    case 37: case 38: case 45: case 46: case 59: case 60:                  /* (rctx, vertex pointers, n, ...) */
        if (!GlPtrOK((void *)r4)) break;
        for (i = 0; i < 3 && i < r5; i++) GlV128(i, ((void * const *)r4)[i]);
        break;
    case 49: case 50:                           /* (rctx, hub, vertices, n, polygon mode) */
        GlV128(-1, (void *)r4);
        for (i = 0; i < 2 && i < r6; i++) GlV128(i, (const UInt8 *)r5 + 128 * i);
        break;
    }
    (void)r6; (void)r8; (void)r9; (void)r10;
}

/* the capture's log reaches the disk at least once a second while the renderer calls in: a GL frame has no RenderEnd
 * to flush it, and a game in QEMU is stopped by killing the machine (Quake III's first capture lost all but its first
 * 19 lines in the 16 KB buffer). FlushVol too, which a real game would feel: the capture's mode only (RV_F_GLCAP);
 * P2b's frames flush as RenderEnd's (FrameLines) */
static void GlFlushNow(void)
{
    if ((gInfo.features & RV_F_GLCAP) && TickCount() - gLastFlush > 60) LogFlush(true);
}

/* ==== P2b: a GL context's state (OPENGL.md "P2b as designed") ====================================================== */

/* P2d addition (OPENGL.md "P2d addition: the renderer's name"): once a process, at its first OpenGL context, the card's
 * own name (RvGlRendererName, by its PCI ID) over ATI's "ATI Radeon 9000 OpenGL Engine" in the renderer's data, which
 * gldGetString hands every game asking GL_RENDERER (Quake III's Driver Info). The renderer's data is found by its block
 * of nine names, 1.3.5's byte for byte (RvGlNamePatch), in the application heap where CFM keeps a process's copy, this
 * engine's own copy of the block passed over; not found, nothing is written. Nothing on disk changes. "glname 0" in the
 * prefs keeps ATI's */
static void GlRendererName(const RvCtx *c)
{
    static int done = 0;
    const char *name;
    THz z;
    UInt8 *p, *end;
    if (done) return;
    done = 1;
    if (!gPrefGlName) { LogF("P2d: GL_RENDERER left as ATI's (the prefs' \"glname 0\")"); return; }
    name = S ? RvGlRendererName(S->device) : NULL;
    if (!name) {
        LogF("P2d: GL_RENDERER left as ATI's: device 0x%04lX has no name here", S ? (unsigned long)S->device : 0UL);
        return;
    }
    if (RvStrLen(name) > RV_GLNAME_MAX) {       /* RvGlNamePatch would refuse it; say why, not "not found" */
        LogF("P2d: GL_RENDERER left as ATI's: \"%s\" is longer than the renderer's %d characters", name,
             (int)RV_GLNAME_MAX);
        return;
    }
    z = ApplicationZone();
    p = (UInt8 *)(((UInt32)&z->heapData + 3UL) & ~3UL);
    end = (UInt8 *)z->bkLim;
    for (; p + RV_GLNAME_BLOCK <= end; p += 4) {
        if (*(const UInt32 *)p != 0x52616765UL) continue;      /* "Rage" */
        if (p == (const UInt8 *)kRvGlNameBlock) continue;      /* this engine's own copy */
        if (RvGlNamePatch(p, name)) {
            LogF("ctx %lu: P2d: GL_RENDERER is now \"%s\" (the renderer's names at 0x%08lX, class 7's at +0x%X; ATI's "
                 "\"ATI Radeon 9000 OpenGL Engine\" before)", (unsigned long)c->id, name, (unsigned long)p,
                 (unsigned)RV_GLNAME_CLASS7);
            return;
        }
    }
    LogF("ctx %lu: P2d: GL_RENDERER left as ATI's: the renderer's names (1.3.5's) were not found in the application "
         "heap", (unsigned long)c->id);
}

/* ==== AlBook 3D run 5's fix: Apple's OpenGLEngine corrected (OPENGL.md "Apple's OpenGLEngine corrected") ========== */

/* Apple's OpenGLEngine 1.2.4 (the 716,021-byte file of 2001-09-17, md5 c0538e97277529efdc7489c8673a6ef9: the FW800's,
 * the QEMU image's, and by ASP the AlBook's version) gives a TCL renderer each glDrawArrays of locked arrays as an index
 * list built by its func_408A8 (code+0x408A8): glmMalloc of 4 x count bytes, then first .. first + count - 1 written
 * from the block + 4 x first (code+0x4096C, "add r3,r30,r3"), past the block's end whenever first is not 0, the block's
 * own words left unwritten; the block goes to the renderer as the list (its slot 19, the table's [31]). R3xx GL Test's
 * scene 123 (a fan from 12, a polygon from 34) wrote over the next heap block's header on the AlBook, and the Memory
 * Manager crashed on it at the quit (AlBook 3D run 5, 2026-12-10). Draws reach func_408A8 under the
 * renderer's TCL bit ("tcl 2"), and through func_409F0 under glHint(GL_CLIP_VOLUME_CLIPPING_HINT_EXT, GL_FASTEST),
 * TCL or not. One word corrects it: "mr r3,r30", the encoding func_408A8 uses itself at code+0x409C0, so the loop
 * writes from the block's start. At each OpenGL context's creation: OpenGLEngine found in the process (GetSharedLibrary
 * with kFindCFrag), its code's base from two exports' transition vectors (which must agree), func_408A8's 82 words
 * checked against kOgeFn (PEF code carries no relocations: the words are the file's), then the one word written, made
 * executable and read back. Not with virtual memory on when the code is file-mapped (its base 0x4F0 into a page, the
 * code section's offset in the file): such a page is read from the file again when VM drops it, and may be
 * write-protected [inferred]. Nothing on disk changes; another version of the file is left alone, its first differing
 * word logged. A line is logged when the outcome or the code's base changes; "glfix 0" in the prefs leaves Apple's code
 * alone (the control) */
#define RV_OGE_FN       0x408A8UL               /* func_408A8, in OpenGLEngine's code section */
#define RV_OGE_WORDS    82                      /* its words, to its blr at code+0x409EC */
#define RV_OGE_AT       49                      /* the word at code+0x4096C */
#define RV_OGE_OLD      0x7C7E1A14UL            /* add r3,r30,r3: the block + 4 x first */
#define RV_OGE_NEW      0x7FC3F378UL            /* mr r3,r30: the block */
#define RV_OGE_FILEOFF  0x4F0UL                 /* the code section's offset in the file (PEF section 0) */
static const UInt32 kOgeFn[RV_OGE_WORDS] = {    /* code+0x408A8 .. 0x409EC, as the file holds them */
    0x7C0802A6UL, 0xBF61FFECUL, 0x39260000UL, 0x3B630000UL, 0x2C091404UL, 0x3B840000UL, 0x3BA50000UL, 0x3BC70000UL,
    0x90010008UL, 0x9421FFB0UL, 0x41820100UL, 0x4080001CUL, 0x2C091402UL, 0x418200F4UL, 0x40800024UL, 0x2C091401UL,
    0x4080001CUL, 0x480000E4UL, 0x2C0914FFUL, 0x41820044UL, 0x408000D8UL, 0x2C091406UL, 0x408000D0UL, 0x809B0788UL,
    0x7F86E378UL, 0x801B0778UL, 0x7FA8EB78UL, 0x807B0084UL, 0x395E0000UL, 0x7CE40050UL, 0x809B079CUL, 0x819B0628UL,
    0x38A00002UL, 0x48064AE9UL, 0x80410014UL, 0x480000A8UL, 0x83FE0000UL, 0x57A3103AUL, 0x4BFBFB29UL, 0x80410014UL,
    0x7C7E1B79UL, 0x40820014UL, 0x387B0000UL, 0x38800505UL, 0x4BFC07FDUL, 0x48000080UL, 0x7C9FEA14UL, 0x57E3103AUL,
    0x7C1F2050UL, RV_OGE_OLD,   0x7C0903A6UL, 0x7C1F2000UL, 0x40800014UL, 0x93E30000UL, 0x38630004UL, 0x3BFF0001UL,
    0x4200FFF4UL, 0x809B0788UL, 0x7F86E378UL, 0x801B0778UL, 0x7FA8EB78UL, 0x807B0084UL, 0x395E0000UL, 0x7CE40050UL,
    0x809B079CUL, 0x819B0628UL, 0x38A00002UL, 0x39201405UL, 0x48064A5DUL, 0x80410014UL, 0x7FC3F378UL, 0x4BFBFF85UL,
    0x80410014UL, 0x48000010UL, 0x387B0000UL, 0x38800500UL, 0x4BFC077DUL, 0x80010058UL, 0x38210050UL, 0x7C0803A6UL,
    0xBB61FFECUL, 0x4E800020UL
};
static const char *const kOgeSym[2] = { "gliCreateContext", "gliSwapBuffers" };
static const UInt32 kOgeSymAt[2] = { 0x19E5CUL, 0xA51C4UL };      /* their code in the section */
static UInt32 gOgeSaid = 0, gOgeSaidBase = 0;   /* the outcome last logged, and the code's base with it */

static void OgeSay(const RvCtx *c, UInt32 outcome, UInt32 base, const char *what)
{
    if (outcome == gOgeSaid && base == gOgeSaidBase && outcome != 10) return;  /* (a correction is always logged) */
    gOgeSaid = outcome;
    gOgeSaidBase = base;
    LogF("ctx %lu: glfix: %s", (unsigned long)c->id, what);
}

static void GlFixApple(const RvCtx *c)
{
    Str255 lib, sym, err;
    CFragConnectionID conn = 0;
    CFragSymbolClass cls;
    Ptr mainAddr = NULL, a;
    OSErr e;
    long vm = 0;
    UInt32 base = 0, toc = 0, b, w, *tv;
    volatile UInt32 *fn;
    int i;
    char m[400];
    if (!gPrefGlFix) {
        OgeSay(c, 1, 0, "Apple's OpenGLEngine left alone (the prefs' \"glfix 0\")");
        return;
    }
    if (CurrentExecutionLevel() != kTaskLevel) {
        OgeSay(c, 2, 0, "not at task level: Apple's OpenGLEngine not looked at");
        return;
    }
    C2P("OpenGLEngine", lib);
    err[0] = 0;
    e = GetSharedLibrary(lib, kPowerPCCFragArch, kFindCFrag, &conn, &mainAddr, err);
    if (e != noErr) {
        (void)RvFmt(m, (int)sizeof(m), "Apple's OpenGLEngine was not found in this process (GetSharedLibrary with "
                    "kFindCFrag: %d): not corrected", (int)e);
        OgeSay(c, 3, 0, m);
        return;
    }
    for (i = 0; i < 2; i++) {
        C2P(kOgeSym[i], sym);
        a = NULL;
        cls = 0;
        e = FindSymbol(conn, sym, &a, &cls);
        tv = (UInt32 *)a;
        if (e != noErr || cls != kTVectorCFragSymbol || !GlPtrOK(tv) || !GlPtrOK((const void *)tv[0])) {
            (void)RvFmt(m, (int)sizeof(m), "OpenGLEngine's %s: FindSymbol %d, class %lu, at 0x%08lX: not corrected",
                        kOgeSym[i], (int)e, (unsigned long)cls, (unsigned long)a);
            OgeSay(c, 4, 0, m);
            return;
        }
        b = tv[0] - kOgeSymAt[i];
        if (!i) {
            base = b;
            toc = tv[1];
        } else if (b != base || tv[1] != toc) {
            (void)RvFmt(m, (int)sizeof(m), "OpenGLEngine's exports disagree (gliCreateContext puts its code at 0x%08lX, "
                        "TOC 0x%08lX; gliSwapBuffers at 0x%08lX, TOC 0x%08lX): another version of the file, not corrected",
                        (unsigned long)base, (unsigned long)toc, (unsigned long)b, (unsigned long)tv[1]);
            OgeSay(c, 5, base, m);
            return;
        }
    }
    fn = (volatile UInt32 *)(base + RV_OGE_FN);
    for (i = 0; i < RV_OGE_WORDS; i++) {
        w = fn[i];
        if (w == kOgeFn[i] || (i == RV_OGE_AT && w == RV_OGE_NEW)) continue;
        (void)RvFmt(m, (int)sizeof(m), "OpenGLEngine's code at 0x%08lX: func_408A8's word %d, at 0x%08lX, reads 0x%08lX, "
                    "not 0x%08lX: another version of the file, not corrected", (unsigned long)base, i,
                    (unsigned long)&fn[i], (unsigned long)w, (unsigned long)kOgeFn[i]);
        OgeSay(c, 6, base, m);
        return;
    }
    if (fn[RV_OGE_AT] == RV_OGE_NEW) {
        (void)RvFmt(m, (int)sizeof(m), "Apple's OpenGLEngine is corrected already (its code at 0x%08lX; 0x%08lX holds "
                    "0x7FC3F378, \"mr r3,r30\")", (unsigned long)base, (unsigned long)&fn[RV_OGE_AT]);
        OgeSay(c, 7, base, m);
        return;
    }
    e = Gestalt('vm  ', &vm);
    if (e != noErr) vm = -1;                    /* not known: taken as on */
    if ((vm & 1) && (base & 0xFFFUL) == RV_OGE_FILEOFF) {
        (void)RvFmt(m, (int)sizeof(m), "not corrected: virtual memory is on (Gestalt 'vm  ' %d, 0x%08lX) and OpenGLEngine's "
                    "code at 0x%08lX is file-mapped (0x%03lX into its page, the code section's offset in the file)",
                    (int)e, (unsigned long)vm, (unsigned long)base, (unsigned long)(base & 0xFFFUL));
        OgeSay(c, 8, base, m);
        return;
    }
    fn[RV_OGE_AT] = RV_OGE_NEW;
    MakeDataExecutable((void *)&fn[RV_OGE_AT], 4UL);
    w = fn[RV_OGE_AT];
    if (w != RV_OGE_NEW) {
        (void)RvFmt(m, (int)sizeof(m), "Apple's OpenGLEngine NOT corrected: 0x%08lX reads 0x%08lX after 0x7FC3F378 was "
                    "written (its code at 0x%08lX)", (unsigned long)&fn[RV_OGE_AT], (unsigned long)w, (unsigned long)base);
        OgeSay(c, 9, base, m);
        return;
    }
    (void)RvFmt(m, (int)sizeof(m), "Apple's OpenGLEngine corrected: its code at 0x%08lX (Gestalt 'vm  ' 0x%08lX), "
                "func_408A8's word at 0x%08lX (code+0x4096C) 0x7C7E1A14 \"add r3,r30,r3\" -> 0x7FC3F378 \"mr r3,r30\", read "
                "back: glDrawArrays' index lists under TCL are written inside their block", (unsigned long)base,
                (unsigned long)vm, (unsigned long)&fn[RV_OGE_AT]);
    OgeSay(c, 10, base, m);
}

/* setInt 1050, R200_3D's "GL vertex mode": 1 makes a GL context (under RV_F_GL), its units at GL's defaults and its
 * scissor the whole context until the renderer sends its own. ATI's renderer sends it twice at creation */
static void GlMode(RvCtx *c, unsigned long v)
{
    int was = c->gl, u;
    c->gl = v == 1 && (c->features & RV_F_GL) != 0;
    if (!c->gl || was) {
        if (!c->gl && v && ONCE(22, 0x300))
            LogF("ctx %lu: setInt 1050 = %lu: not made a GL context (%s)", (unsigned long)c->id, v,
                 (c->features & RV_F_GL) ? "only 1, the 128-byte vertex, is known" : "RV_F_GL is off");
        return;
    }
    c->glUnit = 0;
    c->glUnits = 0;
    c->glShade = 2;
    c->glBlendOn = 0;
    c->glFront = 0x900UL;                       /* R200_3D's default (GL's GL_CCW, swapped for top-down y) */
    c->glCull = 0;
    for (u = 0; u < 3; u++) {
        int k;
        c->glu[u].tex = NULL;
        c->glu[u].env = RV_GLENV_MODULATE;
        c->glu[u].combine = 0;
        c->glu[u].base = RV_GL_RGBA;
        c->glu[u].wrapS = c->glu[u].wrapT = RV_GL_REPEAT;
        c->glu[u].magF = 0x2601UL;              /* GL's defaults: LINEAR, NEAREST_MIPMAP_LINEAR */
        c->glu[u].minF = 0x2702UL;
        for (k = 0; k < 14; k++) c->glu[u].cw[k] = 0;      /* P2c.4: no combine block yet; scales 1 */
        c->glu[u].scale[0] = c->glu[u].scale[1] = 1.0f;
    }
    c->glTwo = c->glMtKind = c->glMtX2 = c->glPolyOn = 0;  /* P2c.4 */
    c->vbKey = 0;                               /* P2d: GL's GL_DITHER is on until the state block says otherwise; 1040 */
    c->glDither = 1;                            /* not sent yet */
    c->gl1040 = -1;
    c->glRctx = 0;
    c->glCenN = c->glCenNLogged = c->glCenHit = c->glCwN = 0;
    c->glCenOver = c->glCenSeen = c->glCenLogged = c->glTwoDraws = 0;
    c->glCenTick = TickCount();
    c->si[kQATagGL_ScissorXMin] = 0;
    c->si[kQATagGL_ScissorYMin] = 0;
    c->si[kQATagGL_ScissorXMax] = (unsigned long)c->w;
    c->si[kQATagGL_ScissorYMax] = (unsigned long)c->h;
    LogF("ctx %lu: OpenGL (setInt 1050 = 1): its frames, clears and filled primitives are drawn (P2b), with two "
         "texture units and polygon offset (P2c.4); points, lines, polygon modes and pixels are not yet",
         (unsigned long)c->id);
    GlRendererName(c);                          /* P2d: the card's own name for GL_RENDERER */
    GlFixApple(c);                              /* AlBook 3D run 5's fix: Apple's func_408A8 corrected in memory */
    if (gPrefGlTime) HkInstall(c);              /* P2g: the prefs' gltime line: the GL calls timed from here */
}

/* a GL context's own tags: the current unit's (tag 34 = the unit minus 1, -1 for unit 0) and GL's shade model,
 * blending, front face and cull mode. 1 when consumed; the rest go as any context's (depth 0 and 1022, alpha test
 * 1024-1026, colour masks 1034-1037, fog 1002-1009, the clear values, the scissor 105-108) */
static int GlSetInt(RvCtx *c, unsigned long t, unsigned long v)
{
    int u = c->glUnit;
    switch (t) {
    case kQATag_MultiTextureCurrent: c->glUnit = v == 0xFFFFFFFFUL ? 0 : v == 0 ? 1 : 2; return 1;
    case kQATag_MultiTextureEnable:  c->glUnits = v; return 1;
    case kQATag_MultiTextureOp:      c->glu[u].env = v; return 1;
    case kQATag_MultiTextureWrapU:   c->glu[u].wrapS = v; return 1;
    case kQATag_MultiTextureWrapV:   c->glu[u].wrapT = v; return 1;
    case kQATag_MultiTextureMagFilter: c->glu[u].magF = v; return 1;
    case kQATag_MultiTextureMinFilter: c->glu[u].minF = v; return 1;
    case 1078: c->glu[u].combine = v; return 1;
    case 1099: c->glu[u].base = v; return 1;
    case 1079: case 1080: case 1081: case 1082: case 1083: case 1084: case 1085:        /* P2c.4: the combine block */
    case 1086: case 1087: case 1088: case 1089: case 1090: case 1091: case 1092:
        c->glu[u].cw[t - 1079] = v;
        return 1;
    case 1040: c->gl1040 = (long)v; return 0;  /* P2d: GL_DITHER's mirror, logged beside the state block's (the rest as
                                                 * any context's tags, as before) */
    case 1051: c->glShade = (int)v; return 1;
    case 1052: c->glBlendOn = v != 0; return 1;
    case 1056: c->glFront = v; return 1;
    case 1057: c->glCull = v; return 1;
    }
    return 0;
}

/* ==== P2b: frames ================================================================================================== */
static Boolean FrameOpen(RvCtx *c, UInt32 now, int initial);    /* rv_main.c, with RenderStart */
static Boolean FrameEnd(RvCtx *c, const TQARect *modified, int dontSwap);
static void    FrameLines(RvCtx *c);
static int     F8Wanted(RvCtx *c);
static int     GlRingMayStay(void);

static void GlCensusLog(const RvCtx *c, const char *when);     /* P2c.4, below */

/* a failure the entries cannot return to their caller (the renderer ignores what they return), said once a kind */
static void GlNote(const RvCtx *c, int kind, const char *what)
{
    if (ONCE(22, 0x800 | (UInt32)kind)) LogF("ctx %lu: OpenGL: %s", (unsigned long)c->id, what);
}

/* the displayed frame a GL clear or draw goes in, opened by the first of them after a swap as RenderStart opens one,
 * with no clear. Not at [23]: the capture shows [23] straight after every [29] (the renderer fetches its dispatch for
 * the next frame at once), and a frame opened there would hold the ring through the application's event loop
 * (independent review, finding 1). Task level only, as RenderStart. Once open (even if its binding failed, so no draw
 * opens it again), a later call finds it open, its ring resumed first if a [24] paused it or another context took it */
static Boolean GlFrame(RvCtx *c)
{
    if (!c->glFrame) {
        UInt32 now;
        if (CurrentExecutionLevel() != kTaskLevel) return false;
        c->glFrame = 1;
        now = RvTB();
        HkEdge(now, 1);                         /* P2g: the frame's open, at the time FrameOpen counts from */
        if (FrameOpen(c, now, 0)) return true;
        GlNote(c, 1, "a frame could not be opened (the 3D state or the context's buffers could not be bound)");
        return false;
    }
    if ((c->features & RV_F_RING) && (gRingCtx != c || !RvHwRingOn() || S->ring.paused)) RingForFrame(c);
    return Bind(c);
}

/* [29] (and [24] of a single-buffered context): the frame shown as RenderEnd shows it (the copy, F8's queued swap, the
 * page flip), counted, its per-second line; with no frame open, shown as QASwapBuffers shows one */
static void GlPresent(RvCtx *c, const TQARect *r)
{
    int framed = c->glFrame;
    Boolean ok;
    {
        ENTER(c);
        if (framed) {
            ok = FrameEnd(c, r, 0);
            c->glFrame = 0;
        } else {
            ok = Swap(c, r, 0, NULL);
        }
        LEAVE(c);
    }
    if (!ok) GlNote(c, 2, "a frame could not be shown (the swap failed: its reason is above)");
    if (framed) FrameLines(c);
    if (gVbFrameBytes > gVb.frameMax) gVb.frameMax = gVbFrameBytes;     /* P2d: the most a frame granted */
    gVbFrameBytes = 0;
    gTs.swap++;                                 /* T2's samples: the draws after this swap count from 0 */
    gTs.k = 0;
    /* P2c.4: the census 30 s after a new state came, every 10 minutes otherwise while the context draws (a QEMU run ends
     * by killing QEMU, so the deletion's print may never come; a game's table stops growing, so its prints stop
     * crowding the log) */
    if (c->glCenSeen != c->glCenLogged) {
        int grew = c->glCenN != c->glCenNLogged;
        if (TickCount() - c->glCenTick >= (grew ? 1800UL : 36000UL)) {
            GlCensusLog(c, grew ? "new states since the last print" : "every 10 minutes");
            GlVbLine(c);                        /* P2d: the buffers' counts beside it */
            c->glCenLogged = c->glCenSeen;
            c->glCenNLogged = c->glCenN;
            c->glCenTick = TickCount();
        }
    }
}

/* [27]/[28]: a colour or depth clear of a rectangle (the renderer's scissor, top-down) or the whole context, as GL
 * clears: under the colour mask (1034-1037) and the depth mask (1022). A whole depth clear through the Z mask where F11
 * allows (as ClearBuffers); otherwise a quad over the rectangle with the scissor set to it */
static void GlClear(RvCtx *c, const TQARect *r, int color, int depth)
{
    UInt32 zs = 0, zcntl = 0, *d, mask, sent0;
    RvVG col;
    int lean = kLean(c), dw = RvLayDwords(RV_LAY_G, lean), x0 = 0, y0 = 0, x1 = c->w, y1 = c->h;
    float z = c->sf[kQATagGL_DepthBG];
    if (!GlFrame(c)) return;
    if (!c->hasZ || c->si[kQATag_ZBufferMask] == RV_ZMASK_DISABLE) depth = 0;     /* glDepthMask(GL_FALSE) */
    mask = RvChannelMask(c->si[kQATag_ChannelMask]);
    if (!mask) color = 0;                                                        /* every colour write masked off */
    if (r) {
        x0 = r->left > 0 ? (int)r->left : 0;
        y0 = r->top > 0 ? (int)r->top : 0;
        x1 = r->right < (long)c->w ? (int)r->right : c->w;
        y1 = r->bottom < (long)c->h ? (int)r->bottom : c->h;
    }
    if (x1 <= x0 || y1 <= y0 || (!color && !depth)) return;
    if (depth) RvZRepReset(&c->zr);
    if (depth && x0 == 0 && y0 == 0 && x1 == c->w && y1 == c->h && ZmCanClear(c) && ZmClear(c, z)) {
        c->st.clearsDepth++;
        gInfo.clearsDepth++;
        depth = 0;
        if (!color) return;
    }
    if (!Bind(c)) return;
    FlushBatch();
    if (c->hwLay != RV_LAY_G || c->hwLean != lean) {
        if (!RvSeqLayout(RV_LAY_G, lean)) return;
        c->hwLay = RV_LAY_G;
        c->hwLean = lean;
    }
    if (c->hwFP != RV_FP_COL) { if (!RvSeqFP(RV_FP_COL)) return; c->hwFP = RV_FP_COL; }
    if (depth) zcntl = RvZCntl(kQAZFunction_True, 1, 1, &zs);
    if (!RvSeqScissor(x0, y0, x1, y1)) return;
    c->hwScis[0] = x0; c->hwScis[1] = y0; c->hwScis[2] = x1; c->hwScis[3] = y1;
    /* blending off: RB3D_BLENDCNTL 0 under F6 with every channel or none written (ClearBuffers' words), else ONE, ZERO
     * (a partial colour mask with the blender off is not measured: independent review, finding 2) */
    if (!RvSeqBlend((c->features & RV_F_OPAQUE) && (!color || mask == RvChannelMask(0xF)) ? 0 : GlBlendCopy()) ||
        !RvSeqAlpha(0) || !SeqZMode(c, zcntl, zs) || !RvSeqMask(color ? mask : 0) ||
        (depth && !PolyOffsetOff(c)) ||         /* P2c.4: never an offset depth clear (independent review, finding 3) */
        !P2dState(c, R3D_FACE_NEG, R3D_GA_GOURAUD_ALL, 0))      /* P2d: never culled, and undithered as ATI's clears
                                                                 * (run 24's scene 1) */
        return;
    c->hwBlend = c->hwAlpha = c->hwZCntl = c->hwZS = c->hwMask = 0xFFFFFFFFUL;    /* the draws' state goes back next */
    col.x = col.y = 0.0f;
    col.z = z;
    col.invW = 1.0f;
    col.r = c->sf[kQATag_ColorBG_r];
    col.g = c->sf[kQATag_ColorBG_g];
    col.b = c->sf[kQATag_ColorBG_b];
    col.a = c->sf[kQATag_ColorBG_a];
    d = BatchRoom(c, dw, 6);
    (void)RvPutQuadG(d, (float)x0, (float)y0, (float)x1, (float)y1, z, &col, lean);
    BatchCommit(6, 6 * (UInt32)dw);
    sent0 = gInfo.draws;
    FlushBatch();
    if (gInfo.draws != sent0) {
        if (color) { c->st.clearsColor++; gInfo.clearsColor++; }
        if (depth) { c->st.clearsDepth++; gInfo.clearsDepth++; }
    }
}

/* [23]-[29] (engine note Table A; caller note section 5: glFlush = [25] then [24], glFinish = [26] then [24], a swap
 * = [24] then [29]) */
static void GlFrameCall(int n, RvCtx *c, long r4)
{
    const TQARect *r = GlPtrOK((const void *)r4) ? (const TQARect *)r4 : NULL;
    if (!c || !c->gl) return;
    switch (n) {
    case 23:                                    /* begin: R200_3D takes the device's owner (the frame itself opens at the
                                                 * first clear or draw: GlFrame) */
        if (!gOwner) gOwner = c;
        return;
    case 24:                                    /* end: submitted, not waited for; the owner given up. The ring paused
                                                 * unless QD Accel steps aside while it is on (the application may yield
                                                 * before its swap); the frame's next draw resumes it (GlFrame) */
        OwnerDrop(c);
        if (!Ready()) return;
        {
            ENTER(c);
            FlushBatch();
            if (gRingCtx == c && !GlRingMayStay()) RingOff();
            RvHwKick();                         /* (nothing to commit after a RingOff) */
            LEAVE(c);
        }
        if (!c->dbl && c->glFrame) GlPresent(c, NULL);    /* single-buffered: what glFlush and glFinish drew shows */
        return;
    case 25:                                    /* glFlush: submitted */
        if (!ReadyTask()) return;
        {
            ENTER(c);
            FlushBatch();
            RvHwKick();
            LEAVE(c);
        }
        return;
    case 26:                                   /* glFinish: idle, and a queued swap's tail done (as QASync) */
        if (!Ready()) return;
        {
            Boolean ok;
            ENTER(c);
            ok = WaitIdle3D();
            if (ok && S->ring.flight && !RvHwRingPending()) (void)FlightTail();
            LEAVE(c);
        }
        return;
    case 27: case 28:
        if (!Ready()) return;
        {
            ENTER(c);
            c->st.cOther++;
            GlClear(c, r, n == 27, n == 28);
            LEAVE(c);
        }
        return;
    case 29:
        if (Ready()) GlPresent(c, r);
        return;
    }
}

/* ==== P2b: the filled primitives [47]-[60] ========================================================================= */

/* a draw's vertices: an array of 128-byte vertices, or a hub before one ([49]/[50]), or a list of pointers ([59]/[60]) */
typedef struct { const UInt8 *base, *hub; const UInt8 *const *ptrs; } RvGlSrc;

static const UInt8 *GlV(const RvGlSrc *s, unsigned long i)
{
    if (s->ptrs) return s->ptrs[i];
    if (s->hub) return i == 0 ? s->hub : s->base + 128UL * (i - 1);
    return s->base + 128UL * i;
}

static float GlF(const UInt8 *p, int off)
{
    union { UInt32 u; float f; } x;
    x.u = *(const UInt32 *)(p + off);
    return x.f;
}

/* what one draw goes under, from Prepare. persp (P2c.1): method C1, the full layouts with W = 1/w. two (P2c.4): unit
 * 1's coordinates go in the vertices (layout L or LF). tcl (T2): the vertices go from their object positions through
 * the TCL layout whose key lean then holds (RvTclPut; the SU culls) */
typedef struct {
    RvCtx *c;
    const RvGlSrc *s;
    int lay, lean, textured, rule, flat, persp, two, tcl;
    unsigned long op;
} RvGlDraw;

/* ==== T2 (TCL.md section 6): TCL on, the parts both draw paths share ================================================
 * The renderer's TCL bit (rctx+0x1A67 bit 0: [20]'s last answer, rv_tcl.c) says Apple's engine handed this draw's
 * vertices over untransformed: an immediate vertex's object position at +0x00 (+0x20..+0x3C and +0x70 stale), a grant
 * requested under it in the TCL layout (RvTclStride). Such a draw goes through a TCL layout: the program's constants
 * from Apple's GL state block, the viewport its window mapping. Apple's state block as TCL.md section 10 reads it: */
#define GL_TCL_BIT      0x1A67      /* rctx: the "renderer clips" byte (rv_tcl.c TL_RCTX_TCL, rv_tclcap.c TC_RCTX_TCL) */
#define GL_TS_MV        0x448       /* the modelview stack's base, 64 bytes an entry; its depth at +0x460 */
#define GL_TS_COMP      0x45C       /* the composite: the projection, pre-scaled, times the modelview's top */
#define GL_TS_DEPTH     0x460
#define GL_TS_WINMAP    0x4E8       /* Apple's window mapping: x, y, z scales, a word, x, y, z offsets */
#define GL_TS_UNITS     0x6EC       /* the units word (Apple ctx+0x774, TCL.md section 1; rv_tclcap.c TC_UNITS) */
#define GL_TS_PROJ      0x71C       /* the projective nibbles (Apple ctx+0x7A4; rv_tclcap.c TC_PROJECTIVE) */

static int gGlRbTcl = -1;                       /* the read-back path's GlDraw: its grant's layout (1 TCL, 0 today's) */

static int GlTclOn(long rctx)
{
    return GlPtrOK((const void *)rctx) && (*(const UInt8 *)(rctx + GL_TCL_BIT) & 1);
}

/* the fog formula a TCL draw's program computes, from the context's fog (the tags the [20] adapter sent from the state
 * block, as Prepare's colour): RV_TCL_FOG_*, NONE under RV_F_NOFOG as Prepare draws it today; -1 for alpha fog, RAVE's */
static int GlTclFogM(const RvCtx *c)
{
    if (c->features & RV_F_NOFOG) return RV_TCL_FOG_NONE;
    return c->fog.m == RV_FOG_NONE ? RV_TCL_FOG_NONE : c->fog.m == RV_FOG_LINEAR ? RV_TCL_FOG_LINEAR :
           c->fog.m == RV_FOG_EXP ? RV_TCL_FOG_EXP : c->fog.m == RV_FOG_EXP2 ? RV_TCL_FOG_EXP2 : -1;
}

/* a TCL draw's constants and viewport into the context (tclC, tclV) for its Prepare: the composite and the modelview's
 * top (fog's eye z) from the state block, fog's values as the context holds them (tags 1007-1009: density, start,
 * end), and Apple's window mapping as it is, composed with the identity: today's path draws Apple's window coordinates
 * as they are (RvGlVertex), and those are this mapping's (TCL.md section 10 item 6). The composite and the mapping go
 * as a pair, as R200_3D takes them (section 10 item 4: the pre-scale). 0 when the block is not readable or a value
 * gives no finite constant: the draw is not drawn */
static int GlTclState(RvCtx *c, long rctx, int fm)
{
    const UInt8 *s, *comp, *mvb;
    float cm[16], mv[16];
    UInt32 d;
    int i;
    if (!GlPtrOK((const void *)rctx)) return 0;
    s = *(const UInt8 *const *)(rctx + RV_GLS_STATE);
    if (!GlPtrOK(s)) return 0;
    comp = *(const UInt8 *const *)(s + GL_TS_COMP);
    mvb = *(const UInt8 *const *)(s + GL_TS_MV);
    d = *(const UInt32 *)(s + GL_TS_DEPTH);
    if (!GlPtrOK(comp) || !GlPtrOK(mvb) || d > 31) return 0;
    for (i = 0; i < 16; i++) {
        cm[i] = GlF(comp, 4 * i);
        mv[i] = GlF(mvb + 64UL * d, 4 * i);
    }
    if (!RvTclConsts(cm, mv, fm, c->fog.v[6], c->fog.v[4], c->fog.v[5], c->tclC)) return 0;
    c->tclV[0] = *(const UInt32 *)(s + GL_TS_WINMAP);           /* SE_VPORT_XSCALE */
    c->tclV[1] = *(const UInt32 *)(s + GL_TS_WINMAP + 16);      /* XOFFSET */
    c->tclV[2] = *(const UInt32 *)(s + GL_TS_WINMAP + 4);       /* YSCALE */
    c->tclV[3] = *(const UInt32 *)(s + GL_TS_WINMAP + 20);      /* YOFFSET */
    c->tclV[4] = *(const UInt32 *)(s + GL_TS_WINMAP + 8);       /* ZSCALE */
    c->tclV[5] = *(const UInt32 *)(s + GL_TS_WINMAP + 24);      /* ZOFFSET */
    return 1;
}

/* ---- T2's samples ("tclsamp N", gPrefTclSamp; TCL.md section 12: QEMU's check of the TCL path) ----
 * The first N GL draws after each swap, in either route, logged with their first three vertices as this engine reads
 * them, so that a run with the TCL bit set (tcl 2) and one without it (tcl 1) can be compared draw for draw
 * (tools/tcl_t2cmp.py): Apple's window positions, 1/w, colours, texture coordinates and fog factors against the
 * object positions taken through the constants and the viewport this engine sends with them. A draw the read-back
 * path sends is not one (its buffer draw was); a buffer draw is one before its indices are checked, so that a draw
 * refused for one counts in both runs. The lines:
 *   TS <A|T> s<swap> d<draw> ctx<id> e<entry> <imm|buf> f<format> n<vertices or indices> fm<formula> u<0|1><0|1>
 *      w<units word> p<projective nibbles>
 *   TSC s<swap> d<draw>: the 24 constant words, then the 6 viewport words (T only; "no TCL state" when it has none)
 *   TSI s<swap> d<draw>: a buffer draw's mode, index type, base, count and list address, then its first 8 indices
 *   TSH s<swap> d<draw>: a fan's hub against its vertices (an immediate fan, [49]/[50])
 *   TSV s<swap> d<draw> v<i>: the vertex's words in the CPU's order (an immediate vertex's 32, a buffer's stride / 4;
 *      none for an index outside its grant)
 * A: Apple transformed the vertices (the TCL bit clear); T: they are the TCL layout's. fm: GlTclFogM's formula, -1 for
 * alpha fog. A buffer's format is its code; an immediate draw's is 0. u: unit 0 at a textured entry (even, or [13] and
 * [32] with a format other than 3), unit 1 with a texture (GlUnits's unit1): the units Apple's engine fills
 * coordinates for. w and p: Apple ctx+0x774 and +0x7A4, which pick a grant's format (TCL.md section 1). kTsMax draws a
 * process at most */
static UInt32 GlTsWord(const UInt8 *p, int le)
{
    UInt32 w = *(const UInt32 *)p;
    return le ? (w >> 24) | ((w >> 8) & 0xFF00UL) | ((w << 8) & 0xFF0000UL) | (w << 24) : w;
}

/* one sampled vertex (GlTsDraw said 1): its words, in the CPU's order */
static void GlTsVert(unsigned long v, const UInt8 *p, int words, int le)
{
    char line[400];
    int m, i;
    if (words > 32) words = 32;
    m = RvFmt(line, (int)sizeof(line), "TSV s%lu d%lu v%lu:", (unsigned long)gTs.swap, (unsigned long)(gTs.k - 1), v);
    for (i = 0; i < words; i++)
        m += RvFmt(line + m, (int)sizeof(line) - m, " %08lX", (unsigned long)GlTsWord(p + 4 * i, le));
    LogF("%s", line);
}

/* is this draw a sample? If so its head line and, under TCL, its constants and viewport (GlTclState's, computed again
 * here: its draw may yet return before computing them): 1, and its vertices go to GlTsVert */
static int GlTsDraw(RvCtx *c, long rctx, int tcl, int n, int buf, UInt32 fmt, unsigned long nv)
{
    char line[400];
    int m, i, fm, u0, u1;
    const UInt8 *s = NULL;
    UInt32 uw = 0, pw = 0;
    if (!gPrefTclSamp || gTs.k >= gPrefTclSamp) return 0;
    gTs.k++;
    if (gTs.n >= kTsMax) {
        if (!gTs.full) {
            gTs.full = 1;
            LogF("TS: %lu draws sampled, the most a process logs: no more", (unsigned long)kTsMax);
        }
        return 0;
    }
    gTs.n++;
    fm = GlTclFogM(c);
    u0 = buf ? (n == 13 || n == 32) && fmt != 3 : !(n & 1);
    u1 = c->glUnits >= 1 && TexValid(c->glu[1].tex, RV_TEX_MAGIC);
    if (GlPtrOK((const void *)rctx)) s = *(const UInt8 *const *)(rctx + RV_GLS_STATE);
    if (s && GlPtrOK(s)) {
        uw = *(const UInt32 *)(s + GL_TS_UNITS);
        pw = *(const UInt32 *)(s + GL_TS_PROJ);
    }
    LogF("TS %c s%lu d%lu ctx%lu e%d %s f%lu n%lu fm%d u%d%d w%08lX p%08lX", tcl ? 'T' : 'A', (unsigned long)gTs.swap,
         (unsigned long)(gTs.k - 1), (unsigned long)c->id, n, buf ? "buf" : "imm", (unsigned long)fmt, nv, fm, u0, u1,
         (unsigned long)uw, (unsigned long)pw);
    if (tcl) {
        if (fm < 0 || !GlTclState(c, rctx, fm)) {
            LogF("TSC s%lu d%lu: no TCL state", (unsigned long)gTs.swap, (unsigned long)(gTs.k - 1));
        } else {
            m = RvFmt(line, (int)sizeof(line), "TSC s%lu d%lu:", (unsigned long)gTs.swap, (unsigned long)(gTs.k - 1));
            for (i = 0; i < RV_TCL_CONST_WORDS; i++)
                m += RvFmt(line + m, (int)sizeof(line) - m, " %08lX", (unsigned long)c->tclC[i]);
            for (i = 0; i < RV_TCL_VP_WORDS; i++)
                m += RvFmt(line + m, (int)sizeof(line) - m, " %08lX", (unsigned long)c->tclV[i]);
            LogF("%s", line);
        }
    }
    return 1;
}

/* a sampled buffer draw's call (GlTsDraw said 1): its mode, index type, base, count and list, and its first 8 indices
 * as that type reads them */
static void GlTsIdx(UInt32 mode, UInt32 type, long bias, long idx, UInt32 cnt)
{
    char line[400];
    int m;
    UInt32 i;
    m = RvFmt(line, (int)sizeof(line), "TSI s%lu d%lu: mode %lu type 0x%lX base %ld count %lu list 0x%08lX:",
              (unsigned long)gTs.swap, (unsigned long)(gTs.k - 1), (unsigned long)mode, (unsigned long)type, bias,
              (unsigned long)cnt, (unsigned long)idx);
    for (i = 0; i < cnt && i < 8; i++)
        m += RvFmt(line + m, (int)sizeof(line) - m, " %lu", (unsigned long)RvVbIdx((const void *)idx, type, i));
    LogF("%s", line);
}

/* ==== P2c.4 (OPENGL.md "Phase 2 resumed"): the census, and the GL state block ===================================== */
static const char *const kCenEnv[8] = { "REPLACE", "MODULATE", "ADD", "DECAL", "BLEND", "env ?", "COMBINE", "?" };
static const char *const kCenBase[8] = { "ALPHA", "RGB", "RGBA", "LUMINANCE", "LUM_ALPHA", "INTENSITY", "format ?", "?" };
static const char *const kCenFog[8] = { "none", "exp", "exp2", "alpha", "linear", "5", "6", "7" };
static const char *const kCenCull[4] = { "none", "front", "back", "both" };

/* one draw's state into the context's table of distinct states (RvGlCenKey's key). The state last matched is tried
 * first: a game's draws come in runs of one state, so a timedemo pays one compare a draw, not a search of the table
 * (independent review, finding 6). With the full log only: the short one prints no census (and keeps none) */
static void GlCensusAdd(RvCtx *c, const RvGlCenIn *in)
{
    UInt32 k[2];
    int i = c->glCenHit;
    if (!LOUD) return;
    RvGlCenKey(in, k);
    c->glCenSeen++;
    if (i < c->glCenN && c->glCen[i].k0 == k[0] && c->glCen[i].k1 == k[1]) { c->glCen[i].n++; return; }
    for (i = 0; i < c->glCenN; i++)
        if (c->glCen[i].k0 == k[0] && c->glCen[i].k1 == k[1]) { c->glCen[i].n++; c->glCenHit = i; return; }
    if (c->glCenN < kGlCenN) {
        c->glCen[c->glCenN].k0 = k[0];
        c->glCen[c->glCenN].k1 = k[1];
        c->glCen[c->glCenN].n = 1;
        c->glCenHit = c->glCenN;
        c->glCenN++;
    } else {
        c->glCenOver++;
    }
}

/* the table, one line a state: what a game draws with, so the next increment is what it uses (step 0) */
static void GlCensusLog(const RvCtx *c, const char *when)
{
    int i;
    LogF("ctx %lu: OpenGL census (%s): %d distinct draw state(s) in %lu draw(s), %lu draw(s) beyond the table",
         (unsigned long)c->id, when, c->glCenN, (unsigned long)c->glCenSeen, (unsigned long)c->glCenOver);
    for (i = 0; i < c->glCenN; i++) {
        UInt32 a = c->glCen[i].k0, b = c->glCen[i].k1;
        char u0[48], u1[64];
        if ((a >> 8) & 1)
            (void)RvFmt(u0, (int)sizeof(u0), "%s %s", kCenEnv[(a >> 9) & 7], kCenBase[(a >> 12) & 7]);
        else
            (void)RvFmt(u0, (int)sizeof(u0), "untextured");
        if ((a >> 15) & 1)
            (void)RvFmt(u1, (int)sizeof(u1), "%s %s%s", kCenEnv[(a >> 16) & 7], kCenBase[(a >> 19) & 7],
                        ((a >> 29) & 1) ? " (drawn)" : " (NOT drawn: unit 0 alone)");
        else
            (void)RvFmt(u1, (int)sizeof(u1), "off");
        LogF("  census %d: %lu draw(s): GL[%lu] %s; unit 0 %s; unit 1 %s; fog %s; blend %s (0x%lX, 0x%lX); alpha test "
             "%s; depth func %lu; cull %s; polygon offset %s; %s", i, (unsigned long)c->glCen[i].n,
             (unsigned long)(a & 0xFFUL), GlName((int)(a & 0xFFUL)), u0, u1, kCenFog[(a >> 22) & 7],
             ((a >> 25) & 1) ? "on" : "off", (unsigned long)(b & 0xFFFUL), (unsigned long)((b >> 12) & 0xFFFUL),
             ((a >> 26) & 1) ? "on" : "off", (unsigned long)((b >> 24) & 0xFUL), kCenCull[(b >> 28) & 3],
             ((a >> 27) & 1) ? "on" : "off", ((a >> 28) & 1) ? "W = 1/w" : "W = 1");
    }
}

/* polygon offset for fill from Apple's GL state block (rctx+0x178, R200_3D's [20] source; the tags route does not carry
 * it), into the context for Prepare (glPolyOn, glPoly). The three enables and both values are logged once when an enable
 * is set, and each unit's env block once when an environment that reads its colour is in use (BLEND, combine): the
 * QEMU dry run's lines measured the offsets (rv.h RV_GLS_*) */
static void GlStateBlock(RvCtx *c, long rctx, int envColour)
{
    const UInt8 *s;
    int u;
    c->glPolyOn = 0;
    if (!GlPtrOK((const void *)rctx)) return;
    s = *(const UInt8 *const *)(rctx + RV_GLS_STATE);
    if (!GlPtrOK(s)) return;
    /* P2d: GL_DITHER, as R200_3D's OpenGL validator reads it (+0x70); the renderer's tag 1040 mirrors it (0 when off:
     * caller note's tags table), said beside it once, and again once if they ever disagree */
    c->glDither = s[RV_GLS_OFS_DITHER] != 0;
    if (LOUD && (ONCE(33, 1) || ((c->glDither != 0) != (c->gl1040 >= 1) && c->gl1040 >= 0 && ONCE(33, 2))))
        LogF("ctx %lu: OpenGL state block: GL_DITHER (+0x70) %u, tag 1040 %ld: %s", (unsigned long)c->id,
             (unsigned)s[RV_GLS_OFS_DITHER], c->gl1040,
             c->bpp != 16 ? "a 32-bit buffer is never dithered" : (c->features & RV_F_NODITHER) ? "RV_F_NODITHER: not dithered" :
             c->glDither ? "dithered (DITHER_MODE LUT), as R200_3D" : "not dithered, as R200_3D");
    if (s[RV_GLS_OFS_FILL] || s[RV_GLS_OFS_LINE] || s[RV_GLS_OFS_POINT]) {
        float f = GlF(s, RV_GLS_OFS_FACTOR), un = GlF(s, RV_GLS_OFS_UNITS);
        if (LOUD && ONCE(27, 1))
            LogF("ctx %lu: OpenGL state block: polygon offset factor %ld/1000, units %ld/1000; enables +0x22F (point) "
                 "%u, +0x230 (line) %u, +0x231 (fill) %u", (unsigned long)c->id, F1000(f), F1000(un),
                 (unsigned)s[RV_GLS_OFS_POINT], (unsigned)s[RV_GLS_OFS_LINE], (unsigned)s[RV_GLS_OFS_FILL]);
        if (s[RV_GLS_OFS_FILL]) c->glPolyOn = RvPolyOffset(f, un, 24, c->glPoly);     /* Z24S8 always (rv_seq.c) */
    }
    if (envColour && LOUD && ONCE(27, 2))
        for (u = 0; u < 2; u++) {
            const UInt8 *e = s + RV_GLS_ENV + RV_GLS_ENV_STEP * u;
            LogF("ctx %lu: OpenGL state block: unit %d's env block +0x%X: mode 0x%lX (tag 35 says 0x%lX), then %ld %ld "
                 "%ld %ld /1000", (unsigned long)c->id, u, (unsigned)(RV_GLS_ENV + RV_GLS_ENV_STEP * u),
                 (unsigned long)*(const UInt32 *)e, c->glu[u].env, F1000(GlF(e, 4)), F1000(GlF(e, 8)),
                 F1000(GlF(e, 12)), F1000(GlF(e, 16)));
        }
}

/* each distinct combine block a context draws with, logged once whole: its fourteen words (1079-1092: the RGB and alpha
 * functions, three RGB sources, three RGB operands, three alpha sources, three alpha operands), its two scales (1093,
 * 1094) and what the engine made of it. The census names only "COMBINE"; these lines say which forms a game uses, so
 * the next increment maps them (OPENGL.md "Phase 2 resumed"). Up to kGlCwN blocks a context, by a hash of the block;
 * with the full log only (a form the engine does not draw is said by GlUnits whatever the log) */
static void GlCombineNote(RvCtx *c, int u, const char *what)
{
    const unsigned long *w = c->glu[u].cw;
    UInt32 h = 2166136261UL ^ (UInt32)u;        /* FNV-1a over the unit, the words and the scales' bits */
    int i;
    if (!LOUD) return;
    for (i = 0; i < 14; i++) h = (h ^ (UInt32)w[i]) * 16777619UL;
    h = (h ^ FBitsOf(c->glu[u].scale[0])) * 16777619UL;
    h = (h ^ FBitsOf(c->glu[u].scale[1])) * 16777619UL;
    for (i = 0; i < c->glCwN; i++)
        if (c->glCwSeen[i] == h) return;
    if (c->glCwN >= kGlCwN) return;
    c->glCwSeen[c->glCwN++] = h;
    LogF("ctx %lu: unit %d's combine block: RGB 0x%lX, alpha 0x%lX; RGB sources 0x%lX 0x%lX 0x%lX, operands 0x%lX 0x%lX "
         "0x%lX; alpha sources 0x%lX 0x%lX 0x%lX, operands 0x%lX 0x%lX 0x%lX; scales %ld/1000, %ld/1000: %s",
         (unsigned long)c->id, u, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[12],
         w[13], F1000(c->glu[u].scale[0]), F1000(c->glu[u].scale[1]), what);
}

/* one vertex into the batch: today's from its window position (RvGlPut), T2's from its object position (RvTclPut: v
 * gives the colour fields by the environment's rule, p the 128-byte vertex itself) */
static UInt32 *GlPut(UInt32 *q, const RvGlDraw *g, const RvGlVx *v, const UInt8 *p)
{
    return g->tcl ? RvTclPut(q, g->lay, g->op, p, &v->t) : RvGlPut(q, g->lay, g->lean, g->op, v);
}

/* one triangle of a GL primitive (vertex indices a, b, d; p is the provoking vertex for flat shading): culled, made
 * flat, checked against the rasterizer's range (out of it: dropped and counted, as RAVE's), into the batch. T2: a TCL
 * draw's window positions are the GPU's to compute, so the SU culls (Prepare's vbCull) and the clipper keeps them in
 * range; its pixels are not estimated (Sent: an area of 0) */
static void GlTri(const RvGlDraw *g, unsigned long a, unsigned long b, unsigned long d, unsigned long p)
{
    RvCtx *c = g->c;
    RvGlVx v[3], pv;
    int dw = RvLayDwords(g->lay, g->lean), i;
    UInt32 *q0, *q;
    const UInt8 *vp[3];
    vp[0] = GlV(g->s, a);
    vp[1] = GlV(g->s, b);
    vp[2] = GlV(g->s, d);
    for (i = 0; i < 3; i++) RvGlVertex(vp[i], g->textured, g->rule, g->persp, g->two, &v[i]);
    if (!g->tcl) {
        if (c->glCull && RvGlCull(&v[0].t, &v[1].t, &v[2].t, c->glFront, c->glCull)) { c->glCulled++; return; }
        if (!RvVertexOK(v[0].t.x, v[0].t.y) || !RvVertexOK(v[1].t.x, v[1].t.y) || !RvVertexOK(v[2].t.x, v[2].t.y)) {
            c->st.dropped++;
            return;
        }
    }
    if (g->flat) {
        if (p == a) pv = v[0];
        else if (p == b) pv = v[1];
        else if (p == d) pv = v[2];
        else RvGlVertex(GlV(g->s, p), g->textured, g->rule, g->persp, g->two, &pv);
        for (i = 0; i < 3; i++) RvGlFlat(&v[i], &pv, g->two);
    }
    if (g->tcl) Sent(c, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    else Sent(c, v[0].t.x, v[0].t.y, v[1].t.x, v[1].t.y, v[2].t.x, v[2].t.y);
    q0 = q = BatchRoom(c, dw, 3);
    for (i = 0; i < 3; i++) q = GlPut(q, g, &v[i], vp[i]);
    BatchCommit(3, (UInt32)(q - q0));
}

/* a strip or a fan straight to the hardware (F2), as HwPrimT: only smooth and unculled (each triangle would need its
 * own colour or its own cull). False when it does not fit or a vertex is out of the rasterizer's range. T2: a TCL
 * draw's culled ones too (the SU culls each triangle), and no range to check (the clipper's) */
static Boolean GlHwPrim(const RvGlDraw *g, UInt32 prim, unsigned long n)
{
    RvCtx *c = g->c;
    int dw = RvLayDwords(g->lay, g->lean);
    UInt32 *q = gBatch, i, d0, tb0;
    RvGlVx v;
    if (n < 3 || n * (UInt32)dw > kBatchDwords || n > 65535) return false;
    for (i = 0; i < n && !g->tcl; i++) {
        const UInt8 *p = GlV(g->s, i);
        if (!RvVertexOK(GlF(p, RV_GLV_WIN), GlF(p, RV_GLV_WIN + 4))) return false;
    }
    if (g->tcl) gTcl.hw++;
    FlushBatch();
    for (i = 0; i + 2 < n; i++) {               /* its n - 2 triangles: a fan's share vertex 0, a strip's follow on */
        const UInt8 *a = GlV(g->s, prim == R3D_PRIM_TRIANGLE_FAN ? 0 : i), *b = GlV(g->s, i + 1), *d = GlV(g->s, i + 2);
        if (g->tcl) Sent(c, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        else Sent(c, GlF(a, RV_GLV_WIN), GlF(a, RV_GLV_WIN + 4), GlF(b, RV_GLV_WIN), GlF(b, RV_GLV_WIN + 4),
                  GlF(d, RV_GLV_WIN), GlF(d, RV_GLV_WIN + 4));
    }
    for (i = 0; i < n; i++) {
        RvGlVertex(GlV(g->s, i), g->textured, g->rule, g->persp, g->two, &v);
        q = GlPut(q, g, &v, GlV(g->s, i));
    }
    tb0 = RvTB();
    d0 = gRvDwords;
    Drew(c);
    if (RvSeqDraw(prim, (UInt32)n, gBatch, dw)) {
        c->st.draws++; c->st.verts += n; c->st.tris += n - 2; c->st.dwords += gRvDwords - d0;
        gInfo.draws++; gInfo.vertices += n; gInfo.triangles += n - 2;
    }
    c->st.drawTB += RvTB() - tb0;
    return true;
}

/* a draw's texture units, as GlDraw decided them for P2c.4 and P2d's buffer draws decide them too: unit 0's environment
 * as RvGlEnv maps it (*op, *rule; *approx when it is drawn as MODULATE instead); unit 1 on when tag 33 says it has a
 * texture (the renderer's loop: 33 = 1 only then: *unit1, which the census counts even when unit 0 has none:
 * independent review, finding 6) and drawn (the return) when RvGlMt draws its environment and unit 0's is one LM's
 * stage 0 draws (MODULATE or REPLACE); each case logged once, every combine block once whole (GlCombineNote) */
static int GlUnits(RvCtx *c, int want, unsigned long *op, int *rule, int *unit1, int *approx)
{
    int two = 0;
    *rule = RV_GLC_MOD;
    *approx = 0;
    *unit1 = c->glUnits >= 1 && TexValid(c->glu[1].tex, RV_TEX_MAGIC);
    if (!want) return 0;
    *approx = RvGlEnv(c->glu[0].env, c->glu[0].combine, c->glu[0].base, op, rule);
    if (*approx && ONCE(22, 0x500 | (c->glu[0].env & 0xFF) | (c->glu[0].combine ? 0x80 : 0)))
        LogF("ctx %lu: texture environment 0x%lX%s (base format 0x%lX): drawn as MODULATE (not drawn yet)",
             (unsigned long)c->id, c->glu[0].env, c->glu[0].combine ? " (combine)" : "", c->glu[0].base);
    if (c->glu[0].combine)                      /* P2c.4: which combine form (logged once a block) */
        GlCombineNote(c, 0, *approx ? "drawn as MODULATE (not drawn yet)" : "drawn as RvGlEnv maps it");
    if (*unit1) {                               /* P2c.4: unit 1 */
        int x2, kind = RvGlMt(c->glu[1].env, c->glu[1].combine, c->glu[1].cw, c->glu[1].scale[0], c->glu[1].scale[1],
                              c->glu[1].base, &x2);
        const char *what;
        if (kind == RV_MT_NONE) {
            what = "not drawn yet: unit 0 alone";
            if (ONCE(22, 0x600 | (c->glu[1].env & 0xFF) | (c->glu[1].combine ? 0x80 : 0)))
                LogF("ctx %lu: texture unit 1's environment 0x%lX%s (base format 0x%lX) is not drawn yet: drawn with unit 0 "
                     "alone (the census counts it)", (unsigned long)c->id, c->glu[1].env,
                     c->glu[1].combine ? " (combine)" : "", c->glu[1].base);
        } else if (*approx || (*op & (RV_TOP_DECAL | RV_TOP_HIGHLIGHT))) {
            what = "a form two units draw, but unit 0's environment keeps unit 1 off";
            if (ONCE(28, (c->glu[0].env & 0xFF) | (c->glu[0].combine ? 0x100 : 0)))
                LogF("ctx %lu: texture unit 0's environment 0x%lX with unit 1 on is not drawn yet: drawn with unit 0 alone "
                     "(the census counts it)", (unsigned long)c->id, c->glu[0].env);
        } else {
            what = kind == RV_MT_ADD ? (x2 ? "drawn as ADD x2 (LMA2)" : "drawn as ADD (LMA)") :
                                       (x2 ? "drawn as MODULATE x2 (LM2)" : "drawn as MODULATE (LM)");
            two = 1;
            c->glMtKind = kind;
            c->glMtX2 = x2;
        }
        if (c->glu[1].combine) GlCombineNote(c, 1, what);
    }
    return two;
}

static Boolean GlVbRegion(void);                /* below, with the buffers: GlDraw's T2 path runs the self-test too */
static void GlVbSelfTest(RvCtx *c);

/* the front face the SU's culling is sent with, for a log line written where no self-test has judged it */
static const char *GlFaceSays(void)
{
    return S->vbFaceFlip ? "the other way round from RvGlCull's reading, as every card tested has it" :
                           "RvGlCull reads it";
}

/* [47]-[60]: the vertices read (shapes from the caller note's table: [49]/[50] (rctx, hub, vertices, n, mode), the
 * hub not counted in n; [59]/[60] (rctx, pointers, n, mode); the rest (rctx, vertices, n, mode)); fill mode only; the
 * state made ready by Prepare with unit 0's texture, environment, filters and wraps; then each primitive as GL draws it
 * (OPENGL.md "P2b as designed"). P2c.4: unit 1 too where RvGlMt draws its environment and unit 0's is one LM's stage 0
 * draws (MODULATE or REPLACE), polygon offset for fill from the GL state block (rctx), and the census */
static void GlDraw(int n, RvCtx *c, long rctx, long r4, long r5, long r6, long r7)
{
    RvGlSrc s;
    RvGlDraw g;
    unsigned long cnt, nv, i, op = 0;
    int mode, want, approx = 0, vOpaque, hw, persp, bad, lean, unit1 = 0, two = 0, tcl, fm = 0;
    RvTex *t0;
    if (!c || !c->gl || !Ready()) return;
    s.base = s.hub = NULL;
    s.ptrs = NULL;
    if (n == 49 || n == 50) {
        s.hub = (const UInt8 *)r4; s.base = (const UInt8 *)r5; cnt = (unsigned long)r6; mode = (int)r7; nv = cnt + 1;
    } else if (n >= 59) {
        s.ptrs = (const UInt8 *const *)r4; cnt = (unsigned long)r5; mode = (int)r6; nv = cnt;
    } else {
        s.base = (const UInt8 *)r4; cnt = (unsigned long)r5; mode = (int)r6; nv = cnt;
    }
    if (cnt == 0 || cnt > 0x10000UL || !GlPtrOK(s.ptrs ? (const void *)s.ptrs : (const void *)s.base) ||
        (s.hub && !GlPtrOK(s.hub)))
        return;
    if (s.ptrs)                                 /* [59]/[60]: every vertex pointer (independent review, a nit) */
        for (i = 0; i < nv; i++)
            if (!GlPtrOK(s.ptrs[i])) { GlNote(c, 3, "a clipped polygon with a vertex pointer not a vertex: not drawn"); return; }
    {
        ENTER(c);
        c->st.cVTri++;
        if (mode != 2) {                        /* GL_POINT or GL_LINE polygon mode: P2c's */
            c->glSkipped++;
            if (ONCE(23, ((UInt32)n << 4) | ((UInt32)mode & 15)))
                LogF("ctx %lu: GL[%d] %s in polygon mode %d (point 0, line 1): not drawn (P2c)", (unsigned long)c->id, n,
                     GlName(n), mode);
            LEAVE(c);
            return;
        }
        if (!GlFrame(c)) { LEAVE(c); return; }
        /* T2: with the renderer's TCL bit set the vertices are object positions (TCL.md section 10 item 6), drawn
         * through a TCL layout or not at all. Apple's clipper does not run under TCL, so a clipped polygon ([59]/[60])
         * then carries vertices this path cannot place: not drawn, counted */
        tcl = gGlRbTcl >= 0 ? gGlRbTcl : GlTclOn(rctx);     /* (the read-back path's: as its grant holds them) */
        if (gGlRbTcl < 0 && GlTsDraw(c, rctx, tcl, n, 0, 0, nv)) {  /* T2's samples: the first three vertices */
            for (i = 0; i < nv && i < 3; i++) GlTsVert(i, GlV(&s, i), 32, 0);
            if (s.hub) {                        /* a fan: its hub against its vertices (the vertex records' 32 words) */
                const UInt32 *h = (const UInt32 *)s.hub, *b = (const UInt32 *)s.base;
                int same = 1, w;
                for (w = 0; w < 32 && same; w++) same = h[w] == b[w];
                LogF("TSH s%lu d%lu: hub 0x%08lX, vertices 0x%08lX, %lu of them (%s)", (unsigned long)gTs.swap,
                     (unsigned long)(gTs.k - 1), (unsigned long)s.hub, (unsigned long)s.base, cnt,
                     s.base == s.hub ? "the vertices start at the hub" :
                     same ? "the first vertex a copy of the hub" : "the hub apart from the vertices");
            }
        }
        if (tcl && s.ptrs) {
            gTcl.clip++;
            GlNote(c, 6, "T2: a clipped polygon ([59]/[60]) with the renderer's TCL bit set: not drawn");
            LEAVE(c);
            return;
        }
        /* the self-test before T2's first immediate draw of the boot, as before the first buffer draw (run 32): it
         * checks the SU's front face (S->vbFaceFlip), which this draw's cull mode reads below. Run 31 (2026-12-08):
         * with the test at the first buffer draw alone, a boot's first tcl 2 process culled its immediate draws by the
         * other face until then (R3xx GL Test's play 1 at 32 bpp, scenes 32-43 and 61, each run 30's picture of the
         * opposite face). Not for the read-back path (its buffer draw has asked already). Once a process: without
         * room for the region the test cannot run, and the buffer path asks again at its first draw. Without the ring
         * it cannot run at all (its draw is a Packet3), so the face these draws take is the start's, RV_FACE_FLIP:
         * iBook runs 27 and 28 (2026-12-26), where that was still 0, drew the same scenes' opposite faces for good */
        if (tcl && gGlRbTcl < 0 && S->vbTest == 0 && !gVbTestImm) {
            if (!RvHwRingReady()) {
                if (!gVbTestNoRing) {
                    gVbTestNoRing = 1;
                    LogF("ctx %lu: GL[%d]: T2: no ring, so the self-test that checks the SU's front face cannot run: "
                         "culled draws take it as %s", (unsigned long)c->id, n, GlFaceSays());
                }
            } else {
                gVbTestImm = 1;
                if (GlVbRegion()) GlVbSelfTest(c);
                else
                    LogF("ctx %lu: GL[%d]: T2: the vertex buffers' self-test cannot run before this process's first "
                         "immediate TCL draw (no room for the region): until a buffer draw runs it, culled draws take "
                         "the SU's front face as %s", (unsigned long)c->id, n, GlFaceSays());
            }
        }
        want = !(n & 1);                        /* even entries: unit 0 has a texture (caller note, summary) */
        t0 = c->glu[0].tex;
        if (want && !TexValid(t0, RV_TEX_MAGIC)) want = 0;
        two = GlUnits(c, want, &op, &g.rule, &unit1, &approx);
        c->glTwo = two;
        c->tex = want ? t0 : NULL;
        c->si[kQATag_TextureOp] = op;
        GlStateBlock(c, rctx, want && (c->glu[0].env == RV_GLENV_BLEND || c->glu[0].combine ||
                                       (unit1 && (c->glu[1].env == RV_GLENV_BLEND || c->glu[1].combine))));
        persp = bad = 0;                        /* P2c.1: a 1/w other than 1 anywhere: method C1 for the whole draw (T2:
                                                 * +0x3C is stale under TCL, and the GPU interpolates by its own w) */
        for (i = 0; i < nv && !tcl; i++) {
            int k = RvGlInvW(GlF(GlV(&s, i), RV_GLV_INVW));
            if (k < 0) bad = 1;
            else if (k) persp = 1;
        }
        if (bad) {
            persp = 0;
            c->glWBad++;
            if (ONCE(25, (UInt32)n))
                LogF("ctx %lu: GL[%d] %s: a vertex's 1/w is not a finite positive number: drawn with W = 1, colour and "
                     "fog screen-linear", (unsigned long)c->id, n, GlName(n));
        }
        if (persp) c->glWDraws++;
        lean = kLean(c) && !persp;              /* the lean layouts have no W */
        vOpaque = 1;                            /* every vertex's own alpha 1 (F6 then may leave blending off; T2's
                                                 * colour is packed, as the lean layouts') */
        for (i = 0; i < nv && vOpaque; i++) vOpaque = RvAlphaIsOne(GlF(GlV(&s, i), RV_GLV_COLOR + 12), lean || tcl);
        if (tcl) {                              /* T2: the key (no buffer, the colour packed by its rule here), the
                                                 * constants and viewport, the SU's culling; flat shading stays the
                                                 * CPU's (RvGlFlat: GL's provoking vertices, which a quad's split moves) */
            fm = GlTclFogM(c);
            if (fm < 0 || !GlTclState(c, rctx, fm)) {
                gTcl.noState++;
                GlNote(c, 7, "T2: a draw with the renderer's TCL bit set whose state gives no TCL constants (the state "
                             "block unreadable, alpha fog, or a value not finite): not drawn");
                LEAVE(c);
                return;
            }
            c->tclKey = RV_TCL_KEY(0, 0, fm);
            c->vbCull = RvVbCullMode(c->glFront, c->glCull, S->vbFaceFlip != 0);
            c->vbColCtl = R3D_GA_GOURAUD_ALL;
        }
        c->glW = persp;                         /* Prepare: the full layouts for this draw */
        g.lay = Prepare(c, want, 0, vOpaque, &g.op, NULL, -1);    /* (P1f: ATI's RAVE rules are not GL's) */
        c->glW = 0;
        c->tclKey = 0;
        if (g.lay < 0) {
            if (tcl) {
                gTcl.refused++;
                GlNote(c, 8, "T2: Prepare refused a draw with the renderer's TCL bit set (a layout without a TCL form, "
                             "as unit 0's GL_ADD has none): not drawn");
            }
            LEAVE(c);
            return;
        }
        g.c = c;
        g.s = &s;
        g.lean = tcl ? RV_TCL_KEY(0, 0, fm) : lean;     /* (T2: the TCL key, for RvLayDwords) */
        g.tcl = tcl;
        g.persp = persp;
        g.textured = RvLayBase(g.lay) != RV_LAY_G;          /* (Prepare draws Gouraud when the texture is missing) */
        g.flat = c->glShade == 1;
        g.two = RvLayBase(g.lay) == RV_LAY_L;   /* P2c.4: unit 1 drawn (L or LF; Prepare may have found it not resident) */
        if (g.two) c->glTwoDraws++;
        {                                       /* P2c.4: the census, what the application asked and what went */
            RvGlCenIn ci;
            ci.entry = n;
            ci.textured = want;
            ci.unit1 = unit1;
            ci.two = g.two;
            ci.persp = persp;
            ci.blendOn = c->glBlendOn;
            ci.alphaOn = c->alphaOn;
            ci.offsetFill = c->glPolyOn;
            for (i = 0; i < 2; i++) {
                ci.env[i] = c->glu[i].env;
                ci.combine[i] = c->glu[i].combine;
                ci.base[i] = c->glu[i].base;
            }
            ci.fog = c->fog.m;
            ci.blendSrc = c->si[kQATagGL_BlendSrc];
            ci.blendDst = c->si[kQATagGL_BlendDst];
            ci.depthFn = c->si[kQATag_ZFunction];
            ci.cull = c->glCull;
            GlCensusAdd(c, &ci);
        }
        hw = !g.flat && (tcl || !c->glCull) && (c->features & RV_F_PRIMS) != 0;    /* (T2: the SU culls) */
        if (tcl) {
            gTcl.draws++;
            if (fm != RV_TCL_FOG_NONE) gTcl.fog++;
            if (g.two) gTcl.two++;
        }
        switch (n) {
        case 47: case 48:                       /* GL_TRIANGLES: the last vertex provokes */
            for (i = 0; i + 2 < nv; i += 3) GlTri(&g, i, i + 1, i + 2, i + 2);
            break;
        case 51: case 52:                       /* GL_TRIANGLE_STRIP: the odd triangles turned back to the strip's facing */
            if (hw && GlHwPrim(&g, R3D_PRIM_TRIANGLE_STRIP, nv)) break;
            for (i = 0; i + 2 < nv; i++)
                if (i & 1) GlTri(&g, i + 1, i, i + 2, i + 2);
                else GlTri(&g, i, i + 1, i + 2, i + 2);
            break;
        case 53: case 54:                       /* GL_QUADS: two triangles each, the fourth vertex provoking */
            for (i = 0; i + 3 < nv; i += 4) {
                GlTri(&g, i, i + 1, i + 2, i + 3);
                GlTri(&g, i, i + 2, i + 3, i + 3);
            }
            break;
        case 55: case 56:                       /* GL_QUAD_STRIP: a triangle strip's order; quad k = 2k, 2k+1, 2k+3, 2k+2 */
            if (hw && GlHwPrim(&g, R3D_PRIM_TRIANGLE_STRIP, nv & ~1UL)) break;
            for (i = 0; i + 3 < nv; i += 2) {
                GlTri(&g, i, i + 1, i + 3, i + 3);
                GlTri(&g, i, i + 3, i + 2, i + 3);
            }
            break;
        default:                                /* fans, polygons and clipped polygons: a fan from vertex 0 */
            if (hw && GlHwPrim(&g, R3D_PRIM_TRIANGLE_FAN, nv)) break;
            for (i = 1; i + 1 < nv; i++)        /* a fan's provoking vertex is each triangle's last, a polygon's its first */
                GlTri(&g, 0, i, i + 1, (n == 49 || n == 50) ? i + 1 : 0);
            break;
        }
        LEAVE(c);
    }
}

/* ==== P2d (OPENGL.md "P2d as designed", "P2d step 0's answers"): vertex buffers ===================================
 * [30] grants space in a 2 MB region of the arena, this process's, round which the grants go as R200_3D's go round its
 * 18 buffers: a grant lives until the ring comes round to it, and before its space is handed out again the 3D engine
 * is waited for if it may still read it (gRvIdleCount, as TexQuiet). [31]/[32] and [12]/[13] draw with indices from a
 * grant: Prepare with the layout's buffer form (vbKey), then 3D_LOAD_VBPNTR and 3D_DRAW_INDX_2 through the ring. Step 0
 * (QEMU, 2026-12-01): with gestalt 1002 [7]'s bit 2 Apple's engine writes the buffers in the Radeon's
 * order, so the GPU fetches them as they are; and every vertex Quake III's draws referenced lay in the rasterizer's
 * range (Apple's engine clips first). What the buffer layouts cannot draw goes by the read-back path.
 * P2e (OPENGL.md "P2e as designed"): the grants Apple's engine writes are RAM, 2 MB of temporary memory mirroring the
 * region offset for offset, because its vertex routine is made for cacheable buffers (a dcbz ahead of each vertex, a
 * read-back of each position: run 25). P2e.1: each draw copies, before its packets, the vertices it references that no
 * earlier draw of its grant used, run by run (RvVbMarkNew, RvVbNextRun, RvCopyToVram's 64-bit stores), and the GPU
 * fetches the region as before. A vertex is not final at its first use: Apple's clipper writes its vertices past the
 * lock's, out of order, and reuses those slots after draws have used them, in the same GL call and under a later lock
 * appended to the grant (OPENGL.md "P2e.1's stale vertices, traced"). So a copy, once made, is never written again (a
 * draw the GPU has not fetched yet may read it), and P2e.2 draws each reference to a vertex an earlier draw used from a
 * fresh copy past the grant (GlVbSpill). Each grant has RV_VB_SLACK bytes after it for that dcbz. The prefs' "vbram 0",
 * or no temporary memory, gives P2d's grants in VRAM, which Apple's engine writes as the GPU reads them: there the
 * reused slots race the GPU, and nothing here can stop it */
enum { kVbWhyGl = 1, kVbWhyNovb, kVbWhyRing, kVbWhyFmt, kVbWhyFmt46, kVbWhyCount, kVbWhyBig, kVbWhyTest, kVbWhyLevel,
       kVbWhyOff, kVbWhyArena, kVbWhyIdle, kVbWhyOrder };

static UInt32 GlLE(UInt32 v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00UL) | ((v << 8) & 0xFF0000UL) | (v << 24);
}

/* a buffer's word as Apple's engine wrote it: in the Radeon's order (little-endian) under [7]'s bit 2, else as the CPU
 * stores it */
static UInt32 GlVbRd(const UInt8 *p, int le)
{
    UInt32 w = *(const UInt32 *)p;
    return le ? GlLE(w) : w;
}

static float GlVbRdF(const UInt8 *p, int le)
{
    union { UInt32 u; float f; } x;
    x.u = GlVbRd(p, le);
    return x.f;
}

static void GlVbAdd(UInt32 *kb, UInt32 *bytes, UInt32 n)
{
    *bytes += n;
    *kb += *bytes >> 10;
    *bytes &= 1023UL;
}

/* the region, at the first grant of the process, or at T2's first immediate draw of the boot if that comes first (its
 * self-test needs the region: GlDraw, run 32): freed with the process's other VRAM (R3RaveTerm, SweepDead). And
 * P2e's RAM beside it, with P2e.1's map, unless the prefs say "vbram 0": temporary memory only (DeferBlock's rule
 * inside a call: [30] comes inside Apple's engine), locked, freed with the process. Without them the grants are the
 * region's, as P2d's */
static Boolean GlVbRegion(void)
{
    UInt32 off;
    const char *where = "VRAM, as P2d's (the prefs' \"vbram 0\")";
    if (gVbOff) return true;
    if (!HeadLook()) return false;              /* 2026-12-27: a grant can come before its frame's start, and a second
                                                 * display since the last one: not into its picture */
    off = RvAllocGet(&S->alloc, kVbRegion, 4096, gPSN.highLongOfPSN, gPSN.lowLongOfPSN, RV_AK_VB, 0);
    if (!off) return false;
    gVbOff = off;
    gVbCpu = (UInt8 *)(gRvVRAM + off);
    gVbTop = 0;
    gVbHead = gVbN = 0;
    gVbWalk = gPrefVbWalk;                      /* the walk this process keeps (a mode changed mid-process would find
                                                 * the other's table) */
    gVbWalkChk = gVbWalk == 2 && S->dryRun;
    gVbApp = gVbCpu;
    if (gPrefVbRam) {
        UInt8 *p = (UInt8 *)DeferBlock(kVbRegion + 32UL, &gVbRamH, 0);
        UInt8 *u = p ? (UInt8 *)DeferBlock(kVbRegion / 32UL, &gVbUsedH, 0) : NULL;
        if (p && !u) {
            DeferBlockFree(p, gVbRamH);
            gVbRamH = NULL;
            p = NULL;
        }
        if (p) {
            gVbRam = (UInt8 *)(((UInt32)p + 31UL) & ~31UL);
            gVbUsed = u;
            memset(gVbUsed, 0, kVbRegion / 32UL);
            gVbApp = gVbRam;
            where = "RAM (P2e)";
            if (S->dryRun && (gVbRef = (UInt8 *)DeferBlock(kVbRegion / 32UL, &gVbRefH, 0)) != NULL) {
                UInt32 i;
                for (i = 0; i < kVbRegion / 128UL; i++) ((UInt32 *)gVbRef)[i] = 0;
                if ((gVbShadow = (UInt8 *)DeferBlock(kVbRegion, &gVbShadowH, 0)) == NULL) {
                    DeferBlockFree(gVbRef, gVbRefH);
                    gVbRef = NULL;
                    gVbRefH = NULL;
                } else if (gPrefVbTrace && (gVbTr = (RvVbTrace *)DeferBlock(sizeof(RvVbTrace), &gVbTrH, 0)) != NULL) {
                    memset(gVbTr, 0, sizeof(RvVbTrace));    /* the trace (vbtrace 1) */
                }
            }
        } else {
            where = "VRAM, as P2d's: no 2 MB and 64 KB of temporary memory";
        }
    }
    LogF("P2d: this process's vertex buffers: VRAM 0x%08lX-0x%08lX (2 MB of the arena), the self-test's in its last 8 KB; "
         "arena free %lu KB", (unsigned long)off, (unsigned long)(off + kVbRegion - 1),
         (unsigned long)(RvAllocFreeBytes(&S->alloc) >> 10));
    if (gVbRam)
        LogF("P2e: the grants are %s, 2 MB of temporary memory at 0x%08lX; P2e.1: each draw copies into the region, "
             "which the GPU fetches, the vertices it references that no earlier draw used (a 64 KB map at 0x%08lX); %lu "
             "bytes after each grant for Apple's dcbz ahead%s", where, (unsigned long)gVbRam, (unsigned long)gVbUsed,
             (unsigned long)RV_VB_SLACK,
             !S->dryRun ? "" : !gVbRef ? "; the dry run's check cannot follow each vertex's uses: no 2 MB more of "
             "temporary memory" : gVbTr ? "; the dry run's check follows each vertex's uses (2 MB more and a 64 KB map), "
             "and the trace (vbtrace 1) each vertex's draws" : gPrefVbTrace ? "; the dry run's check follows each "
             "vertex's uses (2 MB more and a 64 KB map); the trace (vbtrace 1) has no temporary memory: off" :
             "; the dry run's check follows each vertex's uses (2 MB more and a 64 KB map)");
    else
        LogF("P2e: the grants are %s; %lu bytes after each", where, (unsigned long)RV_VB_SLACK);
    LOGV(("P2e.2's walk: %s", !gVbWalk ? "every grant record at each call, as built through 6b4be7a (the prefs' \"vbwalk "
          "0\")" : gVbWalkChk ? "short, and checked at every call against the walk as built through 6b4be7a (\"vbwalk 2\", "
          "a dry run)" : gVbWalk == 2 ? "short; its check (\"vbwalk 2\") runs in a dry run only" : "short (from the oldest "
          "record to the first past the space; each turn gives up the records the turn before left)"));
    return true;
}

/* HOSTTEST-BEGIN vbwalk */
/* P2e.2's walk (since hardware run 29's rerun). Both callers give up
 * space from the ring's top up: GlVbRoom a new grant's (from 0 once the ring comes round), GlVbSpill a draw's fresh
 * copies. Each starts where the last one stopped, so everything below the top has been given up in this turn. The
 * records of the turn before that are still live therefore lie at or past the top, in grant order, which is the order
 * of their offsets, and this turn's records follow them, below the top. The one exception was a turn's leftovers:
 * records two turns old, past the point where the last turn came round, which that turn never reached. So each turn
 * now gives those up as it comes round (GlVbRoom). The walk can then stop at the first record past the space, or at
 * this turn's first: it reads the records it gives up and one more. The walk as built through 6b4be7a (vbwalk 0) read
 * every record: about 200-255 a call in Quake III on route A (the rerun), about 4.5 times as many under TCL (TCL.md
 * section 12 item 4) */

/* the short walk's check, in a dry run (vbwalk 2), once it has given up what it gives up: the walk as built through
 * 6b4be7a would give up nothing more (no live record's space [at, top) meets [a0, a1)), a0 is the ring's top, and the
 * live records lie in the ring's order: from the oldest their offsets rise, each past the space of the one before, with
 * at most one fall (this turn's first grant), and none after it reaches past a0 */
static void GlVbWalkCheck(UInt32 a0, UInt32 a1)
{
    int i, k, falls = 0, order = 1, seen = 0;
    UInt32 at = 0, top = 0;
    gVb.chkWalks++;
    if (a0 != gVbTop) gVb.chkTop++;
    for (i = 0, k = gVbHead; i < gVbN; i++, k = (k + 1) % kVbGrantsMax) {
        const RvVbGrant *g = &gVbG[k];
        if (!g->end) continue;
        if (g->top > a0 && g->at < a1) gVb.chkMiss++;     /* the walk as built would have given it up */
        if (seen && g->at < at) falls++;
        else if (seen && g->at < top) order = 0;            /* inside the space of the record before it */
        if (falls && g->top > a0) order = 0;                /* this turn's, reaching past the top */
        at = g->at;
        top = g->top;
        seen = 1;
    }
    if (falls > 1 || !order) gVb.chkOrder++;
}

/* a grant given up: the 3D engine waited for first, once a walk, if the grant was drawn since this copy last saw the
 * engine idle (a frame's start does not guarantee that: RingSettle marks a ring done once the CP has read it) */
static Boolean GlVbGiveUp(RvVbGrant *g, int *waited)
{
    if (g->drawn && g->idle == gRvIdleCount && !*waited) {
        if (!WaitIdle3D()) return false;
        *waited = 1;
        gVb.waits++;
    }
    g->end = 0;
    gVb.gaveUp++;
    return true;
}

/* the grants whose space [a0, a1) overwrites are given up (GlVbGiveUp), a0 being the ring's top (both callers); the
 * oldest records that are given up leave the table. The short walk stops at the first live record that starts past the
 * space or below a0 (this turn's); vbwalk 0 reads every record, as built through 6b4be7a */
static Boolean GlVbReclaim(UInt32 a0, UInt32 a1)
{
    int i, k, waited = 0, n = gVbN;
    UInt32 read;
    if (!gVbWalk) {
        for (i = 0, k = gVbHead; i < n; i++, k = (k + 1) % kVbGrantsMax) {
            RvVbGrant *g = &gVbG[k];
            if (!g->end || g->top <= a0 || g->at >= a1) continue;  /* top: P2e.2's copies past it are its too */
            if (!GlVbGiveUp(g, &waited)) return false;
        }
        read = (UInt32)n;
    } else {
        for (i = 0, k = gVbHead; i < n; i++, k = (k + 1) % kVbGrantsMax) {
            RvVbGrant *g = &gVbG[k];
            if (!g->end) continue;
            if (g->at >= a1 || g->at < a0) break;   /* past the space, or this turn's first: nothing after it meets it */
            if (!GlVbGiveUp(g, &waited)) return false;
        }
        read = (UInt32)(i < n ? i + 1 : n);
    }
    gVb.walks++;
    gVbWalkRead += (double)(long)read;
    if (read > gVb.walkMax) gVb.walkMax = read;
    while (gVbN && !gVbG[gVbHead].end) { gVbHead = (gVbHead + 1) % kVbGrantsMax; gVbN--; }
    if (gVbWalkChk) GlVbWalkCheck(a0, a1);
    return true;
}

/* a full table: its oldest record goes (a draw naming it later is not drawn: GlVbGrantOf finds nothing), so its draws must
 * be done before its space can be handed out without it */
static Boolean GlVbDropOldest(void)
{
    RvVbGrant *g = &gVbG[gVbHead];
    if (g->end && g->drawn && g->idle == gRvIdleCount) {
        if (!WaitIdle3D()) return false;
        gVb.waits++;
    }
    gVbHead = (gVbHead + 1) % kVbGrantsMax;
    gVbN--;
    gVb.drops++;
    return true;
}

/* room for a grant of bytes at the ring's top, at *at. The ring comes round first if they do not fit before the
 * self-test's 8 KB, and the short walk then gives up what the turn before left past the point where this turn came
 * round. Then the grants the room overwrites are given up, and a full table drops its oldest record. Returns false if
 * the 3D engine did not go idle (the engine is off then) */
static Boolean GlVbRoom(UInt32 bytes, UInt32 *at)
{
    if (gVbTop + bytes > kVbRegion - kVbTestBytes) {    /* the ring comes round */
        if (gVbWalk) {
            UInt32 n = gVb.gaveUp;
            if (!GlVbReclaim(gVbTop, kVbRegion)) return false;
            gVb.left += gVb.gaveUp - n;
        }
        gVbTop = 0;
        gVb.turns++;
    }
    *at = gVbTop;
    return GlVbReclaim(*at, *at + bytes) && (gVbN < kVbGrantsMax || GlVbDropOldest());
}
/* HOSTTEST-END vbwalk */

/* the live grant a draw names: by its exact start, the newest first (every draw in P2a's captures named the grant just
 * made) */
static RvVbGrant *GlVbGrantOf(UInt32 vb)
{
    int i;
    UInt32 off;
    if (!gVbApp || vb < (UInt32)gVbApp || vb >= (UInt32)gVbApp + kVbRegion) return NULL;
    off = vb - (UInt32)gVbApp;
    for (i = gVbN - 1; i >= 0; i--) {
        RvVbGrant *g = &gVbG[(gVbHead + i) % kVbGrantsMax];
        if (g->end && g->at == off) return g;
    }
    return NULL;
}

/* [30](rctx, format, UInt32 *count): space for *count vertices of a format 1-3, the full count or nothing (a smaller
 * count sends Apple's engine down its own path anyway: caller note section 4). The code's bit 31 is gestalt 1002 [7]'s
 * bit 2: the vertices will be written in the Radeon's order, which the GPU fetches as it is. Refused, each reason
 * logged once: RV_F_NOVB; no ring (F5, the CP refused for the boot); formats 4-6 (R200_3D's without TCL); a code
 * without bit 31 (a prefs' gl7 line without bit 2: big-endian vertices, which the fetch would read byte-reversed: the
 * independent review of P2d, F1); a count of 0 or over 256 KB; a failed self-test; below task level; the engine off;
 * no room in the arena. T2: with the renderer's TCL bit set (rctx) Apple's engine writes codes 1-3 in the TCL layout,
 * at the TCL strides (RvTclStride: TCL.md section 10 item 6, capture B), and asks no code 4-6; the grant keeps room for
 * today's larger stride all the same, as capture B's did, so a layout that ever differed could not reach the next */
static long GlVbGrant(RvCtx *c, long rctx, long fmtArg, UInt32 *count, Boolean show)
{
    static const char *const kWhy[14] = { "", "not an OpenGL context", "RV_F_NOVB",
        "the buffers' draws need the CP's ring (F5), which is off or refused this boot", "not a format",
        "formats 4-6 (fog and specular) need TCL, as R200_3D's do; under TCL, projective (not drawn)", "a count of 0",
        "over 256 KB", "the self-test failed this boot", "below task level", "the engine is off", "no 2 MB of the arena",
        "the 3D engine did not go idle",
        "the code has no bit 31, so Apple's engine would write it big-endian (a prefs' gl7 line without bit 2)" };
    UInt32 fmt = (UInt32)fmtArg & 0x7FFFFFFFUL, want = GlPtrOK(count) ? *count : 0, tcl = (UInt32)GlTclOn(rctx),
           room = (UInt32)RvVbStride(fmt) * 4UL, stride = tcl ? (UInt32)RvTclStride(fmt) * 4UL : room;
    int why = 0;
    long p = 0;
    if (GlPtrOK(count)) *count = 0;
    if (gHk.on) {                               /* P2g: the grants asked for inside a frame and outside one */
        if (c && c->glFrame) gHkSec.grantsIn++;
        else gHkSec.grantsOut++;
    }
    if (!c || !c->gl) why = kVbWhyGl;
    else if (c->features & RV_F_NOVB) why = kVbWhyNovb;
    else if (!(c->features & RV_F_RING) || !S || S->ring.failed) why = kVbWhyRing;
    else if (!stride) why = fmt >= 4 && fmt <= 6 ? kVbWhyFmt46 : kVbWhyFmt;
    else if (!((UInt32)fmtArg & 0x80000000UL)) why = kVbWhyOrder;
    else if (!want) why = kVbWhyCount;
    else if (want > kVbMaxGrant / room) why = kVbWhyBig;
    else if (S->vbTest < 0) why = kVbWhyTest;
    else if (CurrentExecutionLevel() != kTaskLevel) why = kVbWhyLevel;
    else if (!Ready()) why = kVbWhyOff;
    if (!why) {
        ENTER(c);
        if (!GlVbRegion()) {
            why = kVbWhyArena;
        } else {
            UInt32 bytes = RvVbSpace(want * room), at;      /* P2e: and the slack for Apple's dcbz ahead */
            if (!GlVbRoom(bytes, &at)) {
                why = kVbWhyIdle;
            } else {
                RvVbGrant *g = &gVbG[(gVbHead + gVbN) % kVbGrantsMax];
                g->at = at;
                g->end = at + want * stride;
                g->top = g->end;
                g->stride = stride;
                g->fmt = fmt;
                g->tcl = tcl;
                g->idle = gRvIdleCount;
                g->drawn = 0;
                if (tcl) gVb.tclGrants++;
                if (gVbUsed)                    /* P2e.1: no vertex of this space used yet (at and bytes are multiples
                                                 * of 32: whole bytes of the map) */
                    memset(gVbUsed + (at >> 5), 0, bytes >> 5);
                if (gVbRef) {                   /* the dry run's check, its own map: no vertex referenced yet */
                    UInt32 i;
                    for (i = at >> 5; i < (at + bytes) >> 5; i++) gVbRef[i] = 0;
                }
                gVbN++;
                if ((UInt32)gVbN > gVb.recMax) gVb.recMax = (UInt32)gVbN;
                gVbTop = at + bytes;
                gVbFrameBytes += bytes;
                gVb.grants++;
                GlVbAdd(&gVb.kb, &gVb.bytes, bytes);
                *count = want;
                p = (long)(gVbApp + at);
            }
        }
        LEAVE(c);
    }
    if (why) {
        gVb.refused++;
        if (show || ONCE(34, (UInt32)why))
            LogF("    [30] format 0x%lX, %lu vertices: refused (%s)", (unsigned long)fmtArg, (unsigned long)want,
                 kWhy[why]);
    } else if (show) {
        LogF("    [30] format %lu (%lu bytes a vertex%s), %lu given at 0x%08lX (%s 0x%08lX)", (unsigned long)fmt,
             (unsigned long)stride, tcl ? ", the TCL layout: the renderer's TCL bit is set" : "", (unsigned long)want,
             (unsigned long)p, gVbRam ? "RAM; copied to VRAM" : "VRAM", (unsigned long)(gVbOff + (UInt32)p - (UInt32)gVbApp));
    }
    return p;
}

/* [19](dc, buffer, count): how many of a grant's vertices were used, a statistic (Apple's engine sends it for its last
 * buffer just before its next [30]: step 0) */
static void GlVbDone(long vb, long used)
{
    RvVbGrant *g = GlVbGrantOf((UInt32)vb);
    if (g && used > 0 && (UInt32)used * g->stride <= g->end - g->at) GlVbAdd(&gVb.usedKb, &gVb.usedBytes, (UInt32)used * g->stride);
}

/* the polygon modes from the GL state block (+0x21C front, +0x220 back): [31]/[32] are not told (their third argument
 * is always 2). Fill both, or not drawn yet (P2c's, as GlDraw's) */
static int GlVbFill(long rctx)
{
    const UInt8 *s;
    if (!GlPtrOK((const void *)rctx)) return 1;
    s = *(const UInt8 *const *)(rctx + RV_GLS_STATE);
    if (!GlPtrOK(s)) return 1;
    return *(const UInt32 *)(s + RV_GLS_OFS_PMODE_F) == RV_GL_FILL && *(const UInt32 *)(s + RV_GLS_OFS_PMODE_B) == RV_GL_FILL;
}

/* one buffer vertex as the 128-byte vertex the immediate entries take (RvGlVertex's fields: the window position, 1/w,
 * the colour as four floats, each unit's s/w, t/w and q). The colour word reads 0xAARRGGBB in either order. T2, tcl: a
 * TCL layout's vertex as Apple's engine fills an immediate one under the TCL bit (TCL.md section 10 item 6): the object
 * position (x, y, z, 1) at +0x00, the colour at +0x10, each unit's (s, t) with q = 1, from XYZ at +0, the colour word
 * at +12 and (s, t) at +16 and +24 (RvTclArrays) */
static void GlVbTo128(UInt8 *d, const UInt8 *s, UInt32 fmt, int le, int tcl)
{
    union { UInt32 u; float f; } x;
    UInt32 col = GlVbRd(s + (tcl ? 12 : 16), le);
    int i;
    for (i = 0; i < 32; i++) ((UInt32 *)d)[i] = 0;
#define GL_WRF(off, v) (x.f = (v), *(UInt32 *)(d + (off)) = x.u)
    if (tcl) {
        GL_WRF(RV_GLV_OBJ, GlVbRdF(s, le));
        GL_WRF(RV_GLV_OBJ + 4, GlVbRdF(s + 4, le));
        GL_WRF(RV_GLV_OBJ + 8, GlVbRdF(s + 8, le));
        GL_WRF(RV_GLV_OBJ + 12, 1.0f);
        GL_WRF(RV_GLV_COLOR, (float)((col >> 16) & 0xFFUL) / 255.0f);
        GL_WRF(RV_GLV_COLOR + 4, (float)((col >> 8) & 0xFFUL) / 255.0f);
        GL_WRF(RV_GLV_COLOR + 8, (float)(col & 0xFFUL) / 255.0f);
        GL_WRF(RV_GLV_COLOR + 12, (float)((col >> 24) & 0xFFUL) / 255.0f);
        if (fmt == 1 || fmt == 2) {
            GL_WRF(RV_GLV_S0, GlVbRdF(s + 16, le));
            GL_WRF(RV_GLV_S0 + 4, GlVbRdF(s + 20, le));
            GL_WRF(RV_GLV_S0 + 12, 1.0f);
        }
        if (fmt == 1) {
            GL_WRF(RV_GLV_S1, GlVbRdF(s + 24, le));
            GL_WRF(RV_GLV_S1 + 4, GlVbRdF(s + 28, le));
            GL_WRF(RV_GLV_S1 + 12, 1.0f);
        }
        return;
    }
    GL_WRF(RV_GLV_WIN, GlVbRdF(s, le));
    GL_WRF(RV_GLV_WIN + 4, GlVbRdF(s + 4, le));
    GL_WRF(RV_GLV_WIN + 8, GlVbRdF(s + 8, le));
    GL_WRF(RV_GLV_INVW, GlVbRdF(s + 12, le));
    GL_WRF(RV_GLV_COLOR, (float)((col >> 16) & 0xFFUL) / 255.0f);
    GL_WRF(RV_GLV_COLOR + 4, (float)((col >> 8) & 0xFFUL) / 255.0f);
    GL_WRF(RV_GLV_COLOR + 8, (float)(col & 0xFFUL) / 255.0f);
    GL_WRF(RV_GLV_COLOR + 12, (float)((col >> 24) & 0xFFUL) / 255.0f);
    if (fmt == 1 || fmt == 2) {
        GL_WRF(RV_GLV_S0, GlVbRdF(s + 20, le));
        GL_WRF(RV_GLV_S0 + 4, GlVbRdF(s + 24, le));
        GL_WRF(RV_GLV_S0 + 12, GlVbRdF(s + 12, le));
    }
    if (fmt == 1) {
        GL_WRF(RV_GLV_S1, GlVbRdF(s + 28, le));
        GL_WRF(RV_GLV_S1 + 4, GlVbRdF(s + 32, le));
        GL_WRF(RV_GLV_S1 + 12, GlVbRdF(s + 36, le));
    }
#undef GL_WRF
}

/* the read-back path (OPENGL.md "P2d as designed", 6): unit 0's ADD (its colour goes in colour 1), a draw while the ring
 * is off, every draw after a failed self-test. The referenced vertices read from the grant (P2e's RAM; P2d's VRAM grants
 * uncached: slow, counted), made into 128-byte vertices, a list of triangles each ending with GL's provoking vertex
 * (RvVbListAt; a quad's two end with its fourth), drawn by GlDraw ([47]/[48] GL_TRIANGLES) with everything it applies */
static void GlVbReadBack(RvCtx *c, long rctx, const RvVbGrant *g, const void *idx, UInt32 type, long bias, UInt32 cnt,
                         UInt32 prim, int textured)
{
    UInt32 np = RvVbListCount(prim, cnt), k, e[4], t[2][3], nt, i, j, nv = 0;
    int le = (gGlEng7 != 0xFFFFFFFFUL && (gGlEng7 & 4UL)) ? 1 : 0;
    const UInt8 *base = gVbApp + g->at;
    if (!gVbRb) gVbRb = (UInt8 *)DeferBlock(kVbRbVerts * 128UL, &gVbRbH, 0);   /* inside a draw call: no NewPtr (the
                                                 * independent review of P2d; P1f's): freed with the process */
    if (!gVbRb) { GlNote(c, 5, "the read-back path has no temporary memory for its vertices: the buffer draw is not drawn");
                  return; }
    for (k = 0; k < np; k++) {
        if (RvVbListAt(prim, k, e) == 4) {
            t[0][0] = e[0]; t[0][1] = e[1]; t[0][2] = e[3];
            t[1][0] = e[1]; t[1][1] = e[2]; t[1][2] = e[3];
            nt = 2;
        } else {
            t[0][0] = e[0]; t[0][1] = e[1]; t[0][2] = e[2];
            nt = 1;
        }
        for (i = 0; i < nt; i++) {
            for (j = 0; j < 3; j++)
                GlVbTo128(gVbRb + 128UL * nv++, base + (RvVbIdx(idx, type, t[i][j]) - (UInt32)bias) * g->stride, g->fmt, le,
                          (int)g->tcl);
            if (nv + 3 > kVbRbVerts) {
                gGlRbTcl = (int)g->tcl;         /* T2: GlDraw draws them as the grant holds them */
                GlDraw(textured ? 48 : 47, c, rctx, (long)gVbRb, (long)nv, 2, 0);
                gGlRbTcl = -1;
                nv = 0;
            }
        }
    }
    if (nv) {
        gGlRbTcl = (int)g->tcl;
        GlDraw(textured ? 48 : 47, c, rctx, (long)gVbRb, (long)nv, 2, 0);
        gGlRbTcl = -1;
    }
}

/* ---- P2e's instrument (OPENGL.md "P2e as designed", 6), once a boot after the self-test's verdict: what a dcbz, a
 * load, a store and a vertex as Apple's routine writes one cost in the region and in RAM, and what RvCopyToVram costs.
 * Each figure is the least of kCostPasses passes, so an interrupt in one pass does not count -------------------------- */
#define kCostPasses 3
enum { kCostDcbz, kCostLoad, kCostStore, kCostStore8, kCostVertex, kCostOps };

static void GlDcbz(volatile UInt8 *p)
{
    __asm__ volatile("dcbz 0,%0" : : "r"(p) : "memory");
}

static void GlStwbrx(volatile UInt32 *p, UInt32 v)
{
    __asm__ volatile("stwbrx %0,0,%1" : : "r"(v), "r"(p) : "memory");
}

/* n vertices as Apple's routine writes format 2 in the Radeon's order (run 25's analysis, section 6): a dcbz 64 bytes
 * ahead, x, y, z and 1/w stored, each read back and stored byte-reversed (fragment 0x3CF68), a dcbz 84 bytes ahead
 * (0x3D3C4), then the colour, s and t. 28 bytes a vertex; the last dcbz reaches 0x54 + 31 bytes past the last start */
static void GlCostVerts(volatile UInt8 *b, UInt32 n)
{
    UInt32 k, j;
    for (k = 0; k < n; k++) {
        volatile UInt8 *p = b + 28UL * k;
        volatile UInt32 *w = (volatile UInt32 *)p;
        GlDcbz(p + 0x40);
        w[0] = 0x3F800000UL;
        w[1] = 0x40000000UL;
        w[2] = 0x3F000000UL;
        w[3] = 0x3F800000UL;
        for (j = 0; j < 4; j++) GlStwbrx(&w[j], w[j]);
        GlDcbz(p + 0x54);
        w[4] = 0xFF8040C0UL;
        w[5] = 0x3E800000UL;
        w[6] = 0x3F400000UL;
    }
}

/* one operation n times from b (32-byte aligned, 4 KB there): the least of the passes, in timebase ticks */
static UInt32 GlCostRun(int op, volatile UInt8 *b, UInt32 n)
{
    volatile UInt32 *w = (volatile UInt32 *)b;
    volatile double *d = (volatile double *)b;
    UInt32 best = 0xFFFFFFFFUL, pass, i, t0, t, sum = 0;
    for (pass = 0; pass < kCostPasses; pass++) {
        t0 = RvTB();
        switch (op) {
        case kCostDcbz: for (i = 0; i < n; i++) GlDcbz(b + 32UL * i); break;
        case kCostLoad: for (i = 0; i < n; i++) sum += w[i]; break;
        case kCostStore: for (i = 0; i < n; i++) w[i] = i; break;
        case kCostStore8: for (i = 0; i < n; i++) d[i] = 0.5; break;
        default: GlCostVerts(b, n); break;
        }
        t = RvTB() - t0;
        if (t < best) best = t;
    }
    gVbCostSink += sum;
    return best;
}

/* ticks for n operations as nanoseconds an operation, to a tenth */
static void GlNs(char *o, int cap, UInt32 ticks, UInt32 n)
{
    double v = (double)ticks * gUsPerTB * 10000.0 / (double)(n ? n : 1);
    UInt32 t = v > 2.0e9 ? 2000000000UL : (UInt32)(long)(v + 0.5);
    (void)RvFmt(o, cap, "%lu.%lu", (unsigned long)(t / 10), (unsigned long)(t % 10));
}

/* the region's test area (its last 8 KB: the self-test's vertices, after its verdict) and RAM: P2e's mirror of the
 * same area, else 8 KB of temporary memory for the measurement */
static void GlVbCosts(void)
{
    static const UInt32 kN[2][kCostOps] = { { 32, 256, 1024, 512, 128 }, { 128, 1024, 1024, 512, 128 } };
    UInt32 vOff = kVbRegion - kVbTestBytes, tk[2][kCostOps], cp = 0xFFFFFFFFUL, pass, t0, t, mbs = 0;
    UInt8 *ram = NULL, *blk = NULL;
    Handle h = NULL;
    char f[2][kCostOps][16], kb[16];
    int i, m;
    if (!gVbCpu || !RvEngineOn()) return;
    if (gVbRam) ram = gVbRam + vOff;
    else if ((blk = (UInt8 *)DeferBlock(4096UL + 32UL, &h, 0)) != NULL) ram = (UInt8 *)(((UInt32)blk + 31UL) & ~31UL);
    for (i = 0; i < kCostOps; i++) {
        tk[0][i] = GlCostRun(i, (volatile UInt8 *)(gVbCpu + vOff), kN[0][i]);
        tk[1][i] = ram ? GlCostRun(i, (volatile UInt8 *)ram, kN[1][i]) : 0;
    }
    if (ram)
        for (pass = 0; pass < kCostPasses; pass++) {
            t0 = RvTB();
            RvCopyToVram(gVbOff + vOff, ram, 4096UL);
            t = RvTB() - t0;
            if (t < cp) cp = t;
        }
    for (m = 0; m < 2; m++)
        for (i = 0; i < kCostOps; i++) GlNs(f[m][i], (int)sizeof(f[m][i]), tk[m][i], kN[m][i]);
    GlNs(kb, (int)sizeof(kb), ram ? cp : 0, 4);
    if (ram && cp && gUsPerTB > 0.0) mbs = (UInt32)(long)(4096.0 / ((double)cp * gUsPerTB));
    LogF("P2e: the costs here, in ns, each the least of %d passes%s: VRAM (the region): a dcbz %s, a 32-bit load %s, a "
         "32-bit store %s, a 64-bit store %s, a vertex as Apple's routine writes one %s; RAM%s: %s, %s, %s, %s, %s; "
         "RvCopyToVram from RAM into the region %s a KB (%lu MB/s)", kCostPasses,
         S->dryRun ? " (A DRY RUN: the region is RAM here, so these say nothing about the card)" : "",
         f[0][0], f[0][1], f[0][2], f[0][3], f[0][4], ram ? "" : " (no temporary memory: not measured)", f[1][0],
         f[1][1], f[1][2], f[1][3], f[1][4], kb, (unsigned long)mbs);
    if (blk) DeferBlockFree(blk, h);
}

/* P2e's check, in a dry run only (OPENGL.md "P2e as designed", 5): each vertex this draw references, compared between
 * the grant's RAM and the region after the copy. P2e.1's copy takes each vertex at its first use, so a difference means
 * Apple's engine changed a vertex after a draw had used it. The first four are logged with both.
 * The first QEMU run of Quake III, on P2e's copy, found differences (OPENGL.md "P2e as built"), so in a dry run the
 * check also keeps:
 * - the last 8 buffer draws (grant, referenced range, what each copied), dumped with the first 6 draws that find a
 *   difference, so what Apple's engine rewrote can be read against its draws;
 * - how many differing vertices lie on the window's edges, before and after: the clipper's output;
 * - the bytes a copy of each draw's whole referenced range would move (a design that never copies in place);
 * - once a process, the renderer record's words that point into the grant. Quake III's run found one, +0x1A6C, the
 *   grant's start: Apple's write pointer (OpenGLEngine's rctx+0x798, hardware run 25) is in Apple's engine's
 *   own context, not in this record */
typedef struct { UInt32 at, mn, mx, cnt, newv, nb; long bias; int n; } RvVbHist;
static RvVbHist gVbHist[8];
static UInt32 gVbHistN = 0, gVbScanned = 0, gVbDiffDraws = 0, gVbEdgeOld = 0, gVbEdgeNew = 0, gVbSpanKb = 0,
              gVbSpanBytes = 0;
/* - with the map and the shadow (gVbRef, gVbShadow): each reference sorted by whether an earlier draw of the grant used
 *   the vertex. A first reference that differs: the copy took the vertex before Apple's engine wrote it, which only a
 *   copy ahead of the draws suffers. A vertex that differs from what its last draw found: Apple's engine rewrote it
 *   after a draw had used it, which a GPU fetching Apple's own memory (P2d's VRAM grants, a GART's pages) would race */
static UInt32 gVbFirst = 0, gVbFirstDiff = 0, gVbAgain = 0, gVbRewrite = 0, gVbRewriteEdge = 0, gVbStale = 0,
              gVbRewriteDraws = 0;
/* - and when the draws move on to a newer grant, every vertex a draw of the one before used, against what its last draw
 *   found: Apple's engine writing over a vertex after its last draw, which no later reference would show (a clipper
 *   vertex is drawn once) */
static UInt32 gVbLastAt = 0xFFFFFFFFUL, gVbLastEnd = 0, gVbLastStride = 0, gVbEndScans = 0, gVbEndUsed = 0,
              gVbEndOver = 0, gVbEndEdge = 0, gVbEndGrants = 0;
/* - P2e.1's map against the check's own (gVbRef, set from the draws' indices alone): after each draw's copy, every vertex
 *   it references marked used and none left marked for the copy; at each grant's end, the two maps alike vertex for
 *   vertex */
static UInt32 gVbUnmarked = 0, gVbMapDiff = 0;

static int GlVbOnEdge(const UInt8 *p, int le, int w, int h);

static int GlVbBit(const UInt8 *map, UInt32 o)
{
    return (map[o >> 5] >> ((o >> 2) & 7UL)) & 1;
}

/* ---- the stale vertices' trace (gVbTr, "vbtrace 1" in a dry run; its comment at the top of this file) ---- */

/* this draw's record: its serial, the GL call it came in (P2g's shadow stack's top frame; none without "gltime 1"), the
 * lock then, the GL calls returned before it */
static RvVbTrDraw *GlVbTrDraw(const RvVbGrant *g, long bias, UInt32 cnt, UInt32 mn, UInt32 mx, UInt32 newv, UInt32 mode)
{
    RvVbTrace *T = gVbTr;
    RvVbTrDraw *d = &T->ring[++T->serial % kVbTrRing];
    int k;
    d->serial = T->serial;
    d->t0 = 0;
    d->j = 0xFFFFFFFFUL;
    d->a2 = 0;
    if (gHk.on && gHkB && gHk.sp != (UInt32)&gHkB->stack[0]) {
        const RvHkFrame *top = (const RvHkFrame *)(gHk.sp - RV_HK_FRAME);
        d->t0 = top->t0;
        d->j = ((const RvHkRec *)top->rec)->index;
        d->a2 = top->a2;
    }
    d->lockSeq = T->lockSeq;
    d->lockCnt = T->lockCnt;
    d->locked = T->locked;
    d->cnt = cnt;
    d->mn = mn;
    d->mx = mx;
    d->newv = newv;
    d->at = g->at;
    d->mode = mode;
    d->stride = g->stride;
    d->bias = bias;
    for (k = 0; k <= RV_HK_KINDS; k++) d->done[k] = T->done[k];
    T->curSame = T->curOther = 0;
    return d;
}

/* a draw's record by its serial: NULL for 0 (no draw used the vertex) or a draw the ring no longer holds */
static const RvVbTrDraw *GlVbTrRec(UInt32 serial)
{
    const RvVbTrDraw *d;
    if (!serial || serial + kVbTrRing <= gVbTr->serial) return NULL;
    d = &gVbTr->ring[serial % kVbTrRing];
    return d->serial == serial ? d : NULL;
}

static const char *GlVbTrFn(UInt32 j)
{
    if (j == 0xFFFFFFFFUL) return "no timed GL call";
    if (!gHkB || j >= gHkB->n) return "?";
    return gHkB->name[j];
}

static UInt32 GlVbTrDone(const RvVbTrDraw *d)
{
    UInt32 s = 0;
    int k;
    for (k = 0; k <= RV_HK_KINDS; k++) s += d->done[k];
    return s;
}

/* f in fixed point with dec decimals (1-4): RvFmt has no %f */
static int GlVbTrF(char *o, int cap, float f, int dec)
{
    static const UInt32 kM[5] = { 1, 10, 100, 1000, 10000 };
    UInt32 m = kM[dec < 1 ? 1 : dec > 4 ? 4 : dec], w, fr;
    float a = f < 0.0f ? -f : f;
    if (f != f) return RvFmt(o, cap, "nan");
    if (a >= 2.0e9f / (float)m) return RvFmt(o, cap, "%s2e9+", f < 0.0f ? "-" : "");
    w = (UInt32)(a * (float)m + 0.5f);
    fr = w % m;
    w /= m;
    return RvFmt(o, cap, dec <= 1 ? "%s%lu.%01lu" : dec == 2 ? "%s%lu.%02lu" : dec == 3 ? "%s%lu.%03lu" : "%s%lu.%04lu",
                 f < 0.0f && (w || fr) ? "-" : "", (unsigned long)w, (unsigned long)fr);
}

/* one buffer vertex decoded: the window position, w (one over its 1/w), the colour, unit 0's s and t (its s/w and t/w
 * over 1/w) and unit 1's (over its own q), and whether it lies on one of the window's edges */
static void GlVbTrVert(const char *what, const UInt8 *p, UInt32 stride, int le, const RvCtx *c)
{
    static const char *const kXyz[3] = { " x ", " y ", " z " };
    char b[400];
    float iw = GlVbRdF(p + 12, le);
    int n = RvFmt(b, (int)sizeof(b), "    %s:", what), k;
    for (k = 0; k < 3; k++) {
        n += RvFmt(b + n, (int)sizeof(b) - n, "%s", kXyz[k]);
        n += GlVbTrF(b + n, (int)sizeof(b) - n, GlVbRdF(p + 4 * k, le), k == 2 ? 4 : 2);
    }
    n += RvFmt(b + n, (int)sizeof(b) - n, " w ");
    n += iw != 0.0f ? GlVbTrF(b + n, (int)sizeof(b) - n, 1.0f / iw, 2) : RvFmt(b + n, (int)sizeof(b) - n, "inf");
    n += RvFmt(b + n, (int)sizeof(b) - n, " colour %08lX", (unsigned long)GlVbRd(p + 16, le));
    if (stride >= 28 && iw != 0.0f) {
        n += RvFmt(b + n, (int)sizeof(b) - n, " s ");
        n += GlVbTrF(b + n, (int)sizeof(b) - n, GlVbRdF(p + 20, le) / iw, 4);
        n += RvFmt(b + n, (int)sizeof(b) - n, " t ");
        n += GlVbTrF(b + n, (int)sizeof(b) - n, GlVbRdF(p + 24, le) / iw, 4);
    }
    if (stride >= 40 && GlVbRdF(p + 36, le) != 0.0f) {
        float q1 = GlVbRdF(p + 36, le);
        n += RvFmt(b + n, (int)sizeof(b) - n, " s1 ");
        n += GlVbTrF(b + n, (int)sizeof(b) - n, GlVbRdF(p + 28, le) / q1, 4);
        n += RvFmt(b + n, (int)sizeof(b) - n, " t1 ");
        n += GlVbTrF(b + n, (int)sizeof(b) - n, GlVbRdF(p + 32, le) / q1, 4);
    }
    (void)RvFmt(b + n, (int)sizeof(b) - n, "%s", GlVbOnEdge(p, le, c->w, c->h) ? " (on the window's edge)" : "");
    LogF("%s", b);
}

static void GlVbTrDrawLine(const char *what, const RvVbTrDraw *d)
{
    LogF("    %s draw %lu: in %s (its entry at time base 0x%08lX, its second argument %lu); grant 0x%lX, %lu indices, "
         "mode %lu, base %ld, vertices %lu-%lu, %lu new; %s %lu (count %lu); GL calls returned before it %lu (draws %lu, "
         "locks %lu, unlocks %lu)", what, (unsigned long)d->serial, GlVbTrFn(d->j), (unsigned long)d->t0,
         (unsigned long)d->a2, (unsigned long)d->at, (unsigned long)d->cnt, (unsigned long)d->mode, d->bias,
         (unsigned long)d->mn, (unsigned long)d->mx, (unsigned long)d->newv, d->locked ? "under lock" : "after lock",
         (unsigned long)d->lockSeq, (unsigned long)d->lockCnt, (unsigned long)GlVbTrDone(d),
         (unsigned long)d->done[RV_HK_K_DRAW], (unsigned long)d->done[RV_HK_K_LOCK],
         (unsigned long)d->done[RV_HK_K_UNLOCK]);
}

/* the last 16 draws' records, oldest first (at the first events of the process) */
static void GlVbTrStream(void)
{
    UInt32 s = gVbTr->serial > 15 ? gVbTr->serial - 15 : 1;
    LogF("    the last %lu draws, oldest first:", (unsigned long)(gVbTr->serial - s + 1));
    for (; s <= gVbTr->serial; s++) {
        const RvVbTrDraw *d = GlVbTrRec(s);
        if (d) GlVbTrDrawLine("", d);
    }
}

static UInt32 GlVbTrBin(UInt32 n)               /* an index count: 3 or fewer, 4, 5-9, 10-30, 31 and over */
{
    return n <= 3 ? 0 : n == 4 ? 1 : n <= 9 ? 2 : n <= 30 ? 3 : 4;
}

/* one event, sort e: 0, this draw q references vertex v (at region offset off, of the grant at `at`), which its last
 * draw found as `was` and is `now`; 1, at the grant's end (q: the draw that moved on to a newer grant), vertex v was
 * written over after its last draw. Its last draw is the record the vertex's slot names */
static void GlVbTrSort(int e, const RvCtx *c, UInt32 at, UInt32 v, UInt32 off, const UInt8 *was, const UInt8 *now,
                       UInt32 stride, int le, const RvVbTrDraw *q)
{
    RvVbTrace *T = gVbTr;
    const RvVbTrDraw *p = GlVbTrRec(T->slot[off >> 2]);
    UInt32 k, mask = 0, dd = 0, dl = 0, du = 0, all = 0;
    int same = 0, lock = 2, pos = 2, eo = GlVbOnEdge(was, le, c->w, c->h), en = GlVbOnEdge(now, le, c->w, c->h);
    float z;
    long i1 = 0, i2 = 0;
    for (k = 0; k < stride / 4 && k < 10; k++)
        if (((const UInt32 *)was)[k] != ((const UInt32 *)now)[k]) mask |= 1UL << k;
    T->n[e]++;
    T->mask[e][mask & 1023UL]++;
    T->edge[e][eo * 2 + en]++;
    z = GlVbRdF(was + 8, le);
    if (z > -0.0001f && z < 0.0001f) T->z0[e][0]++;
    if (z > 0.9999f && z < 1.0001f) T->z1[e][0]++;
    z = GlVbRdF(now + 8, le);
    if (z > -0.0001f && z < 0.0001f) T->z0[e][1]++;
    if (z > 0.9999f && z < 1.0001f) T->z1[e][1]++;
    if (!p) {
        T->old[e]++;
    } else {
        same = q->j != 0xFFFFFFFFUL && p->t0 == q->t0 && p->j == q->j;
        for (k = 0; k <= RV_HK_KINDS; k++) all += q->done[k] - p->done[k];
        dd = q->done[RV_HK_K_DRAW] - p->done[RV_HK_K_DRAW];
        dl = q->done[RV_HK_K_LOCK] - p->done[RV_HK_K_LOCK];
        du = q->done[RV_HK_K_UNLOCK] - p->done[RV_HK_K_UNLOCK];
        lock = !q->locked ? 2 : p->locked && p->lockSeq == q->lockSeq ? 0 : 1;
        i1 = (long)v + p->bias;
        i2 = (long)v + q->bias;
        pos = !p->locked ? 2 : i1 < (long)p->lockCnt ? 0 : 1;
        T->cls[e][same ? 0 : 1][lock][pos]++;
        T->dd[e][dd > 3 ? 3 : dd]++;
        T->dl[e][dl > 2 ? 2 : dl]++;
        T->cnt[e][0][GlVbTrBin(p->cnt)]++;
        T->cnt[e][1][GlVbTrBin(q->cnt)]++;
        T->bias[e][(p->bias < 0 ? 2 : 0) + (q->bias < 0 ? 1 : 0)]++;
        if (i1 == i2) T->sameIdx[e]++;
        T->fn[e][0][p->j < kHkFns ? p->j : kHkFns]++;
        T->fn[e][1][q->j < kHkFns ? q->j : kHkFns]++;
    }
    if (!e) {                                   /* the draw's sort for GlVbTrArea */
        if (p && same) T->curSame++;
        else T->curOther++;
    }
    if (T->n[e] > kVbTrShow) return;
    LogF("ctx %lu: P2e.1 traced, %s %lu: vertex %lu of the grant at region 0x%lX (%lu bytes a vertex), its index %ld in "
         "its last draw%s; %s; between the two draws %lu GL calls returned (%lu draws, %lu locks, %lu unlocks); the words "
         "changed 0x%03lX (bit 0 x, 1 y, 2 z, 3 1/w, 4 colour, 5-6 unit 0's s/w t/w, 7-9 unit 1's s/w t/w q)",
         (unsigned long)c->id, e ? "a vertex written over after its last draw (at its grant's end)" :
         "a reference to a vertex rewritten since its last draw", (unsigned long)T->n[e], (unsigned long)v,
         (unsigned long)at, (unsigned long)stride, i1, e ? "" : (i1 == i2 ? ", the same in this one" : ", another in this one"),
         !p ? "its last draw is out of the ring" : same ? "the two draws in the same GL call" : "the two draws in different GL calls",
         (unsigned long)all, (unsigned long)dd, (unsigned long)dl, (unsigned long)du, (unsigned long)mask);
    if (p) GlVbTrDrawLine("its last", p);
    GlVbTrDrawLine(e ? "the one that moved on, " : "this", q);
    GlVbTrVert("as its last draw found it", was, stride, le, c);
    GlVbTrVert("now", now, stride, le, c);
    if (T->streams < 3) {
        T->streams++;
        GlVbTrStream();
    }
}

static float GlVbTrTri(const float *t)          /* a triangle's area in pixels (x0 y0 x1 y1 x2 y2, window positions) */
{
    float d = (t[2] - t[0]) * (t[5] - t[1]) - (t[4] - t[0]) * (t[3] - t[1]);
    return (d < 0.0f ? -d : d) * 0.5f;
}

static int GlVbTrFinite(const float *t)         /* six coordinates, each a number inside the float range */
{
    int i;
    for (i = 0; i < 6; i++)
        if (!(t[i] == t[i]) || t[i] > 1.0e30f || t[i] < -1.0e30f) return 0;
    return 1;
}

/* the area of two triangles' intersection: a clipped by b's three edges (Sutherland-Hodgman), either winding; a
 * degenerate b holds nothing. Each clip at most doubles the polygon, so 24 points always suffice */
static float GlVbTrInter(const float *a, const float *b)
{
    float px[24], py[24], qx[24], qy[24], s = 0.0f,
          o = (b[2] - b[0]) * (b[5] - b[1]) - (b[4] - b[0]) * (b[3] - b[1]);
    int n = 3, k, i, m;
    if (o == 0.0f) return 0.0f;
    for (i = 0; i < 3; i++) { px[i] = a[2 * i]; py[i] = a[2 * i + 1]; }
    for (k = 0; k < 3 && n > 0; k++) {
        float bx = b[2 * k], by = b[2 * k + 1], ex = b[2 * ((k + 1) % 3)] - bx, ey = b[2 * ((k + 1) % 3) + 1] - by;
        for (i = 0, m = 0; i < n; i++) {
            int j = (i + 1) % n;
            float si = o * (ex * (py[i] - by) - ey * (px[i] - bx)), sj = o * (ex * (py[j] - by) - ey * (px[j] - bx));
            if (si >= 0.0f) { qx[m] = px[i]; qy[m] = py[i]; m++; }
            if ((si >= 0.0f) != (sj >= 0.0f)) {
                float t = si / (si - sj);
                qx[m] = px[i] + t * (px[j] - px[i]);
                qy[m] = py[i] + t * (py[j] - py[i]);
                m++;
            }
        }
        for (i = 0; i < m; i++) { px[i] = qx[i]; py[i] = qy[i]; }
        n = m;
    }
    for (i = 0; i < n; i++) s += px[i] * py[(i + 1) % n] - px[(i + 1) % n] * py[i];
    return (s < 0.0f ? -s : s) * 0.5f;
}

/* a draw that references a vertex P2e.1's copy holds otherwise than Apple's engine left it: each of its triangles (its
 * list primitives, a quad as two, as the read-back path splits them) with such a vertex, its area as the copies draw it
 * and as Apple's engine meant it, and the pixels one of the two covers but not both. The pixels that can come out wrong
 * are at most the two areas together; where the two overlap they differ only if texture or colour does. pk as
 * GlVbCopyCheck's: what the GPU fetches */
static void GlVbTrArea(const RvVbGrant *g, long idx, UInt32 type, long bias, UInt32 cnt, UInt32 mode, int le,
                       const UInt32 *pk)
{
    RvVbTrace *T = gVbTr;
    UInt32 prim = RvVbPrim(mode), np, k, e[4], t[2][3], nt, i, j, m;
    int srt = T->curOther || !T->curSame;
    if (!prim) return;
    np = RvVbListCount(prim, cnt);
    T->aDraws++;
    T->xDraws[srt]++;
    if (gHk.seq / 2 != T->aSeq || !T->aFrames) {    /* a new frame (P2g's edges: two a frame) */
        if (T->aFrame > T->aFrameMax) T->aFrameMax = T->aFrame;
        if (T->xFrame > T->xFrameMax) T->xFrameMax = T->xFrame;
        T->aFrame = T->xFrame = 0.0;
        T->aSeq = gHk.seq / 2;
        T->aFrames++;
    }
    for (k = 0; k < np; k++) {
        if (RvVbListAt(prim, k, e) == 4) {
            t[0][0] = e[0]; t[0][1] = e[1]; t[0][2] = e[3];
            t[1][0] = e[1]; t[1][1] = e[2]; t[1][2] = e[3];
            nt = 2;
        } else {
            t[0][0] = e[0]; t[0][1] = e[1]; t[0][2] = e[2];
            nt = 1;
        }
        for (i = 0; i < nt; i++) {
            const UInt8 *r[3], *q[3];
            float A[6], B[6];
            int bad = 0;
            for (j = 0; j < 3; j++) {
                UInt32 v = RvVbIdx((const void *)idx, type, t[i][j]) - (UInt32)bias,
                       gv = pk ? (pk[1 + t[i][j] / 2] >> (t[i][j] & 1 ? 16 : 0)) & 0xFFFFUL : v;
                r[j] = gVbRam + g->at + v * g->stride;
                q[j] = gVbCpu + g->at + gv * g->stride;
                for (m = 0; m < g->stride && r[j][m] == q[j][m]; m++) {}
                if (m < g->stride) bad = 1;
                A[2 * j] = GlVbRdF(q[j], le);
                A[2 * j + 1] = GlVbRdF(q[j] + 4, le);
                B[2 * j] = GlVbRdF(r[j], le);
                B[2 * j + 1] = GlVbRdF(r[j] + 4, le);
            }
            if (bad && (!GlVbTrFinite(A) || !GlVbTrFinite(B))) {
                T->xBad++;
            } else if (bad) {
                float ao = GlVbTrTri(A), an = GlVbTrTri(B), d = ao + an - 2.0f * GlVbTrInter(A, B);
                if (d < 0.0f) d = 0.0f;
                T->aTris++;
                T->aOld += ao;
                T->aNew += an;
                T->aFrame += ao + an;
                if (ao > T->aMax) T->aMax = ao;
                if (an > T->aMax) T->aMax = an;
                T->xTris[srt]++;
                T->xOld[srt] += ao;
                T->xNew[srt] += an;
                T->xDiff[srt] += d;
                if (d > T->xMax[srt]) T->xMax[srt] = d;
                T->xBin[srt][d <= 1.0f ? 0 : d <= 100.0f ? 1 : d <= 10000.0f ? 2 : 3]++;
                T->xFrame += d;
            }
        }
    }
}

/* the largest of n counts not yet taken (taken[i] set as each is), its index; -1 when all left are 0 */
static int GlVbTrTop(const UInt32 *v, UInt8 *taken, int n)
{
    int i, b = -1;
    for (i = 0; i < n; i++)
        if (!taken[i] && v[i] && (b < 0 || v[i] > v[b])) b = i;
    if (b >= 0) taken[b] = 1;
    return b;
}

/* at the context's deletion (GlVbLine): each sort's totals, three lines */
static void GlVbTrLines(const RvCtx *c)
{
    static const char *const kSort[2] = { "the references to a vertex rewritten since its last draw",
                                          "the vertices written over after their last draw (at their grant's end)" };
    static const char *const kLock[3] = { "the same lock", "another lock", "no lock" };
    static const char *const kPos[3] = { "its index below its lock's count", "its index at or past its lock's count",
                                         "no lock at its last draw" };
    RvVbTrace *T = gVbTr;
    UInt8 taken[1024];
    char b[640];
    int e, i, n, s, l, p;
    for (e = 0; e < 2; e++) {
        UInt32 sm[2] = { 0, 0 }, lk[3] = { 0, 0, 0 }, ps[3] = { 0, 0, 0 };
        for (s = 0; s < 2; s++)
            for (l = 0; l < 3; l++)
                for (p = 0; p < 3; p++) {
                    sm[s] += T->cls[e][s][l][p];
                    lk[l] += T->cls[e][s][l][p];
                    ps[p] += T->cls[e][s][l][p];
                }
        LogF("ctx %lu: P2e.1 traced, %s: %lu (%lu whose last draw the ring of %d no longer held); the two draws in the "
             "same GL call %lu, in different calls %lu; GL draw calls returned between them 0: %lu, 1: %lu, 2: %lu, 3 or "
             "more: %lu; locks between them 0: %lu, 1: %lu, 2 or more: %lu", (unsigned long)c->id, kSort[e],
             (unsigned long)T->n[e], (unsigned long)T->old[e], kVbTrRing, (unsigned long)sm[0], (unsigned long)sm[1],
             (unsigned long)T->dd[e][0], (unsigned long)T->dd[e][1], (unsigned long)T->dd[e][2],
             (unsigned long)T->dd[e][3], (unsigned long)T->dl[e][0], (unsigned long)T->dl[e][1],
             (unsigned long)T->dl[e][2]);
        LogF("ctx %lu: P2e.1 traced, sort %d: the later draw under the same lock as the earlier %lu, another %lu, none "
             "%lu; the vertex's index in its last draw below that draw's lock's count %lu, at or past it %lu, no lock %lu; "
             "bases below 0 (neither, the later only, the earlier only, both) %lu %lu %lu %lu; the same index in both "
             "draws %lu", (unsigned long)c->id, e, (unsigned long)lk[0], (unsigned long)lk[1], (unsigned long)lk[2],
             (unsigned long)ps[0], (unsigned long)ps[1], (unsigned long)ps[2], (unsigned long)T->bias[e][0],
             (unsigned long)T->bias[e][1], (unsigned long)T->bias[e][2], (unsigned long)T->bias[e][3],
             (unsigned long)T->sameIdx[e]);
        n = 0;
        b[0] = 0;
        for (s = 0; s < 2; s++)
            for (l = 0; l < 3; l++)
                for (p = 0; p < 3; p++)
                    if (T->cls[e][s][l][p] && n < (int)sizeof(b) - 120)
                        n += RvFmt(b + n, (int)sizeof(b) - n, "%s%s call, %s, %s: %lu", n ? "; " : "",
                                   s ? "another" : "the same", kLock[l], kPos[p], (unsigned long)T->cls[e][s][l][p]);
        memset(taken, 0, sizeof(taken));
        if (n < (int)sizeof(b) - 40) n += RvFmt(b + n, (int)sizeof(b) - n, "%sthe words changed, the most often:",
                                                n ? "; " : "");
        for (i = 0; i < 6; i++) {
            int t = GlVbTrTop(T->mask[e], taken, 1024);
            if (t < 0 || n >= (int)sizeof(b) - 24) break;
            n += RvFmt(b + n, (int)sizeof(b) - n, " 0x%03X %lu", t, (unsigned long)T->mask[e][t]);
        }
        LogF("ctx %lu: P2e.1 traced, sort %d by (call, lock, index): %s", (unsigned long)c->id, e, n ? b : "none");
        n = RvFmt(b, (int)sizeof(b), "on the window's edges (as its last draw found it, now) both %lu, then only %lu, "
                  "now only %lu, neither %lu; z 0 then %lu now %lu, z 1 then %lu now %lu; the earlier draw's indices (3 or "
                  "fewer, 4, 5-9, 10-30, more) %lu %lu %lu %lu %lu, the later's %lu %lu %lu %lu %lu; the earlier draws' GL "
                  "calls:", (unsigned long)T->edge[e][3], (unsigned long)T->edge[e][2], (unsigned long)T->edge[e][1],
                  (unsigned long)T->edge[e][0], (unsigned long)T->z0[e][0], (unsigned long)T->z0[e][1],
                  (unsigned long)T->z1[e][0], (unsigned long)T->z1[e][1], (unsigned long)T->cnt[e][0][0],
                  (unsigned long)T->cnt[e][0][1], (unsigned long)T->cnt[e][0][2], (unsigned long)T->cnt[e][0][3],
                  (unsigned long)T->cnt[e][0][4], (unsigned long)T->cnt[e][1][0], (unsigned long)T->cnt[e][1][1],
                  (unsigned long)T->cnt[e][1][2], (unsigned long)T->cnt[e][1][3], (unsigned long)T->cnt[e][1][4]);
        for (l = 0; l < 2; l++) {
            if (l) n += RvFmt(b + n, (int)sizeof(b) - n, "; the later draws':");
            memset(taken, 0, sizeof(taken));
            for (i = 0; i < 3; i++) {
                int t = GlVbTrTop(T->fn[e][l], taken, kHkFns + 1);
                if (t < 0 || n >= (int)sizeof(b) - 48) break;
                n += RvFmt(b + n, (int)sizeof(b) - n, " %s %lu", GlVbTrFn(t == kHkFns ? 0xFFFFFFFFUL : (UInt32)t),
                           (unsigned long)T->fn[e][l][t]);
            }
        }
        LogF("ctx %lu: P2e.1 traced, sort %d: %s", (unsigned long)c->id, e, b);
    }
    if (T->aFrame > T->aFrameMax) T->aFrameMax = T->aFrame;
    if (T->xFrame > T->xFrameMax) T->xFrameMax = T->xFrame;
    LogF("ctx %lu: P2e.1 traced, what the stale copies draw: %lu draws, %lu triangles with a vertex the copy holds "
         "otherwise than Apple's engine left it (%lu more with a position that is not a number); their area as the "
         "copies draw them %lu pixels, as Apple's engine meant them %lu (the pixels that can be wrong are at most the two "
         "together), covered by one of the two but not both %lu; the largest triangle %lu; %lu frames with any (by P2g's "
         "edges), the most in one frame %lu pixels both areas, %lu covered by one but not both", (unsigned long)c->id,
         (unsigned long)T->aDraws, (unsigned long)T->aTris, (unsigned long)T->xBad, (unsigned long)(T->aOld + 0.5),
         (unsigned long)(T->aNew + 0.5), (unsigned long)(T->xDiff[0] + T->xDiff[1] + 0.5),
         (unsigned long)(T->aMax + 0.5f), (unsigned long)T->aFrames, (unsigned long)(T->aFrameMax + 0.5),
         (unsigned long)(T->xFrameMax + 0.5));
    for (e = 0; e < 2; e++)
        LogF("ctx %lu: P2e.1 traced, what the stale copies draw, %s: %lu draws, %lu triangles; their area as the copies "
             "draw them %lu pixels, as meant %lu, covered by one of the two but not both %lu (in one triangle at most "
             "%lu); the triangles by that, 1 pixel or less: %lu, to 100: %lu, to 10000: %lu, more: %lu",
             (unsigned long)c->id, e ? "the other draws (a stale reference whose last draw was another GL call's, or a "
             "difference carried)" : "the draws whose every stale reference was rewritten in its last draw's GL call "
             "(the clipper's slots reused)", (unsigned long)T->xDraws[e], (unsigned long)T->xTris[e],
             (unsigned long)(T->xOld[e] + 0.5), (unsigned long)(T->xNew[e] + 0.5), (unsigned long)(T->xDiff[e] + 0.5),
             (unsigned long)(T->xMax[e] + 0.5f), (unsigned long)T->xBin[e][0], (unsigned long)T->xBin[e][1],
             (unsigned long)T->xBin[e][2], (unsigned long)T->xBin[e][3]);
}

static void GlVbEndScan(const RvCtx *c, int le, const RvVbTrDraw *q)
{
    UInt32 o, m, over = 0;
    gVbEndScans++;
    for (o = gVbLastAt; o + gVbLastStride <= gVbLastEnd; o += gVbLastStride) {
        if (GlVbBit(gVbUsed, o) != GlVbBit(gVbRef, o) || GlVbBit(gVbUsed, o + 4)) {
            gVbMapDiff++;
            if (gVbMapDiff <= 4)
                LogF("ctx %lu: P2e.1's check: at the grant's end, vertex %lu of the grant at region 0x%lX: the copy's map "
                     "says %s%s, the check's %s", (unsigned long)c->id, (unsigned long)((o - gVbLastAt) / gVbLastStride),
                     (unsigned long)gVbLastAt, GlVbBit(gVbUsed, o) ? "used" : "not used",
                     GlVbBit(gVbUsed, o + 4) ? " and still marked for a copy" : "",
                     GlVbBit(gVbRef, o) ? "referenced" : "not referenced");
        }
        if (!GlVbBit(gVbRef, o)) continue;
        gVbEndUsed++;
        for (m = 0; m < gVbLastStride && gVbRam[o + m] == gVbShadow[o + m]; m++) {}
        if (m < gVbLastStride) {
            over++;
            gVbEndOver++;
            if (GlVbOnEdge(gVbRam + o, le, c->w, c->h)) gVbEndEdge++;
            if (q) GlVbTrSort(1, c, gVbLastAt, (o - gVbLastAt) / gVbLastStride, o, gVbShadow + o, gVbRam + o, gVbLastStride,
                              le, q);
            if (gVbEndOver <= 4) {
                LogF("ctx %lu: P2e's check: at the grant's end, vertex %lu of the grant at region 0x%lX was written over "
                     "after its last draw (at byte %lu); as that draw found it, and now:", (unsigned long)c->id,
                     (unsigned long)((o - gVbLastAt) / gVbLastStride), (unsigned long)gVbLastAt, (unsigned long)m);
                GlWords("used", gVbShadow + o, gVbLastStride / 4);
                GlWords("now", gVbRam + o, gVbLastStride / 4);
            }
        }
    }
    if (over) gVbEndGrants++;
}

/* the last 8 buffer draws, oldest first */
static void GlVbHistDump(UInt32 at)
{
    UInt32 j;
    for (j = 0; j < 8; j++) {
        const RvVbHist *e = &gVbHist[(gVbHistN + j) & 7];
        if (!e->cnt) continue;
        LogF("    GL[%d] grant 0x%lX%s: %lu indices, base %ld, vertices %lu-%lu; %lu new, %lu bytes copied", e->n,
             (unsigned long)e->at, e->at == at ? " (this)" : "", (unsigned long)e->cnt, e->bias, (unsigned long)e->mn,
             (unsigned long)e->mx, (unsigned long)e->newv, (unsigned long)e->nb);
    }
}

static int GlNear(float a, float b)
{
    float d = a - b;
    return d > -0.02f && d < 0.02f;
}

/* a buffer vertex's window position on an edge of the window (x 0 or w, y 0 or h) */
static int GlVbOnEdge(const UInt8 *p, int le, int w, int h)
{
    float x = GlVbRdF(p, le), y = GlVbRdF(p + 4, le);
    return GlNear(x, 0.0f) || GlNear(x, (float)w) || GlNear(y, 0.0f) || GlNear(y, (float)h);
}

/* once a process: which words of the renderer's record (rctx, 0x1A74 bytes, caller note) point into this grant */
static void GlVbScan(const RvCtx *c, long rctx, const RvVbGrant *g)
{
    UInt32 lo = (UInt32)(gVbApp + g->at), hi = (UInt32)(gVbApp + g->end) + RV_VB_SLACK, o, found = 0;
    char s[560];
    int len = 0;
    s[0] = 0;
    for (o = 0; o + 4 <= 0x1A74UL && found < 16; o += 4) {
        UInt32 w = *(const UInt32 *)(rctx + o);
        if (w >= lo && w <= hi) {
            len += RvFmt(s + len, (int)sizeof(s) - len, " +0x%lX = grant+%lu;", (unsigned long)o, (unsigned long)(w - lo));
            found++;
        }
    }
    LogF("ctx %lu: P2e's check: the renderer's record 0x%08lX, its words pointing into the grant at 0x%08lX (%lu bytes, "
         "stride %lu): %lu found:%s", (unsigned long)c->id, (unsigned long)rctx, (unsigned long)lo,
         (unsigned long)(g->end - g->at), (unsigned long)g->stride, (unsigned long)found, found ? s : " none");
}

/* pk: P2e.2's packed indices (the draw's packet body, two to a dword from pk[1]), when it drew a used vertex from a fresh
 * copy; the check then compares each reference with the slot the GPU fetches, its own or its fresh copy */
static void GlVbCopyCheck(const RvCtx *c, int n, const RvVbGrant *g, long idx, UInt32 type, long bias, UInt32 cnt,
                          long rctx, UInt32 newv, UInt32 nb, UInt32 mn, UInt32 mx, UInt32 mode, const UInt32 *pk)
{
    UInt32 i, k, m, diffs = 0, rewrites = 0;
    int le = gGlEng7 != 0xFFFFFFFFUL && (gGlEng7 & 4UL);
    RvVbHist *hh = &gVbHist[gVbHistN++ & 7];
    const RvVbTrDraw *tr = gVbTr ? GlVbTrDraw(g, bias, cnt, mn, mx, newv, mode) : NULL;  /* the trace's record */
    gVb.chkDraws++;
    if (!gVbScanned) {
        gVbScanned = 1;
        GlVbScan(c, rctx, g);
    }
    if (gVbRef && g->at != gVbLastAt) {         /* the draws have moved on to a newer grant */
        if (gVbLastAt != 0xFFFFFFFFUL) GlVbEndScan(c, le, tr);
        gVbLastAt = g->at;
        gVbLastEnd = g->end;
        gVbLastStride = g->stride;
    }
    hh->at = g->at;
    hh->mn = mn;
    hh->mx = mx;
    hh->cnt = cnt;
    hh->newv = newv;
    hh->nb = nb;
    hh->bias = bias;
    hh->n = n;
    GlVbAdd(&gVbSpanKb, &gVbSpanBytes, (mx - mn + 1UL) * g->stride);
    for (i = 0; i < cnt; i++) {
        UInt32 v = RvVbIdx((const void *)idx, type, i) - (UInt32)bias, off = g->at + v * g->stride,
               gv = pk ? (pk[1 + i / 2] >> (i & 1 ? 16 : 0)) & 0xFFFFUL : v;     /* the index the GPU fetches */
        const UInt8 *r = gVbRam + off, *q = gVbCpu + g->at + gv * g->stride;
        gVb.chkRefs++;
        if (!GlVbBit(gVbUsed, off) || GlVbBit(gVbUsed, off + 4)) {     /* P2e.1's map after the copy */
            gVbUnmarked++;
            if (gVbUnmarked <= 4)
                LogF("ctx %lu: GL[%d]: P2e.1's check: vertex %lu of the grant at region 0x%lX, which this draw references, "
                     "is %s after its copy", (unsigned long)c->id, n, (unsigned long)v, (unsigned long)g->at,
                     GlVbBit(gVbUsed, off + 4) ? "still marked for a copy" : "not marked used");
        }
        for (k = 0; k < g->stride && r[k] == q[k]; k++) {}
        if (gVbRef && !(gVbRef[off >> 5] & (UInt8)(1U << ((off >> 2) & 7UL)))) {
            gVbFirst++;                         /* no earlier draw of the grant used it */
            if (k < g->stride) gVbFirstDiff++;
        } else if (gVbRef) {
            const UInt8 *s = gVbShadow + off;
            gVbAgain++;
            for (m = 0; m < g->stride && r[m] == s[m]; m++) {}
            if (m < g->stride) {                /* Apple's engine rewrote it since a draw used it */
                rewrites++;
                gVbRewrite++;
                if (GlVbOnEdge(r, le, c->w, c->h)) gVbRewriteEdge++;
                if (tr) GlVbTrSort(0, c, g->at, v, off, s, r, g->stride, le, tr);
                if (gVbRewrite <= 4) {
                    LogF("ctx %lu: GL[%d]: P2e's check: vertex %lu of the grant at region 0x%lX, which an earlier draw "
                         "used, was rewritten by Apple's engine since (at byte %lu); as that draw found it, and now:",
                         (unsigned long)c->id, n, (unsigned long)v, (unsigned long)g->at, (unsigned long)m);
                    GlWords("used", s, g->stride / 4);
                    GlWords("now", r, g->stride / 4);
                }
            } else if (k < g->stride) {
                gVbStale++;                     /* unchanged since its first use: that use's difference, carried */
            }
        }
        if (k < g->stride) {
            diffs++;
            if (GlVbOnEdge(q, le, c->w, c->h)) gVbEdgeOld++;
            if (GlVbOnEdge(r, le, c->w, c->h)) gVbEdgeNew++;
        }
        if (k < g->stride && gVb.chkDiff++ < 4) {
            LogF("ctx %lu: GL[%d]: P2e's check: vertex %lu of the grant at VRAM 0x%08lX, fetched as %lu, differs from its "
                 "RAM at byte %lu (this draw copied %lu new vertices, %lu bytes)", (unsigned long)c->id, n,
                 (unsigned long)v, (unsigned long)(gVbOff + g->at), (unsigned long)gv, (unsigned long)k,
                 (unsigned long)newv, (unsigned long)nb);
            GlWords("RAM", r, g->stride / 4);
            GlWords("VRAM", q, g->stride / 4);
        }
    }
    if (gVbRef)                                 /* then this draw's vertices: used, as it found them */
        for (i = 0; i < cnt; i++) {
            UInt32 off = g->at + (RvVbIdx((const void *)idx, type, i) - (UInt32)bias) * g->stride;
            for (k = 0; k < g->stride; k++) gVbShadow[off + k] = gVbRam[off + k];
            gVbRef[off >> 5] |= (UInt8)(1U << ((off >> 2) & 7UL));
            if (tr) gVbTr->slot[off >> 2] = tr->serial; /* the trace: this draw used it last */
        }
    if (tr && diffs) GlVbTrArea(g, idx, type, bias, cnt, mode, le, pk); /* the trace: what the stale copies draw */
    if (diffs && gVbDiffDraws++ < 6) {
        LogF("ctx %lu: GL[%d]: P2e's check: %lu of this draw's %lu references differ; its grant at region 0x%lX "
             "(%lu vertices of %lu bytes, at 0x%08lX for Apple's engine); the last 8 buffer draws, oldest first "
             "(ranges in vertices):", (unsigned long)c->id, n, (unsigned long)diffs, (unsigned long)cnt,
             (unsigned long)g->at, (unsigned long)((g->end - g->at) / g->stride), (unsigned long)g->stride,
             (unsigned long)(gVbApp + g->at));
        GlVbHistDump(g->at);
    }
    if (rewrites && gVbRewriteDraws++ < 3) {
        LogF("ctx %lu: GL[%d]: P2e's check: %lu of this draw's %lu references name a vertex an earlier draw of the grant "
             "used, rewritten by Apple's engine since; the last 8 buffer draws, oldest first:", (unsigned long)c->id, n,
             (unsigned long)rewrites, (unsigned long)cnt);
        GlVbHistDump(g->at);
    }
}

/* the self-test (OPENGL.md "P2d as designed", 3), once a boot, at the first buffer draw that finds the ring on, or T2's
 * first immediate draw if that comes first (GlDraw, run 32: its culling reads the verdict too): two
 * triangles from a buffer written as Apple's engine writes one (format 3 in the Radeon's order), drawn with back faces
 * culled into a 32x16 ARGB8888 target in the region's last 4 KB, and read back. A (area > 0 by RvGlCull's reading,
 * front-facing under 0x901) red, B (area < 0) green: A red, B not drawn and a corner untouched pass; B green and A not
 * drawn pass with the SU's face read the other way round (RvShared.vbFaceFlip: so far every card); anything else fails,
 * and [30] is refused for the boot. It checks the fetch from VRAM, the arrays, the layout and the cull convention before
 * any application's vertices are drawn, on every R3xx card the engine meets that has the ring (a Packet3 draws them).
 * vbFaceFlip starts as RV_FACE_FLIP and only a test that passed changes it: one that failed, or could not run, has seen
 * no face. A dry run draws nothing: passed, not judged, the face the start's, as on the cards */
static void GlVbSelfTest(RvCtx *c)
{
    static const float kV[6][2] = { { 1, 1 }, { 7, 1 }, { 1, 7 }, { 9, 9 }, { 9, 15 }, { 15, 9 } };
    UInt32 vOff = kVbRegion - kVbTestBytes, tOff = kVbRegion - 4096UL, body[4], vtx[6 * 5], i;
    volatile UInt32 *tgt;
    const volatile UInt8 *pa, *pb, *pc;
    RvVbArr a[4];
    int na, key = RV_VB_KEY(3, 0, RV_VBC_ASIS), aRed, aNone, bGreen, bNone, cNone;
    if (S->dryRun) {
        S->vbTest = 1;
        LogF("P2d: the vertex buffers' self-test: a dry run draws nothing, so not judged: passed");
        if (LOUDWORK) GlVbCosts();              /* P2e: run, so the dry run exercises it; its figures are RAM's (not in
                                                 * the window a bring-up opens: it stores into VRAM) */
        return;
    }
    if (!GlVbRegion()) return;
    FlushBatch();
    if (!RvSeqFlushCaches()) goto failed;
    tgt = (volatile UInt32 *)(gVbCpu + tOff);
    for (i = 0; i < 32 * 16; i++) tgt[i] = 0;
    for (i = 0; i < 6; i++) {
        vtx[5 * i] = GlLE(FBitsOf(kV[i][0]));
        vtx[5 * i + 1] = GlLE(FBitsOf(kV[i][1]));
        vtx[5 * i + 2] = GlLE(FBitsOf(0.5f));
        vtx[5 * i + 3] = GlLE(FBitsOf(1.0f));
        vtx[5 * i + 4] = GlLE(i < 3 ? 0xFFFF0000UL : 0xFF00FF00UL);
    }
    RvCopyToVram(gVbOff + vOff, vtx, sizeof(vtx));      /* as every draw's vertices go (P2e), after the target's zeros:
                                                         * so with fast writes off the draw's commit reads their end
                                                         * back too (rv_hw.c "the fence"; iBook run 29) */
    na = RvVbArrays(RV_LAY_G, key, a);
    S->p2dMaybe |= RV_P2D_CULL | RV_P2D_COLCTL | RV_P2D_DITHER;     /* (written below, outside the shadows) */
    if (!RvSeqTarget(gVbOff + tOff, 32, R3D_COLORFORMAT_ARGB8888, 32, 16) || !RvSeqScissor(0, 0, 32, 16) ||
        !RvSeqVbLayout(RV_LAY_G, key) || !RvSeqFP(RV_FP_COL) || !RvSeqBlend(0) || !RvSeqAlpha(0) || !RvSeqZMode(0, 0) ||
        !RvSeqMask(RvChannelMask(0xF)) || !RvSeqPolyOffset(0, c->glPoly) ||
        !RvSeqCull(RvVbCullMode(0x901UL, 0x405UL, 0)) || !RvSeqColCtl(R3D_GA_GOURAUD_ALL) || !RvSeqDither(0) ||
        !RvSeqVbArrays(gVbOff + vOff, a, na))
        goto failed;
    S->polyMaybe = 0;
    body[1] = 0UL | 1UL << 16;
    body[2] = 2UL | 3UL << 16;
    body[3] = 4UL | 5UL << 16;
    if (!RvSeqVbIndexed(R3D_PRIM_TRIANGLES, body, 6, 5) || !WaitIdle3D()) goto failed;
    RvHdpInvalidate();
    pa = (const volatile UInt8 *)&tgt[2 * 32 + 2];      /* inside A */
    pb = (const volatile UInt8 *)&tgt[10 * 32 + 10];    /* inside B */
    pc = (const volatile UInt8 *)&tgt[0 * 32 + 31];     /* outside both */
    aRed = pa[2] >= 0xF0 && pa[1] <= 0x0F && pa[0] <= 0x0F;    /* the bytes B, G, R, A */
    aNone = !pa[0] && !pa[1] && !pa[2] && !pa[3];
    bGreen = pb[1] >= 0xF0 && pb[2] <= 0x0F && pb[0] <= 0x0F;
    bNone = !pb[0] && !pb[1] && !pb[2] && !pb[3];
    cNone = !pc[0] && !pc[1] && !pc[2] && !pc[3];
    S->vbTest = cNone && ((aRed && bNone) || (aNone && bGreen)) ? 1 : -1;
    if (S->vbTest > 0) S->vbFaceFlip = aNone ? 1UL : 0UL;
    LogF("P2d: the vertex buffers' self-test %s: front-facing A (B, G, R, A) %u %u %u %u, back-facing B %u %u %u %u, a "
         "corner %u %u %u %u: %s", S->vbTest > 0 ? "PASSED" : "FAILED", pa[0], pa[1], pa[2], pa[3], pb[0], pb[1], pb[2],
         pb[3], pc[0], pc[1], pc[2], pc[3],
         S->vbTest < 0 ? "[30] is refused for the rest of the boot (Apple's engine draws locked arrays itself)" :
         S->vbFaceFlip ? "the SU's front face is the other way round from RvGlCull's reading: culled as that" :
         "the fetch from VRAM, the arrays and the cull convention as designed");
    if (LOUDWORK) GlVbCosts();                  /* P2e: the 3D engine idle, its vertices read; whatever the verdict (a
                                                 * measurement for the log alone; it stores into VRAM, so not in the
                                                 * window a bring-up opens: iBook run 23) */
    goto done;
failed:
    S->vbTest = -1;
    LogF("P2d: the vertex buffers' self-test could not run (%s): [30] is refused for the rest of the boot", gRvWhere);
done:
    (void)RvSeqFlushCaches();
    HwForget(c);                                /* its target and state go back at its next draw (Bind, Prepare) */
}

/* P2e.2 (OPENGL.md "P2e.1's stale vertices, traced"): room for n vertices that a draw of grant g references from fresh
 * copies, at the ring's top past the newest grant, where Apple's engine writes nothing (past g's slack), addressed from
 * g's start as the draw's other indices are. Returns the first one's index from g's start, or 0 when there is no room:
 * g not the newest grant (the room would be far from it), the ring's end (the copies cannot wrap below g), an index
 * past 16 bits, the 3D engine not idle for the space. Until the ring comes round to it the space is g's (g->top), so a
 * later grant there waits for the draws that read it (GlVbReclaim) */
/* HOSTTEST-BEGIN vbspill */
static UInt32 GlVbSpill(RvVbGrant *g, UInt32 n)
{
    UInt32 sb, so, end;
    if (!n || g != &gVbG[(gVbHead + gVbN - 1) % kVbGrantsMax] || gVbTop < g->top) return 0;
    sb = (gVbTop - g->at + g->stride - 1UL) / g->stride;
    so = g->at + sb * g->stride;
    end = (so + n * g->stride + 31UL) & ~31UL;  /* the next grant starts a cache line, as RvVbSpace keeps them */
    if (end > kVbRegion - kVbTestBytes || sb + n - 1UL > 0xFFFFUL || !GlVbReclaim(gVbTop, end)) return 0;
    g->top = end;
    gVbFrameBytes += end - gVbTop;
    gVbTop = end;
    return sb;
}
/* HOSTTEST-END vbspill */

/* ---- run 5 (AlBook 3D): the watch ----
 * (Since the release build with the full log only, "log 1": the short log never arms it. Its question was answered: run
 * 5's fix, GlFixApple.)
 * AlBook runs 2 and 4 crashed as GL Test quit: the Memory Manager, freeing GL Test's temporary memory, found the block
 * after a freed one damaged, its free-list links 0x00000005 and 0x40000000, at OpenGL's state + 0x5E24 and + 0x5E34
 * in both runs (2 and 4, 2026-12-09). Who writes them, and when, is not known. The watch
 * only reads. From the process's first [20] call (TlE20) it keeps the state + 0x5A00 to + 0x6200, once it has found
 * that range inside the bounds of its reads: the system zone's end to the RAM's top less 2 MB (WtBounds). There it
 * finds the heap blocks by their headers: a header's +0 is the previous block, whose
 * +8 (its size) reaches it, the walk YourHeapIsProbablyCorrupt+052A8 makes. At each frame's end (RenderEnd), each
 * refused buffer draw, each context's deletion and the engine's termination it logs every change to a header's first
 * 0x20 bytes, and counts the other words' changes; at the last three, and when a header changes, it decodes each
 * header (free or not, its links, whether the next block points back, whether the engine took it: EbOwned), and at the
 * last three it dumps the state + 0x5C00 to + 0x5F00 (runs 2 and 4: the freed block, the refused pointer at + 0x5CF0
 * and the damaged block at + 0x5E18) */
#define kWtLo       0x5A00UL
#define kWtLen      0x800UL
#define kWtDumpLo   0x5C00UL
#define kWtDumpLen  0x300UL
#define kWtHdrMax   32
static struct {
    UInt32 state, base, zLo, zHi;               /* base: the state + kWtLo, once armed */
    int on, nHdr;                               /* on: 1 armed, -1 refused (said once), 0 not yet */
    UInt32 hdr[kWtHdrMax];                      /* the headers the last scan found */
    UInt32 snap[kWtLen / 4];
    UInt32 checks, hdrWords, dataWords, saidHdr, saidData, saidDecode, otherState;
    UInt32 badAt[kWtHdrMax];                    /* the headers WtHdrBad last called damaged (said once each) */
    int nBadAt;
    UInt32 saidBad;
} gWt;
static struct { long r[8]; UInt32 lr; int n; } gWtCall;     /* the GL[31]/[32] call in progress, whole (GlEntry) */
static UInt32 gGlLR = 0;                        /* its caller's return address (GL_EL) */

/* a low-memory global's address, hidden from the compiler (gcc's -Warray-bounds takes a constant address below 4 KB
 * for a null pointer's offset) */
static const volatile UInt8 *WtLowMem(UInt32 a)
{
    const volatile UInt8 *p;
    __asm__("" : "=r"(p) : "0"(a));
    return p;
}

/* the bounds of the watch's reads: from the system zone's end (SysZone, at 0x2A6 and 2-aligned so read in halves; its
 * first word, the bkLim, + 0x10: run 4's hz, SysZone 00002800 to 01A79FDF, the Process Manager zone from 01A79FE0)
 * to the RAM's top (Gestalt 'ram ') less 2 MB. Not the Process Manager zone's own bounds: the run 5 engine's QEMU
 * rounds 1 and 2 (2026-12-09) read 0 as that zone's first word, MemTop 0x01567B70 (not the RAM's top), and from
 * HandleZone on a temporary handle a pointer 0x27C past it, so none of those is used. Reads are bounded by mapped RAM
 * instead (the FW800's 2 GB was mapped only to 5FF6FFFF,
 * OS 9's 1.5 GB less its top 576 KB; so the RAM's top is taken as at most 1.5 GB, less a 2 MB margin). The AlBook runs
 * with VM off. Returns 0, else the number of the check that failed; gWtZv keeps each value read, for the arming's line */
static UInt32 gWtZv[5];                         /* SysZone, its bkLim, the RAM (Gestalt 'ram '), 'vm  ', MemTop */

static int WtBounds(UInt32 *lo, UInt32 *hi)
{
    UInt32 sys = ((UInt32)*(const volatile UInt16 *)WtLowMem(0x2A6UL) << 16) |
                 (UInt32)*(const volatile UInt16 *)WtLowMem(0x2A8UL), top;
    long ram = 0, vm = 0;
    gWtZv[0] = sys;
    gWtZv[1] = 0;
    gWtZv[4] = *(const volatile UInt32 *)WtLowMem(0x108UL);
    gWtZv[2] = Gestalt('ram ', &ram) == noErr ? (UInt32)ram : 0;
    gWtZv[3] = Gestalt('vm  ', &vm) == noErr ? (UInt32)vm : 0xFFFFFFFFUL;
    if (gWtZv[2] < 0x4000000UL) return 1;       /* no RAM size, or under 64 MB */
    top = (gWtZv[2] < 0x60000000UL ? gWtZv[2] : 0x60000000UL) - 0x200000UL;
    if (sys < 0x1000UL || sys > 0x1000000UL || (sys & 3)) return 2;
    gWtZv[1] = *(const UInt32 *)sys;
    if (gWtZv[1] <= sys || (gWtZv[1] & 3) || gWtZv[1] + 0x10UL >= top) return 3;
    *lo = gWtZv[1] + 0x10UL;
    *hi = top;
    return 0;
}

/* a block header at a: a + 0x20 inside the bounds (WtBounds: the system zone's end to the RAM's top less 2 MB); its
 * +0, the previous block p, inside the bounds below it, with its +8 (the size) reaching a */
static Boolean WtIsHdr(UInt32 a)
{
    UInt32 p;
    if ((a & 3) || a < gWt.zLo || a + 0x20UL > gWt.zHi) return false;
    p = *(const UInt32 *)a;
    if ((p & 3) || p < gWt.zLo || p >= a || a - p > 0x1000000UL) return false;
    return *(const UInt32 *)(p + 8) == a - p;
}

static void WtScan(void)
{
    UInt32 a;
    gWt.nHdr = 0;
    for (a = gWt.base; a + 0x20UL <= gWt.base + kWtLen && gWt.nHdr < kWtHdrMax; a += 4)
        if (WtIsHdr(a)) gWt.hdr[gWt.nHdr++] = a;
}

static int WtHdrOf(UInt32 a)                    /* the header whose first 0x20 bytes hold a, or -1 */
{
    int i;
    for (i = 0; i < gWt.nHdr; i++)
        if (a >= gWt.hdr[i] && a < gWt.hdr[i] + 0x20UL) return i;
    return -1;
}

/* inside the bounds (the Process Manager zone's free-list anchor sits just past its end: run 4's r4 0x3EB7C564, the
 * zone ending 3EB7C55F; the bounds reach far above it) */
static int WtNear(UInt32 v)
{
    return v >= gWt.zLo && v < gWt.zHi;
}

/* a free block's link as one can be: aligned, and 0 or inside the bounds (runs 2 and 4's damaged block had 0x00000005
 * and 0x40000000) */
static int WtLinkOK(UInt32 v)
{
    return !(v & 3) && (!v || WtNear(v));
}

/* a header that looks damaged, and why; NULL if whole: its size must reach a block inside the bounds that points back
 * to it, and a free block's links must be as WtLinkOK says */
static const char *WtHdrBad(UInt32 a)
{
    UInt32 tag = *(const UInt32 *)(a + 4), sz = *(const UInt32 *)(a + 8), nx = a + sz;
    if (sz < 0x10UL || sz > 0x1000000UL || nx < gWt.zLo || nx + 4UL > gWt.zHi) return "its size reaches outside the bounds";
    if (*(const UInt32 *)nx != a) return "the next block does not point back to it";
    if (!((tag >> 24) & 0xEFUL) && (!WtLinkOK(*(const UInt32 *)(a + 12)) || !WtLinkOK(*(const UInt32 *)(a + 0x1C))))
        return "it is free, with a link unaligned or outside the bounds";
    return NULL;
}

/* one header decoded: the tag word (its byte & 0xEF == 0: free, as +052B0 tests), the size, the next block and
 * whether its +0 points back here; a free block's links (+0xC next, +0x1C previous), in use its +0xC (hc printed the
 * relative handle there); whether the engine took it */
static void WtHdrLine(const char *at, UInt32 a)
{
    UInt32 tag = *(const UInt32 *)(a + 4), sz = *(const UInt32 *)(a + 8), w3 = *(const UInt32 *)(a + 12),
           w7 = *(const UInt32 *)(a + 0x1C), nx = a + sz;
    int fr = !((tag >> 24) & 0xEFUL), back = -1;
    long eb = EbOwned(a + 0x10UL);
    if (sz >= 0x10UL && sz <= 0x1000000UL && nx >= gWt.zLo && nx + 4UL <= gWt.zHi) back = *(const UInt32 *)nx == a;
    LogF("run 5 watch (%s): block 0x%08lX (the state + 0x%lX): tag 0x%08lX (%s), size 0x%lX, the next block 0x%08lX %s; "
         "+0xC 0x%08lX, +0x1C 0x%08lX%s; %s%s", at, (unsigned long)a, (unsigned long)(a - gWt.state),
         (unsigned long)tag, fr ? "FREE" : "in use", (unsigned long)sz, (unsigned long)nx,
         back > 0 ? "points back" : back == 0 ? "does NOT point back" : "is outside the bounds", (unsigned long)w3,
         (unsigned long)w7, !fr ? "" : WtLinkOK(w3) && WtLinkOK(w7) ? " (the free links: as links can be)" :
         " (the free links: one unaligned or outside the bounds)", eb ? "the engine's block" : "not the engine's",
         eb ? (gEb[eb - 1].h ? " (temporary memory)" : " (the application heap)") : "");
}

static void WtDecode(const char *at)
{
    int i;
    LogF("run 5 watch (%s): %d block header(s) in the state + 0x%lX to + 0x%lX (0x%08lX-0x%08lX); %lu check(s), %lu "
         "header word(s) and %lu other word(s) changed so far", at, gWt.nHdr, (unsigned long)kWtLo,
         (unsigned long)(kWtLo + kWtLen), (unsigned long)gWt.base, (unsigned long)(gWt.base + kWtLen),
         (unsigned long)gWt.checks, (unsigned long)gWt.hdrWords, (unsigned long)gWt.dataWords);
    for (i = 0; i < gWt.nHdr; i++) WtHdrLine(at, gWt.hdr[i]);
}

static void WtDump(const char *at)
{
    char line[200];
    UInt32 a, lo = gWt.state + kWtDumpLo;
    int i, m;
    WtDecode(at);
    for (a = lo; a < lo + kWtDumpLen; a += 32) {
        m = RvFmt(line, (int)sizeof(line), "run 5 watch (%s): 0x%08lX (+0x%lX):", at, (unsigned long)a,
                  (unsigned long)(a - gWt.state));
        for (i = 0; i < 8; i++)
            m += RvFmt(line + m, (int)sizeof(line) - m, " %08lX", (unsigned long)*(const UInt32 *)(a + 4UL * (UInt32)i));
        LogF("%s", line);
    }
}

/* after each scan: a header WtHdrBad calls damaged is said, with its decode, the first time it is seen so (the first 32
 * a process, whatever the other lines' caps); one whole again may be said again */
static void WtBadScan(const char *at)
{
    int k, j, known;
    for (k = 0; k < gWt.nHdr; k++) {
        UInt32 a = gWt.hdr[k];
        const char *why = WtHdrBad(a);
        for (j = 0, known = -1; j < gWt.nBadAt; j++)
            if (gWt.badAt[j] == a) known = j;
        if (!why) {
            if (known >= 0) gWt.badAt[known] = gWt.badAt[--gWt.nBadAt];
            continue;
        }
        if (known >= 0 || gWt.saidBad >= 32) continue;
        gWt.saidBad++;
        if (gWt.nBadAt < kWtHdrMax) gWt.badAt[gWt.nBadAt++] = a;
        LogF("run 5 watch (%s): DAMAGE? block 0x%08lX (the state + 0x%lX): %s", at, (unsigned long)a,
             (unsigned long)(a - gWt.state), why);
        WtHdrLine(at, a);
    }
}

/* the region against its snapshot: each header word that changed logged (the first 200 a process), the other words
 * counted (a line for the first 64 checks that found some, and with every header change); then the snapshot is the
 * region again. Any change rescans the headers (and WtBadScan): a header word changed, or the headers found differ (a
 * block made or merged there), decodes them (the first 16 times); full: the decode and the dump, after a rescan */
static void WtCheck(const char *at, int full)
{
    const UInt32 *w;
    UInt32 i, nData = 0, nHdr = 0, firstData = 0, old[kWtHdrMax];
    int k, nOld, same;
    if (gWt.on <= 0) return;
    w = (const UInt32 *)gWt.base;
    gWt.checks++;
    for (i = 0; i < kWtLen / 4; i++) {
        UInt32 v = w[i], a = gWt.base + 4 * i;
        int h;
        if (v == gWt.snap[i]) continue;
        h = WtHdrOf(a);
        if (h >= 0) {
            nHdr++;
            if (gWt.saidHdr < 200) {
                gWt.saidHdr++;
                LogF("run 5 watch (%s): a header word changed: 0x%08lX (block 0x%08lX + 0x%lX, the state + 0x%lX): "
                     "0x%08lX -> 0x%08lX", at, (unsigned long)a, (unsigned long)gWt.hdr[h],
                     (unsigned long)(a - gWt.hdr[h]), (unsigned long)(a - gWt.state), (unsigned long)gWt.snap[i],
                     (unsigned long)v);
            }
        } else {
            if (!nData) firstData = a;
            nData++;
        }
        gWt.snap[i] = v;
    }
    gWt.hdrWords += nHdr;
    gWt.dataWords += nData;
    if (nData && (nHdr || gWt.saidData < 64)) {
        gWt.saidData++;
        LogF("run 5 watch (%s): %lu other word(s) changed, the first at 0x%08lX (the state + 0x%lX)", at,
             (unsigned long)nData, (unsigned long)firstData, (unsigned long)(firstData - gWt.state));
    }
    if (!nHdr && !nData && !full) return;
    nOld = gWt.nHdr;
    for (k = 0; k < nOld; k++) old[k] = gWt.hdr[k];
    WtScan();
    WtBadScan(at);
    same = nOld == gWt.nHdr;
    for (k = 0; same && k < nOld; k++) same = old[k] == gWt.hdr[k];
    if (full) WtDump(at);
    else if ((nHdr || !same) && gWt.saidDecode < 16) {
        gWt.saidDecode++;
        WtDecode(at);
    }
}

/* the region inside [lo, hi), the region's end not wrapping */
static Boolean WtHolds(UInt32 st, UInt32 lo, UInt32 hi)
{
    return st + kWtLo > st && st + kWtLo >= lo && st + kWtLo + kWtLen <= hi;
}

/* the first [20] call's state arms the watch, once a process, if WtBounds' range holds the region; the line before
 * says each value WtBounds read */
static void WtArm(const RvCtx *c, UInt32 st)
{
    UInt32 lo = 0, hi = 0;
    int br;
    if (gWt.on > 0) {
        if (st != gWt.state && !gWt.otherState++)
            LogF("run 5 watch: ctx %lu's [20] brings another state, 0x%08lX; the watch stays on 0x%08lX",
                 c ? (unsigned long)c->id : 0UL, (unsigned long)st, (unsigned long)gWt.state);
        return;
    }
    if (gWt.on < 0) return;
    br = WtBounds(&lo, &hi);
    LogF("run 5 watch: the state 0x%08lX, its region 0x%08lX-0x%08lX; the bounds of the reads: %s 0x%08lX-0x%08lX "
         "(SysZone 0x%08lX, its bkLim 0x%08lX, + 0x10; the RAM 0x%08lX by Gestalt 'ram ', at most 1.5 GB, less 2 MB); "
         "Gestalt 'vm  ' "
         "0x%08lX (bit 0: VM on); MemTop 0x%08lX (not used)", (unsigned long)st, (unsigned long)(st + kWtLo),
         (unsigned long)(st + kWtLo + kWtLen),
         br == 1 ? "NONE (no RAM size, or under 64 MB)" : br == 2 ? "NONE (SysZone below 0x1000, above 16 MB or unaligned)" :
         br == 3 ? "NONE (its bkLim not above it, unaligned, or not below the RAM's top less 2 MB)" :
         WtHolds(st, lo, hi) ? "holding the region," : "NOT holding the region,", (unsigned long)lo, (unsigned long)hi,
         (unsigned long)gWtZv[0], (unsigned long)gWtZv[1], (unsigned long)gWtZv[2], (unsigned long)gWtZv[3],
         (unsigned long)gWtZv[4]);
    if (br || !WtHolds(st, lo, hi)) {
        gWt.on = -1;
        LogF("run 5 watch: OFF: the region is not inside the bounds");
        return;
    }
    if ((UInt32)&gWt < st + kWtLo + kWtLen && (UInt32)&gWt + sizeof(gWt) > st + kWtLo) {
        gWt.on = -1;                            /* its own snapshot would change under it */
        LogF("run 5 watch: OFF: the range holds the watch's own data (0x%08lX)", (unsigned long)&gWt);
        return;
    }
    gWt.state = st;
    gWt.base = st + kWtLo;
    gWt.zLo = lo;
    gWt.zHi = hi;
    gWt.on = 1;
    memcpy(gWt.snap, (const void *)gWt.base, kWtLen);
    WtScan();
    LogF("run 5 watch: armed by ctx %lu's first [20] call: the state 0x%08lX; reads within 0x%08lX-0x%08lX; the "
         "engine's own data at 0x%08lX (the watch) and 0x%08lX (its block table), its log buffer at 0x%08lX",
         c ? (unsigned long)c->id : 0UL, (unsigned long)st, (unsigned long)lo, (unsigned long)hi,
         (unsigned long)&gWt, (unsigned long)&gEb[0], (unsigned long)gLogBuf);
    WtDump("armed");
    WtBadScan("armed");
    EbList("the watch armed");
}

/* each RAVE frame's end (RenderEnd) */
static void WtFrame(const RvCtx *c)
{
    char at[48];
    if (gWt.on <= 0 || !c) return;
    RvFmt(at, (int)sizeof(at), "ctx %lu frame %lu", (unsigned long)c->id, (unsigned long)c->frames);
    WtCheck(at, 0);
}

/* each OpenGL frame's end: the swap, [29] (GlEntry), k its count this process. An OpenGL context's frames do not
 * reach RenderEnd: QEMU round 4 made no check before the first refused draw */
static void WtGlSwap(const RvCtx *c, UInt32 k)
{
    char at[48];
    if (gWt.on <= 0) return;
    RvFmt(at, (int)sizeof(at), "ctx %lu swap %lu", c ? (unsigned long)c->id : 0UL, (unsigned long)k);
    WtCheck(at, 0);
}

/* T2's QEMU check (TCL.md section 12): a buffer draw refused for an index outside its grant, its call whole, the first
 * four a process: what the renderer passed (the list as its type reads it, and its first 8 words raw), so that a list
 * this engine misreads shows its form */
static UInt32 gVbBeyondSaid = 0;

static void GlVbBeyondNote(const RvCtx *c, int n, const RvVbGrant *g, UInt32 nv, long idx, UInt32 type, long bias,
                           UInt32 cnt, UInt32 mode, UInt32 at)
{
    char line[400];
    int m;
    UInt32 i;
    gVbBeyondSaid++;
    m = RvFmt(line, (int)sizeof(line), "ctx %lu: GL[%d] refused (%lu of 4 logged): mode %lu, %lu indices of type 0x%lX at "
              "0x%08lX, base %ld; its grant format %lu (%lu bytes a vertex, %lu of them, %s); position %lu the first "
              "outside; the list as that type:", (unsigned long)c->id, n, (unsigned long)gVbBeyondSaid,
              (unsigned long)mode, (unsigned long)cnt, (unsigned long)type, (unsigned long)idx, bias,
              (unsigned long)g->fmt, (unsigned long)g->stride, (unsigned long)nv, g->tcl ? "TCL" : "today's",
              (unsigned long)at);
    for (i = 0; i < cnt && i < 12; i++)
        m += RvFmt(line + m, (int)sizeof(line) - m, " %lu", (unsigned long)RvVbIdx((const void *)idx, type, i));
    LogF("%s", line);
    m = RvFmt(line, (int)sizeof(line), "ctx %lu: GL[%d] refused: the list's first 8 words:", (unsigned long)c->id, n);
    for (i = 0; i < 8; i++)
        m += RvFmt(line + m, (int)sizeof(line) - m, " %08lX", (unsigned long)((const UInt32 *)(idx & ~3L))[i]);
    LogF("%s", line);
    if (gWtCall.n == n)                         /* run 5: the call as it came, and who called */
        LogF("ctx %lu: GL[%d] refused: the call whole (run 5): r3 0x%08lX r4 0x%08lX r5 0x%08lX r6 0x%08lX r7 0x%08lX "
             "r8 0x%08lX r9 0x%08lX r10 0x%08lX; its caller's return address 0x%08lX", (unsigned long)c->id, n,
             (unsigned long)gWtCall.r[0], (unsigned long)gWtCall.r[1], (unsigned long)gWtCall.r[2],
             (unsigned long)gWtCall.r[3], (unsigned long)gWtCall.r[4], (unsigned long)gWtCall.r[5],
             (unsigned long)gWtCall.r[6], (unsigned long)gWtCall.r[7], (unsigned long)gWtCall.lr);
    WtCheck("a refused buffer draw", 1);       /* run 5 */
}

/* run 32: a buffer draw's parts (GlVbDraw), in time base ticks, so that the next design can take on the largest. Run
 * 31's M4 priced our side of a draw at about 14.5 us and 84 ns an index, without its parts. Each part lies between
 * two time base reads (nine a draw). The parts: the grant's look-up, the index bounds pass and the checks before ENTER;
 * ENTER and GlFrame (a frame's opening, if a buffer draw opens it: RingOff's wait for the last swap among it); the
 * state through Prepare (GlUnits, the state block, T2's constants, Prepare); the arrays' layout, the census, FlushBatch
 * and Drew; P2e.1's copies with P2e.2's spills (their bit map's passes too); the arrays' packet; the index packing; the
 * indexed packets and the counts. Each part counts every draw that reached it (a draw the read-back path sends counts
 * in the first two only); the draws counted are those sent. With the full log, a "VBS" line each second while buffer draws
 * come, and the process's totals with GlVbLine's */
enum { kVbsLook, kVbsFrame, kVbsSetup, kVbsCensus, kVbsCopy, kVbsArrays, kVbsPack, kVbsPacket, kVbsParts };
static struct { double tb[kVbsParts]; UInt32 draws, indices, t0; } gVbs, gVbsAll;

/* ticks as milliseconds, to a hundredth */
static void GlMs(char *o, int cap, double ticks)
{
    double v = ticks * gUsPerTB / 10.0;
    UInt32 t = v > 2.0e9 ? 2000000000UL : (UInt32)(long)(v + 0.5);
    (void)RvFmt(o, cap, "%lu.%02lu", (unsigned long)(t / 100), (unsigned long)(t % 100));
}

static void GlVbsLog(const RvCtx *c, const char *when, const double *tb, UInt32 draws, UInt32 indices)
{
    char f[kVbsParts + 1][16];
    double sum = 0.0;
    int i;
    for (i = 0; i < kVbsParts; i++) {
        GlMs(f[i], (int)sizeof(f[i]), tb[i]);
        sum += tb[i];
    }
    GlMs(f[kVbsParts], (int)sizeof(f[kVbsParts]), sum);
    LogF("VBS ctx %lu: %s: %lu buffer draw(s) sent, %lu indices; ms: look-up and bounds %s, ENTER and the frame %s, "
         "state and Prepare %s, census and flush %s, copies %s, arrays packet %s, index packing %s, index packets %s (%s "
         "in all)", (unsigned long)c->id, when, (unsigned long)draws, (unsigned long)indices, f[kVbsLook], f[kVbsFrame],
         f[kVbsSetup], f[kVbsCensus], f[kVbsCopy], f[kVbsArrays], f[kVbsPack], f[kVbsPacket], f[kVbsParts]);
}

/* once a second while buffer draws come: the last second's parts, then into the process's totals */
static void GlVbSplitLine(const RvCtx *c, UInt32 now)
{
    char ms[16], when[32];
    int i;
    if (!LOUD) return;
    if (!gVbs.t0) { gVbs.t0 = now; return; }
    if (gUsPerTB <= 0.0 || (double)(now - gVbs.t0) * gUsPerTB < 1.0e6) return;
    GlMs(ms, (int)sizeof(ms), (double)(now - gVbs.t0));
    (void)RvFmt(when, (int)sizeof(when), "the last %s ms", ms);
    GlVbsLog(c, when, gVbs.tb, gVbs.draws, gVbs.indices);
    for (i = 0; i < kVbsParts; i++) {
        gVbsAll.tb[i] += gVbs.tb[i];
        gVbs.tb[i] = 0.0;
    }
    gVbsAll.draws += gVbs.draws;
    gVbsAll.indices += gVbs.indices;
    gVbs.draws = gVbs.indices = 0;
    gVbs.t0 = now;
}

/* [31]/[32](rctx, buffer, 2, GL mode, base, count, index type, indices) and [12]/[13](dc, buffer, indices, type, base,
 * count, mode): an indexed draw from a grant (OPENGL.md "P2d as designed", 4). Not drawn, each said once and counted: a
 * buffer that is no live grant, points and lines (P2c's), a polygon mode other than fill, an index outside its grant,
 * fog (the formats 1-3 carry no fog factor), an unreadable index list. Drawn by the read-back path: unit 0's ADD, the
 * ring off, a failed self-test, and (P2e.2) a draw that references a vertex an earlier draw used when there is no room
 * for its fresh copies. Otherwise Prepare with the layout's buffer form (C1, or C2 under RV_F_VBW1), culling and flat
 * shading in hardware, the census, then (P2e) the copy of the new vertices into the region, (P2e.2) the fresh copies
 * of the used ones past the grant with their indices, then the arrays and the indices through the ring */
static void GlVbDraw(int n, RvCtx *c, long rctx, long vb, long idx, UInt32 type, long bias, long cntArg, UInt32 mode)
{
    RvVbGrant *g;
    UInt32 cnt = (UInt32)cntArg, nv, prim, i, mn = 0xFFFFFFFFUL, mx = 0, sz = type == 0x1405UL ? 4 : type == 0x1403UL ? 2 : 1,
           nsp = 0, sb = 0;                     /* P2e.2: the references to a vertex an earlier draw used; their copies'
                                                 * first index (GlVbSpill) */
    unsigned long op = 0, op2;
    int want, unit1 = 0, two = 0, approx = 0, rule = RV_GLC_MOD, col, lay, key, rb = 0;
    UInt32 ts0, ts1, ts2;                       /* run 32's split (gVbs) */
    if (!c || !c->gl || !Ready() || cntArg <= 0) return;
    ts0 = RvTB();
    g = GlVbGrantOf((UInt32)vb);
    if (!g) {
        gVb.stale++;
        if (ONCE(35, 1))
            LogF("ctx %lu: GL[%d]: buffer 0x%08lX is no live grant of [30]'s (a grant the ring passed, or one this table "
                 "dropped): not drawn", (unsigned long)c->id, n, (unsigned long)vb);
        return;
    }
    nv = (g->end - g->at) / g->stride;
    if (g != &gVbG[(gVbHead + gVbN - 1) % kVbGrantsMax]) gVb.older++;  /* Apple's engine holding two buffers would show */
    if (bias < 0) gVb.negBase++;                /* a later lock appended to the grant it holds (P2d's QEMU capture) */
    prim = RvVbPrim(mode);
    if (!prim) {
        gVb.lines++;
        if (ONCE(35, 0x100 | (mode & 0xFF)))
            LogF("ctx %lu: GL[%d]: mode %lu from a buffer: points and lines are not drawn yet (P2c's)", (unsigned long)c->id,
                 n, (unsigned long)mode);
        return;
    }
    if (RvVbTrim(prim, cnt) != cnt) {           /* whole primitives only, as Gallium sends (u_trim_pipe_prim) */
        gVb.trimmed++;
        if (ONCE(35, 8))
            LogF("ctx %lu: GL[%d]: mode %lu with %lu indices: %lu drawn, whole primitives only (as GL draws them)",
                 (unsigned long)c->id, n, (unsigned long)mode, (unsigned long)cnt, (unsigned long)RvVbTrim(prim, cnt));
        cnt = RvVbTrim(prim, cnt);
        if (!cnt) return;
    }
    if (!GlVbFill(rctx)) {
        gVb.notFill++;
        if (ONCE(35, 2))
            LogF("ctx %lu: GL[%d]: a polygon mode other than fill (GL state +0x21C/+0x220): not drawn yet (P2c's)",
                 (unsigned long)c->id, n);
        return;
    }
    if (!GlPtrOK((const void *)(idx & ~3L)) || (sz > 1 && (idx & (long)(sz - 1))) || cnt > 0x40000UL) {
        if (ONCE(35, 3))
            LogF("ctx %lu: GL[%d]: index list 0x%08lX (type 0x%lX, %lu indices) not read: not drawn", (unsigned long)c->id,
                 n, (unsigned long)idx, (unsigned long)type, (unsigned long)cnt);
        return;
    }
    if (GlTsDraw(c, rctx, (int)g->tcl, n, 1, g->fmt, cnt)) {     /* T2's samples: its call and the first three vertices
                                                                  * it draws, those inside its grant (a draw refused
                                                                  * below for an index is a sample too) */
        int le = gGlEng7 != 0xFFFFFFFFUL && (gGlEng7 & 4UL);
        GlTsIdx(mode, type, bias, idx, cnt);
        for (i = 0; i < cnt && i < 3; i++) {
            long k = (long)RvVbIdx((const void *)idx, type, i) - bias;
            if (k >= 0 && (UInt32)k < nv) GlTsVert(i, gVbApp + g->at + (UInt32)k * g->stride, (int)(g->stride / 4), le);
        }
    }
    for (i = 0; i < cnt; i++) {                 /* every index inside its grant: the GPU never fetches beyond one */
        long k = (long)RvVbIdx((const void *)idx, type, i) - bias;
        if (k < 0 || (UInt32)k >= nv) {
            gVb.beyond++;
            if (ONCE(35, 4))
                LogF("ctx %lu: GL[%d]: index %lu (base %ld) is outside its grant's %lu vertices: not drawn",
                     (unsigned long)c->id, n, (unsigned long)RvVbIdx((const void *)idx, type, i), bias, (unsigned long)nv);
            if (gVbBeyondSaid < 4) GlVbBeyondNote(c, n, g, nv, idx, type, bias, cnt, mode, i);
            return;
        }
        if ((UInt32)k < mn) mn = (UInt32)k;
        if ((UInt32)k > mx) mx = (UInt32)k;
        if (gVbUsed && gPrefVbSpill && GlVbBit(gVbUsed, g->at + (UInt32)k * g->stride)) nsp++;   /* P2e.2 */
    }
    if (LOUD && ONCE(36, (UInt32)n)) {          /* each entry's first two draws: what Apple's engine wrote, read once */
        UInt32 k3 = cnt < 3 ? cnt : 3;          /* from the grant (P2d's in VRAM uncached: slow, but twice an entry) */
        int le = gGlEng7 != 0xFFFFFFFFUL && (gGlEng7 & 4UL);
        LogF("ctx %lu: GL[%d] from a buffer: its grant at VRAM 0x%08lX, format %lu (%lu bytes a vertex, %lu of them), "
             "mode %lu, %lu indices of type 0x%lX, base %ld, referencing %lu-%lu; the first %lu it draws, each word as the "
             "CPU reads it (%s):", (unsigned long)c->id, n, (unsigned long)(gVbOff + g->at), (unsigned long)g->fmt,
             (unsigned long)g->stride, (unsigned long)nv, (unsigned long)mode, (unsigned long)cnt, (unsigned long)type, bias,
             (unsigned long)mn, (unsigned long)mx, (unsigned long)k3,
             le ? "written in the Radeon's order: each word byte-reversed" : "written big-endian");
        for (i = 0; i < k3; i++) {
            char what[40];
            UInt32 s = RvVbIdx((const void *)idx, type, i) - (UInt32)bias;
            (void)RvFmt(what, (int)sizeof(what), "vb[%lu]", (unsigned long)s);
            GlWords(what, gVbApp + g->at + s * g->stride, g->stride / 4);
        }
    }
    if (!g->tcl && c->fog.m != RV_FOG_NONE && !(c->features & RV_F_NOFOG)) {     /* (T2: a TCL program fogs) */
        gVb.fog++;
        if (ONCE(35, 5))
            LogF("ctx %lu: GL[%d]: fog is on, and a format %lu buffer has no fog factor: not drawn (Apple's engine asks "
                 "formats 4-6 with fog, which are refused)", (unsigned long)c->id, n, (unsigned long)g->fmt);
        return;
    }
    ts1 = RvTB();
    gVbs.tb[kVbsLook] += (double)(ts1 - ts0);
    want = (n == 13 || n == 32) && g->fmt != 3;
    {
        ENTER(c);
        c->st.cVTri++;
        if (!GlFrame(c)) { LEAVE(c); return; }
        ts2 = RvTB();
        gVbs.tb[kVbsFrame] += (double)(ts2 - ts1);
        if (S->vbTest == 0 && RvHwRingReady()) GlVbSelfTest(c);
        if (!RvHwRingReady()) { rb = 1; gVb.rbRing++; }
        else if (S->vbTest < 0) { rb = 1; gVb.rbTest++; }
        if (!rb) {
            if (want && !TexValid(c->glu[0].tex, RV_TEX_MAGIC)) want = 0;
            two = GlUnits(c, want, &op, &rule, &unit1, &approx);
            if (two && g->fmt != 1) {           /* unit 1 on, but Apple's engine wrote no coordinates for it */
                two = 0;
                gVb.unit1Fmt2++;
                if (ONCE(35, 6))
                    LogF("ctx %lu: GL[%d]: unit 1 is on but the buffer is format %lu (no unit 1 coordinates): unit 0 alone",
                         (unsigned long)c->id, n, (unsigned long)g->fmt);
            }
            col = want ? RvVbCol(rule) : RV_VBC_ASIS;
            if (col < 0) { rb = 1; gVb.rbAdd++; }
        }
        if (!rb && nsp && (cnt > RV_VB_MAX_IDX || (sb = GlVbSpill(g, nsp)) == 0)) {
            rb = 1;                             /* P2e.2: no room for the fresh copies (or a draw of several packets):
                                                 * the read-back path draws it from RAM, exactly */
            gVb.rbSpill++;
        }
        if (!rb) {
            c->glTwo = two;
            c->tex = want ? c->glu[0].tex : NULL;
            c->si[kQATag_TextureOp] = op;
            GlStateBlock(c, rctx, want && (c->glu[0].env == RV_GLENV_BLEND || c->glu[0].combine ||
                                           (unit1 && (c->glu[1].env == RV_GLENV_BLEND || c->glu[1].combine))));
            if (g->tcl) {                       /* T2: the grant's TCL layout: its key (the format, the colour stream's
                                                 * rule, fog's formula), the constants and viewport (0: not drawn) */
                int fm = GlTclFogM(c);
                key = fm >= 0 && GlTclState(c, rctx, fm) ? RV_TCL_KEY(g->fmt, col, fm) : 0;
                c->tclKey = key;
            } else {
                key = RV_VB_KEY(g->fmt, want && (c->features & RV_F_VBW1) != 0, col);
                c->vbKey = key;
            }
            c->vbCull = RvVbCullMode(c->glFront, c->glCull, S->vbFaceFlip != 0);
            c->vbColCtl = c->glShade == 1 ? R3D_GA_FLAT_ALL | R3D_PROVOKING_VERTEX_LAST : R3D_GA_GOURAUD_ALL;
            c->glW = 1;                         /* the full layouts (no lean): every buffer layout has its W */
            lay = key ? Prepare(c, want, 0, 0, &op2, NULL, -1) : -1;
            c->glW = 0;
            c->vbKey = 0;
            c->tclKey = 0;
            gVbs.tb[kVbsSetup] += (double)(RvTB() - ts2);
            if (lay < 0 && g->tcl) {
                gVb.tclRefused++;
                if (ONCE(35, 9))
                    LogF("ctx %lu: GL[%d]: a format %lu buffer in the TCL layout was not drawn (%s)", (unsigned long)c->id,
                         n, (unsigned long)g->fmt, key ? "Prepare refused its layout" :
                         "its state gives no TCL constants: alpha fog, or a value not finite");
            }
            if (lay >= 0) {
                RvGlCenIn ci;
                RvVbArr a[4];
                UInt32 d0 = gRvDwords, tb0 = RvTB(), tris = RvVbListCount(prim, cnt) * (prim == R3D_PRIM_QUADS ||
                                                                           prim == R3D_PRIM_QUAD_STRIP ? 2 : 1);
                int na = g->tcl ? RvTclArrays(lay, key, a) : RvVbArrays(lay, key, a), ok;
                UInt32 ts3, ts4, ts5, ts6, ts7;         /* run 32's split */
                if (RvLayBase(lay) == RV_LAY_L) c->glTwoDraws++;
                if (g->tcl) {
                    gVb.tclDraws++;
                    if (RV_TCL_FOGM(key) != RV_TCL_FOG_NONE) gVb.tclFog++;
                }
                ci.entry = n;
                ci.textured = want;
                ci.unit1 = unit1;
                ci.two = RvLayBase(lay) == RV_LAY_L;
                ci.persp = g->tcl || !RV_VB_C2(key) || RvLayBase(lay) == RV_LAY_G;    /* (T2: the GPU's own w) */
                ci.blendOn = c->glBlendOn;
                ci.alphaOn = c->alphaOn;
                ci.offsetFill = c->glPolyOn;
                for (i = 0; i < 2; i++) {
                    ci.env[i] = c->glu[i].env;
                    ci.combine[i] = c->glu[i].combine;
                    ci.base[i] = c->glu[i].base;
                }
                ci.fog = c->fog.m;
                ci.blendSrc = c->si[kQATagGL_BlendSrc];
                ci.blendDst = c->si[kQATagGL_BlendDst];
                ci.depthFn = c->si[kQATag_ZFunction];
                ci.cull = c->glCull;
                GlCensusAdd(c, &ci);
                FlushBatch();
                Drew(c);
                RvClearDrew(&c->clr);           /* as Sent() for every other path: neither buffer is as its last clear
                                                 * left it from here, even if a packet below is not sent (F7) */
                ts3 = RvTB();
                gVbs.tb[kVbsCensus] += (double)(ts3 - tb0);
                if (gVbRam && na) {             /* P2e.1: the vertices this draw references that no earlier draw of its
                                                 * grant used, into the region run by run before the packets (the
                                                 * ring's commit fences them) */
                    UInt32 vn, vx, v, from = 0, nb, runs = 0, bytes = 0, tc = RvTB(), newv;
                    if (nsp) {                  /* P2e.2, first, while a used bit still means an earlier draw's: each
                                                 * reference to a used vertex from its own fresh copy past the grant
                                                 * (Apple's engine may have rewritten it since, and its first copy may
                                                 * still be read by that draw), the indices packed as the GPU takes them */
                        UInt32 k = 0;
                        for (i = 0; i < cnt; i++) {
                            UInt32 w = RvVbIdx((const void *)idx, type, i) - (UInt32)bias, o = g->at + w * g->stride;
                            if (k < nsp && GlVbBit(gVbUsed, o)) {
                                RvCopyToVram(gVbOff + g->at + (sb + k) * g->stride, gVbRam + o, g->stride);
                                w = sb + k++;
                            }
                            if (i & 1) gBatch[1 + i / 2] |= w << 16;
                            else gBatch[1 + i / 2] = w;
                        }
                        bytes += k * g->stride;
                        c->st.vbSpills += k;
                        gVb.spills += k;
                        gVb.spillDraws++;
                        GlVbAdd(&gVb.spillKb, &gVb.spillBytes, k * g->stride);
                    }
                    newv = RvVbMarkNew(gVbUsed, g->at, g->stride, (const void *)idx, type, (UInt32)bias, cnt, &vn, &vx);
                    for (v = vn; newv && (nb = RvVbNextRun(gVbUsed, g->at, g->stride, &v, vx, &from)) != 0; runs++) {
                        RvCopyToVram(gVbOff + from, gVbRam + from, nb);
                        bytes += nb;
                    }
                    if (bytes) {                /* the first uses' runs and P2e.2's fresh copies */
                        c->st.vbCopyB += bytes;
                        GlVbAdd(&gVb.copyKb, &gVb.copyBytes, bytes);
                    }
                    if (runs) {
                        c->st.vbCopies += runs;
                        gVb.copies += runs;
                        gVb.copyVerts += newv;
                        gVb.copyDraws++;
                    }
                    tc = RvTB() - tc;
                    c->st.vbCopyTB += tc;
                    gVbCopyTicks += (double)tc;
                    if (S->dryRun)              /* what the GPU fetches: P2e.2's packed indices, else each vertex's own */
                        GlVbCopyCheck(c, n, g, idx, type, bias, cnt, rctx, newv, bytes, mn, mx, mode, nsp ? gBatch : NULL);
                }
                ts4 = RvTB();
                gVbs.tb[kVbsCopy] += (double)(ts4 - ts3);
                ok = na && RvSeqVbArrays(gVbOff + g->at, a, na);
                ts5 = ts6 = RvTB();
                gVbs.tb[kVbsArrays] += (double)(ts5 - ts4);
                if (ok && cnt <= RV_VB_MAX_IDX) {
                    if (!nsp) {                 /* P2e.2 packed them with its fresh copies' indices */
                        for (i = 0; i + 1 < cnt; i += 2)
                            gBatch[1 + i / 2] = (RvVbIdx((const void *)idx, type, i) - (UInt32)bias) |
                                                (RvVbIdx((const void *)idx, type, i + 1) - (UInt32)bias) << 16;
                        if (cnt & 1) gBatch[1 + cnt / 2] = RvVbIdx((const void *)idx, type, cnt - 1) - (UInt32)bias;
                    }
                    ts6 = RvTB();               /* (a draw of several packets packs as it sends: all "packets") */
                    ok = RvSeqVbIndexed(prim, gBatch, cnt, nsp ? sb + nsp - 1UL : mx);
                    gVb.packets++;
                } else if (ok) {                /* longer than one packet: whole list primitives, packet by packet */
                    UInt32 lp = RvVbListPrim(prim), np = RvVbListCount(prim, cnt), k, e[4], m = 0;
                    int per = lp == R3D_PRIM_QUADS ? 4 : 3, j;
                    for (k = 0; ok && k < np; k++) {
                        (void)RvVbListAt(prim, k, e);
                        for (j = 0; j < per; j++) {
                            UInt32 v = RvVbIdx((const void *)idx, type, e[j]) - (UInt32)bias;
                            if (m & 1) gBatch[1 + m / 2] |= v << 16;
                            else gBatch[1 + m / 2] = v;
                            m++;
                        }
                        if (m + (UInt32)per > RV_VB_MAX_IDX || k + 1 == np) {
                            ok = RvSeqVbIndexed(lp, gBatch, m, mx);
                            gVb.packets++;
                            m = 0;
                        }
                    }
                    gVb.lists++;
                }
                if (ok) {
                    g->drawn = 1;
                    g->idle = gRvIdleCount;
                    gVb.draws++;
                    gVb.indices += cnt;
                    c->st.draws++; c->st.verts += cnt; c->st.tris += tris; c->st.dwords += gRvDwords - d0;
                    gInfo.draws++; gInfo.vertices += cnt; gInfo.triangles += tris;
                    /* the pixel line's counts, as Sent() keeps them: under the blend word the packets went with (F6),
                     * two units (P1b), W = 1/w when textured (P1e). Not their pixels: a CPU read of VRAM costs more
                     * than the draw (trisVb says how many triangles the figures leave out) */
                    if (c->hwBlend & R3D_ALPHA_BLEND_ENABLE) { c->st.trisBlend += tris; gInfo.trisBlend += tris; }
                    else { c->st.trisCopy += tris; gInfo.trisCopy += tris; }
                    if (RvLayBase(lay) == RV_LAY_L) { c->st.trisTwo += tris; gInfo.trisTwo += tris; }
                    if (want && ci.persp) c->st.trisW += tris;
                    c->st.trisVb += tris;
                } else if (ONCE(35, 7)) {
                    LogF("ctx %lu: GL[%d]: a buffer draw could not be sent (%s)", (unsigned long)c->id, n, gRvWhere);
                }
                ts7 = RvTB();
                gVbs.tb[kVbsPack] += (double)(ts6 - ts5);
                gVbs.tb[kVbsPacket] += (double)(ts7 - ts6);
                if (ok) {
                    gVbs.draws++;
                    gVbs.indices += cnt;
                }
                c->st.drawTB += ts7 - tb0;
                GlVbSplitLine(c, ts7);
            }
        }
        LEAVE(c);
    }
    if (rb) {
        if (g->tcl) gVb.tclRb++;                /* T2: its vertices drawn by GlDraw's TCL path (GlVbTo128) */
        GlVbReadBack(c, rctx, g, (const void *)idx, type, bias, cnt, prim, want);
    }
}

/* the buffers' counts, at the census's prints and the context's deletion: two lines (LogF keeps 720 characters) */
static void GlVbLine(const RvCtx *c)
{
    if (gTcl.draws || gTcl.clip || gTcl.noState || gTcl.refused || gVb.tclGrants)      /* T2 (TCL.md section 6) */
        LogF("ctx %lu: T2, this process: %lu immediate draw(s) through the TCL layouts (%lu fogged by the program, %lu "
             "with two units; %lu strip(s) or fan(s) sent whole); not drawn with the renderer's TCL bit set: %lu clipped "
             "polygon(s) ([59]/[60]), %lu with no TCL constants, %lu Prepare refused; %lu grant(s) in the TCL layout, "
             "%lu buffer draw(s) from them (%lu fogged by the program), %lu by the read-back path, %lu not drawn",
             (unsigned long)c->id, (unsigned long)gTcl.draws, (unsigned long)gTcl.fog, (unsigned long)gTcl.two,
             (unsigned long)gTcl.hw, (unsigned long)gTcl.clip, (unsigned long)gTcl.noState, (unsigned long)gTcl.refused,
             (unsigned long)gVb.tclGrants, (unsigned long)gVb.tclDraws, (unsigned long)gVb.tclFog,
             (unsigned long)gVb.tclRb, (unsigned long)gVb.tclRefused);
    if (!gVb.grants && !gVb.refused && !gVb.stale) return;
    LogF("ctx %lu: P2d, this process: %lu grant(s) ([30], %lu KB, at most %lu KB in one frame; %lu turn(s) of the 2 MB "
         "ring, %lu wait(s) for the 3D engine, %lu record(s) dropped), %lu refused; [19] reported %lu KB used; self-test %s",
         (unsigned long)c->id, (unsigned long)gVb.grants, (unsigned long)gVb.kb, (unsigned long)(gVb.frameMax >> 10),
         (unsigned long)gVb.turns, (unsigned long)gVb.waits, (unsigned long)gVb.drops, (unsigned long)gVb.refused,
         (unsigned long)gVb.usedKb,
         !S ? "?" : S->vbTest > 0 ? (S->vbFaceFlip ? "passed (face flipped)" : "passed") : S->vbTest < 0 ? "FAILED" :
         "not run");
    LogF("ctx %lu: P2d, this process's buffer draws ([31]/[32]/[12]/[13]): %lu drawn (%lu indices, %lu packet(s), %lu cut "
         "into lists); %lu naming a grant older than the newest, %lu with a base index below 0, %lu trimmed to whole "
         "primitives; not drawn: %lu stale buffer(s), %lu index outside its grant, %lu not fill, %lu fogged, %lu points or "
         "lines; by the read-back path: %lu ADD, %lu ring off, %lu after a failed self-test; %lu with unit 1 on from a "
         "format 2 buffer", (unsigned long)c->id, (unsigned long)gVb.draws, (unsigned long)gVb.indices,
         (unsigned long)gVb.packets, (unsigned long)gVb.lists, (unsigned long)gVb.older, (unsigned long)gVb.negBase,
         (unsigned long)gVb.trimmed, (unsigned long)gVb.stale, (unsigned long)gVb.beyond, (unsigned long)gVb.notFill,
         (unsigned long)gVb.fog, (unsigned long)gVb.lines, (unsigned long)gVb.rbAdd, (unsigned long)gVb.rbRing,
         (unsigned long)gVb.rbTest, (unsigned long)gVb.unit1Fmt2);
    LogF("ctx %lu: P2e, this process: the grants in %s; %lu KB copied into the region in %lu ms (P2e.1: %lu vertices at "
         "their first use, in %lu runs, by %lu draws); the dry run's check: %lu draws, %lu vertex references compared, "
         "%lu differ (in %lu draws; on the window's edges: %lu as copied, %lu as Apple's engine left them); each draw's "
         "whole referenced range copied would be %lu KB",
         (unsigned long)c->id, gVbRam ? "RAM, copied" : gVbCpu ? "VRAM (P2d's)" : "nothing yet",
         (unsigned long)gVb.copyKb, (unsigned long)(long)(gVbCopyTicks * gUsPerTB / 1000.0),
         (unsigned long)gVb.copyVerts, (unsigned long)gVb.copies, (unsigned long)gVb.copyDraws,
         (unsigned long)gVb.chkDraws, (unsigned long)gVb.chkRefs, (unsigned long)gVb.chkDiff,
         (unsigned long)gVbDiffDraws, (unsigned long)gVbEdgeOld, (unsigned long)gVbEdgeNew, (unsigned long)gVbSpanKb);
    if (gVbRam)
        LogF("ctx %lu: P2e.2, this process: %lu references to a vertex an earlier draw of its grant used, drawn from fresh "
             "copies past the grant (%lu KB, in %lu draws; in the copies above)%s; %lu draws by the read-back path for want "
             "of room for them", (unsigned long)c->id, (unsigned long)gVb.spills, (unsigned long)gVb.spillKb,
             (unsigned long)gVb.spillDraws, gPrefVbSpill ? "" : "; off (the prefs' \"vbspill 0\")",
             (unsigned long)gVb.rbSpill);
    if (gVb.walks) {                            /* P2e.2's walk (GlVbReclaim) */
        double r = gVbWalkRead;
        unsigned long per = (unsigned long)(long)(r * 100.0 / (double)(long)gVb.walks + 0.5);
        LogF("ctx %lu: P2e.2's walk, this process: %s; %lu call(s), %lu%s record(s) read (%lu.%02lu a call, at most %lu "
             "in one); at most %lu record(s) in the table; %lu given up, %lu of them as the ring came round (the turn "
             "before's leftovers)", (unsigned long)c->id, !gVbWalk ? "every record, as built through 6b4be7a (the prefs' "
             "\"vbwalk 0\")" : "short", (unsigned long)gVb.walks,
             (unsigned long)(long)(r < 2.0e9 ? r : r / 1000.0), r < 2.0e9 ? "" : " thousand", per / 100UL, per % 100UL,
             (unsigned long)gVb.walkMax, (unsigned long)gVb.recMax, (unsigned long)gVb.gaveUp, (unsigned long)gVb.left);
    }
    if (gVbWalkChk)
        LogF("ctx %lu: P2e.2's walk, the dry run's check at every call (\"vbwalk 2\"): %lu call(s); %lu record(s) the walk "
             "as built through 6b4be7a would have given up too; %lu call(s) whose space did not start at the ring's top; "
             "%lu call(s) that found the table out of the ring's order", (unsigned long)c->id,
             (unsigned long)gVb.chkWalks, (unsigned long)gVb.chkMiss, (unsigned long)gVb.chkTop,
             (unsigned long)gVb.chkOrder);
    if (gVbRef)
        LogF("ctx %lu: P2e's check, each reference against the grant's earlier draws: %lu first references, %lu of them "
             "differing (the copy took the vertex before Apple's engine wrote it); %lu references to a vertex an earlier "
             "draw used: %lu rewritten by Apple's engine since that draw (in %lu draws; %lu on the window's edges), %lu "
             "unchanged since but differing (an earlier reference's difference, carried)", (unsigned long)c->id,
             (unsigned long)gVbFirst, (unsigned long)gVbFirstDiff, (unsigned long)gVbAgain, (unsigned long)gVbRewrite,
             (unsigned long)gVbRewriteDraws, (unsigned long)gVbRewriteEdge, (unsigned long)gVbStale);
    if (gVbRef)
        LogF("ctx %lu: P2e's check, at each grant's end (%lu grants, when the draws moved on to a newer one): %lu vertices "
             "a draw had used, compared with what their last draw found: %lu written over since (in %lu grants; %lu on "
             "the window's edges)", (unsigned long)c->id, (unsigned long)gVbEndScans, (unsigned long)gVbEndUsed,
             (unsigned long)gVbEndOver, (unsigned long)gVbEndGrants, (unsigned long)gVbEndEdge);
    if (gVbRef)
        LogF("ctx %lu: P2e.1's check, the copy's map against the check's own: %lu references not marked used after their "
             "draw's copy; at each grant's end, %lu vertices whose two marks disagree", (unsigned long)c->id,
             (unsigned long)gVbUnmarked, (unsigned long)gVbMapDiff);
    if (gVbTr) GlVbTrLines(c);                  /* the stale vertices' trace (vbtrace 1) */
    {                                           /* run 32's split: the process's totals, the current second's with them */
        double tb[kVbsParts], all = 0.0;
        int i;
        for (i = 0; i < kVbsParts; i++) {
            tb[i] = gVbsAll.tb[i] + gVbs.tb[i];
            all += tb[i];
        }
        if (all > 0.0) GlVbsLog(c, "this process", tb, gVbsAll.draws + gVbs.draws, gVbsAll.indices + gVbs.indices);
    }
}

/* P2e, each second after the pixel line (StatsLine, before its counts are cleared): what the copy took of a frame, so
 * "draw" can be read with and without it. Only for a context that drew from buffers this second */
static void GlVbSecondLine(const RvCtx *c)
{
    const RvStats *s = &c->st;
    UInt32 f = s->frames ? s->frames : 1;
    char ms[16];
    if (!s->trisVb && !s->vbCopies) return;
    Ms2(ms, sizeof(ms), TBtoUs(s->vbCopyTB) / f);
    LogF("ctx %lu: P2e: a frame: %lu KB copied into VRAM in %s ms of its draw time (%lu runs); P2e.2: %lu references "
         "from fresh copies (in those); the grants in %s", (unsigned long)c->id,
         (unsigned long)((s->vbCopyB / f + 512UL) >> 10), ms, (unsigned long)(s->vbCopies / f),
         (unsigned long)(s->vbSpills / f), gVbRam ? "RAM" : "VRAM (P2d's)");
}

/* the entries P2b does not draw: each logged once, then counted (OPENGL.md: P2c points and lines, P2d vertex buffers
 * and pixels) */
static void GlNotYet(RvCtx *c, int n)
{
    if (c && ONCE(24, (UInt32)n))
        LogF("ctx %lu: GL[%d] %s: not drawn yet (%s)", (unsigned long)c->id, n, GlName(n),
             (n >= 35 && n <= 46) || n == 8 || n == 9 || n == 14 || n == 15 ? "points and lines are P2c's" :
             "vertex buffers and pixels are P2d's");
}

/* TCL's phase T0: its captures (the prefs' tclcap line) */
#include "rv_tclcap.c"

/* TCL's phase T1: the [20] route (the prefs' tcl line) and the state log (tclstate) */
#include "rv_tcl.c"

/* one call of entry n: counted, the first kGlShow shown whole (with the full log), every one in its context's trace;
 * P2b's then drawn. T0's captures see each call before it draws (TcEntry); under capture B (a dry run) [30] grants
 * TCL's strides (TcGrant) and the buffer draws are logged only */
static long GlEntry(int n, long r3, long r4, long r5, long r6, long r7, long r8, long r9, long r10, double f1)
{
    RvCtx *c = n < 30 ? Ctx((const TQADrawContext *)r3) : GlCtxOf(r3);
    Boolean show = LOUD && gGlShown[n] < (n == 47 || n == 48 ? kGlShowTri : kGlShow);
    long ret = 0;
    int tc = gPrefTclCap ? TcModeNow() : 0;
    gGlCalls[n]++;
    if (n == 31 || n == 32) {                   /* run 5: the call whole, for a refusal's note (GlVbBeyondNote) */
        gWtCall.n = n;
        gWtCall.r[0] = r3; gWtCall.r[1] = r4; gWtCall.r[2] = r5; gWtCall.r[3] = r6;
        gWtCall.r[4] = r7; gWtCall.r[5] = r8; gWtCall.r[6] = r9; gWtCall.r[7] = r10;
        gWtCall.lr = gGlLR;
    }
    if (gHk.on) HkWhere(n);                     /* P2g: which kind of GL call this entry came in */
    if (show) {
        gGlShown[n]++;
        LogF("GL[%d] %s, call %lu (ctx %lu): r3 0x%lX r4 0x%lX r5 0x%lX r6 0x%lX r7 0x%lX r8 0x%lX r9 0x%lX r10 0x%lX "
             "f1 %ld/1000", n, GlName(n), (unsigned long)gGlCalls[n], c ? (unsigned long)c->id : 0UL, r3, r4, r5, r6,
             r7, r8, r9, r10, F1000((float)f1));
    }
    if (c && c->gl && n >= 30) c->glRctx = r3;  /* P2d: the renderer's context, for [12]/[13], which bring none */
    if (n == 30) {
        GlVbFmtCount(r4);
        ret = (gInfo.features & RV_F_GLCAP) ? GlVbAlloc(r4, (UInt32 *)r5, show) :
              tc == 2 ? TcGrant(c, r3, r4, (UInt32 *)r5) : GlVbGrant(c, r3, r4, (UInt32 *)r5, show);
    }
    if (show) GlDump(n, r3, r4, r5, r6, r7, r8, r9, r10);
    if ((n == 12 || n == 13 || n == 31 || n == 32) && (gInfo.features & RV_F_GLCAP))
        GlVbCheck(n, r4, r5, r6, r7, r8, r9, r10);
    if ((n == 19 || n == 29 || n == 30) && (gInfo.features & RV_F_GLCAP)) GlVbSizes(n, r4, r5, ret);
    if (c) TRACE(c, ("T GL[%d] %s (0x%lX, 0x%lX, 0x%lX, 0x%lX, 0x%lX, 0x%lX, 0x%lX, 0x%lX, f1 %ld/1000)%s", n, GlName(n),
                     r3, r4, r5, r6, r7, r8, r9, r10, F1000((float)f1), n == 30 ? (ret ? " -> a buffer" : " -> NULL") : ""));
    if (tc) TcEntry(n, c, r3, r4, r5, r6, r7, r8, r9, r10);     /* T0: the census and samples, before the draw */
    if (gPrefTclState) TlState(n, c, n < 30 ? (c ? c->glRctx : 0) : r3);  /* T1: the state log, before the call */
    if (gPrefTclWin) TlWin(n, r4, r5, r6, r7, r8, r9, r10, ret);          /* T1: its window, a line a call */
    if (n >= 23 && n <= 29) GlFrameCall(n, c, r4);
    else if (n >= 47 && n <= 60) GlDraw(n, c, r3, r4, r5, r6, r7);
    else if (n == 12 || n == 13 || n == 31 || n == 32) {    /* P2d: (dc, vb, indices, type, base, count, mode) and
                                                             * (rctx, vb, 2, mode, base, count, type, indices) */
        if (!(gInfo.features & RV_F_GLCAP) && tc != 2)
            GlVbDraw(n, c, n < 30 ? (c ? c->glRctx : 0) : r3, r4, n < 30 ? r5 : r10, (UInt32)(n < 30 ? r6 : r9), r7, r8,
                     (UInt32)(n < 30 ? r9 : r6));
    } else if (n == 19) {                       /* P2d: a statistic */
        if (!(gInfo.features & RV_F_GLCAP) && tc != 2) GlVbDone(r4, r5);
    } else if (n != 30) GlNotYet(c, n);
    if (n == 29) WtGlSwap(c, (UInt32)gGlCalls[29]);    /* run 5: the watch, at each OpenGL frame's end */
    GlFlushNow();
    return ret;
}

#define GL_E(n) static long GlE##n(long a, long b, long c, long d, long e, long f, long g, long h, double x) \
    { return GlEntry(n, a, b, c, d, e, f, g, h, x); }
/* run 5: [31] and [32] keep their caller's return address (gGlLR), for a refused draw's note */
#define GL_EL(n) static long GlE##n(long a, long b, long c, long d, long e, long f, long g, long h, double x) \
    { gGlLR = (UInt32)__builtin_return_address(0); return GlEntry(n, a, b, c, d, e, f, g, h, x); }
GL_E(3) GL_E(4) GL_E(5) GL_E(6) GL_E(7) GL_E(8) GL_E(9) GL_E(10) GL_E(11) GL_E(12) GL_E(13) GL_E(14) GL_E(15)
GL_E(17) GL_E(18) GL_E(19) GL_E(21) GL_E(22) GL_E(23) GL_E(24) GL_E(25) GL_E(26) GL_E(27) GL_E(28) GL_E(29)
GL_E(30) GL_EL(31) GL_EL(32) GL_E(33) GL_E(34) GL_E(35) GL_E(36) GL_E(37) GL_E(38) GL_E(39) GL_E(40) GL_E(41) GL_E(42)
GL_E(43) GL_E(44) GL_E(45) GL_E(46) GL_E(47) GL_E(48) GL_E(49) GL_E(50) GL_E(51) GL_E(52) GL_E(53) GL_E(54) GL_E(55)
GL_E(56) GL_E(57) GL_E(58) GL_E(59) GL_E(60) GL_E(61) GL_E(62) GL_E(63) GL_E(64) GL_E(65) GL_E(66) GL_E(67) GL_E(68)
GL_E(69) GL_E(70) GL_E(71) GL_E(72) GL_E(73) GL_E(74) GL_E(75) GL_E(76) GL_E(77) GL_E(78) GL_E(79)

/* the table getPtr 1021 hands a process whose prefs have RV_F_GL: UT's [0]-[2] as in gAtiTable, [16] and [20] NULL
 * (the renderer then recreates textures, and sends all GL state as tags: caller note sections 3 and 9) */
static void *const gGlTable[kGlEntries] = {
    (void *)AtiClearColor, (void *)AtiClearZ, (void *)AtiTexUpdate, (void *)GlE3, (void *)GlE4, (void *)GlE5,
    (void *)GlE6, (void *)GlE7, (void *)GlE8, (void *)GlE9, (void *)GlE10, (void *)GlE11, (void *)GlE12, (void *)GlE13,
    (void *)GlE14, (void *)GlE15, NULL, (void *)GlE17, (void *)GlE18, (void *)GlE19, NULL, (void *)GlE21,
    (void *)GlE22, (void *)GlE23, (void *)GlE24, (void *)GlE25, (void *)GlE26, (void *)GlE27, (void *)GlE28,
    (void *)GlE29, (void *)GlE30, (void *)GlE31, (void *)GlE32, (void *)GlE33, (void *)GlE34, (void *)GlE35,
    (void *)GlE36, (void *)GlE37, (void *)GlE38, (void *)GlE39, (void *)GlE40, (void *)GlE41, (void *)GlE42,
    (void *)GlE43, (void *)GlE44, (void *)GlE45, (void *)GlE46, (void *)GlE47, (void *)GlE48, (void *)GlE49,
    (void *)GlE50, (void *)GlE51, (void *)GlE52, (void *)GlE53, (void *)GlE54, (void *)GlE55, (void *)GlE56,
    (void *)GlE57, (void *)GlE58, (void *)GlE59, (void *)GlE60, (void *)GlE61, (void *)GlE62, (void *)GlE63,
    (void *)GlE64, (void *)GlE65, (void *)GlE66, (void *)GlE67, (void *)GlE68, (void *)GlE69, (void *)GlE70,
    (void *)GlE71, (void *)GlE72, (void *)GlE73, (void *)GlE74, (void *)GlE75, (void *)GlE76, (void *)GlE77,
    (void *)GlE78, (void *)GlE79
};

/* the table getPtr 1021 hands an OpenGL context: gGlTable; under T1's [20] route (tcl 1) and only to OpenGLRendererATI
 * 1.3.5 (rv_tcl.c TlGateNow), a copy whose [20] is the adapter (rv_tcl.c TlE20); under T0's capture B (tclcap 2, a dry
 * run), a copy whose [20] is the capture's stub (rv_tclcap.c TcE20), which takes precedence over the tcl line */
static void *GlTableFor(const RvCtx *c)
{
    int i;
    if (TcModeNow() != 2) {
        if (!TlModeNow() || !TlGateNow(c)) return (void *)gGlTable;
        if (!gTl.tableMade) {
            for (i = 0; i < kGlEntries; i++) gTl.table[i] = gGlTable[i];
            gTl.table[20] = (void *)TlE20;
            gTl.tableMade = 1;
        }
        if (!gTl.tableSaid) {
            gTl.tableSaid = 1;
            LogF("ctx %lu: T1: getPtr 1021 hands the OpenGL table with [20] T1's adapter (the [20] route: the renderer's "
                 "state sent as glrVendorUpdateHardwareState sends it, and \"no TCL\")", c ? (unsigned long)c->id : 0UL);
        }
        return (void *)gTl.table;
    }
    if (gPrefTcl && !gTl.refusedSaid) {
        gTl.refusedSaid = 1;
        LogF("T1: the prefs ask for tcl %lu, but capture B (tclcap 2) holds [20]: its stub, not T1's adapter",
             (unsigned long)gPrefTcl);
    }
    if (!gTc.tableMade) {
        for (i = 0; i < kGlEntries; i++) gTc.table[i] = gGlTable[i];
        gTc.table[20] = (void *)TcE20;
        gTc.tableMade = 1;
    }
    if (!gTc.tableSaid) {
        gTc.tableSaid = 1;
        LogF("ctx %lu: T0 B: getPtr 1021 hands the OpenGL table with [20] the capture's stub (R200_3D's answer)",
             c ? (unsigned long)c->id : 0UL);
    }
    return (void *)gTc.table;
}

/* ---- gestalt 1002: R200_3D's 9-entry engine table (engine note Table C). The renderer calls [8] and [7] at once
 * (glrSetConfigData); the rest are logged. [7]: R200_3D sets 1|2|8 from its DMA buffers' hardware flags; the renderer
 * keeps bits 0 and 1 in its config+0x80, and bit 2 (never set by R200_3D) marks every vertex format code with bit 31.
 * P2d step 0 (QEMU, 2026-12-01): 1|2|8 leaves Apple's engine writing the buffers big-endian, as 0 does;
 * with bit 2 it writes them in the Radeon's order, as ATI's renderer reads them back, so the GPU fetches them with no
 * swap. P2d answers 1|2|8 and bit 2 unless RV_F_NOVB, which gives the engine's earlier 0; the prefs' gl7 line overrides
 * both (a test's knob) ------------------------------------------------------------------------------------------- */
#define kGlEng7Ati 0xFUL
static long GlEng(int n, long a, long b)
{
    if (n == 7)
        gGlEng7 = gPrefGl7 != 0xFFFFFFFFUL ? gPrefGl7 : (gInfo.features & RV_F_NOVB) ? 0 : kGlEng7Ati;
    if (LOUD && n >= 0 && n < 9 && gGlEngCalls[n]++ < kGlShow) {
        if (n == 7)
            LogF("gestalt 1002 [7] (0x%lX, 0x%lX): flags 0x%lX (%s)", a, b, (unsigned long)gGlEng7,
                 gPrefGl7 != 0xFFFFFFFFUL ? "the prefs' gl7 line" :
                 gGlEng7 ? "R200_3D's bits 0, 1 and 3, and bit 2: buffers in the Radeon's order" : "none: RV_F_NOVB");
        else
            LogF("gestalt 1002 [%d] (0x%lX, 0x%lX)%s", n, a, b, n == 8 ? ": 0x4000" : "");
    }
    if (n == 7 && GlPtrOK((void *)b)) *(UInt32 *)b = gGlEng7;
    if (n == 8 && GlPtrOK((void *)b)) *(UInt32 *)b = 0x4000UL;       /* R200_3D's constant (code+0x70C40) */
    if (n <= 3) return kQANotSupported;         /* texture and bitmap access: not offered */
    if (n == 4 || n == 5) return 1;             /* VRAM compact and coalesce: R200_3D's 1 when its ARM call succeeds */
    return 0;
}
#define GL_ENG(n) static long GlEng##n(long a, long b) { return GlEng(n, a, b); }
GL_ENG(0) GL_ENG(1) GL_ENG(2) GL_ENG(3) GL_ENG(4) GL_ENG(5) GL_ENG(6) GL_ENG(7) GL_ENG(8)
static void *const gGlEngTable[9] = {
    (void *)GlEng0, (void *)GlEng1, (void *)GlEng2, (void *)GlEng3, (void *)GlEng4, (void *)GlEng5, (void *)GlEng6,
    (void *)GlEng7, (void *)GlEng8
};

/* the gestalts ATI's OpenGL renderer needs, answered as R200_3D answers them on a 9000 Pro (caller note section 1;
 * engine note Table C; 11-14 read again in R200_3D, code+0x701D4..0x7020C: 0x3C7FF and 0x3C79F, the caller note's
 * 0x37FF is a misreading). True when the selector was one of them */
static Boolean GlGestalt(unsigned long s, long *r)
{
    static UInt32 logged = 0;
    switch (s) {
    case 1001: *r = (long)(S ? S->vramSize : 0); break;     /* R200_3D: ARM_GetBufferSize, reported as board memory */
    case 1002: *r = (long)gGlEngTable; break;
    case 1005:                                  /* Apple's engine clips everything (OPENGL.md "The route"); T0's capture B
                                                 * (a dry run): 1, R200_3D's answer, the renderer's TCL bit set at first */
        *r = TcModeNow() == 2 ? 1 : 0;
        break;
    case kQAGestalt_TexturePixelTypesAllowed:
    case kQAGestalt_BitmapPixelTypesAllowed: *r = 0x3C7FFL; break;
    case kQAGestalt_TexturePixelTypesPreferred:
    case kQAGestalt_BitmapPixelTypesPreferred: *r = 0x3C79FL; break;
    default: return false;
    }
    if (LOUD && logged < 16) { logged++; LogF("gestalt %lu -> 0x%lX (OpenGL, RV_F_GL)", s, (unsigned long)*r); }
    return true;
}

/* the capture (RV_F_GLCAP): a GL context's every call traced from its creation, to kGlTraceLines */
static void GlTraceStart(RvCtx *c)
{
    c->traceLeft = kGlTraceLines;
    LogF("---- ctx %lu: OpenGL capture (RV_F_GLCAP): every call of this context traced, %lu lines at most ----",
         (unsigned long)c->id, (unsigned long)kGlTraceLines);
}

/* at a context's deletion: the table's calls so far, by entry; P2b's culled triangles and the draws it left out. The
 * totals are the full log's, and a test's own settings' (tclcap, tclstate, vbtrace); the short log has said each kind of
 * thing not drawn as it came */
static void GlCounts(const RvCtx *c)
{
    char b[640];
    int n = 0, i;
    if (!LOUD && !gPrefTclCap && !gPrefTclState && !gPrefVbTrace) return;
    b[0] = 0;
    for (i = 0; i < kGlEntries && n < (int)sizeof(b) - 24; i++)
        if (gGlCalls[i]) n += RvFmt(b + n, (int)sizeof(b) - n, "%s[%d] x%lu", n ? ", " : "", i, (unsigned long)gGlCalls[i]);
    LogF("ctx %lu: OpenGL table calls this process: %s", (unsigned long)c->id, n ? b : "none");
    if (gInfo.features & RV_F_GLCAP)
        LogF("ctx %lu: P2d step 0, this process: gestalt 1002 [7] answered 0x%lX%s; [30] by format: 1 x%lu, 2 x%lu, 3 "
             "x%lu, 4-6 x%lu, other x%lu; %lu buffer draw(s) checked, %lu vertex reference(s): position plausible "
             "big-endian only %lu, little-endian only %lu, both %lu, neither %lu; outside the rasterizer's range %lu; "
             "beyond their grant %lu; buffers no grant %lu, inside a grant %lu; index lists not read %lu",
             (unsigned long)c->id, (unsigned long)gGlEng7, gGlEng7 == 0xFFFFFFFFUL ? " (not asked)" : "",
             (unsigned long)gGlVbSt.fmt[0], (unsigned long)gGlVbSt.fmt[1], (unsigned long)gGlVbSt.fmt[2],
             (unsigned long)gGlVbSt.fmt[3], (unsigned long)gGlVbSt.fmt[4], (unsigned long)gGlVbSt.draws,
             (unsigned long)gGlVbSt.refs, (unsigned long)gGlVbSt.be, (unsigned long)gGlVbSt.le,
             (unsigned long)gGlVbSt.both, (unsigned long)gGlVbSt.neither, (unsigned long)gGlVbSt.outside,
             (unsigned long)gGlVbSt.beyond, (unsigned long)gGlVbSt.noBuf, (unsigned long)gGlVbSt.notStart,
             (unsigned long)gGlVbSt.badIdx);
    if (gInfo.features & RV_F_GLCAP)
        LogF("ctx %lu: P2d step 0, the grants: %lu KB in all, the largest %lu bytes; at most %lu KB in one frame (%lu "
             "frames ended by [29]); [19] reported %lu KB used (%lu call(s) not matched to a grant)", (unsigned long)c->id,
             (unsigned long)(gGlVbSt.grantB >> 10), (unsigned long)gGlVbSt.grantMax,
             (unsigned long)(gGlVbSt.frameMax >> 10), (unsigned long)gGlVbSt.frames, (unsigned long)(gGlVbSt.usedB >> 10),
             (unsigned long)gGlVbSt.usedUnknown);
    if (c->gl) {
        LogF("ctx %lu: OpenGL: %lu triangle(s) culled, %lu draw(s) left out (polygon modes: P2c); %lu draw(s) with "
             "perspective (W = 1/w, colour and fog perspective-correct), %lu with a 1/w that could not be used; %lu "
             "draw(s) with two texture units (P2c.4)", (unsigned long)c->id, (unsigned long)c->glCulled,
             (unsigned long)c->glSkipped, (unsigned long)c->glWDraws, (unsigned long)c->glWBad,
             (unsigned long)c->glTwoDraws);
        GlCensusLog(c, "at its deletion");
        GlVbLine(c);                            /* P2d */
    }
    TcLines(c);                                 /* TCL's T0: its census and counts (tclcap) */
    TlLines(c);                                 /* TCL's T1: the state log's line and [20]'s counts (tclstate, tcl) */
}

/* ==== P2g (OPENGL.md "P2g as designed"): the application's GL calls, timed at OpenGLLibrary's door ================= */

/* a call's time from its t0 to t1, charged inside or between frames, by kind and by function. A call an edge passed
 * in is split at the edge: its time at the edge's time, ours at what ours was then (an entry's LEAVE adds its time at
 * its end, so the entry that opens a frame counts after the open, as its FrameOpen does; the swap and the log come
 * before the end); with two edges or more, at the last. final: the call has returned, so its count and its bins too;
 * otherwise it is the call still running at a line, charged up to the line */
static void HkCharge(RvHkBlock *B, UInt32 j, const RvHkFrame *f, UInt32 t1, int final)
{
    UInt32 dt = t1 - f->t0, dO = gHk.ours - f->ours, n = gHk.seq - f->seq, k = B->kind[j];
    int in = gHk.inFrame != 0;
    if (dO > dt) dO = dt;                       /* (the engine's time inside a call is part of the call's) */
    if (!n) {
        if (in) { gHkSec.glIn += dt; gHkSec.oursIn += dO; }
        else { gHkSec.glOut += dt; gHkSec.oursOut += dO; }
    } else {
        UInt32 before = gHk.edgeTB - f->t0, after, oB = gHk.edgeOurs - f->ours, oA;
        int was = (n & 1) ? !in : in;           /* inside or between when the call began */
        if (before > dt) before = dt;
        after = dt - before;
        if (oB > dO) oB = dO;
        oA = dO - oB;
        if (was) { gHkSec.glIn += before; gHkSec.oursIn += oB; } else { gHkSec.glOut += before; gHkSec.oursOut += oB; }
        if (in) { gHkSec.glIn += after; gHkSec.oursIn += oA; } else { gHkSec.glOut += after; gHkSec.oursOut += oA; }
        if (final) { gHkSec.edgeCalls++; if (n > 1) gHkSec.multiEdge++; }
    }
    gHkSec.k[k].tb += dt;
    gHkSec.k[k].ours += dO;
    B->fn[j].tb += (double)dt;
    B->fn[j].ours += (double)dO;
    if (!final) return;
    gHkSec.calls++;
    gHkSec.k[k].calls++;
    B->fn[j].calls++;
    if (B->cat[j] < RV_HK_CATS) {               /* the bins: a call's fixed cost and its cost a vertex or an index */
        UInt32 cat = B->cat[j], b = 0, v, cnt = cat == RV_HK_CAT_UNLOCK ? gHkLastLock :
                                                cat == RV_HK_CAT_ARRAYS ? f->a3 : f->a2;
        RvHkBin *bn;
        if (cat == RV_HK_CAT_LOCK) gHkLastLock = f->a2;
        for (v = cnt; v > 1 && b < kHkBins - 1; v >>= 1) b++;
        bn = &gHkSec.bin[cat][b];
        bn->calls++;
        bn->apple += dt - dO;
        bn->ours += dO;
        bn->sum += cnt;
    }
}

/* the accounting: the trampoline calls it (with the engine's TOC) as each timed call returns, its frame on top of the
 * shadow stack. The frame popped, the call charged (a call inside another timed call is counted apart: its time is
 * the outer one's), the caller's return address given back. At the GL call's own level, task level; no log line, no
 * File Manager, no allocation, no wait */
static UInt32 HkAcct(RvHkFrame *f)
{
    RvHkBlock *B = gHkB;
    UInt32 lr = f->lr, j = ((const RvHkRec *)f->rec)->index;
    gHk.sp = (UInt32)f;
    if (B) {
        UInt32 depth = (UInt32)(f - &B->stack[0]) + 1;
        if (depth > gHkSec.deepest) gHkSec.deepest = depth;
        if (j < B->n) {
            if (depth > 1) {
                gHkSec.nested++;
                B->fn[j].nested++;
            } else {
                HkCharge(B, j, f, f->t1, 1);
            }
            if (gVbTr) GlVbTrCall(B, j, f);     /* the stale vertices' trace (a dry run's "vbtrace 1") */
        }
    }
    gHkSec.selfTB += RvTB() - f->t1;
    return lr;
}

/* a GL frame's edge: open (GlFrame, at FrameOpen's time) or its end (FrameLines, at the time it ends the frame) */
static void HkEdge(UInt32 tb, int open)
{
    if (!gHk.on) return;
    if (gHk.inFrame) gHkSec.wallIn += tb - gHkSec.edgeLast;
    else gHkSec.wallOut += tb - gHkSec.edgeLast;
    gHkSec.edgeLast = tb;
    gHk.inFrame = (UInt32)open;
    gHk.edgeTB = tb;
    gHk.edgeOurs = gHk.ours;
    gHk.seq++;
    if (!open) gHkSec.frames++;
}

/* an engine table entry ([n]) counted by the kind of the innermost GL call it came in (none: outside any) */
static void HkWhere(int n)
{
    RvHkBlock *B = gHkB;
    int k = RV_HK_K_NONE;
    if (!B || n < 0 || n >= kGlEntries) return;
    if (gHk.sp != (UInt32)&B->stack[0]) {
        const RvHkFrame *top = (const RvHkFrame *)(gHk.sp - RV_HK_FRAME);
        UInt32 j = ((const RvHkRec *)top->rec)->index;
        if (j < B->n) k = B->kind[j];
    }
    B->where[n][k]++;
}

static void HkMsS(char *o, int cap, double ticks, UInt32 f)  /* signed ticks a frame as "m.mm" ms ("-m.mm" below 0) */
{
    if (ticks < 0.0) {
        o[0] = '-';
        Ms2(o + 1, cap - 1, TBtoUs((UInt32)(-ticks)) / f);
    } else {
        Ms2(o, cap, TBtoUs((UInt32)ticks) / f);
    }
}

static void HkPer(char *o, int cap, UInt32 n, UInt32 f)      /* a count a frame, one decimal */
{
    UInt32 t = (UInt32)(((double)n * 10.0) / (double)f + 0.5);
    RvFmt(o, cap, "%lu.%lu", (unsigned long)(t / 10), (unsigned long)(t % 10));
}

/* each second (StatsLine, a GL context's): the frames since the last P2g line split at the GL calls' edges. The call
 * still running (the swap whose [29] prints this) is charged up to now and goes on from now; the time inside or
 * between frames likewise, so a line's parts add up to its wall time */
static void HkSecondLines(const RvCtx *c)
{
    static const char *const kCat[RV_HK_CATS] = { "glLockArraysEXT by its count", "glUnlockArraysEXT by its lock's count",
        "glDrawElements by its index count", "glDrawArrays by its count" };
    RvHkBlock *B = gHkB;
    UInt32 now = RvTB(), f, ours, set, k, cat, b;
    char wall[16], wIn[16], gIn[16], aIn[16], oIn[16], pIn[16], wOut[16], gOut[16], aOut[16], oOut[16], pOut[16];
    char out[16], st[16], self[16], line[560];  /* (with the prefix and LogF's head, inside its 720 characters) */
    int n;
    if (!B) return;
    if (gHk.sp != (UInt32)&B->stack[0]) {
        RvHkFrame *o = &B->stack[0];
        UInt32 j = ((const RvHkRec *)o->rec)->index;
        if (j < B->n) HkCharge(B, j, o, now, 0);
        o->t0 = now;
        o->ours = gHk.ours;
        o->seq = gHk.seq;
    }
    if (gHk.inFrame) gHkSec.wallIn += now - gHkSec.edgeLast;
    else gHkSec.wallOut += now - gHkSec.edgeLast;
    gHkSec.edgeLast = now;
    f = gHkSec.frames ? gHkSec.frames : 1;
    ours = gHk.ours - gHkSec.oursLine;
    set = gHk.setTB - gHkSec.setLine;
    Ms2(wall, sizeof(wall), TBtoUs(now - gHkSec.lineTB));
    Ms2(wIn, sizeof(wIn), TBtoUs(gHkSec.wallIn) / f);
    Ms2(gIn, sizeof(gIn), TBtoUs(gHkSec.glIn) / f);
    HkMsS(aIn, sizeof(aIn), (double)gHkSec.glIn - (double)gHkSec.oursIn, f);
    Ms2(oIn, sizeof(oIn), TBtoUs(gHkSec.oursIn) / f);
    HkMsS(pIn, sizeof(pIn), (double)gHkSec.wallIn - (double)gHkSec.glIn, f);
    Ms2(wOut, sizeof(wOut), TBtoUs(gHkSec.wallOut) / f);
    Ms2(gOut, sizeof(gOut), TBtoUs(gHkSec.glOut) / f);
    HkMsS(aOut, sizeof(aOut), (double)gHkSec.glOut - (double)gHkSec.oursOut, f);
    Ms2(oOut, sizeof(oOut), TBtoUs(gHkSec.oursOut) / f);
    HkMsS(pOut, sizeof(pOut), (double)gHkSec.wallOut - (double)gHkSec.glOut, f);
    HkMsS(out, sizeof(out), (double)ours - (double)gHkSec.oursIn - (double)gHkSec.oursOut, f);
    Ms2(st, sizeof(st), TBtoUs(set) / f);
    Ms2(self, sizeof(self), TBtoUs(gHkSec.selfTB) / f);
    LogF("ctx %lu: P2g: %lu frame(s) ended in %s ms; a frame: inside %s ms = GL calls %s (Apple %s, ours %s) + the "
         "application %s; between %s ms = GL calls %s (Apple %s, ours %s) + the application %s; ours outside any GL "
         "call %s (the tag setters' share of ours %s); %lu GL calls (%lu nested in another, %lu across an edge, %lu "
         "across two or more; the deepest %lu of %d); the instrument %s ms a frame after the calls; [30] asked %lu "
         "time(s) inside "
         "a frame, %lu outside", (unsigned long)c->id, (unsigned long)gHkSec.frames, wall, wIn, gIn, aIn, oIn, pIn,
         wOut, gOut, aOut, oOut, pOut, out, st, (unsigned long)gHkSec.calls, (unsigned long)gHkSec.nested,
         (unsigned long)gHkSec.edgeCalls, (unsigned long)gHkSec.multiEdge, (unsigned long)gHkSec.deepest, kHkStack,
         self, (unsigned long)gHkSec.grantsIn, (unsigned long)gHkSec.grantsOut);
    n = 0;
    line[0] = 0;
    for (k = 0; k < RV_HK_KINDS && n < (int)sizeof(line) - 64; k++) {
        char cl[16], ap[16], ou[16];
        if (!gHkSec.k[k].calls && !gHkSec.k[k].tb) continue;
        HkPer(cl, sizeof(cl), gHkSec.k[k].calls, f);
        Ms2(ap, sizeof(ap), TBtoUs(gHkSec.k[k].tb - gHkSec.k[k].ours) / f);
        Ms2(ou, sizeof(ou), TBtoUs(gHkSec.k[k].ours) / f);
        n += RvFmt(line + n, (int)sizeof(line) - n, "%s%s %s %s %s", n ? "; " : "", RvHkKindName((int)k), cl, ap, ou);
    }
    LogF("ctx %lu: P2g by kind, a frame (calls, Apple ms, ours ms): %s", (unsigned long)c->id, n ? line : "none");
    for (cat = 0; cat < RV_HK_CATS; cat++) {
        n = 0;
        line[0] = 0;
        for (b = 0; b < kHkBins && n < (int)sizeof(line) - 64; b++) {
            const RvHkBin *bn = &gHkSec.bin[cat][b];
            char lab[24];
            if (!bn->calls) continue;
            if (b == kHkBins - 1) RvFmt(lab, (int)sizeof(lab), "%lu+", (unsigned long)(1UL << b));
            else RvFmt(lab, (int)sizeof(lab), "%lu-%lu", (unsigned long)(b ? 1UL << b : 0UL), (unsigned long)((2UL << b) - 1UL));
            n += RvFmt(line + n, (int)sizeof(line) - n, "%s[%s] %lu %lu %lu %lu", n ? "; " : "", lab,
                       (unsigned long)bn->calls, (unsigned long)TBtoUs(bn->apple), (unsigned long)TBtoUs(bn->ours),
                       (unsigned long)bn->sum);
        }
        if (n)
            LogF("ctx %lu: P2g bins, %s (this line's calls, Apple us, ours us, the counts' sum): %s", (unsigned long)c->id,
                 kCat[cat], line);
    }
    memset(&gHkSec, 0, sizeof(gHkSec));
    gHkSec.lineTB = gHkSec.edgeLast = now;
    gHkSec.oursLine = gHk.ours;
    gHkSec.setLine = gHk.setTB;
}

/* at a counted GL context's deletion (and at the process's quit if one was never deleted): the process's functions
 * with the most time, and where the engine's table entries came from */
static void HkProcessLines(UInt32 id)
{
    RvHkBlock *B = gHkB;
    char line[560];                             /* (with the prefix and LogF's head, inside its 720 characters) */
    UInt8 taken[kHkFns];
    UInt32 j, r, best;
    int n, part, k, e;
    if (!B) return;
    memset(taken, 0, sizeof(taken));
    for (part = 0; part < 4; part++) {          /* the top 16, four a line */
        n = 0;
        line[0] = 0;
        for (r = 0; r < 4; r++) {
            double us, uo;
            UInt32 m100, o100;
            best = 0xFFFFFFFFUL;
            for (j = 0; j < B->n; j++)
                if (!taken[j] && B->fn[j].calls && (best == 0xFFFFFFFFUL || B->fn[j].tb > B->fn[best].tb)) best = j;
            if (best == 0xFFFFFFFFUL) break;
            taken[best] = 1;
            us = B->fn[best].tb * gUsPerTB;
            uo = B->fn[best].ours * gUsPerTB;
            m100 = us > 4.0e10 ? 0xFFFFFFFFUL : (UInt32)(us / 10.0);
            o100 = uo > 4.0e10 ? 0xFFFFFFFFUL : (UInt32)(uo / 10.0);
            n += RvFmt(line + n, (int)sizeof(line) - n, "%s%s %lu %lu.%02lu %lu.%02lu %lu", n ? "; " : "", B->name[best],
                       (unsigned long)B->fn[best].calls, (unsigned long)(m100 / 100), (unsigned long)(m100 % 100),
                       (unsigned long)(o100 / 100), (unsigned long)(o100 % 100), (unsigned long)B->fn[best].nested);
        }
        if (!n) break;
        LogF("ctx %lu: P2g this process, the GL functions with the most time, %d-%d (calls outermost, ms, ours ms, calls "
             "nested): %s", (unsigned long)id, part * 4 + 1, part * 4 + 4, line);
    }
    n = 0;
    line[0] = 0;
    for (e = 0; e < kGlEntries; e++) {
        int first = 1;
        for (k = 0; k <= RV_HK_KINDS; k++) {
            if (!B->where[e][k]) continue;
            if (n > (int)sizeof(line) - 64) {
                LogF("ctx %lu: P2g this process, the engine's entries by the GL call they came in: %s", (unsigned long)id,
                     line);
                n = 0;
                line[0] = 0;
                first = 1;
            }
            if (first)
                n += RvFmt(line + n, (int)sizeof(line) - n, "%s[%d] %s %lu", n ? "; " : "", e, RvHkKindName(k),
                           (unsigned long)B->where[e][k]);
            else
                n += RvFmt(line + n, (int)sizeof(line) - n, ", %s %lu", RvHkKindName(k), (unsigned long)B->where[e][k]);
            first = 0;
        }
    }
    if (n) LogF("ctx %lu: P2g this process, the engine's entries by the GL call they came in: %s", (unsigned long)id, line);
}

/* at a GL context's creation (GlMode) with gltime 1: the stubs into OpenGLLibrary's gl* and agl* transition vectors,
 * once a process (a later context is counted). OpenGLLibrary's data section, which holds them, is per process, so this
 * reaches no other process. Task level: a context's creation, which may allocate */
static void HkInstall(RvCtx *c)
{
    RvHkBlock *B = gHkB;
    CFragConnectionID conn = NULL;
    Ptr mainAddr = NULL;
    Str255 lib, sym, err;
    long count = 0, i;
    OSErr e;
    UInt32 j;
    if (c->hk || gHk.failed || CurrentExecutionLevel() != kTaskLevel) return;
    if (gHk.on) {                               /* another GL context put them in */
        c->hk = 1;
        gHk.refs++;
        return;
    }
    if (!B) {
        B = (RvHkBlock *)DeferBlock((UInt32)sizeof(RvHkBlock), &gHkH, 1);
        if (!B) {
            gHk.failed = 1;
            LogF("ctx %lu: P2g: no memory for the instrument's %lu KB: the GL calls are not timed", (unsigned long)c->id,
                 (unsigned long)(sizeof(RvHkBlock) >> 10));
            return;
        }
        memset(B, 0, sizeof(*B));
        gHkB = B;
    }
    C2P("OpenGLLibrary", lib);
    err[0] = 0;
    e = GetSharedLibrary(lib, kPowerPCCFragArch, kFindCFrag, &conn, &mainAddr, err);
    if (e == noErr) e = CountSymbols(conn, &count);
    if (e != noErr || count <= 0) {
        gHk.failed = 1;
        LogF("ctx %lu: P2g: OpenGLLibrary was not found in this process (GetSharedLibrary with kFindCFrag, then "
             "CountSymbols: %d, %ld exports): the GL calls are not timed", (unsigned long)c->id, (int)e, count);
        return;
    }
    /* the records, from the transition vectors as they are now (a later install finds them as the last one's restore
     * left them; one still holding the stub would make the stub call itself, so it is not timed) */
    B->n = B->tvs = B->skipped = B->symErr = 0;
    B->exports = (UInt32)count;
    for (i = 0; i < count; i++) {
        CFragSymbolClass cls = 0;
        Ptr a = NULL;
        char nm[64];
        int len, k, cat;
        UInt32 *tv;
        if (GetIndSymbol(conn, i, sym, &a, &cls) != noErr) { B->symErr++; continue; }
        len = sym[0] < 63 ? sym[0] : 63;
        memcpy(nm, sym + 1, (size_t)len);
        nm[len] = 0;
        if (cls != kTVectorCFragSymbol || (k = RvHkKind(nm, &cat)) < 0) continue;
        B->tvs++;
        tv = (UInt32 *)a;
        if (!GlPtrOK(tv) || !GlPtrOK((const void *)tv[0]) || tv[0] == (UInt32)B->code || B->n >= kHkFns) {
            B->skipped++;
            continue;
        }
        j = B->n++;
        B->tv[j] = tv;
        B->rec[j].g = (UInt32)&gHk;
        B->rec[j].index = j;
        B->rec[j].code = tv[0];
        B->rec[j].toc = tv[1];
        B->kind[j] = (UInt8)k;
        B->cat[j] = (UInt8)cat;
        memcpy(B->name[j], nm, (size_t)(len < kHkName - 1 ? len : kHkName - 1));
        B->name[j][len < kHkName - 1 ? len : kHkName - 1] = 0;
    }
    if (!B->n) {
        gHk.failed = 1;
        LogF("ctx %lu: P2g: none of OpenGLLibrary's %ld exports could be timed (%lu gl* or agl* transition vectors, %lu "
             "GetIndSymbol errors): the GL calls are not timed", (unsigned long)c->id, count, (unsigned long)B->tvs,
             (unsigned long)B->symErr);
        return;
    }
    if (!B->built) {                            /* the code, once: the block never moves (locked), nor does gHk */
        (void)RvHkCode(B->code, (UInt32)&gHk);
        MakeDataExecutable(B->code, (unsigned long)(RV_HK_WORDS * 4));
        gHk.sp = (UInt32)&B->stack[0];          /* (a later install leaves it: a call may still be running) */
        B->built = 1;
    }
    gHk.tramp = (UInt32)&B->code[RV_HK_TRAMP_AT];
    gHk.acct = (UInt32)HkAcct;                  /* a function pointer is its transition vector: code, the engine's TOC */
    gHk.inFrame = 0;
    memset(&gHkSec, 0, sizeof(gHkSec));
    gHkSec.lineTB = gHkSec.edgeLast = RvTB();
    gHkSec.oursLine = gHk.ours;
    gHkSec.setLine = gHk.setTB;
    gHk.lim = (UInt32)&B->stack[kHkStack];      /* the stub takes calls from here */
    for (j = 0; j < B->n; j++) {
        B->tv[j][0] = (UInt32)B->code;
        B->tv[j][1] = (UInt32)&B->rec[j];
    }
    gHk.on = 1;
    gHk.refs = 1;
    c->hk = 1;
    LogF("ctx %lu: P2g (gltime 1): %lu of OpenGLLibrary's %ld exports timed, its gl* and agl* transition vectors (%lu "
         "found, %lu not timed, %lu GetIndSymbol errors); the stub at 0x%08lX in %lu KB of %s; a shadow stack of %d "
         "frames", (unsigned long)c->id, (unsigned long)B->n, count, (unsigned long)B->tvs, (unsigned long)B->skipped,
         (unsigned long)B->symErr, (unsigned long)B->code, (unsigned long)(sizeof(RvHkBlock) >> 10),
         gHkH ? "temporary memory" : "the application heap", kHkStack);
}

/* the transition vectors put back, each only if it still holds the stub's two words; any call still running returns
 * through the trampoline as before (the block stays) */
static void HkRestore(const char *why)
{
    RvHkBlock *B = gHkB;
    UInt32 j, back = 0, left = 0;
    if (!B || !gHk.on) return;
    gHk.lim = 0;                                /* a call still reaching the stub goes straight on, untimed */
    for (j = 0; j < B->n; j++) {
        UInt32 *tv = B->tv[j];
        if (tv[0] == (UInt32)B->code && tv[1] == (UInt32)&B->rec[j]) {
            tv[0] = B->rec[j].code;
            tv[1] = B->rec[j].toc;
            back++;
        } else {
            left++;
        }
    }
    gHk.on = 0;
    gHk.refs = 0;
    LogF("P2g: %lu of %lu transition vector(s) put back (%s); %lu no longer held the stub and were left as found; %lu "
         "call(s) still to return through the trampoline", (unsigned long)back, (unsigned long)B->n, why,
         (unsigned long)left, (unsigned long)((gHk.sp - (UInt32)&B->stack[0]) / RV_HK_FRAME));
}

/* a GL context's deletion (DrawPrivateDelete): the process's tables; the last counted context puts them back */
static void HkContextGone(RvCtx *c)
{
    if (!c->hk) return;
    c->hk = 0;
    if (gHk.refs) gHk.refs--;
    if (!gHk.on) return;
    HkProcessLines(c->id);
    if (!gHk.refs) HkRestore("the process's last GL context is deleted");
}

/* the process quits (R3RaveTerm): put back what a context never deleted left in; the block freed when no call can
 * still return through the trampoline (else it goes with the process, as all tracked temporary memory does) */
static void HkTerm(void)
{
    if (gHk.on) {
        HkProcessLines(0);
        HkRestore("the process quits");
    }
    if (gHkB && (!gHkB->built || gHk.sp == (UInt32)&gHkB->stack[0])) {
        DeferBlockFree(gHkB, gHkH);
        gHkB = NULL;
        gHkH = NULL;
    }
}
