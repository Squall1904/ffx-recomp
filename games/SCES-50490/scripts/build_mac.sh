#!/bin/bash
# FFX Recomp on a Mac: builds the game from the player's own disc image, for this Mac only.
#   bash games/SCES-50490/scripts/build_mac.sh "<disc image>.iso" [--skip-effects]
#   bash games/SCES-50490/scripts/build_mac.sh --check-disc "<disc image>.iso"   (only looks whether the disc is one that works)
# Then play with scripts/play_mac.sh. It does what the Windows launcher does (launcher/build_game.inc), with Apple's compiler and Metal:
#   1  the program from the disc                                   -> games/SCES-50490/build/mac/work
#   2  the engine's tools and runtime                              -> framework/engines/ps2-native-recomp/build
#   3  the vector unit programs (vu1.txt) and the C++ of the game  -> games/SCES-50490/build/mac/gen
#   4  the game                                                    -> games/SCES-50490/build/mac/native/ps2run
#   5  the spells, summons and effects, compiled beforehand        -> recompdata/cache/ffx (--skip-effects: each one when it is first seen)
# Needs Xcode or its Command Line Tools, and from Homebrew: cmake ninja sdl2. Python 3 comes with Apple's tools.
# Works with the bash 3.2 of macOS. PS2_JOBS=<n>: how many files to compile at once.
set -euo pipefail
G=$(cd "$(dirname "$0")/.." && pwd)   # games/SCES-50490
P=$(cd "$G/../.." && pwd)
E=$P/framework/engines/ps2-native-recomp
O=$G/build/mac
fail() { echo "error: $*" >&2; exit 1; }

[ "$(uname -s)" = Darwin ] || fail "this script is for macOS (Windows: gerar_recomp.sh)"
iso=; effects=1; check=
for a in "$@"; do
  case "$a" in
    --skip-effects) effects= ;;
    --check-disc) check=1 ;;
    -*) fail "unknown option $a" ;;
    *) [ -z "$iso" ] || fail "one disc image only"; iso=$a ;;
  esac
done
[ -n "$iso" ] || { sed -n '2,4p' "$0" | sed 's/^# //'; exit 2; }
[ -f "$iso" ] || fail "$iso: no such file"
iso=$(cd "$(dirname "$iso")" && pwd)/$(basename "$iso")

cxx=$(xcrun -f clang++ 2> /dev/null) || fail "no Apple compiler: run xcode-select --install"
SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}; export SDKROOT
for tool in cmake ninja python3; do command -v $tool > /dev/null || fail "$tool is missing: brew install cmake ninja sdl2"; done
cores=$(sysctl -n hw.ncpu)
jobs=${PS2_JOBS:-$((cores > 3 ? cores - 2 : 1))}
mkdir -p "$O/work/disc" "$O/work/vu0" "$O/gen" "$O/logs"
# <log> <command...>: the output goes to a log, whose end is shown when the command fails
logged() { local log="$O/logs/$1.txt"; shift; "$@" > "$log" 2>&1 || { tail -30 "$log" >&2; fail "see $log"; }; }

[ -n "$check" ] || echo "-- 1. disc"
python3 -I "$E/scripts/disc.py" extract "$iso" "$O/work/disc" SYSTEM.CNF > /dev/null || fail "cannot read $iso"
boot=$(tr '\r' '\n' < "$O/work/disc/SYSTEM.CNF" | awk -f "$E/scripts/boot2.awk")
program=${boot##*[\\/:]}; program=${program%;*}
case "$program" in
  SLPS_250.88) recipe=$G/recomp/international; toggles=$recipe/toggles.txt ;;
  SCES_504.90|SCES_504.91|SCES_504.93) recipe=$G/recomp; toggles=$G/patches/widescreen.toggles ;;   # (French and Italian: the same code as the English one)
  SCES_504.92|SCES_504.94)   # German and Spanish: the same code with 16 more instructions (recomp/de-es.shift)
    recipe=$O/work/de-es; toggles=$recipe/toggles.txt; mkdir -p "$recipe"
    python3 -I "$G/scripts/shift_addresses.py" "$G/recomp/de-es.shift" "$G/recomp/entries.txt" "$recipe/entries.txt" "$G/patches/widescreen.toggles" "$toggles"
    cp "$G/recomp/vu1.txt" "$recipe/vu1.txt" ;;
  *) fail "this disc boots \"$program\": FFX Recomp needs a European Final Fantasy X (SCES-50490 to SCES-50494) or the Japanese International (SLPS-25088)" ;;
esac
python3 -I "$E/scripts/disc.py" extract "$iso" "$O/work/disc" "$program" > /dev/null || fail "cannot read $program from the disc"
echo "$program"
[ -z "$check" ] || exit 0

echo "-- 2. engine"
[ -f "$E/third_party/wgpu-native/lib/libwgpu_native.a" ] || logged wgpu bash "$E/scripts/fetch_wgpu.sh"
# -ffp-contract=off: on ARM the compiler joins a multiplication and an addition into one operation by itself, which rounds once and
# not twice and changes what the vector units calculate (scripts/cxx.sh gives it only to processors with AVX2)
# CMake refuses a build folder that was made somewhere else (the repository was moved): both are made again
for b in "$E/build/mac" "$O/native"; do
  [ -f "$b/CMakeCache.txt" ] || continue
  was=$(sed -n 's/^CMAKE_CACHEFILE_DIR:INTERNAL=//p' "$b/CMakeCache.txt")
  [ "$was" -ef "$b" ] || rm -rf "$b"
done
flags=(-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_COMPILER=$cxx" "-DCMAKE_CXX_FLAGS=-ffp-contract=off")
logged engine-cmake cmake -S "$E" -B "$E/build/mac" "${flags[@]}"
logged engine ninja -C "$E/build/mac" -j "$jobs" eerecomp vurecomp ps2runtime

echo "-- 3. the game's code to C++"
rm -rf "$O/work/vu1"
logged vu python3 -I "$G/scripts/vu_from_recipe.py" "$O/work/disc/$program" "$recipe/vu1.txt" "$O/work/vu1"
rm -rf "$O/gen.new"; mkdir -p "$O/gen.new"
logged translate "$E/build/mac/eerecomp" "$O/work/disc/$program" --entries "$recipe/entries.txt" --toggles "$toggles" --out "$O/gen.new"
logged translate-vu "$E/build/mac/vurecomp" "$O/work/vu1" "$O/gen.new" --vu0-dir "$O/work/vu0"
rsync -rc --delete "$O/gen.new/" "$O/gen/"; rm -rf "$O/gen.new"   # only what changed, so that only that is compiled again

echo "-- 4. the game (a few minutes the first time)"
logged game-cmake cmake -S "$E" -B "$O/native" "${flags[@]}" "-DPS2_GENERATED=$O/gen" "-DPS2_RUNTIME_LIB=$E/build/mac/libps2runtime.a"
grep -q '^SDL2_DIR:PATH=/' "$O/native/CMakeCache.txt" || fail "SDL2 is missing, and without it the game has no window: brew install sdl2, then run this again"
logged game ninja -C "$O/native" -j "$jobs" ps2run
ln -sfn "$iso" "$O/disc.iso"
echo "$program" > "$O/program.txt"

if [ -n "$effects" ]; then
  echo "-- 5. spells, summons and effects (a few minutes the first time)"
  mkdir -p "$P/recompdata/cache/ffx"
  if [ -t 1 ]; then   # how far it is: the last "[pretranslate] 120/560" of the log
    ( while sleep 1; do
        n=$(tail -c 200 "$O/logs/effects.txt" 2> /dev/null | tr '\r' '\n' | sed -n 's/^\[pretranslate\] \([0-9]*\/[0-9]*\)$/\1/p' | tail -1) || true
        [ -z "$n" ] || printf '\r   %s ' "$n"
      done ) &
    progress=$!; trap 'kill $progress 2> /dev/null || true' EXIT
    rm -f "$O/logs/effects.txt"
  fi
  logged effects env PS2_EE_LIVE=1 PS2_EE_LIVE_PRETRANSLATE=1 SDL_AUDIODRIVER=dummy "PS2_VU_CXX=$cxx" \
    "$O/native/ps2run" --disc "$O/disc.iso" --game-dir "$P/recompdata/cache/ffx"
  if [ -n "${progress:-}" ]; then kill $progress 2> /dev/null || true; wait $progress 2> /dev/null || true; echo; fi
  grep '^\[pretranslate\]' "$O/logs/effects.txt" | tail -1 || true
fi
echo "Done. Play it with:  bash games/SCES-50490/scripts/play_mac.sh"
