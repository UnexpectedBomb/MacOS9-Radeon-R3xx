/* draw_core.h -- ATI IDCT Stand-in's drawing: one picture store onto the screen, with the subpicture, as ATI's overlay
 * showed it. Written 2026-12-19 for 0.2d2 from 0.2d1's Geometry, Draw and Blend, which were in
 * ati_idct.c.
 *
 * Portable C99, no OS calls: ati_idct.c includes it (one translation unit, so the tables below are its statics), and so
 * do host/test_draw.c and host/replay.c. They hold DcDraw to 0.2d1's draw (host/draw_0_2d1.h) bit for bit wherever no
 * subpicture pixel shows, and to a plain per-pixel model of ATI's mapping wherever one does. Nothing here allocates,
 * waits or touches the File Manager; ati_idct.c calls DcDraw and DcSpuRuns below hardware interrupt level only (a
 * secondary interrupt handler, or task level), with its draw lock held, and DcLayout at task level.
 *
 * What 0.2d2 changes, after run 45:
 *   A  The subpicture is mapped as ATI's SetupOverlay maps it: SPU pixels 0..719 and lines 0..h-1 (h the source height
 *      rounded up to 16, ATI 0x06FC4) spread over the whole DEST rect, letterbox bars included, not over the picture's
 *      (clip) rect [read: ATI IDCT 3.0.2, UpdateSubpictureOverlay(dest, 0,0,h,720) at 0x07350-0x0738C]. SetCropRect
 *      leaves that mapping alone: ATI 0x0783C-0x078B8 moves the SPU origin only by its own video's misalignment (the
 *      luma start rounded up to 32 pixels, crop 90 -> 96, so 6 x 720.0 / 540 = 8 SPU pixels; 720.0 is the double at
 *      data+0x1B0), which this draw does not have: it starts at the crop's own column. On run 45's letterbox menu
 *      (dest 1073x804 at 103,42; picture 1073x603 at 103,142) 0.2d1 put SPU line y at 142 + 1.256y; ATI puts it at
 *      42 + 1.675y, 14 to 62 pixels lower over the buttons. So subpicture pixels can land in the bars, which are then
 *      drawn too, and drawn black again once nothing of the subpicture is there (gBarSpu).
 *   B  The subpicture's visible runs: per SPU line, the runs of pixels whose contrast is not 0 (the button's contrast
 *      inside its rect while the highlight is on), found once per change of the unit, the button or the highlight
 *      (DcSpuRuns), so a draw blends only those and not the whole display area (the menu's is the whole frame: its
 *      draws took 28-29 ms against 17-18 without the subpicture, run 45).
 *   C  Each source row is converted to pixels once, chroma once per pair of pixels, then gathered into every dest row
 *      that shows it (an upscale shows most source rows two or more times). Where the picture is narrower than the
 *      crop (a downscale), each pixel is converted where it is drawn, as 0.2d1 did. Either way every pixel is 0.2d1's
 *      to the bit.
 */
#ifndef DRAW_CORE_H
#define DRAW_CORE_H

#include <stdint.h>
#include "mpeg_core.h"

#define kMaxW       1920                 /* the widest dest rect drawn */
#define kMaxH       1200                 /* the tallest */
#define kMaxRuns    8                    /* drawable runs kept per dest row; more are not drawn */
#define kSubLine    192                  /* bytes a subpicture line: 720 pixels x 2 bits, padded */
#define kSubLines   576                  /* the most lines one buffer holds: 0x1B000 / 192 */
#define kSpuW       720                  /* a subpicture line's pixels */
#define kSpRuns     16                   /* visible runs kept per subpicture line; past that the last one grows */

typedef struct { short t, l, b, r; } QRect;           /* a QuickDraw Rect, as the gadget passes it */

typedef struct DcFrame {
    uint8_t *fb;                         /* the frame buffer: row 0, column 0 of the screen */
    long     fbRow;                      /* bytes a row */
    int      depth;                      /* 16 or 32 */
    int      dx, dy, dw, dh;             /* the dest rect, screen-local, clipped: gRuns' rows and columns */
    int      vx, vy, vw, vh;             /* the picture's rect (clip, or dest), screen-local, clipped to the dest */
} DcFrame;

typedef struct DcSpu {                   /* the subpicture as one draw sees it: a snapshot (ati_idct.c's Draw) */
    const uint8_t *bm;                   /* the bitmap's first line, which is SPU line y1; kSubLine bytes a line */
    int      x1, x2, y1, lines;          /* SET_DAREA's x1 and x2 (inclusive) and y1; the lines the bitmap holds */
    uint16_t colour, contrast;           /* SET_COLOR, SET_CONTR: a nibble per code, code 0 in the low one */
    int      hli;                        /* the button highlight is on: the button's nibbles inside its rect */
    uint16_t btColour, btContrast;
    int      bx0, by0, bx1, by1;         /* the button's rect, inclusive, in SPU pixels */
    const uint8_t *palY, *palU, *palV;   /* 16 entries each */
} DcSpu;

/* the mask (ati_idct.c's BuildMask): per dest row, the runs of drawable columns, dest-relative */
static uint16_t gRuns[kMaxH][kMaxRuns][2];
static uint8_t  gNRuns[kMaxH];
static uint8_t  gOver[kMaxH];            /* the row had more than kMaxRuns runs: the rest are not drawn */
/* picture column / row -> source pixel (DcPictureTables) */
static uint16_t gColTab[kMaxW], gRowTab[kMaxH];
/* A: dest column / row (dest-relative) -> SPU pixel / line; SPU pixel a -> the first dest column that shows a or more */
static uint16_t gSpuCol[kMaxW], gSpuRow[kMaxH], gSpuStart[kSpuW + 1];
/* B: per bitmap line (SPU line y1 + n), its visible runs [x0, x1) in SPU pixels */
static uint16_t gSpRuns[kSubLines][kSpRuns][2];
static uint8_t  gSpNRuns[kSubLines];
/* C: one source row as pixels (32-bit, or the 16-bit pixel in the low half) */
static uint32_t gRowPix[MC_W];
/* the dest rows whose bars (dest less the picture) hold subpicture pixels from the last draw: drawn black next time */
static uint8_t  gBarSpu[kMaxH];
/* YUV -> RGB (ITU-R BT.601, studio range), 16.16 fixed point, and the clamp: index (value + 384) */
static int32_t  gTY[256], gTRV[256], gTGU[256], gTGV[256], gTBU[256];
static uint8_t  gClamp[1024];
/* what the draws did, for the log */
static struct { uint32_t rowsConverted, rowsReused, spuPixels, barRows; } gDcStats;

static void InitTables(void)             /* task level: YUV -> RGB in 16.16, studio range (16..235 / 16..240) */
{
    int i;
    for (i = 0; i < 256; i++) {
        gTY[i] = 76309 * (i - 16) + 32768;   /* 1.164383 (and the rounding) */
        gTRV[i] = 104597 * (i - 128);        /* 1.596027 */
        gTGU[i] = 25675 * (i - 128);         /* 0.391762 */
        gTGV[i] = 53279 * (i - 128);         /* 0.812968 */
        gTBU[i] = 132201 * (i - 128);        /* 2.017232 */
    }
    for (i = 0; i < 1024; i++) gClamp[i] = (uint8_t)(i < 384 ? 0 : i > 384 + 255 ? 255 : i - 384);
}

/* One pixel, as 0.2d1 made it: the signature in the low bits (red and blue odd, green even; in 16 bits, of the 5-bit
 * fields), so the next mask read knows it. ty - guv is 0.2d1's ty - gTGU[u] - gTGV[v]: no term comes near 2^31. */
static inline uint32_t Pack(int depth, int32_t ty, int32_t rv, int32_t guv, int32_t bu)
{
    uint32_t R = gClamp[((ty + rv) >> 16) + 384], G = gClamp[((ty - guv) >> 16) + 384], B = gClamp[((ty + bu) >> 16) + 384];
    if (depth == 32) return (((R << 16) | (G << 8) | B) | 0x010001UL) & ~0x000100UL;
    return (((R >> 3) << 10) | ((G >> 3) << 5) | (B >> 3) | 0x0401) & ~0x0020;
}
static inline uint32_t PixYUV(int depth, int y, int u, int v)
{
    return Pack(depth, gTY[y], gTRV[v], gTGU[u] + gTGV[v], gTBU[u]);
}
static inline void Put(uint8_t *row, int depth, int x, uint32_t p)
{
    if (depth == 32) ((uint32_t *)row)[x] = p;
    else ((uint16_t *)row)[x] = (uint16_t)p;
}

/* The picture's tables (0.2d1's Geometry, moved here): the nearest source pixel under each picture pixel, by its centre.
 * offX, offY: the clipped picture's first column and row as offsets into the full picture rect, fw x fh. */
static void DcPictureTables(int vw, int vh, int offX, int offY, int fw, int fh, const QRect *crop)
{
    int cw = crop->r - crop->l, ch = crop->b - crop->t, i;
    for (i = 0; i < vw; i++) {
        long s = crop->l + ((long)(offX + i) * cw + cw / 2) / fw;
        gColTab[i] = (uint16_t)(s < 0 ? 0 : s > MC_W - 1 ? MC_W - 1 : s);
    }
    for (i = 0; i < vh; i++) {
        long s = crop->t + ((long)(offY + i) * ch + ch / 2) / fh;
        gRowTab[i] = (uint16_t)(s < 0 ? 0 : s > MC_H - 1 ? MC_H - 1 : s);
    }
}

/* A: SPU pixels 0..kSpuW-1 and lines 0..h-1 over the whole dest rect L,T (screen-local), W x H, unclipped, the nearest
 * by the dest pixel's centre; dx..dh is the dest clipped to the screen, which these tables index. */
static void DcSpuTables(int dx, int dy, int dw, int dh, int L, int T, int W, int H, int h)
{
    int i, a = 0;
    for (i = 0; i < dw; i++) {
        long v = W > 0 ? ((long)(dx + i - L) * kSpuW + kSpuW / 2) / W : 0;
        gSpuCol[i] = (uint16_t)(v < 0 ? 0 : v > kSpuW - 1 ? kSpuW - 1 : v);
    }
    for (i = 0; i < dh; i++) {
        long v = H > 0 && h > 0 ? ((long)(dy + i - T) * h + h / 2) / H : -1;
        gSpuRow[i] = (uint16_t)(v < 0 ? 0xFFFF : v > h - 1 ? h - 1 : v);    /* 0xFFFF: no SPU line (no mapping) */
    }
    for (i = 0; i < dw; i++)
        while (a <= gSpuCol[i]) gSpuStart[a++] = (uint16_t)i;
    while (a <= kSpuW) gSpuStart[a++] = (uint16_t)dw;
}

/* Geometry's arithmetic (0.2d1's, moved here): from the screen's rect, the dest, the picture's rect v (the clip, or the
 * dest) and the crop, all screen-global, the clipped dest and picture rects (screen-local) and every table. h: the SPU's
 * lines. Returns 0, with vw = vh = 0, when no picture can be drawn (as 0.2d1, which then logged nothing). */
static int DcLayout(DcFrame *f, const QRect *scr, const QRect *dest, const QRect *v, const QRect *crop, int h)
{
    int cw = crop->r - crop->l, ch = crop->b - crop->t, x0, y0, x1, y1;
    int px0, py0, px1, py1, fw, fh, ox, oy;
    /* screen-local, clipped to the screen and to the tables */
    x0 = dest->l - scr->l; y0 = dest->t - scr->t; x1 = dest->r - scr->l; y1 = dest->b - scr->t;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > scr->r - scr->l) x1 = scr->r - scr->l;
    if (y1 > scr->b - scr->t) y1 = scr->b - scr->t;
    if (x1 - x0 > kMaxW) x1 = x0 + kMaxW;
    if (y1 - y0 > kMaxH) y1 = y0 + kMaxH;
    f->dx = x0; f->dy = y0; f->dw = x1 > x0 ? x1 - x0 : 0; f->dh = y1 > y0 ? y1 - y0 : 0;
    px0 = v->l - scr->l; py0 = v->t - scr->t; px1 = v->r - scr->l; py1 = v->b - scr->t;
    fw = v->r - v->l; fh = v->b - v->t;                      /* the full (unclipped) picture rect: the scale's base */
    ox = px0; oy = py0;
    if (px0 < x0) px0 = x0;
    if (py0 < y0) py0 = y0;
    if (px1 > x1) px1 = x1;
    if (py1 > y1) py1 = y1;
    f->vx = px0; f->vy = py0;
    f->vw = px1 > px0 ? px1 - px0 : 0; f->vh = py1 > py0 ? py1 - py0 : 0;
    if (cw <= 0 || ch <= 0 || fw <= 0 || fh <= 0) { f->vw = f->vh = 0; return 0; }
    DcPictureTables(f->vw, f->vh, px0 - ox, py0 - oy, fw, fh, crop);
    DcSpuTables(f->dx, f->dy, f->dw, f->dh, dest->l - scr->l, dest->t - scr->t, dest->r - dest->l, dest->b - dest->t, h);
    return 1;
}

/* 0.2d1's Blend, in SPU coordinates now: the code at SPU pixel (sx, sy) blended into y/u/v, the button's colours inside
 * its rect while the highlight is on, else the unit's. Contrast k (0..15) weighs the colour (k + 1) / 16. */
static inline void DcBlend(const DcSpu *s, int sx, int sy, int *y, int *u, int *v)
{
    int bx = sx - s->x1, by = sy - s->y1, code, k, ci;
    uint16_t col = s->colour, con = s->contrast;
    const uint8_t *bm;
    if (bx < 0 || sx > s->x2 || by < 0 || by >= s->lines) return;
    bm = s->bm + (long)by * kSubLine;
    code = (bm[bx >> 2] >> ((bx & 3) * 2)) & 3;
    if (s->hli && sx >= s->bx0 && sx <= s->bx1 && sy >= s->by0 && sy <= s->by1) { col = s->btColour; con = s->btContrast; }
    k = (con >> (4 * code)) & 15;
    if (!k) return;
    ci = (col >> (4 * code)) & 15;
    k++;
    *y = (s->palY[ci] * k + *y * (16 - k)) >> 4;
    *u = (s->palU[ci] * k + *u * (16 - k)) >> 4;
    *v = (s->palV[ci] * k + *v * (16 - k)) >> 4;
}

/* B: every bitmap line's visible runs: pixels x1..x2 whose code has a contrast nibble that is not 0. A byte of four
 * code-0 pixels is skipped whole when code 0 is invisible inside and outside the button (the usual case: the background
 * is transparent). Past kSpRuns runs the last run grows to the line's last visible pixel: more pixels to look at, never
 * fewer, since the blend tests each pixel's contrast again. */
static void DcSpuRuns(const DcSpu *s)
{
    int line, x, x2 = s->x2 < kSpuW - 1 ? s->x2 : kSpuW - 1;
    int zeroOff = !(s->contrast & 15) && !(s->hli && (s->btContrast & 15));
    for (line = 0; line < s->lines && line < kSubLines; line++) {
        const uint8_t *bm = s->bm + (long)line * kSubLine;
        int y = s->y1 + line, n = 0, in = 0, start = 0;
        int btLine = s->hli && y >= s->by0 && y <= s->by1;
        for (x = s->x1; x <= x2;) {
            int bx = x - s->x1, code, vis;
            if (!(bx & 3) && zeroOff && x + 3 <= x2 && !bm[bx >> 2]) {     /* four transparent pixels */
                if (in) {
                    in = 0;
                    if (n < kSpRuns) { gSpRuns[line][n][0] = (uint16_t)start; gSpRuns[line][n][1] = (uint16_t)x; n++; }
                    else gSpRuns[line][kSpRuns - 1][1] = (uint16_t)x;
                }
                x += 4;
                continue;
            }
            code = (bm[bx >> 2] >> ((bx & 3) * 2)) & 3;
            vis = ((btLine && x >= s->bx0 && x <= s->bx1 ? s->btContrast : s->contrast) >> (4 * code)) & 15;
            if (vis) { if (!in) { in = 1; start = x; } }
            else if (in) {
                in = 0;
                if (n < kSpRuns) { gSpRuns[line][n][0] = (uint16_t)start; gSpRuns[line][n][1] = (uint16_t)x; n++; }
                else gSpRuns[line][kSpRuns - 1][1] = (uint16_t)x;
            }
            x++;
        }
        if (in) {
            if (n < kSpRuns) { gSpRuns[line][n][0] = (uint16_t)start; gSpRuns[line][n][1] = (uint16_t)(x2 + 1); n++; }
            else gSpRuns[line][kSpRuns - 1][1] = (uint16_t)(x2 + 1);
        }
        gSpNRuns[line] = (uint8_t)n;
    }
}

/* dest row dr's subpicture: its visible runs as dest-relative column ranges [a, b), sorted, none empty */
static int SpuRanges(const DcSpu *s, int dr, uint16_t sp[kSpRuns][2])
{
    int line = (int)gSpuRow[dr] - s->y1, n, k, m = 0;
    if (gSpuRow[dr] == 0xFFFF || line < 0 || line >= s->lines || line >= kSubLines) return 0;
    n = gSpNRuns[line];
    for (k = 0; k < n; k++) {
        int a = gSpuStart[gSpRuns[line][k][0]], b = gSpuStart[gSpRuns[line][k][1]];
        if (b > a) { sp[m][0] = (uint16_t)a; sp[m][1] = (uint16_t)b; m++; }
    }
    return m;
}

/* C: source row (yr, ur, vr) as pixels, columns c0..c1-1 (both even): chroma once per pair */
static void ConvertRow(const uint8_t *yr, const uint8_t *ur, const uint8_t *vr, int c0, int c1, int depth)
{
    int sx;
    for (sx = c0; sx < c1; sx += 2) {
        int u = ur[sx >> 1], v = vr[sx >> 1];
        int32_t rv = gTRV[v], guv = gTGU[u] + gTGV[v], bu = gTBU[u];
        gRowPix[sx] = Pack(depth, gTY[yr[sx]], rv, guv, bu);
        gRowPix[sx + 1] = Pack(depth, gTY[yr[sx + 1]], rv, guv, bu);
    }
}

/* One store onto the screen: every dest row that shows the picture or a subpicture pixel (or must lose one), drawn in
 * its mask runs. Picture pixels are the store's (gathered from gRowPix, or converted where drawn), with the subpicture
 * blended in where a visible SPU pixel lands; bar pixels (dest less the picture) are black, with the subpicture blended
 * in, and are drawn only in a row that has subpicture pixels now or had them in the last draw. s: NULL for none.
 * Each pixel of the screen is written at most once per draw. */
static void DcDraw(const DcFrame *f, const uint8_t *Y, const uint8_t *U, const uint8_t *V, const DcSpu *s)
{
    const int pc0 = f->vx - f->dx, pc1 = pc0 + f->vw, pr0 = f->vy - f->dy, pr1 = pr0 + f->vh, depth = f->depth;
    const uint32_t black = depth == 32 ? 0x010001UL : 0x0401;
    uint16_t sp[kSpRuns][2];
    int dr, lastSy = -1, c0 = 0, c1 = 0, rowMode = 0;
    if (f->vw > 0) {
        c0 = gColTab[0] & ~1;
        c1 = (gColTab[f->vw - 1] + 2) & ~1;                  /* even, and at most MC_W: gColTab is at most MC_W - 1 */
        rowMode = f->vw >= c1 - c0;                          /* each converted pixel drawn once or more */
    }
    for (dr = 0; dr < f->dh; dr++) {
        const int pic = dr >= pr0 && dr < pr1, nsp = s ? SpuRanges(s, dr, sp) : 0, spuY = gSpuRow[dr];
        uint8_t *row = f->fb + (long)(f->dy + dr) * f->fbRow + (long)f->dx * (depth / 8);   /* column 0: dest's */
        const uint8_t *yr = 0, *ur = 0, *vr = 0;
        int k, barSpu = 0;
        if (!pic && !nsp && !gBarSpu[dr]) continue;
        if (pic) {
            int sy = gRowTab[dr - pr0];
            yr = Y + (long)sy * MC_W; ur = U + (long)(sy >> 1) * MC_CW; vr = V + (long)(sy >> 1) * MC_CW;
            if (rowMode) {
                if (sy != lastSy) { ConvertRow(yr, ur, vr, c0, c1, depth); lastSy = sy; gDcStats.rowsConverted++; }
                else gDcStats.rowsReused++;
            }
        }
        for (k = 0; k < gNRuns[dr]; k++) {
            int x = gRuns[dr][k][0], x1 = gRuns[dr][k][1], j = 0;
            while (x < x1) {
                int end = x1, inSpu, inPic, i;
                while (j < nsp && sp[j][1] <= x) j++;
                inSpu = j < nsp && sp[j][0] <= x;
                if (j < nsp && (inSpu ? sp[j][1] : sp[j][0]) < end) end = inSpu ? sp[j][1] : sp[j][0];
                inPic = pic && x >= pc0 && x < pc1;
                if (pic && !inPic && x < pc0 && pc0 < end) end = pc0;
                if (inPic && pc1 < end) end = pc1;
                if (inPic && inSpu) {                        /* the picture with the subpicture blended in */
                    for (i = x; i < end; i++) {
                        int sx = gColTab[i - pc0], yy = yr[sx], uu = ur[sx >> 1], vv = vr[sx >> 1];
                        DcBlend(s, gSpuCol[i], spuY, &yy, &uu, &vv);
                        Put(row, depth, i, PixYUV(depth, yy, uu, vv));
                    }
                    gDcStats.spuPixels += (uint32_t)(end - x);
                } else if (inPic && rowMode) {               /* C: gathered from the converted row */
                    if (depth == 32) for (i = x; i < end; i++) ((uint32_t *)row)[i] = gRowPix[gColTab[i - pc0]];
                    else for (i = x; i < end; i++) ((uint16_t *)row)[i] = (uint16_t)gRowPix[gColTab[i - pc0]];
                } else if (inPic) {                          /* a downscale: converted where drawn, as 0.2d1 */
                    for (i = x; i < end; i++) {
                        int sx = gColTab[i - pc0];
                        Put(row, depth, i, PixYUV(depth, yr[sx], ur[sx >> 1], vr[sx >> 1]));
                    }
                } else if (inSpu) {                          /* a bar, with the subpicture over its black */
                    for (i = x; i < end; i++) {
                        int yy = 16, uu = 128, vv = 128;
                        DcBlend(s, gSpuCol[i], spuY, &yy, &uu, &vv);
                        Put(row, depth, i, PixYUV(depth, yy, uu, vv));
                    }
                    barSpu = 1;
                    gDcStats.spuPixels += (uint32_t)(end - x);
                } else if (gBarSpu[dr]) {                    /* a bar that held subpicture pixels: black again */
                    for (i = x; i < end; i++) Put(row, depth, i, black);
                }
                x = end;
            }
        }
        if (barSpu || gBarSpu[dr]) gDcStats.barRows++;
        gBarSpu[dr] = (uint8_t)barSpu;
    }
}

#endif
