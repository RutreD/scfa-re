#!/bin/bash
# Builds "Forged Alliance (scfa-re).app" from this checkout on an Apple silicon Mac and copies it into Applications
# (/Applications, or ~/Applications when that isn't writable). docs/playing/MACOS.md is the guide.
#
#   tools/release/macos/build.sh [--latest-release] [--no-install] [--open] [--no-server]
#
#   --latest-release  build the latest release, the engine Windows and Linux players have (multiplayer needs the
#                     same one), in its own clone beside this checkout (../scfa-re-<tag>), with that release's
#                     copy of this script; without it, this checkout is built as it is
#   --no-install      leave the app in tmp/release/macos-arm64 only
#   --open            start the app when it is installed
#   --no-server       leave out the server that hosts a game On my PC
#
# It gets what the build needs first: Apple's Command Line Tools (macOS opens their installer), CMake and Ninja (from
# Homebrew when it is there, else a private copy in ~/Library/Caches/scfa-re/build-tools). When the
# active Xcode is too old, the build takes a newer one itself (cmake/ScfaXcode.cmake). `scfa package`
# makes the app, as it makes that of every release (cmake/launch/release/macos.cmake); the first time also DXC and
# FFmpeg, which takes a while.
set -euo pipefail

install=1
open=0
latest=0
settings=()
pass=()
for arg in "$@"; do
  [ "$arg" = --latest-release ] || pass+=("$arg")
  case "$arg" in
    --latest-release) latest=1 ;;
    --no-install) install=0 ;;
    --open) open=1 ;;
    --no-server) settings+=(-DSCFA_MACOS_APP_SERVER=OFF) ;;
    -h|--help) sed -n '2,/^set -euo/{/^set -euo/d;s/^# \{0,1\}//;p;}' "$0"; exit 0 ;;
    *) echo "unknown option: $arg (see --help)" >&2; exit 2 ;;
  esac
done
repo="$(cd "$(dirname "$0")/../../.." && pwd -P)"

if [ "$latest" = 1 ]; then
  tag="$(curl --retry 5 --retry-all-errors --speed-limit 1 --speed-time 300 -fsSIL -o /dev/null -w '%{url_effective}' https://github.com/Draiget/scfa-re/releases/latest | sed -n 's#.*/releases/tag/##p')"
  [ -n "$tag" ] || { echo "Couldn't read the latest release from GitHub." >&2; exit 1; }
  clone="$(dirname "$repo")/scfa-re-$tag"
  [ -d "$clone/.git" ] || git clone --recursive --branch "$tag" https://github.com/Draiget/scfa-re.git "$clone"
  if [ ! -x "$clone/tools/release/macos/build.sh" ]; then
    echo "Release $tag came out before the Mac app's build script: build a newer release, or this checkout without --latest-release." >&2
    exit 1
  fi
  echo "Building release $tag in $clone"
  exec "$clone/tools/release/macos/build.sh" ${pass[@]+"${pass[@]}"}
fi

echo "== What the build needs =="
[ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ] || { echo "This builds on an Apple silicon Mac only." >&2; exit 1; }
if ! xcode-select -p >/dev/null 2>&1; then
  xcode-select --install 2>/dev/null || true
  echo "Apple's Command Line Tools are needed: macOS has opened their installer. Install them, then run this again." >&2
  exit 1
fi
tools="$HOME/Library/Caches/scfa-re/build-tools"
export PATH="$tools/bin:$PATH"
if ! command -v cmake >/dev/null || ! command -v ninja >/dev/null; then
  if command -v brew >/dev/null; then
    echo "Installing CMake and Ninja with Homebrew"
    brew install cmake ninja
  else
    echo "Installing CMake and Ninja into $tools"
    /usr/bin/python3 -m venv "$tools"
    "$tools/bin/pip" install --quiet --upgrade pip cmake ninja
  fi
fi
cmake --version | head -n 1
echo "ninja $(ninja --version)"

echo "== Building the app =="
if ! sh "$repo/scfa" package game --target macos-arm64 ${settings[@]+"${settings[@]}"}; then
  echo "The app was not made: the lines above say why. When it is only the server that does not build here," >&2
  echo "--no-server makes the app without it: everything works but hosting a game On my PC." >&2
  exit 1
fi
apps=("$repo"/tmp/release/macos-arm64/*.app)
app=${apps[0]}
name=$(basename "$app" .app)
[ "$install" = 1 ] || exit 0

echo "== Installing =="
dest=/Applications
[ -w "$dest" ] || { dest="$HOME/Applications"; mkdir -p "$dest"; }
rm -rf "$dest/$name.app"
ditto "$app" "$dest/$name.app"
touch "$dest/$name.app" # so Finder and the Dock show the new icon
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f \
  "$dest/$name.app" 2>/dev/null || true
echo "Installed: $dest/$name.app"
if [ "$open" = 1 ]; then
  open "$dest/$name.app"
fi
