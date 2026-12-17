/* leon360: the REL modules, linked statically into the one program (tools/link_modules.py).
 *
 * CubeEvil4 makes each of the 114 REL modules a shared library and loads it with dlopen. The console has no dynamic
 * loader, so every module is linked into the program as one relocatable object whose symbols are private
 * (`ld -r`, then everything but its descriptor made local). The descriptor below carries what dlopen/dlsym gave:
 *   - the entry points (_prolog, _epilog, _unresolved) and the symbols sibling modules call (sorted by name);
 *   - its writable data and BSS in sections of its own (l360d_<m>, l360b_<m>), so a load starts from the
 *     initial data as a fresh dlopen (and a fresh REL on the GameCube) did: the data is copied back from a snapshot
 *     taken at start, the BSS zeroed, the module's static constructors (l360i_<m>) run again;
 *   - its calls into sibling modules go through generated trampolines that resolve the target among the loaded
 *     modules on first call (newest first), as CubeEvil4's do (re4_try_resolve_import).
 * core/runtime/l360_static_dl.cpp implements dlopen/dlsym/dlclose/dladdr over these for the runtime.
 */
#ifndef LEON360_MODULES_H
#define LEON360_MODULES_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct L360Export {
    const char* name;
    void* address;
} L360Export;

typedef struct L360Module {
    const char* name;
    unsigned id;
    void* prolog;
    void* epilog;
    void* unresolved;
    void (*finalize)(void);
    const L360Export* exports; /* sorted by name (strcmp) */
    unsigned exportCount;
    void** importSlots;        /* resolved targets of the trampolines, 0 = not yet */
    const char* const* importNames;
    unsigned importCount;
    char* dataStart;
    char* dataEnd;
    char* bssStart;
    char* bssEnd;
    void (**initStart)(void);
    void (**initEnd)(void);
    /* run time */
    unsigned char* dataCopy;   /* the initial data, taken before the game starts */
    int loaded;
    unsigned loads;
} L360Module;

/* generated (gen/modules.c): every module, then 0 */
extern L360Module* const l360_modules[];

/* a module's trampolines call this on a miss (k = import index); returns the target */
void* l360_import_resolve(L360Module* m, int k);

/* takes the initial data of every module (before the game runs) */
void l360_modules_init(void);

/* the program's image (code and static data, below MEM1): the pointer check of the game's VALID_PTR */
void l360_image_bounds(unsigned long* begin, unsigned long* end);

#ifdef __cplusplus
}
#endif

#endif
