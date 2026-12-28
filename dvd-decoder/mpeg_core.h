/* mpeg_core.h -- the ATI IDCT stand-in's picture reconstruction: inverse scan, IDCT and motion compensation for the
 * macroblocks Apple's "DVD Navigation Manager ATI" sends to "ATI IDCT". Written 2026-12-18.
 *
 * Portable C99, no OS calls: the same file builds into the OS 9 library (Retro68) and the host tests (clang). Nothing
 * here allocates, waits or touches the File Manager, so the library may call it at any execution level (the gadget's
 * per-picture calls arrive at hardware interrupt level). Its working storage is in McDecoder, not on the stack.
 *
 * What the gadget hands over, measured by ATI IDCT Probe 0.1d1/0.1d2 (QEMU and AlBook run 44) and read in ATI's own
 * ATI IDCT 3.0.2 (2026-12-18):
 *   coefficients  per macroblock 6 blocks (4 Y, then Cb, Cr), each a run of 16-byte packets and a 0 word; a packet is
 *                 the word 0x01000000, 4 run bytes (coefficient k's run at [3-k]) and 4 levels as little-endian int16
 *                 (coefficient k's at +10-2k, counted after the marker). Runs are in scan order (StartList's last
 *                 argument: 0 zig-zag, 1 alternate); the last packet is padded with run 63, whose level slots hold
 *                 a stale copy of a level (the probe's dumps: "0:-640 63:-640 63:-640 63:-640"), not 0. Levels are
 *                 dequantized.
 *                 An intra block's DC arrives less 1024, so an intra block is IDCT + 128.
 *   vectors       half pels; luma at (2x + mv.x, 2y + mv.y); chroma at mv / 2 rounded toward zero (ATI: srawi +
 *                 addze). A frame picture's FIELD vectors arrive with y in frame units; ATI halves y in place (srawi,
 *                 then stw back into the gadget's storage) and predicts each field from field half pels y + mv.y.
 *   field select  sel[field * 2 + direction]: field 0 the macroblock's top lines, 1 its bottom lines; direction 0
 *                 forward (StartList's 4th argument, ATI's surface 6), 1 backward (the 5th, ATI's surface 0).
 *   dct_type      the macroblock call's r6: nonzero, the 4 luma blocks are fields (blocks 0-1 top, 2-3 bottom).
 * Field pictures (MListField*, StartList structure 1 or 2) are NOT reconstructed here yet: no disc so far has had one
 * (run 44: 1,618 pictures, all frames), and none can be encoded here to test against. They are counted. */
#ifndef MPEG_CORE_H
#define MPEG_CORE_H

#include <stdint.h>

/* The four picture stores: big enough for PAL (720 x 576). Luma, then Cb, then Cr, each plane packed. */
#define MC_W            720
#define MC_H            576
#define MC_CW           (MC_W / 2)
#define MC_CH           (MC_H / 2)
#define MC_YSIZE        ((uint32_t)MC_W * MC_H)
#define MC_CSIZE        ((uint32_t)MC_CW * MC_CH)
#define MC_STORE_BYTES  (MC_YSIZE + 2 * MC_CSIZE)          /* 622,080 */
#define MC_NSTORES      4

/* a macroblock's kind: which of the gadget's calls brought it */
enum {
    MC_FRAME_INTRA = 0,         /* MListFrameIntra */
    MC_FRAME_FRAME,             /* MListFrameOneWayFrameMotion, MListFrameTwoWayFrameMotion */
    MC_FRAME_FIELD,             /* MListFrameOneWayFieldMotion, MListFrameTwoWayFieldMotion */
    MC_FIELD_PICTURE            /* any MListField* call: counted, not reconstructed */
};

typedef struct McMB {
    int kind;
    int x, y;                   /* the macroblock's luma position in pixels, as the gadget passes it (r4, r5) */
    int dctField;               /* dct_type (r6) */
    int dirs;                   /* 1 forward, 2 backward, 3 both */
    int mv[2][2][2];            /* [r][s][t]: r 0 frame vector or top field, 1 bottom field; s 0 forward, 1 backward;
                                   t 0 x, 1 y; half pels (a field vector's y already halved to field half pels) */
    int sel[2][2];              /* [r][s]: the reference field (0 top, 1 bottom) a field prediction reads */
} McMB;

typedef struct McStats {
    uint32_t pictures, mbs, intra, fieldMBs, blocksCoded, blocksEmpty;
    uint32_t parseErrors;       /* a macroblock whose coefficients did not parse: left as it was */
    uint32_t lengthMismatch;    /* the 6 blocks did not end where MListBlockEnd said */
    uint32_t posOver;           /* a run that is not padding (63) going past position 63 */
    uint32_t refMissing;        /* a prediction from a store StartList gave as none (-1) or out of range */
    uint32_t clamps;            /* a reference block outside the picture, moved inside: never, for a valid stream */
    uint32_t parityEven, parityOdd;   /* coded blocks whose levels sum even / odd: has the gadget done mismatch control? */
} McStats;

typedef struct McDecoder {
    uint8_t *y[MC_NSTORES], *cb[MC_NSTORES], *cr[MC_NSTORES];
    int structure, type, dest, fwd, bwd, altScan;       /* StartList's arguments */
    int width, height;          /* the picture: bounds for the reference reads (720 x 480 until told otherwise) */
    McStats st;
    /* working storage: here rather than on an interrupt-level stack */
    int16_t blk[6][64];
    int32_t tmp[64];
    uint8_t pred[384];          /* Y 16 x 16, Cb 8 x 8, Cr 8 x 8 */
} McDecoder;

/* mem: MC_NSTORES * MC_STORE_BYTES bytes, which stay the caller's */
void McInit(McDecoder *d, uint8_t *mem);
void McSetSize(McDecoder *d, int width, int height);
void McClearStore(McDecoder *d, int s);                 /* black: Y 16, Cb Cr 128 */
void McStartPicture(McDecoder *d, int structure, int type, int dest, int fwd, int bwd, int altScan);
/* One macroblock: coef .. end are its 6 blocks as the gadget wrote them. 0 done, 1 not reconstructed (a field picture
 * or no destination), -1 the coefficients did not parse. */
int McMacroblock(McDecoder *d, const McMB *mb, const uint8_t *coef, const uint8_t *end);

/* The 8x8 inverse DCT in place, output clamped to -256..255 (IEEE 1180-1990 accurate; host/test_idct.c checks it).
 * tmp: 64 words of scratch. */
void McIdct(int16_t *blk, int32_t *tmp);

/* CRC-32 (IEEE 802.3, as zlib's crc32) of a store's three planes over width x height: the host replay checks the
 * library's pictures against its own with it */
uint32_t McCrcStore(const McDecoder *d, int s, int width, int height);

#endif
