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

1. `console/xsdk/deps.sh` makes leon360's own xSDK checkout (`/opt/leon360-xsdk/deps/xsdk`) with
   `console/xsdk/patches` applied, and builds its libraries.
2. `tools/prepare.py --ce4 <CubeEvil4> --out /opt/leon360-xsdk/work/prep` prepares the sources:
   - CubeEvil4's `port/tools/whole_prepare.py` writes the game tree with CubeEvil4's patches, except the ones that
     only hold on little-endian hosts (`SKIP_CE4`);
   - leon360's rules move the game's fixed GameCube addresses into the Xbox 360's address space (`RE4_GC`,
     `RE4_PHYS`) and add a few explicit returns;
   - CubeEvil4's runtime is copied and `patches/port/*.patch` are applied to it (CubeEvil4's GPL code: MEM1 in the
     program image, reading the disc image, the xSDK platform).
3. `tools/build.py --profile host|xsdk --stage all` compiles every module and links them statically
   (`tools/link_modules.py`): the 114 game modules CubeEvil4 loads as shared libraries become one program.

The `host` profile is a big-endian PowerPC Linux program that runs under QEMU without a picture, with the same
address layout as the console:

    L360_LOG=run.log qemu-ppc build-host/leon360_host --data <folder with the .iso> --frames 3000

`RE4_PAD_SCRIPT` drives the pads (`"START@300 A@400-3000/40"`), `L360_AUDIO_OUT=out.wav` records the sound.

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
