#!/usr/bin/env python3
"""The launcher's lettering, drawn here: tall, narrow Roman capitals with bracketed wedge serifs, 100 units high. word('FFX', stem, thin, gap) gives (shapes, width).
Nothing is taken from a font. Small sizes ask for heavier thin strokes. Every serif follows the slant of the stroke it ends, so nothing steps at the joins.
    python3 lettering.py            writes lettering.inc, which launcher.cpp has in it: the title and the word Play in every language
    python3 lettering.py look.html  the same to look at"""
import math, os, re, sys
O, H, E = 5.5, 9.5, 1.3   # how far a serif stands out, how far its curve runs up the stroke, how thick its edge is


def stroke(x0, x1, w, y0=0, y1=100, top=(O, O), bot=(O, O), wb=None):
    """A stroke whose left edge goes from (x0, y0) to (x1, y1), w wide on the level (wb at its foot); top and bot: the serif's reach to the left and right (None: a plain end; 0: no serif on that side)."""
    wb = wb or w; n = y1 - y0; L = lambda y: x0 + (x1 - x0) * (y - y0) / n; R = lambda y: L(y) + w + (wb - w) * (y - y0) / n
    p = []
    if top:
        a, b = top
        p += [f'M{L(y0+H):.2f} {y0+H:.2f}', f'Q{L(y0+E+.7):.2f} {y0+E+.7:.2f} {x0-a:.2f} {y0+E:.2f}L{x0-a:.2f} {y0:.2f}' if a else f'L{x0:.2f} {y0:.2f}',
              f'L{x0+w+b:.2f} {y0:.2f}L{x0+w+b:.2f} {y0+E:.2f}Q{R(y0+E+.7):.2f} {y0+E+.7:.2f} {R(y0+H):.2f} {y0+H:.2f}' if b else f'L{x0+w:.2f} {y0:.2f}L{R(y0+H):.2f} {y0+H:.2f}']
    else: p += [f'M{x0:.2f} {y0:.2f}L{x0+w:.2f} {y0:.2f}']
    if bot:
        a, b = bot
        p += [f'L{R(y1-H):.2f} {y1-H:.2f}', f'Q{R(y1-E-.7):.2f} {y1-E-.7:.2f} {x1+wb+b:.2f} {y1-E:.2f}L{x1+wb+b:.2f} {y1:.2f}' if b else f'L{x1+wb:.2f} {y1:.2f}',
              f'L{x1-a:.2f} {y1:.2f}L{x1-a:.2f} {y1-E:.2f}Q{L(y1-E-.7):.2f} {y1-E-.7:.2f} {L(y1-H):.2f} {y1-H:.2f}' if a else f'L{x1:.2f} {y1:.2f}L{L(y1-H):.2f} {y1-H:.2f}']
    else: p += [f'L{x1+wb:.2f} {y1:.2f}L{x1:.2f} {y1:.2f}']
    return ''.join(p) + 'Z'


def arm(x0, x1, y, t, dn=0, up=0):
    """A thin arm at height y with a wedge at its end that goes down and up."""
    p = f'M{x0:.2f} {y:.2f}'
    p += f'L{x1-9:.2f} {y:.2f}Q{x1-1.9:.2f} {y:.2f} {x1-E:.2f} {y-up:.2f}L{x1:.2f} {y-up:.2f}' if up else f'L{x1:.2f} {y:.2f}'
    p += f'L{x1:.2f} {y+t+dn:.2f}L{x1-E:.2f} {y+t+dn:.2f}Q{x1-1.9:.2f} {y+t:.2f} {x1-min(12, 6+dn*.4):.2f} {y+t:.2f}' if dn else f'L{x1:.2f} {y+t:.2f}'
    return p + f'L{x0:.2f} {y+t:.2f}Z'


def bowl(x, xr, y0, y1, s, t):
    """The bow of P and R: from inside the stem out and back, heaviest at its side, one smooth curve inside and outside."""
    m = (y0 + y1) / 2; r = xr - x; k = .553; h = (y1 - y0) / 2; f = x + r * .40; i = h - t; g = f - s * .10
    return (f'M{x:.2f} {y0:.2f}L{f:.2f} {y0:.2f}C{f+(xr-f)*k:.2f} {y0:.2f} {xr:.2f} {m-h*k:.2f} {xr:.2f} {m:.2f}C{xr:.2f} {m+h*k:.2f} {f+(xr-f)*k:.2f} {y1:.2f} {f:.2f} {y1:.2f}L{x:.2f} {y1:.2f}'
            f'L{x:.2f} {y1-t:.2f}L{g:.2f} {y1-t:.2f}C{g+(xr-s-g)*k:.2f} {y1-t:.2f} {xr-s:.2f} {m+i*k:.2f} {xr-s:.2f} {m:.2f}C{xr-s:.2f} {m-i*k:.2f} {g+(xr-s-g)*k:.2f} {y0+t:.2f} {g:.2f} {y0+t:.2f}L{x:.2f} {y0+t:.2f}Z')


def ring(cx, rx, s, t, a=1.3):
    """O: narrow, its weight at the sides."""
    def e(X, Y, d, k): return (f'{cx:.2f} {50-Y:.2f}C{cx+d*X*k:.2f} {50-Y:.2f} {cx+d*X:.2f} {50-Y*k:.2f} {cx+d*X:.2f} 50C{cx+d*X:.2f} {50+Y*k:.2f} {cx+d*X*k:.2f} {50+Y:.2f} {cx:.2f} {50+Y:.2f}'
                               f'C{cx-d*X*k:.2f} {50+Y:.2f} {cx-d*X:.2f} {50+Y*k:.2f} {cx-d*X:.2f} 50C{cx-d*X:.2f} {50-Y*k:.2f} {cx-d*X*k:.2f} {50-Y:.2f} {cx:.2f} {50-Y:.2f}Z')
    return 'M' + e(rx, 50 + a, 1, .58) + '@' + e(rx - s, 50 + a - t, -1, .56)


def glyph(c, s, t):
    x = 6; i = x + s - 1.5   # the stem's place, and where an arm starts inside it
    if c == 'F': return stroke(x, x, s, top=(O, 0)) + arm(x, 39, 0, t, 17) + arm(i, 31, 46, t, 9, 9), 42
    if c == 'E': return stroke(x, x, s, top=(O, 0), bot=(O, 0)) + arm(x, 38, 0, t, 16) + arm(i, 30.5, 46, t, 8.5, 8.5) + arm(x, 40.5, 100 - t, t, 0, 19), 43.5
    if c == 'L': return stroke(x, x, s, bot=(O, 0)) + arm(x, 38, 100 - t, t, 0, 21), 40
    if c == 'P': return stroke(x, x, s, top=(O, 0)) + bowl(i, 41, 0, 54, s, t), 42.5
    if c == 'R':   # the leg leaves the bow under its middle and ends in a foot of its own
        a = x + s + 1.5
        return (stroke(x, x, s, top=(O, 0)) + bowl(i, 40, 0, 51, s, t) + f'M{a:.2f} {51-t*.6:.2f}L{a+s*1.02:.2f} {51-t*.6:.2f}C{a+s*1.02+6:.2f} 66 {40+s*.28:.2f} 86 {42+s*.42:.2f} 95.5C{42.6+s*.45:.2f} 97.7 {44+s*.45:.2f} 98.7 {46.5+s*.45:.2f} 98.7L{46.5+s*.45:.2f} 100L{34+s*.2:.2f} 100C{31:.2f} 90 {a+7:.2f} 68 {a:.2f} {51-t*.6:.2f}Z'), 49 + s * .3
    if c == 'O': return ring(24, 22.5, s * 1.06, t), 48
    if c == 'C':
        a, v = 1.3, 2 + s * 1.06
        return (f'M42 28L42 1.5L40.7 1.5L39.300 5.600C35.500 1.300 31 {-a} 26 {-a}C11.500 {-a} 1.500 20 1.500 50C1.500 80 11.500 {100+a} 26 {100+a}C34.500 {100+a} 40.500 93.500 43 79L41.700 78.600C39 91 34 {100+a-t} 27.500 {100+a-t}'
                f'C17.500 {100+a-t} {v:.2f} 80 {v:.2f} 50C{v:.2f} 20 17.500 {-a+t} 27.500 {-a+t}C34.500 {-a+t} 39 11 40.700 28Z'), 45.5
    if c == 'M':   # a thin stem, the heavy stroke down to the middle, a thin one up, the heavy stem
        q, z = t * 1.1, 60 - s * .3; v = 33 + s * .1
        return stroke(6, 6, q, top=(O, 0)) + stroke(6, v - s * .5, s, top=None, bot=None, wb=s * .62) + stroke(z + s * .3, v - s * .5 + s * .1, q, top=None, bot=None, wb=s * .5) + stroke(z, z, s, top=(0, O)), z + s + 6
    if c == 'A':   # both strokes share the flat top
        q = t * 1.05; X = 21; f = lambda y, a, b: a + (b - a) * y / 100
        return stroke(X, 40.5, s * 1.04, top=None) + stroke(X, 7, q, top=None) + f'M{f(67,X,7)+q*.5:.2f} 67L{f(67,X,40.5)+s*.5:.2f} 67L{f(67+t,X,40.5)+s*.5:.2f} {67+t:.2f}L{f(67+t,X,7)+q*.5:.2f} {67+t:.2f}Z', 47 + s
    if c == 'Y':
        q = t * 1.1; X = 20
        return stroke(X, X, s, y0=54, top=None) + stroke(4.5, X, s, y1=56, bot=None) + stroke(X + s + 10, X + s - q, q, y1=56, bot=None), 36 + s + q
    if c == 'X':
        q = t * 1.1; w = s * 1.08
        return stroke(5, 40, w) + stroke(40 + w * .5 - q * .5, 5 + w * .5 - q * .5, q), 46 + s
    if c == 'I': return stroke(x, x, s), x + s + 6
    if c == 'N':   # a thin stem, the heavy stroke down, a thin stem that ends on it
        q = t * 1.1; z = 39 + s * .3
        return stroke(6, 6, q, top=(O, 0)) + stroke(6, z + q - s * .62, s, top=None, bot=None, wb=s * .62) + stroke(z, z, q, bot=None), z + q + 6
    if c == 'U':   # the heavy stem runs round into the thin one
        q = t * 1.1; z = 34 + s * .3; m = (x + z + q) / 2; a = 101.3; y = 66
        return (stroke(x, x, s, y1=y + 1, bot=None) + stroke(z, z, q, y1=y + 1, bot=None) + f'M{x:.2f} {y:.2f}L{x+s:.2f} {y:.2f}C{x+s:.2f} 86 {m-2:.2f} {a-t:.2f} {m+3:.2f} {a-t:.2f}C{z-3:.2f} {a-t:.2f} {z:.2f} 86 {z:.2f} {y:.2f}'
                f'L{z+q:.2f} {y:.2f}C{z+q:.2f} 90 {m+10:.2f} {a:.2f} {m+1:.2f} {a:.2f}C{m-9:.2f} {a:.2f} {x:.2f} 90 {x:.2f} {y:.2f}Z'), z + q + 6
    if c == 'G':   # the C, its lower end held by a short stem
        p, _ = glyph('C', s, t); z = 34.5
        return p + stroke(z, z, s, y0=56, y1=93, bot=None) + f'M{z:.2f} 92L{z+s:.2f} 92L{z+s:.2f} 93C{z+s-4:.2f} 97.5 36 101.3 28 101.3L28 {101.3-t:.2f}C31.5 {101.3-t:.2f} {z:.2f} 96 {z:.2f} 92Z', z + s + 5.5
    if c == 'J':   # its foot goes away to the left
        z = 14
        return stroke(z, z, s, y1=77, bot=None) + f'M{z:.2f} 76L{z+s:.2f} 76C{z+s:.2f} 93 {z+1:.2f} 103.500 {z-10:.2f} 102L{z-10.5:.2f} {102-t*.9:.2f}C{z-3:.2f} {102-t*.7:.2f} {z:.2f} 93 {z:.2f} 76Z', z + s + 6
    if c == 'S':   # one line through both bows, thin at the top and the bottom, heavy where it crosses; a beak at each end
        C = [((35, 13), (31, 3.5), (26, .6), (20, .6)), ((20, .6), (10, .6), (3.5 + s * .4, 10), (3.5 + s * .4, 23)), ((3.5 + s * .4, 23), (3.5 + s * .4, 45), (39 - s * .4, 50), (39 - s * .4, 76)), ((39 - s * .4, 76), (39 - s * .4, 90), (31, 99.4), (21, 99.4)), ((21, 99.4), (13, 99.4), (8, 95), (4, 85))]
        L, R, n = [], [], 14
        for k, b in enumerate(C):
            for i in range(n + (k == 4)):
                u = i / n; v = 1 - u; P = [v**3 * b[0][e] + 3 * v * v * u * b[1][e] + 3 * v * u * u * b[2][e] + u**3 * b[3][e] for e in (0, 1)]
                D = [3 * v * v * (b[1][e] - b[0][e]) + 6 * v * u * (b[2][e] - b[1][e]) + 3 * u * u * (b[3][e] - b[2][e]) for e in (0, 1)]; l = math.hypot(*D) or 1
                w = (t + (s * 1.06 - t) * math.sin(math.pi * min(1, max(0, (k + u - .75) / 3.5)))**1.5) / 2
                L.append((P[0] + D[1] / l * w, P[1] - D[0] / l * w)); R.append((P[0] - D[1] / l * w, P[1] + D[0] / l * w))
        o = 'M' + 'L'.join(f'{a:.2f} {b:.2f}' for a, b in L + R[::-1]) + 'Z'
        return o + 'M37 27L35.700 27C34.500 17 31.500 9.500 28.500 5L35.700 1.500L37 1.500Z' + 'M2.500 73L3.800 73C5 83 8 90.500 11 95L3.800 98.500L2.500 98.500Z', 42.5
    raise ValueError(c)


def word(w, stem, thin, gap, kern={}):
    x = 0; o = []
    for i, c in enumerate(w):
        p, a = glyph(c, stem, thin); n = 0; q = []
        for t in re.findall(r'[A-Z@]|-?\d*\.?\d+', p):
            if t.isalpha() or t == '@': q.append(t); n = 0
            else: q.append(f'{float(t)+x:.2f}' if n % 2 == 0 else f'{float(t):.2f}'); n += 1
        o.append(' '.join(q)); x += a + gap + kern.get(w[i:i + 2], 0)
    return ''.join('<path d="M' + part.replace('@', 'M').strip() + '"/>' for part in ''.join(o).split('M')[1:]), round(x - gap, 1)


PLAY = [('en', 'PLAY'), ('pt', 'JOGAR'), ('fr', 'JOUER'), ('es', 'JUGAR'), ('de', 'SPIELEN'), ('it', 'GIOCA'), ('ja', 'PLAY')]   # (Japanese games write it that way too)
KERN = {'LA': -10, 'AY': -16, 'PL': 2, 'JO': -2, 'GA': -5, 'AR': -4, 'CA': -5}
SMALL = .235   # RECOMP's height beside FFX's; its letters are spread until both are equally wide


def words():
    a = word('FFX', 10, 3.2, 5)
    yield 'ffx', a
    yield 'recomp', word('RECOMP', 12.5, 6, ((a[1] - 5) / SMALL - word('RECOMP', 12.5, 6, 0)[1]) / 5)
    for lang, w in PLAY: yield lang, word(w, 11, 4.2, 22 if len(w) < 5 else 17 if len(w) < 7 else 13, KERN)


if __name__ == '__main__':
    if len(sys.argv) > 1:
        open(sys.argv[1], 'w').write('<body style="margin:0;background:#2a1d14"><script>const ready=true</script>' + ''.join(f'<svg style="display:block;margin:12px 30px" height="170" viewBox="-3 -4 {w[1]+6} 108" fill="#fbead2">{w[0]}</svg>' for _, w in words()))
    else:
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lettering.inc'), 'w', newline='\n') as f:
            f.write('// The title and the word Play in every language, as outlines 100 units high (written by lettering.py, which draws them; nothing is taken from a font): name, width, the shapes, one after the other\n')
            for name, (p, w) in words():
                shapes = [re.sub(r'(?<=\d)\.0+(?=[A-Z ]|$)|(\.\d*?[1-9])0+(?=[A-Z ]|$)', r'\1', d.strip()) for d in re.findall(r'd="([^"]*)"', p)]
                f.write('{"%s", %.1ff,\n' % (name, w) + ''.join('    "%s|"\n' % d for d in shapes) + '},\n')
