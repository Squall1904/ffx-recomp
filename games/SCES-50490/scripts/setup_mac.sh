#!/bin/bash
# FFX Recomp on a Mac, the easy way: what "Install on a Mac.command" runs.
#   bash games/SCES-50490/scripts/setup_mac.sh ["<disc image>.iso"]
# It looks for the tools (and offers to install what is missing), asks for the disc image, builds the game (build_mac.sh) and makes
# "FFX Recomp.app" (make_mac_app.sh). After an update of the repository, run it again: only what changed is compiled.
# Works with the bash 3.2 of macOS.
set -euo pipefail
S=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$S/../../.." && pwd)
O=$S/../build/mac
APP="$P/FFX Recomp.app"
stop() { echo; echo "$*" >&2; exit 1; }
ask() { local a; read -r -p "$1 [y/n] " a || return 1; case "$a" in [yY]*) return 0 ;; *) return 1 ;; esac; }

[ "$(uname -s)" = Darwin ] || stop "This is for macOS."
[ -w "$P" ] || stop "This folder cannot be written to: $P. Move it somewhere else, for example to your home folder, and try again."
if pgrep -qf "$(cd "$S/.." && pwd)/build/mac/native/ps2run"; then stop "The game is open. Close it and try again."; fi
echo "FFX Recomp for Mac"
echo

# 1. the tools
have_compiler() { xcode-select -p > /dev/null 2>&1 && xcrun -f clang++ > /dev/null 2>&1; }
if ! have_compiler; then
  echo "Apple's Command Line Tools are missing. The game is built with them."
  ask "Open Apple's installer for them?" || stop "Nothing was installed. They can be installed with: xcode-select --install"
  xcode-select --install 2> /dev/null || true
  echo "Follow Apple's window. This goes on by itself when it has finished (Control-C stops it)."
  until have_compiler; do sleep 5; done
fi
find_brew() {   # a double-clicked file does not always have Homebrew in its PATH
  local b
  for b in "$(command -v brew || true)" /opt/homebrew/bin/brew /usr/local/bin/brew; do
    if [ -n "$b" ] && [ -x "$b" ]; then eval "$("$b" shellenv)"; return 0; fi
  done
  return 1
}
missing_packages() {
  local m=
  command -v cmake > /dev/null || m="$m cmake"
  command -v ninja > /dev/null || m="$m ninja"
  [ -n "$(ls -d {/opt/homebrew,/usr/local}/lib/cmake/SDL2 2> /dev/null)" ] || m="$m sdl2"
  echo $m
}
find_brew || true
need=$(missing_packages)
if [ -n "$need" ]; then
  if ! command -v brew > /dev/null; then
    echo "These are missing: $need. They come from Homebrew (https://brew.sh), which is not on this Mac either."
    echo "Homebrew's own installer is downloaded from its site. It asks for your Mac's password."
    ask "Install Homebrew?" || stop "Nothing was installed."
    installer=$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh) || stop "Homebrew's installer could not be downloaded."
    /bin/bash -c "$installer" || stop "Homebrew was not installed."
    find_brew || stop "Homebrew was not found after installing it."
    need=$(missing_packages)
  fi
fi
if [ -n "$need" ]; then
  ask "Install $need with Homebrew?" || stop "Nothing was installed. They can be installed with: brew install $need"
  brew install $need || stop "Homebrew could not install $need."
  need=$(missing_packages)
  [ -z "$need" ] || stop "Still missing after installing: $need."
fi

# 2. the disc image
iso=${1:-}
if [ -z "$iso" ] && [ -f "$O/disc.iso" ]; then
  iso=$(readlink "$O/disc.iso")
  echo "Disc image from the last time: $iso"
  ask "Use it again?" || iso=
fi
picked=
while :; do
  if [ -z "$iso" ]; then
    echo "Choose your disc image (.iso) in the window that opens."
    iso=$(osascript -e 'activate' -e 'POSIX path of (choose file with prompt "Choose your Final Fantasy X disc image (.iso)" of type {"iso", "public.iso-image"})' 2> /dev/null) \
      || stop "No disc image was chosen."
    picked=1
  fi
  if program=$(bash "$S/build_mac.sh" --check-disc "$iso"); then echo "Disc: $program"; break; fi
  [ -n "$picked" ] || [ -z "${1:-}" ] || exit 1
  iso=
done

# 3. the game, and the app
free=$(df -k "$P" | awk 'NR == 2 { print $4 }')
[ -x "$O/native/ps2run" ] || [ "$free" -gt 2000000 ] || stop "There is not enough free space: about 2 GB are needed on the drive with this folder."
echo
echo "Building the game. This takes several minutes the first time."
caffeinate -i bash "$S/build_mac.sh" "$iso"
bash "$S/make_mac_app.sh" "$APP"
echo
echo "FFX Recomp.app is ready, in this folder:"
echo "  $P"
echo "Open it to play. It can be dragged to the Dock. Keep this folder and your disc image where they are: the game uses both."
[ -n "${FFX_SETUP_QUIET:-}" ] || open -R "$APP"
