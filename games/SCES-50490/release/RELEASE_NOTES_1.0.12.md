# FFX Recomp 1.0.12

**Changed**
- **The big "X" at the start of story battles is much faster.** That effect is about 2 000 long lines drawn over the whole
  picture, and the drawing program used to check every line against every part of the screen in its box, nearly all of it empty.
  Now each line only goes where it can draw, and the busiest parts of the picture are drawn first. On an RTX 4090 at 4x its
  heaviest picture takes a third less graphics time (from 20 to under 13 ms), and on a weak graphics chip (the AMD one inside a Ryzen
  processor) it no longer takes so long that Windows resets the card: at 2x it now plays at about 18 pictures a second there, and
  at 3x without resetting. The Steam Deck and other weak cards gain the most.
- **Faster zoomed copies of the picture** (the boss entries, glow and blur effects): each texel is read once instead of up to three
  times (on that AMD chip at 2x: from 15 to 8 ms in a boss entry), and the 16-bit copies the "X" reads take a faster path.
- **Faster field backgrounds on weak graphics chips:** the big background layers of the fields are now converted from their palette
  once, instead of for every pixel (5 to 20% less graphics time in those places on that AMD chip).
- **Lighter drawing for nearly every shape:** most of the game's shapes carry mipmap settings that end up choosing the same
  filter at every pixel. The game now sees that, shape by shape, and draws them with the program without the mipmap code: on
  that AMD chip at 2x the "X" goes from 69 to 64 ms, a normal battle and the glass shatter about 4% less.
- **Fewer textures sent again:** a texture the game sends again with the same bytes to the same place is no longer sent to the
  graphics card (a little less work in every scene).
- **The right graphics card on laptops:** with Graphics card on Auto, the game now uses the dedicated card even when Windows or
  the NVIDIA panel hands it the graphics inside the processor. If you choose the processor's graphics by hand on a PC that has a
  dedicated card, the launcher asks before the game starts, in all six languages: play with it anyway, play with the dedicated
  card (recommended), or go back.
- **No more flash or drop with an HD texture pack:** the space on the graphics card for the pack's pictures fills up after a few
  minutes of play (at 4x, often in a single battle). When it did, the game emptied it all at once and could draw one picture with
  the wrong textures (a flash, such as the sky after a battle in Zanarkand turning into other places' textures for a moment) and
  then send every HD texture on screen again (a drop of 50 to 120 ms). Now new pictures only take the place of the oldest ones,
  never of one the picture being drawn still uses.
- **The picture is the same to the pixel:** every change was compared with 1.0.11 on the same recordings and save states (NVIDIA
  and AMD, 2x and 4x); with an HD pack, the pictures are the same with a small space that fills up again and again as with the full one.

**Notes**
- The first start after updating builds the game again from your disc (a few minutes, once).
- Recomp Achievements: nothing changes.
- Still being looked at (next versions): heavy battle effects on the Steam Deck and weak cards (more to come), the 2D crowd of
  Zanarkand's stadium at high resolution, and the lines an AMD tester on Linux sees in Zanarkand.

**Special thanks**
- **TigaxPT**, for his help since the very beginning and for all the testing on Linux.
- **VCKing**, for all the testing on the Steam Deck.
