// leon360: dlopen/dlsym/dlclose/dladdr/dl_iterate_phdr for CubeEvil4's runtime, over the REL modules linked
// statically into the program (leon360_modules.h, tools/link_modules.py).
//
// module_loader.cpp opens "<dir>/libre4_<name>.so"; here that names a module of the table. A module that is not
// loaded starts from its initial data on open (data copied back, BSS zeroed, static constructors run), as a fresh
// dlopen did; dlclose runs its pending static destructors (re4_module_finalize) and marks it unloaded.
#include "l360_dl.h"
#include "leon360_modules.h"
#include "leon360_port.h"

#include <stdlib.h>
#include <string.h>

extern "C" void re4_log(const char* fmt, ...);
extern "C" void* re4_resolve_import(const char* importer, const char* symbol);

namespace {

char gError[160];
bool gInitDone;

L360Module* byName(const char* name, size_t length)
{
    for (L360Module* const* m = l360_modules; *m; m++) {
        if (strlen((*m)->name) == length && memcmp((*m)->name, name, length) == 0) {
            return *m;
        }
    }
    return 0;
}

// "<dir>/libre4_<name>.so" or "libre4_<name>.so"
L360Module* fromPath(const char* path)
{
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (strncmp(base, "libre4_", 7) == 0) {
        base += 7;
    }
    const char* dot = strstr(base, ".so");
    return byName(base, dot ? (size_t) (dot - base) : strlen(base));
}

void start(L360Module* m)
{
    if (!gInitDone) {
        l360_modules_init();
    }
    const size_t data = (size_t) (m->dataEnd - m->dataStart);
    if (m->loads > 0 && data) {
        memcpy(m->dataStart, m->dataCopy, data);  // the initial data again
    }
    if (m->bssEnd > m->bssStart) {
        memset(m->bssStart, 0, (size_t) (m->bssEnd - m->bssStart));
    }
    for (unsigned k = 0; k < m->importCount; k++) {
        m->importSlots[k] = 0;
    }
    for (void (**f)(void) = m->initStart; f && f < m->initEnd; f++) {
        if (*f && *f != (void (*)(void)) - 1) {
            (*f)();
        }
    }
    m->loaded = 1;
    m->loads++;
}

}  // namespace

extern "C" {

void l360_modules_init(void)
{
    if (gInitDone) {
        return;
    }
    gInitDone = true;
    unsigned long bytes = 0;
    int count = 0;
    for (L360Module* const* p = l360_modules; *p; p++) {
        L360Module* m = *p;
        const size_t data = (size_t) (m->dataEnd - m->dataStart);
        if (data) {
            m->dataCopy = (unsigned char*) malloc(data);
            memcpy(m->dataCopy, m->dataStart, data);
        }
        bytes += data;
        count++;
    }
    re4_log("leon360: %d modules linked in, %lu KB of module data kept for reloads", count, bytes >> 10);
}

void* l360_import_resolve(L360Module* m, int k)
{
    if (!m->importSlots[k]) {
        m->importSlots[k] = re4_resolve_import(m->name, m->importNames[k]);
    }
    return m->importSlots[k];
}

void* l360_dlopen(const char* path, int)
{
    L360Module* m = path ? fromPath(path) : 0;
    if (!m) {
        strncpy(gError, path ? path : "(null)", sizeof(gError) - 32);
        strcat(gError, ": no such module");
        return 0;
    }
    if (!m->loaded) {
        start(m);
    }
    return m;
}

void* l360_dlsym(void* handle, const char* name)
{
    L360Module* m = (L360Module*) handle;
    if (!m || !name) {
        return 0;
    }
    if (strcmp(name, "_prolog") == 0) {
        return m->prolog;
    }
    if (strcmp(name, "_epilog") == 0) {
        return m->epilog;
    }
    if (strcmp(name, "_unresolved") == 0) {
        return m->unresolved;
    }
    if (strcmp(name, "re4_module_finalize") == 0) {
        return (void*) m->finalize;
    }
    unsigned lo = 0, hi = m->exportCount;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        int c = strcmp(m->exports[mid].name, name);
        if (c == 0) {
            return m->exports[mid].address;
        }
        if (c < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return 0;
}

int l360_dlclose(void* handle)
{
    L360Module* m = (L360Module*) handle;
    if (m && m->loaded) {
        if (m->finalize) {
            m->finalize();
        }
        m->loaded = 0;
    }
    return 0;
}

char* l360_dlerror(void)
{
    return gError[0] ? gError : 0;
}

// the program from its first byte to the end of its BSS (MEM1 inside: code and data below it, the BSS above)
extern char _end[];

void l360_image_bounds(unsigned long* begin, unsigned long* end)
{
#if defined(LEON360_HOST)
    extern char __executable_start[];
    *begin = (unsigned long) __executable_start;
#else
    *begin = 0x82000000ul;
#endif
    *end = (unsigned long) _end;
}

// Every address of the game's code and static data lies in the one program: it is "libre4_main".
int l360_dladdr(const void* address, Dl_info* info)
{
    unsigned long begin, end;
    l360_image_bounds(&begin, &end);
    unsigned long a = (unsigned long) address;
    if (a < begin || a >= end) {
        return 0;
    }
    memset(info, 0, sizeof(*info));
    info->dli_fname = "libre4_main";
    info->dli_fbase = (void*) begin;
    return 1;
}

int l360_dl_iterate_phdr(int (*callback)(struct dl_phdr_info*, size_t, void*), void* data)
{
    unsigned long begin, end;
    l360_image_bounds(&begin, &end);
    static ElfW(Phdr) phdr;
    phdr.p_type = PT_LOAD;
    phdr.p_flags = PF_R | PF_W;
    phdr.p_vaddr = begin;
    phdr.p_memsz = end - begin;
    struct dl_phdr_info info;
    memset(&info, 0, sizeof(info));
    info.dlpi_name = "libre4_main";
    info.dlpi_phdr = &phdr;
    info.dlpi_phnum = 1;
    return callback(&info, sizeof(info), data);
}

}  // extern "C"
