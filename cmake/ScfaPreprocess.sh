#!/bin/sh
# Runs the preprocessor and prints a digest of the text in place of the text: ccache only compares it. ScfaCompile.sh
# gives this file to ccache (prefix_command_cpp):
#   ScfaPreprocess.sh <compiler> <option>...
#
# GUARDED(speed): the text of a source goes through a pipe, never into a file.
#   Why: ccache writes what this prints into its cache, reads it and deletes it, also when it then finds the object. The
#     text of an average source has 15 MB, and most of it reaches the drive: an estimated 21 to 29 GB in a build.
#   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/reference/SWITCHES.md#compiler-cache
#   Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/CompilerCacheRules.cpp
#   To change it: measure what one source writes, with an empty cache and from a full one.

# The first line is the status of the compiler, the second the digest. When the program that makes the digest fails, cat
# takes the rest of the text: for clang a closed pipe is a crash, and it writes the source and a report about it.
# shellcheck disable=SC2154,SC2312 # ScfaCompile.sh exports the program; both statuses are read, one on each side
answer=$(
  exec 3>&1
  {
    "$@" 3>&-
    echo $? >&3
  } | { "$SCFA_COMPILE_CCACHE" --hash-file - || {
    cat > /dev/null
    false
  }; }
) || exit
status=${answer%%[!0-9]*}
digest=${answer#*"
"}

# With another status than 0 ccache compiles the source and keeps nothing. So it never gets half a digest or none: that
# would be the same one for many sources.
[ "$status" = 0 ] || exit "${status:-1}"
case $digest in *[!0-9a-f]*) exit 1 ;; *) ;; esac
[ ${#digest} -ge 32 ] || exit 1
echo "$digest" > "$SCFA_COMPILE_TEXT" || exit # ScfaCompile.sh compares it with that of the text it compiles
echo "$digest$SCFA_COMPILE_CONFIGURED"        # and what clang takes from its configuration files
