Mods for FFX Recomp
===================

A mod changes the pictures of the game: characters, clothes, places, menus, portraits, icons. It never changes your saves,
your disc, the game itself or the achievements.


To use a mod
------------
1. Put the mod's folder in this one, so that its pictures are in mods\Name of the mod\...
2. In the launcher, tab Mods: switch "Mods" on. Every mod is listed there, each with a switch of its own.
3. Play.

In the game: F1 > Picture > Mods shows or hides them, to compare.
When two mods change the same picture, the one higher in the list is used. The list is in the order of the folders' names, so
"01 Clothes" goes before "02 Everything".
To remove a mod, delete its folder.

Texture packs made for PCSX2 work here too: put the pack's folder in this one. (For a very large pack, the launcher's "HD
textures", in the HD tab, is better: it can be in any folder or drive.)
Mods made for the HD Remaster do not work: that is another game, with other files.


To make a mod
-------------
A mod is a folder with pictures (.png or .dds). The name of a picture says which texture of the game it takes the place of, as
in PCSX2.

1. Get the game's textures. In recompdata\savefiles, make a text file called env.txt with this line (with a folder of yours):

     PS2_MODS_DUMP=C:\FFX textures

   Play as usual. Each texture the game shows is kept there once, as a .png with the right name. Delete env.txt when you have
   the ones you want: the game is a little slower while it does this.
2. Make a folder here with the name of your mod. Copy to it only the pictures you want to change, and change them. Keep their
   names. They can be larger than the original (2, 4 or 8 times as wide and as high).
3. If you like, add a text file called mod.ini to the folder. The launcher shows what it says:

     name = Blue Tidus
     author = Your name
     about = Tidus in blue, in the whole game.

4. Start the game from the launcher with Mods on.

Only share pictures you made, or that you may share. The game's own textures belong to Square Enix.

No nudity or sexual content, please. Mods like that are not welcome in this project and will not be shared or linked here.
