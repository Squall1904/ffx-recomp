# Usage: python make_help_pad.py [--nintendo | --nintendo_b] <output folder> <a photo of the controller, top view, on a light background> <help pages dumped at 1x (PS2_TEX_DUMP), 2 or more>
# FFX's help pages draw a DualShock 2 (PSMT8 512x512, bits 00002653; other lines and texts on each page). This draws an Xbox-style
# controller in its place, at the game's own 1x quality: any-00002653.1x.png (the new texels; alpha 1 = clear) and any-00002653.ref.png
# (the pad as the pages have it without their lines: the runtime changes only the texels of a page that are as in it).
import sys, math, numpy as np
from PIL import Image, ImageDraw, ImageFont
# --nintendo: the letters by what each place does in the game when A confirms (the page's lines name the places of a PlayStation pad: the one
# at the bottom confirms, so it says A); --nintendo_b: the letters where a Nintendo pad has them. L, ZL, R, ZR, - and +.
kind = 'xbox'
if sys.argv[1].startswith('--'): kind = sys.argv.pop(1)[2:]
out, PHOTO, srcs = sys.argv[1], sys.argv[2], sys.argv[3:]
pages = np.stack([np.asarray(Image.open(p).convert('RGBA')).astype(np.int32) for p in srcs])
# the pad without lines: per texel, the page whose texel is darkest (lines are white; the background is clear black)
key = np.where(pages[..., 3] == 0, -1, pages[..., :3].sum(-1))
clean = np.take_along_axis(pages, key.argmin(0)[None, ..., None], 0)[0]
X0, Y0, X1, Y1 = 58, 76, 314, 254          # the area the pads take (1x texels)
S = 4
W, H = (X1 - X0) * S, (Y1 - Y0) * S
F = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'; FC = '/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf'
# the page's own background where the old pad goes: black, its alpha as just left and right of the area on that row
bg = np.zeros((Y1 - Y0, X1 - X0, 4), np.int32)
for y in range(Y0, Y1):
    l, r = clean[y, X0 - 1, 3], clean[y, X1, 3]
    for x in range(X0, X1):
        t = (x - X0 + 0.5) / (X1 - X0)
        bg[y - Y0, x - X0, 3] = round(l * (1 - t) + r * t)
art = Image.new('RGBA', (W, H), (0, 0, 0, 0))
d = ImageDraw.Draw(art)
P = lambda x, y: ((x - X0) * S, (y - Y0) * S)
def ell(cx, cy, rx, ry, rot, fill):
    pts = []
    for i in range(96):
        a = 2 * math.pi * i / 96
        ex, ey = rx * math.cos(a), ry * math.sin(a)
        c, s = math.cos(math.radians(rot)), math.sin(math.radians(rot))
        pts.append(P(cx + ex * c - ey * s, cy + ex * s + ey * c))
    d.polygon(pts, fill=fill)
def circle(cx, cy, r, fill, outline=None, width=1):
    (x0, y0), (x1, y1) = P(cx - r, cy - r), P(cx + r, cy + r)
    d.ellipse((x0, y0, x1, y1), fill=fill, outline=outline, width=width * S)
def rrect(x0, y0, x1, y1, rad, fill, outline=None):
    d.rounded_rectangle((*P(x0, y0), *P(x1, y1)), radius=rad * S, fill=fill, outline=outline, width=S)
def text(cx, cy, s, size, col, font=F):
    f = ImageFont.truetype(font, int(size * S))
    bb = d.textbbox((0, 0), s, font=f)
    x, y = P(cx, cy)
    d.text((x - (bb[0] + bb[2]) / 2, y - (bb[1] + bb[3]) / 2), s, font=f, fill=col)
# the body: the silhouette of a photo of an Xbox Series controller (its left half mirrored: no shadow), fitted to the area, with the
# buttons where each page's lines point (the DualShock's places: sticks and pads keep their roles)
from scipy import ndimage
photo = np.asarray(Image.open(PHOTO).convert('RGB')).astype(np.int32).mean(2)
m = ndimage.binary_fill_holes(ndimage.binary_closing(photo < 60, iterations=6))
lab, n = ndimage.label(m); m = lab == 1 + np.argmax(ndimage.sum(m, lab, range(1, n + 1)))
ys, xs = np.where(m); cx = (xs.min() + xs.max()) // 2
half = m[:, :cx]; m = ndimage.binary_opening(np.concatenate([half, half[:, ::-1]], 1), iterations=3)
ys, xs = np.where(m); m = m[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
BX0, BY0, BX1, BY1 = 60, 92, 312, 250
sil = Image.fromarray((m * 255).astype(np.uint8)).resize(((BX1 - BX0) * S, (BY1 - BY0) * S), Image.LANCZOS)
# bumpers and triggers behind the top corners
for x0, x1, y0, y1, col in ((98, 140, 84, 98, (54, 55, 59, 255)), (232, 274, 84, 98, (54, 55, 59, 255)),
                            (82, 146, 92, 108, (40, 41, 45, 255)), (226, 290, 92, 108, (40, 41, 45, 255))):
    rrect(x0, y0, x1, y1, 7, col, (88, 90, 96, 255))
# the body, a light rim, a soft sheen
body = Image.new('RGBA', sil.size, (0, 0, 0, 0))
yy = np.linspace(0, 1, sil.size[1])[:, None] * np.ones((1, sil.size[0]))
base = np.stack([36 + 12 * (1 - yy), 37 + 12 * (1 - yy), 41 + 13 * (1 - yy)], -1)
alpha = np.asarray(sil).astype(np.float64)
rim = alpha - np.asarray(Image.fromarray(np.asarray(sil)).filter(__import__('PIL.ImageFilter', fromlist=['MinFilter']).MinFilter(9))).astype(np.float64)
rgb = base + (rim[..., None] / 255.0) * 75
body = Image.fromarray(np.dstack([np.clip(rgb, 0, 255), alpha]).astype(np.uint8), 'RGBA')
art.alpha_composite(body, ((BX0 - X0) * S, (BY0 - Y0) * S))
d = ImageDraw.Draw(art)
def radial(cx, cy, r, inner, outer):  # a disc lit from the top left
    for i in range(int(r * S), 0, -1):
        t = i / (r * S)
        col = tuple(int(outer[k] * t + inner[k] * (1 - t)) for k in range(3)) + (255,)
        x, y = P(cx - 0.15 * r * (1 - t), cy - 0.15 * r * (1 - t))
        d.ellipse((x - i, y - i, x + i, y + i), fill=col)
def stick(cx, cy):
    circle(cx, cy, 15, (14, 14, 16, 255))
    circle(cx, cy, 13, (22, 22, 25, 255), (60, 62, 66, 255))
    radial(cx, cy, 10.5, (84, 86, 92), (44, 45, 49))
    circle(cx, cy, 7, None, (36, 37, 40, 255))
stick(113.5, 166)
stick(220, 207.5)
# the D-pad: a round dish with a cross
circle(154, 207.5, 15, (14, 14, 16, 255))
circle(154, 207.5, 13, (26, 26, 29, 255), (58, 60, 64, 255))
for dx, dy, w, h in ((-3.8, -11, 7.6, 22), (-11, -3.8, 22, 7.6)):
    rrect(154 + dx, 207.5 + dy, 154 + dx + w, 207.5 + dy + h, 1.2, (44, 45, 49, 255), (70, 72, 77, 255))
# face buttons: glossy black, the letters in colour
FACES = (((261, 145), 'Y', (236, 214, 40, 255)), ((281.5, 166), 'B', (226, 62, 52, 255)), ((261, 187.5), 'A', (110, 200, 60, 255)), ((239.5, 166), 'X', (40, 150, 225, 255)))
if kind != 'xbox':
    FACES = [(place, letter, (236, 238, 242, 255)) for (place, _, _), letter in zip(FACES, 'XBAY' if kind == 'nintendo' else 'XABY')]
for (cx, cy), letter, col in FACES:
    circle(cx, cy, 9, (8, 8, 9, 255), (52, 54, 58, 255))
    circle(cx - 2.6, cy - 3.2, 2.2, (70, 72, 78, 255))
    text(cx, cy + 0.4, letter, 11, col)
# the middle: the round guide button (plain), View and Menu, Share
circle(186, 128, 9.5, (12, 12, 14, 255), (64, 66, 70, 255))
circle(186, 128, 6.5, (22, 22, 25, 255))
for cx in (164.5, 209.5):
    circle(cx, 166, 5, (16, 16, 18, 255), (70, 72, 77, 255))
ic = (170, 172, 178, 255)
if kind != 'xbox':                                                                  # - and +
    for cx in (164.5, 209.5): d.line((*P(cx - 2.4, 166), *P(cx + 2.4, 166)), fill=ic, width=S)
    d.line((*P(209.5, 163.6), *P(209.5, 168.4)), fill=ic, width=S)
else:
    d.rectangle((*P(162.6, 164.2), *P(165.4, 167)), outline=ic, width=S // 2)      # View: two squares
    d.rectangle((*P(163.6, 165.2), *P(166.4, 168)), outline=ic, width=S // 2)
    for yy_ in (164.6, 166, 167.4):                                                   # Menu: three lines
        d.line((*P(207.6, yy_), *P(211.4, yy_)), fill=ic, width=S // 2)
rrect(181, 177, 191, 182, 2.5, (16, 16, 18, 255), (70, 72, 77, 255))              # Share
for cx, label in ((164.5, 'VIEW'), (209.5, 'MENU')) if kind == 'xbox' else ():
    text(cx, 175, label, 4.6, (176, 178, 184, 255), FC)
for cx, cy, s_ in ((119, 90.5, 'LT' if kind == 'xbox' else 'ZL'), (114, 100.5, 'LB' if kind == 'xbox' else 'L'), (253, 90.5, 'RT' if kind == 'xbox' else 'ZR'),
                   (258, 100.5, 'RB' if kind == 'xbox' else 'R')):
    text(cx, cy, s_, 5.0, (214, 216, 222, 255), FC)
small = np.asarray(art.resize((X1 - X0, Y1 - Y0), Image.BOX)).astype(np.int32)
# the new texels: the drawing over the page's background (straight alpha over clear black)
a = small[..., 3:4] / 255.0
new = bg.copy()
new[..., :3] = np.round(small[..., :3] * a).astype(np.int32)  # (over black)
new[..., 3] = np.round(small[..., 3] + bg[..., 3] * (1 - a[..., 0])).astype(np.int32)
new[..., :3] = np.where(new[..., 3:4] > 0, np.round(new[..., :3] * 255.0 / np.maximum(new[..., 3:4], 1)), 0).astype(np.int32)
old = clean[Y0:Y1, X0:X1]
ov = np.zeros((512, 512, 4), np.int32)
ref = np.zeros((512, 512, 4), np.int32)
# the callout lines every page has (straight bright runs over the old pad) stay over the new one
lum = old[..., :3].mean(-1); sat = old[..., :3].max(-1) - old[..., :3].min(-1)
bright = (lum > 120) & (sat < 40) & (old[..., 3] > 0)
def runs(b, axis, n=8):
    b = b if axis == 1 else b.T
    out = np.zeros_like(b)
    for i, row in enumerate(b):
        x = 0
        while x < len(row):
            if row[x]:
                e = x
                while e < len(row) and row[e]: e += 1
                if e - x >= n: out[i, x:e] = True
                x = e
            else: x += 1
    return out if axis == 1 else out.T
line = runs(bright, 1) | runs(bright, 0)
line[140 - Y0:205 - Y0, 168 - X0:202 - X0] = False  # the PS mark, PlayStation and ANALOG are no lines
changed = (np.abs(new - old).max(-1) > 2) & ~line
sub = ov[Y0:Y1, X0:X1]
sub[changed] = new[changed]
sub[changed, 3] = np.maximum(new[changed, 3], 1)
ref[Y0:Y1, X0:X1] = old
ref[Y0:Y1, X0:X1, 3] = 255  # every texel of the area counts (the background's black included)
Image.fromarray(ov.astype(np.uint8)).save(f'{out}/any-00002653.1x.png')
Image.fromarray(ref.astype(np.uint8)).save(f'{out}/any-00002653.ref.png')
# previews: each page as the runtime makes it
for i, pg in enumerate(pages):
    m = (ov[..., 3] > 0) & (np.abs(pg[..., :3] - ref[..., :3]).max(-1) <= 24) & (ref[..., 3] > 0)
    r = pg.copy(); r[m] = ov[m]
    im = Image.fromarray(r.astype(np.uint8)); b = Image.new('RGBA', im.size, (52, 58, 70, 255)); b.alpha_composite(im)
    b.crop((0, 30, 512, 300)).resize((1024, 540), Image.NEAREST).save(f'{out}/xpage{i}.png')
print(int(changed.sum()), 'texels changed')
