# FFX Recomp 1.0.13

**New**
- **A preset for your PC, from the first start:** the launcher looks at your screen and your graphics card and picks one. Each can be changed, and
  so can every option in it.
  - **Light:** 2x, no HD. Graphics inside the processor, cards with less than 4 GB, and small ones of 4 GB such as the GTX 1050.
  - **Balanced:** 3x and HD scenery. The other dedicated cards.
  - **Quality:** 4x, everything HD (scenery, 3D world, films) and 60 FPS. Cards with 8 GB or more.
  - **Steam Deck:** 2x and HD scenery, everything the Deck takes without giving anything up. On a Deck (LCD or OLED).

  If you come from an older version and never left a preset, you get the new one of the same kind. What you changed by hand stays. If the PC does
  not keep up with a preset, the launcher goes to the one below (or only turns off 60 FPS or the HD 3D world), says why, and can go back with one click.
- **60 FPS (option):** the game draws 25 pictures a second and shows each one twice. This makes new pictures in between, one for
  each refresh of a 60 Hz screen: characters, camera, effects, text windows and the painted scenery all move at 60. The speed of the game, the
  music, the voices and the lip movement stay as they are. In the launcher's new Display tab, F1 > Display and RecompLauncher; in the game it goes
  on and off at once. It needs about twice the work of the graphics card, and more of the processor: it is for a dedicated card. The launcher
  warns when your card may not keep up, and if the game slows down while you play, the new pictures stop by themselves. Almost complete: small glitches may still appear.
- **HD scenery (option):** the painted backgrounds and crowds made sharper on your own PC, from your
  own game, by a small neural network. A fast graphics card makes each one as the room appears, and nothing is written to the disc. On a slower
  one, integrated graphics and the Steam Deck included, they are made beside the game and kept for the next time; the game's own picture shows until then. From 2x up. Where an HD texture pack has a
  picture, the pack's is used. In the launcher's HD tab, F1 > Picture and RecompLauncher; used from the next start of the game.
- **HD 3D world (option):** the same for the textures of characters, floors, walls and objects, while you play. Only with a fast
  dedicated graphics card; the dark screen before a room can last up to 0.8 s longer. Same places, next start. The menus go with it: faces,
  windows and arrows.
- **Letters, numbers and subtitles in HD:** with HD scenery on, at 2x and up, the game's text is drawn again and stays sharp at any size. The damage
  numbers in battle too.
- **HD films (option):** the films on the disc are small (640 x 416), full of compression noise, and most of them show stripes
  where something moves: three of every five pictures on the disc are two pictures of the film mixed in one. Those are now put back together, so
  fast scenes stay whole. The graphics card also cleans each picture and makes it larger while the film plays: four times on a very fast card
  (RTX 4090), twice on other dedicated cards. In the launcher's HD tab, F1 > Picture and RecompLauncher; used from the next start.
- **All the HD films at once** (launcher, HD tab; Windows, any dedicated card): the films of the game made beforehand, four times as
  large, and kept on your PC (about 7 GB). It takes about half an hour on an RTX 4090 and hours on slower cards, but you can stop and go on whenever
  you like. Then they play in HD with almost no work for the card.
- **Music while the game runs faster:** at 2x and 4x the music now plays on at its usual speed (it was silent). Voices, effects and films stay
  silent. Back at 1x everything is heard again.
- **All the HD scenery at once** (launcher, HD tab, under HD scenery; it only shows on the cards that need it): the painted backgrounds of the whole game made in one go, for the cards that keep them on the disc.
- **Your keys in the prompts:** when you play with the keyboard, the game's prompts show your own keys. Button icons on Auto follows what you
  are using, and changes by itself; "Keyboard" keeps the keys.
- **PlayStation buttons in HD,** drawn again, when an HD option is on.
- **Nintendo buttons:** Button icons now has Nintendo beside PlayStation and Xbox: the game's prompts, the controller on the help
  pages and the marks of the battle order list. Auto picks it for a Switch Pro Controller or Joy-Cons.
- **Nintendo layout (option, on by default, only for Nintendo controllers and icons):** A, on the right, confirms and B cancels, as
  in the game's Switch version. Off: the button at the bottom (B) confirms, as with any other controller.

**Fixed**
- **Skies, walls and far backgrounds that shimmered (2x and up):** in many places they were drawn in small squares in one picture and
  smooth in the next, over and over: the evening sky of the first scene, the walls of the Baaj temple, Zanarkand behind the battles
  on the highway, the sky inside Sin. The game keeps those textures inside the memory of the picture it is drawing, and they were
  taken for a part of it. They are now smooth in every picture.
- **The line down the middle of Tidus' face with the HD texture pack (issue #7):** his face is half a picture, drawn twice, and in the
  pack that half has an edge of another colour where the two meet. The game now gives that edge the colour beside it when it loads the
  picture. The pack's files stay as they are.
- **Textures that flickered with an HD texture pack:** when the game keeps changing a texture a little (the letters of
  the subtitles, for example), the picture went back and forth between the game's own and the pack's, and the pack's
  file was read again every time. The pack's picture now stays.
- **Thin pieces of characters that flickered:** the tip of Kimahri's hair in the campfire scene, for example, is hollow, and its dark
  inside came through the light outside in one picture and not in the next. The outside now stays in front.
- **Shadows with stripes:** some large shadows (Anima's, for example) had dark and light lines across them at 2x and up.
- **Cheats on the results screen:** Double AP, AP for the whole party and Double gil now show what you really get after a battle.
- **Quick saves made at the very moment the game loads sound** could stop the sound after loading. Your older quick saves still load; the new
  ones do not load in older versions.

**Changed**
- **Skipping films is now an option, "Skip films", off by default:** if you used to skip films, turn it on (launcher, Game tab; F1 >
  Game options; RecompLauncher). Then Triangle (Y) twice skips a film, as before. The note that showed at the start of every film is gone;
  the small "again to skip" shows only after your first press. Tutorials can still be skipped as before.
- **HD texture packs: a room now opens with its textures in place.** The pack's pictures are read while the screen is still dark, a little at a
  time, and the room waits for them (a few hundredths of a second). Before, many of them changed before your eyes, or came all at once inside one
  picture (70 to 124 ms, a drop you could see).
- **Smooth outlines on the painted scenery (2x and up):** the backgrounds are paintings cut into layers, and every cut was drawn in
  stairs of whole console pixels: the crowd in the stadium, statues, railings, the airship. The cuts now follow the painted outline.
  It is part of "Text and menus" (Sharp and Sharpest); Soft leaves it out.
- **Painted scenery is lighter to draw:** the big pieces of the backgrounds have a drawing program of their own. On the graphics chip
  inside a desktop Ryzen at 2x, the stadium went from 16.1 to 12.8 ms a picture and the Monster Arena from 13.6 to 10.8 ms, outlines included.
- **Boss battle entries need far less from the graphics card:** the big "X" that opens a boss battle (the same effect as Demi) is
  about 1,900 lines of light that all cross one spot, and until now they were drawn there one after another, whatever the size of the
  card. They only add light, so now many are added up at the same time: the heaviest pictures of a boss entry went from about 20 to 7 ms
  on an RTX 4090 at 4x, and from 64 to 48 ms on the graphics chip inside a desktop Ryzen at 2x. The picture is the same, bit for bit.
- **Battles with very many small effects at once are lighter:** where some thousands of small shapes each bring colours of their own, the game
  looked them up one by one. In the heaviest moment of one recorded battle a picture went from about 16 to 12 ms on an RTX 4090 at 4x. The
  picture is the same, bit for bit.
- **Quick saves no longer stop the picture:** the game used to stand still for 50 to 100 ms on every quick save (F5), waiting for the
  graphics card's memory. It now goes on while the memory comes, 5 to 7 ms in all.
- **Smoother first session after an update:** the versions of the drawing program the game needs are built by two or three threads
  instead of one (on an RTX 4090 the whole list took over 5 minutes), and those of the boss entries are part of it.
- **No stop when the game loads new code:** the first time the game loads a part of its program that was not built yet, looking it up
  and opening it no longer holds the game (50 to 90 ms before).
- **Sound after fast forward:** going back to normal speed (and loading a quick save, or skipping a film) could leave the sound thin for
  a few seconds and the picture a little uneven. It now starts again cleanly.
- **The cheat "All Al Bhed Primers" is gone:** "Al Bhed subtitles translated" shows the same without touching your save or your achievements.
- **A Display tab** in the launcher and a Display page in F1: 60 FPS, full screen, picture shape, Show FPS, Show VRAM. In the launcher, "Frame rate" is
  one choice of three: 50 Hz (the original), 60 FPS (smoother motion, the same game) and 60 Hz (the whole game 20% faster, as in the USA version; the
  dialogues can get out of sync).
- **How heavy is each option?** Three small bars beside the options of the launcher show how much each one asks of the graphics card (little, some
  or a lot), also inside the lists.
- **The VRAM box counts everything you turn on**, and says it before the first play: until now it only knew the resolution.
- **"Extract textures" left the launcher:** it only served those who make texture packs. They can still turn it on (README, "HD textures").
- **The FPS box** shows the pictures you really see on the screen, with the frame time and a line of the last ones.
- **See what each picture option does before you play:** the launcher's Picture and HD tabs now compare the choices in a picture of your own
  game, enlarged, one after the other: resolution, anti-aliasing, look, text, texture detail, distant textures, shape and presets. The
  pictures come from your last quick save (F5) and are made on your PC, about half a minute once; no picture of the game comes with
  the download.
- **Auto resolution also goes by the graphics card:** at most 2x with less than 4 GB (and on small cards such as the GTX 1050), at most 3x with less than 8 GB, a step more than the screen needs
  with 8 GB or more (before, only by the screen: a small card on a big screen started at 4x).
- **The launcher follows the graphics card you choose:** the VRAM box, "Auto" and the recommended resolution are now those of the
  card in Advanced > Graphics card (before, always those of the biggest card).

**Notes**
- Apart from the fixes and outlines above, and with the HD and 60 FPS options off, the picture is the same to the pixel as in 1.0.12 (compared on the
  same recordings and save states, NVIDIA and AMD, 2x and 4x).
- The first start after updating builds the game again from your disc (a few minutes, once).
- Recomp Achievements: nothing changes.
- Something wrong? Please send the newest file of `recompdata\savefiles\logs` with a line on what happened and where.
