/* leon360: included first into every unit of the game, the SDK, the CRI middleware and the runtime.
 *
 * GameCube main RAM (MEM1, 48 MB) lies at RE4_MEM1_ADDR instead of 0x80000000, which is the kernel's on the
 * Xbox 360. Physical addresses keep their GameCube meaning "virtual - 0x80000000" (OSPhysicalToCached is unchanged),
 * so MEM1's physical range starts at RE4_MEM1_PHYS. tools/prepare.py wraps the game's literal addresses:
 *   RE4_GC(0x80350000)   a fixed GameCube address, moved with MEM1
 *   RE4_PHYS(0xF8)       a literal physical low-memory address (OS globals), moved with MEM1
 *
 * RE4_MEM1_ADDR is a multiple of 64 MB: the GameCube's hardware registers keep 26-bit addresses, and the runtime's
 * emulation of them (CubeEvil4's gx_fifo, gx_decode) masks pointers with 0x03FFFFFF; at a multiple of 64 MB that
 * still yields MEM1 offsets from 0 as on the GameCube. 0x84000000 leaves 32 MB for the program's code and data
 * below it (from 0x82000000); its BSS follows MEM1.
 */
#ifndef LEON360_PORT_H
#define LEON360_PORT_H

#ifndef RE4_MEM1_ADDR
#define RE4_MEM1_ADDR 0x84000000u
#endif
#define RE4_MEM1_PHYS (RE4_MEM1_ADDR - 0x80000000u)
#define RE4_GC(a) ((a) - 0x80000000u + RE4_MEM1_ADDR)
#define RE4_PHYS(a) ((a) + RE4_MEM1_PHYS)
#if (RE4_MEM1_ADDR & 0x03FFFFFFu) != 0
#error "RE4_MEM1_ADDR must be a multiple of 64 MB"
#endif

#endif
