# FFX Recomp 1.0.8

**New**
- **Skip films (FMV):** when a film starts, "Press [Y / Triangle] to skip" shows for 3 seconds in the bottom right corner.
  Press it, then press it again within 5 seconds to end the film.
  The film ends at once and the game goes on to the next scene, as at the film's real end (no waiting, no fast forward).
- **Cheats** (launcher, off by default): Double AP, AP for the whole party, Double gil, All Al Bhed Primers (added to your save).
  Achievements earned with a cheat on count as casual.
- **Al Bhed subtitles translated** (launcher and RecompLauncher, off by default): Al Bhed speech shows already translated, in the
  pink of learned letters, as with all 26 primers. Only what is shown changes: your save keeps the primers you found, and
  achievements count as usual.
- **Game speed (fast forward):** 2x or 4x from the quick menu (F1); F6, or L3 alone on a controller, goes round 1x, 2x, 4x
  (L3 + R3 still opens the quick menu). Sound is muted while faster.
- **Quick load with pictures:** the quick menu's Quick load picks any of your quick saves, with a picture of each.
- **Launcher in tabs:** Game, Picture, Controls and Advanced (Tab / Shift+Tab or Page Up / Page Down to change).
- **Picture shape:** the original 4:3, or stretched to fill the screen (now the default; F3).
- **Faster installation:** installing from RecompLauncher builds only the game's program (about half a minute). The spells,
  summons and effects are compiled in the background while you play (low priority, also in Big Picture mode, the ones the game
  needs first come first), with a small "Compiling effects 120/563" counter in the bottom right corner; each one is used as soon
  as it is ready. If you close the game,
  what is done is kept. In the game's launcher you can also wait for them first (Play), or "Skip and play".

**Fixed**
- Fog, clouds and skies no longer show a grid of thin lines at 2x and higher resolutions.
- The Nemesis achievement now unlocks when you defeat it (and from saves where it was already defeated).
- Linux / Proton: a build error ("duplicate symbol") on some setups, and the build progress now shows in RecompLauncher.
- Backgrounds no longer show a thin dark vertical line where two layers meet at 2x and higher (in front of the Monster Arena and elsewhere).
- Battles no longer compile code while you play: the code built at installation now serves them, also after the game reuses part of
  it, and anything compiled in a session is kept for the next ones (on Steam Deck this was seconds of extra load in every new battle).

**Notes**
- The first start after updating builds the game again from your disc (a few minutes, once).

**Special thanks**
- VCKing, for all the testing on the Steam Deck.
- TigaxPT, for his help with the project from the very beginning, including testing on Linux.
