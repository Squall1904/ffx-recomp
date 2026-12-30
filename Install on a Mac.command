#!/bin/bash
# FFX Recomp on a Mac: double-click this file. It builds the game from your own disc image and makes "FFX Recomp.app" in this folder.
# BUILDING.md ("Build and play on a Mac") has the details, and what to do when macOS does not let it open.
cd "$(dirname "$0")" || exit 1
bash games/SCES-50490/scripts/setup_mac.sh "$@"
code=$?
echo
read -r -p "Press Return to finish. " || true
exit $code
