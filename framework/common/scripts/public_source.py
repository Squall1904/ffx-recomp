#!/usr/bin/env python3
"""Makes the public source folder of a recomp from a list (framework.md 8.6): the code the release is built from, with nothing of the
game and nothing private in it, and checks it. Nothing is copied by hand.

    python public_source.py <game>/public_source.json [--words <file>]

public_source.json (paths relative to the project folder, the one above games/, like package.json):
  {"out": "_claude/codigo_publico",            # made again each time (a folder this script made before, or a new one)
   "root": "..",                               # only for a json outside games/<id>/: the project folder, from the json's folder
   "copy": [{"from": "../../framework/engines/ps2-native-recomp", "to": "framework/engines/ps2-native-recomp",
             "exclude": ["/build/", "/third_party/dxc/", "*.png"]},
            {"from": "games/<id>/game.toml", "to": "games/<id>/game.toml"}],   # later copies replace earlier ones (edited copies)
   "exclude": [".git/", "__pycache__/"],      # for every copy
   "forbid": [".iso", ".elf", ".bin", ".exe", ".dll", ".a", ".o"],             # extensions that must never be in it
   "forbid_names": ["SCES_504.90"],
   "big": 1500000, "big_ok": ["framework/.../smaa_area_tex.h"],              # files over "big" bytes stop it, except these
   "binary_ok": [".png", ".ico"],              # other files with zero bytes in them stop it
   "review": ["*.png", "*.ico"]}               # listed in the report for a person to look at (pictures: our own art only)
Exclude patterns work like .gitignore: "/x/" a folder at the top of "from", "a/b/" a path from the top, "x/" a folder anywhere, "*.png"
a file anywhere.
--words: a file OUTSIDE the public folder with private words (names, private folder paths), one per line. A file holding one
stops it. Never put them in the json (it is published).
Writes <out>_report.txt next to the folder: the files, the size and every finding. Exit 1 when a forbidden file, a big file, an unknown
binary or a private word is in it. Lines that look like keys and personal paths are listed with long tokens hidden, for a person to read.
"""
import fnmatch, json, os, re, shutil, sys

KEYWORDS = re.compile(r'api[_ -]?key|x-apikey|virustotal|passw|secret|bearer|private key|ghp_|github_pat_|\btoken\b', re.I)
PERSONAL = re.compile(r'[A-Za-z]:[\\/]+Users[\\/]+|/c/Users/|/home/[a-z]', re.I)
HEXRUN = re.compile(r'\b[0-9a-fA-F]{32,}\b')
LONG = re.compile(r'[A-Za-z0-9+/_-]{32,}')

def hide(line):
    return LONG.sub(lambda m: '<%d chars>' % len(m.group()), line.rstrip()[:300])

def matches(rel, is_dir, pats):
    base = rel.rsplit('/', 1)[-1]
    for p in pats:
        if p.endswith('/') and not is_dir:
            continue
        q = p.rstrip('/')
        if q.startswith('/') or '/' in q:
            if fnmatch.fnmatchcase(rel, q.lstrip('/')):
                return True
        elif fnmatch.fnmatchcase(base, q):
            return True
    return False

def main():
    args = sys.argv[1:]
    words_file = None
    if '--words' in args:
        i = args.index('--words'); words_file = args[i + 1]; del args[i:i + 2]
    if len(args) != 1:
        print(__doc__); return 2
    manifest = os.path.abspath(args[0])
    spec = json.load(open(manifest, encoding='utf-8'))
    # the project folder: <project>/games/<id>/public_source.json, or "root" (relative to the json's folder) for a json elsewhere
    root = os.path.normpath(os.path.join(os.path.dirname(manifest), spec['root'])) if 'root' in spec else \
        os.path.dirname(os.path.dirname(os.path.dirname(manifest)))
    out = os.path.normpath(os.path.join(root, spec['out']))
    report_path = out + '_report.txt'
    if not out.startswith(root + os.sep) or os.path.basename(out) in ('games', 'framework') or out.startswith(os.path.join(root, 'games')):
        print('out must be a folder of its own inside the project, outside games/:', out); return 1
    if os.path.exists(out) and not os.path.exists(report_path):
        print('%s exists and was not made by this script (no %s): not emptied' % (out, os.path.basename(report_path))); return 1
    words = []
    if words_file:
        words = [w.strip() for w in open(words_file, encoding='utf-8') if w.strip() and not w.startswith('#')]
    forbid = tuple(e.lower() for e in spec.get('forbid', []))
    forbid_names = {n.lower() for n in spec.get('forbid_names', [])}
    big, big_ok = spec.get('big', 1500000), set(spec.get('big_ok', []))
    binary_ok = tuple(e.lower() for e in spec.get('binary_ok', []))
    review = spec.get('review', [])
    common_ex = spec.get('exclude', [])

    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    placed, replaced = {}, 0
    for c in spec['copy']:
        src = os.path.normpath(os.path.join(root, c['from']))
        ex = common_ex + c.get('exclude', [])
        if os.path.isfile(src):
            pairs = [(src, c['to'])]
        elif os.path.isdir(src):
            pairs = []
            for d, dirs, files in os.walk(src):
                reld = os.path.relpath(d, src).replace('\\', '/')
                reld = '' if reld == '.' else reld + '/'
                dirs[:] = sorted(x for x in dirs if not matches(reld + x, True, ex))
                for f in sorted(files):
                    if not matches(reld + f, False, ex):
                        pairs.append((os.path.join(d, f), c['to'].rstrip('/') + '/' + reld + f))
        else:
            print('missing:', c['from']); return 1
        for s, t in pairs:
            dst = os.path.join(out, t)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            if t in placed:
                replaced += 1
            shutil.copyfile(s, dst)
            placed[t] = os.path.getsize(dst)

    errors, notes, pictures = [], [], []
    for t in sorted(placed):
        p = os.path.join(out, t)
        low = t.lower()
        if low.endswith(forbid) or os.path.basename(low) in forbid_names:
            errors.append('forbidden: ' + t)
        if placed[t] > big and t not in big_ok:
            errors.append('big (%d bytes): %s' % (placed[t], t))
        if matches(t, False, review):
            pictures.append('%8d %s' % (placed[t], t))
        data = open(p, 'rb').read()
        if b'\0' in data[:8192]:
            if not low.endswith(binary_ok):
                errors.append('binary: ' + t)
            continue
        text = data.decode('utf-8', 'replace')
        for w in words:
            if w.lower() in text.lower():
                errors.append('private word #%d: %s' % (words.index(w) + 1, t))   # the word itself is not written down
        for n, line in enumerate(text.splitlines(), 1):
            if PERSONAL.search(line):
                notes.append('path %s:%d: %s' % (t, n, hide(line)))
            if KEYWORDS.search(line):
                notes.append('key? %s:%d: %s' % (t, n, hide(line)))
            elif HEXRUN.search(line):
                notes.append('hex  %s:%d: %s' % (t, n, hide(line)))

    tops = {}
    for t, s in placed.items():
        k = '/'.join(t.split('/')[:3])
        n, b = tops.get(k, (0, 0)); tops[k] = (n + 1, b + s)
    with open(report_path, 'w', encoding='utf-8', newline='\n') as r:
        r.write('public source: %s\n%d files, %.1f MB, %d replaced by a later copy\n\n' % (out, len(placed), sum(placed.values()) / 1e6, replaced))
        r.write('== must not go out (%d)\n' % len(errors) + ''.join(e + '\n' for e in errors))
        r.write('\n== pictures to look at (%d): our own art only\n' % len(pictures) + ''.join(x + '\n' for x in pictures))
        r.write('\n== lines to read (%d): keys, personal paths, long numbers (tokens of 32+ characters hidden)\n' % len(notes))
        r.write(''.join(x + '\n' for x in notes))
        r.write('\n== folders\n' + ''.join('%6d %9.1f KB %s\n' % (n, b / 1024, k) for k, (n, b) in sorted(tops.items())))
        r.write('\n== files\n' + ''.join('%9d %s\n' % (placed[t], t) for t in sorted(placed)))
    print('%d files, %.1f MB; %d must not go out, %d pictures, %d lines to read: %s' % (
        len(placed), sum(placed.values()) / 1e6, len(errors), len(pictures), len(notes), report_path))
    return 1 if errors else 0

if __name__ == '__main__':
    sys.exit(main())
