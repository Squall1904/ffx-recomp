# FFX Recomp 1.0.15

**Japanese voices, with the texts in your own language, from your own discs.** That and everything else that came with 1.0.14 is here, with its mistakes mended: a delay in the buttons, uneven motion on AMD cards, and film subtitles missing in 16:9. **If you have 1.0.14, please update.**

**The big news, if you come from 1.0.13 or earlier**
- **Japanese voices**, in the scenes and in battle, with your own copy of the first Japanese disc (2001, SLPS-25050) beside your other one.
- **Cross-save** between the discs of every language.
- **Real 16:9 and 16:10**, with nothing stretched.
- **The Japanese International disc** (SLPS-25088) works, with the text in English or Japanese.
- **A Discs tab** in the launcher, texture mods, no random battles (R3), a platinum, and a game that is much lighter to draw. All of it is in the notes of 1.0.14.

**Fixed**
- **Input lag.** The buttons are read right before the game uses them, not a refresh earlier, and a finished picture waits only as long as your PC needs to show them evenly. With 60 FPS on, a single hitch could leave the picture up to 68 ms behind the game for more than a minute; that is gone.
- **AMD cards in Windows: uneven motion and more delay with V-Sync on** (new in 1.0.14). When the card had much to do, many pictures never reached the screen. V-Sync now has a third choice, **Auto**, the one from the start: off on
  those cards, as until 1.0.13, and on everywhere else. If the picture looks cut when it moves (tearing), choose On.
- **60 FPS on a graphics card that is too slow for it** showed fewer pictures than the game itself makes. It now rests, and you get the game's own.
- **Steam Deck:** with a European disc, set the Deck's screen to 50 Hz (the ... button, Performance) for the smoothest motion. The game and the launcher now say so.
- **The subtitles of the films in 16:9 and 16:10.** A film is cut a little at the top and the bottom to fill a wide screen, and its subtitles were in the part that is cut: gone in 16:9, half gone in 16:10. They now sit where the
  subtitles of the other scenes are. 4:3 was never affected.
- **The black line under the names in the menus** had small steps in it with the HD options on.
- **Intel graphics in Linux:** one way of reading the picture early, which could stop the game as it started, is no longer used there. If you have one, a report would help: it could not be tried on such a PC.

**Better**
- **A smooth border around the subtitles of the films** with HD letters, as the other subtitles already had. Thanks to x86ln, who saw it and sent a solution.
- **The buttons on the airship's map** (List, Input, Search) have their words drawn again, in English, French, German, Italian and Spanish.
- **HD 3D world on more graphics cards.** The presets still leave it off on a card of the middle, but you can now turn it on yourself, in the launcher or in F1 > Picture, and it stays on. The textures of a room then come in little by little,
  in its first seconds. On a slow card it stays off, and the launcher says so. A fast integrated one can have it too.

**Notes**
- The first start after updating builds the game again from your disc (a few minutes, once).
- Something wrong? Please send the newest file of `recompdata\savefiles\logs`, with a line on what happened and where: a GitHub issue, or a report in RecompLauncher.
