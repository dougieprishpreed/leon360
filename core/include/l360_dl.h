/* leon360: the dynamic loader calls of CubeEvil4's runtime (module_loader.cpp, os_link.cpp, os_thread.cpp, mem1.cpp,
 * core_api.cpp, watch.cpp), served from the statically linked modules (core/runtime/l360_static_dl.cpp).
 * Included first into those units; on the console <dlfcn.h> and <link.h> are core/include/xsdk_compat's. */
#ifndef L360_DL_H
#define L360_DL_H

#include <dlfcn.h>
#include <link.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
void* l360_dlopen(const char* path, int flags);
void* l360_dlsym(void* handle, const char* name);
int l360_dlclose(void* handle);
char* l360_dlerror(void);
int l360_dladdr(const void* address, Dl_info* info);
int l360_dl_iterate_phdr(int (*callback)(struct dl_phdr_info*, size_t, void*), void* data);
#ifdef __cplusplus
}
#endif

#define dlopen l360_dlopen
#define dlsym l360_dlsym
#define dlclose l360_dlclose
#define dlerror l360_dlerror
#define dladdr l360_dladdr
#define dl_iterate_phdr l360_dl_iterate_phdr

#endif
