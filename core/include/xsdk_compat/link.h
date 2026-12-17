/* leon360 (console): the part of <link.h> os_thread.cpp's pointer check uses (dl_iterate_phdr); served by
 * core/runtime/l360_static_dl.cpp. */
#ifndef L360_COMPAT_LINK_H
#define L360_COMPAT_LINK_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t Elf32_Addr;
typedef uint32_t Elf32_Off;
typedef uint32_t Elf32_Word;
typedef uint16_t Elf32_Half;

typedef struct {
    Elf32_Word p_type;
    Elf32_Off p_offset;
    Elf32_Addr p_vaddr;
    Elf32_Addr p_paddr;
    Elf32_Word p_filesz;
    Elf32_Word p_memsz;
    Elf32_Word p_flags;
    Elf32_Word p_align;
} Elf32_Phdr;

#define ElfW(type) Elf32_##type
#define PT_LOAD 1
#define PF_X 1
#define PF_W 2
#define PF_R 4

struct dl_phdr_info {
    Elf32_Addr dlpi_addr;
    const char* dlpi_name;
    const Elf32_Phdr* dlpi_phdr;
    Elf32_Half dlpi_phnum;
};

#endif
