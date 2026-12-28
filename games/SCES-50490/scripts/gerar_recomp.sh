#!/usr/bin/env bash
# FFX Recomp (SCES-50490): gera o recomp (duplo clique em "GERAR RECOMP.cmd" na raiz do projecto; resumo em "GERAR RECOMP.log")
# a partir do ISO do utilizador (framework.md, 3.2) e empacota games/SCES-50490/output.
#   1 verifica o ISO (hash)            framework/common/scripts/verify_iso.py
#   2 pasta de trabalho do jogo         recomp/entries.txt, vu0, vu1 -> games/SCES-50490/build/work (tudo o que é do jogo fica no projecto)
#   3 tradução + build nativa           framework/engines/ps2-native-recomp/scripts/port.sh ffxpal <iso> --native-only --no-explore
#   3b SDK da release                   scripts/make_sdk.sh (runtime, objectos, headers, endereços, receita dos programas VU, avisos de licenças)
#   4 launcher                          games/SCES-50490/launcher/launcher.cpp (-DFFX_PAL), com build_game.inc
#   5 output + zip                      framework/common/scripts/package.py games/SCES-50490/package.json --zip (sem código do jogo)
#   6 teste da release                  "FFX Recomp.exe --prepare" do output (compila o jogo a partir do ISO, como no PC do jogador)
#                                       para tests/_rl/data, depois o ps2run que fez, sem janela, 1500 frames
# --no-disc: só o zip, sem o disco (GitHub Actions, .github/workflows/release.yml): scripts/build_engine.sh em vez dos passos 1 a 3, sem o passo 6
set -u
NODISC=; [ "${1:-}" != --no-disc ] || NODISC=1
G=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)   # games/SCES-50490
P=$(cd "$G/../.." && pwd)                            # a pasta do projecto (a que tem games/)
# o framework: ao lado de games/ (repositório público) ou duas pastas acima (PC do autor); FFX_FRAMEWORK=<pasta> para outro sítio
F=${FFX_FRAMEWORK:-}
if [ -z "$F" ]; then for c in "$P/framework" "$P/../../framework"; do if [ -d "$c/engines/ps2-native-recomp" ]; then F=$(cd "$c" && pwd); break; fi; done; fi
[ -n "$F" ] || { echo "ERRO: não encontro framework/ (FFX_FRAMEWORK=<pasta>)"; exit 1; }
E=$F/engines/ps2-native-recomp   # o motor PS2, partilhado por todos os recomps de PS2 (cada jogo tem games/<nome> e build/native-<nome> lá dentro)
ISO="${FFX_ISO:-$P/iso/Final Fantasy X (Europe, Australia).iso}"   # o disco do utilizador (verificado pelo SHA-1 do game.toml)
# LLVM-MinGW (UCRT, x86_64): LLVM_MINGW=<pasta>, ou o mais recente instalado pelo winget (winget install MartinStorsjo.LLVM-MinGW.UCRT)
TC=${LLVM_MINGW:-}
if [ -z "$TC" ]; then for d in "$(cygpath -u "${LOCALAPPDATA:-}" 2>/dev/null)"/Microsoft/WinGet/Packages/MartinStorsjo.LLVM-MinGW.UCRT_*/llvm-mingw-*-ucrt-x86_64; do [ -x "$d/bin/clang++.exe" ] && TC=$d; done; fi
[ -x "$TC/bin/clang++.exe" ] || { echo "ERRO: falta o LLVM-MinGW (winget install MartinStorsjo.LLVM-MinGW.UCRT, ou LLVM_MINGW=<pasta>)"; exit 1; }
L=$G/registos; mkdir -p "$L"
py=(); for c in python py python3; do $c -c 'import sys; sys.exit(sys.version_info < (3,8))' >/dev/null 2>&1 && { py=($c); break; }; done
[ ${#py[@]} -gt 0 ] || { echo "ERRO: falta Python 3"; exit 1; }
fail() { echo "ERRO: $*"; echo "== build FALHOU $(date '+%H:%M:%S')"; exit 1; }
echo "== build FFX Recomp $(date '+%Y-%m-%d %H:%M:%S')"
# fila partilhada com os outros projetos (framework.md 6.3): um build de cada vez, com o jogo e o launcher do FFX fechados
if [ -f "$F/_locks/lock_build.sh" ]; then   # só no PC do autor
  . "$F/_locks/lock_build.sh"
  build_lock_enter "FFX" "ps2run.exe" "FFX Recomp.exe" || fail "cadeado de build"
  trap build_lock_exit EXIT
fi

if [ -n "$NODISC" ]; then
echo "-- 1 a 3. sem disco: só o motor (build_engine.sh; registo em registos/engine.txt)"
LLVM_MINGW="$TC" FFX_FRAMEWORK="$F" bash "$G/scripts/build_engine.sh" > "$L/engine.txt" 2>&1 || { tail -30 "$L/engine.txt"; fail "build_engine.sh"; }
else
echo "-- 1. ISO"
"${py[@]}" -I "$F/common/scripts/verify_iso.py" "$ISO" --toml "$G/game.toml" || fail "ISO"

echo "-- 2. dados do jogo -> motor"
# o motor (partilhado) só traduz e compila: a pasta de trabalho, o C++ gerado e a build ficam no projecto (port.sh: PS2_PORT_*)
B=$G/build; W=$B/work
export PS2_PORT_GAME_DIR="$W" PS2_PORT_GENERATED="$B/generated" PS2_PORT_NATIVE="$B/native"
export PS2_PORT_TOGGLES="$G/patches/widescreen.toggles"   # o 16:9 (patches/README.md), ligado pela forma da imagem
mkdir -p "$W"
cp -f "$G/recomp/entries.txt" "$W/entries.txt"
rm -rf "$W/vu0" "$W/vu1"; mkdir -p "$W/vu0"
[ -d "$G/recomp/vu0" ] && cp -r "$G/recomp/vu0/." "$W/vu0/"
if [ -d "$G/recomp/vu1" ]; then cp -r "$G/recomp/vu1" "$W/vu1"
else   # repositório público: os programas VU são do jogo e não vêm no código; refeitos do disco do utilizador pela receita (recomp/vu1.txt)
  mkdir -p "$W/disc"
  "${py[@]}" -I "$E/scripts/disc.py" extract "$ISO" "$W/disc" SCES_504.90 > /dev/null || fail "ler SCES_504.90 do disco"
  "${py[@]}" -I "$G/scripts/vu_from_recipe.py" "$W/disc/SCES_504.90" "$G/recomp/vu1.txt" "$W/vu1" || fail "programas VU (recomp/vu1.txt)"
fi
echo "entries: $(wc -l < "$W/entries.txt"); vu1: $(ls "$W/vu1" | wc -l); vu0: $(ls "$W/vu0" | wc -l)"

echo "-- 3. tradução + build (port.sh; registo em registos/port.txt)"
t0=$(date +%s)
( cd "$E" && bash scripts/port.sh ffxpal "$ISO" --native-only --no-explore ) > "$L/port.txt" 2>&1 || { tail -30 "$L/port.txt"; fail "port.sh"; }
echo "port.sh: $(( $(date +%s) - t0 )) s"; grep "^== \|round\|Play it" "$L/port.txt" | cut -c1-160
[ -f "$B/native/ps2run.exe" ] || fail "não há build/native/ps2run.exe"
fi

echo "-- 3b. SDK da release (sem código do jogo)"
bash "$G/scripts/make_sdk.sh" ${NODISC:+--no-disc} > "$L/sdk.txt" 2>&1 || { cat "$L/sdk.txt"; fail "make_sdk.sh"; }
tail -3 "$L/sdk.txt"

echo "-- 4. launcher"
mkdir -p "$G/launcher/build"
# o ícone do exe (launcher.ico, também em assets/icon/game.ico para a janela do jogo) entra pelo launcher.rc
WR="$TC/bin/x86_64-w64-mingw32-windres.exe"; [ -f "$WR" ] || WR="$TC/bin/llvm-windres.exe"
# com o nome e a versão dentro do exe (Propriedades > Detalhes; um programa sem eles é tomado por vírus por alguns antivírus)
V=$(tr -d '\r\n ' < "$G/release/VERSION")
( cd "$G/launcher" && { tr -d '\r' < launcher.rc; echo; printf '%s\n' "1 VERSIONINFO" "FILEVERSION ${V//./,},0" "PRODUCTVERSION ${V//./,},0" "FILEOS 0x40004L" "FILETYPE 0x1L" BEGIN \
  '  BLOCK "StringFileInfo"' "  BEGIN" '    BLOCK "040904b0"' "    BEGIN" '      VALUE "CompanyName", "Squall1904"' '      VALUE "FileDescription", "FFX Recomp"' "      VALUE \"FileVersion\", \"$V\"" \
  '      VALUE "InternalName", "FFX Recomp"' '      VALUE "LegalCopyright", "Squall1904. See LICENSE.txt"' '      VALUE "OriginalFilename", "FFX Recomp.exe"' '      VALUE "ProductName", "FFX Recomp"' \
  "      VALUE \"ProductVersion\", \"$V\"" "    END" "  END" '  BLOCK "VarFileInfo"' "  BEGIN" '    VALUE "Translation", 0x409, 1200' "  END" END; } > launcher_full.rc && "$WR" launcher_full.rc -O coff -o launcher_res.o && rm -f launcher_full.rc ) > "$L/launcher_res.txt" 2>&1 || { cat "$L/launcher_res.txt"; fail "ícone (windres)"; }
cp -f "$G/launcher/launcher.ico" "$G/assets/icon/game.ico" || fail "copiar o ícone para assets/icon"
"$TC/bin/clang++.exe" -Os -s -DFFX_PAL -municode -mwindows -static "$G/launcher/launcher.cpp" "$G/launcher/launcher_res.o" -lgdiplus -lole32 -luuid -lshell32 -lwinhttp \
  -o "$G/launcher/build/FFX Recomp.exe" > "$L/launcher.txt" 2>&1 || { cat "$L/launcher.txt"; fail "launcher"; }
echo "launcher ok"

echo "-- 5. output + zip"
O="$G/output/FFX Recomp"
"${py[@]}" -I "$F/common/scripts/package.py" "$G/package.json" --zip || fail "package.py"
# o mesmo recomplauncher.json vai para a raiz do repositório (framework.md 8.3): sobe para o GitHub junto com o README
if [ -d "$G/release/repo" ]; then cp "$G/release/recomplauncher.json" "$G/release/repo/recomplauncher.json" || fail "copiar recomplauncher.json para release/repo"; fi   # só no PC do autor

[ -z "$NODISC" ] || { echo "== build feito sem disco, por testar $(date '+%H:%M:%S'): $O"; exit 0; }

echo "-- 6. teste da release: compilar a partir do ISO (como no PC do jogador) e arrancar"
T=$G/tests/_rl; mkdir -p "$T"
ISOW="$(cd "$(dirname "$ISO")" && pwd -W)/$(basename "$ISO")"
DW="$(mkdir -p "$T/data" && cd "$T/data" && pwd -W)"
t0=$(date +%s)
( cd "$O" && timeout 3600 "./FFX Recomp.exe" --prepare "--game=$ISOW" --data "$DW" ) > "$L/prepare.txt" 2>&1
echo "prepare: saída $?, $(( $(date +%s) - t0 )) s: $(grep -v '^progress' "$L/prepare.txt" | head -3 | tr '\n' ' ')$(tail -1 "$L/prepare.txt")"
if [ -f "$T/data/build/ps2run.exe" ]; then
  t0=$(date +%s)
  ( cd "$T" && timeout 600 env PS2_EE_LIVE=1 SDL_AUDIODRIVER=dummy PS2_GPU_BACKEND=vulkan PS2_SCALE=1 "$T/data/build/ps2run.exe" --disc "$ISOW" \
      --game-dir "$DW\\cache\\ffx" --memcard "$DW\\smoke.ps2" --no-record --ntsc --frames 1500 ) > "$L/smoke.txt" 2>&1
  echo "arranque: saída $?, $(( $(date +%s) - t0 )) s: $(grep -h 'halted' "$L/smoke.txt" | head -1)"
  grep -c "no translated code at" "$L/smoke.txt" | sed 's/^/paragens para traduzir: /'
fi
echo "== build feito $(date '+%H:%M:%S'): $O"
