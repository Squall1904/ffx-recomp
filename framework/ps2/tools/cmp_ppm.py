# (framework/ps2/tools) # compare the present shots of runs (P6 .ppm): every frame that both have
import sys, os, numpy as np
def ppm(p):
    with open(p, 'rb') as f: d = f.read()
    # header: P6 <ws> W <ws> H <ws> 255 <one ws byte> data
    vals, i = [], 2
    while len(vals) < 3:
        while d[i:i+1].isspace(): i += 1
        if d[i:i+1] == b'#':
            while d[i:i+1] not in (b'\n', b''): i += 1
            continue
        j = i
        while not d[j:j+1].isspace(): j += 1
        vals.append(int(d[i:j])); i = j
    i += 1
    w, h = vals[0], vals[1]
    return np.frombuffer(d[i:i + w*h*3], np.uint8).reshape(h, w, 3)
root, ref = sys.argv[1], sys.argv[2]
for other in sys.argv[3:]:
    a_dir, b_dir = os.path.join(root, ref), os.path.join(root, other)
    common = sorted(set(f for f in os.listdir(a_dir) if f.endswith('.ppm')) & set(f for f in os.listdir(b_dir) if f.endswith('.ppm')))
    same, worst = 0, []
    for f in common:
        a = ppm(os.path.join(a_dir, f)).astype(np.int16); b = ppm(os.path.join(b_dir, f)).astype(np.int16)
        if a.shape == b.shape and not (a != b).any(): same += 1; continue
        d = np.abs(a - b).max(axis=2)
        worst.append((int((d > 24).sum()), f, int(d.max())))
    worst.sort(reverse=True)
    print('   %s contra %s: %d imagens em comum, %d iguais ao píxel, %d diferentes' % (other, ref, len(common), same, len(common) - same))
    for k, f, m in worst[:10]: print('      %s: %d píxeis com diferença > 24 (máx %d)' % (f, k, m))
