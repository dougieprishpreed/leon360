/* leon360: GameCube main RAM (MEM1, 48 MB) as a section of the program at RE4_MEM1_ADDR (leon360_port.h). The link
   places .l360_mem1 there (host: --section-start; console: its linker script). No bytes in the file: zero pages. */
    .section .l360_mem1, "aw", @nobits
    .p2align 16
    .globl l360_mem1
    .type l360_mem1, @object
l360_mem1:
    .space 0x03000000
    .size l360_mem1, 0x03000000
#if defined(__linux__)
    .section .note.GNU-stack, "", @progbits
#endif
