#!/usr/bin/env bash
# launcher_res.sh <windres> <launcher.rc> <name> <version> <out.o> [author]: the launcher's resource: what launcher.rc says (its icon), and a VERSIONINFO with the program's name, version and author (Properties > Details).
# A small program with none of that is taken for a virus by some antivirus programs (FFX Recomp 1.0.14: 9 of 69 on VirusTotal; with it, and built with -Os -s: 0 or 1). framework.md 8.2
set -e; WR=$1; RC=$2; NAME=$3; V=$4; OUT=$5; WHO=${6:-Squall1904}; [ -n "$OUT" ] || { echo "launcher_res.sh <windres> <launcher.rc> <name> <version> <out.o> [author]"; exit 1; }
D=$(cd "$(dirname "$RC")" && pwd); T="$D/launcher_full.rc"; N=$(tr -cd '0-9.' <<< "$V"); while [ "$(tr -cd . <<< "$N" | wc -c)" -lt 3 ]; do N="$N.0"; done
{ tr -d '\r' < "$RC"; echo; printf '%s\n' "1 VERSIONINFO" "FILEVERSION ${N//./,}" "PRODUCTVERSION ${N//./,}" "FILEOS 0x40004L" "FILETYPE 0x1L" BEGIN '  BLOCK "StringFileInfo"' "  BEGIN" '    BLOCK "040904b0"' "    BEGIN" \
  "      VALUE \"CompanyName\", \"$WHO\"" "      VALUE \"FileDescription\", \"$NAME\"" "      VALUE \"FileVersion\", \"$V\"" "      VALUE \"InternalName\", \"$NAME\"" "      VALUE \"LegalCopyright\", \"$WHO. See LICENSE.txt\"" \
  "      VALUE \"OriginalFilename\", \"$NAME.exe\"" "      VALUE \"ProductName\", \"$NAME\"" "      VALUE \"ProductVersion\", \"$V\"" "    END" "  END" '  BLOCK "VarFileInfo"' "  BEGIN" '    VALUE "Translation", 0x409, 1200' "  END" END; } > "$T"
( cd "$D" && "$WR" launcher_full.rc -O coff -o launcher_full.o ) && mv -f "$D/launcher_full.o" "$OUT" && rm -f "$T"
