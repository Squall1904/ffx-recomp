# FFX Recomp 1.0.17

**Smoother first hour, above all on the Steam Deck and less powerful PCs.** The game has to prepare its spells, effects and graphics programs once. This ran while you played and could slow the game down. Now it is done before you play.

**Steam Deck**
- **RecompLauncher's setup prepares the spells and effects too.** The setup takes longer, and the game no longer does that work while you play.
- **Less work at the same time while you play:** if you play at once, the graphics programs come first and the effects wait for them.

**On every PC and the Steam Deck**
- **A screen when the game opens** shows what is still being prepared, how far it is and about how long it takes. It closes by itself. Press the button on the screen to play at once: the rest is then prepared while you play, as before.
  You only see it when there is something to prepare: the first time, after some updates of the game or of the graphics driver, or when you change the graphics API. Thank you to KenDezell on GitHub, whose logs showed how much this slowed down less powerful PCs.
- **Fixed: with 60 FPS on, the game could close by itself**, for example at the underwater ship with Rikku, right after going back from 4x speed. That was a mistake of mine, sorry. Thank you to the player who sent the log.
- **Fixed: with 60 FPS on, changing the resolution in the quick menu (F1) could close the game.** Thank you to the player whose log showed it.
- **Fixed: a thin line down the middle of some faces** in close-ups, with the HD 3D world on (on Yuna, from the lip to the chin). Thank you to the player who reported it.
- **Fixed: a blurred picture with Windows display scaling above 100%** (125%, 150%..., as most laptops have). Windows was making the finished picture larger. Now the game draws for the screen's real size. Thank you to GeneratorJi on YouTube.
- **Fixed: skipping a film in its first second** (Skip films on), while the screen is still black, made the scene after it run hurried and silent for a few seconds.
- While the quick menu (F1, or L3 + R3) is open, what is still being prepared goes on faster.
- **"All the HD scenery at once" is now "All the HD backgrounds at once"**, because that is what it makes. The textures of the HD 3D world are made while you play.

**Notes**
- The first start after updating builds the game again from your disc (a few minutes, once).
- Something wrong? Please send the newest file of `recompdata\savefiles\logs`, with a line on what happened and where: a GitHub issue, or a report in RecompLauncher.
