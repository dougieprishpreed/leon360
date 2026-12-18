/* leon360: the movie IDCT's 16-bit results without a memory stall each (tools/prepare.py, src/lib/dct_fsri.c).
 *
 * Sofdec's IDCT (DCT_FsriTransCore) ends each column pass with quantised stores of float pairs to 16-bit values
 * (GQR 7). On the Gekko that is one instruction. In the port it is a conversion per value, and on the Xenon a float
 * reaches an integer register only through memory: the value is stored and loaded back at once, a load-hit-store,
 * 64 for each 8x8 block. Here each value is converted where it is (fctiwz) and stored as a 32-bit integer (stfiwx) to a
 * block of 64; after the block one pass reads them, long after their stores, and narrows them to 16 bits with CRI's
 * clamp. The truncation and the clamp are the store's, so the results are the same; L360_MPV_VERIFY=1 compares them.
 * Included by dct_fsri.c alone, after re4_cri_port.h (forced into every CRI unit). */
#ifndef L360_IDCT_H
#define L360_IDCT_H

#include "l360_mpv.h"

/* 0: CRI's stores; 1: leon360's; 2: both, compared. CRI's when GQR 7 isn't the plain 16-bit store it sets
 * (DCT_FsriSetGqr: type 7, scale 0). */
static inline int l360_idct_mode(unsigned int gqr)
{
    return (gqr & 0xFFFFu) == 7u ? l360_mpv_mode() : 0;
}

static inline __attribute__((always_inline)) void l360_idct_put(const re4_ps* f, int* s)
{
#if defined(__powerpc__) || defined(__PPC__)
    double t0, t1;
    __asm__("fctiwz %0,%1" : "=f"(t0) : "f"(f->ps0));
    __asm__("fctiwz %0,%1" : "=f"(t1) : "f"(f->ps1));
    __asm__("stfiwx %1,%y0" : "=Z"(s[0]) : "f"(t0));
    __asm__("stfiwx %1,%y0" : "=Z"(s[1]) : "f"(t1));
#else
    float v0 = f->ps0 < -32768.0f ? -32768.0f : f->ps0 > 32767.0f ? 32767.0f : f->ps0;
    float v1 = f->ps1 < -32768.0f ? -32768.0f : f->ps1 > 32767.0f ? 32767.0f : f->ps1;
    s[0] = (int) v0;
    s[1] = (int) v1;
#endif
}

void l360_idct_verified(unsigned int differ);

/* the block's 64 values to 16 bits, in the order the column pass stored them (the last stored read last) */
static inline void l360_idct_flush(const int* s, short* o, int mode)
{
    unsigned int differ = 0;
    for (int c = 0; c < 8; c += 2) {
        for (int r = 0; r < 64; r += 8) {
            for (int j = 0; j < 2; j++) {
                const int v = s[r + c + j];
                const short w = (short) (v < -32768 ? -32768 : v > 32767 ? 32767 : v);
                if (mode == 1) {
                    o[r + c + j] = w;
                } else {
                    differ += o[r + c + j] != w;
                }
            }
        }
    }
    if (mode != 1) {
        l360_idct_verified(differ);
    }
}

/* one quantised pair store of the column pass: dst and o are the asm's addresses (Uint32) */
#define L360_IDCT_ST(ps, dst, o, stage, mode)                                                                          \
    do {                                                                                                               \
        if (mode) {                                                                                                    \
            l360_idct_put((ps), (stage) + (((dst) - (o)) >> 1));                                                       \
        }                                                                                                              \
        if ((mode) != 1) {                                                                                             \
            re4_psq_st((ps), (void*) (dst), 0, re4_cri_gqr[7]);                                                        \
        }                                                                                                              \
    } while (0)

#endif
