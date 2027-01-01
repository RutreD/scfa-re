#!/bin/sh
# Runs cmake/ScfaCompile.sh in the place of the compiler, as ccache does, with this file for the compiler and for ccache.
# CompilerCacheRules.cpp compares what it prints: for each case what the compiler got, and whether ccache may keep the
# object. Everything goes through pipes, so nothing is written.
#   sh tests/launch/compile.sh
# shellcheck disable=SC2312 # cksum has nothing to fail at
digest() {
  cksum | {
    read -r sum size
    printf '%016d%016d\n' "$sum" "$size"
  }
}

case " $* " in
  *" --hash-file "*)
    digest; exit
    ;;
  *" -E "*) # the reading of the files. A command that a build gives has -o and the list of files too
    echo "${STANDIN_TEXT?}"
    exit "${STANDIN_READ?}"
    ;;
  *" -c "*)
    case " $* " in *" -ivfsoverlay -Xclang the-list "*" -main-file-name -Xclang source.cpp "*" -c - ")
      echo "the compiler sees only the text"
      ;;
    *) ;;
    esac
    case " $* " in *" -include "* | *" -MF "*) echo "and gets an option that was for the reading" ;; *) ;; esac
    echo "it reads: $(cat)"
    exit "${STANDIN_COMPILED?}"
    ;;
  *) ;;
esac

# try <case> <text that names the object> <text that the files have when it is compiled> [status of the reading]
#   [status of the compiler]
try() {
  echo "$1:"
  echo "$2" | digest |
    STANDIN_TEXT=$3 STANDIN_READ=${4:-0} STANDIN_COMPILED=${5:-0} \
      SCFA_COMPILE_TEXT=/dev/stdin SCFA_COMPILE_FILES=the-list SCFA_COMPILE_CCACHE=$here/compile.sh \
      sh "$here/../../cmake/ScfaCompile.sh" "$here/compile.sh" -include all.h -MD -MF list -o object -c source.cpp 2>&1 &&
    echo "kept" || echo "not kept"
}

here=$(cd "${0%/*}" && pwd) || exit
# <case>|<text that names the object>|<text when it is compiled>|<status of the reading>|<of the compiler>|<what follows>
# CompileProgramTests.cpp asks the program for Windows the same. A \n in a text is the end of a line.
while IFS='|' read -r name first second read compiled _; do
  try "$name" "$(printf '%b' "$first")" "$(printf '%b' "$second")" "$read" "$compiled"
done < "$here/compile-cases.txt"

# Only here as well: clang-cl gets the files themselves, so there each value of the counter is right.
only_text() {
  try "$1" "$2" "$2"
}
only_text "the counter" '#if __COUNTER__ == 0'
only_text "the counter in two pieces" '#define C __COUNT ## ER__'
only_text "the counter in three pieces" '#define C __ ## COUNTER ## __'
only_text "words like the counter" '#ifndef COUNTERS__ // ENCOUNTER POINTER__'

# header <case> <lines of the header a.h>: a source that includes it. Only here, as clang-cl's text does not say where a
# file ends.
header() {
  text=$(printf '%b' "# 1 \"source.cpp\"\n# 1 \"a.h\" $3\n$2\n# 2 \"source.cpp\" 2\nint a;")
  try "$1" "$text" "$text"
}
header "a header that packs" '#pragma pack(2)' 1
header "one that puts it back" '#pragma pack(push, 2)\n#pragma pack(pop)' 1
header "one that puts it back to none" '#pragma pack(2)\n#pragma pack()' 1
header "one that keeps a push" '#pragma pack(push, 2)' 1
header "one of a header of the system" '# 1 "b.h" 1 3\n#pragma pack(4)\n# 2 "a.h" 2 3\n#pragma pack()' '1 3'
