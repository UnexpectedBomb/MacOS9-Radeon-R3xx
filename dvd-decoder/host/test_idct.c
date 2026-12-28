/* test_idct.c -- host test of mpeg_core.c's IDCT against IEEE Std 1180-1990, and of its scan tables.
 * Written 2026-12-18.  cc -O2 -o build/test_idct test_idct.c && build/test_idct
 *
 * IEEE 1180's procedure: for each range (L, H) = (256, 255), (5, 5), (300, 300) and each sign, 10,000 blocks of random
 * spatial values in [-L, H] (the standard's own generator), forward-DCT'd in double precision, rounded and clamped to
 * -2048..2047; then the reference inverse (double, rounded, clamped to -256..255) against the IDCT under test.
 * Limits: peak error 1, per-pixel mean square error 0.06, overall 0.02, per-pixel mean error 0.015, overall 0.0015;
 * and an all-zero block must give all zeros. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../mpeg_core.c"

static long randx;
static long Rand1180(long L, long H)               /* the generator printed in the standard */
{
    static double z = (double)0x7fffffff;
    long i, j;
    double x;
    randx = (randx * 1103515245) + 12345;
    i = randx & 0x7ffffffe;
    x = ((double)i) / z;
    x *= (L + H + 1);
    j = (long)x;
    return j - L;
}

static double C[8][8];                              /* C[u][x] = c(u)/2 cos((2x+1) u pi / 16) */

static void Fdct(const double in[64], double out[64])
{
    int u, v, x, y;
    for (v = 0; v < 8; v++)
        for (u = 0; u < 8; u++) {
            double s = 0;
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x++) s += C[v][y] * C[u][x] * in[y * 8 + x];
            out[v * 8 + u] = s;
        }
}

static void Idct(const double in[64], double out[64])
{
    int u, v, x, y;
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            double s = 0;
            for (v = 0; v < 8; v++)
                for (u = 0; u < 8; u++) s += C[v][y] * C[u][x] * in[v * 8 + u];
            out[y * 8 + x] = s;
        }
}

static long RoundD(double v) { return (long)floor(v + 0.5); }

static int Run(long L, long H, int sign)
{
    long peak = 0;
    double pmse[64] = { 0 }, pme[64] = { 0 }, omse = 0, ome = 0;
    int b, i, fail = 0;
    int16_t blk[64];
    int32_t tmp[64];
    randx = 1;
    for (b = 0; b < 10000; b++) {
        double sp[64], f[64], r[64];
        long ref[64];
        for (i = 0; i < 64; i++) sp[i] = (double)(Rand1180(L, H) * sign);
        Fdct(sp, f);
        for (i = 0; i < 64; i++) {
            long c = RoundD(f[i]);
            if (c > 2047) c = 2047;
            if (c < -2048) c = -2048;
            f[i] = (double)c;
            blk[i] = (int16_t)c;
        }
        Idct(f, r);
        for (i = 0; i < 64; i++) {
            long v = RoundD(r[i]);
            ref[i] = v > 255 ? 255 : v < -256 ? -256 : v;
        }
        McIdct(blk, tmp);
        for (i = 0; i < 64; i++) {
            long e = (long)blk[i] - ref[i];
            if (labs(e) > peak) peak = labs(e);
            pmse[i] += (double)(e * e);
            pme[i] += (double)e;
        }
    }
    {
        double worstPmse = 0, worstPme = 0;
        for (i = 0; i < 64; i++) {
            omse += pmse[i];
            ome += pme[i];
            pmse[i] /= 10000.0;
            pme[i] /= 10000.0;
            if (pmse[i] > worstPmse) worstPmse = pmse[i];
            if (fabs(pme[i]) > worstPme) worstPme = fabs(pme[i]);
        }
        omse /= 640000.0;
        ome /= 640000.0;
        fail = peak > 1 || worstPmse > 0.06 || omse > 0.02 || worstPme > 0.015 || fabs(ome) > 0.0015;
        printf("L=%3ld H=%3ld sign %+d: peak %ld, worst pixel mse %.4f, overall mse %.4f, worst pixel mean %.4f, "
               "overall mean %+.5f  %s\n", L, H, sign, peak, worstPmse, omse, worstPme, ome, fail ? "FAIL" : "pass");
    }
    return fail;
}

int main(void)
{
    int u, x, i, s, fail = 0;
    int16_t blk[64];
    int32_t tmp[64];
    for (u = 0; u < 8; u++)
        for (x = 0; x < 8; x++)
            C[u][x] = (u == 0 ? sqrt(0.125) : 0.5) * cos((2 * x + 1) * u * M_PI / 16.0);
    fail |= Run(256, 255, 1);
    fail |= Run(256, 255, -1);
    fail |= Run(5, 5, 1);
    fail |= Run(5, 5, -1);
    fail |= Run(300, 300, 1);
    fail |= Run(300, 300, -1);
    memset(blk, 0, sizeof blk);
    McIdct(blk, tmp);
    for (i = 0; i < 64; i++) if (blk[i]) { printf("all-zero input gave %d at %d  FAIL\n", blk[i], i); fail = 1; break; }
    if (i == 64) printf("all-zero input: all zero  pass\n");
    for (s = 0; s < 2; s++) {                           /* each scan a permutation of 0..63 */
        int seen[64] = { 0 }, ok = 1;
        for (i = 0; i < 64; i++) seen[kScan[s][i]]++;
        for (i = 0; i < 64; i++) if (seen[i] != 1) ok = 0;
        printf("scan %d (%s): %s\n", s, s ? "alternate" : "zig-zag", ok ? "a permutation  pass" : "NOT a permutation  FAIL");
        fail |= !ok;
    }
    printf("%s\n", fail ? "=== IEEE 1180: FAIL" : "=== IEEE 1180: all pass");
    return fail;
}
