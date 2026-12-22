#!/usr/bin/env bash
# Puts the C++ compiler into "$1/compiler" (FFX Recomp): the LLVM-MinGW toolchain this PC builds with, only what builds x86_64
# Windows libraries (~430 MB). ps2run looks for compiler\bin\clang++.exe next to its folder, so a PC with no compiler installed
# still translates new code (without it the game stops for good at the first code the build does not have).
DST="$1"; TC="${2:-${LLVM_MINGW:-}}"   # the toolchain: 2nd argument, LLVM_MINGW, or the newest one winget installed
if [ -z "$TC" ]; then for d in "$(cygpath -u "${LOCALAPPDATA:-}" 2>/dev/null)"/Microsoft/WinGet/Packages/MartinStorsjo.LLVM-MinGW.UCRT_*/llvm-mingw-*-ucrt-x86_64; do [ -x "$d/bin/clang++.exe" ] && TC=$d; done; fi
[ -x "$DST/compiler/bin/clang++.exe" ] && { echo "-- compiler: already in $DST/compiler"; exit 0; }
[ -x "$TC/bin/clang++.exe" ] || { echo "-- compiler: no toolchain at $TC"; exit 1; }
rm -rf "$DST/compiler.new"; mkdir -p "$DST/compiler.new"
for x in "$TC"/*; do case "$(basename "$x")" in aarch64-*|armv7-*|i686-*|arm64ec-*|share|python) ;; *) cp -r "$x" "$DST/compiler.new/";; esac; done
find "$DST/compiler.new/lib/clang" -type f \( -name "*aarch64*" -o -name "*armv7*" -o -name "*i386*" -o -name "*i686*" -o -name "*arm64ec*" \) -delete 2>/dev/null
(cd "$DST/compiler.new/bin" && for f in *; do case "$f" in clang.exe|clang++.exe|clang-[0-9]*.exe|ld.lld.exe|lld.exe|lld-link.exe|*.dll|*.cfg|x86_64-w64-mingw32-clang*.exe) ;; *) rm -f "$f";; esac; done)
rm -rf "$DST/compiler"; mv "$DST/compiler.new" "$DST/compiler"
echo "-- compiler: copied into $DST/compiler ($(du -sh "$DST/compiler" | cut -f1))"
