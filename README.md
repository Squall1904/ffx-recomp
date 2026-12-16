# FFX Recomp

A native PC version of **Final Fantasy X** (PS2, European release SCES-50490, with the International content: Dark Aeons,
Penance, Expert Sphere Grid). The game's code is translated to native x86-64 code and its graphics are drawn by your GPU,
aiming at a 1:1 experience of the original PS2 game, with fixes and options on top.

**No game files are included.** You need your own disc image of the European release. The game is built for your PC from
your disc the first time you set it up.

## How to play

**What you need**
- Your own `.iso` of *Final Fantasy X* (Europe, Australia), serial **SCES-50490**. Other versions (USA SLUS-20312, Japan) do not work.
- Windows 10 or 11, 64-bit, a processor with AVX2 (about 2015 or later), a graphics card with Vulkan or Direct3D 12,
  and about 3 GB of free space for the build.
- **Linux / Steam Deck:** works through Proton (tested with RecompLauncher on Linux). The first setup takes longer there
  (several minutes), only once and after updates.

**With RecompLauncher** (recommended)
1. Install FFX Recomp from RecompLauncher.
2. Give it your `.iso` when it asks. It checks the disc and builds the game for your PC (several minutes, only once and after updates).
3. Press Play: the FFX Recomp launcher opens with all the options (HD textures included); press Play there.
   In RecompLauncher's Big Picture mode the game starts at once, with your saved settings.

**Without RecompLauncher**
1. Download the newest `ffx-recomp-X.Y.Z-windows-x64.zip` from [Releases](https://github.com/Squall1904/ffx-recomp/releases) and unzip it anywhere (not in Program Files).
2. Put your `.iso` in `games\ffx`, or choose it in the launcher.
3. Run `FFX Recomp.exe` and press Play. The first Play builds the game for your PC.

Everything the game writes (memory card, settings, save states, logs, the build) is in the `recompdata` folder next to it.

## Highlights

- Up to 4x resolution, SMAA / FXAA / temporal anti-aliasing, 16:9, sharp text and menus.
- 50 Hz (original PAL speed) or 60 Hz.
- Spells, summons and effects are compiled ahead of time from your disc: no pauses the first time they appear.
- PCSX2 HD texture packs work as they are (see below).
- Xbox or PlayStation button icons (automatic by controller).
- Controller vibration, quick menu (F1 or L3 + R3), save states (F5 / F8), English and Portuguese menus.
- Supports Recomp Achievements (when the achievement list is live in RecompLauncher).

See `README.txt` in the release for all options and the list of fixes.

## HD textures

Packs made for PCSX2 work as they are: on the game's settings, choose the pack's `replacements` folder as "HD textures".
A texture the pack does not find by its PCSX2 name is looked for by its picture, so textures the game keeps in more than
one way still get their HD version.

Tested with **Final Fantasy X + International HD Textures** by **IceBullet** (Curse_Arms on GBAtemp):
[the author's page](https://gbatemp.net/threads/final-fantasy-x-international-hd-textures.626332/).
It is a third-party pack, not included and not made for FFX Recomp: download it from its author, and support the author there if you like it.

## Credits

- Engine: [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) by Samir Nuri and exoteric33 (MIT).
- Third-party parts and their licenses: `THIRD-PARTY-NOTICES.txt` in the release.

Final Fantasy X is a trademark of Square Enix. This project is not made, endorsed or supported by Square Enix or Sony.
