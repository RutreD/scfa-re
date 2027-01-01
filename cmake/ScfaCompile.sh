#!/bin/sh
# Compiles a source through ccache, so that an object in the cache is always of the text that names it, and a cache that
# cannot be used stops no build.
#
# ccache reads the files twice: it names the object after what the preprocessor prints, and then the compiler makes it.
# A header saved in between would leave the object of its new text under the name of the old one, for every checkout.
# ccache looks for such files by their times, and only from 0.1 s after its start on:
# https://github.com/ccache/ccache/blob/v4.14.4/src/ccache/ccache.cpp#L1294-L1339
#
# GUARDED(sim-parity): the compiler gets the very text whose digest names the object, and can open no other file.
#   Why: no reading of the files stands between the name and the object, so there is no moment in which a save, a clock
#     that was set back or a file with an old time could part them. In the simulation such an object is a desync.
#   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/reference/SWITCHES.md#a-file-that-is-saved-during-a-compile
#   Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/CompilerCacheRules.cpp
#   To change it: show that the objects of all sources stay the same, and that no file is read beside the text.
#
# The launcher of the compilers (ScfaCompilerCache.cmake):
#   ScfaCompile.sh <build folder> <list of files> <ccache> <folder>[|<folder>...] <setting>=<value>... <compiler> <option>...
# The folders are those in which clang looks for its configuration files.
# When ccache has no such object, it starts this file again in the place of the compiler:
#   ScfaCompile.sh <compiler> <option>... <source>

# as_reader <compiler> <option>...: prints the source with all that it includes, and writes the list of files.
as_reader() {
  left=$#
  while [ "$left" -gt 0 ]; do
    case $1 in
      -c) ;;
      -o) shift && left=$((left - 1)) ;;
      *) set -- "$@" "$1" ;;
    esac
    shift
    left=$((left - 1))
  done
  "$@" -E 2> /dev/null # the compiler says the same of the text
}

# as_compiler <compiler> <option>... <source>: compiles the text from the standard input under the name of the source.
as_compiler() {
  left=$(($# - 1))
  while [ "$left" -gt 0 ]; do
    case $1 in
      -c | -MD | -MMD | -MP) ;;
      -MF | -MT | -MQ | -include) shift && left=$((left - 1)) ;; # what is included is in the text
      *) set -- "$@" "$1" ;;
    esac
    shift
    left=$((left - 1))
  done
  source=$1
  shift
  case $source in
    *.c) language=c ;;
    *.m) language=objective-c ;;
    *.mm) language=objective-c++ ;;
    *.cpp | *.cc | *.cxx) language=c++ ;;
    *) return 1 ;;
  esac
  # A file that is not on the list does not exist for the compiler, so #embed and the like fail.
  "$@" -Xclang -ivfsoverlay -Xclang "$SCFA_COMPILE_FILES" -Xclang -main-file-name -Xclang "$source" -x "$language" -c -
}

# Fails when a header of the text from the standard input leaves another `#pragma pack` than it found. clang says so where
# it leaves the file, and in the text it leaves none: then the compiler has to read the files themselves. As clang, it
# passes over what a header of the system includes. https://github.com/Draiget/scfa-re/issues/1033
packings() {
  { LC_ALL=C grep -E '^#( [0-9]|pragma pack)' || true; } | LC_ALL=C awk '
    /^# [0-9]+ ".*" 1( |$)/ {
      found[++depth] = now; quiet[depth] = system_header; system_header = / 3( |$)/; next
    }
    /^# [0-9]+ ".*" 2( |$)/ {
      if (depth > 0) {
        if (now != found[depth] && !quiet[depth]) changed = 1
        system_header = quiet[depth--]
      }
      next
    }
    /^#pragma pack/ {
      sub(/^[^(]*[(]/, ""); sub(/[)].*$/, "")
      count = split($0, word, /[ ,]+/)
      if ($0 ~ /^ *$/) now = ""
      for (at = 1; at <= count; ++at) {
        if (word[at] == "push") kept[++high] = now
        else if (word[at] == "pop") { if (high > 0) now = kept[high--] }
        else if (word[at] ~ /^[0-9]+$/) now = word[at]
      }
    }
    END { exit changed }'
}

# Prints a digest of the files *.cfg in the folders of SCFA_COMPILE_FOLDERS, or nothing without one: clang takes options
# from them that no command shows, and each of its names for such a file ends so. Fails for one that leads to another file,
# whose bytes nobody would count: https://github.com/Draiget/scfa-re/issues/1030
configured() {
  set --
  rest=$SCFA_COMPILE_FOLDERS'|'
  while [ -n "$rest" ]; do
    folder=${rest%%'|'*}
    rest=${rest#*'|'}
    [ -n "$folder" ] || continue
    for file in "$folder"/*.cfg; do
      [ ! -f "$file" ] || set -- "$@" "$file"
    done
  done
  [ $# != 0 ] || return 0
  LC_ALL=C grep -qE '@|profile|coverage|plugin|list=|native' "$@"
  [ $? = 1 ] || return 1
  # shellcheck disable=SC2312 # half a text has another digest
  for file; do
    echo "$file"
    cat "$file"
  done | "$SCFA_COMPILE_CCACHE" --hash-file -
}

# through_ccache <setting>=<value>... <compiler> <option>... <source>, with names of its own for what the compiler writes
through_ccache() {
  left=$#
  previous=""
  while [ "$left" -gt 0 ]; do
    # ccache refuses these, as it does not read the files: the name of the one says what is in it (ScfaApplySettings.cmake),
    # and `configured` reads the others.
    case $1 in -fprofile-remapping-file=* | --config-*-dir=*) set -- "$@" --ccache-skip ;; *) ;; esac
    # ccache counts the folder of a profile, so each checkout would compile everything again. From the build folder on,
    # where the compiler runs, the name is the same in all of them, and it says what is in the file.
    case $1 in
      -fprofile-use="$PWD"/pgo/profile-*) set -- "$@" "-fprofile-use=${1#"-fprofile-use=$PWD/"}" ;;
      *)
        case $previous in
          -o) set -- "$@" "$own.o" ;;
          -MF) set -- "$@" "$own.d" ;;
          *) set -- "$@" "$1" ;;
        esac
        ;;
    esac
    previous=$1
    shift
    left=$((left - 1))
  done
  "$SCFA_COMPILE_CCACHE" "$@"
}

if [ -n "$SCFA_COMPILE_TEXT" ]; then # in the place of the compiler
  read -r named < "$SCFA_COMPILE_TEXT" || exit
  # The text goes to four readers at once: the compiler, the digest, the search for what the text does not give again, and
  # `packings`. Each one takes the text to its end: for clang a closed pipe is a crash, and it writes the source and a
  # report about it. What the search looks for:
  # - .incbin and .include, with which the assembler reads a file past the list
  # - __COUNTER__, also in pieces for ##: the text has the result of each condition in its place, so one that read the
  #   counter does not read it again, and every later value is another (https://github.com/Draiget/scfa-re/issues/1034)
  # shellcheck disable=SC2312 # each status is an answer
  answers=$(
    exec 3>&1
    {
      {
        {
          as_reader "$@" 3>&- 4>&- 5>&-
          echo "read=$?" >&3
        } |
          {
            tee /dev/fd/4 /dev/fd/5
            echo "passed-on=$?" >&3
          } |
          {
            said=$(as_compiler "$@" 2>&1 3>&- 4>&- 5>&-)
            status=$?
            echo "compiled=$status" >&3
            cat > /dev/null
            [ "$status" != 0 ] || [ -z "$said" ] || printf '%s\n' "$said" >&2
          }
      } 4>&1 | {
        "$SCFA_COMPILE_CCACHE" --hash-file - >&3
        cat > /dev/null
      }
    } 5>&1 | {
      {
        {
          tee /dev/fd/6
          echo "handed-on=$?" >&3
        } | {
          # The compiler joins literals that stand beside each other, so ".in" "cbin" is such a word too.
          LC_ALL=C tr '\n' ' ' 2> /dev/null | LC_ALL=C sed 's/"[[:space:]]*"//g' 2> /dev/null |
            LC_ALL=C grep -qE '\.inc(bin|lude)([^A-Za-z0-9_]|$)|__COU|UNTER__|[^A-Za-z0-9_]COUNTER[^A-Za-z0-9_]'
          echo "embeds=$?" >&3
          cat > /dev/null
        }
      } 6>&1 | {
        packings
        echo "packings=$?" >&3
        cat > /dev/null
      }
    }
  )
  # ccache keeps nothing of a command that fails.
  for wanted in read=0 passed-on=0 handed-on=0 compiled=0 embeds=1 packings=0 "$named"; do
    case "
$answers
" in
      *"
$wanted
"*) ;;
      *) exit 1 ;;
    esac
  done
  # No configuration file was changed since the object got its name.
  now=$(configured) && [ "$now" = "$SCFA_COMPILE_CONFIGURED" ]
  exit
fi

PWD=$1 SCFA_COMPILE_FILES=$2 SCFA_COMPILE_CCACHE=$3 SCFA_COMPILE_FOLDERS=$4
shift 4
object="" list="" target="" previous="" profile="" configuration=""
for argument; do
  case $previous in
    -o) object=$argument ;;
    -MF) list=$argument ;;
    -MT | -MQ) target=$argument ;;
    *) ;;
  esac
  case $argument in
    --config-*-dir=*) SCFA_COMPILE_FOLDERS="$SCFA_COMPILE_FOLDERS|${argument#*=}" ;;
    --config*) configuration=$argument ;; # a file that no reader here counts
    *) ;;
  esac
  case $argument in -fprofile-use=* | -fprofile-instr-use=*) profile=${argument#*=} ;; *) ;; esac
  previous=$argument
done

export PWD SCFA_COMPILE_FILES SCFA_COMPILE_CCACHE SCFA_COMPILE_FOLDERS
# Without the cache: what is no compile of one source; with one of the variables that change an object and are in no
# command; and for a report of the coverage, whose regions clang counts in the lines of the text and not of the source.
case " $* " in *" -fcoverage-mapping "*) object="" ;; *) ;; esac
# Also with a profile that somebody may write to: the one of ScfaPgoNames.cmake is never written again.
case $profile in "" | "$PWD"/pgo/profile-*.profdata) ;; *) object="" ;; esac
if [ -n "$object" ] && [ -n "$list" ] && [ -n "$target" ] && [ -z "$configuration" ] &&
  [ -z "$CCC_OVERRIDE_OPTIONS$RC_DEBUG_OPTIONS$RC_DEBUG_PREFIX_MAP$CCACHE_DISABLE$CLANG_NO_DEFAULT_CONFIG" ] &&
  SCFA_COMPILE_CONFIGURED=$(configured); then
  # Another build in this folder, as the one that an editor starts, may write to the same object at any moment, and ccache
  # reads what it keeps from the folder. So nobody else knows these names: https://github.com/Draiget/scfa-re/issues/1026
  own=$object.$$
  trap 'rm -f "$own.text" "$own.o" "$own.d"; exit 1' HUP INT TERM
  export SCFA_COMPILE_CONFIGURED SCFA_COMPILE_TEXT="$own.text"
  : > "$SCFA_COMPILE_TEXT" || exit
  # ccache looks for these programs in path, so that all may have spaces in their folders.
  through_ccache "prefix_command=${0##*/}" prefix_command_cpp=ScfaPreprocess.sh "path=${0%/*}" "$@" &&
    mv -f "$own.d" "$list" && mv -f "$own.o" "$object"
  status=$?
  rm -f "$own.text" "$own.o" "$own.d"
  trap - HUP INT TERM
  [ "$status" != 0 ] || exit 0
  unset SCFA_COMPILE_TEXT
fi
# The compiler itself has the last word, on a source with a mistake too: it reads the files as they are now.
while case $1 in *=*) ;; *) false ;; esac; do
  shift
done
exec "$@"
