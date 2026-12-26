#!/usr/bin/env python3
"""Finds what flickers from picture to picture in a recorded session: alterna.py <folder of f*.ppm> <first> <last> <step> [folder of the same run with a fix turned off]

At every stop (first, first + step, ...) the folder has eight pictures in a row: frame, +2, ... +14 (--frame-at; a 25 pictures per second game). A block of 32 pixels whose detail or
mean colour goes up and down in all of them, by far more than it changes from one picture to the next but one, alternates. The worst four stops are kept as z<frame>_<4|6>.jpg.
With the second folder, it also tells which stops the fix changes. Run the same stops at the console's size (1x) before calling something a fault: what alternates there too is the game's own.
"""
import sys, os, re, glob
import numpy as np
from PIL import Image

def read(folder):
    return {int(re.findall(r'(\d+)', os.path.basename(f))[-1]): f for f in glob.glob(os.path.join(folder, '*.ppm'))}

def blocks(x, n=32):
    h, w = x.shape[0] // n * n, x.shape[1] // n * n
    return x[:h, :w].reshape(h // n, n, w // n, n).mean((1, 3))

folder, first, last, step = sys.argv[1], *map(int, sys.argv[2:5])
shots, found = read(folder), []
for at in range(first, last + 1, step):
    row = [shots.get(at + k) for k in range(0, 16, 2)]
    if None in row: continue
    detail, colour = [], []
    for f in row:
        g = np.asarray(Image.open(f).convert('L')).astype(np.float32)
        edge = np.zeros_like(g)
        edge[1:-1, 1:-1] = np.abs(4 * g[1:-1, 1:-1] - g[:-2, 1:-1] - g[2:, 1:-1] - g[1:-1, :-2] - g[1:-1, 2:])
        detail.append(blocks(edge)), colour.append(blocks(g))
    n = []
    for x, least in ((np.stack(detail), .06), (np.stack(colour), .4)):
        d = np.diff(x, axis=0) * np.array([1, -1, 1, -1, 1, -1, 1])[:, None, None]
        slow = np.abs(x[2:] - x[:-2]).mean(0)
        n.append(int((((d > 0).all(0) | (d < 0).all(0)) & (np.abs(d.mean(0)) > 3 * slow + least)).sum()))
    if sum(n): found.append((sum(n), at, n))
found.sort(reverse=True)
stops = len(range(first, last + 1, step))
print('%d stops, %d with blocks that alternate (frame:detail+colour): %s' % (stops, len(found), ' '.join('%d:%d+%d' % (at, *n) for _, at, n in found[:24])))
for _, at, n in found[:4]:
    for k in (4, 6): Image.open(shots[at + k]).convert('RGB').save(os.path.join(folder, 'z%06d_%d.jpg' % (at, k)), quality=93)
if len(sys.argv) > 5:
    other, changed = read(sys.argv[5]), {}
    for f in sorted(set(shots) & set(other)):
        c = np.abs(np.asarray(Image.open(shots[f]).convert('RGB')).astype(np.int16) - np.asarray(Image.open(other[f]).convert('RGB')).astype(np.int16)).max(2)
        if (c > 0).any(): changed.setdefault((f - first) // step * step + first, []).append((int((c > 0).sum()), int(c.max())))
    print('the fix changes %d stops of %d: %s' % (len(changed), stops, ' '.join('%d:%d pictures,%d pixels,max %d' % (k, len(v), max(v)[0], max(x[1] for x in v)) for k, v in changed.items())))
