# leon360 plan

leon360 builds the Resident Evil 4 GameCube decompilation natively for the Xbox 360 (xSDK + vulkan4xenon).
It starts from CubeEvil4 (the GPL port of the decompilation that plays the retail discs) and keeps its game
patches, runtime and GX renderer; what changes is the platform: big-endian PowerPC, one statically linked XEX,
the 360's address space, threads, files, sound, pads and a Vulkan-on-Xenos renderer.

Disc 1 of the US release (G4BE08, disc 0) comes first. The three-disc set (GameCube discs 1 and 2) follows once
disc 1 plays properly.

## Inputs (fetched, never committed)

| What | Where | Pin |
|---|---|---|
| CubeEvil4-Android (decompilation + port) | deps/CubeEvil4-Android | master 978a390b25cf6a33564ba1fe1da21a3ac5dc85c9 |
| xSDK, vulkan4xenon, glslang, GCC 15.3 | WSL distro CTR360-XSDK, /opt/ctr360-xsdk | shared with the other ports |
| The user's disc image | game/*.iso | G4BE08, disc 0, 1,459,978,240 bytes |

## Build stages

1. **Prepare** (`tools/prepare.py`): runs CubeEvil4's `port/tools/whole_prepare.py` (mechanical rewrites and the
   ~270 game patches), then leon360's own steps on the prepared tree:
   - explicit returns where the game falls off the end of a non-void function (GCC drops such paths at -O2;
     clang's `-fno-strict-return` kept them): `cItemMgr::available`, `cEmWindow::SetBreakEsp`,
     `MercSysSetAddTime`;
   - MEM1 relocation: every fixed GameCube address constant `0x80xxxxxx..0x82xxxxxx` becomes
     `RE4_GC(0x80xxxxxx)`, which adds the console's offset (below); the folded pointer checks
     (`(u32) p - 0x80000000 <= 0x02FFFFFF`, in light.cpp, pl_class.cpp, trans.cpp, ss_item_draw.cpp, t_scroll.cpp)
     get the moved span and the port's own memory, as `VALID_PTR` (missed until boot test 3: the room's light data
     failed light.cpp's check and the first room crashed);
   - big-endian: the byte-order converters and swap helpers become no-ops, the patches that only exist for
     little-endian hosts are reverted.
2. **Compile** everything with the xSDK's GCC (`powerpc-xsdk-elf`, `-mcpu=cell`). Its ABI is not SysV32 (64-bit
   registers, 8-byte varargs slots, 4-byte `va_list`), so no clang ppc32 objects are mixed in.
   Flags: `-O2 -fno-strict-aliasing -fwrapv -ffp-contract=off -fno-branch-count-reg
   -fno-delete-null-pointer-checks -fno-aggressive-loop-optimizations -fpermissive`, plus the record-form
   launcher (64-bit record forms on a 32-bit title).
3. **Link** one XEX: the main program, the 114 REL modules linked in statically (each module `ld -r`'d and its
   private symbols localised; `OSLink` finds a module in a static table instead of `dlopen`), the SDK, CRI
   middleware, CubeEvil4's runtime and leon360's console platform.

## Address map on the console

The game tells its own data from offsets by bit 31 and keeps fixed buffers at fixed GameCube addresses.
0x80000000..0x81FFFFFF belongs to the kernel on the 360, so MEM1 moves into the title's image:

| Range | What |
|---|---|
| 0x82000000..0x83FFFFFF | XEX: code, read-only data, data (32 MB at most) |
| `RE4_MEM1_ADDR` 0x84000000..0x86FFFFFF | MEM1, a NOBITS section at a fixed address (no file cost) |
| 0x87000000.. | BSS (ARAM's 16 MB and the game's static tables) |

`physical = virtual - 0x80000000` stays true (`OSPhysicalToCached` unchanged), so MEM1's physical range is
0x04000000..0x06FFFFFF. MEM1 sits on a multiple of 64 MB: the runtime's emulation of the GameCube's 26-bit
hardware registers masks addresses with 0x03FFFFFF, which still gives MEM1 offsets from 0 there; the converters
that take the SDK's physical addresses fold 0x04000000.. onto them (patches/port/0001-mem1-in-image.patch).
The image end must stay below 0x8BBD0000 (largest end known to start on hardware).

## Console platform (console/)

- `main`: hidden-free startup on the 360, log buffer (written at loads, never during play), fault handler
  (RtlSetVectoredExceptionHandler) that writes the log and registers, big_alloc for large allocations.
- Game thread: the Dolphin OS threads run as stackful contexts on one hardware thread (CubeEvil4's design),
  switched by an xSDK-ABI context switch (`r14-r31` as 64-bit, `f14-f31`, `v20-v31`, CR, LR; r13 untouched).
- Disc: read straight from the ISO through its FST (one open file; reads in large pieces, never 1 KB stdio).
- Video: retraces from a 59.94 Hz clock (the display's own vsync is a later step), GX chunks to the render thread.
- Renderer (draws on hardware, 3D still black in boot test 4): CubeEvil4's GX core and Vulkan back end on vulkan4xenon (patch 0004: the
  display's surface through VK_KHR_display, the loader linked in, float-only shaders for xost, the matrix indices as
  bytes). A program's shaders are compiled on the console the first time (glslang, then xost) and both results kept
  on the USB: the Xenos microcode by vulkan4xenon (`game:\shaders\xsc-...`), the SPIR-V by CubeEvil4's program cache
  (`game:\shaders\gx\vk-spirv.bin`), so later runs skip both compilers. The program cache also lists the programs
  each room drew with (`room-NNN.keys`); at the next visit `Prewarm` makes them while the render thread waits for the
  game, before their first draw. A prebuilt bundle for the TEV set (vulkan4xenon's `v4x_shader_bundle`) would take the
  first run's stutter away too.
- Sound (done, untested on hardware): the core's 32 kHz stereo, resampled to xsdk's 48 kHz frames on a thread of its
  own.
- Pads (done, untested on hardware): XamInputGetState -> the GameCube pad (A/B/X/Y, triggers, sticks, Z on RB/Back),
  rumble. The mapping and the resampler are shared with the big-endian host (`core/include/l360_console_io.h`),
  which drives a new game into the first area through them.
- Memory card: a card image on the USB next to the XEX.

## Speed on the console

The game thread carries the game and CubeEvil4's GX decoder, which turns the game's FIFO and display lists into the
renderer's chunks. Counted under QEMU with `tools/profile` (instructions a game frame, the player free in r100, about
200,000 vertices and 17,500 GXBegins a frame merged into about 500 draws):

| Build | Game thread | Each vertex thread |
|---|---|---|
| boot test 3, no vertex threads | 119 M | - |
| converters without load-hit-stores, no vertex threads | 109 M | - |
| a loop per attribute, no vertex threads | 99 M | - |
| the same with the console's two vertex threads | 59 M | 22 M |

Instruction counts leave out the Xenon's stalls, which is where the converters' first change pays most: GCC turned
each integer component into `lhbrx`, a store and a load to reach a float register (two load-hit-stores, ~16 ns each,
about 16 a vertex). The fast readers (patch 0005, `readBlockPpc`) first store each integer as the float bits of
`12582912 + value` (0x4B400000 + value) and then load those as floats and subtract: exact, no GPR-to-FPR moves.

Patch 0005 also:
- reads the decoder's "host order" data big-endian on a big-endian host. The vertex arrays, the matrices and the
  port's own display lists are in host order; read little-endian on the 360 they scattered the 3D geometry (boot
  tests 1 to 3);
- converts a block of vertices one attribute at a time from offsets worked out with the vertex format, the array
  bounds checked once per block (`convertVertices`; the original stays as `convertVerticesRef`);
- leaves out the hash of each effect display list on a big-endian host (it only decided the byte order) and steps
  over display lists' NOP padding without a command each;
- gives the decoder's vertex threads a hook (`l360_gx_worker_started`): the console puts its two on the first core's
  hardware threads (0 and 1), the game alone on the second core (2), the renderer on 4, sound and controller on 5.

`console/xsdk/main.cpp` turns on CubeEvil4's frame skip "as needed" (`RE4_CPU_SKIP=2`): while the player plays, a
picture is left out when the game is a whole frame behind, so the game keeps its speed; its line every 300 frames
(`RE4_CPU_SKIP_STATS=1`) gives the game frames and the pictures a second. The render thread logs every 900 pictures
its time drawing, presenting and waiting for the game, the shaders compiled, and CubeEvil4's Vulkan line.

## Tests before a console build

- Big-endian host: the same core built with `powerpc-linux-gnu` GCC, run headless under qemu-ppc with scripted
  pads, logs and GX chunk dumps (boot, title, first room, a save, a movie). Boot test 3 (2026-12-17): title -> New
  Game -> the opening movie and events -> free in r100 at frame 806; the held stick moves the camera 15,700 units in
  12 s, the right stick turns it; sound through the console's resampler throughout; no errors.
- The GX decoder's output on the host (`L360_GX_CHECK=1`, `L360_GX_VERIFY=1`): in r100, 91.9 % of meshes of 32+
  vertices are coherent (0.102 step against box; 3.1 % before the byte order fix); the fast converters and the
  per-attribute conversion give the same bytes as CubeEvil4's for every component and every draw checked.
- Renderer replay of the dumped chunks on the PC (`tools/gx_pictures.sh`): the first area draws correctly in 16:9 at
  2x with the console's float shaders.

## Console tests

| Test | Result |
|---|---|
| boot test 4 (2026-12-17) | boots, sound, controller, 29.5 pictures a second at the title; the picture's centre black, a frame of bars around it; the yes/no dialogs drew |
| boot test 5 (2026-12-17) | the same bars and black picture; the console's shot showed the display copy itself black but for the debug meters; GPU 61 ms a picture at 2x on the title (14.6 at 1x in boot test 4), 23 pictures a second; a pause at the start |
| boot test 6 (2026-12-17) | into gameplay; the pictures right; slow: in the first area 5.5 pictures a second, the GPU 135 ms a picture (the game thread 52 ms); the logo movies and the title slow too; the mist close to the player looked heavy |
| boot test 7 (2026-12-17) | logos and title right and at speed; gameplay "basically full speed" once past the opening part (25 game frames, 15 to 25 pictures a second in the first area); early hitches and a minute in a slow state (about 3 pictures a second, a reset loop of the decoder) until the inventory broke it; the new-game movie loud noise and blocks; the screen sometimes white by the window light |
| boot test 8 (2026-12-18) | the new-game movie's picture and sound right but slow (about 13 frames a second, 18 game frames); then a black screen for good while the village loaded: the movie had filled the console's memory with textures (CubeEvil4's decoder keeps up to 256 MB, a phone's budget) |
| boot test 9 (2026-12-18) | "runs great": the new-game movie right at full speed (172 frames in 5.7 s) and into the village; no major hitching; 24 to 29 game frames in the first area, 99 to 131 MB free in play. The white screen by a window's light caught in three captures: the light shafts' fade (`cEsp::ChannelSet`) went below 0 close to the camera and GCC's conversion wrapped it to alpha 245 to 255, where ProDG's clamped it to 0. The captures' BMPs came out cut short |
| boot test 10 (2026-12-18) | the window light right; the float conversions clamped as ProDG's (`tools/fastcast`) also brought back the logo movies' and title's underlay effects and fixed the heavy fog in front of the player; slower than boot test 9: 25 to 28 game frames and 15 to 25 pictures a second in the village, the game waiting for the GX decoder's thread 4.4 times a picture, 3.1 ms each |
| boot test 11 (2026-12-18) | staged: the game waits for the decoder only at draw-dones; GX FIFO writes straight into the decoder's ring, the GX library's runs of writes one call each; the skinning loops' conversions batched; texture keys from samples; per-draw array lookups kept |

Both causes were in leon360's own code:
- **The black picture**: the float TEV's vertex shaders read a vertex's matrix indices (`R8G8B8A8_USCALED`) backwards
  on the big-endian console (`.wzyx`), as if the core wrote them as words in the CPU's byte order; it writes bytes in
  order on either host. Every draw with matrix indices in its vertices (the logos, the title, the menus, the HUD) took
  the wrong matrices. The PC replay never ran that branch; forced on the PC, it blacks out the same screens
  (`tools/gx_pictures.sh`, logo frame brightness 40 to 0).
- **The bars**: the debug build's meters. The core reads `RE4_DEBUG_HUD` when its library loads, before `main()` sets
  it; `main()` now calls `re4_state_trace_reconfigure()` after its defaults, as CubeEvil4's `re4_core_start` does.

Boot test 6's vulkan4xenon profile showed where the time went:
- **The GPU, in the shaders.** Its pixel shaders averaged 371 xost instructions. The integer TEV's arithmetic in
  floats cost many instructions a stage, and the one EFB copy shader, which branched on every mode, cost 405 with
  15 texture fetches. Patch 0008's shaders average 71 instructions, and the copies 18 to 58. The PC replay's pictures
  stay within half a level of the old ones (DEVELOPING.md, "The console's shaders").
- **The movies, in texture uploads.** vulkan4xenon tiled every upload on the CPU at submit, because CubeEvil4's
  staging rows were tightly packed at 16-byte offsets. They now sit where xsdk's linear textures do, which
  vulkan4xenon draws on the GPU.
- **Hitches, in compiles and log writes.** Each new shader took about 250 ms on the console. The game's log lines
  took some 25 ms each before the first frame, and in loads the game waited for the log thread's writes. All shaders
  now come compiled with the build, and nothing that logs waits for the drive.

The mist near the player: on the PC replay the console's pictures from boot test 6 match the PC's in the near
range, so it is the game's own fog. The GameCube fogs whatever lies past the fog's start. Fog computed per vertex
changed the distant fog, so it stays per pixel as the hardware has it.

## The disc image

No converter: like dusklight-xenon, the console reads the player's own disc image as it is. The player puts a plain,
full-size GameCube `.iso` of disc 1 in the folder with `default.xex`, under any name. The disc reader
(patches/port/0002) opens each `.iso`/`.gcm` there and keeps the one whose header says Resident Evil 4 (`G4B?08`,
the GameCube magic at 0x1C) and the disc number it wants. Then it reads each file at its place on the disc (FST word
1). The GameCube's big-endian data needs no conversion. Compressed or trimmed images (`.rvz`, `.ciso`, `.nkit`) are
not read: Dolphin's Convert File... turns them into a plain `.iso`. Discs 2 and 3 will be found the same way, once
they are added.
