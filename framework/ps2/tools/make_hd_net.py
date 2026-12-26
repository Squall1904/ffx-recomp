#!/usr/bin/env python3
# Usage: python make_hd_net.py <realesr-general-x4v3.pth> <hd-scenery.net>
# Writes the weights of a Real-ESRGAN "SRVGGNetCompact" network (https://github.com/xinntao/Real-ESRGAN, BSD 3-Clause, Copyright (c) 2021 Xintao
# Wang) in the format runtime/src/gs/gpu/hd_made.cpp of the PS2 engine reads: "HDM1", the channels, the number of 3x3 layers, then for each layer
# its outputs and inputs, the weights, the biases and (but for the last) the slopes of the PReLU after it, all as 16-bit floating point numbers.
# The .pth file is a zip with a pickle that only names tensors: it is read here without PyTorch, and nothing in it is run.
import collections, io, pickle, struct, sys, zipfile
import numpy as np

TYPES = {'FloatStorage': np.float32, 'HalfStorage': np.float16, 'LongStorage': np.int64}

def load(path):
    z = zipfile.ZipFile(path)
    pkl = [n for n in z.namelist() if n.endswith('data.pkl')][0]
    root = pkl[:-len('data.pkl')]
    def rebuild(storage, offset, size, stride, *more):
        a = np.frombuffer(z.read(root + 'data/' + storage[1]), dtype=TYPES[storage[0]])
        n = int(np.prod(size)) if size else 1
        return a[offset:offset + n].reshape(size).astype(np.float32)
    class Reader(pickle.Unpickler):
        def find_class(self, module, name):
            if (module, name) == ('torch._utils', '_rebuild_tensor_v2'): return rebuild
            if (module, name) == ('collections', 'OrderedDict'): return collections.OrderedDict
            if module == 'torch' and name in TYPES: return name
            raise pickle.UnpicklingError('not allowed: %s.%s' % (module, name))
        def persistent_load(self, pid): return pid[1], pid[2]
    d = Reader(io.BytesIO(z.read(pkl))).load()
    for key in ('params_ema', 'params'):
        if key in d: return d[key]
    return d

p = load(sys.argv[1])
convs = [i for i in sorted({int(k.split('.')[1]) for k in p}) if p['body.%d.weight' % i].ndim == 4]
with open(sys.argv[2], 'wb') as f:
    f.write(b'HDM1' + struct.pack('<II', p['body.0.weight'].shape[0], len(convs)))
    for n, i in enumerate(convs):
        w = p['body.%d.weight' % i]
        f.write(struct.pack('<II', w.shape[0], w.shape[1]))
        f.write(w.astype('<f2').tobytes() + p['body.%d.bias' % i].astype('<f2').tobytes())
        if n + 1 < len(convs): f.write(p['body.%d.weight' % (i + 1)].astype('<f2').tobytes())
print(sys.argv[2], len(convs), 'layers')
