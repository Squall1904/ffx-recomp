#!/usr/bin/env bash
# FFX Recomp: the parts of the release that come from the engine's code alone, built without the game disc. Called by
# gerar_recomp.sh --no-disc in place of its steps 1 to 3 (LLVM_MINGW=<the compiler's folder>; PS2_JOBS=<n> as in port.sh):
#   the engine's libraries, eerecomp.exe, vurecomp.exe   the engine's setup.sh
#   libps2runtime.a                                      the engine's runtime.sh, as port.sh builds it
#   build/native-no-disc                                 the window/host objects of ps2run (never linked: that needs the game's code)
#   build/native                                         the DLLs that package.json takes from there
#   deps/llvm-mingw                                      the compiler that goes into the release, when it is not there yet
set -euo pipefail
G=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)   # games/SCES-50490
P=$(cd "$G/../.." && pwd)
F=${FFX_FRAMEWORK:-$P/framework}
ROOT=$F/engines/ps2-native-recomp   # the name the engine's scripts use
N=$G/build/native-no-disc
TC=$(cygpath -u "${LLVM_MINGW:?}")
export PATH="$TC/bin:$PATH" CC="$TC/bin/clang.exe" CXX="$TC/bin/clang++.exe"
export PS2_AVX2=1 PS2_CCACHE=0   # the release's flags, whatever PC builds it

bash "$ROOT/scripts/setup.sh" --native-only

ninja_jobs=${PS2_JOBS:+-j$PS2_JOBS}
. "$ROOT/scripts/runtime.sh"
. "$ROOT/scripts/cxx.sh"
shared_runtime

# as build_native in port.sh, with an empty file where the game's C++ would be
mkdir -p "$G/build/generated-no-disc"
echo "// no game code: gerar_recomp.sh --no-disc" > "$G/build/generated-no-disc/empty.cpp"
cmake -S "$ROOT" -B "$N" -G Ninja -DCMAKE_BUILD_TYPE=$build_type "${cxx_flags[@]}" -DPS2_GENERATED="$G/build/generated-no-disc" -DPS2_RUNTIME_LIB="$runtime_lib"
objects=$(ninja -C "$N" -t targets all | tr -d '\r' | sed -n 's|^\(CMakeFiles/ps2run\.dir/host/.*\.obj\): .*|\1|p')
[ -n "$objects" ] || { echo "no ps2run objects in $N/build.ninja"; exit 1; }
ninja -C "$N" $ninja_jobs $objects

mkdir -p "$G/build/native"
cp "$ROOT/third_party/sdl2/bin/SDL2.dll" "$ROOT/third_party/dxc/dxcompiler.dll" "$ROOT/third_party/dxc/dxil.dll" "$G/build/native/"

if [ ! -d "$P/deps/llvm-mingw" ]; then
  bash "$F/ps2/scripts/copy_compiler.sh" "$P/deps" "$TC"
  bash "$F/ps2/scripts/trim_compiler.sh" "$P/deps/compiler"
  mv "$P/deps/compiler" "$P/deps/llvm-mingw"
fi
