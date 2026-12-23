# shift_addresses.py <shift file> <entries.txt in> <entries.txt out> <toggles in> <toggles out>
# The entry points and the patched instructions of the English program (SCES_504.90), moved to where the same code is in another
# European program (German and Spanish: recomp/de-es.shift). Addresses only: nothing of the game is read or written.
import sys

def load_shift(path):
    steps = []
    for line in open(path):
        line = line.split('#')[0].split()
        if len(line) == 2: steps.append((int(line[0], 16), int(line[1], 16)))
    return sorted(steps)

def moved(addr, steps):
    return addr + sum(more for at, more in steps if addr >= at)

steps = load_shift(sys.argv[1])
with open(sys.argv[3], 'w', newline='\n') as out:
    for line in open(sys.argv[2]):
        w = line.strip()
        if not w or w.startswith('#'): out.write(line if line.endswith('\n') else line + '\n'); continue
        out.write('%x\n' % moved(int(w.split()[0], 16), steps))
with open(sys.argv[5], 'w', newline='\n') as out:
    for line in open(sys.argv[4]):
        body = line.split('#')[0].split()
        if len(body) >= 4:
            addr = int(body[0], 16)
            rest = line[line.index(body[0]) + len(body[0]):]
            out.write('%08X%s' % (moved(addr, steps), rest if rest.endswith('\n') else rest + '\n'))
        else:
            out.write(line if line.endswith('\n') else line + '\n')
print('%s: %d steps' % (sys.argv[1], len(steps)))
