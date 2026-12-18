/* leon360: the movie decoder's macroblock output in integers (core/runtime/l360_mpv.c).
 *
 * The GameCube's Sofdec (src/lib/mpv_umc.c) makes each macroblock's pixels with the Gekko's paired singles: the
 * prediction's bytes and the residual's 16-bit values loaded through quantised loads, added as floats and stored
 * through a quantised store that clamps to 0..255. On the Gekko the conversions are free. In the port every one is a
 * call to re4_psq_l / re4_psq_st (re4_cri_port.h), and on the Xenon each conversion between an integer and a float
 * goes through memory (a load-hit-store). Boot test 8 played the opening movie at 13 frames a second; on the test
 * host the two helpers were 53 % of the game thread's instructions in the movie.
 *
 * The sums are whole numbers, so integers give the same bytes: tools/prepare.py renames CRI's three kernels
 * (..._cri) and puts wrappers in their place that call these. L360_MPV=0 keeps CRI's; L360_MPV_VERIFY=1 runs both
 * for every macroblock and compares the bytes (the test host). The 32-byte cache-line clears of the originals
 * (dcbz, re4_cri_port.h) are made here too, so the bytes around a block match as well. */
#ifndef L360_MPV_H
#define L360_MPV_H

#ifdef __cplusplus
extern "C" {
#endif

/* the macroblock's six output blocks: `table` holds six entries of `entryBytes` (MPVCMC_REF), each a pointer to the
 * block's first pixel and, at `pitchAt`, the row pitch */
typedef struct {
    const unsigned char* table;
    unsigned entryBytes;
    unsigned pitchAt;
} L360MpvOut;

/* 0: CRI's kernels; 1: leon360's (the default); 2: both, compared */
int l360_mpv_mode(void);
/* one prediction (mpvumc_OneMakeMb): a coded block (cbp's bits from bit 31) = prediction + residual, clamped; an
 * uncoded one = the prediction */
void l360_mpv_one(const L360MpvOut* out, const unsigned char* pred, const short* res, int cbp);
/* two predictions (mpvumc_BiMakeMb): (forward + backward + 1) / 2, + the residual for a coded block, clamped */
void l360_mpv_bi(const L360MpvOut* out, const unsigned char* pred1, const unsigned char* pred2, const short* res,
                 int cbp);
/* an intra macroblock (mpvumc_OutputIntra6blk): the six blocks' 16-bit values, clamped */
void l360_mpv_intra(const L360MpvOut* out, const short* blk);

/* L360_MPV_VERIFY: the six blocks' rows (32 bytes from each row's first pixel) kept, put back and compared */
typedef struct {
    unsigned char rows[6][8][32];
} L360MpvSaved;
void l360_mpv_save(const L360MpvOut* out, L360MpvSaved* s);
void l360_mpv_restore(const L360MpvOut* out, const L360MpvSaved* s);
void l360_mpv_compare(const L360MpvOut* out, const L360MpvSaved* fast, const char* what);

#ifdef __cplusplus
}
#endif

#endif
