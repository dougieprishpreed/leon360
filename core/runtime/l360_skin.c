/* leon360: the CPU skinning loops (CalcSk1_x, CalcSk1_x2 in src/game/trans.cpp) without a memory stall per value.
 *
 * On the GameCube these loops are paired-single assembly: a quantised load dequantises the vertex's s16 (or s8)
 * components, three multiply-adds per row apply its palette matrix, and a quantised store clamps and truncates the
 * result back to s16 (s8). CubeEvil4's C version (Sk1Loop) converts each component on its own: an integer to a float,
 * and the result back. On the Xenon both conversions go through memory, a value stored and loaded back at once: six
 * load-hit-stores a vertex, the most of any game function in the first area (the host profile of boot test 10's
 * build: some 23,000 skinned vertices and 136,000 stalls a frame).
 *
 * Here a block of 32 vertices goes through three passes. The integers become the float bits of 12582912 + value
 * (0x4B400000 + value, exact for |value| < 2^22) by integer stores; the floats are read back long after, and the
 * products truncated where they are (fctiwz) into a block of integers (stfiwx); the last pass narrows those with the
 * store's clamp. The arithmetic is Sk1Loop's, so the bytes are the same; tools/prepare.py puts this in its place and
 * keeps the original (L360_SKIN=0: CubeEvil4's, 2: both, compared: "skin: verify" lines). A not-a-number result,
 * which the original stores as 0, comes out as the type's lowest value here. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

void re4_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

enum { kSkinBlock = 32 };

static inline __attribute__((always_inline)) void l360_skin_trunc(float f, int32_t* s)
{
#if defined(__powerpc__) || defined(__PPC__)
    double t;
    __asm__("fctiwz %0,%1" : "=f"(t) : "f"(f));
    __asm__("stfiwx %1,%y0" : "=Z"(*s) : "f"(t));
#else
    *s = f != f ? 0 : f < -2147483648.0f ? INT32_MIN : f >= 2147483648.0f ? INT32_MAX : (int32_t) f;
#endif
}

/* `n` vertices from `src` (s16 x, y, z, matrix index; or s8 x, y, z, u8 index when `bytes`) into `dst` (s16 or s8
 * x, y, z): palette matrix `index` (12 floats from `palette`) times the input * `ld`, times `st`, clamped and
 * truncated. A vertex whose index is `matrices` or more is left out (its output untouched). Returns those left out. */
unsigned l360_skin(void* dst, const void* src, unsigned n, int bytes, float ld, float st, const float* palette,
                   unsigned matrices)
{
    uint32_t bits[kSkinBlock * 3];
    uint32_t index[kSkinBlock];
    int32_t out[kSkinBlock * 3];
    const int32_t lo = bytes ? -128 : -32768, hi = bytes ? 127 : 32767;
    unsigned skipped = 0;
    for (unsigned base = 0; base < n; base += kSkinBlock) {
        const unsigned m = n - base < kSkinBlock ? n - base : kSkinBlock;
        if (bytes) {
            const int8_t* in = (const int8_t*) src + (size_t) base * 4;
            for (unsigned i = 0; i < m; i++, in += 4) {
                bits[3 * i] = 0x4B400000u + (uint32_t) (int32_t) in[0];
                bits[3 * i + 1] = 0x4B400000u + (uint32_t) (int32_t) in[1];
                bits[3 * i + 2] = 0x4B400000u + (uint32_t) (int32_t) in[2];
                index[i] = (uint8_t) in[3];
            }
        } else {
            const int16_t* in = (const int16_t*) src + (size_t) base * 4;
            for (unsigned i = 0; i < m; i++, in += 4) {
                bits[3 * i] = 0x4B400000u + (uint32_t) (int32_t) in[0];
                bits[3 * i + 1] = 0x4B400000u + (uint32_t) (int32_t) in[1];
                bits[3 * i + 2] = 0x4B400000u + (uint32_t) (int32_t) in[2];
                index[i] = (uint32_t) (int32_t) in[3];
            }
        }
        const float* f = (const float*) bits;
        for (unsigned i = 0; i < m; i++) {
            const uint32_t k = index[i];
            if (k >= matrices) {
                continue;
            }
            const float* x = palette + (size_t) k * 12;
            const float v0 = (f[3 * i] - 12582912.0f) * ld;
            const float v1 = (f[3 * i + 1] - 12582912.0f) * ld;
            const float v2 = (f[3 * i + 2] - 12582912.0f) * ld;
            for (unsigned c = 0; c < 3; c++) {
                const float r = fmaf(x[6 + c], v2, fmaf(x[3 + c], v1, fmaf(x[c], v0, x[9 + c])));
                l360_skin_trunc(r * st, &out[3 * i + c]);
            }
        }
        for (unsigned i = 0; i < m; i++) {
            if (index[i] >= matrices) {
                skipped++;
                continue;
            }
            for (unsigned c = 0; c < 3; c++) {
                int32_t v = out[3 * i + c];
                v = v < lo ? lo : v > hi ? hi : v;
                if (bytes) {
                    ((int8_t*) dst)[(size_t) (base + i) * 3 + c] = (int8_t) v;
                } else {
                    ((int16_t*) dst)[(size_t) (base + i) * 3 + c] = (int16_t) v;
                }
            }
        }
    }
    return skipped;
}

/* L360_SKIN: 0 CubeEvil4's loop, 1 (default) this one, 2 both, compared */
int l360_skin_mode(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char* v = getenv("L360_SKIN");
        mode = v && (*v == '0' || *v == '2') ? *v - '0' : 1;
        re4_log("skin: %s", mode == 0   ? "the skinning loops as CubeEvil4 has them (L360_SKIN=0)"
                            : mode == 1 ? "the skinning loops' conversions batched (core/runtime/l360_skin.c)"
                                        : "both skinning loops, their bytes compared (L360_SKIN=2)");
    }
    return mode;
}

void l360_skin_verified(unsigned vertices, unsigned differ)
{
    static unsigned long long total, bad;
    const unsigned long long before = total;
    total += vertices;
    bad += differ;
    if ((before >> 20) != (total >> 20) || (differ && bad == differ)) {
        re4_log("skin: verify: %llu vertices compared, %llu bytes differ", total, bad);
    }
}
