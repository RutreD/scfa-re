#!/usr/bin/env bash
# Puts the Android NDK $NDK_VERSION into $ANDROID_HOME, as sdkmanager would, and in place of one that the runner's image
# has. Stops when the archive is not the file whose digest cmake/settings/tools.cmake has.
#
# GUARDED(security): Google's archive with a digest of our own.
#   Why: sdkmanager compares no digest after a download, only that of a file it had before
#     (https://android.googlesource.com/platform/tools/base/+/f79ff37a98450ff1f90cd29d499a0161cc6a9b13/sdklib/src/main/java/com/android/sdklib/repository/legacy/LegacyDownloader.java#100),
#     and nobody can tell what the image brings.
#   Guard: ToolRules in https://github.com/Draiget/scfa-re/blob/master/tests/launch/ToolRules.cpp
set -euo pipefail
: "${NDK_VERSION:?}" "${NDK_SHA256:?}" "${ANDROID_HOME:?}"

# In the archive's name 27.2 is r27c, and 29.0 is r29.
IFS=. read -r major minor _ <<< "$NDK_VERSION"
letters=("" b c d e f g h)
name="android-ndk-r$major${letters[minor]}"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl --retry 5 --retry-all-errors --speed-limit 1 --speed-time 300 -fsSL -o "$work/ndk.zip" "https://dl.google.com/android/repository/$name-linux.zip"
echo "$NDK_SHA256  $work/ndk.zip" | sha256sum --check --strict -
unzip -q "$work/ndk.zip" -d "$work"
if ! grep -qx "Pkg.Revision = $NDK_VERSION" "$work/$name/source.properties"; then
  echo "$name is not the NDK $NDK_VERSION that cmake/settings/tools.cmake names" >&2
  exit 1
fi
mkdir -p "$ANDROID_HOME/ndk"
rm -rf "$ANDROID_HOME/ndk/$NDK_VERSION"
mv "$work/$name" "$ANDROID_HOME/ndk/$NDK_VERSION"
