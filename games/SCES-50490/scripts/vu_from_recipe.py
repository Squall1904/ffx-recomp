#!/usr/bin/env python3
"""The vector unit programs made again from the player's own disc, with the recipe (the opposite of make_vu_recipe.py).

    python vu_from_recipe.py <SCES_504.90> <recomp/vu1.txt> <out folder>

A recipe line: "<file> <offset hex> <crc32 hex of the 16 KiB> <offset in the program hex>:<bytes> ...". Each image is 16 KiB of zeros with
the pieces of the game's program laid one after another from <offset>; its CRC32 must be the recipe's. The same as the launcher does
on the player's PC (build_game.inc, rebuild_vu_programs). Exit 1 if an image does not come out right (another version of the disc).
"""
import os, sys, zlib

elf_path, recipe, out = sys.argv[1:4]
elf = open(elf_path, 'rb').read()
os.makedirs(out, exist_ok=True)
made = bad = 0
for line in open(recipe, encoding='utf-8'):
    f = line.split()
    if not f or f[0].startswith('#'):
        continue
    name, q, crc = f[0], int(f[1], 16), int(f[2], 16)
    img = bytearray(16384)
    for piece in f[3:]:
        k, n = piece.split(':')
        k, n = int(k, 16), int(n)
        img[q:q + n] = elf[k:k + n]
        q += n
    if len(img) != 16384 or zlib.crc32(img) & 0xffffffff != crc:
        print('%s: does not match the recipe (is this disc SCES-50490?)' % name)
        bad += 1
        continue
    open(os.path.join(out, name), 'wb').write(img)
    made += 1
print('%d vector unit programs made in %s%s' % (made, out, (', %d failed' % bad) if bad else ''))
sys.exit(1 if bad or not made else 0)
