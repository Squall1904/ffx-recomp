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
Double-click "FFX Recomp.exe" (you can make a shortcut to it on the desktop). Its window has five tabs: Game (the disc image:
the .iso in games\ffx, or click it to choose one in another folder; volume, Skip films, Al Bhed subtitles, cheats), Picture (preset,
resolution, HD scenery (and, on slower cards, a button to make it all at once), HD 3D world, HD films (and a button to make them all at once), HD textures, anti-aliasing, picture look, text and menus, texture detail, distant
textures), Display (frame rate, full screen, picture shape, Show FPS, Show VRAM), Controls (keys, button icons) and Advanced (graphics
API, graphics card). The three small bars beside an option say how much it asks of the graphics card: little, some or
a lot. On the right it says what the setting in focus does and costs, the video memory of everything that is on (an estimate), and
the resolution recommended for your graphics card; in the Picture and HD tabs also a piece of your last quick save (F5), enlarged, with
each choice of that setting in turn (made on your PC the first time you open the tab: about half a minute, and only again after
a new quick save). The flag at the top right chooses the language (English, Portuguese,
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
  Display ›, Controls ›, Default settings, Restart the game, quit). With a controller it shows the controller's buttons; L1 / R1 (or Tab)
  change the language. "Restart the game" goes back to the start of the game, as if switched on again (press it twice;
  what is not saved is lost; the memory card and achievements are kept).
- F5: quick save state.   F8: load the last one. In the quick menu (F1), Quick load picks an older one (left / right),
  with a small picture of the moment it was saved.
- F2: picture look.   F3: picture shape.   F6, or L3 alone on a controller: game speed (fast forward: 1x, 2x, 4x and back to 1x;
  while faster only the music plays, at its usual speed; the voices and effects are silent, and films too).   F11: full screen.   « (the key left of Backspace): show FPS.
- Tutorials of the menus (for example the Sphere Grid one on the Al Bhed ship): Triangle / Y twice skips them too, on any
  page (not in Zanarkand and not in battles).
- Films (FMV): with "Skip films" on (launcher, Game tab, or F1 > Game options; off by default), Triangle / Y twice ends the film.
  Nothing shows when a film starts; the first press shows "Press [button] again to skip" for 5 seconds. Off: films play to the end.

Cheats (launcher, and F1 › Game options while you play; off by default): Double AP, AP for the whole party (every character who has joined gets
the AP of the battle, fighting or not), Double gil. The screen after a battle shows what you really get. Tick any number of them in the list.
Achievements earned with a cheat on count as casual.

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
the preset for your PC (below), stretch, full screen on, volume 100%, button icons Auto, show FPS off, show VRAM off, graphics card
Automatic. The resolution is on Auto: by your main screen's height (2x up to 900 lines, 3x up to 1200, 4x above) and by your graphics
card (at most 2x inside the processor or with less than 4 GB, at most 3x with less than 8 GB, a step more than the screen needs with
8 GB or more), and a step lower by itself if the card does not keep up.

Presets (launcher and F1 › Picture) set resolution, anti-aliasing, look, text, texture detail, distant textures, the HD options and
60 FPS at once. The launcher picks one the first time it opens, by your screen and your graphics card:
- Light: 2x, FXAA, sharp text, no HD. For graphics inside the processor and cards with less than 4 GB.
- Balanced: 3x, SMAA, HD scenery. For the other dedicated cards.
- Quality: 4x, SMAA, smooth distant textures, everything HD (scenery, 3D world, films) and 60 FPS. For cards with 8 GB or more.
- Steam Deck: 2x, FXAA, sharp text, HD scenery: everything the Deck takes without giving anything up.
Until you change something, the preset goes with your PC: with another screen, another card, or a card that did not keep up, the launcher
picks again, tells you why, and can go back with one click. If the PC does not keep up with 60 FPS, or its card is not fast enough for
the HD 3D world, only that is turned off, and it says so too. In the list, the one that fits your PC says "recommended". Changing one of
its settings by hand shows Custom. Changed settings are marked with a dot in the launcher, and "Reset this tab" puts only that tab back
to the defaults.

HD scenery (launcher and F1 › Picture; in the Balanced, Quality and Steam Deck presets): the painted backgrounds and crowds made sharper on your PC, from your own game, by a
small neural network. A fast graphics card makes them as the room appears, and nothing is kept. On a slower one, integrated graphics and
the Steam Deck included, each one is made the first time you see it, in the time the game leaves free (a second or more; until then the
game's own picture shows), and kept in recompdata\cache\hd_scenery (about 3 MB each at 3x and 4x, less at 2x; the folder can be deleted,
they are made again). On those cards the launcher can also make all of them in one go: "All the HD scenery at once", in the Picture
tab. From 2x up. Where an HD texture pack has a picture, the pack's is used. Used from the next start of the game.
HD 3D world (launcher and F1 › Picture; in the Quality preset): the same for the textures of the 3D world: characters, floors, walls and
objects. They are made while you play, from your own game. Only with a fast dedicated graphics card; the dark screen before a
room can last up to 0.8 s longer. From 2x up. Where an HD texture pack has a picture, the pack's is used. It goes together with HD
scenery: turning it on turns that on too. The menus go with it: faces, windows and arrows. Used from the next start.
With HD scenery on, at 2x and up, the game's letters, numbers, subtitles and damage numbers are drawn again too, sharp at any size.
HD films (launcher and F1 › Picture; in the Quality preset): the films on the disc are small (640 x 416), full of compression noise, and most of
them show stripes where something moves, because the disc mixes two pictures of the film in one. They are put back together, so fast
scenes stay whole, and the graphics card cleans each picture and makes it larger while the film plays: four times
on a very fast card (RTX 4090), twice on other dedicated cards. On integrated graphics they stay as they are. Used from the next start.
"All the HD films at once" (launcher, HD tab, on Windows with a dedicated card) makes the films beforehand, four times as large,
and keeps them in recompdata\cache\hd_films (about 7 GB; the folder can be deleted). It takes about half an hour on an RTX 4090 and
hours on slower cards; stop when you like, the next time goes on from there. Then they play in HD with almost no work for the card.
(Four short films of another size are always made while they play.)
Texture detail (launcher and F1 › Picture, on by default): the last step brings out the detail inside the textures (walls,
clothes, the ground), without halos; light on the graphics card.
Distant textures (launcher and F1 › Picture): Smooth reads a texture seen small at four places, so floors and walls far away
stop shimmering (about +20% graphics work; used from the next start; in the Quality preset). Normal reads it once, like the console.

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

Frame rate (launcher › Display): 50 Hz (the original), 60 FPS or 60 Hz. The last two are not the same thing.
60 FPS (also in F1 › Display; in the Quality preset): the game draws 25 pictures a second and shows each one twice. This
makes new pictures in between, one for each refresh of a 60 Hz screen, and everything moves more smoothly. The speed of the
game, the sound and the voices stay as they are. It takes about twice the work of the graphics card, and more of the
processor: for a dedicated card. The launcher warns when your card may not keep up, and if the game slows down while you play,
the new pictures stop by themselves. In the game it goes on and off at once. It is almost complete: small glitches may still appear
now and then.
60 Hz: the whole game runs 20% faster, at the speed of the USA version. It costs the graphics card very little, so it suits integrated
graphics on a 60 Hz screen, but the dialogues can get out of sync.

50 Hz on a 60 Hz screen: one picture in five is shown twice, so motion is a bit uneven. The game says so at the start; for
smoother motion choose 60 FPS or 60 Hz in the launcher, or set the screen to 50 Hz if it can. The line refresh_note = off in
recompdata\savefiles\keys.ini turns that note off.

Button icons (launcher and quick menu): Auto, PlayStation, Xbox, Nintendo or Keyboard. Auto shows what you are playing with: PlayStation buttons with a DualShock or
DualSense, Nintendo ones with a Switch Pro Controller or Joy-Cons, Xbox buttons with any other controller, and your own keys when you play with the keyboard;
it changes by itself as you change. With an HD option on, the PlayStation ones are drawn in HD.
With Xbox icons the game's buttons, the controller on the help pages and the R1 / R2 marks of the battle order list
(on the right) are shown as Xbox ones (RB, RT, ...).
Nintendo layout (launcher and F1 › Controls, on by default; only for a Nintendo controller or Nintendo icons): A, on the right,
confirms and B cancels, as in the game's Switch version. Off: the button at the bottom (B) confirms.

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
- To make your own: create a text file called env.txt in recompdata\savefiles with the line PS2_TEX_DUMP=C:\MyTextures (a folder
  of yours) and play; every texture the game draws is saved there as a .png (with a list, textures_index.tsv). Delete env.txt when
  you have them. Copy that folder, replace the .png files you want with bigger ones (2x, 4x or 8x, same picture shape) and choose
  it as the pack.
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
    launcher.ini         the launcher's own choices (disc image, 50 or 60 Hz, graphics API, HD textures)
    build\               the game built for this PC (ps2run.exe) and build.log
    cache\               the spells and effects compiled for this PC; made again if deleted
  What an earlier version kept in savefiles\ or games\ffx is moved here when the launcher starts.

Nothing needs to be installed on the PC. Code the first start did not find (if any) is translated while the game runs, once.
FFX Recomp needs a processor with AVX2 (about 2015 or later).


What was added or changed in this recomp
----------------------------------------
1.0.13
- 60 FPS: new pictures in between the game's own; the game's speed, sound and voices stay as they are.
- HD scenery: the painted backgrounds and crowds made sharper on your PC, from your own game.
  A fast graphics card makes them itself, as the room appears; on slower cards the launcher shows "All the HD scenery at once" under HD scenery (HD tab).
- HD 3D world: the textures of characters, floors, walls and objects made sharper on your PC while you play, and those of the menus.
- The game's letters, numbers, subtitles and damage numbers drawn again, sharp at any size, with HD scenery on.
- HD films: the films cleaned and made larger by the graphics card, while they play or all at once beforehand (launcher).
- The prompts show your own keys when you play with the keyboard. PlayStation buttons in HD with an HD option on.
- Presets with everything in them: Light (no HD), Balanced (HD scenery), Quality (everything HD and 60 FPS) and Steam Deck. The launcher
  picks yours the first time, by your screen and graphics card.
- Fixed: large shadows with stripes at 2x and up, such as Anima's.
- The AP and gil cheats show what you really get on the screen after a battle. The cheat that added all the Al Bhed Primers is gone
  ("Al Bhed subtitles translated" does it without touching your save or achievements).
- At 2x and 4x speed the music plays on at its usual speed (it was silent). Voices, effects and films stay silent.
- The launcher and the quick menu have a Display page. In the launcher, 50 Hz, 60 FPS and 60 Hz are one choice there ("Frame rate").
- "Extract textures" is no longer in the launcher: see "HD textures" above for those who make packs.
- Skip films is now an option (launcher, Game tab, and F1 > Game options), off by default: turn it on if you used to skip them.
  The "Press [button] to skip" note at the start of every film is gone.
- Nintendo button icons, and the Nintendo layout (A on the right confirms, as in the Switch version; can be turned off).
- Fixed: skies and far backgrounds that shimmered at 2x and up (small squares in one picture, smooth in the next), such as the sky
  inside Sin and Zanarkand behind the battles on the highway.
- Fixed: thin pieces of characters that flickered between two faces, such as the tip of Kimahri's hair in the campfire scene.
- Smooth outlines on the painted scenery at 2x and up (the crowd in the stadium, statues, railings, the airship): the layers were cut
  in stairs of whole console pixels, now they follow the painted outline. Part of "Text and menus" (Sharp and Sharpest).
- Painted scenery is lighter to draw (stadium 16.1 to 12.8 ms a picture on the graphics chip inside a desktop Ryzen at 2x).
- Boss battle entries need far less from the graphics card: the big "X" (about 1 900 lines of light that all cross one spot) is
  added up many lines at a time (the heaviest pictures: about 20 to 7 ms on an RTX 4090 at 4x, 64 to 48 ms on the graphics chip
  inside a desktop Ryzen at 2x). The picture is the same, bit for bit.
- HD texture packs: a room opens with its textures in place, and without drops: the pack's pictures are read while the screen is still dark.
- HD texture packs: the line down the middle of Tidus' face in close-ups is gone (the pack's own files stay as they are).
- HD texture packs: textures the game keeps changing a little (the letters of the subtitles, for example) no longer
  flicker between the game's picture and the pack's.
- Quick saves (F5) no longer stop the picture (they took 50 to 100 ms; now 5 to 7 ms). Your older ones still load; the new ones do
  not load in older versions.
- No stop when the game loads a part of its program for the first time.
- The sound starts again cleanly after fast forward, a loaded quick save or a skipped film.
- Launcher: the Picture and HD tabs compare each option's choices in a picture of your own game (your last quick save, F5), enlarged. The
  pictures are made on your PC when you open the tab; none comes with the game.
- Launcher: the VRAM box, "Auto" and the recommended resolution are those of the graphics card you choose.
- Launcher: three small bars beside each option show how much it asks of the graphics card; the VRAM box adds up everything that is on, before the
  first play too.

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
