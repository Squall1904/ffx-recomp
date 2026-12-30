# Building FFX Recomp from source

This builds the same release zip that is published (`FFX Recomp.exe`, the translator and the engine's SDK), then tests it the
way a new player would: it prepares the game from your disc and runs it for a moment without a window. Windows 10/11, 64-bit.

Nothing from the game is in this repository. The game's code, its vector unit programs and its pictures are read from your own
disc image while building.

## What you need

- Your own disc image of *Final Fantasy X* (Europe, Australia), serial SCES-50490. Its SHA-1 is in `games/SCES-50490/game.toml`.
- Git for Windows (Git Bash), Python 3.8 or newer, CMake and Ninja.
- LLVM-MinGW (UCRT, x86_64): `winget install MartinStorsjo.LLVM-MinGW.UCRT`, or set `LLVM_MINGW` to its folder.
- The engine's libraries, downloaded by the engine's own scripts with fixed versions and SHA-256 (Git Bash, in
  `framework/engines/ps2-native-recomp`):

      bash scripts/fetch_sdl2.sh
      bash scripts/fetch_wgpu.sh
      bash scripts/fetch_dxc.sh

- The compiler that goes into the release (the game is compiled with it on the player's PC), at `deps/llvm-mingw`:

      bash framework/ps2/scripts/copy_compiler.sh deps "<your LLVM-MinGW folder>"
      bash framework/ps2/scripts/trim_compiler.sh deps/compiler
      mv deps/compiler deps/llvm-mingw

## Build

Put your disc image at `iso/Final Fantasy X (Europe, Australia).iso` (or set `FFX_ISO` to its path). Then, in Git Bash, at the
top folder of this repository:

    bash games/SCES-50490/scripts/gerar_recomp.sh

It runs these steps:

1. Checks the disc (SHA-1).
2. Makes the vector unit programs from your disc (`games/SCES-50490/recomp/vu1.txt` says where each one is in the game's
   program, with no game bytes), and translates and builds the game with the engine (`scripts/port.sh` in the engine).
3. Makes the release SDK (`games/SCES-50490/scripts/make_sdk.sh`): the engine's runtime, headers and host objects, the translator,
   the game's entry addresses and the VU recipe. No game code goes in it.
4. Builds the launcher (`games/SCES-50490/launcher/launcher.cpp`).
5. Makes the release folder and zip (`framework/common/scripts/package.py` with `games/SCES-50490/package.json`). It refuses disc
   images, saves, settings and logs.
6. Tests the release like a new player: `FFX Recomp.exe --prepare` from your disc, then 1500 frames without a window.

The result is in `games/SCES-50490/output/FFX Recomp`, with the zip next to it. The logs are in `games/SCES-50490/registos`.

## Build on GitHub (no disc)

GitHub Actions can build the release zip from the code in this repository (`.github/workflows/release.yml`). It needs no disc:
nothing from the game goes into the zip.

- By hand: open **Actions**, **Release zip**, **Run workflow**, and write the tag or branch to build, for example `v1.0.12`.
  The zip is at the bottom of the run's page, with `build.txt` (its SHA-256 and the commit it was built from).
- For a new version: push the tag (`v` and the text in `games/SCES-50490/release/VERSION`) before making the release. The
  zip is then also put on a **draft** release, which only people who can change this repository see. The workflow never
  publishes. When the tag already has a release, it leaves that release alone.

To check that a zip was built by GitHub: `gh attestation verify <zip> --repo Squall1904/ffx-recomp`. For a build started by
hand, the attestation names the commit of the workflow. `build.txt` names the commit of the source.

It does not translate, build or test the game. That needs the disc and stays on the developer's PC: steps 1, 2 and 6 above.
Test the draft's zip with your disc before you publish it.

The same build on your own PC, without a disc. Leave out `deps/llvm-mingw`: when it is missing, the script makes it.

    bash games/SCES-50490/scripts/gerar_recomp.sh --no-disc

## Build and play on a Mac

There is no Mac release: the game is built on your own Mac, from your own disc image. It runs natively (Apple's compiler, Metal
through wgpu-native), without the launcher. This is separate from the Windows release above.

**The easy way**

1. Download this repository (Code > Download ZIP), unzip it and put the folder where it can stay.
2. Double-click `Install on a Mac.command`. It offers to install what is missing (Apple's Command Line Tools, and `cmake`, `ninja`
   and `sdl2` from [Homebrew](https://brew.sh)), asks for your disc image, and builds the game.
3. Open `FFX Recomp.app`, which it makes in the same folder. It can be dragged to the Dock.

macOS stops a downloaded file like this one the first time. Either open System Settings > Privacy & Security and choose Open Anyway,
or open the Terminal, type `bash` and a space, drag the file into the window and press Return.

The app is only for your own Mac, and it uses the folder and the disc image where they are. If you move either, or update the
repository, open `Install on a Mac.command` again: only what changed is compiled. Your saves are in the folder's `recompdata`: when
you update by downloading the ZIP again, move `recompdata` into the new folder first. When the app does not start, the log is
`recompdata/savefiles/logs/app.txt`.

**With the Terminal**

What the installer does can also be done by hand. It needs:

- Xcode or its Command Line Tools (`xcode-select --install`), and from [Homebrew](https://brew.sh): `brew install cmake ninja sdl2`.
- A disc image of one of the European discs (SCES-50490 to SCES-50494) or of the Japanese International one (SLPS-25088).
- About 1 GB of free space besides the disc image.

At the top folder of this repository:

    bash games/SCES-50490/scripts/build_mac.sh "<your disc image>.iso"
    bash games/SCES-50490/scripts/play_mac.sh

The first script downloads wgpu-native (fixed version and SHA-256, the engine's `fetch_wgpu.sh`), translates and compiles the game,
and then compiles the spells, summons and effects. With `--skip-effects` it leaves those out, and each one is compiled when it is
first seen in the game, with a short wait. Keep the compiler installed: the game uses it for code it has not seen before. After an
update of this repository, run the script again: only what changed is compiled. The logs are in `games/SCES-50490/build/mac/logs`.

The settings are in the game's menu (F1, or both sticks pressed in). Saves are in `recompdata/savefiles`.

Tested on an M4 Mac mini with macOS 27 and the Japanese International disc. **Not tested:** the European discs, Macs with an
Intel processor, and the HD scenery, 3D world and films. Not there on a Mac: the launcher and what only it does (the Japanese
voices, mods, making the HD films, achievements).

## Where things are

| Folder | What it is |
|--------|------------|
| `framework/engines/ps2-native-recomp` | The engine (translator, runtime, renderer), with the changes made for FFX Recomp. Its README covers other games and the web build. |
| `framework/common` | Translations and the packaging and disc-check scripts, shared with other recomps. |
| `framework/ps2` | PS2 scripts: the compiler scripts and the scripts that draw our button icons. |
| `games/SCES-50490` | Final Fantasy X: settings (`game.toml`), entry addresses, the 16:9 patch, the launcher, our own icons, achievements and art, the release files and the build scripts. |

## Notes

- The Xbox-style controller on the help pages and the RB/RT boxes in the battle's turn list use two reference pictures taken
  from the game's textures (`any-00002653.ref.png`, `any-00002213.ref.png`). They are not in this repository. Without them those
  two pictures stay as the game draws them; the other Xbox icons work the same.
- Some comments and the build log are in Portuguese.
- `games/SCES-50490/public_source.json` lists what goes into this repository (`framework/common/scripts/public_source.py`).
