# leon360

`leon360` builds the GameCube version of **Resident Evil 4** natively for the **Xbox 360**, as homebrew. It is not an emulator. It is built from the matching decompilation of the game, the way the Android port CubeEvil4 is, and its program runs on the Xbox 360's CPU, reading the game's data straight from your own disc image.

leon360 is based on CubeEvil4 by Andiweli, https://github.com/Andiweli/CubeEvil4-Android, and changes it for the Xbox 360. It is not CubeEvil4 and not made or supported by CubeEvil4's author, so report its problems here.

Nothing from the game is included here. You build the console program yourself, from the decompilation and your own disc.

## Status

**Early: disc 1 only, not yet playable on the console.** The port builds for big-endian PowerPC and starts under QEMU. It reads your disc image, loads the start-up files and runs the boot sequence up to the memory card check, but draws nothing yet. The Xbox 360 build (xSDK, with vulkan4xenon for the GPU) is the next step. Discs 2 and 3 come once disc 1 is playable.

## What you need

- An Xbox 360 that runs homebrew (RGH, JTAG or ABadAvatar).
- Your own copy of the GameCube **Resident Evil 4**, disc 1, as a plain, full-size `.iso` (for the US release, G4BE08). Don't use `.rvz`, `.ciso`, `.nkit` or any other compressed or trimmed image: open it in [Dolphin](https://dolphin-emu.org/), right-click the game, choose **Convert File...**, set **Format** to **ISO** and convert.
- The console program, `default.xex`, which you build yourself. See [docs/DEVELOPING.md](docs/DEVELOPING.md).

## Putting it on the console

Make a folder on the console's drive (for example `Apps\leon360`) and put `default.xex` and your disc 1 `.iso` in it. The `.iso` can have any name: leon360 finds it by its contents. Start `default.xex` from your dashboard.

Nothing is converted or extracted: the console reads the disc image as it is.

## Acknowledgements

- CubeEvil4 by Andiweli (https://github.com/Andiweli/CubeEvil4-Android), the native port of the decompilation that leon360 builds on.
- The authors of the Resident Evil 4 decompilation.
- The authors of xSDK and vulkan4xenon, which build and draw Xbox 360 homebrew.
- Capcom, for Resident Evil 4.

---

leon360 is not affiliated with or endorsed by Capcom or Nintendo. Your build is made from your own copy of the game: keep it to yourself, and never share your `default.xex` or your disc image.
