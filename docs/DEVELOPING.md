# Building leon360

leon360 is built from three sources: the Resident Evil 4 decompilation, CubeEvil4 (which carries the decompilation and
its native runtime), and this repository's tools, runtime pieces and patches. None of the game's code is in this
repository: the build takes it from your CubeEvil4 checkout and changes it with scripted rules.

## What you need

- Windows with WSL, and the CTR360-XSDK distro (or any Linux) with:
  - the xSDK toolchain (`powerpc-xsdk-elf-` GCC 15) in `/opt/ctr360-xsdk/toolchain`;
  - Debian's `powerpc-linux-gnu` GCC and `qemu-ppc`, for the big-endian test build;
  - Python 3, `patch`, `ninja`.
- A checkout of CubeEvil4-Android at the commit `deps.txt` names, in `/opt/leon360-xsdk/deps/CubeEvil4-Android`.
- Your own Resident Evil 4 disc 1 as a plain `.iso`.

## Steps

1. `console/xsdk/deps.sh` makes leon360's own checkouts of xSDK, vulkan4xenon and glslang-xenon in
   `/opt/leon360-xsdk/deps`, at the commits `deps.txt` names, with `console/xsdk/patches` applied, and builds their
   libraries (glslang through `console/xsdk/glslang/CMakeLists.txt`, for the console: shaders are compiled there).
2. `tools/prepare.py --ce4 <CubeEvil4> --out /opt/leon360-xsdk/work/prep` prepares the sources:
   - CubeEvil4's `port/tools/whole_prepare.py` writes the game tree with CubeEvil4's patches, except the ones that
     only hold on little-endian hosts (`SKIP_CE4`);
   - leon360's rules move the game's fixed GameCube addresses into the Xbox 360's address space (`RE4_GC`,
     `RE4_PHYS`), widen the game's folded pointer checks (`(u32) p - 0x80000000 <= 0x02FFFFFF`) to the moved range
     and add a few explicit returns;
   - CubeEvil4's runtime is copied and `patches/port/*.patch` are applied to it (CubeEvil4's GPL code: MEM1 in the
     program image, reading the disc image, the xSDK platform, and 0004 its Vulkan renderer on vulkan4xenon).
3. `tools/build.py --profile host|xsdk --stage all` compiles every module and links them statically
   (`tools/link_modules.py`): the 114 game modules CubeEvil4 loads as shared libraries become one program.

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
(`GX verify: ... 0 differ`). `RE4_GX_THREADS=2` converts on two vertex threads, as the console does.

The `xsdk` profile is the console's `default.xex`. Besides the game it builds CubeEvil4's GX renderer (`RENDER` in
`tools/build.py`, `core/render`) and links vulkan4xenon and glslang. `console/xsdk/main.cpp` runs the threads: the
game, the picture (`core/render/l360_render.cpp`: each chunk of GX work the core finishes is drawn and shown 4:3 in
1280 x 720), the sound (the core's 32 kHz stereo resampled to xsdk's 48 kHz frames) and the controller (the first
connected one as GameCube controller 1).

## Profiling

`tools/profile` counts where the big-endian host spends its instructions, per thread and per function:

    tools/profile/build_qemu.sh            # QEMU 10 with plugins and the counting plugin, in /opt/leon360-xsdk/tools-src
    qemu-ppc -plugin libtbprof.so,out=prof/run,mark=0x<l360_profile_mark> build-host/leon360_host ...
    tools/profile/tbprof_report.py build-host/leon360_host prof/run.0 prof/run.1 --frames 660

The plugin writes its counts each time the program calls `l360_profile_mark` (when the player is free and when
`L360_STOP_AFTER_FREE` ends the run), so the report covers gameplay alone. Counts leave out stalls (load-hit-stores,
cache misses), which on the Xenon cost more than the instructions around them.

## The console's shaders

xost, the shader compiler vulkan4xenon runs on the console, takes floats alone: no integer arithmetic on the GPU,
no bitwise operations, no `texelFetch`, no helper function with an `if`. CubeEvil4's GX shaders compute the TEV in
integers, so patch 0004 adds a second generator (`GxVertexShaderXenos`, `GxFragmentShaderXenos`, built with
`LEON360_FLOAT_TEV`) that does the same arithmetic in floats holding whole numbers: a shift is a multiplication by
a power of two and a floor, a mask a `mod`, the 8-bit wrap `mod 256`. The CPU hands the shaders floats too: the pixel
block's integers and shifts (as the powers of two they divide by), the draw's matrix indices, and the vertices'
matrix indices as bytes (`R8G8B8A8_USCALED`). The fixed programs every picture needs (the EFB copy, the palette, the
depth peek) have float versions in `gx_fixed_shaders.h`.

`tools/shader_check.py` compiles every shader CubeEvil4's key list (`gx-programs.keys`, a whole run of the game)
makes, as the console would: glslang, then xost from xSDK's `xenos-toolchain`. Run it after changing the generator:

    python3 tools/shader_check.py --prep /opt/leon360-xsdk/work/prep

## On the console

| File | What |
|---|---|
| `leon360.log` | the game's log, replaced at each start (written when the game waits, so the drive stays free) |
| `default.log` | xSDK's log: a fault's report |
| `leon360.env` | optional `KEY=VALUE` lines, CubeEvil4's `RE4_*` switches (the console's defaults: `RE4_GX_THREADS=2`, `RE4_CPU_SKIP=2`, `RE4_CPU_SKIP_STATS=1`) |
| `shaders\` | vulkan4xenon's compiled shaders; `shaders\gx`: CubeEvil4's SPIR-V and each room's programs |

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
