/* test_draw.c -- draw_core.h's DcDraw held to 0.2d1's draw and to ATI's subpicture mapping, on the host. Written
 * 2026-12-19 for 0.2d2. build-ati-idct.sh runs it before anything is built: a failure stops the build.
 *
 *   1. C, bit-exact: with no subpicture, DcDraw and 0.2d1's Draw (draw_0_2d1.h) write the same bytes into the same
 *      frame buffer, every byte of it compared, over random stores (every Y, Cb, Cr value: the clamps too), at 32 and
 *      16 bits, in the layouts the player has used and some it may: QEMU's 640 x 480 Viewer (a downscale: converted
 *      where drawn), run 45's letterbox menu, 4:3 film and full screen on the AlBook (upscales: each source row
 *      converted once, then gathered), pan-scan, PAL, a dest partly off the screen, a small window, odd sizes; masks
 *      whole, with a hole (the controller), and of kMaxRuns runs a row. The stores are drawn twice, as the app does.
 *   2. A and B: with a subpicture (sparse codes, a line of more runs than kSpRuns, a whole line, a button with its own
 *      contrasts in which code 0 shows, the highlight on and off), every pixel of the screen is checked against a model
 *      written pixel by pixel from the definition: SPU pixel ((x - L) * 720 + 360) / W and line ((y - T) * h + h / 2)
 *      / H over the whole dest L,T,W,H; picture pixels the store's, bar pixels black; 0.2d1's blend at that SPU pixel.
 *      A bar pixel with nothing of the subpicture stays as it was (black), a pixel outside the mask stays as it was.
 *      Then the subpicture moves, and then it goes away: the bars it left must be black again.
 *   3. B alone: every visible SPU pixel lies inside one of its line's runs (brute force over every bitmap line).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../draw_core.h"
#include "draw_0_2d1.h"

static uint32_t gSeed = 0x2D2u;
static uint32_t Rnd(void) { gSeed = gSeed * 1103515245u + 12345u; return gSeed >> 8; }

#define SCRW 1440
#define SCRH 1024
static uint8_t gFbA[SCRW * SCRH * 4], gFbB[SCRW * SCRH * 4], gFbM[SCRW * SCRH * 4];
static uint8_t gY[MC_YSIZE], gU[MC_CSIZE], gV[MC_CSIZE];
static uint8_t gBm[kSubLines * kSubLine];
static uint8_t gPalY[16], gPalU[16], gPalV[16];
static int gFails;

typedef struct { const char *name; QRect scr, dest, clip, crop; } Layout;

/* the mask: 0 whole, 1 a hole (a disc, as the round controller), 2 kMaxRuns runs a row (BuildMask keeps the first 8) */
static void Mask(int kind, int dw, int dh)
{
    int y, k;
    for (y = 0; y < dh; y++) {
        gOver[y] = 0;
        if (kind == 0) { gRuns[y][0][0] = 0; gRuns[y][0][1] = (uint16_t)dw; gNRuns[y] = 1; }
        else if (kind == 1) {
            int cy = dh * 3 / 4, cx = dw / 2, rr = dh / 6, d = y - cy, half = 0;
            while ((half + 1) * (half + 1) + d * d <= rr * rr) half++;
            if (d * d > rr * rr) { gRuns[y][0][0] = 0; gRuns[y][0][1] = (uint16_t)dw; gNRuns[y] = 1; }
            else {
                gRuns[y][0][0] = 0; gRuns[y][0][1] = (uint16_t)(cx - half);
                gRuns[y][1][0] = (uint16_t)(cx + half); gRuns[y][1][1] = (uint16_t)dw;
                gNRuns[y] = 2;
            }
        } else {
            int w = dw / kMaxRuns;
            for (k = 0; k < kMaxRuns; k++) {
                gRuns[y][k][0] = (uint16_t)(k * w + (k + y) % 5);
                gRuns[y][k][1] = (uint16_t)(k * w + w - 1 - (k * y) % 3);
            }
            gNRuns[y] = kMaxRuns;
            gOver[y] = 1;
        }
    }
}

static void Fill(uint8_t *p, long n) { long i; for (i = 0; i < n; i++) p[i] = (uint8_t)Rnd(); }

/* the bars (dest less the picture) inside the mask, black: what BuildMask leaves */
static void PaintBars(uint8_t *fb, const DcFrame *f)
{
    int dr, k, x;
    for (dr = 0; dr < f->dh; dr++) {
        int sy = f->dy + dr;
        uint8_t *row = fb + (long)sy * f->fbRow;
        int whole = sy < f->vy || sy >= f->vy + f->vh;
        for (k = 0; k < gNRuns[dr]; k++)
            for (x = f->dx + gRuns[dr][k][0]; x < f->dx + gRuns[dr][k][1]; x++) {
                if (!whole && x >= f->vx && x < f->vx + f->vw) continue;
                if (f->depth == 32) ((uint32_t *)row)[x] = 0x010001UL;
                else ((uint16_t *)row)[x] = 0x0401;
            }
    }
}

static int InMaskRow(int dr, int i)
{
    int k;
    for (k = 0; k < gNRuns[dr]; k++) if (i >= gRuns[dr][k][0] && i < gRuns[dr][k][1]) return 1;
    return 0;
}

/* 0.2d1's Blend as a model: the same arithmetic, written again from its definition (not draw_core.h's copy) */
static int ModelBlend(const DcSpu *s, int sx, int sy, int *y, int *u, int *v)
{
    int bx = sx - s->x1, by = sy - s->y1, code, k, ci;
    int col = s->colour, con = s->contrast;
    if (bx < 0 || sx > s->x2 || by < 0 || by >= s->lines) return 0;
    code = (s->bm[by * kSubLine + bx / 4] >> ((bx % 4) * 2)) & 3;
    if (s->hli && sx >= s->bx0 && sx <= s->bx1 && sy >= s->by0 && sy <= s->by1) { col = s->btColour; con = s->btContrast; }
    k = (con >> (4 * code)) & 15;
    if (!k) return 0;
    ci = (col >> (4 * code)) & 15;
    k++;
    *y = (s->palY[ci] * k + *y * (16 - k)) / 16;
    *u = (s->palU[ci] * k + *u * (16 - k)) / 16;
    *v = (s->palV[ci] * k + *v * (16 - k)) / 16;
    return 1;
}

static uint32_t Get(const uint8_t *fb, long fbRow, int depth, int x, int y)
{
    return depth == 32 ? ((const uint32_t *)(fb + (long)y * fbRow))[x] : ((const uint16_t *)(fb + (long)y * fbRow))[x];
}

/* the model's screen: from `before` (the screen as the draw found it), what the draw must leave */
static void Model(uint8_t *out, const uint8_t *before, const DcFrame *f, const Layout *lo, const DcSpu *s, int h)
{
    const int L = lo->dest.l - lo->scr.l, T = lo->dest.t - lo->scr.t, W = lo->dest.r - lo->dest.l,
              H = lo->dest.b - lo->dest.t;
    int dr, i;
    memcpy(out, before, (size_t)f->fbRow * (lo->scr.b - lo->scr.t));
    for (dr = 0; dr < f->dh; dr++)
        for (i = 0; i < f->dw; i++) {
            int X = f->dx + i, Yr = f->dy + dr, y = 16, u = 128, v = 128, shown = 0, inPic;
            long spx = ((long)(X - L) * 720 + 360) / W, spy = ((long)(Yr - T) * h + h / 2) / H;
            if (!InMaskRow(dr, i)) continue;
            if (spx > 719) spx = 719;
            if (spy > h - 1) spy = h - 1;
            inPic = X >= f->vx && X < f->vx + f->vw && Yr >= f->vy && Yr < f->vy + f->vh;
            if (inPic) {
                int sx = gColTab[X - f->vx], sy = gRowTab[Yr - f->vy];
                y = gY[sy * MC_W + sx]; u = gU[(sy / 2) * MC_CW + sx / 2]; v = gV[(sy / 2) * MC_CW + sx / 2];
            }
            if (s) shown = ModelBlend(s, (int)spx, (int)spy, &y, &u, &v);
            if (inPic || shown) {
                uint32_t p = PixYUV(f->depth, y, u, v);
                if (f->depth == 32) ((uint32_t *)(out + (long)Yr * f->fbRow))[X] = p;
                else ((uint16_t *)(out + (long)Yr * f->fbRow))[X] = (uint16_t)p;
            } else {                                     /* a bar pixel with nothing over it: black */
                if (f->depth == 32) ((uint32_t *)(out + (long)Yr * f->fbRow))[X] = 0x010001UL;
                else ((uint16_t *)(out + (long)Yr * f->fbRow))[X] = 0x0401;
            }
        }
}

static long Diff(const uint8_t *a, const uint8_t *b, const DcFrame *f, int scrH, int scrW, int *fx, int *fy)
{
    long n = 0;
    int x, y;
    *fx = *fy = -1;
    for (y = 0; y < scrH; y++)
        for (x = 0; x < scrW; x++)
            if (Get(a, f->fbRow, f->depth, x, y) != Get(b, f->fbRow, f->depth, x, y)) {
                if (!n++) { *fx = x; *fy = y; }
            }
    return n;
}

/* a subpicture: text-like blocks of codes 1-3 on 0, one line of alternating pixels (360 runs), one whole line */
static void MakeSpu(DcSpu *s, int y1, int lines, int hli)
{
    int y, x, b;
    memset(gBm, 0, sizeof gBm);
    for (b = 0; b < 40; b++) {
        int bx = (int)(Rnd() % 680), by = (int)(Rnd() % (unsigned)(lines - 30)), bw = 4 + (int)(Rnd() % 36),
            bh = 2 + (int)(Rnd() % 24), code = 1 + (int)(Rnd() % 3);
        for (y = by; y < by + bh && y < lines; y++)
            for (x = bx; x < bx + bw && x < 720; x++) gBm[y * kSubLine + x / 4] |= (uint8_t)(code << ((x % 4) * 2));
    }
    for (x = 0; x < 720; x += 2) gBm[(lines / 3) * kSubLine + x / 4] |= (uint8_t)(1 << ((x % 4) * 2));
    for (x = 0; x < 720; x++) gBm[(lines / 2) * kSubLine + x / 4] |= (uint8_t)(3 << ((x % 4) * 2));
    for (x = 0; x < 16; x++) { gPalY[x] = (uint8_t)(16 + Rnd() % 220); gPalU[x] = (uint8_t)(Rnd()); gPalV[x] = (uint8_t)(Rnd()); }
    s->bm = gBm; s->x1 = 0; s->x2 = 719; s->y1 = y1; s->lines = lines;
    s->colour = 0x5A31; s->contrast = 0x48F0;            /* code 0 invisible outside the button */
    s->hli = hli; s->btColour = 0xC7E2; s->btContrast = 0x6AF9;   /* inside it, code 0 shows (contrast 9) */
    s->bx0 = 440; s->by0 = 249 - y1 > 0 ? 249 : y1 + 10; s->bx1 = 509; s->by1 = s->by0 + 29;
    s->palY = gPalY; s->palU = gPalU; s->palV = gPalV;
}

static int CheckRuns(const DcSpu *s)                 /* 3: every visible pixel inside a run of its line */
{
    int line, x, bad = 0;
    for (line = 0; line < s->lines; line++)
        for (x = s->x1; x <= s->x2; x++) {
            int y = 16, u = 128, v = 128, k, in = 0;
            if (!ModelBlend(s, x, s->y1 + line, &y, &u, &v)) continue;
            for (k = 0; k < gSpNRuns[line]; k++) if (x >= gSpRuns[line][k][0] && x < gSpRuns[line][k][1]) in = 1;
            if (!in) bad++;
        }
    return bad;
}

int main(void)
{
    static const int depths[2] = { 32, 16 };
    Layout lay[] = {
        { "QEMU Viewer 640x480 (downscale)", { 0, 0, 768, 1024 }, { 100, 200, 580, 840 }, { 100, 200, 580, 840 }, { 0, 0, 480, 720 } },
        { "AlBook letterbox menu (run 45)", { 0, 0, 854, 1280 }, { 42, 103, 846, 1176 }, { 142, 103, 745, 1176 }, { 0, 0, 480, 720 } },
        { "AlBook 4:3 film 1073x805", { 0, 0, 854, 1280 }, { 42, 103, 847, 1176 }, { 42, 103, 847, 1176 }, { 0, 0, 480, 720 } },
        { "AlBook full screen 4:3", { 0, 0, 854, 1280 }, { 0, 0, 854, 1280 }, { 0, 70, 854, 1209 }, { 0, 0, 480, 720 } },
        { "pan-scan crop 540 at 90", { 0, 0, 768, 1024 }, { 100, 200, 580, 840 }, { 100, 200, 580, 840 }, { 0, 90, 480, 630 } },
        { "PAL 1073x805", { 0, 0, 854, 1280 }, { 42, 103, 847, 1176 }, { 42, 103, 847, 1176 }, { 0, 0, 576, 720 } },
        { "dest partly off the screen", { 0, 0, 480, 640 }, { -30, -50, 570, 750 }, { -30, -50, 570, 750 }, { 0, 0, 480, 720 } },
        { "small window 320x240", { 0, 0, 768, 1024 }, { 300, 400, 540, 720 }, { 300, 400, 540, 720 }, { 0, 0, 480, 720 } },
        { "odd sizes 721x481, picture 721x361", { 0, 0, 768, 1024 }, { 13, 7, 494, 728 }, { 73, 7, 434, 728 }, { 0, 0, 480, 720 } },
        { "16:9 letterbox in QEMU's Viewer", { 0, 0, 768, 1024 }, { 100, 200, 580, 840 }, { 160, 200, 520, 840 }, { 0, 0, 480, 720 } },
        { "17-inch 1440x900, 1200x900 dest", { 0, 0, 900, 1440 }, { 0, 120, 900, 1320 }, { 0, 120, 900, 1320 }, { 0, 0, 480, 720 } },
    };
    int nl = (int)(sizeof lay / sizeof lay[0]), li, di, mk, cases = 0, spuCases = 0;
    long bytes = 0;
    InitTables();
    printf("test_draw: draw_core.h's DcDraw against 0.2d1's Draw and against ATI's subpicture mapping\n");
    for (li = 0; li < nl; li++)
        for (di = 0; di < 2; di++)
            for (mk = 0; mk < 3; mk++) {
                const Layout *lo = &lay[li];
                DcFrame f;
                int scrW = lo->scr.r - lo->scr.l, scrH = lo->scr.b - lo->scr.t, h = ((lo->crop.b - lo->crop.t) + 15) & ~15;
                int pass, fx, fy;
                long n;
                memset(&f, 0, sizeof f);
                f.depth = depths[di];
                f.fbRow = (long)scrW * (f.depth / 8);
                if (!DcLayout(&f, &lo->scr, &lo->dest, &lo->clip, &lo->crop, h)) {
                    printf("  !! %s: no layout\n", lo->name); gFails++; continue;
                }
                Mask(mk, f.dw, f.dh);
                memset(gBarSpu, 0, sizeof gBarSpu);
                /* 1. no subpicture: bit for bit, two pictures each drawn twice */
                for (pass = 0; pass < 4; pass++) {
                    if (!(pass & 1)) { Fill(gY, sizeof gY); Fill(gU, sizeof gU); Fill(gV, sizeof gV); }
                    if (!pass) { Fill(gFbA, f.fbRow * scrH); PaintBars(gFbA, &f); memcpy(gFbB, gFbA, (size_t)(f.fbRow * scrH)); }
                    f.fb = gFbA; Draw021(&f, gY, gU, gV);
                    f.fb = gFbB; DcDraw(&f, gY, gU, gV, NULL);
                    n = Diff(gFbA, gFbB, &f, scrH, scrW, &fx, &fy);
                    bytes += f.fbRow * scrH;
                    cases++;
                    if (n) { printf("  !! %s, %d bits, mask %d, pass %d: %ld pixels differ (first at %d,%d)\n", lo->name,
                                    f.depth, mk, pass, n, fx, fy); gFails++; }
                }
                /* 2. the subpicture: on (highlight on), moved (highlight off), gone */
                if (mk == 2) continue;                   /* the many-run masks add nothing here */
                for (pass = 0; pass < 3; pass++) {
                    DcSpu s;
                    const DcSpu *ps = NULL;
                    if (pass < 2) {
                        MakeSpu(&s, pass ? 42 : 2, pass ? 400 : h - 2, !pass);
                        DcSpuRuns(&s);
                        if ((n = CheckRuns(&s))) { printf("  !! %s: %ld visible SPU pixels outside every run\n", lo->name, n); gFails++; }
                        ps = &s;
                    }
                    f.fb = gFbB;
                    memcpy(gFbA, gFbB, (size_t)(f.fbRow * scrH));               /* the screen as the draw finds it */
                    DcDraw(&f, gY, gU, gV, ps);
                    Model(gFbM, gFbA, &f, lo, ps, h);
                    n = Diff(gFbM, gFbB, &f, scrH, scrW, &fx, &fy);
                    spuCases++;
                    if (n) { printf("  !! %s, %d bits, mask %d, subpicture %s: %ld pixels differ from the model (first at "
                                    "%d,%d)\n", lo->name, f.depth, mk, pass == 0 ? "on" : pass == 1 ? "moved" : "gone", n,
                                    fx, fy); gFails++; }
                }
            }
    printf("  1. no subpicture: %d draws compared with 0.2d1's, %ld MB of frame buffer, every byte\n", cases, bytes >> 20);
    printf("  2. subpicture on, moved, gone: %d draws compared with the model, every pixel of the screen\n", spuCases);
    printf("  rows converted %u, reused %u; subpicture pixels drawn %u; bar rows drawn %u\n", gDcStats.rowsConverted,
           gDcStats.rowsReused, gDcStats.spuPixels, gDcStats.barRows);
    if (!gDcStats.rowsReused) { printf("  !! no source row was reused: the upscale layouts did not take C's path\n"); gFails++; }
    printf(gFails ? "test_draw: %d FAILED\n" : "test_draw: all pass (%d failures)\n", gFails);
    return gFails ? 1 : 0;
}
