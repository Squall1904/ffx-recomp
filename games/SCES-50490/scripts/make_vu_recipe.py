#!/usr/bin/env python3
"""The vector unit programs of the release as a recipe, not as game bytes (Recomp Launcher: never ship game files).

    python make_vu_recipe.py <SCES_504.90> <recomp/vu1> <out vu1.txt>

Each recorded image (16 KiB of VU1 code memory, named <hash>_<entry>.bin) is its non-zero part laid at an offset; that part is found in
pieces in the game's program. A line: "<file> <offset hex> <crc32 hex of the 16 KiB> <elf offset hex>:<bytes> ...". The launcher
(build_game.inc, rebuild_vu_programs) makes the images again from the player's disc and checks the crc. Exit 1 if an image cannot be
made from the program alone.
"""
import glob, os, sys, zlib

elf_path, vudir, out_path = sys.argv[1:4]
elf = open(elf_path, 'rb').read()
lines = ['# vector unit programs: <file> <offset> <crc32 of the 16 KiB image> <offset in %s>:<bytes> ...' % os.path.basename(elf_path)]
bad = 0
for p in sorted(glob.glob(os.path.join(vudir, '*.bin'))):
    img = open(p, 'rb').read()
    nz = [i for i in range(0, len(img), 8) if img[i:i + 8] != b'\0' * 8]
    if not nz:
        continue
    start, end = nz[0], nz[-1] + 8
    part = img[start:end]
    pos, pieces = 0, []
    while pos < len(part):
        best = None
        n0 = min(32, len(part) - pos)
        k = elf.find(part[pos:pos + n0])
        while k >= 0:
            n = n0
            while pos + n < len(part) and k + n < len(elf) and elf[k + n] == part[pos + n]:
                n += 1
            n -= n % 8 if pos + n < len(part) else 0
            if n > 0 and (best is None or n > best[1]):
                best = (k, n)
            k = elf.find(part[pos:pos + n0], k + 1)
        if best is None:
            break
        pieces.append(best)
        pos += best[1]
    rebuilt = bytearray(len(img))
    q = start
    for k, n in pieces:
        rebuilt[q:q + n] = elf[k:k + n]
        q += n
    if pos < len(part) or bytes(rebuilt) != img:
        print('cannot make %s from the program' % os.path.basename(p))
        bad += 1
        continue
    lines.append('%s %x %08x %s' % (os.path.basename(p), start, zlib.crc32(img) & 0xffffffff, ' '.join('%x:%d' % pc for pc in pieces)))
open(out_path, 'w', newline='\n').write('\n'.join(lines) + '\n')
print('%d vector unit programs in %s%s' % (len(lines) - 1, out_path, (', %d not made' % bad) if bad else ''))
sys.exit(1 if bad else 0)
