# leon360

`leon360` builds the GameCube version of **Resident Evil 4** natively for the **Xbox 360**, as homebrew. It is not an emulator. It is built from the matching decompilation of the game, the way the Android port CubeEvil4 is, and its program runs on the Xbox 360's CPU, reading the game's data straight from your own disc image.

leon360 is based on CubeEvil4 by Andiweli, https://github.com/Andiweli/CubeEvil4-Android, and changes it for the Xbox 360. It is not CubeEvil4 and not made or supported by CubeEvil4's author, so report its problems here.

Nothing from the game is included here. You build the console program yourself, from the decompilation and your own disc.

## Status

**Early: disc 1 only, being tested on the console.** It starts on the Xbox 360 with sound and controller, and plays from the logos and title into the first area with the right picture, close to full speed once past the opening part. The new-game movie now looks and sounds right, but it played slowly, and the game froze on a black screen right after it. The build after that test goes after both and has not been seen on a console yet. A white screen that some window light gives is still being tracked down. Discs 2 and 3 come once disc 1 is playable.

## Picture

The game is drawn at twice the GameCube's resolution and shown in 16:9 at 720p: the rows the GameCube version shows between its widescreen black bars fill the whole screen. To change that, put a text file named `leon360.env` next to `default.xex` with one or both of these lines:

- `L360_ASPECT=4:3`: the GameCube's whole 4:3 picture, with black bars at the sides.
- `L360_SCALE=1`: the GameCube's own resolution, lighter on the console.

The graphics effects come ready-made with `default.xex` and its `shaders` folder. The console keeps notes there too, so an area you have been to before gets its effects ready before they show. When you update, copy the whole new folder over the old one, so the new files replace the old ones and the console's notes stay.

Where the console can't keep up, the game leaves out a picture now and then rather than slowing down.

## What you need

- An Xbox 360 that runs homebrew (RGH, JTAG or ABadAvatar).
- Your own copy of the GameCube **Resident Evil 4**, disc 1, as a plain, full-size `.iso` (for the US release, G4BE08). Don't use `.rvz`, `.ciso`, `.nkit` or any other compressed or trimmed image: open it in [Dolphin](https://dolphin-emu.org/), right-click the game, choose **Convert File...**, set **Format** to **ISO** and convert.
- The console program, `default.xex`, which you build yourself. See [docs/DEVELOPING.md](docs/DEVELOPING.md).

## Putting it on the console

Make a folder on the console's drive (for example `Apps\leon360`) and put `default.xex` and your disc 1 `.iso` in it. The `.iso` can have any name: leon360 finds it by its contents. Start `default.xex` from your dashboard.

While leon360 is being tested, pressing both sticks in (the left and right stick clicks together) saves what is on the screen, and the GameCube frame behind it, into a `shots` folder next to `default.xex`, for when something looks wrong. Each one costs a short pause.

Nothing is converted or extracted: the console reads the disc image as it is.

## Controls

The Xbox 360 controller stands in for the GameCube controller, each button in the GameCube button's place:

| Xbox 360 | GameCube |
|---|---|
| A, B, X, Y | A, B, X, Y |
| Start | Start |
| D-pad | D-pad |
| Left stick | Control stick |
| Right stick | C stick |
| Left trigger, left bumper | L |
| Right trigger | R |
| Right bumper, Back | Z |

The controller rumbles when the game's would.

## Acknowledgements

- CubeEvil4 by Andiweli (https://github.com/Andiweli/CubeEvil4-Android), the native port of the decompilation that leon360 builds on.
- The authors of the Resident Evil 4 decompilation.
- The authors of xSDK and vulkan4xenon, which build and draw Xbox 360 homebrew.
- Capcom, for Resident Evil 4.

---

leon360 is not affiliated with or endorsed by Capcom or Nintendo. Your build is made from your own copy of the game: keep it to yourself, and never share your `default.xex` or your disc image.
