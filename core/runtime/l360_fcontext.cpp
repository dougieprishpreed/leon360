// leon360: new fiber contexts on the Xbox 360 (xSDK), for l360_fcontext.S. l360_make_fcontext lays out the frame
// l360_jump_fcontext restores, so that a context's first switch lands in l360_fcontext_trampoline with the entry
// in r14.
#if defined(LEON360_XSDK) || defined(L360_FCONTEXT_TEST32)
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#ifdef L360_FCONTEXT_TEST32
#include <cstdio>
#define re4_log(...) fprintf(stderr, __VA_ARGS__)
#else
#include "re4_runtime.h"
#endif

struct Transfer { void* context; void* data; };  // as port/src/stack_context.cpp declares it

extern "C" void l360_fcontext_trampoline(void);

extern "C" void l360_fcontext_entry(void* from, void* data, void (*entry)(Transfer))
{
    entry(Transfer{from, data});
    re4_log("leon360: a fiber's entry returned");  // stack_context.cpp's entries yield for good instead
    abort();
}

extern "C" void* l360_make_fcontext(void* stackTop, std::size_t size, void (*entry)(Transfer))
{
    (void) size;
    // the top 64 bytes: the trampoline's caller frame (back chain 0, its callee's LR save slot)
    char* area = reinterpret_cast<char*>(reinterpret_cast<std::uintptr_t>(stackTop) & ~std::uintptr_t(15)) - 64;
    std::memset(area, 0, 64);
    char* sp = area - 512;
    std::memset(sp, 0, 512);
    *reinterpret_cast<std::uint32_t*>(sp) = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(area));
    *reinterpret_cast<std::uint64_t*>(sp + 16) = reinterpret_cast<std::uintptr_t>(entry);  // r14
    *reinterpret_cast<std::uint32_t*>(sp + 308) =
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&l360_fcontext_trampoline));  // LR
    return sp;
}
#endif
