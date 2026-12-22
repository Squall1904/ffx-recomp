#!/usr/bin/env python3
"""Checks a disc image against the hashes a game accepts (framework.md 1, 4.1).

    python verify_iso.py <image> [--toml <game>/game.toml] [--sha1 <hex> ...]

Prints the image's size, CRC32 and SHA-1. With accepted hashes (game.toml: iso_sha1 = ["..."], or --sha1), the exit code is 0 only when
the SHA-1 is one of them. With none, the hashes are only printed (write them in game.toml after checking them against Redump).
"""
import hashlib, os, re, sys, zlib

def accepted_from_toml(path):
    text = open(path, encoding="utf-8").read()
    m = re.search(r'^\s*iso_sha1\s*=\s*\[(.*?)\]', text, re.S | re.M)
    return [h.lower() for h in re.findall(r'"([0-9a-fA-F]{40})"', m.group(1))] if m else []

def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__); return 2
    image, accepted = args[0], []
    for i, a in enumerate(args):
        if a == "--toml" and i + 1 < len(args): accepted += accepted_from_toml(args[i + 1])
        if a == "--sha1" and i + 1 < len(args): accepted.append(args[i + 1].lower())
    if not os.path.isfile(image):
        print("no such image:", image); return 1
    sha, crc = hashlib.sha1(), 0
    with open(image, "rb") as f:
        while chunk := f.read(8 << 20):
            sha.update(chunk); crc = zlib.crc32(chunk, crc)
    digest = sha.hexdigest()
    print(f"{os.path.basename(image)}: {os.path.getsize(image)} bytes, CRC32 {crc:08X}, SHA-1 {digest}")
    if not accepted:
        print("no accepted hashes given: only printed (check them against Redump, then write them in game.toml)"); return 0
    if digest in accepted:
        print("accepted"); return 0
    print("NOT one of the accepted images:", ", ".join(accepted)); return 1

if __name__ == "__main__":
    sys.exit(main())
