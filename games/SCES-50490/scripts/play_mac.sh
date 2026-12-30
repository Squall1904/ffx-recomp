#!/bin/bash
# FFX Recomp on a Mac: starts the game made by build_mac.sh, with what the Windows launcher tells it (launcher.cpp run_game).
#   bash games/SCES-50490/scripts/play_mac.sh [options of ps2run]
# The settings are in the game's own menu (F1, or both sticks pressed in). Saves, settings and logs are in recompdata/savefiles.
# A PS2_... variable that is already set stays as it is.
set -euo pipefail
G=$(cd "$(dirname "$0")/.." && pwd)
P=$(cd "$G/../.." && pwd)
O=$G/build/mac
A=$G/assets
D=$P/recompdata
fail() {   # (FFX_MAC_APP: started by FFX Recomp.app, where nobody sees the Terminal)
  echo "$*" >&2
  [ -z "${FFX_MAC_APP:-}" ] || osascript -e 'on run a' -e 'display alert "FFX Recomp" message (item 1 of a) as critical' -e 'end run' "$*" > /dev/null
  exit 1
}
[ -x "$O/native/ps2run" ] && [ -f "$O/program.txt" ] || fail "The game is not built yet: open \"Install on a Mac\", or run games/SCES-50490/scripts/build_mac.sh with your disc image."
[ -f "$O/disc.iso" ] || fail "The disc image is not where it was: $(readlink "$O/disc.iso" || true). Put it back or connect its drive, or run \"Install on a Mac\" again and choose its new place."
mkdir -p "$D/savefiles" "$D/cache/ffx" "$D/cache/hd_scenery"

say() { [ -n "${!1+set}" ] || export "$1=$2"; }          # <variable> <value>
file() { [ ! -e "$2" ] || say "$1" "$2"; }               # <variable> <file, when there is one>
# the rules about the game's memory: assets/<folder>/<file>, or assets/international/<file> for the Japanese disc, which has everything elsewhere
case "$(cat "$O/program.txt")" in
  SLPS_250.88)
    rules() { echo "$A/international/$2"; }
    speed=--ntsc
    say PS2_DISC_HZ 60; say PS2_CONFIRM circle; say PS2_HOST_FLAG3 1 ;;   # (the circle confirms, as in Japan; a new game's first questions in English)
  *)
    rules() { echo "$A/$1/$2"; }
    speed=--pal ;;   # (the disc's own 50 Hz; --ntsc after the script's name for 60 Hz)
esac
file PS2_FIXES_FILE "$(rules fixes fixes.txt)"
file PS2_WIDE_RULES "$(rules widescreen rules.txt)"
file PS2_CHEATS_FILE "$(rules cheats cheats.txt)"
file PS2_FILM_FILE "$(rules film film.txt)"
file PS2_HD_LETTERS_FILE "$(rules letters letters.txt)"
file PS2_GAME_OPTIONS "$A/cheats/options.txt"
file PS2_LANG_FILE "$A/cheats/options_lang.tsv"
file PS2_SAVE_NAMES "$A/saves/saves.txt"
file PS2_GPU_VARIANT_LIST "$A/effects/gpu-variants.txt"
file PS2_HD_SCENERY_NET "$A/effects/hd-scenery.net"
file PS2_BUTTON_ICONS "$A/buttons/xbox"
file PS2_FONT_JA "$A/fonts"
file PS2_WINDOW_ICON "$A/icon/game.ico"
say PS2_HD_SCENERY_DIR "$D/cache/hd_scenery"
say PS2_WIDE_HUD_TBP 3200-3FFF
say PS2_EE_LIVE 1                                        # what the build does not know is compiled when it is first seen, with Apple's compiler
say PS2_VU_CXX "$(xcrun -f clang++)"
say SDKROOT "$(xcrun --show-sdk-path)"
exec "$O/native/ps2run" --disc "$O/disc.iso" --window --game-dir "$D/cache/ffx" --memcard "$D/savefiles/ffx.ps2" $speed "$@"
