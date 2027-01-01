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
menus are those of your disc. The Japanese Final Fantasy X International (SLPS-25088) works too: English voices, and the
text in English or Japanese (Config, in the game's menu). As in Japan, circle confirms there and cross cancels.
Put it in games\ffx (any file name: the launcher finds the .iso that is one of these),
or keep it anywhere else and choose it in the launcher ("Disc image (.iso)").
The USA version (SLUS-20312) does not work with this build. The first Japanese one (2001, SLPS-25050) only gives its voices.


Which disc for what
-------------------
One disc gives the texts, the menus and the subtitles. Only Japanese voices need a second one.

  Texts in English                          SCES-50490
  Texts in French                           SCES-50491
  Texts in German                           SCES-50492
  Texts in Italian                          SCES-50493
  Texts in Spanish                          SCES-50494
  Texts in Japanese (or English)            SLPS-25088, International

  Voices in English                         on every one of those discs
  Voices in Japanese                        add SLPS-25050, the first Japanese disc, from 2001

Everything in Japanese, for example, is SLPS-25088 and SLPS-25050. Every disc of the texts has the Dark Aeons, Penance and the
Expert Sphere Grid.

All of it is under Discs, on the launcher's first screen, which finds the discs by itself in games\ffx and beside the one in use. "Copy the Japanese
voices to this PC" is needed once (about 1.1 GB, the films included): after it, that disc is not needed any more. The copy is for your own use: do not
share it. The voices can also be changed while you play: F1 > Game options. What has no voice on that disc, such as the Fayth in
the temples, is shown with its subtitles only. The scenes with the Dark Aeons came later and only exist with English voices:
"English Audio for Bonus Content", right below the voices, lets you hear them; off, they have subtitles only too.


How to play
-----------
Double-click "FFX Recomp.exe" (you can make a shortcut to it on the desktop). It opens on a campsite at dusk, made on your PC from your
own disc: the scene, the people and the sounds. There are Play, Discs, Mods and Settings, the language, and at the top left the volume of
the launcher's sounds (the game has its own volume). If you also have FINAL FANTASY X/X-2 HD Remaster on Steam, Play has that game's start
sound, read from your copy (it does not come with FFX Recomp, and nothing of it is kept); if not, a cry of the pyreflies from your disc. Until there is a disc, the launcher asks for one; while the game is being
prepared, it shows how far that is. Escape goes back, F1 or "?" explains a setting, and everything works with the mouse, the
keyboard or a controller.

With a controller (Xbox, PlayStation, Nintendo and others, also through Steam): the D-pad or the left stick goes from one thing to the
next and changes what is chosen, A / Cross confirms, B / Circle goes back, L1 / R1 (LB / RB) change the page, X or Y explains a setting,
and Start plays, on the first screen. The signs of its buttons show once it is used; "Button icons" and "Nintendo layout" count here too.

Settings has four pages:
- Game: volume, Skip films, Al Bhed subtitles, No random battles, cheats.
- Picture, in three parts. Display: window or full screen, the window's size, the picture's shape, frame rate, V-Sync,
  game speed, on-screen info. Look: preset, internal resolution, picture look, anti-aliasing, text and menus, texture detail,
  distant textures. HD: HD scenery (and, on slower cards, a button to make it all at once), HD 3D world, HD films (and a button to make
  them all at once), HD letters, HD textures.
- Controls: the keys, the button icons. The keys are those of the keyboard: choose a line, then press the new key there. A controller
  works as it is and has nothing to set.
- Advanced: graphics API, graphics card, building the game again ("Compile again", if something in recompdata was damaged), looking for a
  newer version on GitHub, and all settings back to the defaults.
Press the "?" beside a setting and it says what it does and how much it asks of the graphics card. On Look and HD it also shows a piece of
your last quick save (F5), enlarged, with each choice of that setting in turn (made on your PC the first time: about half a minute, and
only again after a new quick save). The languages are English, Portuguese, French, Spanish, German, Italian and Japanese.

The first time, Play builds the game for your PC before it starts: the game's program is read from your disc,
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
- R3 alone (the right stick pressed in): No random battles, on or off; a word on the screen says which.
- F2: picture look.   F3: picture shape.   F6, or L3 alone on a controller: game speed (fast forward: 1x, 2x, 4x and back to 1x;
  while faster only the music plays, at its usual speed; the voices and effects are silent, and films too).   F11: full screen.   « (the key left of Backspace): show FPS.
- Tutorials of the menus (for example the Sphere Grid one on the Al Bhed ship): Triangle / Y twice skips them too, on any
  page (not in Zanarkand and not in battles).
- Films (FMV): with "Skip films" on (launcher, Game page, or F1 > Game options; off by default), Triangle / Y twice ends the film.
  Nothing shows when a film starts; the first press shows "Press [button] again to skip" for 5 seconds. Off: films play to the end.

Cheats (launcher, and F1 › Game options while you play; off by default): Double AP, AP for the whole party (every character who has joined gets
the AP of the battle, fighting or not) and Double gil. The screen after a battle shows what you really get. And three for the hardest side quests:
- Lightning dodged by itself (Thunder Plains): the character steps aside for each bolt, and the game counts them as always.
- Butterfly hunt without a time limit (Macalania Woods): the clock stands still.
- Chocobo training: nothing hits you (Calm Lands): the birds and the balls go through you. The balloons are still yours to catch.
Tick any number of them in the list. Achievements earned with a cheat on count as casual.

No random battles (launcher, F1 › Game options and RecompLauncher, off by default): walk around without being stopped, as with the No Encounters armour.
The battles of the story stay, and achievements count as usual. While you play, R3 alone turns it on and off.

Al Bhed subtitles translated (launcher, F1 › Game options and RecompLauncher, off by default): Al Bhed speech shows already translated, in the
pink of learned letters, as with all 26 primers. Only what is shown changes: your save keeps the primers you found, and achievements count as usual.

Controls
- A controller works as it is (Xbox or PlayStation): Cross / A confirms and talks, Circle / B cancels and, held while
  moving, walks; Triangle / Y opens the menu (in battle: defend); L1 / R1 switch characters; L2 / R2 scroll the menus;
  Start pauses; Select zooms the Sphere Grid.
- Keyboard (the defaults): move W A S D (or the arrows), confirm Enter or Space, cancel / walk Backspace or Left Shift,
  menu Tab, Square F, L1 Q, R1 E, L2 Z, R2 C, pause Esc or P, Select M.
  Change them in the launcher (Settings > Controls: press a line, then the key) or in the quick menu ("Change keys").

Default settings (also restored by "Default settings" in the quick menu):
the preset for your PC (below), 16:9 (16:10 on a screen of that shape or squarer, and on the Steam Deck), full screen on, volume 100%, button icons Auto, show FPS off, show VRAM off, graphics card
Automatic. The resolution is on Auto: by your main screen's height (2x up to 900 lines, 3x up to 1200, 4x above) and by your graphics
card (at most 2x inside the processor or with less than 4 GB, at most 3x with less than 8 GB, a step more than the screen needs with
8 GB or more), and a step lower by itself if the card does not keep up.

Presets (launcher and F1 › Picture) set resolution, anti-aliasing, look, text, texture detail, distant textures, the HD options and
60 FPS at once. The launcher picks one the first time it opens, by your screen and your graphics card:
- Light: 2x, FXAA, sharp text, no HD. For graphics inside the processor and cards with less than 4 GB.
- Balanced: 3x, SMAA, HD scenery. For the other dedicated cards.
- Quality: 4x, SMAA, smooth distant textures, everything HD (scenery, 3D world, films) and 60 FPS. For cards with 8 GB or more.
- Steam Deck: 2x, FXAA, sharp text, HD scenery, a 16:10 picture: everything the Deck takes without giving anything up.
  Set the Deck's screen to 60 Hz (the ... button, Performance), or to 50 Hz when a European disc runs at Game speed PAL: at another rate the motion is uneven.
Until you change something, the preset goes with your PC: with another screen, another card, or a card that did not keep up, the launcher
picks again, tells you why, and can go back with one click. If the PC does not keep up with 60 FPS, or its card is not fast enough for
the HD 3D world, only that is turned off, and it says so too. In the list, the one that fits your PC says "recommended". Changing one of
its settings by hand shows Custom. Changed settings are marked with a dot in the launcher, and "Reset this page" puts only that page back
to the defaults.

HD scenery (launcher and F1 › Picture; in the Balanced, Quality and Steam Deck presets): the painted backgrounds and crowds made sharper on your PC, from your own game, by a
small neural network. A fast graphics card makes them as the room appears, and nothing is kept. On a slower one, integrated graphics and
the Steam Deck included, each one is made the first time you see it, in the time the game leaves free (a second or more; until then the
game's own picture shows), and kept in recompdata\cache\hd_scenery (about 3 MB each at 3x and 4x, less at 2x; the folder can be deleted,
they are made again). On those cards the launcher can also make all of them in one go: "All the HD backgrounds at once", on the HD
page. From 2x up. Where an HD texture pack has a picture, the pack's is used. Used from the next start of the game.
HD 3D world (launcher and F1 › Picture; in the Quality preset): the same for the textures of the 3D world: characters, floors, walls and
objects. They are made while you play, from your own game. Only with a fast dedicated graphics card; the dark screen before a
room can last up to 0.8 s longer. From 2x up. Where an HD texture pack has a picture, the pack's is used. It goes together with HD
scenery: turning it on turns that on too. The menus go with it: faces, windows and arrows. Used from the next start.
HD letters (launcher, HD page, and F1 › Picture): the game's letters, numbers, subtitles and damage numbers drawn again, sharp from 2x up,
as wide as the game's own. They come with any of the HD options until you choose yourself: PS2 (the game's own, whatever else is in HD), HD, or
HD, slim (narrower: the ones of version 1.0.13). Used at once.
HD films (launcher and F1 › Picture; in the Quality preset): the films on the disc are small (640 x 416), full of compression noise, and most of
them show stripes where something moves, because the disc mixes two pictures of the film in one. They are put back together, so fast
scenes stay whole, and the graphics card cleans each picture and makes it larger while the film plays: four times
on a very fast card (RTX 4090), twice on other dedicated cards. On integrated graphics they stay as they are. Used from the next start.
"All the HD films at once" (launcher, HD page, on Windows with a dedicated card) makes the films beforehand, four times as large,
and keeps them in recompdata\cache\hd_films (about 7 GB; the folder can be deleted). It takes about half an hour on an RTX 4090 and
hours on slower cards; stop when you like, the next time goes on from there. Then they play in HD with almost no work for the card.
(Four short films of another size are always made while they play.)
Texture detail (launcher and F1 › Picture, on by default): the last step brings out the detail inside the textures (walls,
clothes, the ground), without halos; light on the graphics card.
Distant textures (launcher and F1 › Picture): Smooth reads a texture seen small at four places, so floors and walls far away
stop shimmering (about +20% graphics work; used from the next start; in the Quality preset). Normal reads it once, like the console.

Show VRAM (launcher › Display, On-screen info, and F1 › Picture): a line in the corner with the video memory in use (the game's and the card's); under the
FPS box when Show FPS is on.

Graphics card (launcher › Advanced): Automatic uses the fastest one (on a laptop the dedicated card, even when Windows or the
NVIDIA panel would give the game the graphics inside the processor); or choose a card by name. If you choose the graphics inside
the processor while a dedicated card is there, the launcher asks before the game starts: play with it anyway, play with the
dedicated card (recommended), or go back.

Internal resolution (launcher › Look, and Resolution in the quick menu): Auto, or 1x (416 lines, the console's), 2x (832), 3x (1248: more than 1080p) or 4x (1664:
between 1440p and 4K). Higher is sharper but needs more from the GPU; if the game slows down, choose a lower one. Auto keeps some
of the card free for the heavy moments (spells, changes of camera): it gives 4x only to a fast one, and if the card cannot keep
up the game lowers the resolution one step by itself, says so, and remembers it. If you chose the resolution yourself and the card cannot keep up, it says once which
one to try (your choice is not changed).

Show FPS (launcher › Display, On-screen info, quick menu, or the « key): a small box in the top left corner with the frames per second, the frame time
and a line of the last frames. Green while the game keeps its own speed (50 FPS in the original 50 Hz), amber or red when it slows.

Frame rate (launcher › Display, and 60 FPS in F1 › Display; Unlocked in the Quality preset). Original: the pictures the game makes itself, 25 or 30 a
second by the speed below. Unlocked: new pictures in between, up to 60 a second, and everything moves more smoothly. The speed of
the game, the sound and the voices stay as they are. It takes about twice the work of the graphics card, and more of the
processor: for a dedicated card. The launcher warns when your card may not keep up, and if the game slows down while you play,
the new pictures stop by themselves. In the game it goes on and off at once. It is almost complete: small glitches may still appear
now and then.

Game speed (launcher › Display; only with the European discs). Final Fantasy X was made in Japan for televisions of 60 Hz (NTSC). Those in Europe
ran at 50 Hz (PAL), so the European version plays about 17% slower. Auto uses NTSC, the intended speed; some spoken lines may drift out
of step with the picture. PAL plays as it did in Europe. It suits a 60 Hz screen less: one picture in five is shown twice, so motion is
a bit uneven, and the game says so at the start (refresh_note = off in recompdata\savefiles\keys.ini turns that note off).
If you had played with an earlier version, the speed you had stays until you change it.

Display mode (launcher › Display): Full screen fills the screen, and other programs can come in front at once. Windowed is a window of the size
chosen below it (Resolution: the size and the picture's shape, 4:3, 16:9 or 16:10). F11 switches between the two. How finely the game itself
is drawn is "Internal resolution", on Look.

V-Sync (launcher and F1 › Display): only whole pictures go to the screen. It is on from the start, except on graphics cards that would make the game wait for the
screen (AMD in Windows): there the launcher shows Off (the quick menu calls it Auto), and On has it on all the same. Off is the least delay, but the picture can look
cut in two when it moves (tearing).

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

Mods
----
A mod changes the pictures of the game (characters, clothes, menus, portraits...), never your saves, the game itself or the achievements.
1. Put each mod in a folder of its own inside "mods", beside FFX Recomp.exe (Mods, on the launcher's first screen, opens it: "Mods folder").
2. There, switch Mods on. Each mod has its own switch there; F1 > Picture > Mods shows or hides them while you play.
Texture packs made for PCSX2 work as they are. Mods made for the HD Remaster do not: that is another game, with other files.
To make one, see mods\README.txt.

Folders
-------
- FFX Recomp.exe         the launcher: settings, building the game, Play.
- bin\                   the translator (eerecomp, vurecomp) and the game's libraries (SDL2, the shader compiler).
- sdk\                   what the build needs that is not from your disc: the engine (runtime library, headers), and where the
                         game's parts are on the disc (addresses only).
- compiler\              the C++ compiler (LLVM-MinGW) that builds the game on your PC: do not delete.
- games\ffx\             your .iso can go here.
- mods\                  mods go here, each in its own folder.
- recompdata\            everything the game and the launcher write (RecompLauncher uses the same folder):
    savefiles\           everything of yours, in one place (copy it to keep it):
      ffx.ps2            the memory card (the game's saves); backups in ffx.backups
      states\            the save states
      keys.ini           keys and options (the launcher and the quick menu write here)
      achievements.txt   the achievements you have had, for the one that needs all the others
      logs\              a log of each session (for troubleshooting)
    launcher.ini         the launcher's own choices (disc image, game speed, its own volume, graphics API, HD textures)
    build\               the game built for this PC (ps2run.exe) and build.log; in build\kept the ones built for the last two other
                         discs you used (about 540 MB each)
    cache\               the spells and effects compiled for this PC; made again if deleted. In cache\voices the Japanese voices
                         copied from their disc, in cache\launcher the launcher's campsite
  What an earlier version kept in savefiles\ or games\ffx is moved here when the launcher starts.

Nothing needs to be installed on the PC. Code the first start did not find (if any) is translated while the game runs, once.
FFX Recomp needs a processor with AVX2 (about 2015 or later).


What was added or changed in this recomp
----------------------------------------
Next version
- A new launcher: a campsite at dusk with its fire, wind and pyreflies, made on your PC from your own disc. The settings are in fewer pages, with the same options as
  before, and a controller can do everything the mouse and the keyboard can. While the game is prepared, the launcher itself shows how
  far it is.
- In a window the game can have a size of your choice, with the picture's shape.
- Frame rate and game speed are two settings now: Unlocked goes with either speed. With a European disc a new installation plays at the intended speed
  (NTSC); PAL is one press away, and whoever had chosen a speed keeps it.

1.0.17
- Steam Deck: the spells and effects are prepared while RecompLauncher sets the game up, and what is still missing is prepared when the game opens, before you play. A
  screen shows how far it is; a button plays at once. Until now this was done while you played, and the game slowed down for it.
- Fixed: with 60 FPS on, the game could close by itself, mostly on the way back from 2x or 4x speed (the ship under water with Rikku).
- Fixed: with 60 FPS on, changing the resolution in the quick menu (F1) could close the game.
- Fixed: a thin line down the middle of some faces in close-ups, with the HD 3D world on.
- Fixed: with Windows display scaling above 100% (125%, 150%...), the game's picture was made larger by Windows and looked blurred.
- Fixed: with Skip films on, skipping a film in its first second, while the screen is still black, made the scene after it run hurried and silent for a few seconds.
- Everywhere: while the quick menu (F1) is open, what is still being prepared goes on with the whole processor.
- The launcher's "All the HD scenery at once" is now "All the HD backgrounds at once": it makes the painted backgrounds, not the textures of the HD 3D world.

1.0.16
- The Japanese voices are heard in the films too: 38 of them. They were in English in 1.0.14 and 1.0.15. Your own picture and subtitles stay. Switched on or off
  while you play (F1 > Game options), the voices of a film change at once.
- If you copied the Japanese voices to your PC with an earlier version, that copy has no films in it: copy them once more (launcher, Discs), with their disc. Without
  that, everything else stays in Japanese, and the films in English.

1.0.15
- Less delay between a button and the picture: the buttons are read right before the game uses them, not a refresh earlier, and a finished picture waits only as long as
  your PC needs to show them evenly. With 60 FPS on, a hitch could leave the picture up to 68 ms behind the game for more than a minute: no longer.
- Fixed, on AMD cards in Windows: with V-Sync on (new in 1.0.14), many pictures never reached the screen when the card had much to do: uneven motion, and more delay.
  V-Sync has a new choice, Auto, which is the one from the start: off on those cards, as until 1.0.13, and on everywhere else. If the picture looks cut when it moves,
  choose On: it now loses fewer pictures.
- 60 FPS on a graphics card that is too slow for it: it now rests, as it already did when the game slowed down, instead of showing fewer pictures than the game itself makes.
- Steam Deck: the game says once, and the launcher too, that the screen at 50 Hz gives the smoothest motion with a European disc.
- Fixed: the subtitles of the films were missing in 16:9 and cut in half in 16:10. They are now where those of the other scenes are.
- Fixed: the black line under the names in the menus had small steps with the HD options on.
- With HD letters, the subtitles of the films have a smooth black border, as the other subtitles have. (Seen and solved first by x86ln on GitHub.)
- The words on the buttons of the airship's map (List, Input, Search) are drawn again, in the five languages of the European discs.
- HD 3D world can be turned on with a middle graphics card, in the launcher or in F1: its textures come in little by little. The presets still leave it off there.
- On Intel graphics in Linux, one way of drawing that stopped the game at the start is no longer used.

1.0.14
- Much lighter to draw, above all the big effects (Demi, Ultima, the summons): a third to a half less work for the graphics card, and the same picture.
- Smoother on slower processors: the drawing used to wait for the second showing of each picture, up to half of the time it had for the next one.
- Resolution on Auto leaves the graphics card room for the heavy moments: 4x only on a fast one, and a step down when there is no room left. Changing the
  resolution while you play no longer stops the picture for several seconds.
- Fixed: 60 FPS that switched itself off after one long stop, until the next start.
- Fixed, on AMD cards in Windows, in the first minutes after installing or updating: stops of up to a third of a second, and up to 10 GB of memory taken by the
  card's driver, so that the game could close on a PC without that much free.
- 16:9 and 16:10, real ones: the 3D scenes show more at both sides and nothing is stretched. In battle the menus and the turn order sit at the edges of the screen, the
  menus and shops fill it with a margin at each side, and the Sphere Grid shows more of itself. Painted backgrounds and films are cut a little at the top and the
  bottom to fill the screen. 16:10 is the shape of the Steam Deck's screen and of many laptops'. Launcher: Display > Picture shape; in the game: F3, or
  F1 > Display. 4:3 and Stretch are still there.
- The Japanese International disc (SLPS-25088) works: English voices, text in English or Japanese, 60 Hz, and everything else this version has. A mistake of that
  first edition is mended: the scene of Dark Valefor in Besaid could stop for good. The way back into Home, through the Al Bhed at its door, is closed as in Europe.
- Japanese voices, in the scenes and in battle, from your own copy of the first Japanese disc (2001, SLPS-25050), with the texts of any of the other discs. They are
  copied to your PC once. Launcher: Discs; in the game: F1 > Game options.
- The launcher has a Discs tab: the voices, the language of the texts, and which disc each one needs. Going back to a disc used before takes a second.
- Cross-save: memory card saves work with every disc. The English, French, German, Italian, Spanish and International discs now show, load and save over
  each other's saves. Each save keeps the name of the disc that made it, so it still opens there.
- Letters and numbers in HD drawn again, with the width, the shapes and the raised look of the game's own; now a choice of their own (HD letters: PS2, HD or HD,
  slim), used at once.
- The names on the map of the airship are drawn again too, and the icons of the items and of the equipment are in HD whichever controller you play with.
- Mods: a tab in the launcher and a folder, for mods that change the pictures of the game. Off by default.
- The launcher and the quick menu in Japanese.
- V-Sync, on by default, and fixed: on AMD cards in Windows the picture could look cut in two when it moved (tearing).
- No random battles: a new option beside the Al Bhed subtitles, which R3 turns on and off while you play. It does not touch the achievements.
- Three new cheats, for the hardest side quests: the lightning of the Thunder Plains, the butterfly hunt and the chocobo training. Off by default. Launcher: Game;
  in the game: F1 > Game options.
- A 42nd achievement, The Whole Story, for those who have all the others.
- Achievements that came with the wrong thing or at the wrong moment, set right: Wing Chaser, Nemesis, Monster Maker, Break the Limit, Hidden Treasures,
  Welcome to Luca, The Highroad, Temple Showdown, No Rest for the Wicked, The Mountain Pass and The Final Summoning.
- Fixed: after "Restart the game" (F1), or after loading an older quick save, the picture could stay smoothed, cut or with shadows of earlier pictures if a film
  had been shown before.
- The disc image is read by a thread of its own: a slow PC no longer stands still for a moment as a place loads.
- Fixed: choosing the disc of another language after the game was built. Play now builds the game again for that disc.
- Fixed: with Direct3D 12 and the HD films on, the game closed as soon as it started.
- Fixed: thin lines in the lists of items and beside the first logo, at 2x and up.
- Fixed: at 60 FPS, two letters of the title jumped for an instant as they came in.
- Fixed: after loading an older quick save (F8), a save made at a save sphere since then could show as an empty slot, and saving there
  replaced it without asking.
- Quick saves (F5) made with another language's disc no longer show up: they could stop the game. A quick save is the whole game as it
  was at that moment, so it only works with its own disc.

1.0.13
- 60 FPS: new pictures in between the game's own; the game's speed, sound and voices stay as they are.
- HD scenery: the painted backgrounds and crowds made sharper on your PC, from your own game.
  A fast graphics card makes them itself, as the room appears; on slower cards the launcher shows "All the HD backgrounds at once" under HD scenery (HD tab).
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
  The Xbox controller of the help pages is drawn in every language.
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
- Resolution up to 4x, anti-aliasing options (FXAA, temporal, SMAA), picture shapes 4:3 / 16:9 / 16:10 / stretch.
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
- Dragonfury3000, for the support and the original idea.
