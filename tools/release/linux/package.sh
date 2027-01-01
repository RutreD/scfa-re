#!/bin/bash
# Packs the Linux download, scfa-engine-<tag>-linux-x64.tar.gz, from a scfa_client build made with the
# pinned toolchain (tools/linux/toolchain.sh --client, which also installs patchelf). `scfa package`
# runs it (cmake/launch/release/linux.cmake).
#
#   tools/release/linux/package.sh <build dir> <tag> <out dir> [-<processor>]
#
# The last one goes into the names: a package that only newer processors run.
#
# The download must run on the oldest glibc that players have, the row LINUX oldest-glibc of
# cmake/settings/tools.cmake (issue #394): the engine is checked to need nothing newer, and
# Microsoft's DXC libraries, built on glibc 2.38, get libfaf-glibc-compat.so (glibc_compat.c) and
# weak GLIBC_2.35+ requirements (tools/release/Release.cmake). The step fails when any file still needs a
# newer glibc, or when DXC needs a function from a newer glibc that the compat library lacks.
# tools/release/linux/check-package.sh then loads the result on several distributions.
set -euo pipefail

build="$1"
tag="$2"
out="$3"
suffix="${4:-}"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
glibc_max=$(cmake "-DTOOL=LINUX oldest-glibc RELEASE" -P "$root/cmake/ScfaTools.cmake")
llvm=$(cmake "-DTOOL=LINUX llvm RELEASE" -P "$root/cmake/ScfaTools.cmake")
llvm="/usr/lib/llvm-${llvm%%.*}/bin"

stage="$(mktemp -d)/pkg"
mkdir -p "$stage" "$out"
install -m 0755 "$build/scfa_client" "$stage/ForgedAlliance"
install -m 0755 "$build/server" "$stage/server" # the game starts it to host a game On my PC
install -m 0755 "$root/dependencies/dxc-linux/lib/libdxcompiler.so" "$root/dependencies/dxc-linux/lib/libdxil.so" "$stage/"
cp -r "$root/data/scfa" "$stage/"
install -m 0644 "$build/scfa-lua.nx2" "$stage/"
cp -R "$build/licenses" "$stage/" # cmake/ScfaLicences.cmake
install -m 0644 "$build/scfa-ui.nx2" "$stage/" # cmake/ScfaUiArchive.cmake
install -m 0755 "$here/scfa-launch" "$stage/scfa-launch"
# The oldest and the newest game version of FAF that this engine plays: scfa-launch reads it when FAF's client starts it.
tr -d '\r' < "$root/src/moho/sim/FafGameVersionNumber.h" |
  sed -n 's/^#define SCFA_FAF_GAME_VERSION_\(OLDEST\|LATEST\) \([0-9]*\)$/\2/p' | paste -sd ' ' > "$stage/faf-game-versions"
grep -qxE '[0-9]+ [0-9]+' "$stage/faf-game-versions" || {
  echo "package.sh: src/moho/sim/FafGameVersionNumber.h does not name the two versions" >&2
  exit 1
}
# The picture of setup's entries in the menu and on the desktop, and of the game's window. As it is: the build's container
# has no tool that makes a smaller one.
install -m 0644 "$root/docs/images/logo.png" "$stage/scfa-re.png"
today=$(date +%F)
{
  echo "FAF engine $tag (Linux x64$suffix), built $today"
  echo
  cat "$root/tools/release/INSTALL_linux-x64.txt"
} > "$stage/INSTALL.txt"

# The engine and its server must not need more than that.
cmake -P "$root/tools/release/Release.cmake" glibc report "$stage/ForgedAlliance" "$stage/server"
"$llvm/llvm-readelf" -d "$stage/ForgedAlliance" "$stage/server" | grep NEEDED

# DXC: its few newer glibc functions come from the compat library when glibc lacks them.
"$llvm/clang" -O2 -fPIC -shared -fno-builtin -Wall -Werror -Wl,-z,defs -Wl,--as-needed \
  -Wl,-soname,libfaf-glibc-compat.so -o "$stage/libfaf-glibc-compat.so" "$here/glibc_compat.c"
for lib in libdxcompiler.so libdxil.so; do
  patchelf --add-needed libfaf-glibc-compat.so "$stage/$lib"
  # The compat library sits next to them; a library loaded by path does not search there by itself.
  existing="$(patchelf --print-rpath "$stage/$lib")"
  patchelf --set-rpath "\$ORIGIN${existing:+:$existing}" "$stage/$lib"
done
cmake -P "$root/tools/release/Release.cmake" glibc weaken "$stage/libdxcompiler.so" "$stage/libdxil.so"
cmake -P "$root/tools/release/Release.cmake" glibc report \
  "$stage/libdxcompiler.so" "$stage/libdxil.so" "$stage/libfaf-glibc-compat.so"
# Every symbol bound to a weakened (newer) version must be one the compat library defines.
provided="$(nm -D --defined-only "$stage/libfaf-glibc-compat.so" | awk '{print $3}' | sort -u)"
for lib in libdxcompiler.so libdxil.so; do
  needed="$(objdump -T "$stage/$lib" | awk -v oldest="$glibc_max" '/\*UND\*/ && /\(GLIBC_[0-9.]+\)/ {
      v = $0; sub(/.*\(GLIBC_/, "", v); sub(/\).*/, "", v); split(v, p, "."); split(oldest, o, ".");
      if (p[1] + 0 > o[1] + 0 || (p[1] == o[1] && p[2] + 0 > o[2] + 0)) print $NF }' | sort -u)"
  for symbol in $needed; do
    if ! grep -qx "$symbol" <<<"$provided"; then
      echo "package: $lib needs $symbol from a glibc newer than $glibc_max, and libfaf-glibc-compat.so lacks it" >&2
      exit 1
    fi
  done
  echo "$lib: $(wc -w <<<"$needed") symbols from glibc > $glibc_max, all in libfaf-glibc-compat.so: $(tr '\n' ' ' <<<"$needed")"
done

find "$stage" -type d -exec chmod 0755 {} +
find "$stage" -type f -exec chmod 0644 {} +
chmod 0755 "$stage/ForgedAlliance" "$stage/server" "$stage/scfa-launch" "$stage"/*.so
tar --sort=name --owner=0 --group=0 --numeric-owner -czf "$out/scfa-engine-$tag-linux-x64$suffix.tar.gz" -C "$stage" .
echo "package: $out/scfa-engine-$tag-linux-x64$suffix.tar.gz"
