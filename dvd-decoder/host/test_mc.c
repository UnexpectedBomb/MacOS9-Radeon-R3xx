/* test_mc.c -- mpeg_core's macroblock path on the host: the gadget's packets parsed, intra and predicted macroblocks
 * placed, half pels, chroma vectors, two-way averages, field prediction and field DCT. Written 2026-12-18.
 *
 * Every expected value is computed here, sample by sample, from ISO/IEC 13818-2 7.6 as written (RefSample, ChromaMv),
 * not with mpeg_core's own block loops: this checks that the loops do what the standard says. It cannot check that the
 * gadget means what mpeg_core.h says it means; the QEMU capture and host/replay.c do that.
 *
 *   cc -O2 -Wall -Wextra -o build/test_mc host/test_mc.c && build/test_mc
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mpeg_core.c"

static int gFail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  FAIL: " __VA_ARGS__); printf("\n"); gFail = 1; } } while (0)

/* ----------------------------------------------------------------------------------- the gadget's packets ---- */
typedef struct { int pos, lev; } Coef;

/* A block as the gadget writes it: packets of 4 (the word 0x01000000, runs with coefficient k's at [3-k], levels as
 * little-endian int16 with coefficient k's at +10-2k after the marker), the last padded with run 63, then a 0 word.
 * As the gadget's (the probe's dumps, "0:-640 63:-640 63:-640 63:-640"), a padding slot's level is a stale copy of
 * a real one, not 0. */
static uint8_t *Block(uint8_t *q, const Coef *c, int n)
{
    int i = 0, prev = -1, last = 0;
    while (i < n) {
        int k;
        q[0] = 1; q[1] = q[2] = q[3] = 0;
        memset(q + 4, 0, 12);
        for (k = 0; k < 4; k++) {
            int run = 63, lev = last;
            if (i < n) { run = c[i].pos - prev - 1; lev = last = c[i].lev; prev = c[i].pos; i++; }
            q[4 + 3 - k] = (uint8_t)run;
            q[4 + 10 - 2 * k] = (uint8_t)(lev & 0xFF);
            q[4 + 11 - 2 * k] = (uint8_t)((lev >> 8) & 0xFF);
        }
        q += 16;
    }
    q[0] = q[1] = q[2] = q[3] = 0;
    return q + 4;
}
static uint8_t *Empty(uint8_t *q) { return Block(q, NULL, 0); }

/* ------------------------------------------------------------------------------------ the standard's sums ---- */
/* 7.6.4: one predicted sample at half pels (x2, y2) of a plane (row stride ps); "//" rounds half away from zero */
static int RefSample(const uint8_t *pl, int ps, int x2, int y2)
{
    int ix = x2 >> 1, iy = y2 >> 1;
    int a = pl[iy * ps + ix], b = pl[iy * ps + ix + 1], c = pl[(iy + 1) * ps + ix], d = pl[(iy + 1) * ps + ix + 1];
    switch ((x2 & 1) | (y2 & 1) << 1) {
    case 0:  return a;
    case 1:  return (a + b + 1) / 2;
    case 2:  return (a + c + 1) / 2;
    default: return (a + b + c + d + 2) / 4;
    }
}
/* 7.6.3.7: a 4:2:0 chroma vector is the luma one divided by 2, truncated toward zero (spelt out, not C's "/") */
static int ChromaMv(int v) { return v < 0 ? -((-v) >> 1) : v >> 1; }

static uint8_t *gMem;
static McDecoder gD;
static uint8_t gList[8192];

static void Fill(int s, int (*fy)(int x, int y), int (*fc)(int x, int y))
{
    int x, y;
    for (y = 0; y < MC_H; y++) for (x = 0; x < MC_W; x++) gD.y[s][y * MC_W + x] = (uint8_t)fy(x, y);
    for (y = 0; y < MC_CH; y++) for (x = 0; x < MC_CW; x++) {
        gD.cb[s][y * MC_CW + x] = (uint8_t)fc(x, y);
        gD.cr[s][y * MC_CW + x] = (uint8_t)(255 - fc(x, y));
    }
}
static int PatY(int x, int y) { return (x * 7 + y * 13 + (x * y) % 11) & 255; }
static int PatC(int x, int y) { return (x * 5 + y * 9 + 40) & 255; }
static int Flat100(int x, int y) { (void)x; (void)y; return 100; }
static int Flat51(int x, int y) { (void)x; (void)y; return 51; }
static int FieldsY(int x, int y) { (void)x; return (y & 1) ? 200 : 40; }     /* top field 40, bottom field 200 */
static int FieldsC(int x, int y) { (void)x; return (y & 1) ? 180 : 60; }
static int RowsY(int x, int y) { (void)x; return y & 255; }

static McMB Mb(int kind, int x, int y, int dirs)
{
    McMB m;
    memset(&m, 0, sizeof m);
    m.kind = kind; m.x = x; m.y = y; m.dirs = dirs;
    return m;
}

static const uint8_t *Six(const Coef *c, int n)       /* six blocks: the first gets c, the others nothing */
{
    uint8_t *q = Block(gList, c, n);
    int b;
    for (b = 1; b < 6; b++) q = Empty(q);
    return q;
}

/* the frame-prediction check: dest store's macroblock at (x, y) against RefSample on ref store r, vector (mx, my) */
static int CheckFramePred(int dest, int r, int x, int y, int mx, int my, const char *what)
{
    int i, j, bad = 0, cmx = ChromaMv(mx), cmy = ChromaMv(my);
    for (j = 0; j < 16; j++) for (i = 0; i < 16; i++) {
        int want = RefSample(gD.y[r], MC_W, 2 * (x + i) + mx, 2 * (y + j) + my), got = gD.y[dest][(y + j) * MC_W + x + i];
        if (want != got && !bad++) printf("  %s: luma (%d,%d) %d, want %d\n", what, i, j, got, want);
    }
    for (j = 0; j < 8; j++) for (i = 0; i < 8; i++) {
        int want = RefSample(gD.cb[r], MC_CW, 2 * (x / 2 + i) + cmx, 2 * (y / 2 + j) + cmy);
        int got = gD.cb[dest][(y / 2 + j) * MC_CW + x / 2 + i];
        if (want != got && !bad++) printf("  %s: Cb (%d,%d) %d, want %d\n", what, i, j, got, want);
        want = RefSample(gD.cr[r], MC_CW, 2 * (x / 2 + i) + cmx, 2 * (y / 2 + j) + cmy);
        got = gD.cr[dest][(y / 2 + j) * MC_CW + x / 2 + i];
        if (want != got && !bad++) printf("  %s: Cr (%d,%d) %d, want %d\n", what, i, j, got, want);
    }
    printf("%-58s %s\n", what, bad ? "FAIL" : "pass");
    if (bad) gFail = 1;
    return bad;
}

int main(void)
{
    const uint8_t *end;
    uint8_t *q;
    int i, j, b, bad;
    McMB m;
    gMem = malloc(MC_NSTORES * MC_STORE_BYTES);
    if (!gMem) return 2;
    McInit(&gD, gMem);

    /* 1. a block's packets: positions through the scan, levels' signs and bytes, the run-63 padding, the parity */
    {
        Coef c[3] = { { 0, 10 }, { 5, -3 }, { 63, 7 } };     /* sum 14: even, so F[7][7] (raster 63) toggles to 6 */
        int16_t blk[64];
        int coded = 0;
        uint32_t even = gD.st.parityEven;
        memset(blk, 0, sizeof blk);
        q = Block(gList, c, 3);
        end = ParseBlock(&gD, gList, q, kScan[0], blk, &coded);
        CHECK(end == q, "the parse did not end at the block's end");
        CHECK(coded, "a block with levels not marked coded");
        CHECK(blk[kScan[0][0]] == 10 && blk[kScan[0][5]] == -3, "levels at the wrong places: %d %d",
              blk[kScan[0][0]], blk[kScan[0][5]]);
        CHECK(blk[63] == 6, "mismatch control: F[7][7] %d, want 6", blk[63]);
        CHECK(gD.st.parityEven == even + 1, "an even sum not counted");
        for (i = 0, bad = 0; i < 64; i++) if (i != kScan[0][0] && i != kScan[0][5] && i != 63 && blk[i]) bad++;
        CHECK(!bad, "%d stray levels", bad);
        printf("%-58s %s\n", "1. packets: places, signs, padding, mismatch control", gFail ? "FAIL" : "pass");
    }
    {
        Coef c[2] = { { 1, 300 }, { 2, -2047 } };            /* sum -1747, odd: nothing toggles; alternate scan */
        int16_t blk[64];
        int coded = 0, f0 = gFail;
        memset(blk, 0, sizeof blk);
        q = Block(gList, c, 2);
        end = ParseBlock(&gD, gList, q, kScan[1], blk, &coded);
        CHECK(end == q && blk[kScan[1][1]] == 300 && blk[kScan[1][2]] == -2047 && blk[63] == 0,
              "alternate scan / odd sum: %d %d %d", blk[kScan[1][1]], blk[kScan[1][2]], blk[63]);
        CHECK(kScan[1][1] == 8 && kScan[1][2] == 16, "the alternate scan does not start down the first column");
        gList[0] = 2;                                         /* a bad marker: no parse */
        CHECK(ParseBlock(&gD, gList, q, kScan[0], blk, &coded) == 0, "a bad marker parsed");
        printf("%-58s %s\n", "   alternate scan, odd sum, bad marker", gFail != f0 ? "FAIL" : "pass");
    }

    /* 2. intra: DC 81 less nothing (the gadget sends DC - 1024) -> IDCT 10 -> 138 in all six blocks */
    {
        Coef dc = { 0, 81 };
        int f0 = gFail;
        McClearStore(&gD, 1);
        McStartPicture(&gD, 3, 1, 1, -1, -1, 0);
        q = gList;
        for (b = 0; b < 6; b++) q = Block(q, &dc, 1);
        m = Mb(MC_FRAME_INTRA, 16, 32, 0);
        CHECK(McMacroblock(&gD, &m, gList, q) == 0, "intra macroblock not done");
        for (j = 0, bad = 0; j < MC_H; j++) for (i = 0; i < MC_W; i++) {
            int in = i >= 16 && i < 32 && j >= 32 && j < 48;
            if (gD.y[1][j * MC_W + i] != (in ? 138 : 16)) bad++;
        }
        CHECK(!bad, "intra luma: %d samples wrong", bad);
        for (j = 0, bad = 0; j < MC_CH; j++) for (i = 0; i < MC_CW; i++) {
            int in = i >= 8 && i < 16 && j >= 16 && j < 24;
            if (gD.cb[1][j * MC_CW + i] != (in ? 138 : 128) || gD.cr[1][j * MC_CW + i] != (in ? 138 : 128)) bad++;
        }
        CHECK(!bad, "intra chroma: %d samples wrong", bad);
        printf("%-58s %s\n", "2. intra: DC + 128, placed at (16,32), nothing else touched", gFail != f0 ? "FAIL" : "pass");
    }

    /* 3. frame prediction, one way: full, half and quarter-position samples, negative odd vectors for chroma */
    {
        static const int mv[][2] = { { 4, -2 }, { 3, 0 }, { 0, 5 }, { 3, 5 }, { -3, -3 }, { -1, 7 }, { 17, -9 } };
        char what[80];
        Fill(0, PatY, PatC);
        for (i = 0; i < (int)(sizeof mv / sizeof mv[0]); i++) {
            McStartPicture(&gD, 3, 2, 2, 0, -1, 0);
            m = Mb(MC_FRAME_FRAME, 48, 64, 1);
            m.mv[0][0][0] = mv[i][0]; m.mv[0][0][1] = mv[i][1];
            end = Six(NULL, 0);
            CHECK(McMacroblock(&gD, &m, gList, end) == 0, "predicted macroblock not done");
            snprintf(what, sizeof what, "3. frame prediction forward, vector (%d,%d)", mv[i][0], mv[i][1]);
            CheckFramePred(2, 0, 48, 64, mv[i][0], mv[i][1], what);
        }
        /* backward alone reads the bwd store */
        McStartPicture(&gD, 3, 3, 3, 1, 0, 0);
        m = Mb(MC_FRAME_FRAME, 64, 16, 2);
        m.mv[0][1][0] = 5; m.mv[0][1][1] = -4;
        end = Six(NULL, 0);
        McMacroblock(&gD, &m, gList, end);
        CheckFramePred(3, 0, 64, 16, 5, -4, "3. frame prediction backward only, vector (5,-4)");
    }

    /* 4. two directions averaged: (100 + 51 + 1) / 2 = 76; plus a residual of +10 in block 0 only */
    {
        Coef dc = { 0, 81 };
        int f0 = gFail;
        Fill(0, Flat100, Flat100);
        Fill(1, Flat51, Flat51);
        McStartPicture(&gD, 3, 3, 3, 0, 1, 0);
        m = Mb(MC_FRAME_FRAME, 0, 0, 3);
        end = Six(&dc, 1);
        McMacroblock(&gD, &m, gList, end);
        for (j = 0, bad = 0; j < 16; j++) for (i = 0; i < 16; i++)
            if (gD.y[3][j * MC_W + i] != (i < 8 && j < 8 ? 86 : 76)) bad++;
        CHECK(!bad, "two-way luma: %d samples wrong (corner %d)", bad, gD.y[3][0]);
        CHECK(gD.cb[3][0] == 76 && gD.cr[3][0] == (255 - 100 + 255 - 51 + 1) / 2, "two-way chroma %d %d",
              gD.cb[3][0], gD.cr[3][0]);
        printf("%-58s %s\n", "4. two-way average, residual added to block 0 only", gFail != f0 ? "FAIL" : "pass");
    }

    /* 5. field prediction in a frame picture: each half of the macroblock from the field its select names */
    {
        int f0 = gFail;
        Fill(2, FieldsY, FieldsC);
        McStartPicture(&gD, 3, 2, 0, 2, -1, 0);
        m = Mb(MC_FRAME_FIELD, 16, 16, 1);
        m.sel[0][0] = 1; m.sel[1][0] = 0;                     /* top lines from the bottom field and vice versa */
        end = Six(NULL, 0);
        McMacroblock(&gD, &m, gList, end);
        for (j = 0, bad = 0; j < 16; j++) for (i = 0; i < 16; i++)
            if (gD.y[0][(16 + j) * MC_W + 16 + i] != ((j & 1) ? 40 : 200)) bad++;
        for (j = 0; j < 8; j++) for (i = 0; i < 8; i++)
            if (gD.cb[0][(8 + j) * MC_CW + 8 + i] != ((j & 1) ? 60 : 180)) bad++;
        CHECK(!bad, "field selects: %d samples wrong", bad);
        printf("%-58s %s\n", "5. field prediction: selects swap the fields", gFail != f0 ? "FAIL" : "pass");
    }
    {
        /* field vectors (already halved: field half pels) on a picture whose sample is its row number */
        static const int fv[][4] = { { 0, 2, 0, -3 }, { 3, 1, -2, 4 }, { 0, -5, 1, 5 } };   /* x0 y0 x1 y1 */
        char what[80];
        Fill(1, RowsY, PatC);
        for (b = 0; b < 3; b++) {
            int x = 32, y = 64, r, cbad = 0;
            McStartPicture(&gD, 3, 2, 0, 1, -1, 0);
            m = Mb(MC_FRAME_FIELD, x, y, 1);
            m.sel[0][0] = b & 1; m.sel[1][0] = (b + 1) & 1;
            m.mv[0][0][0] = fv[b][0]; m.mv[0][0][1] = fv[b][1]; m.mv[1][0][0] = fv[b][2]; m.mv[1][0][1] = fv[b][3];
            end = Six(NULL, 0);
            McMacroblock(&gD, &m, gList, end);
            for (r = 0, bad = 0; r < 2; r++) {
                int f = m.sel[r][0], mx = m.mv[r][0][0], my = m.mv[r][0][1];
                const uint8_t *fy = gD.y[1] + f * MC_W, *fc = gD.cb[1] + f * MC_CW;
                for (j = 0; j < 8; j++) for (i = 0; i < 16; i++) {
                    int want = RefSample(fy, 2 * MC_W, 2 * (x + i) + mx, 2 * (y / 2 + j) + my);
                    if (gD.y[0][(y + 2 * j + r) * MC_W + x + i] != want) bad++;
                }
                for (j = 0; j < 4; j++) for (i = 0; i < 8; i++) {
                    int want = RefSample(fc, 2 * MC_CW, 2 * (x / 2 + i) + ChromaMv(mx), 2 * (y / 4 + j) + ChromaMv(my));
                    if (gD.cb[0][(y / 2 + 2 * j + r) * MC_CW + x / 2 + i] != want) cbad++;
                }
            }
            snprintf(what, sizeof what, "5. field vectors (%d,%d)/(%d,%d), selects %d/%d", fv[b][0], fv[b][1], fv[b][2],
                     fv[b][3], m.sel[0][0], m.sel[1][0]);
            printf("%-58s %s\n", what, bad || cbad ? "FAIL" : "pass");
            if (bad || cbad) { printf("  luma %d, chroma %d samples wrong\n", bad, cbad); gFail = 1; }
        }
    }

    /* 6. field DCT: block 0 is the top field's left half, so its +10 lands on even lines 0-14, columns 0-7 */
    {
        Coef dc = { 0, 81 };
        int f0 = gFail;
        McStartPicture(&gD, 3, 1, 3, -1, -1, 0);
        for (b = 0; b < 2; b++) {
            m = Mb(MC_FRAME_INTRA, 0, 0, 0);
            m.dctField = b;
            q = Block(gList, &dc, 1);
            for (i = 1; i < 6; i++) { Coef one = { 0, 1 }; q = Block(q, &one, 1); }   /* DC 1: IDCT 0 */
            McMacroblock(&gD, &m, gList, q);
            for (j = 0, bad = 0; j < 16; j++) for (i = 0; i < 16; i++) {
                int hit = i < 8 && (b ? !(j & 1) : j < 8);
                if (gD.y[3][j * MC_W + i] != (hit ? 138 : 128)) bad++;
            }
            CHECK(!bad, "%s DCT: %d samples wrong", b ? "field" : "frame", bad);
        }
        printf("%-58s %s\n", "6. frame and field DCT: block 0's lines", gFail != f0 ? "FAIL" : "pass");
    }

    /* 7. the counts: a length mismatch, a field picture left alone, a missing reference */
    {
        int f0 = gFail;
        uint32_t lm = gD.st.lengthMismatch, fm = gD.st.fieldMBs, rm = gD.st.refMissing;
        McStartPicture(&gD, 3, 2, 2, 0, -1, 0);
        m = Mb(MC_FRAME_FRAME, 0, 0, 1);
        end = Six(NULL, 0);
        McMacroblock(&gD, &m, gList, end + 4);
        CHECK(gD.st.lengthMismatch == lm + 1, "a long list not counted");
        McStartPicture(&gD, 1, 2, 2, 0, -1, 0);
        CHECK(McMacroblock(&gD, &m, gList, end) == 1 && gD.st.fieldMBs == fm + 1, "a field picture not left alone");
        McStartPicture(&gD, 3, 2, 2, -1, -1, 0);
        McMacroblock(&gD, &m, gList, end);
        CHECK(gD.st.refMissing > rm, "a missing reference not counted");
        printf("%-58s %s\n", "7. counts: length mismatch, field picture, missing reference", gFail != f0 ? "FAIL" : "pass");
    }

    printf("%s\n", gFail ? "=== macroblocks: FAIL" : "=== macroblocks: all pass");
    free(gMem);
    return gFail;
}
