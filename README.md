# FFX Recomp

**[Watch the trailer](https://youtu.be/1octkxx7dMU)** (YouTube, 4K 60 FPS)

A native PC version of **Final Fantasy X** (PS2, European release, with the International content: Dark Aeons, Penance,
Expert Sphere Grid), **in any of its five languages: English, French, German, Italian or Spanish**. The game's code is
translated to native x86-64 code and its graphics are drawn by your GPU,
aiming at a 1:1 experience of the original PS2 game, with fixes and options on top.

**No game files are included.** You need your own disc image of the European release, or of the Japanese International one. The game is built for your PC from
your disc the first time you set it up.

## How to play

**What you need**
- Your own `.iso` of the European *Final Fantasy X*, in any of its five languages: English **SCES-50490**, French **SCES-50491**,
  German **SCES-50492**, Italian **SCES-50493** or Spanish **SCES-50494**. The Japanese *Final Fantasy X International*
  (**SLPS-25088**) works too, with English voices and the text in English or Japanese.
- **For Japanese voices (optional):** your own `.iso` of the first Japanese *Final Fantasy X* (2001, **SLPS-25050**), besides one of the discs above. Only its voices are used, and only once:
  the launcher copies them to your PC.
- **Why not the USA disc?** It doesn't have the extra content (Dark Aeons, Penance, Expert Sphere Grid). The European discs do, so those
  are the ones this project uses. The USA disc (SLUS-20312) does not work.
- Windows 10 or 11, 64-bit, a processor with AVX2 (about 2015 or later), a graphics card with Vulkan or Direct3D 12,
  and about 3 GB of free space for the build.
- **Linux / Steam Deck:** works through Proton (tested with RecompLauncher on Linux). The first setup and the first Play take
  longer there, only once and after updates.

**With RecompLauncher** (recommended)
1. Install FFX Recomp from RecompLauncher.
2. Give it your `.iso` when it asks. It checks the disc and builds the game for your PC (about half a minute on Windows, only once
   and after updates).
3. Press Play: the FFX Recomp launcher opens with all the options (HD textures included); press Play there. The first time, it
   compiles the spells, summons and effects from your disc (about 2 minutes, with progress), or press "Skip and play": the game
   starts at once and they are compiled in the background while you play ("Compiling effects 120/563" in the corner).
   In RecompLauncher's Big Picture mode the game starts at once, with your saved settings, and the effects are compiled in the
   background the same way.

**Without RecompLauncher**
1. Download the newest `ffx-recomp-X.Y.Z-windows-x64.zip` from [Releases](https://github.com/Squall1904/ffx-recomp/releases) and unzip it anywhere (not in Program Files).
2. Put your `.iso` in `games\ffx`, or choose it in the launcher.
3. Run `FFX Recomp.exe` and press Play. The first Play builds the game for your PC.

Everything the game writes (memory card, settings, save states, logs, the build) is in the `recompdata` folder next to it.

## Highlights

- **English or Japanese voices**, with the texts of any of the discs above, changed at any moment.
- **Cross-save between every disc:** the English, French, German, Italian, Spanish and Japanese International discs show, load
  and save over each other's memory card saves. Start in one language and go on in another.
- **Saves of the Steam version, both ways:** bring your saves of FINAL FANTASY X/X-2 HD Remaster here and take yours back there, in the
  launcher (Game tab). Nothing is written over without a copy.
- **Real 16:9 and 16:10:** the 3D scenes show more at both sides, and nothing is stretched. 16:10 is the shape of the Steam Deck's screen.
  The original 4:3, or 4:3 stretched to fill the screen, are still there (F3).
- **60 FPS (optional):** new pictures in between the game's own; the speed of the game, the sound and the voices stay as they are. For a
  dedicated graphics card. Almost complete: small glitches may still appear.
- **HD (optional):** the painted scenery, the textures of the 3D world, the menus and the films are made sharper on your PC, from your
  own game, by small neural networks on your graphics card. The letters, numbers and subtitles are drawn again and stay sharp at any
  size. The 3D world needs a fast graphics card (on a middle one its textures come in little by little), and the films a dedicated one.
- **Five languages:** play with the English, French, German, Italian or Spanish disc, with the game's dialogue, subtitles
  and menus in your disc's language. The launcher sees which disc it is and builds the game for it.
- Up to 4x resolution, SMAA / FXAA / temporal anti-aliasing, sharp text and menus.
- 50 Hz (original PAL speed) or 60 Hz (the whole game 20% faster, as in the USA version).
- Spells, summons and effects are compiled ahead of time from your disc: no pauses the first time they appear.
- Al Bhed subtitles translated (optional): Al Bhed speech shows already translated (in pink, as with all primers), without touching your save's primers.
- PCSX2 HD texture packs work as they are (see below).
- **Mods (optional):** a tab in the launcher and a folder for mods that change the pictures of the game: characters, clothes, menus, portraits. Each one has its own switch.
- Xbox, PlayStation or Nintendo button icons (automatic by controller), or your own keys when you play with the keyboard. The Nintendo
  layout (A confirms) is an option.
- Controller vibration, quick menu (F1 or L3 + R3), save states (F5 / F8), restart the game from the quick menu.
- Launcher and quick menu in English, Portuguese, French, Spanish, German, Italian and Japanese.
- The launcher compares the choices of each picture option in a picture of your own game (your last quick save), made on your PC.
- The launcher shows how heavy each option is for the graphics card, and the video memory of everything that is on.
- Presets (Light 2x, Balanced 3x, Quality 4x, Steam Deck): the launcher picks the one for your PC the first time it opens, and says so if it has to change it; Texture detail; Show FPS / Show VRAM.
- Game speed (fast forward) 2x to 4x from the quick menu, or F6 / L3 on a controller to go round 1x, 2x, 4x; the music keeps its usual speed.
- Quick load in the quick menu: choose any of your quick saves, with a picture of each.
- Skip menu tutorials with Triangle / Y twice, and films too with "Skip films" on (off by default).
- No random battles (off by default): walk around without being stopped, as with the No Encounters armour. R3 turns it on and off while you play, and achievements count as usual.
- Cheats in the launcher and the quick menu (off by default): Double AP, AP for the whole party, Double gil, and three for the hardest side quests: the lightning of the Thunder Plains dodged by itself, the butterfly hunt without a time limit, and a chocobo training where nothing hits you.
- Supports Recomp Achievements: 42 of them, the last one for those who have all the others.

See `README.txt` in the release for all options and the list of fixes.

## Saves of the Steam version

The Steam version keeps the same save as the PlayStation 2, so a save goes on in either game. In the launcher (Game tab), while the game is
closed:

- **Import** puts the Steam version's saves on the memory card, its automatic save too. Load them in the game's own menu.
- **Export** takes the card's saves to the Steam version. A save that came from there goes back to its own file; a new one gets the next
  free file, and never the automatic save's. Close the Steam game first.
- A save is only written over by the same game played on, as far as the two saves show it. When they do not show it clearly both are kept:
  a save of a game's first hours, one that is many hours further on, one you went on from in both games, another game under the same number.
  With **Played on in both** you can choose to keep the newest of two that went on from the same save.
- Both kept means a copy more each time. The launcher names those that are certainly an earlier state of a save that stays, and offers to
  remove them.
- Saves of two PCs can be brought here in turn: each folder keeps its own place for a save.
- Damaged saves are left out. What is written over or removed is copied before, to `savefiles\ffx.steam-backups`. Nothing is ever deleted
  there.

The folder is found by itself (`Documents\SQUARE ENIX\FINAL FANTASY X&X-2 HD Remaster\FINAL FANTASY X`); the launcher can also use another
one.

## HD textures

Packs made for PCSX2 work as they are: on the game's settings, choose the pack's `replacements` folder as "HD textures".
A texture the pack does not find by its PCSX2 name is looked for by its picture, so textures the game keeps in more than
one way still get their HD version.

Tested with **Final Fantasy X + International HD Textures** by **IceBullet** (Curse_Arms on GBAtemp):
[the author's page](https://gbatemp.net/threads/final-fantasy-x-international-hd-textures.626332/).
It is a third-party pack, not included and not made for FFX Recomp: download it from its author, and support the author there if you like it.

## Mods

Put each mod in a folder of its own inside `mods`, beside `FFX Recomp.exe`, and switch it on in the Mods tab of the launcher. Mods only change pictures:
your saves, the game itself and the achievements stay the same. Mods made for the HD Remaster do not work here. To make one, see `mods\README.txt`.

## Source code

The code FFX Recomp is built from is in this repository: the engine with the changes made for FFX Recomp
(`framework/engines/ps2-native-recomp`), the launcher (`games/SCES-50490/launcher`), the build and packaging scripts, and the
game's settings (entry addresses, the 16:9 and 16:10 patches, our own icons and achievement art). Nothing from the game is in it.
`BUILDING.md` explains how to build it.

It is source-available, not open source: you may read it, build it and play it, and send fixes as pull requests. Sharing
changed versions or builds, or using it commercially, needs permission. The details are in `LICENSE`.

## Special thanks

- **VCKing**, for all the testing on the Steam Deck.
- **TigaxPT**, for his help with the project from the very beginning, including testing on Linux.
- **Dragonfury3000**, for the support and the original idea.

## Credits

- Engine: [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) by Samir Nuri and exoteric33 (MIT).
- Third-party parts and their licenses: `THIRD-PARTY-NOTICES.md` (in a release: `THIRD-PARTY-NOTICES.txt`).

Final Fantasy X is a trademark of Square Enix. This project is not made, endorsed or supported by Square Enix or Sony.
