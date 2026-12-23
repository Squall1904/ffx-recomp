# FFX Recomp 1.0.10

**New**
- **The source code is public.** The code FFX Recomp is built from is now in the GitHub repository, as RecompLauncher asks of
  every game: the engine with the changes made for FFX Recomp, the launcher, the build scripts and the game's settings (nothing from
  the game itself). `BUILDING.md` explains how to build it from your own disc.
- **License:** source-available. You may read the code, build it and play it, share the official zips (RecompLauncher included),
  fork it on GitHub and send pull requests. Sharing changed versions or builds, or using it commercially, needs permission. The
  details are in `LICENSE.txt`. Versions 1.0.0 to 1.0.9 keep the license text they came with.

**Changed**
- **No pictures taken from the game in the download.** Two reference pictures (used to find the controller in the menu's Help pages
  and the R1 / R2 boxes of the battle's turn list, so they get your controller's buttons) were cut from the game's textures; they
  are gone. The game now makes the first one from your own disc when a Help page opens, and finds the second by its layout. The icons
  look exactly as before.
- **Faster battles and effects on the Steam Deck and AMD graphics:** the drawing program now tells the graphics card which work is
  the same for a whole group of pixels, so the card keeps it once instead of once per pixel. On an AMD graphics chip like the Steam
  Deck's, a battle takes about 24% less graphics time and Zanarkand's heavy effects about 17% less. The picture is the same to the
  pixel; NVIDIA cards were already fast here and are unchanged.

**Notes**
- The first start after updating builds the game again from your disc (a few minutes, once).
- Recomp Achievements: nothing changes; the list works with this version as before.
- Still being looked at (next versions): heavy battle effects on the Steam Deck and weak cards (more to come), the 2D crowd of
  Zanarkand's stadium at high resolution, and the lines an AMD tester on Linux sees in Zanarkand.

**Special thanks**
- **TigaxPT**, for his help since the very beginning and for all the testing on Linux.
- **VCKing**, for all the testing on the Steam Deck.
