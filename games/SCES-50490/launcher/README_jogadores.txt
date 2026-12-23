FFX Recomp
==========

A native PC version of Final Fantasy X (PS2, Europe, with the International content: Dark Aeons, Penance,
Expert Sphere Grid; in English, French, German, Italian or Spanish, the language of your disc) made with
ps2-native-recomp: the game's code is translated to
native x86-64 code and its graphics are drawn by the GPU, with the fixes and additions listed below.

My idea was to make a 1:1 FFX Recomp as close as possible to the original PS2 version.

This download contains no part of the game. The game's code is translated and compiled on your PC, from your own disc,
the first time you play (and again after an update).

You must have your own European .iso of Final Fantasy X, in any of its five languages: English SCES-50490,
French SCES-50491, German SCES-50492, Italian SCES-50493 or Spanish SCES-50494. The game's dialogue, subtitles and
menus are those of your disc.
Put it in games\ffx (any file name: the launcher finds the .iso that is a European Final Fantasy X),
or keep it anywhere else and choose it in the launcher ("Disc image (.iso)").
Other versions (for example the USA SLUS-20312) do not work with this build.


How to play
-----------
Double-click "FFX Recomp.exe" (you can make a shortcut to it on the desktop). Its window has four tabs: Game (the disc image:
the .iso in games\ffx, or click it to choose one in another folder; volume, Al Bhed subtitles, cheats), Picture (preset,
picture look, anti-aliasing, picture shape, resolution, text and menus, texture detail, distant textures, full screen, Show FPS,
Show VRAM, refresh rate), Controls (keys, button icons) and Advanced (graphics API, graphics card, HD textures, extract
textures, the 60 Hz tip). On the right it says what the setting in focus does and costs, the video memory of your choices, and
the resolution recommended for your graphics card. The flag at the top right chooses the language (English, Portuguese,
French, Spanish, German, Italian); next to the version, "Check for updates" looks on GitHub for a newer one. At the bottom: "Play", and "Compile again" (builds the game again from
the disc, if something in recompdata was damaged). Tab / Shift+Tab or Page Up / Page Down change the tab.

The first time, a small window builds the game for your PC before it starts: the game's program is read from your disc,
translated to C++ and compiled with the compiler that comes with the game, and then the code of every spell, skill, summon,
overdrive and effect on the disc is compiled too (a few minutes on a fast PC, more on a slower one: it uses every processor
core; about 1 GB in recompdata). This happens once, and again after an update: after it, no spell makes the game wait.
"Skip and play" (once the game itself is built) leaves the effects for later: they are then compiled the first time they appear.

With RecompLauncher
- Install FFX Recomp from RecompLauncher and give it your .iso when it asks: it checks the disc and builds the game
  ("Building the game for your PC from your disc"; this builds the game's program only, about half a minute on Windows).
  Then its Play opens this launcher, with all the options (HD textures included): press Play there. The first time, Play
  compiles the spells, summons and effects from your disc (about 2 minutes, with progress), or press "Skip and play": the
  game starts at once and they are compiled in the background while you play (low priority, "Compiling effects 120/563" in
  the bottom right corner; each one is used as soon as it is ready, and what is done is kept if you close the game).
  In RecompLauncher's Big Picture mode the game starts at once, with your saved settings, and the effects are compiled in
  the background the same way.
  Your memory card and settings are backed up after each session.
- Linux / Steam Deck: FFX Recomp works through Proton (tested with RecompLauncher on Linux). The first setup takes
  longer there (several minutes), only once and after updates.

During the game
- F1, or L3 + R3 on the controller: the quick menu (save/load states, game speed, volume, Game options ›, Picture ›,
  Controls ›, Default settings, Restart the game, quit). With a controller it shows the controller's buttons; L1 / R1 (or Tab)
  change the language. "Restart the game" goes back to the start of the game, as if switched on again (press it twice;
  what is not saved is lost; the memory card and achievements are kept).
- F5: quick save state.   F8: load the last one. In the quick menu (F1), Quick load picks an older one (left / right),
  with a small picture of the moment it was saved.
- F2: picture look.   F3: picture shape.   F6, or L3 alone on a controller: game speed (fast forward: 1x, 2x, 4x and back to 1x;
  sound muted while faster).   F11: full screen.   « (the key left of Backspace): show FPS.
- Tutorials of the menus (for example the Sphere Grid one on the Al Bhed ship): Triangle / Y twice skips them too, on any
  page (not in Zanarkand and not in battles).
- Films (FMV): press Triangle / Y to skip. "Press [button] to skip" shows in the bottom right corner for 3 seconds when a
  film starts; the first press shows "Press [button] again to skip", and a second press within 5 seconds ends the film.

Cheats (launcher, and F1 › Game options while you play; off by default): Double AP, AP for the whole party (every character who has joined gets
the AP of the battle, fighting or not), Double gil, All Al Bhed Primers (added to your save). Tick any number of them in the list. Achievements
earned with a cheat on count as casual.

Al Bhed subtitles translated (launcher, F1 › Game options and RecompLauncher, off by default): Al Bhed speech shows already translated, in the
pink of learned letters, as with all 26 primers. Only what is shown changes: your save keeps the primers you found, and achievements count as usual.

Controls
- A controller works as it is (Xbox or PlayStation): Cross / A confirms and talks, Circle / B cancels and, held while
  moving, walks; Triangle / Y opens the menu (in battle: defend); L1 / R1 switch characters; L2 / R2 scroll the menus;
  Start pauses; Select zooms the Sphere Grid.
- Keyboard (the defaults): move W A S D (or the arrows), confirm Enter or Space, cancel / walk Backspace or Left Shift,
  menu Tab, Square F, L1 Q, R1 E, L2 Z, R2 C, pause Esc or P, Select M.
  Change them in the launcher ("Controls": click a line, press the key) or in the quick menu ("Change keys").

Default settings (also restored by "Default settings" in the quick menu):
picture look Sharp, anti-aliasing SMAA, stretch, text and menus Sharpest, texture detail on, distant textures normal,
full screen on, volume 100%, button icons Auto, show FPS off, show VRAM off, graphics card Automatic, refresh rate 50 Hz
(the original European speed; launcher only), resolution Auto: by your main screen's height (2x up to 900 lines, 3x up to
1200, 4x above), and at most 2x on a graphics chip inside the processor (laptops, Steam Deck). On a small screen (Steam Deck)
the game starts on the Light preset (2x, FXAA, sharp text).

Presets (launcher and F1 › Picture): Light (2x), Balanced (3x) and Quality (4x) set resolution, anti-aliasing, look and text at
once; the one that fits your card says "recommended". Changing one setting by hand shows Custom. Changed settings are marked
with a dot in the launcher, and "Reset this tab" puts only that tab back to the defaults.

Texture detail (launcher and F1 › Picture, on by default): the last step brings out the detail inside the textures (walls,
clothes, the ground), without halos; light on the graphics card.
Distant textures (launcher and F1 › Picture): Smooth reads a texture seen small at four places, so floors and walls far away
stop shimmering (about +20% graphics work; used from the next start). Normal (the default) reads it once, like the console.

Show VRAM (launcher and F1 › Picture): a line in the corner with the video memory in use (the game's and the card's); under the
FPS box when Show FPS is on.

Graphics card (launcher › Advanced): Automatic uses the fastest one (on a laptop the dedicated card, even when Windows or the
NVIDIA panel would give the game the graphics inside the processor); or choose a card by name. If you choose the graphics inside
the processor while a dedicated card is there, the launcher asks before the game starts: play with it anyway, play with the
dedicated card (recommended), or go back.

Resolution (launcher and quick menu): Auto, or 1x (the console's) to 4x (1440p / 4K). Higher is sharper but needs more from the
GPU; if the game slows down, choose a lower one. On Auto, if the card cannot keep up the game lowers the resolution one step
by itself, says so, and remembers it. If you chose the resolution yourself and the card cannot keep up, it says once which
one to try (your choice is not changed).

Show FPS (launcher, quick menu, or the « key): a small box in the top left corner with the frames per second, the frame time
and a line of the last frames. Green while the game keeps its own speed (50 FPS in the original 50 Hz), amber or red when it slows.

50 Hz on a 60 Hz screen: one picture in five is shown twice, so motion is a bit uneven. The game says so at the start; for
smoother motion choose 60 Hz in the launcher, or set the screen to 50 Hz if it can. "Tip for 60 Hz screens" in the launcher
turns that note off.

Button icons (launcher and quick menu): Auto, PlayStation or Xbox. Auto shows PlayStation buttons with a DualShock or
DualSense, and Xbox buttons with any other controller (or none); it changes when you plug in another controller.
With Xbox icons the game's buttons, the controller on the help pages and the R1 / R2 marks of the battle order list
(on the right) are shown as Xbox ones (RB, RT, ...).

Anti-aliasing (launcher and quick menu)
- Off; Edges (FXAA): smooths the staircase along edges; Temporal (TAA): steadies edges that flicker when the
  camera moves; Edges + temporal.
- SMAA (the default): finds the edges by their shape and blends only across them, so edges are smoother than with FXAA and textures and
  text stay sharp. SMAA + temporal adds the temporal smoothing. It shows most at 1x to 3x; at 4x and up the picture is
  already supersampled. It costs a little GPU time (about 50 MB of video memory at 4x).


HD textures
-----------
In the launcher click "HD textures" and choose the folder of a texture pack. The left arrow turns them off.
Packs are not included: they are large (a full FFX pack is about 8 GB) and made by other people.
- Packs made for PCSX2 work as they are: choose their "replacements" folder (.dds or .png files named by PCSX2).
- To make your own: turn on "Extract textures (for HD packs)" and play; every texture the game draws is saved as a .png in
  games\ffx\textures_dump (with a list, textures_index.tsv). Copy that folder, replace the .png files you want with bigger ones
  (2x, 4x or 8x, same picture shape) and choose it as the pack.
The new pictures are read while the game runs: one that is not ready yet is drawn with the game's own texture for a moment.
When a texture of the game is not found in the pack by its PCSX2 name (the game can keep the same picture in more than one
way in its video memory), it is looked for by its picture among the pack's textures of the same size: the first time this
takes a few seconds in the background, then it is kept in your temp folder (ps2-hd-looks).

Tested with: "Final Fantasy X + International HD Textures" by IceBullet (Curse_Arms on GBAtemp):
  https://gbatemp.net/threads/final-fantasy-x-international-hd-textures.626332/
Unzip it and choose its "replacements" folder. It is a third-party pack, not part of FFX Recomp and not made for it:
download it from its author's page, and support the author there if you like it.

Folders
-------
- FFX Recomp.exe         the launcher: settings, building the game, Play.
- bin\                   the translator (eerecomp, vurecomp) and the game's libraries (SDL2, the shader compiler).
- sdk\                   what the build needs that is not from your disc: the engine (runtime library, headers), and where the
                         game's parts are on the disc (addresses only).
- compiler\              the C++ compiler (LLVM-MinGW) that builds the game on your PC: do not delete.
- games\ffx\             your .iso can go here.
- recompdata\            everything the game and the launcher write (RecompLauncher uses the same folder):
    savefiles\           everything of yours, in one place (copy it to keep it):
      ffx.ps2            the memory card (the game's saves); backups in ffx.backups
      states\            the save states
      keys.ini           keys and options (the launcher and the quick menu write here)
      logs\              a log of each session (for troubleshooting)
    launcher.ini         the launcher's own choices (disc image, refresh rate, graphics API, HD textures)
    build\               the game built for this PC (ps2run.exe) and build.log
    cache\               the spells and effects compiled for this PC; made again if deleted
    textures_dump\       the textures saved by "Extract textures"
  What an earlier version kept in savefiles\ or games\ffx is moved here when the launcher starts.

Nothing needs to be installed on the PC. Code the first start did not find (if any) is translated while the game runs, once.
FFX Recomp needs a processor with AVX2 (about 2015 or later).


What was added or changed in this recomp
----------------------------------------
1.0.12
- Faster battle entries: the big "X" at the start of story battles (about 2 000 lines over the whole picture) is drawn only
  where each line is: about a third less graphics time at 4x on a fast card, and weak graphics chips no longer stall or reset there.
- Faster zoomed copies of the picture (boss entries, glow and blur effects) and faster field backgrounds on weak graphics
  chips.
- Nearly every shape is drawn with the lighter program: their mipmap settings choose the same filter at every pixel anyway
  (about 4 to 7% less graphics time on weak graphics chips). The picture is the same to the pixel.
- Textures the game sends again with the same bytes are no longer sent to the graphics card.
- Graphics card on Auto: a laptop's dedicated card is used even when Windows gives the game the graphics inside the processor;
  choosing the processor's graphics by hand on such a PC asks first (play with it, or with the dedicated card).
- HD texture packs: no more flash (a picture with the wrong textures) or drop when the space for the pack's pictures on the
  graphics card fills up; new pictures only take the place of the oldest ones.

1.0.11
- All five European discs work: English (SCES-50490), French (SCES-50491), German (SCES-50492), Italian (SCES-50493)
  and Spanish (SCES-50494). The game is in your disc's language; the launcher sees which disc it is and builds the game for it.
  Each language keeps its own saves, as on the PS2 (a save shows up only with the disc it was made with). The Xbox controller of
  the help pages is drawn in every language.
- The skip hint no longer shows at the Al Bhed Compilation Spheres (they are not tutorials).
- Achievements: "A Bigger Board" unlocks right after you confirm the Expert Sphere Grid, and "Listen to My Story" when
  the FINAL FANTASY X logo appears after New Game (both used to wait for the first battle).

1.0.10 (the full list is in the release notes on GitHub)
- Battles and heavy effects need less from the graphics card on AMD graphics like the Steam Deck's (a battle about 24% less,
  Zanarkand's effects about 17% less in our tests), with the same picture to the pixel.
- The source code is public (on GitHub), and this download holds no picture taken from the game: the controller of the help
  pages and the R1 / R2 boxes of the battle order list are found from your own disc.

1.0.9
- Six languages for the launcher and the quick menu (English, Portuguese, French, Spanish, German, Italian); the game's own
  dialogue stays in English (this disc's language).
- Smoother battle entries: the versions of the drawing program that battles need are prepared when the game starts, so the
  first battles no longer stop for a moment while they are built.
- Less work for the graphics card (about 20 to 45% less in our tests, depending on the scene): helps the Steam Deck and weaker cards.
- Launcher in tabs with presets, costs and a recommendation for your card; quick menu in pages; Restart the game; game
  options and cheats in the quick menu; Texture detail (on) and Distant textures; Show VRAM; graphics card choice; check for
  updates; even frame pacing; skip menu tutorials.

Graphics
- Tidus no longer disappears in the Besaid Cloister of Trials lift scene (the lift's floor was missed by one rounding bit).
- Tidus' necklace and earrings silver again (they were blue: back faces were not culled by the lighting program).
- Fog, clouds and skies no longer show a grid of thin lines at 2x and higher resolutions.
- Pause screen at full resolution (it was the 512x416 picture enlarged), with the game's own darkening.
- Menus and text: sharp, smooth contours at high resolution (no staircase edges).
- Hair against 2D backgrounds: no grey "boards" around the tips.
- Underwater: no pixelation, no doubled characters in underwater battles, no coloured line at the bottom.
- Minimap lines drawn smooth at high resolution.
- Black square at the top left of the battle transition (shattering screen) fixed.
- CGI movies smoothed at high resolution (they were blocks of 4x4 pixels).
- HD texture packs stay on for the whole session (they used to be lost after Tidus' name screen until the game was restarted).
- Resolution up to 4x, anti-aliasing options (FXAA, temporal, SMAA), picture shapes 4:3 / stretch.
- Xbox button icons (Auto / PlayStation / Xbox), including the help pages' controller and the battle order list.
- RecompLauncher: one-click setup from your disc, settings on the game's page, save backups, and Recomp Achievements
  (achievements appear once the game's list is live in RecompLauncher; unlocks after loading a save state count as casual).

Performance
- Every spell, skill, summon and overdrive on the disc is translated on the first start (the launcher finds and unpacks
  them on the disc), so none of them makes the game wait while you play.
- The compiler comes with the game (compiler folder): on a PC without one, new code used to stop the game for good.

Controller and menu
- Vibration works, with the strength and length the game asks for (also after loading a save state).
- Quick menu redesigned, also opened with L3 + R3 (even pressed exactly together), with a "Default settings" entry and
  a Volume bar (0 to 100%, in steps of 10; kept in keys.ini).
- 60 Hz: the European game ran at 50 Hz, about 17% slower than the USA one (the game counts frames, not seconds).
  The launcher's refresh rate option ("Refresh rate" / "Frequência de atualização") can run it at 60 Hz: the speed of the
  USA version, with the full PAL picture (no lines cut). 50 Hz (the default) is the original European speed: voices and
  animations stay in step in long scenes.
- Frame rate: the game draws a new picture every second refresh (25 a second at 50 Hz, 30 at 60 Hz), as on the console;
  a picture every refresh would make the whole game run twice as fast. The window still shows a picture every refresh
  (50 or 60 a second, as PCSX2 does), at even intervals, so movement does not stutter.
- Launcher (FFX Recomp.exe): the picture options, the refresh rate, the graphics API (Vulkan, the default, or Direct3D 12: the same
  picture; if the game does not start, try the other), HD textures, Play and Compile again; starts the game without a console
  window and finds the .iso by itself (or uses the one you choose in another folder).

Source code and license
-----------------------
The code FFX Recomp is built from is on GitHub (github.com/Squall1904/ffx-recomp). It is source-available, not open source:
you may read it, build it and play it, share this official download, and send fixes as pull requests. Sharing changed
versions or builds, or using it commercially, needs permission. The details are in LICENSE.txt.

Special thanks
--------------
- VCKing, for all the testing on the Steam Deck.
- TigaxPT, for his help with the project from the very beginning, including testing on Linux.
