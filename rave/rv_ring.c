/*
 * rv_ring.c -- R3xx RAVE: what goes in the command processor's ring, and the CP's registers judged and decoded
 * (DESIGN.md "R3, step 2: the engine on the ring"). No Toolbox: hosttest/ compiles this file unchanged and requires
 * that every register sequence rv_seq.c makes, sent through here and decoded as the CP reads it, is exactly the MMIO
 * path's writes in the same order.
 *
 * A register write is one PACKET0 (two dwords). VAP_VF_CNTL, a draw's initiator, is held: the vertex dwords that follow
 * it go in the same PACKET3 3D_DRAW_IMMD_2, VF_CNTL first, which is how X's CP path draws on an R300
 * (radeon_exa_render.c, R200_CP_PACKET3_3D_DRAW_IMMD_2) and Mesa's r300_emit_draw_arrays_immediate, with AMD's limit of
 * 16,381 vertex dwords (R5xx guide 6.2; the engine's batches are at most 8,192). Anything else that follows a held
 * VF_CNTL sends it first as a PACKET0, so the order of writes is the MMIO path's in every case.
 *
 * Byte order: the CP reads a ring in VRAM little-endian, and CP_RB_CNTL.BUF_SWAP only applies to system memory (AMD).
 * CP Test v2 stored each dword byte-reversed from the big-endian CPU (BUF_SWAP none) and the CP's own queue held its
 * marker as written (its first hardware run). RvRingLE does that on the Mac, and nothing on a little-endian host, so the
 * bytes in the ring are the same either way.
 *
 * The CP register helpers (RvCpInUse, RvCpLeftovers, RvUcodeDiff and the decoders) are CP Test v2's, which judged the
 * same chip on hardware run 2; RvCpInUse judges only CP_STAT's work bits (CP_STAT_WORK): RSIU and CP_BUSY read set at
 * rest on this card, before any ring had run and after one had drained and stopped.
 */
#ifndef RV_HOST
#include <MacTypes.h>
#endif
#include "rv.h"

#if !defined(__BYTE_ORDER__) || !defined(__ORDER_BIG_ENDIAN__) || !defined(__ORDER_LITTLE_ENDIAN__)
#error "rv_ring.c needs the compiler's __BYTE_ORDER__"
#endif

/* PACKET0: n consecutive registers from reg (Linux's CP_PACKET0(reg, n - 1)): COUNT 29:16 = n - 1, BASE_INDEX 12:0 =
 * reg >> 2 (AMD 6.1) */
UInt32 RvPkt0(UInt32 reg, UInt32 n)
{
    return CP_PKT0 | (((n - 1UL) & 0x3FFFUL) << 16) | ((reg >> 2) & 0x1FFFUL);
}

/* PACKET3: IT_OPCODE 15:8, COUNT 29:16 = the body's dwords - 1 (X's CP_PACKET3(op, n): the count is n) */
UInt32 RvPkt3(UInt32 op, UInt32 body)
{
    return CP_PKT3 | (((body - 1UL) & 0x3FFFUL) << 16) | ((op & 0xFFUL) << 8);
}

/* dwords that can be written without overtaking the read pointer (one slot always kept empty: equal = empty) */
UInt32 RvRingFree(UInt32 rptr, UInt32 w, UInt32 size)
{
    return (rptr - w - 1UL) & (size - 1UL);
}

/* the no-ops that pad an index to the next multiple of RV_RING_ALIGN */
UInt32 RvRingPadLen(UInt32 w)
{
    return (RV_RING_ALIGN - (w & (RV_RING_ALIGN - 1UL))) & (RV_RING_ALIGN - 1UL);
}

/* the ring's size in dwords for an RB_BUFSZ (AMD: 0 and 1 give 8, 2-22 give 2^(n+1), above 22 clamp to 22) */
UInt32 RvRingDwords(UInt32 bufL2)
{
    if (bufL2 < 2) return 8;
    if (bufL2 > 22) bufL2 = 22;
    return 1UL << (bufL2 + 1);
}

/* the RB_BUFSZ for a ring of `dwords` (r100_cp_init's order_base_2(bytes / 8)), or 0 if no RB_BUFSZ gives exactly that */
UInt32 RvRingL2(UInt32 dwords)
{
    UInt32 l2;
    for (l2 = 2; l2 <= 22; l2++)
        if (RvRingDwords(l2) == dwords) return l2;
    return 0;
}

/* CP_RB_CNTL as r100_cp_init composes it: RB_BUFSZ, RB_BLKSZ, MAX_FETCH, and RB_NO_UPDATE (no read-pointer writeback:
 * the CP never writes to memory). No BUF_SWAP: the ring is in VRAM. */
UInt32 RvRingCntl(UInt32 bufL2, UInt32 blkL2, UInt32 maxFetch)
{
    return ((bufL2 & 0x3FUL) << RB_BUFSZ_SHIFT) | ((blkL2 & 0x3FUL) << RB_BLKSZ_SHIFT) |
           ((maxFetch & 3UL) << MAX_FETCH_SHIFT) | RB_NO_UPDATE;
}

/* a dword as it must be stored for the CP to read v */
UInt32 RvRingLE(UInt32 v)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return (v >> 24) | ((v >> 8) & 0xFF00UL) | ((v << 8) & 0xFF0000UL) | (v << 24);
#else
    return v;
#endif
}

void RvRingPut(RvRingW *r, UInt32 v)
{
    r->base[r->w] = RvRingLE(v);
    r->w = (r->w + 1UL) & (r->size - 1UL);
}

/* the ring padded with RV_RING_NOP to a multiple of RV_RING_ALIGN; returns how many */
UInt32 RvRingPad(RvRingW *r)
{
    UInt32 n = RvRingPadLen(r->w), i;
    for (i = 0; i < n; i++) RvRingPut(r, RV_RING_NOP);
    return n;
}

/* A commit's last no-op where its fence reads it back (rv_hw.c RvHwFence; iBook run 29): a PACKET2 in any byte order, as
 * RV_RING_NOP is, that carries the commit's number, 24 bits, six to a byte. The slot's old word (the lap before's mark, a
 * no-op, a packet's) then cannot pass for it. These are R3xx Ring Test's words: the iBook's CP took nothing else in run
 * 29, some 45 million of them in a row, so every one of the 24-bit numbers, as the no-op it is */
UInt32 RvRingMark(UInt32 n)
{
    return RV_RING_NOP | (n & 0x3FUL) | ((n & 0xFC0UL) << 2) | ((n & 0x3F000UL) << 4) | ((n & 0xFC0000UL) << 6);
}

/* the ring padded as RvRingPad pads it, but always by one word at least, and the last is the mark; returns how many (up to
 * RV_RING_ALIGN, the room every wait for room leaves for a pad) */
UInt32 RvRingPadMark(RvRingW *r, UInt32 mark)
{
    UInt32 n = RvRingPadLen(r->w), i;
    if (n == 0) n = RV_RING_ALIGN;
    for (i = 1; i < n; i++) RvRingPut(r, RV_RING_NOP);
    RvRingPut(r, mark);
    return n;
}

/* What the AGP link's state allows the ring (rv.h). iBook run 29, R3xx Ring Test on a fresh start [measured]: with the
 * link's fast writes off the CP fetched ring words that had not reached VRAM yet, behind a register read in 91,365 of
 * 216,693 commits, and behind a read-back of the commit's last word in 0 of 127,016; with them on, behind the register
 * read, in 0 of 29,732 at 4x and 0 of 9,900 at 2x, and the FW800 and the AlBook have played so for weeks (at 4x). Such
 * words explain iBook run 23's stop and the AlBook's run 28 after its wake: the ring behind a register read with fast
 * writes off [inferred: the same stop, register for register]. The other states were never measured, and none of the
 * three Macs plays in one: no ring, every frame through the registers, as through run 29 */
int RvLinkRing(int link)
{
    switch (link) {
    case RV_LINK_FWON: return RV_RINGS_FENCE;
    case RV_LINK_FWOFF: case RV_LINK_SA: return RV_RINGS_BACK;
    default: return RV_RINGS_NONE;
    }
}

/* One register write. Returns the dwords written: 2; 0 for VAP_VF_CNTL (held for the vertices); 2 more when it first
 * sends a held VF_CNTL that nothing drew with. -1 for an address PACKET0 cannot name (BASE_INDEX is 13 bits). */
int RvRingOut(RvRingW *r, UInt32 reg, UInt32 v)
{
    int k = 0;
    if ((reg & 3UL) || reg > (0x1FFFUL << 2)) return -1;
    if (r->held) {
        RvRingPut(r, RvPkt0(R3D_VAP_VF_CNTL, 1));
        RvRingPut(r, r->vf);
        r->held = 0;
        k = 2;
    }
    if (reg == R3D_VAP_VF_CNTL) {
        r->vf = v;
        r->held = 1;
        return k;
    }
    RvRingPut(r, RvPkt0(reg, 1));
    RvRingPut(r, v);
    return k + 2;
}

/* P1c: any other PACKET3, its body as given (3D_CLEAR_ZMASK: the Z mask's first dword, how many, the value). A held
 * VF_CNTL goes first as a PACKET0, as RvRingOut sends it, so the order is the MMIO path's. Returns the dwords written,
 * or -1 for an empty body, one PACKET3's COUNT cannot carry, or the draw's own opcode (nothing is written then) */
int RvRingPkt3(RvRingW *r, UInt32 op, const UInt32 *body, UInt32 n)
{
    int k = 0;
    UInt32 i;
    if (n == 0 || n > 0x4000UL || op == CP_3D_DRAW_IMMD_2 || op > 0xFFUL) return -1;
    if (r->held) {
        RvRingPut(r, RvPkt0(R3D_VAP_VF_CNTL, 1));
        RvRingPut(r, r->vf);
        r->held = 0;
        k = 2;
    }
    RvRingPut(r, RvPkt3(op, n));
    for (i = 0; i < n; i++) RvRingPut(r, body[i]);
    return k + 1 + (int)n;
}

/* The vertex dwords after a held VAP_VF_CNTL: one PACKET3 3D_DRAW_IMMD_2, the VF_CNTL word first. Returns the dwords
 * written (n + 2), or -1 if no VF_CNTL is held or n is not 1..CP_IMMD_MAX_VTX_DW (nothing is written then). The copy
 * runs in two straight pieces, to the ring's end and from its start, with no index arithmetic per dword. */
int RvRingVerts(RvRingW *r, const UInt32 *w, UInt32 n)
{
    volatile UInt32 *b;
    UInt32 p, first, i;
    if (!r->held || n == 0 || n > CP_IMMD_MAX_VTX_DW) return -1;
    RvRingPut(r, RvPkt3(CP_3D_DRAW_IMMD_2, n + 1UL));
    RvRingPut(r, r->vf);
    r->held = 0;
    b = r->base;
    p = r->w;
    first = r->size - p;
    if (first > n) first = n;
    for (i = 0; i < first; i++) b[p + i] = RvRingLE(w[i]);
    for (; i < n; i++) b[i - first] = RvRingLE(w[i]);
    r->w = (p + n) & (r->size - 1UL);
    return (int)n + 2;
}

/* ---- the AlBook port: a dry run's check of the addresses in the ring ---------------------------------------------- */

/* the GPU address a register write carries, into *ad; 0 for a register that carries none. The colour target, the Z
 * buffer and the texture units hold the address in 31:5 (4:0 are flags: the texture's tiling and swap); the 2D engine's
 * pitch/offsets hold it in KB in 21:0; DST_OFFSET and SRC_OFFSET whole. CRTC_OFFSET is not one: it is relative to
 * DISPLAY_BASE_ADDR (rv_main.c FlipScreenWhy) */
static int AuditAddr(UInt32 reg, UInt32 v, UInt32 *ad)
{
    if (reg == R3D_RB3D_COLOROFFSET0 || reg == R3D_ZB_DEPTHOFFSET ||
        (reg >= R3D_TX_OFFSET_0 && reg < R3D_TX_OFFSET_0 + 16UL * 4UL)) { *ad = v & ~0x1FUL; return 1; }
    if (reg == R2D_DST_PITCH_OFFSET || reg == R2D_SRC_PITCH_OFFSET) { *ad = (v & 0x3FFFFFUL) << 10; return 1; }
    if (reg == R2D_DST_OFFSET || reg == R2D_SRC_OFFSET) { *ad = v; return 1; }
    return 0;
}

static void AuditOne(RvAudit *a, UInt32 reg, UInt32 v, UInt32 ad)
{
    a->checked++;
    if (ad >= a->lo && ad <= a->hi && !(ad >= a->xlo && ad < a->xhi)) return;
    if (!a->bad) { a->badReg = reg; a->badVal = v; }
    a->bad++;
}

/* What one commit put in the ring, from index `from` up to `to`, decoded as the CP reads it (RvRingLE undone): every
 * GPU address in its PACKET0s (AuditAddr) and its 3D_LOAD_VBPNTRs (each array's address) checked against [a->lo,
 * a->hi]. An address built from a VRAM offset without S->fbBase falls below lo in the AlBook's dry run (lo 0xB8000000),
 * so a writer the port missed is named there, by its register and value. Returns the addresses checked; a packet that
 * runs past `to`, or a PACKET1 (never sent), stops the walk (a->broken: every commit is between packets) */
int RvRingAudit(const volatile UInt32 *base, UInt32 size, UInt32 from, UInt32 to, RvAudit *a)
{
    UInt32 i = from & (size - 1UL), m = size - 1UL, before = a->checked;
    a->commits++;
    while (i != (to & m)) {
        UInt32 h = RvRingLE(base[i]), type = h >> 30, len = ((h >> 16) & 0x3FFFUL) + 1UL, k;
        if (type == 2) { i = (i + 1UL) & m; continue; }                     /* PACKET2: the pad's no-op */
        if (type == 1 || len + 1UL > ((to - i) & m)) {
            if (!a->broken) a->brokenAt = i;
            a->broken++;
            break;
        }
        if (type == 0) {                                                    /* PACKET0: len registers from BASE_INDEX */
            UInt32 reg = (h & 0x1FFFUL) << 2, ad;
            for (k = 0; k < len; k++) {
                UInt32 r = (h & 0x8000UL) ? reg : reg + 4UL * k, v = RvRingLE(base[(i + 1UL + k) & m]);
                if (AuditAddr(r, v, &ad)) AuditOne(a, r, v, ad);
            }
        } else if (((h >> 8) & 0xFFUL) == CP_3D_LOAD_VBPNTR) {
            /* the body as RvSeqVbArrays writes it: the count, then per two arrays their sizes and strides, the first's
             * address and (unless it is the last) the second's */
            UInt32 n = RvRingLE(base[(i + 1UL) & m]), j, b = 1;
            for (j = 0; j < n && b < len; j += 2) {
                UInt32 v;
                b++;                                                        /* the sizes and strides */
                if (b < len) { v = RvRingLE(base[(i + 1UL + b) & m]); AuditOne(a, 0x10000UL | CP_3D_LOAD_VBPNTR, v, v); }
                b++;
                if (j + 1UL < n && b < len) {
                    v = RvRingLE(base[(i + 1UL + b) & m]);
                    AuditOne(a, 0x10000UL | CP_3D_LOAD_VBPNTR, v, v);
                    b++;
                }
            }
        }
        i = (i + 1UL + len) & m;
    }
    return (int)(a->checked - before);
}


/* ---- the CP's registers ------------------------------------------------------------------------------------------- */

/* CP_CSQ_STAT's primary pointers: AMD's 10-bit fields (Linux's r100_debugfs_cp_csq_fifo_show) */
static UInt32 CsqR(UInt32 v) { return v & 0x3FFUL; }
static UInt32 CsqW(UInt32 v) { return (v >> 10) & 0x3FFUL; }

/* Something driving the CP now (CP Test v2's CPInUse): a queue mode or override set, a ring not empty, a work bit of
 * CP_STAT, data in the CP's queue, ME_BUSY. NULL when nothing is. */
const char *RvCpInUse(const RvCpRegs *s)
{
    if (s->csqCntl >> 28) return "CP_CSQ_CNTL has a queue mode set";
    if (s->csqMode & 0xA8000000UL) return "CP_CSQ_MODE has a queue override enabled";
    if ((s->rbRptr & RB_PTR_MASK) != (s->rbWptr & RB_PTR_MASK)) return "the ring's pointers differ (work queued)";
    if (s->cpStat & CP_STAT_WORK) return "CP_STAT has a unit busy or data queued";
    if (CsqR(s->csqStat) != CsqW(s->csqStat)) return "CP_CSQ_STAT: the primary queue is not empty";
    if ((s->meCntl >> 29) & 1UL) return "CP_ME_CNTL says ME_BUSY";
    return NULL;
}

/* no unit of the CP at work and its primary queue empty (CP Test v2's clean-stop test) */
int RvCpQuiet(const RvCpRegs *s)
{
    return !(s->cpStat & CP_STAT_WORK) && CsqR(s->csqStat) == CsqW(s->csqStat);
}

/* An idle owner's leftovers, the set-up Linux's r100_restore_sanity clears before it uses the CP (CP Test v2's
 * CPLeftovers). The bring-up programs over them; NULL when there are none. */
const char *RvCpLeftovers(const RvCpRegs *s)
{
    if (s->umsk & 0xFFUL) return "SCRATCH_UMSK has scratch writeback on";
    if (!(s->rbCntl & RB_NO_UPDATE) && s->rbRptrAddr) return "read-pointer writeback set up";
    if ((s->rbRptr & RB_PTR_MASK) != 0) return "a ring left behind (both pointers at the same non-zero place)";
    if (s->rbCntl & RB_RPTR_WR_ENA) return "RB_RPTR_WR_ENA left set";
    return NULL;
}

/* The engine's own ring, its queue off, the CP at rest: what the engine leaves between frames (paused) and after its
 * stop. The ring's registers as this boot's bring-up programmed them (at gpuAddr), RB_WPTR at the last commit, no queue
 * mode, CSQ_MODE as programmed or the stop's 0, no unit of the CP at work, its primary queue empty, ME_BUSY clear, and
 * RB_RPTR anywhere inside the ring. Turning the queue off moves RB_RPTR on this chip and keeps RB_WPTR (hardware run
 * 5: after the engine's stop RB_RPTR read 0, RB_WPTR 288, the last commit); one reading cannot say whether it goes to
 * 0 or down to a block boundary, or whether the pause alone moves it, so where it stands says nothing about whose the
 * ring is. Accepting it is safe: the engine pauses only after it saw the CP at the last commit, and every restart sets
 * both pointers before the queue goes on (RvCpResume; the bring-up's RvCpProgram). Used at a frame's start (is the
 * CP as the last frame left it?) and at a bring-up (are RvCpInUse's differing pointers the engine's own stop, which
 * hardware run 5 refused?). NULL, or the first thing that differs: the CP is then judged as anyone's. */
const char *RvCpNotOurs(const RvCpRegs *s, const RvRing *g, UInt32 gpuAddr)
{
    if (!g->cntl) return "no ring was programmed this boot";
    if ((s->csqCntl >> 28) != (CSQ_PRIDIS_INDDIS >> 28)) return "CP_CSQ_CNTL has a queue mode set";
    if (s->csqMode != CSQ_MODE_LINUX && s->csqMode != 0) return "CP_CSQ_MODE is neither as programmed nor the stop's 0";
    if (s->rbBase != gpuAddr) return "CP_RB_BASE is not the ring";
    if (s->rbCntl != g->cntl) return "CP_RB_CNTL is not as programmed";
    if ((s->rbWptr & RB_PTR_MASK) != g->committed) return "CP_RB_WPTR is not the last commit";
    if ((s->rbRptr & RB_PTR_MASK) >= g->dwords) return "CP_RB_RPTR is outside the ring";
    if (s->cpStat & CP_STAT_WORK) return "CP_STAT has a unit busy or data queued";
    if (CsqR(s->csqStat) != CsqW(s->csqStat)) return "CP_CSQ_STAT: the primary queue is not empty";
    if ((s->meCntl >> 29) & 1UL) return "CP_ME_CNTL says ME_BUSY";
    return NULL;
}

/* F8: the engine's own ring with its queue ON, as a frame whose swap was queued left it: the primary queue
 * bus-mastered, CSQ_MODE as programmed, the ring's registers as this boot's bring-up programmed them (at gpuAddr),
 * RB_WPTR at the last commit and RB_RPTR inside the ring (the CP may be anywhere up to the commit, or done). Asked
 * before anyone waits for such a frame: a CP that no longer reads like this (a sleep resets it) will never reach the
 * commit, and the wait would end in a timeout that turns the engine off. NULL, or the first thing that differs. */
const char *RvCpRunsOurs(const RvCpRegs *s, const RvRing *g, UInt32 gpuAddr)
{
    if (!g->cntl) return "no ring was programmed this boot (yet a swap was queued)";
    if ((s->csqCntl >> 28) != (CSQ_PRIBM_INDDIS >> 28)) return "CP_CSQ_CNTL does not have the primary queue on";
    if (s->csqMode != CSQ_MODE_LINUX) return "CP_CSQ_MODE is no longer as programmed";
    if (s->rbBase != gpuAddr) return "CP_RB_BASE is no longer the ring";
    if (s->rbCntl != g->cntl) return "CP_RB_CNTL is no longer as programmed";
    if ((s->rbWptr & RB_PTR_MASK) != g->committed) return "CP_RB_WPTR is no longer the last commit";
    if ((s->rbRptr & RB_PTR_MASK) >= g->dwords) return "CP_RB_RPTR is now outside the ring";
    return NULL;
}

/* The MicroEngine RAM against a table (CP Test v2's UcodeDiff): words that differ (DATAH's low 8 bits and DATAL), the
 * first of them, and how many read as zero. */
int RvUcodeDiff(UInt32 got[][2], const UInt32 want[][2], int n, int *firstBad, int *zeros)
{
    int i, bad = 0;
    *firstBad = -1;
    *zeros = 0;
    for (i = 0; i < n; i++) {
        if ((got[i][0] & 0xFFUL) == 0 && got[i][1] == 0) (*zeros)++;
        if ((got[i][0] & 0xFFUL) != (want[i][0] & 0xFFUL) || got[i][1] != want[i][1]) {
            if (*firstBad < 0) *firstBad = i;
            bad++;
        }
    }
    return bad;
}

/* ---- decoders (CP Test v2's, every field named) -------------------------------------------------------------------- */

static int Add(char *o, int max, int p, const char *s)
{
    while (*s && p < max - 1) o[p++] = *s++;
    o[p] = 0;
    return p;
}

static const char *CsqModeName(UInt32 m)
{
    switch (m) {
    case 0: return "primary off, indirect off";
    case 1: return "primary PIO, indirect off";
    case 2: return "primary bus-master, indirect off";
    case 3: case 5: case 7: return "primary PIO, indirect bus-master";
    case 4: case 6: case 8: return "primary bus-master, indirect bus-master";
    case 15: return "primary PIO, indirect PIO";
    default: return "reserved";
    }
}

/* CP_CSQ_CNTL: CSQ_CNT_PRIMARY 7:0, CSQ_MODE 31:28 */
void RvDecodeCSQCntl(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "CSQ_MODE %lu (%s), CSQ_CNT_PRIMARY %lu", (unsigned long)(v >> 28), CsqModeName(v >> 28),
                  (unsigned long)(v & 0xFFUL));
    if ((v & 0x0FFFFF00UL) && p < max - 1)
        RvFmt(o + p, max - p, ", other bits 0x%08lX", (unsigned long)(v & 0x0FFFFF00UL));
}

/* CP_CSQ_MODE: INDIRECT2_START 6:0, INDIRECT1_START 14:8, then the override enables and their PIO/BM modes */
void RvDecodeCSQMode(UInt32 v, char *o, int max)
{
    RvFmt(o, max, "INDIRECT2_START %lu, INDIRECT1_START %lu (primary queue %lu dwords); overrides: primary %s %s, "
          "indirect1 %s %s, indirect2 %s %s", (unsigned long)(v & 0x7FUL), (unsigned long)((v >> 8) & 0x7FUL),
          (unsigned long)(((v >> 8) & 0x7FUL) * 8UL), (v >> 31) & 1UL ? "ENABLED" : "off", (v >> 30) & 1UL ? "BM" : "PIO",
          (v >> 29) & 1UL ? "ENABLED" : "off", (v >> 28) & 1UL ? "BM" : "PIO", (v >> 27) & 1UL ? "ENABLED" : "off",
          (v >> 26) & 1UL ? "BM" : "PIO");
}

/* CP_CSQ_STAT: primary rptr 9:0, wptr 19:10, indirect rptr 29:20 */
void RvDecodeCSQStat(UInt32 v, char *o, int max)
{
    RvFmt(o, max, "primary rptr %lu wptr %lu (%s), indirect rptr %lu", (unsigned long)CsqR(v), (unsigned long)CsqW(v),
          CsqR(v) == CsqW(v) ? "empty" : "NOT empty", (unsigned long)((v >> 20) & 0x3FFUL));
}

/* CP_STAT: one busy bit each */
void RvDecodeCPStat(UInt32 v, char *o, int max)
{
    static const struct { int bit; const char *name; } k[] = {
        { 0, "MRU" }, { 1, "MWU" }, { 2, "RSIU" }, { 3, "RCIU" }, { 9, "CSF_PRIMARY" }, { 10, "CSF_INDIRECT" },
        { 11, "CSQ_PRIMARY" }, { 12, "CSQ_INDIRECT" }, { 13, "CSI" }, { 14, "CSF_INDIRECT2" }, { 15, "CSQ_INDIRECT2" },
        { 28, "GUIDMA" }, { 29, "VIDDMA" }, { 30, "CMDSTRM" }, { 31, "CP_BUSY" } };
    int i, p = Add(o, max, 0, "busy:"), any = 0;
    for (i = 0; i < (int)(sizeof(k) / sizeof(k[0])); i++)
        if ((v >> k[i].bit) & 1UL) { p = Add(o, max, p, " "); p = Add(o, max, p, k[i].name); any = 1; }
    if (!any) p = Add(o, max, p, " nothing");
    if ((v & 0x0FFF01F0UL) && p < max - 1)
        RvFmt(o + p, max - p, "; undocumented bits 0x%08lX", (unsigned long)(v & 0x0FFF01F0UL));
}

/* AlBook run 31: SCLK_CNTL (PLL 0x0D): SCLK_SRC_SEL 2:0, DYN_STOP_LAT 14:3, then a FORCE bit per block, by X's names
 * (R300's where X has one: VAP 21, SR 25, PX 26, TX 27, US 28, SU 30). Set: that block's clock always on; clear: gated
 * while the block is idle. Bit 24 has no R300 name (X: R100's FORCE_RE). */
void RvDecodeSclk(UInt32 v, char *o, int max)
{
    static const char *const k[17] = { "DISP2", "CP", "HDP", "DISP1", "TOP", "E2", "VAP", "IDCT", "VIP", "bit24",
                                       "SR", "PX", "TX", "US", "TV_SCLK", "SU", "OV0" };
    int i, p, on = 0;
    p = RvFmt(o, max, "SCLK_SRC_SEL %lu, DYN_STOP_LAT 0x%03lX; always on:", (unsigned long)(v & SCLK_SRC_SEL_MASK),
              (unsigned long)((v & SCLK_DYN_STOP_LAT_MASK) >> 3));
    for (i = 0; i < 17; i++)
        if ((v >> (15 + i)) & 1UL) { p = Add(o, max, p, " "); p = Add(o, max, p, k[i]); on++; }
    if (!on) p = Add(o, max, p, " none");
    if ((v & SCLK_FORCE_ENGINE) == SCLK_FORCE_ENGINE) p = Add(o, max, p, " (every engine clock: radeonfb's set)");
    else if (on) p = Add(o, max, p, "; the rest gated when idle");
}

/* AlBook run 31: SCLK_CNTL2 (PLL 0x1E, R300): TCL_, GA_ and CBA_MAX_DYN_STOP_LAT 10-12, FORCE_TCL 13, FORCE_CBA 14,
 * FORCE_GA 15 (X's R300_SCLK_*); any other bit is named as a number */
void RvDecodeSclk2(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "always on: TCL %lu, CBA %lu, GA %lu; MAX_DYN_STOP_LAT: TCL %lu, GA %lu, CBA %lu",
                  (unsigned long)((v >> 13) & 1UL), (unsigned long)((v >> 14) & 1UL), (unsigned long)((v >> 15) & 1UL),
                  (unsigned long)((v >> 10) & 1UL), (unsigned long)((v >> 11) & 1UL), (unsigned long)((v >> 12) & 1UL));
    if ((v & ~(SCLK2_FORCE_ENGINE | SCLK2_MAX_DYN_STOP_LAT)) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~(SCLK2_FORCE_ENGINE | SCLK2_MAX_DYN_STOP_LAT)));
}

/* AlBook run 31: CLOCK_CNTL_INDEX: the PLL register's address 5:0, PLL_WR_EN 7, PLL_DIV_SEL 9:8 (the display's: which
 * of the pixel PLL's dividers is in use), X's radeon_reg.h names; any other bit as a number */
void RvDecodePllIndex(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "PLL 0x%02lX, PLL_WR_EN %lu, PLL_DIV_SEL %lu", (unsigned long)(v & PLL_ADDR_MASK),
                  (unsigned long)((v >> 7) & 1UL), (unsigned long)((v >> 8) & 3UL));
    if ((v & ~0x3BFUL) && p < max - 1) RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x3BFUL));
}

/* AlBook run 31: RB2D_DSTCACHE_MODE (0x3428): the two bits Linux sets at every resume, Linux r300_reg.h's names,
 * R300_DC_AUTOFLUSH_ENABLE 8 and R300_DC_DC_DISABLE_IGNORE_PE 17 (no source documents bit 17; X's and radeonfb's
 * resets set it with "FIXME"); any other bit as a number */
void RvDecodeDstCacheMode(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "DC_AUTOFLUSH_ENABLE %lu, DC_DISABLE_IGNORE_PE %lu", (unsigned long)((v >> 8) & 1UL),
                  (unsigned long)((v >> 17) & 1UL));
    if ((v & ~R2D_DSTCACHE_MODE_BITS) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~R2D_DSTCACHE_MODE_BITS));
}

/* AlBook run 32: MC_STATUS (0x150): MEM_PWRUP_COMPL_A 0 and _B 1 (X's RADEON_), _C 2 and _D 3 (R300_): each memory
 * channel's power-up done; MC_IDLE 4 (R300_), which reads 0 on the AlBook even with the engine idle (rv_regs.h), so
 * nothing waits on it; any other bit as a number */
void RvDecodeMCStatus(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "MEM_PWRUP_COMPL A %lu, B %lu, C %lu, D %lu; MC_IDLE %lu", (unsigned long)(v & 1UL),
                  (unsigned long)((v >> 1) & 1UL), (unsigned long)((v >> 2) & 1UL), (unsigned long)((v >> 3) & 1UL),
                  (unsigned long)((v >> 4) & 1UL));
    if ((v & ~(MC_MEM_PWRUP_COMPL | MC_IDLE_R300)) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~(MC_MEM_PWRUP_COMPL | MC_IDLE_R300)));
}

/* ---- iBook run 19 (2026-12-24): the registers BusLog (rv_main.c) names fields of ------------------------------------
 * Only names a source gives for this chip family: X's or Linux v6.6's radeon_reg.h (R300_ where the R300 differs), or
 * radeonfb's own constants, which its RV350 code uses (rd: include/video/radeon.h); never its REG__FIELD definitions,
 * which describe the R100 (rv_regs.h). A one-bit field is listed when set ("set: A B", or "set: none"), a wider one
 * always, with its value shifted down; a bit no field names, as a number. hosttest/regs_x.c and regs_l.c check each
 * field against X's or Linux's own definition where one has it */
typedef struct { UInt32 mask; const char *name; } RvBits;

static void Fields(UInt32 v, const RvBits *f, int n, char *o, int max)
{
    UInt32 named = 0, m;
    int i, sh, p, any = 0;
    p = Add(o, max, 0, "set:");
    for (i = 0; i < n; i++) {
        m = f[i].mask;
        named |= m;
        if ((m & (m - 1UL)) == 0 && (v & m)) { p = Add(o, max, p, " "); p = Add(o, max, p, f[i].name); any = 1; }
    }
    if (!any) p = Add(o, max, p, " none");
    for (i = 0; i < n; i++) {
        m = f[i].mask;
        if ((m & (m - 1UL)) == 0) continue;
        for (sh = 0; sh < 31 && !((m >> sh) & 1UL); sh++) ;
        if (p < max - 1) p += RvFmt(o + p, max - p, "; %s %lu", f[i].name, (unsigned long)((v & m) >> sh));
    }
    if ((v & ~named) && p < max - 1) RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~named));
}

/* BUS_CNTL (0x30): radeonfb's BUS_* constants, all 23; X and L name 7 of them the same (MASTER_DIS, BIOS_DIS_ROM =
 * DIS_ROM, RD_DISCARD_EN, RD_ABORT_EN, MSTR_DISCONNECT_EN, WRT_BURST, READ_BURST) */
static const RvBits kBusCntl[] = {
    { 0x00000001UL, "DBL_RESYNC" }, { 0x00000002UL, "MSTR_RESET" }, { 0x00000004UL, "FLUSH_BUF" },
    { 0x00000008UL, "STOP_REQ_DIS" }, { 0x00000010UL, "ROTATION_DIS" }, { 0x00000040UL, "MASTER_DIS" },
    { 0x00000080UL, "ROM_WRT_EN" }, { 0x00001000UL, "DIS_ROM" }, { 0x00002000UL, "PCI_READ_RETRY_EN" },
    { 0x00004000UL, "AGP_AD_STEPPING_EN" }, { 0x00008000UL, "PCI_WRT_RETRY_EN" }, { 0x00100000UL, "MSTR_RD_MULT" },
    { 0x00200000UL, "MSTR_RD_LINE" }, { 0x00400000UL, "SUSPEND" }, { 0x00800000UL, "LAT_16X" },
    { 0x01000000UL, "RD_DISCARD_EN" }, { 0x02000000UL, "RD_ABORT_EN" }, { 0x04000000UL, "MSTR_WS" },
    { 0x08000000UL, "PARKING_DIS" }, { 0x10000000UL, "MSTR_DISCONNECT_EN" }, { 0x20000000UL, "WRT_BURST" },
    { 0x40000000UL, "READ_BURST" }, { 0x80000000UL, "RDY_READ_DLY" } };
void RvDecodeBusCntl(UInt32 v, char *o, int max)
{
    Fields(v, kBusCntl, (int)(sizeof(kBusCntl) / sizeof(kBusCntl[0])), o, max);
}

/* BUS_CNTL1 (0x34): X's BUS_WAIT_ON_LOCK_EN 4 (the AlBook reads 0x00000010 at launch: Sleep Trace, run 31); radeonfb's
 * BUS_CNTL1_MOBILE_PLATFORM_SEL 27:26 and BUS_CNTL1_AGPCLK_VALID 31 */
static const RvBits kBusCntl1[] = {
    { 0x00000010UL, "WAIT_ON_LOCK_EN" }, { 0x80000000UL, "AGPCLK_VALID" }, { 0x0C000000UL, "MOBILE_PLATFORM_SEL" } };
void RvDecodeBusCntl1(UInt32 v, char *o, int max)
{
    Fields(v, kBusCntl1, (int)(sizeof(kBusCntl1) / sizeof(kBusCntl1[0])), o, max);
}

/* HOST_PATH_CNTL (0x130): L's RADEON_HDP_APER_CNTL 23, HP_LIN_RD_CACHE_DIS 24, HDP_SOFT_RESET 26,
 * HDP_READ_BUFFER_INVALIDATE 27 (R3xx Info 4 decodes it so) */
static const RvBits kHostPath[] = {
    { 0x00800000UL, "HDP_APER_CNTL" }, { 0x01000000UL, "HP_LIN_RD_CACHE_DIS" }, { 0x04000000UL, "HDP_SOFT_RESET" },
    { 0x08000000UL, "HDP_READ_BUFFER_INVALIDATE" } };
void RvDecodeHostPath(UInt32 v, char *o, int max)
{
    Fields(v, kHostPath, (int)(sizeof(kHostPath) / sizeof(kHostPath[0])), o, max);
}

/* MEM_CNTL (0x140): X's, L's R300_MEM_NUM_CHANNELS 1:0 (0 one 64-bit channel, 1 two, 2 four) and R300_MEM_USE_CD_CH_ONLY 2 */
static const RvBits kMemCntl[] = { { 0x00000004UL, "MEM_USE_CD_CH_ONLY" }, { 0x00000003UL, "MEM_NUM_CHANNELS" } };
void RvDecodeMemCntl(UInt32 v, char *o, int max)
{
    Fields(v, kMemCntl, (int)(sizeof(kMemCntl) / sizeof(kMemCntl[0])), o, max);
}

/* MCLK_CNTL (PLL 0x12): L's RADEON_MCLKA_SRC_SEL 2:0 (DRM's post divider: 2 halves the clock, 3 quarters it, 4 an
 * eighth); X's RADEON_FORCEON_MCLKA 16, _MCLKB 17, _YCLKA 18, _YCLKB 19, _MC 20, and bit 21, which X calls FORCEON_AIC
 * and, for the R300, DISABLE_MC_MCLKA and _MCLKB both */
static const RvBits kMclkCntl[] = {
    { 0x00010000UL, "FORCEON_MCLKA" }, { 0x00020000UL, "FORCEON_MCLKB" }, { 0x00040000UL, "FORCEON_YCLKA" },
    { 0x00080000UL, "FORCEON_YCLKB" }, { 0x00100000UL, "FORCEON_MC" }, { 0x00200000UL, "DISABLE_MC_MCLKA_B" },
    { 0x00000007UL, "MCLKA_SRC_SEL" } };
void RvDecodeMclkCntl(UInt32 v, char *o, int max)
{
    Fields(v, kMclkCntl, (int)(sizeof(kMclkCntl) / sizeof(kMclkCntl[0])), o, max);
}

/* MCLK_MISC (PLL 0x1F): X's RADEON_MC_MCLK_MAX_DYN_STOP_LAT 12, IO_MCLK_MAX_DYN_STOP_LAT 13, MC_MCLK_DYN_ENABLE 14,
 * IO_MCLK_DYN_ENABLE 15 */
static const RvBits kMclkMisc[] = {
    { 0x00001000UL, "MC_MCLK_MAX_DYN_STOP_LAT" }, { 0x00002000UL, "IO_MCLK_MAX_DYN_STOP_LAT" },
    { 0x00004000UL, "MC_MCLK_DYN_ENABLE" }, { 0x00008000UL, "IO_MCLK_DYN_ENABLE" } };
void RvDecodeMclkMisc(UInt32 v, char *o, int max)
{
    Fields(v, kMclkMisc, (int)(sizeof(kMclkMisc) / sizeof(kMclkMisc[0])), o, max);
}

/* SPLL_CNTL (PLL 0x0C): X's RADEON_SPLL_SLEEP 0, SPLL_RESET 1, SPLL_PCP 10:8, SPLL_PVG 13:11, SPLL_PDC 15:14 */
static const RvBits kSpllCntl[] = {
    { 0x00000001UL, "SPLL_SLEEP" }, { 0x00000002UL, "SPLL_RESET" }, { 0x00000700UL, "SPLL_PCP" },
    { 0x00003800UL, "SPLL_PVG" }, { 0x0000C000UL, "SPLL_PDC" } };
void RvDecodeSpllCntl(UInt32 v, char *o, int max)
{
    Fields(v, kSpllCntl, (int)(sizeof(kSpllCntl) / sizeof(kSpllCntl[0])), o, max);
}

/* M_SPLL_REF_FB_DIV (PLL 0x0A): X's, L's M_SPLL_REF_DIV 7:0, MPLL_FB_DIV 15:8, SPLL_FB_DIV 23:16; and, given the
 * reference clock (refKHz: the GPU node's ATY,RefCLK; 0: not known) and the post dividers' selects (SCLK_CNTL 2:0,
 * MCLK_CNTL 2:0), the engine's and memory's clocks as DRM's radeon_legacy_get_engine_clock and _memory_clock compute
 * them, which R3xx Info 4 matched to the firmware's ATY,SCLK and ATY,MCLK on the iBook (run 10: 209250 and 183375 kHz,
 * against 210000 and 183000) */
void RvDecodeSpllRefFb(UInt32 v, UInt32 refKHz, UInt32 sclkSel, UInt32 mclkSel, char *o, int max)
{
    UInt32 rd = v & SPLL_REF_DIV_MASK, mfb = (v >> MPLL_FB_DIV_SHIFT) & 0xFFUL, sfb = (v >> SPLL_FB_DIV_SHIFT) & 0xFFUL;
    UInt32 s, m;
    int p = RvFmt(o, max, "M_SPLL_REF_DIV %lu, MPLL_FB_DIV %lu, SPLL_FB_DIV %lu", (unsigned long)rd, (unsigned long)mfb,
                  (unsigned long)sfb);
    if ((v & 0xFF000000UL) && p < max - 1)
        p += RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & 0xFF000000UL));
    if (!rd || !refKHz) {
        if (p < max - 1) RvFmt(o + p, max - p, "; clocks not computed (%s)", !rd ? "M_SPLL_REF_DIV 0" : "no ATY,RefCLK");
        return;
    }
    s = 2UL * refKHz * sfb / rd;
    m = 2UL * refKHz * mfb / rd;
    sclkSel &= 7UL;
    mclkSel &= 7UL;
    s >>= sclkSel == 2 ? 1 : sclkSel == 3 ? 2 : sclkSel == 4 ? 3 : 0;
    m >>= mclkSel == 2 ? 1 : mclkSel == 3 ? 2 : mclkSel == 4 ? 3 : 0;
    if (p < max - 1)
        RvFmt(o + p, max - p, "; engine clock %lu kHz (SCLK_SRC_SEL %lu), memory clock %lu kHz (MCLKA_SRC_SEL %lu), at "
              "ATY,RefCLK %lu kHz", (unsigned long)s, (unsigned long)sclkSel, (unsigned long)m, (unsigned long)mclkSel,
              (unsigned long)refKHz);
}

/* AlBook run 32: DST_PIPE_CONFIG (0x170C): PIPE_AUTO_CONFIG 31 (X's R300_), which the old DRM's radeon_init_pipes sets
 * at every engine reset; any other bit as a number */
void RvDecodePipeConfig(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "PIPE_AUTO_CONFIG %lu", (unsigned long)((v >> 31) & 1UL));
    if ((v & ~R2D_PIPE_AUTO_CONFIG) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~R2D_PIPE_AUTO_CONFIG));
}

/* AlBook run 32: ISYNC_CNTL (0x1724; X's CACHE_CNTL), bits 5:0 by the old DRM's names (v2.6.30 radeon_drv.h
 * RADEON_ISYNC_*: no reference here holds them, rv_regs.h), and whether it reads as radeon_cp_init_ring_buffer
 * leaves it (0x33); any other bit as a number */
void RvDecodeISync(UInt32 v, char *o, int max)
{
    static const char *const k[6] = { "ANY2D_IDLE3D", "ANY3D_IDLE2D", "TRIG2D_IDLE3D", "TRIG3D_IDLE2D", "WAIT_IDLEGUI",
                                      "CPSCRATCH_IDLEGUI" };
    int i, p, on = 0;
    p = RvFmt(o, max, "set:");
    for (i = 0; i < 6; i++)
        if ((v >> i) & 1UL) { p = Add(o, max, p, " "); p = Add(o, max, p, k[i]); on++; }
    if (!on) p = Add(o, max, p, " none");
    p = Add(o, max, p, v == R2D_ISYNC_LINUX ? " (as the old DRM's ring init leaves it)" :
                       " (the old DRM's ring init leaves 0x00000033)");
    if ((v & ~0x3FUL) && p < max - 1) RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x3FUL));
}

/* AlBook run 32's review (2026-12-15): the re-init's table registers that say a state, decoded where each read of the
 * table logs them (never a status register as a bare number). DSTCACHE_CTLSTAT (0x1714) and
 * RB2D_DSTCACHE_CTLSTAT (0x342C), by X's names: RADEON_RB2D_DC_FLUSH 1:0, _DC_FREE 3:2, _DC_BUSY 31 (its R300_ names
 * for 0x1714 are the same bits); any other bit as a number */
void RvDecodeDC2D(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "DC_FLUSH %lu, DC_FREE %lu, DC_BUSY %lu", (unsigned long)(v & 3UL),
                  (unsigned long)((v >> 2) & 3UL), (unsigned long)((v >> 31) & 1UL));
    if ((v & ~0x8000000FUL) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x8000000FUL));
}

/* RB3D_DSTCACHE_CTLSTAT (0x4E4C): DC_FLUSH 1:0, DC_FREE 3:2, DC_FINISH 4 (AMD's R3xx 3D register reference; Mesa's
 * R300_RB3D_DSTCACHE_CTLSTAT_*); neither documents a busy bit; any other bit as a number */
void RvDecodeDC3D(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "DC_FLUSH %lu, DC_FREE %lu, DC_FINISH %lu", (unsigned long)(v & 3UL),
                  (unsigned long)((v >> 2) & 3UL), (unsigned long)((v >> 4) & 1UL));
    if ((v & ~0x1FUL) && p < max - 1) RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x1FUL));
}

/* ZB_ZCACHE_CTLSTAT (0x4F18): ZC_FLUSH 0, ZC_FREE 1, ZC_BUSY 31 (Mesa's R300_ZB_ZCACHE_CTLSTAT_*; AMD's reference
 * calls bit 31 unused); any other bit as a number */
void RvDecodeZC(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "ZC_FLUSH %lu, ZC_FREE %lu, ZC_BUSY %lu", (unsigned long)(v & 1UL),
                  (unsigned long)((v >> 1) & 1UL), (unsigned long)((v >> 31) & 1UL));
    if ((v & ~0x80000003UL) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x80000003UL));
}

/* VAP_CNTL_STATUS (0x2140): VC_SWAP 1:0, TCL_BYPASS 8, and the read-only busy bits by Mesa's R300_VAP_*_BUSY names:
 * PVS 11, VS 24, RCP 25, VTE 26, MUI 27, VC 28, VF 29, REGPIPE 30, VAP 31; any other bit as a number */
void RvDecodeVapStatus(UInt32 v, char *o, int max)
{
    static const struct { int bit; const char *name; } k[] = { { 11, "PVS" }, { 24, "VS" }, { 25, "RCP" },
        { 26, "VTE" }, { 27, "MUI" }, { 28, "VC" }, { 29, "VF" }, { 30, "REGPIPE" }, { 31, "VAP" } };
    int i, p, on = 0;
    p = RvFmt(o, max, "VC_SWAP %lu, TCL_BYPASS %lu; busy:", (unsigned long)(v & 3UL), (unsigned long)((v >> 8) & 1UL));
    for (i = 0; i < (int)(sizeof(k) / sizeof(k[0])); i++)
        if ((v >> k[i].bit) & 1UL) { p = Add(o, max, p, " "); p = Add(o, max, p, k[i].name); on++; }
    if (!on) p = Add(o, max, p, " none");
    if ((v & ~0xFF000903UL) && p < max - 1)
        RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0xFF000903UL));
}

/* VAP_PVS_VECTOR_INDX_REG (0x2200): OCTWORD_OFFSET 10:0, "Octword offset to begin writing" (AMD's R3xx 3D register
 * reference; Mesa names no field); any other bit as a number */
void RvDecodePvsIndex(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "OCTWORD_OFFSET %lu", (unsigned long)(v & 0x7FFUL));
    if ((v & ~0x7FFUL) && p < max - 1) RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x7FFUL));
}

/* ZB_HIZ_WRINDEX (0x4F48) and ZB_HIZ_RDINDEX (0x4F50): the HiZ RAM's index, 16:2 (AMD's reference: each access of
 * ZB_HIZ_DWORD moves it on; Mesa names no field); any other bit as a number */
void RvDecodeHizIndex(UInt32 v, char *o, int max)
{
    int p = RvFmt(o, max, "index %lu", (unsigned long)R3D_ZB_HIZ_INDEX(v));
    if ((v & ~0x1FFFCUL) && p < max - 1) RvFmt(o + p, max - p, "; other bits 0x%08lX", (unsigned long)(v & ~0x1FFFCUL));
}

/* CP_ME_CNTL: ME_STAT 15:0 (as ME_STATMUX 20:16 selects), ME_BUSY 29, ME_MODE 30 (1 free-running), ME_STEP 31 */
void RvDecodeMECntl(UInt32 v, char *o, int max)
{
    RvFmt(o, max, "ME_STAT 0x%04lX (mux %lu), ME_BUSY %lu, ME_MODE %lu (%s)", (unsigned long)(v & 0xFFFFUL),
          (unsigned long)((v >> 16) & 0x1FUL), (unsigned long)((v >> 29) & 1UL), (unsigned long)((v >> 30) & 1UL),
          (v >> 30) & 1UL ? "free-running" : "single-step");
}

/* CP_RB_CNTL: RB_BUFSZ 5:0, RB_BLKSZ 13:8, BUF_SWAP 17:16, MAX_FETCH 19:18, RB_NO_UPDATE 27, RB_RPTR_WR_ENA 31 */
void RvDecodeRBCntl(UInt32 v, char *o, int max)
{
    static const char *const swap[4] = { "none", "16-bit", "32-bit", "half-dword" };
    RvFmt(o, max, "RB_BUFSZ %lu (%lu dwords), RB_BLKSZ %lu, BUF_SWAP %s, MAX_FETCH %lu (%lu bytes), RB_NO_UPDATE %lu, "
          "RB_RPTR_WR_ENA %lu", (unsigned long)(v & 0x3FUL), (unsigned long)RvRingDwords(v & 0x3FUL),
          (unsigned long)((v >> 8) & 0x3FUL), swap[(v >> 16) & 3UL], (unsigned long)((v >> 18) & 3UL),
          (unsigned long)(32UL << ((v >> 18) & 3UL)), (unsigned long)((v >> 27) & 1UL), (unsigned long)((v >> 31) & 1UL));
}
