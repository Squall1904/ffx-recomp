#!/usr/bin/env python3
"""Builds a game's output folder from a whitelist (framework.md 8.1): nothing is copied by hand.

    python package.py <game>/package.json [--zip]

package.json (paths relative to the project folder, the one above games/):
  {"out": "games/<id>/output/<Name>",
   "files": [{"from": ["path", "other path if the first is missing"], "to": "bin/x.exe"},
             {"from": "folder", "to": "folder"}],          # a folder is copied whole
   "text": {"VERSION": "1.0.0"},                            # small files written as given
   "forbid": [".iso", ".ps2", ...],                        # extensions that must never be in the output (game files, saves, logs)
   "forbid_names": ["ps2run.exe"],                         # file names that must never be in it (a program built with the game's code)
   "zip": "name-1.0.0-windows-x64.zip",                    # the release zip's name (--zip), next to the output folder
   "keep": ["savefiles", "games/x/states"]}                # the player's files and folders (saves, save states, settings, the compiled
                                                            # cache, logs) that a new build leaves in place; never checked, counted or zipped
The output folder is emptied first. Stops with an error when a file is missing or a forbidden file would go in.
"""
import filecmp, json, os, shutil, sys, zipfile

def main():
    if len(sys.argv) < 2:
        print(__doc__); return 2
    manifest = os.path.abspath(sys.argv[1])
    root = os.path.dirname(os.path.dirname(os.path.dirname(manifest)))   # <project>/games/<id>/package.json -> <project>
    spec = json.load(open(manifest, encoding="utf-8"))
    out = os.path.normpath(os.path.join(root, spec["out"]))
    if not out.startswith(os.path.join(root, "games")):
        print("out must be inside the project's games folder:", out); return 1
    forbid = tuple(e.lower() for e in spec.get("forbid", []))
    forbid_names = {n.lower() for n in spec.get("forbid_names", [])}
    keep = [os.path.normpath(k) for k in spec.get("keep", [])]
    held = out + ".keep"   # the player's files wait here while the output is made again
    def files_in(p):
        return sum(len(n) for _, _, n in os.walk(p)) if os.path.isdir(p) else (1 if os.path.exists(p) else 0)
    def merge(src, dst):   # moves src into dst; what dst already has stays as it is (and src's copy of it too)
        if not os.path.exists(dst):
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            os.rename(src, dst)
            return
        if os.path.isdir(src) and os.path.isdir(dst):
            for n in os.listdir(src):
                merge(os.path.join(src, n), os.path.join(dst, n))
            if not os.listdir(src): os.rmdir(src)
        elif os.path.isfile(src) and os.path.isfile(dst) and filecmp.cmp(src, dst, shallow=False):
            os.remove(src)   # the same file on both sides
    def restore():
        # The player's files go back. The held folder is removed only when nothing is left in it: a file that could not go back stays
        # there (2026-12-20: a run that stopped half-way, then the next run's restore skipped a kept folder that was there again,
        # empty, and removed the held copy of the saves with it)
        for k in keep:
            src, dst = os.path.join(held, k), os.path.join(out, k)
            if os.path.exists(src): merge(src, dst)
        left = files_in(held)
        if left:
            print(f"KEPT: {left} of the player's files could not go back and stay in {held}"); return False
        shutil.rmtree(held, ignore_errors=True)
        return True
    if os.path.isdir(held):   # an earlier run stopped half-way: put back what it held first
        os.makedirs(out, exist_ok=True)
        if not restore(): return 1
    if os.path.isdir(out):
        for k in keep:
            src = os.path.join(out, k)
            if os.path.exists(src):
                os.makedirs(os.path.dirname(os.path.join(held, k)), exist_ok=True)
                try:   # a rename, never a copy and delete: a folder in use (a game or a window open in it) stops here with nothing lost
                    os.rename(src, os.path.join(held, k))
                except OSError as e:
                    print(f"IN USE: {src} ({e.strerror}): close the game or the window open in it and build again")
                    restore(); return 1
        shutil.rmtree(out)
    os.makedirs(out, exist_ok=True)
    for item in spec["files"]:
        sources = item["from"] if isinstance(item["from"], list) else [item["from"]]
        src = next((os.path.join(root, s) for s in sources if os.path.exists(os.path.join(root, s))), None)
        if src is None:
            if item.get("optional"):
                print("optional, missing:", sources[0]); continue
            print("MISSING:", " or ".join(sources)); return 1
        dst = os.path.join(out, item["to"])
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.isdir(src):
            shutil.copytree(src, dst, dirs_exist_ok=True)
        else:
            shutil.copy2(src, dst)
    if not restore(): return 1
    for name, body in spec.get("text", {}).items():
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(body if body.endswith("\n") else body + "\n")
    files, total, bad = 0, 0, []
    def kept(p):
        r = os.path.relpath(p, out)
        return any(r == k or r.startswith(k + os.sep) for k in keep)
    def walk():
        for d, dirs, names in os.walk(out):
            dirs[:] = [x for x in dirs if not kept(os.path.join(d, x))]
            yield d, [n for n in names if not kept(os.path.join(d, n))]
    for d, names in walk():
        for n in names:
            p = os.path.join(d, n)
            files += 1; total += os.path.getsize(p)
            if n.lower().endswith(forbid) or n.lower().startswith("pretranslated") or n.lower() in forbid_names:
                bad.append(os.path.relpath(p, out))
    if bad:
        print("FORBIDDEN files in the output:", *bad[:20], sep="\n  "); return 1
    print(f"output: {out}\n  {files} files, {total / 1048576:.0f} MB")
    if "--zip" in sys.argv:
        z = os.path.join(os.path.dirname(out), spec["zip"]) if spec.get("zip") else out + ".zip"
        if os.path.exists(z): os.remove(z)
        with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            for d, names in walk():
                for n in names:
                    p = os.path.join(d, n)
                    zf.write(p, os.path.relpath(p, os.path.dirname(out)))
        print(f"  zip: {z} ({os.path.getsize(z) / 1048576:.0f} MB)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
