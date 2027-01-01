#!/usr/bin/env python3
"""Checks the places of the scene skip (assets/scene/scene.txt, assets/international/scene.txt) in the programs they are for.

    scene_places.py                    without a disc: every place is hooked where the build for each disc hooks it, lies in a function that the rules name with its sum, and each of these
                                       functions begins at an entry point of that program (recomp/entries.txt; the German and Spanish one moved by recomp/de-es.shift)
    scene_places.py --program <elf>    and with the program of a disc (SCES_504.90 to 94, SLPS_250.88): the sums are those of the functions in it
    scene_places.py --program <elf> --sums   prints the "code" lines for that program, to write the rules

The sum of a function (scene_rules.hpp code_sum) leaves out where its calls go, so it is the same in all five European programs; the addresses of the game's data are part of it.
"""
import argparse, importlib.util, re, struct, sys
from pathlib import Path

GAME = Path(__file__).resolve().parents[1]
EUROPE = ['SCES_504.90', 'SCES_504.91', 'SCES_504.93']   # English, French, Italian: one code; German and Spanish: another
MOVED = ['SCES_504.92', 'SCES_504.94']


def rules_of(path):
    pcs, code = [], []
    for line in path.read_text().splitlines():
        w = line.split('#')[0].split()
        if not w:
            continue
        if w[0] in ('tick', 'line', 'native', 'result', 'poll', 'turn', 'unseen', 'seldom'):
            pcs.append((w[0], [int(w[1], 0)] * 2))
        elif w[0] in ('page', 'call', 'leave', 'brief'):
            pcs.append((w[0], [int(w[1], 0), int(w[2], 0)]))
            if w[0] == 'call':
                pcs.append(('nothing', [int(w[4], 0)] * 2))
        elif w[0] == 'sparse':
            pcs += [(w[0], [int(x, 0) for x in (t.split('/') * 2)[:2]]) for t in w[1:]]
        elif w[0] == 'voice' and len(w) > 4:
            pcs.append((w[0], [int(w[4], 0)] * 2))
        elif w[0] == 'code':
            a, b = int(w[1], 0), int(w[2], 0)
            code.append((a, b or a, int(w[3], 0), int(w[4], 16)))
    return pcs, code


def hooks_of(path):
    return {int(m[1], 16) for m in re.finditer(r'^([0-9A-Fa-f]+)\s+hook\b', path.read_text(), re.M)}


def entries_of(path):
    return {int(m[1], 16) for m in re.finditer(r'^([0-9A-Fa-f]{5,8})\b', path.read_text(), re.M)}


def shift(path):
    marks = [(int(a, 16), int(b, 16)) for a, b in re.findall(r'^([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)\s*$', path.read_text(), re.M)]
    return lambda a: a + sum(n for at, n in marks if a >= at)


def code_sum(words):
    h = 0xCBF29CE484222325
    for w in words:
        if w >> 26 in (2, 3):
            w &= 0xFC000000
        for b in w.to_bytes(4, 'little'):
            h = (h ^ b) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h


class Program:
    def __init__(self, path):
        self.data = Path(path).read_bytes()
        at, n = struct.unpack_from('<I', self.data, 28)[0], struct.unpack_from('<H', self.data, 44)[0]
        self.parts = [struct.unpack_from('<5I', self.data, at + 32 * i)[1:5] for i in range(n)]

    def words(self, address, count):
        for offset, va, _, size in self.parts:
            if va <= address and address + 4 * count <= va + size:
                return struct.unpack_from(f'<{count}I', self.data, offset + address - va)
        return ()


def check(name, which, pcs, code, hooks, entries, program):
    bad = []
    for kind, at in pcs:
        if kind in ('sparse', 'nothing'):   # (functions that are called: they are not in the rules' code, for another one there would only not be known)
            if at[which] not in entries:
                bad.append(f'{kind} {at[which]:08X} is not an entry point')
            continue
        if kind != 'voice' and at[which] not in hooks:
            bad.append(f'{kind} {at[which]:08X} is not hooked')
        if not any(c[which] <= at[which] < c[which] + 4 * c[2] for c in code):
            bad.append(f'{kind} {at[which]:08X} is in no function of the rules')
    for c in code:
        if c[which] not in entries:
            bad.append(f'{c[which]:08X} is not an entry point')
        if program and code_sum(program.words(c[which], c[2])) != c[3]:
            bad.append(f'{c[which]:08X} is another function in this program')
    print(f'{name}: {len(pcs)} places in {len(code)} functions{", their sums in the program too" if program else ""}: ' + ('; '.join(bad) if bad else 'all right'))
    return not bad


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--program')
    p.add_argument('--sums', action='store_true')
    a = p.parse_args()
    program = Program(a.program) if a.program else None
    of = Path(a.program).name.upper() if a.program else ''
    moved, ok = shift(GAME / 'recomp/de-es.shift'), True
    pcs, code = rules_of(GAME / 'assets/scene/scene.txt')
    hooks, entries = hooks_of(GAME / 'patches/widescreen.toggles'), entries_of(GAME / 'recomp/entries.txt')
    inter = GAME / 'assets/international/scene.txt'
    sets = [('English, French and Italian', EUROPE, 0, pcs, code, hooks, entries), ('German and Spanish', MOVED, 1, pcs, code, {moved(h) for h in hooks}, {moved(e) for e in entries})]
    if inter.exists():
        sets.append(('International', ['SLPS_250.88'], 0, *rules_of(inter), hooks_of(GAME / 'recomp/international/toggles.txt'), entries_of(GAME / 'recomp/international/entries.txt')))
    if program and not any(of in s[1] for s in sets):
        sys.exit(f'{of} is not a program of these discs')
    for name, discs, which, pcs, code, hooks, entries in sets:
        mine = program if of in discs else None
        if a.sums:
            for c in code if mine else ():
                print(f'code 0x{c[0]:06X} {"0x%06X" % c[1] if c[1] != c[0] else "0"} {c[2]} {code_sum(mine.words(c[which], c[2])):016X}')
            continue
        ok = check(name, which, pcs, code, hooks, entries, mine) and ok
    sys.exit(not ok)


if __name__ == '__main__':
    main()
