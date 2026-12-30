#!/bin/bash
# Makes "FFX Recomp.app" for the game built by build_mac.sh. It only starts play_mac.sh of this repository: the game and the saves stay
# where they are, and the app is for this Mac only.
#   bash games/SCES-50490/scripts/make_mac_app.sh ["<where>/FFX Recomp.app"]
set -euo pipefail
S=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$S/../../.." && pwd)
app=${1:-$P/FFX Recomp.app}
id=io.github.squall1904.ffx-recomp.mac-build
if [ -e "$app" ] && ! grep -q "$id" "$app/Contents/Info.plist" 2> /dev/null; then echo "error: $app is something else" >&2; exit 1; fi
version=$(sed -n 's/.*ffx-recomp-\([0-9.]*\)-windows.*/\1/p' "$S/../package.json" | head -1)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
C=$t/new.app/Contents
mkdir -p "$C/MacOS" "$C/Resources" "$t/icon.iconset"

# the icon: the pictures of the Windows one
python3 -I - "$S/../assets/icon/game.ico" "$t/icon.png" << 'PY'
import struct, sys
data = open(sys.argv[1], 'rb').read()
images = [struct.unpack_from('<BBBBHHII', data, 6 + 16 * i) for i in range(struct.unpack_from('<H', data, 4)[0])]
width, _, _, _, _, _, size, offset = max(images, key=lambda i: i[0] or 256)
picture = data[offset:offset + size]
assert picture[:4] == b'\x89PNG'
open(sys.argv[2], 'wb').write(picture)
PY
for n in 16 32 128 256; do sips -z $n $n "$t/icon.png" --out "$t/icon.iconset/icon_${n}x$n.png" > /dev/null; done
for n in 16 128; do sips -z $((n * 2)) $((n * 2)) "$t/icon.png" --out "$t/icon.iconset/icon_${n}x$n@2x.png" > /dev/null; done
iconutil -c icns "$t/icon.iconset" -o "$C/Resources/icon.icns"

cat > "$C/Info.plist" << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleExecutable</key><string>launch</string>
  <key>CFBundleIconFile</key><string>icon</string>
  <key>CFBundleIdentifier</key><string>$id</string>
  <key>CFBundleName</key><string>FFX Recomp</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>${version:-1.0}</string>
  <key>CFBundleVersion</key><string>${version:-1.0}</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSDesktopFolderUsageDescription</key><string>The game, its saves or the disc image are there.</string>
  <key>NSDocumentsFolderUsageDescription</key><string>The game, its saves or the disc image are there.</string>
  <key>NSDownloadsFolderUsageDescription</key><string>The game, its saves or the disc image are there.</string>
  <key>NSRemovableVolumesUsageDescription</key><string>The game, its saves or the disc image are there.</string>
</dict></plist>
EOF

# start.sh: the folder the app is in when it is the repository (so the folder can be moved with the app in it), else where it was made
printf '%s\n' "$P" > "$C/Resources/repository.txt"
cat > "$C/Resources/start.sh" << 'EOF'
#!/bin/bash
here=$(cd "$(dirname "$0")" && pwd)
play=games/SCES-50490/scripts/play_mac.sh
P=$(cd "$here/../../.." && pwd)
[ -f "$P/$play" ] || P=$(cat "$here/repository.txt")
export FFX_MAC_APP=1
if [ ! -f "$P/$play" ]; then
  osascript -e 'on run a' -e 'display alert "FFX Recomp" message (item 1 of a) as critical' -e 'end run' \
    "The game's folder was not found: $P. If it was moved, run \"Install on a Mac\" in it again." > /dev/null
  exit 1
fi
mkdir -p "$P/recompdata/savefiles/logs"
log=$P/recompdata/savefiles/logs/app.txt
[ ! -f "$log" ] || mv -f "$log" "${log%.txt}-before.txt"
exec /bin/bash "$P/$play" > "$log" 2>&1
EOF

# a small program and not a script as the app's executable: macOS may ask for Rosetta to open an app that is only a script
cat > "$t/launch.c" << 'EOF'
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(void) {
    char raw[PATH_MAX], self[PATH_MAX], script[PATH_MAX + 32];
    uint32_t size = sizeof raw;
    if (_NSGetExecutablePath(raw, &size) || !realpath(raw, self)) return 1;
    *strrchr(self, '/') = 0;
    snprintf(script, sizeof script, "%s/../Resources/start.sh", self);
    execl("/bin/bash", "bash", script, (char*)0);
    return 1;
}
EOF
xcrun clang -O1 -Wall -o "$C/MacOS/launch" "$t/launch.c"
codesign --force --sign - "$t/new.app" 2> /dev/null
rm -rf "$app"
mv "$t/new.app" "$app"
touch "$app"
echo "$app"
