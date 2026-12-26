#!/usr/bin/env python3
"""Names for the places in a log: every ps2run.exe+0x... of the [hitch-stack] and [stall] lines becomes its function (the .exe's own symbol table).
usage: hitch_names.py <log> <ps2run.exe of that run> <llvm-cxxfilt or c++filt> [least looks, 2]
Prints, per hitch, the chains of functions with how often they were seen, the innermost first; at the end the functions of all hitches."""
import bisect, re, struct, subprocess, sys
from collections import Counter
log, exe, tool = sys.argv[1:4]
least = int(sys.argv[4]) if len(sys.argv) > 4 else 2
lines = [l.rstrip('\n') for l in open(log, encoding='utf-8', errors='replace')]
keep = [l for l in lines if l.startswith(('[hitch', '[stall]', '[gpu] HD', '[gpu] draw program version', '[film] a film'))]
want = sorted({int(x, 16) for l in keep for x in re.findall(r'ps2run\.exe\+0x([0-9a-f]+)', l)})
names = {}
def coff_symbols(path):
    """every function of the .exe's COFF symbol table, the static ones too (llvm-symbolizer leaves those out without debug info)"""
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3C)[0]
    nsec, _, table, count, opt = struct.unpack_from('<HIIIH', d, pe + 6)
    sections = [struct.unpack_from('<I', d, pe + 24 + opt + 40 * i + 12)[0] for i in range(nsec)]
    strings, out, i = table + 18 * count, [], 0
    while i < count:
        at = table + 18 * i
        value, sec, typ, cls, aux = struct.unpack_from('<IhHBB', d, at + 8)
        if 0 < sec <= nsec and typ >> 4 == 2:
            if d[at:at + 4] == b'\0\0\0\0':
                s = strings + struct.unpack_from('<I', d, at + 4)[0]
                name = d[s:d.index(b'\0', s)]
            else: name = d[at:at + 8].rstrip(b'\0')
            out.append((sections[sec - 1] + value, name.decode('latin1')))
        i += 1 + aux
    return sorted(out)
syms = coff_symbols(exe)
addr = [s[0] for s in syms]
found = {a: syms[bisect.bisect_right(addr, a) - 1][1] if syms and a >= addr[0] else hex(a) for a in want}
plain = sorted(set(found.values()))
r = subprocess.run([tool], input='\n'.join(plain) + '\n', capture_output=True, text=True, timeout=300)
nice = dict(zip(plain, r.stdout.split('\n')))
def short(n):
    n = re.sub(r'\(anonymous namespace\)::', '', nice.get(n, n))
    n = re.sub(r'<[^<>]*>', '', re.sub(r'<[^<>]*>', '', re.sub(r'<[^<>]*>', '', n)))
    n = re.sub(r'\(.*', '', n.replace('ps2::', '')) or n
    return n.strip().split(' ')[-1][:70]
for a in want: names[a] = short(found[a])
def named(l): return re.sub(r'ps2run\.exe\+0x([0-9a-f]+)', lambda m: names[int(m.group(1), 16)].replace(' ', '_'), l)
total = Counter()
for l in keep:
    m = re.match(r'\[hitch-stack\] (\w+) thread, (\d+) of (\d+) looks in \d+ ms:(.*)', l)
    if not m:
        print(named(l)[:420]); continue
    n = int(m.group(2)); chain = named(m.group(4)).split()
    for f in set(chain): total[(m.group(1), f)] += n
    if n >= least: print(f'      {n:3d}/{m.group(3)} {m.group(1)}: ' + ' < '.join(chain[:9])[:520])
print('\n== all hitches together (looks with the function anywhere in the chain)')
for (t, f), n in total.most_common(60): print(f'{n:5d} {t} {f}')
