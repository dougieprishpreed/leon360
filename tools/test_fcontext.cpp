// A test of core/runtime/l360_fcontext.S (the fiber switch of the Xbox 360 build) under qemu-ppc, through its
// 32-bit variant (L360_FCONTEXT_TEST32): two contexts pass values back and forth 200,000 times, each keeping
// integers, doubles and vectors live across the switches, and both check what they hold against the same arithmetic
// done without switching. tools/test_fcontext.sh builds and runs it.
#include <altivec.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>

struct Transfer { void* context; void* data; };
extern "C" void* l360_jump_fcontext(void* to, void* data, void** from);
extern "C" void* l360_make_fcontext(void* stackTop, std::size_t size, void (*entry)(Transfer));

static inline Transfer jump(void* to, void* data)
{
    void* from = nullptr;
    void* got = l360_jump_fcontext(to, data, &from);
    return Transfer{from, got};
}

static const long kRounds = 200000;
static void* gMain;
static int gFailures;

// the fiber's arithmetic, done with or without switching
struct FiberWork {
    long long k1 = 11, k2 = 22;
    double a = 1.5;
    vector float v = {1.0f, 2.0f, 3.0f, 4.0f};
    void step(long i)
    {
        a = a * 1.0000001 + (double) i;
        k1 += i;
        k2 ^= k1 << 3;
        v = vec_madd(v, (vector float) {0.5f, 0.25f, 2.0f, 1.0f}, (vector float) {1.0f, 1.0f, -3.0f, 0.0f});
    }
};

static void fiber(Transfer t)
{
    gMain = t.context;
    const long base = (long) t.data;
    FiberWork w;
    for (long i = 0; i < kRounds; i++) {
        w.step(i);
        Transfer r = jump(gMain, (void*) (base + i));
        gMain = r.context;
        if ((long) r.data != i) {
            gFailures++;
        }
    }
    FiberWork ref;
    for (long i = 0; i < kRounds; i++) {
        ref.step(i);
    }
    vector bool int same = vec_cmpeq(w.v, ref.v);
    if (w.a != ref.a || w.k1 != ref.k1 || w.k2 != ref.k2 || !vec_all_eq(same, (vector bool int) vec_splat_s32(-1))) {
        std::printf("fiber: state lost across switches\n");
        gFailures++;
    }
    jump(gMain, (void*) -1);
    std::abort();  // never resumed
}

int main()
{
    const std::size_t size = 256 * 1024;
    char* stack = (char*) memalign(4096, size);
    void* ctx = l360_make_fcontext(stack + size, size, fiber);
    double m = 2.5;
    long long sum = 0;
    vector float mv = {5.0f, 6.0f, 7.0f, 8.0f};
    long i = 0;
    Transfer t = jump(ctx, (void*) 1000);
    while ((long) t.data != -1) {
        sum += (long) t.data;
        m = m * 0.9999999 + 1.0;
        mv = vec_add(mv, (vector float) {0.5f, 0.5f, 0.5f, 0.5f});
        t = jump(t.context, (void*) i++);
    }
    double mr = 2.5;
    vector float mvr = {5.0f, 6.0f, 7.0f, 8.0f};
    long long sr = 0;
    for (long k = 0; k < kRounds; k++) {
        sr += 1000 + k;
        mr = mr * 0.9999999 + 1.0;
        mvr = vec_add(mvr, (vector float) {0.5f, 0.5f, 0.5f, 0.5f});
    }
    if (sum != sr || m != mr || !vec_all_eq(mv, mvr)) {
        std::printf("main: state lost across switches (sum %lld, expected %lld)\n", sum, sr);
        gFailures++;
    }
    std::printf("fcontext test: %ld switches each way, %d failures\n", kRounds, gFailures);
    return gFailures ? 1 : 0;
}
