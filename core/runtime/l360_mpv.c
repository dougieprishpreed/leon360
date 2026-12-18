/* leon360: the movie decoder's macroblock output in integers (l360_mpv.h). */
#include "l360_mpv.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void re4_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

static int gMode = -1;
static unsigned gCompared, gDiffer, gReported;

int l360_mpv_mode(void)
{
    if (gMode < 0) {
        const char* use = getenv("L360_MPV");
        const char* verify = getenv("L360_MPV_VERIFY");
        gMode = verify && *verify == '1' ? 2 : use && *use == '0' ? 0 : 1;
        re4_log("movie: the macroblocks made by %s",
                gMode == 0   ? "CRI's paired-single kernels (L360_MPV=0)"
                : gMode == 1 ? "leon360's integer kernels"
                             : "both kernels, compared (L360_MPV_VERIFY=1)");
    }
    return gMode;
}

/* block b's first pixel and its row pitch */
static inline unsigned char* blockAt(const L360MpvOut* o, int b, unsigned* pitch)
{
    const unsigned char* e = o->table + (unsigned) b * o->entryBytes;
    unsigned char* d;
    memcpy(&d, e, sizeof d);
    memcpy(pitch, e + o->pitchAt, sizeof *pitch);
    return d;
}

/* CRI's dcbz before each row of a block whose first pixel starts a cache line (re4_cri_port.h: 32 bytes) */
static inline void lineClear(unsigned char* p)
{
    memset((void*) ((uintptr_t) p & ~(uintptr_t) 31), 0, 32);
}

static inline unsigned char clampU8(int v)
{
    return (unsigned char) (v < 0 ? 0 : v > 255 ? 255 : v);
}

void l360_mpv_one(const L360MpvOut* o, const unsigned char* pred, const short* res, int cbp)
{
    unsigned coded = (unsigned) cbp;
    for (int b = 0; b < 6; b++, coded <<= 1, pred += 64, res += 64) {
        unsigned pitch;
        unsigned char* d = blockAt(o, b, &pitch);
        const int aligned = ((uintptr_t) d & 31) == 0;
        if (!(coded & 0x80000000u)) {
            const unsigned step = pitch & ~7u;  /* (as CRI's copy: the pitch in whole doublewords) */
            for (int r = 0; r < 8; r++, d += step) {
                if (aligned) {
                    lineClear(d);
                }
                memcpy(d, pred + 8 * r, 8);
            }
            continue;
        }
        for (int r = 0; r < 8; r++, d += pitch) {
            if (aligned) {
                lineClear(d);
            }
            const unsigned char* p = pred + 8 * r;
            const short* q = res + 8 * r;
            for (int i = 0; i < 8; i++) {
                d[i] = clampU8(p[i] + q[i]);
            }
        }
    }
}

void l360_mpv_bi(const L360MpvOut* o, const unsigned char* pred1, const unsigned char* pred2, const short* res,
                 int cbp)
{
    unsigned coded = (unsigned) cbp;
    for (int b = 0; b < 6; b++, coded <<= 1, pred1 += 64, pred2 += 64, res += 64) {
        unsigned pitch;
        unsigned char* d = blockAt(o, b, &pitch);
        const int aligned = ((uintptr_t) d & 31) == 0;
        const int withRes = (coded & 0x80000000u) != 0;
        for (int r = 0; r < 8; r++, d += pitch) {
            if (aligned) {
                lineClear(d);
            }
            const unsigned char* p = pred1 + 8 * r;
            const unsigned char* q = pred2 + 8 * r;
            if (!withRes) {
                for (int i = 0; i < 8; i++) {
                    d[i] = (unsigned char) ((p[i] + q[i] + 1) >> 1);
                }
                continue;
            }
            /* CRI: (p + q + 1 + 2 x residual) x 0.5, clamped and truncated */
            const short* s = res + 8 * r;
            for (int i = 0; i < 8; i++) {
                const int v = p[i] + q[i] + 1 + 2 * s[i];
                d[i] = v < 0 ? 0 : clampU8(v >> 1);
            }
        }
    }
}

void l360_mpv_intra(const L360MpvOut* o, const short* blk)
{
    for (int b = 0; b < 6; b++, blk += 64) {
        unsigned pitch;
        unsigned char* d = blockAt(o, b, &pitch);
        const int aligned = ((uintptr_t) d & 31) == 0;
        for (int r = 0; r < 8; r++, d += pitch) {
            if (aligned) {
                lineClear(d);
            }
            const short* s = blk + 8 * r;
            for (int i = 0; i < 8; i++) {
                d[i] = clampU8(s[i]);
            }
        }
    }
}

void l360_mpv_save(const L360MpvOut* o, L360MpvSaved* s)
{
    for (int b = 0; b < 6; b++) {
        unsigned pitch;
        const unsigned char* d = blockAt(o, b, &pitch);
        for (int r = 0; r < 8; r++) {
            memcpy(s->rows[b][r], d + r * pitch, 32);
        }
    }
}

void l360_mpv_restore(const L360MpvOut* o, const L360MpvSaved* s)
{
    for (int b = 0; b < 6; b++) {
        unsigned pitch;
        unsigned char* d = blockAt(o, b, &pitch);
        for (int r = 0; r < 8; r++) {
            memcpy(d + r * pitch, s->rows[b][r], 32);
        }
    }
}

/* l360_idct.h: the IDCT's blocks compared (L360_MPV_VERIFY=1) */
void l360_idct_verified(unsigned differ)
{
    static unsigned blocks, values, reported;
    blocks++;
    values += differ;
    if (differ && reported < 8) {
        reported++;
        re4_log("movie: verify: an IDCT block differs in %u of its 64 values", differ);
    }
    if (blocks % 100000 == 0) {
        re4_log("movie: verify: %u IDCT blocks compared, %u values differ", blocks, values);
    }
}

void l360_mpv_compare(const L360MpvOut* o, const L360MpvSaved* fast, const char* what)
{
    unsigned bytes = 0;
    for (int b = 0; b < 6; b++) {
        unsigned pitch;
        const unsigned char* d = blockAt(o, b, &pitch);
        for (int r = 0; r < 8; r++) {
            for (int i = 0; i < 32; i++) {
                if (d[r * pitch + i] == fast->rows[b][r][i]) {
                    continue;
                }
                if (bytes++ == 0 && gReported < 8) {
                    gReported++;
                    re4_log("movie: verify: %s macroblock differs: block %d row %d byte %d: CRI %u, leon360 %u", what,
                            b, r, i, d[r * pitch + i], fast->rows[b][r][i]);
                }
            }
        }
    }
    gCompared++;
    gDiffer += bytes ? 1 : 0;
    if (gCompared % 20000 == 0) {
        re4_log("movie: verify: %u macroblocks compared, %u differ", gCompared, gDiffer);
    }
}
