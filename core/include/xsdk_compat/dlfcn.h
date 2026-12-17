/* leon360 (console): the part of <dlfcn.h> CubeEvil4's runtime uses; served by core/runtime/l360_static_dl.cpp. */
#ifndef L360_COMPAT_DLFCN_H
#define L360_COMPAT_DLFCN_H

#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} Dl_info;

#endif
