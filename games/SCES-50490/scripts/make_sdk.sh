#!/usr/bin/env bash
# FFX Recomp: what the release needs to build the game on the player's PC, with no game code in it (Recomp Launcher; framework.md 8.3):
#   build/sdk/include      the engine's runtime headers (the generated C++ includes them)
#   build/sdk/lib          libps2runtime.a (the runtime this build linked), libwgpu_native.a, libSDL2.dll.a
#   build/sdk/obj          the window/host objects of ps2run (host/*.cpp)
#   build/sdk/game         entries.txt (addresses only) and vu1.txt (where each vector program is in the disc's program: no game bytes);
#                          de-es/ the entries and toggles moved for the German and Spanish programs
#   build/sdk/build_id     "ffx-recomp <version> sdk:<hash>": a new id makes the player's PC build again
#   build/release_tools    eerecomp.exe and vurecomp.exe (the translator)
# Called by gerar_recomp.sh after port.sh (the native build is there: same runtime, same flags).
# --no-disc (gerar_recomp.sh --no-disc): the host objects come from build_engine.sh, and vu1.txt is the one in recomp/, as it is.
set -eu
G=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)   # games/SCES-50490
P=$(cd "$G/../.." && pwd)
F=${FFX_FRAMEWORK:-}   # como no gerar_recomp.sh: ao lado de games/ ou duas pastas acima
if [ -z "$F" ]; then for c in "$P/framework" "$P/../../framework"; do if [ -d "$c/engines/ps2-native-recomp" ]; then F=$(cd "$c" && pwd); break; fi; done; fi
[ -n "$F" ] || { echo "no framework/ folder (FFX_FRAMEWORK=<folder>)"; exit 1; }
E=$F/engines/ps2-native-recomp
NODISC=; [ "${1:-}" != --no-disc ] || NODISC=1
N=$G/build/native${NODISC:+-no-disc}
S=$G/build/sdk
py=(); for c in python py python3; do $c -c 'import sys; sys.exit(sys.version_info < (3,8))' >/dev/null 2>&1 && { py=($c); break; }; done
rm -rf "$S"; mkdir -p "$S/lib" "$S/obj" "$S/game" "$G/build/release_tools"
cp -r "$E/runtime/include" "$S/include"
rt=$(grep -oE '([A-Za-z]\$?:)?/[^ "$]*/build/runtime-native-[0-9]+/libps2runtime\.a' "$N/build.ninja" | sed 's/\$:/:/' | head -1)   # ninja escreve D$: em alguns sítios
[ -n "$rt" ] && [ -f "$rt" ] || { echo "no libps2runtime.a in build.ninja"; exit 1; }
cp "$rt" "$S/lib/"
cp "$E/third_party/wgpu-native/lib/libwgpu_native.a" "$S/lib/"
cp "$E/third_party/sdl2/lib/libSDL2.dll.a" "$S/lib/"
for o in main crash switch_file profile_win window keymap quickmenu stretch fps_meter; do cp "$N/CMakeFiles/ps2run.dir/host/$o.cpp.obj" "$S/obj/$o.obj"; done
cp "$G/recomp/entries.txt" "$S/game/entries.txt"
cp "$G/patches/widescreen.toggles" "$S/game/toggles.txt"   # endereços e palavras de instruções (não são bytes do jogo: valores do patch 16:9)
# os discos alemão e espanhol (SCES_504.92/.94): o mesmo código com 16 instruções a mais em dois sítios (recomp/de-es.shift); o launcher
# usa sdk/game/de-es para eles (launcher.cpp kDiscs). Francês e italiano usam os do inglês.
mkdir -p "$S/game/de-es"
"${py[@]}" -I "$G/scripts/shift_addresses.py" "$G/recomp/de-es.shift" "$S/game/entries.txt" "$S/game/de-es/entries.txt" "$S/game/toggles.txt" "$S/game/de-es/toggles.txt"
if [ -n "$NODISC" ]; then cp "$G/recomp/vu1.txt" "$S/game/vu1.txt"; else
V=$G/recomp/vu1; [ -d "$V" ] || V=$G/build/work/vu1   # no repositório público só há a receita: os programas refeitos no gerar_recomp.sh
"${py[@]}" -I "$G/scripts/make_vu_recipe.py" "$G/build/work/disc/SCES_504.90" "$V" "$S/game/vu1.txt"
cp "$S/game/vu1.txt" "$G/recomp/vu1.txt"   # a receita fica no projecto: é o que o repositório público leva em vez dos programas
fi
cp "$E/build/tools/eerecomp.exe" "$E/build/tools/vurecomp.exe" "$G/build/release_tools/"
ver=$(tr -d '\r\n ' < "$G/release/VERSION")
hash=$( (cd "$S" && find . -type f | sort | xargs sha1sum; sha1sum "$G/build/release_tools/"*.exe | cut -c1-40) | sha1sum | cut -c1-12)
printf 'ffx-recomp %s sdk:%s\n' "$ver" "$hash" > "$S/build_id"
echo "sdk: $(cat "$S/build_id"), $(du -sm "$S" | cut -f1) MB, $(grep -vc '^#' "$S/game/vu1.txt") vector programs"

# THIRD-PARTY-NOTICES.txt: the licenses of everything in the release that is not ours, from their own files
T=$G/build/THIRD-PARTY-NOTICES.txt
{
  echo "Third-party notices for FFX Recomp"
  echo "=================================="
  echo
  echo "--- ps2-native-recomp (the engine: runtime, translator, launcher host code) ---"; cat "$E/LICENSE"; echo
  echo "--- Play! VLC tables (in the engine's IPU decoder) ---"; cat "$E/runtime/src/ipu/NOTICE"; echo; echo
  echo "--- xxHash (in the engine) ---"; sed -n '2,34p' "$E/runtime/src/gs/gpu/xxhash.h" | sed 's/^ \* \{0,1\}//'; echo
  echo "--- SMAA (in the engine) ---"; sed -n '2,25p' "$E/runtime/src/gs/gpu/smaa_area_tex.h" | sed 's/^ \* \{0,1\}//'; echo
  echo "--- Recomp Achievements (in the engine) ---"; cat "$E/third_party/recompachievements/LICENSE"; echo
  echo "--- rcheevos (in Recomp Achievements) ---"; cat "$E/third_party/recompachievements/third_party/rcheevos/LICENSE"; echo
  echo "--- cJSON (in Recomp Achievements) ---"; cat "$E/third_party/recompachievements/third_party/cjson/LICENSE"; echo
  echo "--- Real-ESRGAN (assets/effects/hd-scenery.net, hd-films.net) ---"; cat "$G/assets/effects/hd-scenery.LICENSE.txt"; echo
  echo "--- ArtCNN (in the engine: the small network of the HD films) ---"; cat "$E/runtime/src/gs/gpu/film_net.LICENSE.txt"; echo
  echo "--- M PLUS 2, M PLUS 1p and STIX Two Text (assets/letters) ---"; cat "$G/assets/letters/letters.LICENSE.txt"; echo
  echo "--- DirectX Shader Compiler (bin/dxcompiler.dll, bin/dxil.dll) ---"
  cat "$E/third_party/dxc/LICENCE-MIT.txt"; echo; cat "$E/third_party/dxc/LICENSE-LLVM.txt"; echo; cat "$E/third_party/dxc/LICENSE-MS.txt"; echo
  cat << 'NOTE'
--- SDL2 (bin/SDL2.dll, sdk/lib/libSDL2.dll.a) ---
Simple DirectMedia Layer
Copyright (C) 1997-2024 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.

--- wgpu-native (sdk/lib/libwgpu_native.a), https://github.com/gfx-rs/wgpu-native ---
Licensed under either of the Apache License, Version 2.0 or the MIT License, at your option; used here under the MIT License:

Copyright (c) The gfx-rs developers

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files
(the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge,
publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH
THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

--- LLVM-MinGW (the compiler folder) ---
See compiler/LICENSE.TXT (LLVM: Apache License 2.0 with LLVM Exceptions; mingw-w64: its own licenses, listed there).
NOTE
} > "$T"
echo "notices: $(wc -l < "$T") lines"
