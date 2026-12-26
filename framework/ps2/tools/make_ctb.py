# Usage: python make_ctb.py <output folder> <the battle atlas dumped at 1x>
# The "R 1" / "R 2" boxes of the battle's turn list, for a Nintendo pad: any-00002213.1x.png. The two boxes share the picture of the "R", so it
# goes blank and the whole name is written where the number was: "R" (6 texels wide) and "ZR" (7, narrow letters).
import sys, numpy as np
from PIL import Image
ref = np.asarray(Image.open(sys.argv[2]).convert('RGBA'))
BG, INK, SOFT = (37, 37, 37, 255), (164, 162, 161, 255), (71, 71, 71, 255)
R6 = ['####..', '#...#.', '#...#.', '#...#.', '####..', '#.#...', '#..#..', '#..#..', '#...#.', '#...#.']
# (at 2x and up the last column of "ZR" sits beside the first one of the other box's letter: that one is left empty, or the R of "ZR" looks closed)
ZR = ['###.##.', '..#.#.#', '..#.#.#', '..#.#.#', '.#..##.', '.#..##.', '#...#.#', '#...#.#', '#...#.#', '###.#.#']
out = np.zeros((256, 256, 4), np.uint8)
def cell(x0, y0, rows):
    for y, row in enumerate(rows):
        for x, c in enumerate(row):
            px = INK if c == '#' else BG
            if tuple(ref[y0 + y, x0 + x]) != px: out[y0 + y, x0 + x] = px
cell(183, 224, ['.' + r[:5] for r in R6]); cell(176, 224, ZR)
cell(184, 240, ['........'] * 10)
Image.fromarray(out).save(sys.argv[1] + '/any-00002213.1x.png')
if len(sys.argv) > 3:
    im = ref.copy(); m = out[..., 3] > 0; im[m] = out[m]
    a = Image.fromarray(im); r = a.crop((184, 240, 192, 250)); one = a.crop((183, 224, 189, 234)); two = a.crop((176, 224, 183, 234))
    o = Image.new('RGB', (40, 14), (37, 37, 37)); o.paste(r, (2, 2)); o.paste(one, (10, 2)); o.paste(r, (22, 2)); o.paste(two, (30, 2)); o.resize((1200, 420), Image.BICUBIC).save(sys.argv[3])
