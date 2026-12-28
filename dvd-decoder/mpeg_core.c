/* mpeg_core.c -- see mpeg_core.h for what the gadget hands over and what this does with it. Written 2026-12-18.
 *
 * McIdct, the inverse transform, is the one in idct.c of the MPEG Software Simulation Group's mpeg2decode, written again
 * with a scratch buffer of 32-bit values and a clamp without a table. That file says:
 *     Copyright (C) 1996, MPEG Software Simulation Group. All Rights Reserved.
 *     These software programs are available to the user without any license fee or royalty on an "as is" basis. The MPEG
 *     Software Simulation Group disclaims any and all warranties, whether express, implied, or statuary, including any
 *     implied warranties or merchantability or of fitness for a particular purpose. In no event shall the
 *     copyright-holder be liable for any incidental, punitive, or consequential damages of any kind whatsoever arising
 *     from the use of these programs.
 *     This disclaimer of warranty extends to the user of these programs and user's customers, employees, agents,
 *     transferees, successors, and assigns.
 * Everything else here was written for this decoder. */
#include "mpeg_core.h"
#include <string.h>

/* ISO/IEC 13818-2 figures 7-2 (zig-zag) and 7-3 (alternate): scan position -> raster index (row * 8 + column) */
static const uint8_t kScan[2][64] = {
    {  0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
      12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
      35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
      58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 },
    {  0,  8, 16, 24,  1,  9,  2, 10, 17, 25, 32, 40, 48, 56, 57, 49,
      41, 33, 26, 18,  3, 11,  4, 12, 19, 27, 34, 42, 50, 58, 35, 43,
      51, 59, 20, 28,  5, 13,  6, 14, 21, 29, 36, 44, 52, 60, 37, 45,
      53, 61, 22, 30,  7, 15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63 }
};

static uint32_t gCrcTab[256];

/* ------------------------------------------------------------------------------------------------ the IDCT ---- */
/* The MPEG Software Simulation Group's (see the top): a separable integer IDCT after Chen and Wang (IEEE Trans. ASSP-32,
 * 1984), here with the rows into 32-bit scratch, then the columns.
 * The constants are 2048 * sqrt(2) * cos(k * pi / 16); 181 / 256 is 1 / sqrt(2). Rows keep 3 extra bits, columns drop
 * them with rounding. A row or column with nothing but its DC is filled directly. */
#define W1 2841
#define W2 2676
#define W3 2408
#define W5 1609
#define W6 1108
#define W7 565

static int16_t Clip256(int32_t v) { return (int16_t)(v < -256 ? -256 : v > 255 ? 255 : v); }

void McIdct(int16_t *blk, int32_t *tmp)
{
    int i;
    for (i = 0; i < 8; i++) {                           /* rows: blk -> tmp */
        const int16_t *s = blk + 8 * i;
        int32_t *t = tmp + 8 * i;
        int32_t x0, x1, x2, x3, x4, x5, x6, x7, x8;
        x1 = (int32_t)s[4] << 11; x2 = s[6]; x3 = s[2]; x4 = s[1]; x5 = s[7]; x6 = s[5]; x7 = s[3];
        if (!(x1 | x2 | x3 | x4 | x5 | x6 | x7)) {
            int32_t v = (int32_t)s[0] << 3;
            t[0] = t[1] = t[2] = t[3] = t[4] = t[5] = t[6] = t[7] = v;
            continue;
        }
        x0 = ((int32_t)s[0] << 11) + 128;               /* the 128: rounding for the fourth stage */
        x8 = W7 * (x4 + x5);                            /* first stage */
        x4 = x8 + (W1 - W7) * x4;
        x5 = x8 - (W1 + W7) * x5;
        x8 = W3 * (x6 + x7);
        x6 = x8 - (W3 - W5) * x6;
        x7 = x8 - (W3 + W5) * x7;
        x8 = x0 + x1;                                   /* second stage */
        x0 -= x1;
        x1 = W6 * (x3 + x2);
        x2 = x1 - (W2 + W6) * x2;
        x3 = x1 + (W2 - W6) * x3;
        x1 = x4 + x6;
        x4 -= x6;
        x6 = x5 + x7;
        x5 -= x7;
        x7 = x8 + x3;                                   /* third stage */
        x8 -= x3;
        x3 = x0 + x2;
        x0 -= x2;
        x2 = (181 * (x4 + x5) + 128) >> 8;
        x4 = (181 * (x4 - x5) + 128) >> 8;
        t[0] = (x7 + x1) >> 8;                          /* fourth stage */
        t[1] = (x3 + x2) >> 8;
        t[2] = (x0 + x4) >> 8;
        t[3] = (x8 + x6) >> 8;
        t[4] = (x8 - x6) >> 8;
        t[5] = (x0 - x4) >> 8;
        t[6] = (x3 - x2) >> 8;
        t[7] = (x7 - x1) >> 8;
    }
    for (i = 0; i < 8; i++) {                           /* columns: tmp -> blk, clamped to -256..255 */
        const int32_t *t = tmp + i;
        int16_t *o = blk + i;
        int32_t x0, x1, x2, x3, x4, x5, x6, x7, x8;
        x1 = t[8 * 4] << 8; x2 = t[8 * 6]; x3 = t[8 * 2]; x4 = t[8 * 1]; x5 = t[8 * 7]; x6 = t[8 * 5]; x7 = t[8 * 3];
        if (!(x1 | x2 | x3 | x4 | x5 | x6 | x7)) {
            int16_t v = Clip256((t[0] + 32) >> 6);
            o[8 * 0] = o[8 * 1] = o[8 * 2] = o[8 * 3] = o[8 * 4] = o[8 * 5] = o[8 * 6] = o[8 * 7] = v;
            continue;
        }
        x0 = (t[0] << 8) + 8192;
        x8 = W7 * (x4 + x5) + 4;                        /* first stage */
        x4 = (x8 + (W1 - W7) * x4) >> 3;
        x5 = (x8 - (W1 + W7) * x5) >> 3;
        x8 = W3 * (x6 + x7) + 4;
        x6 = (x8 - (W3 - W5) * x6) >> 3;
        x7 = (x8 - (W3 + W5) * x7) >> 3;
        x8 = x0 + x1;                                   /* second stage */
        x0 -= x1;
        x1 = W6 * (x3 + x2) + 4;
        x2 = (x1 - (W2 + W6) * x2) >> 3;
        x3 = (x1 + (W2 - W6) * x3) >> 3;
        x1 = x4 + x6;
        x4 -= x6;
        x6 = x5 + x7;
        x5 -= x7;
        x7 = x8 + x3;                                   /* third stage */
        x8 -= x3;
        x3 = x0 + x2;
        x0 -= x2;
        x2 = (181 * (x4 + x5) + 128) >> 8;
        x4 = (181 * (x4 - x5) + 128) >> 8;
        o[8 * 0] = Clip256((x7 + x1) >> 14);            /* fourth stage */
        o[8 * 1] = Clip256((x3 + x2) >> 14);
        o[8 * 2] = Clip256((x0 + x4) >> 14);
        o[8 * 3] = Clip256((x8 + x6) >> 14);
        o[8 * 4] = Clip256((x8 - x6) >> 14);
        o[8 * 5] = Clip256((x0 - x4) >> 14);
        o[8 * 6] = Clip256((x3 - x2) >> 14);
        o[8 * 7] = Clip256((x7 - x1) >> 14);
    }
}

/* ------------------------------------------------------------------------------------------- the stores ---- */
void McInit(McDecoder *d, uint8_t *mem)
{
    int s;
    uint32_t i, k, c;
    memset(d, 0, sizeof *d);
    for (s = 0; s < MC_NSTORES; s++) {
        uint8_t *p = mem + (uint32_t)s * MC_STORE_BYTES;
        d->y[s] = p;
        d->cb[s] = p + MC_YSIZE;
        d->cr[s] = p + MC_YSIZE + MC_CSIZE;
        McClearStore(d, s);
    }
    d->dest = d->fwd = d->bwd = -1;
    d->width = 720;
    d->height = 480;
    for (i = 0; i < 256; i++) {
        for (c = i, k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320UL ^ (c >> 1) : c >> 1;
        gCrcTab[i] = c;
    }
}

void McSetSize(McDecoder *d, int width, int height)
{
    if (width >= 16 && width <= MC_W) d->width = width & ~15;
    if (height >= 16 && height <= MC_H) d->height = height & ~15;
}

void McClearStore(McDecoder *d, int s)
{
    if (s < 0 || s >= MC_NSTORES) return;
    memset(d->y[s], 16, MC_YSIZE);
    memset(d->cb[s], 128, MC_CSIZE);
    memset(d->cr[s], 128, MC_CSIZE);
}

void McStartPicture(McDecoder *d, int structure, int type, int dest, int fwd, int bwd, int altScan)
{
    d->structure = structure;
    d->type = type;
    d->dest = dest;
    d->fwd = fwd;
    d->bwd = bwd;
    d->altScan = altScan;
    d->st.pictures++;
}

/* ------------------------------------------------------------------------------------- the coefficients ---- */
static uint32_t BE32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* One block into blk (zeroed by the caller). Returns the byte after its 0 word, or 0 when it does not parse. */
static const uint8_t *ParseBlock(McDecoder *d, const uint8_t *q, const uint8_t *end, const uint8_t *scan,
                                 int16_t *blk, int *coded)
{
    int pos = -1, n = 0;
    int32_t sum = 0;
    for (;;) {
        uint32_t w;
        int k;
        if (q + 4 > end) return 0;
        w = BE32(q);
        q += 4;
        if (w == 0) break;
        if (w != 0x01000000UL || q + 12 > end) return 0;
        for (k = 0; k < 4; k++) {
            int run = q[3 - k];
            int32_t lev = (int16_t)(uint16_t)(q[10 - 2 * k] | (q[11 - 2 * k] << 8));
            pos += run + 1;
            if (pos <= 63) {
                if (lev > 2047) lev = 2047;             /* the saturation of 7.4.3: never needed by a valid stream */
                else if (lev < -2048) lev = -2048;
                blk[scan[pos]] = (int16_t)lev;
                sum += lev;
                n++;
            } else if (run != 63) d->st.posOver++;  /* past 63 by a real run; padding (run 63) carries a stale level */
        }
        q += 12;
    }
    *coded = n > 0;
    /* Mismatch control (7.4.4): when the levels sum even, F[7][7]'s lowest bit toggles (odd - 1, even + 1: an XOR in
     * two's complement). A no-op if the gadget has done it already (every sum then odd, which the counts show). The
     * intra DC's 1024 offset is even, so it leaves the parity alone. */
    if (n) {
        if (sum & 1) d->st.parityOdd++;
        else { d->st.parityEven++; blk[63] ^= 1; }
    }
    return q;
}

/* ---------------------------------------------------------------------------------------- the predictions ---- */
/* A w x h block of a plane (pw x ph pixels, row stride ps) at half pels (x2, y2) into dst (row stride ds): stored, or
 * averaged with what dst holds (the second direction of a two-way prediction). 7.6.4: a half-pel sample is the
 * rounded mean of its 2 or 4 neighbours, and two directions are averaged with rounding. A block outside the plane is
 * moved inside (counted): a valid stream never asks for one, and no read may leave the store. */
static void Pred(McDecoder *d, uint8_t *dst, int ds, const uint8_t *plane, int ps, int pw, int ph,
                 int x2, int y2, int w, int h, int avg)
{
    int ix = x2 >> 1, iy = y2 >> 1, hx = x2 & 1, hy = y2 & 1, i, j;
    const uint8_t *s;
    if (ix < 0 || iy < 0 || ix + w + hx > pw || iy + h + hy > ph) {
        d->st.clamps++;
        if (ix < 0) { ix = 0; hx = 0; }
        else if (ix + w + hx > pw) { ix = pw - w; hx = 0; }
        if (iy < 0) { iy = 0; hy = 0; }
        else if (iy + h + hy > ph) { iy = ph - h; hy = 0; }
        if (ix < 0) ix = 0;
        if (iy < 0) iy = 0;
    }
    s = plane + iy * ps + ix;
#define PRED_LOOP(EXPR)                                                                                  \
    for (j = 0; j < h; j++, s += ps, dst += ds) {                                                        \
        if (avg) for (i = 0; i < w; i++) dst[i] = (uint8_t)((dst[i] + (EXPR) + 1) >> 1);                 \
        else     for (i = 0; i < w; i++) dst[i] = (uint8_t)(EXPR);                                       \
    }
    switch (hx | (hy << 1)) {
    case 0:  PRED_LOOP(s[i]); break;
    case 1:  PRED_LOOP((s[i] + s[i + 1] + 1) >> 1); break;
    case 2:  PRED_LOOP((s[i] + s[i + ps] + 1) >> 1); break;
    default: PRED_LOOP((s[i] + s[i + 1] + s[i + ps] + s[i + ps + 1] + 2) >> 2); break;
    }
#undef PRED_LOOP
}

static int RefStore(McDecoder *d, int s)                /* direction s's store; the other one, or dest, when none */
{
    int r = s ? d->bwd : d->fwd;
    if (r >= 0 && r < MC_NSTORES) return r;
    d->st.refMissing++;
    r = s ? d->fwd : d->bwd;
    if (r >= 0 && r < MC_NSTORES) return r;
    return d->dest;
}

/* A frame picture's prediction into d->pred (Y 16 x 16, Cb, Cr 8 x 8). Frame prediction: one 16 x 16 block per
 * direction. Field prediction: per direction, the macroblock's top lines (r 0) and bottom lines (r 1) each from the
 * field sel[r][s] of the reference, at field half pels: luma y + mv.y (y the macroblock's frame row, so y / 2 field
 * rows, in half pels y), chroma y / 2 + mv.y / 2. */
static void PredictFrame(McDecoder *d, const McMB *mb)
{
    int s, r, avg = 0, x = mb->x, y = mb->y, cw = d->width / 2;
    uint8_t *pred = d->pred;
    for (s = 0; s < 2; s++) {
        int ref;
        if (!(mb->dirs & (1 << s))) continue;
        ref = RefStore(d, s);
        if (mb->kind == MC_FRAME_FRAME) {
            int mx = mb->mv[0][s][0], my = mb->mv[0][s][1];
            Pred(d, pred, 16, d->y[ref], MC_W, d->width, d->height, 2 * x + mx, 2 * y + my, 16, 16, avg);
            Pred(d, pred + 256, 8, d->cb[ref], MC_CW, cw, d->height / 2, x + mx / 2, y + my / 2, 8, 8, avg);
            Pred(d, pred + 320, 8, d->cr[ref], MC_CW, cw, d->height / 2, x + mx / 2, y + my / 2, 8, 8, avg);
        } else {
            for (r = 0; r < 2; r++) {
                int mx = mb->mv[r][s][0], my = mb->mv[r][s][1], f = mb->sel[r][s] & 1;
                Pred(d, pred + 16 * r, 32, d->y[ref] + f * MC_W, 2 * MC_W, d->width, d->height / 2,
                     2 * x + mx, y + my, 16, 8, avg);
                Pred(d, pred + 256 + 8 * r, 16, d->cb[ref] + f * MC_CW, 2 * MC_CW, cw, d->height / 4,
                     x + mx / 2, y / 2 + my / 2, 8, 4, avg);
                Pred(d, pred + 320 + 8 * r, 16, d->cr[ref] + f * MC_CW, 2 * MC_CW, cw, d->height / 4,
                     x + mx / 2, y / 2 + my / 2, 8, 4, avg);
            }
        }
        avg = 1;
    }
    if (!avg) memset(pred, 128, 384);                   /* no direction at all: never, from the gadget's calls */
}

static void AddBlock(uint8_t *dst, int ds, const int16_t *r)
{
    int i, j;
    for (j = 0; j < 8; j++, dst += ds, r += 8)
        for (i = 0; i < 8; i++) {
            int v = dst[i] + r[i];
            dst[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
}

int McMacroblock(McDecoder *d, const McMB *mb, const uint8_t *q, const uint8_t *end)
{
    const uint8_t *scan = kScan[d->altScan ? 1 : 0];
    uint8_t *pred = d->pred, *o;
    int b, j, coded[6], x = mb->x, y = mb->y;
    d->st.mbs++;
    if (mb->kind == MC_FIELD_PICTURE || d->structure != 3) { d->st.fieldMBs++; return 1; }
    if (d->dest < 0 || d->dest >= MC_NSTORES || x < 0 || y < 0 || x > MC_W - 16 || y > MC_H - 16 || (x | y) & 15)
        return 1;
    memset(d->blk, 0, sizeof d->blk);
    for (b = 0; b < 6; b++) {
        q = ParseBlock(d, q, end, scan, d->blk[b], &coded[b]);
        if (!q) { d->st.parseErrors++; return -1; }
    }
    if (q != end) d->st.lengthMismatch++;
    if (mb->kind == MC_FRAME_INTRA) { d->st.intra++; memset(pred, 128, 384); }    /* intra: IDCT + 128 */
    else PredictFrame(d, mb);
    for (b = 0; b < 6; b++) {
        if (!coded[b]) { d->st.blocksEmpty++; continue; }
        d->st.blocksCoded++;
        McIdct(d->blk[b], d->tmp);
        if (b < 4) {
            if (mb->dctField) AddBlock(pred + (b >> 1) * 16 + (b & 1) * 8, 32, d->blk[b]);   /* field lines */
            else AddBlock(pred + (b >> 1) * 128 + (b & 1) * 8, 16, d->blk[b]);
        } else AddBlock(pred + (b == 4 ? 256 : 320), 8, d->blk[b]);
    }
    o = d->y[d->dest] + (uint32_t)y * MC_W + x;
    for (j = 0; j < 16; j++, o += MC_W) memcpy(o, pred + 16 * j, 16);
    o = d->cb[d->dest] + (uint32_t)(y / 2) * MC_CW + x / 2;
    for (j = 0; j < 8; j++, o += MC_CW) memcpy(o, pred + 256 + 8 * j, 8);
    o = d->cr[d->dest] + (uint32_t)(y / 2) * MC_CW + x / 2;
    for (j = 0; j < 8; j++, o += MC_CW) memcpy(o, pred + 320 + 8 * j, 8);
    return 0;
}

/* ------------------------------------------------------------------------------------------------ the CRC ---- */
static uint32_t Crc(uint32_t c, const uint8_t *p, int n)
{
    while (n--) c = gCrcTab[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c;
}

uint32_t McCrcStore(const McDecoder *d, int s, int width, int height)
{
    uint32_t c = 0xFFFFFFFFUL;
    int j;
    if (s < 0 || s >= MC_NSTORES || width < 2 || width > MC_W || height < 2 || height > MC_H) return 0;
    for (j = 0; j < height; j++) c = Crc(c, d->y[s] + (uint32_t)j * MC_W, width);
    for (j = 0; j < height / 2; j++) c = Crc(c, d->cb[s] + (uint32_t)j * MC_CW, width / 2);
    for (j = 0; j < height / 2; j++) c = Crc(c, d->cr[s] + (uint32_t)j * MC_CW, width / 2);
    return c ^ 0xFFFFFFFFUL;
}
