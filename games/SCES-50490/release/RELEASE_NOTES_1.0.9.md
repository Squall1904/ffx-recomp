# FFX Recomp 1.0.9

**New**
- **Smoother battle entries:** the versions of the drawing program that battles need are now prepared in the background when the
  game starts, so the first battles of a session no longer stop for a moment while they are built. (After an update the first
  start prepares them again; if a battle comes before they are ready, the game draws it with the complete program instead of waiting.)
- **Less work for the graphics card**, with the same picture to the pixel (checked frame by frame): each draw batch runs only the
  parts of the drawing program it needs (also per part of the screen), the picture and depth are read once per pixel, and 2D
  backgrounds are read more simply. On the graphics inside a Ryzen at 2x (our stand-in for the Steam Deck) Zanarkand's pink
  descent went from 51 to 40 ms per picture, and other scenes 10–25% faster.
- **Six languages:** English, Portuguese, French, Spanish, German and Italian, in the launcher (a list with flags at the top right)
  and in the quick menu (F1: the flags next to the title, Tab or L1 / R1). The game's own dialogue stays in English (this disc's language).
- **Restart the game** in the quick menu (under Default settings): back to the start, as if the console was switched on again
  (press it twice; what is not saved is lost). The memory card is kept, and achievements work as after a normal start.
- **Graphics card choice** (launcher › Advanced): Automatic (the fastest) or a card by name. If Windows starts the game on the
  graphics inside the processor while a faster card is there, the game says so for a few seconds.
- **Show VRAM** (launcher and F1 › Picture), apart from Show FPS: a line in the corner with the video memory in use.
- **The launcher, reorganised:** the settings on the left, and on the right what the setting in focus does and costs, and the video
  memory of your choices with a bar. Next to the version, a **Check for updates** button looks on GitHub at once (it also looks by
  itself once a day; only the newest version's name is read) and shows "New version" with a link when there is one.
- **Steam Deck and small screens:** they start on the Light preset (2x, FXAA, sharp text).
- **Resolution "Auto" is a choice again:** the first entry of Resolution, in the launcher and in F1, shows what Auto gives on your PC
  ("Auto (3x)" on a 1080p screen, "Auto (4x)" at 1440p or 4K, 2x on a Steam Deck), so a resolution picked by hand can be put back to Auto.
- **The quick menu shows your controller's buttons** when you use it with a controller (opened with L3 + R3): A / Cross to select,
  B / Circle to go back, L3 + R3 to resume, LB / RB (L1 / R1) for the language. With the keyboard it shows the keys.
- **Game options in the quick menu (F1):** Al Bhed subtitles translated and the four cheats can now be switched on and off while
  you play, with no restart. They are kept for the next session, and the launcher shows the same settings.
  Each cheat says "Achievements: casual" next to it.
- **Quick menu in pages:** the main page is shorter (10 lines) and fits any screen. The picture settings (look, anti-aliasing,
  shape, resolution, text and menus, full screen, FPS) are under **Picture ›**, and the button settings under **Controls ›**.
  The direct keys (F2, F3, F11…) work as before. On a small screen (Steam Deck) the menu is drawn smaller if needed.
- **Quick save message:** saving with F5 (or its button) shows a small message at the top of the screen for a moment.
- **The launcher says what each picture setting costs**, and recommends a resolution for your graphics card. After you play a while,
  the game measures how long your card takes for each picture (kept in `gpu_profile.txt` beside your settings), and the launcher uses
  it: "3x fits your GTX 1660 SUPER", or "Recommended for your card: 3x". Before any play it recommends one by your screen.
- **A note when the resolution you picked is too much for the card:** if you chose the resolution yourself and the card cannot keep up,
  the game says once which one to try in F1 › Picture › Resolution. Your choice is not changed.
- **Presets** in the launcher and in F1 › Picture: Light (2x), Balanced (3x) and Quality (4x) set resolution, anti-aliasing, look and
  text at once; the one that fits your card says "recommended". Changing one setting by hand shows Custom.
- **Two new picture options** (launcher › Picture and F1 › Picture): **Texture detail** (on by default) brings out the detail inside
  the textures in the last step, without halos (light on the graphics card); **Distant textures: Smooth** (off by default) reads a
  texture seen small at four places so floors and walls far away stop shimmering (about +20% graphics work; used from the next start).
  Both are also in RecompLauncher's settings.
- **Changed settings are marked** with a dot in the launcher, and "Reset this tab" puts only that tab back to the defaults.
- **Video memory with a bar** under the Picture settings: what your choices take of the card (measured after you play, estimated before).
- The 4x resolution is now called **4x (1440p / 4K)**: it is also the one for 1440p screens (the picture is drawn a bit larger and
  reduced to the screen, so it stays sharp).

**Fixed**
- **Smoother frame pacing:** every picture now leaves for the screen at an even 20 ms (50 Hz) or 16.7 ms (60 Hz), also for a while
  after returning from 2x/4x game speed. RTSS and similar tools show a flat frametime line. On PCs that need longer to draw each
  picture (seen on Linux / Proton) the wait for the even moment shrinks by itself, so the game keeps its full 50 fps.
- **AMD graphics cards (Linux / Steam Deck, Vulkan):** the graphics now use the same arithmetic on every card, as on Direct3D 12.
  This is meant to fix effects that looked pixelated on AMD cards (the time-stop flash in Zanarkand, underwater ripples, boss intros).
  *(Not confirmed yet: an AMD tester on Linux still sees lines in the Zanarkand descent and after the time stop; still being looked at.)*
- **Automatic resolution that learns:** with the resolution on Auto, if the graphics card cannot keep up (the game runs slower than it
  should for a while), the game lowers the resolution one step at once, says so at the top of the screen, and remembers it for the next
  starts. Picking a resolution yourself, or Default settings, makes it choose by the screen again.
- **Graphics card times measured right on every card:** the time the card takes for each picture (in the log, used by the automatic
  resolution) was read wrong on some cards (AMD: 10 times too small) and only on half the pictures. It is now right on NVIDIA, AMD and
  graphics inside the processor.
- **Skip tutorials outside battles:** the film skip button (Triangle / Y twice) also skips the game's menu tutorials, such as the
  Sphere Grid one on the Al Bhed ship, with the same message in the corner. It works on any page, also in the middle of the
  explanation: the pages go by quickly and the game is back at the normal speed when the story goes on. (Not in Zanarkand and not
  in battles.)
- **Fewer texture uploads:** the many small texture uploads of each frame are now sent together (about 100 → 10 commands per frame);
  on a desktop card each frame takes 25–45% less graphics time.
- The **"Character Advancement System Selection"** screen of a new game (Standard or Expert Sphere Grid) no longer shows the
  "Press to skip" message.
- Steam Deck: the game no longer tells you to set the screen to 50 Hz when it already is (the game cannot see the Deck's own setting).

**Notes**
- The first start after updating builds the game again from your disc (a few minutes, once).
- Recomp Achievements: nothing changes; the list works with this version as before.
- Still being looked at (next versions): heavy battle transition effects on the Steam Deck and weak cards, the 2D crowd of
  Luca's stadium at high resolution, and the lines an AMD tester on Linux sees in Zanarkand.

**Special thanks**
- **TigaxPT**, for his help since the very beginning and for all the testing on Linux.
- **VCKing**, for all the testing on the Steam Deck.
