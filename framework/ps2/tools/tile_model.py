#!/usr/bin/env python3
# tile_model.py: as entradas das listas dos ladrilhos de um lote de linhas, por forma de ladrilho, a partir das linhas [shape] de uma imagem
# (PS2_BATCH_LOG=<frame>: só as imagens que desenham; um jogo a 25 imagens/s desenha em vblanks alternados). Modela tiles.cpp add_spans
# (linhas: em cada fila de ladrilhos só os que o caminho alcança, margens 1,75 / 0,75 px) com o caminho de canto a canto da caixa, e diz a
# orientação das linhas. Para decidir antes de programar se outra forma de ladrilho daria menos trabalho (FFX 23/12: o modelo deu 264 867
# entradas com 4x4 para 264 845 reais; 8x2 e 2x8 davam mais).
# Uso: python tile_model.py <log com [shape]> [tpsm do lote, ex. 10] [ladrilhos LxA em píxeis nativos, ex. 4x4 8x2 2x8]
import sys, re, math, collections, statistics as st
path = sys.argv[1]
want = int(sys.argv[2]) if len(sys.argv) > 2 else None
geoms = [tuple(map(int, g.split('x'))) for g in sys.argv[3:]] or [(4, 4), (8, 2), (2, 8)]
pat = re.compile(r'box (-?\d+) (-?\d+) (-?\d+) (-?\d+) tex (\d) ok (\d) rect .* tbp (\d+) tpsm (\d+) fbp (\d+) fpsm (\d+)')
shapes = []
for line in open(path, errors='replace'):
    m = pat.search(line)
    if m: shapes.append(tuple(map(int, m.groups())))
print('formas', len(shapes))
print('(tpsm, fpsm, fbp) mais comuns:', collections.Counter((s[7], s[9], s[8]) for s in shapes).most_common(6))
lines = [s for s in shapes if want is None or s[7] == want]
if not lines: sys.exit('nenhuma forma com esse tpsm')
W = [s[2] - s[0] for s in lines]; H = [s[3] - s[1] for s in lines]
print('formas escolhidas %d; caixa: largura mediana %d, altura mediana %d' % (len(lines), st.median(W), st.median(H)))
cls = collections.Counter()
for w, h in zip(W, H):
    r = h / max(w, 1)
    cls['deitada <0,1' if r < 0.1 else 'baixa <0,5' if r < 0.5 else 'diagonal <2' if r < 2 else 'alta <10' if r < 10 else 'em pé'] += 1
print('orientação:', dict(cls))
def entries(tw, th):
    tot = 0
    for (x0, y0, x1, y1, *_) in lines:
        ax, ay, bx, by = x0 + 1, y0 + 1, x1 - 1, y1 - 1   # a caixa tem um píxel a mais de cada lado
        dx, dy = bx - ax, by - ay
        for ty in range(math.floor(y0 / th), math.floor(y1 / th) + 1):
            ya, yb = ty * th - 1.75, (ty + 1) * th + 0.75
            lo, hi = 0.0, 1.0
            if dy:
                a, b = (ya - ay) / dy, (yb - ay) / dy
                lo, hi = max(lo, min(a, b)), min(hi, max(a, b))
                if lo > hi: continue
            elif ay < ya or ay > yb: continue
            xa, xb = ax + dx * lo, ax + dx * hi
            r0 = max(math.floor(x0 / tw), math.floor((min(xa, xb) - 0.75) / tw))
            r1 = min(math.floor(x1 / tw), math.floor((max(xa, xb) + 1.75) / tw))
            if r0 <= r1: tot += r1 - r0 + 1
    return tot
for g in geoms:
    print('ladrilho %dx%d nativos: %d entradas' % (g[0], g[1], entries(*g)))
