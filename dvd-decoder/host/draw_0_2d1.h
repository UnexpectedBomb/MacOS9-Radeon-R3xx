/* draw_0_2d1.h -- 0.2d1's Draw, kept for the host tests to hold draw_core.h's DcDraw to (host/test_draw.c,
 * host/replay.c). It is ati_idct.c's Draw as built for run 45 (git e7a2d04a, ati_idct.c lines 695-723), verbatim but
 * for two things: g.x is f->x, and the subpicture blend is left out (its `sub` was false whenever no subpicture showed;
 * 0.2d2 maps the subpicture differently by design, A in draw_core.h). The tables it reads (gColTab, gRowTab, gRuns,
 * gNRuns, gTY..gTBU, gClamp) are draw_core.h's, built by the same code 0.2d1 built them with (moved, not changed). */
#ifndef DRAW_0_2D1_H
#define DRAW_0_2D1_H

static void Draw021(const DcFrame *f, const uint8_t *Y, const uint8_t *U, const uint8_t *V)
{
    int r, k, x;
    for (r = 0; r < f->vh; r++) {
        int dr = f->vy - f->dy + r, sy = gRowTab[r];
        const uint8_t *yr = Y + (long)sy * MC_W, *ur = U + (long)(sy >> 1) * MC_CW, *vr = V + (long)(sy >> 1) * MC_CW;
        uint8_t *row = f->fb + (long)(f->vy + r) * f->fbRow;
        for (k = 0; k < gNRuns[dr]; k++) {
            int x0 = f->dx + gRuns[dr][k][0], x1 = f->dx + gRuns[dr][k][1];
            if (x0 < f->vx) x0 = f->vx;
            if (x1 > f->vx + f->vw) x1 = f->vx + f->vw;
            for (x = x0; x < x1; x++) {
                int sx = gColTab[x - f->vx], yy = yr[sx], uu = ur[sx >> 1], vv = vr[sx >> 1];
                int32_t ty;
                uint32_t R, G, B;
                ty = gTY[yy];
                R = gClamp[((ty + gTRV[vv]) >> 16) + 384];
                G = gClamp[((ty - gTGU[uu] - gTGV[vv]) >> 16) + 384];
                B = gClamp[((ty + gTBU[uu]) >> 16) + 384];
                if (f->depth == 32) ((uint32_t *)row)[x] = (((R << 16) | (G << 8) | B) | 0x010001UL) & ~0x000100UL;
                else ((uint16_t *)row)[x] = (uint16_t)((((R >> 3) << 10) | ((G >> 3) << 5) | (B >> 3) | 0x0401) & ~0x0020);
            }
        }
    }
}

#endif
