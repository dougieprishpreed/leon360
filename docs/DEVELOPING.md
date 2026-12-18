# Building leon360

leon360 is built from three sources: the Resident Evil 4 decompilation, CubeEvil4 (which carries the decompilation and
its native runtime), and this repository's tools, runtime pieces and patches. None of the game's code is in this
repository: the build takes it from your CubeEvil4 checkout and changes it with scripted rules.

## What you need

- Windows with WSL, and the CTR360-XSDK distro (or any Linux) with:
  - the xSDK toolchain (`powerpc-xsdk-elf-` GCC 15) in `/opt/ctr360-xsdk/toolchain`;
  - Debian's `powerpc-linux-gnu` GCC and `qemu-ppc`, for the big-endian test build, with that GCC's plugin headers
    (`gcc-14-plugin-dev-powerpc-linux-gnu`);
  - the machine's own `g++`, Python 3, `patch`, `ninja`.
- A checkout of CubeEvil4-Android at the commit `deps.txt` names, in `/opt/leon360-xsdk/deps/CubeEvil4-Android`.
- Your own Resident Evil 4 disc 1 as a plain `.iso`.

## Steps

1. `console/xsdk/deps.sh` makes leon360's own checkouts of xSDK, vulkan4xenon and glslang-xenon in
   `/opt/leon360-xsdk/deps`, at the commits `deps.txt` names, with `console/xsdk/patches` applied, and builds their
   libraries (glslang through `console/xsdk/glslang/CMakeLists.txt`, for the console: shaders are compiled there).
2. `tools/prepare.py --ce4 <CubeEvil4> --out /opt/leon360-xsdk/work/prep` prepares the sources:
   - CubeEvil4's `port/tools/whole_prepare.py` writes the game tree with CubeEvil4's patches, except the ones that
     only hold on little-endian hosts (`SKIP_CE4`). Its patch 0051 stays, as later patches build on it, but two of
     its changes are put under `#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__` (`rewrite_cri_little_endian`): the
     PCM16 byte swap in `ax_rna.c` and the swapped halves of the MPEG run/level tables in `mpv_vlc.c`. On the
     big-endian console they made boot test 7's new-game movie loud noise and blocks;
   - leon360's rules move the game's fixed GameCube addresses into the Xbox 360's address space (`RE4_GC`,
     `RE4_PHYS`), widen the game's folded pointer checks (`(u32) p - 0x80000000 <= 0x02FFFFFF`) to the moved range
     and add a few explicit returns;
   - CubeEvil4's runtime is copied and `patches/port/*.patch` are applied to it (CubeEvil4's GPL code: MEM1 in the
     program image, reading the disc image, the xSDK platform, and 0004 its Vulkan renderer on vulkan4xenon).
3. `tools/build.py --profile host|xsdk --stage all` compiles every module and links them statically
   (`tools/link_modules.py`): the 114 game modules CubeEvil4 loads as shared libraries become one program.
   The game's units load a GCC plugin, `tools/fastcast` (built first, for that profile's compiler): it makes their
   conversions of a float to an 8- or 16-bit integer clamp to the type's range. The game was built by ProDG with
   `-mfast-cast`, which converts through the Gekko's quantised stores, and those clamp (-3 to 0, 300 to 255);
   CubeEvil4 gets the same from clang's `-fno-strict-float-cast-overflow`. GCC keeps the low bits (-3 to 253). In
   boot test 9 that turned the window light in the first area's houses white: `cEsp::ChannelSet` fades a light
   shaft's alpha as the camera comes near, the fade goes below 0 closest in, and sixteen additive layers came out at
   alpha 245 to 255. CRI's and the SDK's units keep GCC's conversion: their compilers wrapped too.
   `-fplugin-arg-l360_fastcast-report=1` lists each conversion the plugin clamps.

The `host` profile is a big-endian PowerPC Linux program that runs under QEMU without a picture, with the same
address layout as the console:

    L360_LOG=run.log qemu-ppc build-host/leon360_host --data <folder with the .iso> --frames 3000

It drives the game and records its sound through the console's own controller mapping and resampler
(`core/include/l360_console_io.h`, shared with `console/xsdk/main.cpp`):

- `L360_PAD` scripts an Xbox 360 controller until the first room after the boot room loads (`NAME@FROM-TO[/EVERY]`:
  held from FROM to TO, or tapped for 3 frames every EVERY frames; A B X Y START BACK LB RB UP DOWN LEFT RIGHT LT RT,
  sticks LX+ LX- LY+ LY- RX+ RX- RY+ RY-);
- `L360_PAD_FREE` takes over once the player is free (the room's main loop with nothing HUD-less on screen for 300
  frames), its frames counted from then; while free the room and the camera are logged every second;
- `L360_STOP_AFTER_FREE=N` ends the run N frames after that, `L360_AUDIO_OUT=out.wav` records the 48 kHz sound and
  logs its level every 10 s. Without `L360_PAD`, CubeEvil4's `RE4_PAD_SCRIPT` drives the pad.

A new game to the first area, walking and turning the camera:

    L360_PAD="UP@100-3000/60 A@115-60000/60 START@130-60000/60" L360_PAD_FREE="LY+@60-420 RX+@480-540" \
    L360_STOP_AFTER_FREE=660 qemu-ppc build-host/leon360_host --data <folder> --frames 30000

Checks of the GX decoder (with `RE4_GX_DRAIN=1`, so the host takes each chunk as the renderer would):
`L360_GX_CHECK=1` logs every 300 pictures the vertices' sanity (positions, normals, whether a mesh's neighbouring
vertices lie close together) and `L360_GX_VERIFY=1` compares the fast vertex converters with CubeEvil4's
(`GX verify: ... 0 differ`). `RE4_GX_THREADS=2` converts on two vertex threads, as the console does, and
`RE4_GX_DECODER_THREAD=1` decodes on a thread of its own (patch 0009). `L360_GX_HASHES=<file>` (with
`L360_GX_CHECK=1`) writes a line per chunk: its size and a hash. The hashes differ between two runs of the same
build, so compare the check lines instead (on 2026-12-18 the decoder thread gave the same draws, vertices and mesh
coherence to within a few draws a picture).

The movies: a host run that stops pressing START after the new game starts (`L360_PAD="UP@100-440/60 A@115-440/60
START@130-440/60"`, `RE4_VI_FAST=1`, `--frames 900`) plays the opening movie. `L360_AUDIO_OUT=<file.wav>` records the
sound, and `RE4_GX_DUMP=<folder> RE4_GX_DUMP_AT="620,700"` keeps two of its frames for `tools/gx_pictures.sh`.

The `xsdk` profile is the console's `default.xex`. Besides the game it builds CubeEvil4's GX renderer (`RENDER` in
`tools/build.py`, `core/render`) and links vulkan4xenon and glslang. `console/xsdk/main.cpp` runs the threads: the
game, the picture (`core/render/l360_render.cpp`: each chunk of GX work the core finishes is drawn and shown in
1280 x 720), the sound (the core's 32 kHz stereo resampled to xsdk's 48 kHz frames) and the controller (the first
connected one as GameCube controller 1).

The picture's defaults: the EFB at twice the GameCube's resolution (`L360_SCALE=2`; patch 0006 caps the EFB at 480
rows, so at 2x its colour and depth take 1920 of eDRAM's 2048 tiles and no EFB pass becomes a tiled pass) and
CubeEvil4's 16:9 (`L360_ASPECT=16:9`: rows 56..391 of 448 fill the screen, the HUD laid out for them). `main.cpp`
sets CubeEvil4's app defaults the core alone doesn't: `RE4_DEBUG_HUD=0` (the debug build's meters, which boot test 4
showed as a frame around the picture) and `RE4_ROOM_MENU=0` (no debug room menu), and `RE4_GX_VK_PART=0`: every EFB
pass on the whole EFB, as dusklight-xenon's renderer draws, and `RE4_DOF_AUTOFOCUS=0`: CubeEvil4's gameplay autofocus
(an app effect, not the game's own depth of field), whose shader xost refuses, so on the console it only cost a
scan of the joints every frame. The core reads some switches when its library loads, before
`main()` runs: `main()` calls `re4_state_trace_reconfigure()` after setting them (boot test 5 kept the meters without
it).

The PC replay runs the renderer's little-endian code only: a branch on the byte order (`__BYTE_ORDER__`) in the
renderer is tested on the console alone. To check one on the PC, force it in a copy of the prepared tree and draw the
dumps (boot test 5's black screens came from such a branch: the vertex matrix indices read backwards).

vulkan4xenon's profile build (`make V4X_PROFILE=1` in a copy of its checkout, then `V4X=<copy> tools/build.py
--profile xsdk`) logs every 10 s in default.log what its submit spent and, once, each render pass of a picture with
its GPU time (vulkan4xenon docs/ROADMAP.md, milestone 29). Boot test 6 was such a build. Its log costs time of its
own: xsdk writes each line of default.log to the drive at once, on the thread that logs (some 6 ms a line on the
console's USB drive), and the profile writes some 110 lines every 10 s from the presenting thread. Test builds for
speed use the plain vulkan4xenon.

Writes to the USB drive wait on the thread that makes them, and the disc image's reads share the drive. The game's
log goes through `console/xsdk/main.cpp`: its lines collect in memory and a thread of their own writes them (every
quarter second before the first frame, every second while the game loads, every 30 s in play), so no thread that
logs waits for the drive. On the console CubeEvil4's `re4_log` doesn't also echo its lines to stderr (patch 0008):
there stderr is xsdk's default.log, written a piece at a time.

Patch 0009 (boot test 7's slow state and frame rate):

- The decoder waited 1 s for a renderer that took no chunk, then dropped its queue and started over: every texture
  sent again. In boot test 7 a picture with a room's worth of uploads took longer than that. The next picture, with
  every texture again, took over a second too, and the game ran at about 3 pictures a second for a minute
  (`kStallMs`; 60 s on the console, where the render thread never stops taking chunks).
- Texture levels the GPU can't draw a copy into (vulkan4xenon tiles those on the CPU at submit) are staged in cached
  memory (`Frame::cachedStaging`, memory type 1, which vulkan4xenon allows for transfer-only buffers). Reading
  write-combined staging ran at about 40 MB/s.
- The decoder on a thread of its own (`RE4_GX_DECODER_THREAD=1`). The game thread copies the FIFO's bytes into a
  4 MB ring and the decoder's thread feeds them to `re4gx::feed`. The game waits for it (`re4gx::sync`) wherever it
  waited for the GameCube's graphics chip (`OSSleepThread`: `GXDrawDone`), before it records a display list (the
  decoder may still read the memory), and where the runtime reads the decoder's registers. A retrace delivers the
  token and finish interrupts of what the decoder finished so far, without waiting. The thread runs on hardware
  thread 5 beside the render thread (4). The sound and controller threads share it at a higher priority. Each GX
  core line is followed by `GX decoder thread: busy ... ms a chunk; the game waited for it ...`. In boot test 7 the
  decoding (`command`, `feed`, `drain`: 40 % of the game thread's instructions) held the game at 25 frames a second.

Patch 0010 and the memory gauge (boot test 8 froze loading the village after 188 frames of the opening movie):

- CubeEvil4's decoder let the renderer keep up to 256 MB of decoded textures (96 MB as sent), a phone's budget. Each
  movie frame brings two new textures (1.4 MB decoded), so the movie filled the console's memory. On the console the
  budgets are 96 MB decoded and 48 MB as sent (boot test 7's gameplay held 27 to 53 MB of images in all).
- A texture of 128 KB or more (decoded) sent from the same address, with the same shape and other texels, lets the one
  sent from there before go at once (the next movie frame, the next room's texture). Palette textures are left out:
  one place may hold several palettes' versions in a picture.
- A chunk's texture blob over 4 MB (a room's textures at its start) gives its memory back when the renderer releases
  the chunk, so the four chunk slots don't each keep their largest room.
- `console/xsdk/main.cpp` reads the title's free memory (`MmQueryStatistics`) every quarter second. It logs
  `leon360: memory: N MB free` every 10 s, and under 48 MB the decoder halves its budgets. Each GX core line is
  followed by `GX textures held by the renderer: ...`.

Seeing the console's pictures on the PC:

- `game:\shots` (made at the start): `L360_SHOTS` (picture numbers, none by default) saves the display copy
  (`-xfb.bmp`) and the screen as presented (`-screen.bmp`); `L360_DUMPS` (game frames after the player first became
  free, none by default) marks the chunk on the game thread (`re4_gx_mark`), so the next chunk carries the whole state,
  and saves that chunk as `gx-NNNNN.bin` (`re4_gx_frame_io.h`, big-endian) with its shots. Pressing both sticks in
  does the same for the next picture (up to 20 a run), so a tester can keep a moment that looks wrong. Boot test 7 had
  four shots and two dumps on by default: each dump sends every texture again, and they were its first hitches.
- `tools/gx_dump_le.py` turns a big-endian dump (the console's or the host's `RE4_GX_DUMP`) into the PC's byte order;
  `tools/gx_pictures.sh` draws dumps with CubeEvil4's Vulkan renderer on lavapipe, the console's way (float TEV, 2x,
  whole EFB passes), as PPMs of the display copy and of the 16:9 or 4:3 screen. A dump right on the PC and wrong on the
  console points at the console's drawing (vulkan4xenon, xost); wrong on both, at the data.
- `tools/xenos_sim.py` runs what xost makes of every GX shader on xenos-toolchain's Xenos simulator, against its own
  interpreter of the SPIR-V, for random GX-like inputs: on 2026-12-17 all 1257 checked shaders agreed.
- A Vulkan call trace: wrap `re4vk::` function pointers after `LoadDevice` in a copy of the prepared tree and replay a
  dump; with vulkan4xenon's rules (`src/queue.c`: colour at the lowest free tiles, depth at the top) it shows where
  each pass sits in eDRAM. vulkan4xenon itself only runs on the console.

## Profiling

`tools/profile` counts where the big-endian host spends its instructions, per thread and per function:

    tools/profile/build_qemu.sh            # QEMU 10 with plugins and the counting plugin, in /opt/leon360-xsdk/tools-src
    qemu-ppc -plugin libtbprof.so,out=prof/run,mark=0x<l360_profile_mark> build-host/leon360_host ...
    tools/profile/tbprof_report.py build-host/leon360_host prof/run.0 prof/run.1 --frames 660

The plugin writes its counts each time the program calls `l360_profile_mark` (when the player is free and when
`L360_STOP_AFTER_FREE` ends the run), so the report covers gameplay alone. `L360_PROFILE_AT="520,820"` adds marks
at those frames instead, for a stretch that isn't play (the opening movie runs from about frame 440 with the movie
pad script above). Instruction counts leave out stalls, which on the Xenon cost more than the instructions around
them. `lhs=1` (`-plugin libtbprof.so,out=...,mark=...,lhs=1`) also models the worst one, the load-hit-store: a load
from bytes one of the last 16 stores of its thread wrote less than `lhswin` (default 32) instructions before. The
report then ranks functions by instructions + 20 x load-hit-stores (`--lhs-cost`), about 40 cycles each at an
in-order core's half an instruction a cycle. Integer-to-float conversions through memory, values stored as bytes and
read back as a word, and small structs passed through the stack all show up there.

The movie decoder (Sofdec, `src/lib/mpv_*.c`, `dct_fsri.c`) was written for the Gekko's paired singles. In the port
each quantised load or store is a call to `re4_psq_l` / `re4_psq_st` (`re4_cri_port.h`), and on the Xenon each
conversion between an integer and a float goes through memory. Boot test 8 played the opening movie at 13 frames a
second, and the two helpers were 53 % of the game thread's instructions on the host. Two changes:

- Patch 0011: the helpers always inlined, floats (the IDCT's types) moved without conversion, and no division per load.
- `tools/prepare.py` renames the three kernels that make a macroblock's pixels (`mpvumc_OneMakeMb`, `mpvumc_BiMakeMb`,
  `mpvumc_OutputIntra6blk`) to `..._cri`. Wrappers in their place call leon360's integer versions
  (`core/runtime/l360_mpv.c`): the sums are whole numbers, so the bytes are the same. `L360_MPV=0` uses CRI's.
  `L360_MPV_VERIFY=1` runs both for every macroblock and compares the bytes, the 32-byte line clears included
  (`movie: verify: N macroblocks compared, M differ`).
- The IDCT's column pass (`dct_fsri.c`) ends with 32 quantised pair stores to 16 bits a block, a float stored and
  loaded back for each value. `tools/prepare.py` turns them into `L360_IDCT_ST` (`core/include/l360_idct.h`):
  `fctiwz` + `stfiwx` to 64 integers on the stack, narrowed with the store's clamp once the block is done, so no load
  follows its store closely. The same switches apply (`movie: verify: N IDCT blocks compared, M values differ`).

Boot test 10 ran at 25 to 28 game frames in the village. Its log showed the game waiting for the GX decoder's thread
4.4 times a picture, 3.1 ms each, and the decoder busy 18 to 30 ms a picture. The host profile with `lhs=1` (300
frames of play in r100) showed where the rest went. The changes for boot test 11:

- When the game waits for the decoder (patch 0012, `gx_fifo.cpp`). The game's loop is built like the GameCube's:
  `Render()` draws the frame set up last time, the game's tasks then run while the graphics processor works, and
  `Render_done` waits for it (`GXDrawDone`). Patch 0009 had every thread going to sleep wait for the decoder. Every
  task of the game's scheduler ends its frame asleep (`TaskSleep`), so the first task after `Render()` waited until the
  decoder was through the whole picture, and the decoder never worked while the tasks ran. Now only a sleep with a
  draw-done queued waits: `tools/prepare.py` adds `re4_gx_draw_done_queued()` to `GXSetDrawDone`. Other sleeps hand
  over what the decoder finished. That includes the token `Render()` ends with, which nothing waits for.
  `RE4_GX_SLEEP_SYNC=1` brings back the old rule.
- The GX FIFO writes (patch 0012, `gx_internal.h` `queueFast`). `re4_gx_put_u8/u16/u32/f32` stored each value as
  bytes into a buffer, and `put()` and `queue()` copied them into the decoder's ring. That was 40 % of the game
  thread's modelled cost. Now the value goes straight into the ring when it fits before the ring's end, as a word
  (or a float) when aligned.
- Runs of FIFO writes. Each write still reloaded the ring position the write before had just stored, a
  load-hit-store per call (184,000 a frame). `tools/prepare.py` (`rewrite_gx_runs`) turns the GX library's runs into
  one call each (`re4_gx_fifo.h`): the register macros of `__gx.h` (BP, XF, CP), `GXBegin`, `GXCallDisplayList`,
  the matrix loads (`re4_gx_put_rows` copies the floats' bits as they are in memory) and the vertex functions of the
  game's `gx.h`. Floats at unaligned places are all stored before any is read back, so the Xenon stalls once for a
  vertex, not once per float. The decoder sees the same bytes: the host run's stream statistics are unchanged.
- The skinning loops (`CalcSk1_x`, `CalcSk1_x2`: CubeEvil4's C `Sk1Loop` for the paired-single assembly). Six
  conversions through memory a vertex, 136,000 load-hit-stores a frame. `tools/prepare.py` renames the loop
  `Sk1Loop_ref` and calls `core/runtime/l360_skin.c` in its place. It works through blocks of 32 vertices:
  integers to floats by `0x4B400000 + v`, results truncated by `fctiwz` + `stfiwx` into integers, and the store's
  clamp after the block. The bytes are the same. `L360_SKIN=0` uses CubeEvil4's loop; `L360_SKIN=2` runs both and
  compares them (`skin: verify: N vertices compared, M bytes differ`).
- The decoder (patch 0012, `gx_decode.cpp`):
  - A texture's key: the memo of texture keys lasts one chunk, so every texture a picture bound was hashed whole once a
    picture, 1.9 MB a picture. A texture over 2 KB now keeps its key while 16 samples of 32 bytes (and its last 32)
    stay the same, and is hashed whole again after 16 chunks.
  - `draw()` keeps the arrays of the draw before while neither its VAT's format nor an array register changed (a dozen
    lookups for each of 18,000 draws a picture).
  - The draw join compares three words instead of calling `memcmp`.
  - Its spin waits use `or 31,31,31` (the Xenon's low-priority hint) instead of nothing.

## The console's shaders

xost, the shader compiler vulkan4xenon runs on the console, takes floats alone: no integer arithmetic on the GPU,
no bitwise operations, no `texelFetch`, no helper function with an `if`. CubeEvil4's GX shaders compute the TEV in
integers, so patch 0004 adds a second generator (`GxVertexShaderXenos`, `GxFragmentShaderXenos`, built with
`LEON360_FLOAT_TEV`) that does the same arithmetic in floats holding whole numbers: a shift is a multiplication by
a power of two and a floor, a mask a `mod`, the 8-bit wrap `mod 256`. The CPU hands the shaders floats too: the pixel
block's integers and shifts (as the powers of two they divide by), the draw's matrix indices, and the vertices'
matrix indices as bytes (`R8G8B8A8_USCALED`). The fixed programs every picture needs (the EFB copy, the palette, the
depth peek) have float versions in `gx_fixed_shaders.h`.

Patch 0008 makes those shaders cheap for the Xenos (boot test 6: the GPU took 135 ms a picture in the first area).
The TEV works on colours normalised to 0..1, as the hardware's 8-bit units do, and keeps whole-number arithmetic for
the indirect texture stages alone. Terms that come to nothing are left out, each texture is sampled once, and a
register is read from the pixel block only when a stage reads its first value. Fog stays per pixel: the GameCube floors
the depth before its division, and per vertex fog came out several levels denser in the distance. Each EFB copy gets
a program of its own (`kCopyBodyX`, `#define`s of its mode, its filter, its half size) in place of one shader that
branched on all of them. Over all 18 PC replay pictures the old and new shaders differ by 0.55 levels at most on
average, and fewer than 0.03 % of pixels by more than 8. Uploads of textures above 16x16 lay their rows out as
xsdk's linear textures (4 KB aligned, a pitch of 64 texels), so vulkan4xenon draws the copy on the GPU, where it had
tiled it on the CPU at submit.

xost refuses a shader with "maximum recursion depth exceeded" when an expression nests too deeply. Writes to part of
a vector (`crd.xy += ...`, `v.x = ...`) and floors of floors feeding a texture read both nest, so the generator
builds each vector whole and folds such floors. A conditional (`?:`) becomes `mix(a, b, bool)`, as any branch stops
xost's optimiser.

`tools/shader_check.py` compiles every shader CubeEvil4's key list (`gx-programs.keys`, a whole run of the game)
makes, as the console would: glslang, then xost from xSDK's `xenos-toolchain`. Run it after changing the generator:

    python3 tools/shader_check.py --prep /opt/leon360-xsdk/work/prep

The console compiled each new shader as a picture first needed it: glslang took about 150 ms and xost about 100 ms
(boot test 6). `tools/shader_bundle.py` compiles them all on the PC instead, from the same key list and the copy
programs (`tools/shader_pack.cpp` makes the GLSL with the prepared tree's generator and compiles it with CubeEvil4's
own `CompileGlsl`, on the glslang version the console links):

    python3 tools/shader_bundle.py                      # /opt/leon360-xsdk/work/shader-pack
    python3 tools/build.py --profile xsdk --stage all --shader-bundle /opt/leon360-xsdk/work/shader-pack/l360_shader_bundle.c

It writes `vk-spirv.bin`, CubeEvil4's SPIR-V store as the big-endian console reads it, which the stage puts in
`game:\shaders\gx`, and `l360_shader_bundle.c`, vulkan4xenon's bundle of xost's output for each SPIR-V, which
`--shader-bundle` links into the xex (vulkan4xenon looks there first, by the SPIR-V's hash and size). Both come from
the generator, so rebuild them after any change to it or to glslang; a shader they lack still compiles on the
console. The store's keys are CubeEvil4's FNV-1a of the GLSL, which starts from 1469598103934665603, not the
standard basis that vulkan4xenon's hash uses.

## On the console

| File | What |
|---|---|
| `leon360.log` | the game's log, replaced at each start (written by a thread of its own, every second while the game loads, every 30 s in play) |
| `default.log` | xSDK's log: a fault's report, vulkan4xenon's lines |
| `leon360.env` | optional `KEY=VALUE` lines: `L360_ASPECT`, `L360_SCALE`, `L360_SHOTS`, `L360_DUMPS`, and CubeEvil4's `RE4_*` switches (the console's defaults: `RE4_DEBUG_HUD=0`, `RE4_ROOM_MENU=0`, `RE4_GX_THREADS=2`, `RE4_CPU_SKIP=2`, `RE4_CPU_SKIP_STATS=1`, `RE4_GX_VK_PART=0`, `RE4_DOF_AUTOFOCUS=0`, `RE4_GX_MAKE_MIPS=0`, `RE4_GX_DECODER_THREAD=1`); `L360_GX_DECODER_HW` (0..5, default 5) places the decoder's thread |
| `shaders\` | vulkan4xenon's compiled shaders (those not in the xex's bundle); `shaders\gx`: CubeEvil4's SPIR-V (`vk-spirv.bin`, staged from `tools/shader_bundle.py`) and each room's programs |
| `shots\` | when there: the shots and GX dumps above |

## Layout

| Range | What |
|---|---|
| 0x82000000.. | code, read-only data, data |
| 0x84000000..0x86FFFFFF | the GameCube's main memory (48 MB), a section of the program |
| 0x87000000.. | the rest of the program's data (ARAM, the game's tables) |

`docs/PLAN.md` explains why main memory sits at a 64 MB boundary.

## Licence

leon360 is a modified version of CubeEvil4 by Andiweli (https://github.com/Andiweli/CubeEvil4-Android) and is
under the same licence: GPL 3.0 or later with CubeEvil4's additional permission and terms (`LICENSE`).
