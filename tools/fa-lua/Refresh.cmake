# Writes data/fa-lua: our changes to FAF's interface Lua that FAF hasn't released yet.
#
#   cmake -DFA=<clone of FAForever/fa> -P tools/fa-lua/Refresh.cmake
#     -DFETCH=OFF         takes the branches and pull requests as the clone has them
#     -DREMOTE=<remote>   the clone's remote for FAForever/fa, without it `origin`
#     -DWITHOUT=<sources> leaves these of sources.txt out, such as "7401;patch:ui-orders-keep", to compare
#     -DEXTRA_REF=<refs>  also FAF's files at these, such as the tag 3835
#     -DOUT=<folder>      writes there; sources.txt and the patches still come from data/fa-lua
#     -DIN=<folder>       takes sources.txt and the patches from there, and writes there without OUT: for the tests
#
# The build packs it as scfa-lua.nx2, which lies beside the program (src/moho/misc/ScfaLuaOverrides.cpp). Each file in it
# stands for one of FAF's, and only where the one that a player has is the one that it was made from, byte for byte:
# manifest.txt has the SHA-256 of that one. So when FAF changes the file, or takes our change, ours steps aside by
# itself, and this script makes another.
#
# sources.txt names the pull requests of FAForever/fa and, as `patch:<name>`, changes that never go to FAF. Those are
# patches/<name>.patch as `git diff` writes them, under a first line `# base: <commit of FAForever/fa>`. For each branch
# that players run, the change of each source is merged into the branch's file (git merge-file), the pull requests before
# the patches. The result is files/<first 12 letters of the SHA-256>/<path>. A branch that has the change gets none.
#
# Only interface Lua can be replaced: the simulation loads none of it, so a game with players who have FAF's own files
# stays the same for all. The engine refuses other files too.
#
# It ends with 3 when a source could not be merged into a branch, which then has no replacement for that file, with
# everything else written. Another failure ends with 1.

# Engine addition: https://github.com/Draiget/scfa-re/issues/940
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaNetwork.cmake")
find_program(GIT git REQUIRED)

set(branches deploy/faf deploy/fafbeta deploy/fafdevelop develop)
set(allowed "^lua/(ui|keymap)/[^ ;]+$") # manifest.txt parts its columns with spaces

if(NOT FA)
  message(FATAL_ERROR "Say where FAF's Lua is: cmake -DFA=<clone of FAForever/fa> -P tools/fa-lua/Refresh.cmake")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT IN)
  set(IN "${root}/data/fa-lua")
endif()
if(NOT OUT)
  set(OUT "${IN}")
endif()
if(NOT REMOTE)
  set(REMOTE origin)
endif()
if(NOT DEFINED FETCH)
  set(FETCH ON)
endif()
foreach(folder IN ITEMS FA IN OUT)
  get_filename_component(${folder} "${${folder}}" ABSOLUTE)
endforeach()
string(RANDOM LENGTH 8 work)
set(work "${root}/tmp/fa-lua/refresh-${work}")

# Ends the script without leaving its files behind.
function(stop text)
  file(REMOVE_RECURSE "${work}")
  message(FATAL_ERROR "${text}")
endfunction()

# Sets <out> to what git prints about the clone.
function(ask_fa out)
  execute_process(COMMAND "${GIT}" -C "${FA}" ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE error
                  OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT status EQUAL 0)
    string(REPLACE ";" " " words "${ARGN}")
    stop("git ${words} failed:\n${error}")
  endif()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Writes FAF's file <path> at <ref> as <file>. There is no <file> when FAF has none there.
function(take ref path file)
  get_filename_component(folder "${file}" DIRECTORY)
  file(MAKE_DIRECTORY "${folder}")
  execute_process(COMMAND "${GIT}" -C "${FA}" show "${ref}:${path}" RESULT_VARIABLE status OUTPUT_FILE "${file}"
                  ERROR_QUIET)
  if(NOT status EQUAL 0)
    file(REMOVE "${file}")
  endif()
endfunction()

# Adds the source <label>, which makes <path> of <work>/<name>/old into that of <work>/<name>/new.
function(add_change label name path)
  if(NOT path MATCHES "${allowed}")
    stop("${label} changes ${path}: only interface Lua (lua/ui/, lua/keymap/) without a space in its name can ship")
  endif()
  set_property(GLOBAL APPEND PROPERTY PATHS "${path}")
  set_property(GLOBAL APPEND PROPERTY "CHANGES ${path}" "${label}|${name}")
endfunction()

# ---- What is to be merged ----

set(numbers "")
set(patches "")
file(STRINGS "${IN}/sources.txt" lines ENCODING UTF-8)
foreach(line IN LISTS lines)
  string(REGEX REPLACE "#.*" "" line "${line}")
  string(STRIP "${line}" line)
  if(line STREQUAL "" OR line IN_LIST WITHOUT)
    continue()
  endif()
  if(line MATCHES "^patch:([^ ]+)$")
    list(APPEND patches "${CMAKE_MATCH_1}")
  elseif(line MATCHES "^[0-9]+$")
    list(APPEND numbers "${line}")
  else()
    message(FATAL_ERROR "${IN}/sources.txt: '${line}' is neither a number nor patch:<name>")
  endif()
endforeach()

if(FETCH)
  set(wanted "")
  foreach(branch IN LISTS branches)
    list(APPEND wanted "+refs/heads/${branch}:refs/remotes/${REMOTE}/${branch}")
  endforeach()
  foreach(number IN LISTS numbers)
    list(APPEND wanted "+refs/pull/${number}/head:refs/fa-lua/pr/${number}")
  endforeach()
  ask_fa(text ${SCFA_GIT_SILENCE} fetch --quiet "${REMOTE}" ${wanted})
endif()

foreach(number IN LISTS numbers)
  set(head "refs/fa-lua/pr/${number}")
  ask_fa(base merge-base "${head}" "${REMOTE}/develop")
  ask_fa(paths diff --name-only --no-renames "${base}" "${head}")
  string(REPLACE "\n" ";" paths "${paths}")
  foreach(path IN LISTS paths)
    if(NOT path MATCHES "^changelog/") # its note for FAF's changelog
      add_change("FAForever/fa#${number}" "${number}" "${path}")
      take("${base}" "${path}" "${work}/${number}/old/${path}")
      take("${head}" "${path}" "${work}/${number}/new/${path}")
    endif()
  endforeach()
endforeach()

foreach(name IN LISTS patches)
  set(patch "${IN}/patches/${name}.patch")
  file(STRINGS "${patch}" base LIMIT_COUNT 1)
  if(NOT base MATCHES "^# base: *([0-9a-f]+) *$")
    stop("${patch}: the first line must be '# base: <commit of FAForever/fa>'")
  endif()
  set(base "${CMAKE_MATCH_1}")
  execute_process(COMMAND "${GIT}" -C "${FA}" cat-file -e "${base}^{commit}" RESULT_VARIABLE status ERROR_QUIET)
  if(NOT status EQUAL 0)
    ask_fa(text ${SCFA_GIT_SILENCE} fetch --quiet "${REMOTE}" "${base}")
  endif()
  file(STRINGS "${patch}" paths REGEX "^\\+\\+\\+ ")
  if(NOT paths)
    stop("${patch} changes no file")
  endif()
  foreach(path IN LISTS paths)
    string(REGEX REPLACE "^\\+\\+\\+ (b/)?" "" path "${path}")
    string(STRIP "${path}" path)
    if(path STREQUAL "/dev/null")
      stop("${patch} deletes a file, which no replacement can do")
    endif()
    add_change("local:${name}" "patch-${name}" "${path}")
    take("${base}" "${path}" "${work}/patch-${name}/old/${path}")
    if(NOT EXISTS "${work}/patch-${name}/old/${path}")
      stop("${patch}: ${path} isn't in FAForever/fa ${base}")
    endif()
  endforeach()
  file(COPY "${work}/patch-${name}/old/" DESTINATION "${work}/patch-${name}/new")
  # Git takes no path of a patch that is outside the folder it works in, and this one is inside our own checkout: it may
  # not look for that.
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env --unset=GIT_DIR "GIT_CEILING_DIRECTORIES=${work}/patch-${name}"
                          "${GIT}" -c core.autocrlf=false apply --whitespace=nowarn "${patch}"
                  WORKING_DIRECTORY "${work}/patch-${name}/new" RESULT_VARIABLE status ERROR_VARIABLE error)
  if(NOT status EQUAL 0)
    stop("${patch} doesn't apply to ${base}:\n${error}")
  endif()
endforeach()

# ---- The merge ----

# FAF merges a pull request as one commit, whose title ends with its number. A branch that has it needs it no more, and
# another merge could only clash with what FAF changed after it.
set(at "")
foreach(branch IN LISTS branches)
  list(APPEND at "${branch}|${REMOTE}/${branch}")
endforeach()
foreach(ref IN LISTS EXTRA_REF)
  list(APPEND at "${ref}|${ref}")
endforeach()
foreach(place IN LISTS at)
  string(REGEX MATCH "^(.+)\\|(.+)$" place "${place}")
  set(branch "${CMAKE_MATCH_1}")
  ask_fa(titles log --format=%s -n 3000 "${CMAKE_MATCH_2}")
  set("merged ${branch}" "")
  foreach(number IN LISTS numbers)
    string(FIND "${titles}" "(#${number})" found)
    if(NOT found EQUAL -1)
      list(APPEND "merged ${branch}" "FAForever/fa#${number}")
    endif()
  endforeach()
endforeach()

set(clashes 0)
set(made "") # "<path> <SHA-256 of FAF's file>"
get_property(paths GLOBAL PROPERTY PATHS)
list(SORT paths)
list(REMOVE_DUPLICATES paths)
foreach(path IN LISTS paths)
  get_property(changes GLOBAL PROPERTY "CHANGES ${path}")
  foreach(place IN LISTS at)
    string(REGEX MATCH "^(.+)\\|(.+)$" place "${place}")
    set(branch "${CMAKE_MATCH_1}")
    set(file "${work}/merged")
    take("${CMAKE_MATCH_2}" "${path}" "${file}")
    if(NOT EXISTS "${file}")
      message("  ${branch}: no ${path}, nothing to replace")
      continue()
    endif()
    file(SHA256 "${file}" theirs)
    set(have "${theirs}")
    set(applied "")
    foreach(change IN LISTS changes)
      string(REGEX MATCH "^(.+)\\|(.+)$" change "${change}")
      set(label "${CMAKE_MATCH_1}")
      set(old "${work}/${CMAKE_MATCH_2}/old/${path}")
      set(new "${work}/${CMAKE_MATCH_2}/new/${path}")
      if(label IN_LIST "merged ${branch}")
        continue()
      endif()
      if(NOT EXISTS "${new}")
        stop("${label} deletes ${path}, which no replacement can do")
      endif()
      if(NOT EXISTS "${old}")
        file(TOUCH "${old}")
      endif()
      execute_process(COMMAND "${GIT}" merge-file -q "${file}" "${old}" "${new}" RESULT_VARIABLE status ERROR_QUIET)
      if(NOT status EQUAL 0)
        message("  CONFLICT ${branch}: ${label} on ${path}; no replacement for this branch")
        math(EXPR clashes "${clashes} + 1")
        set(applied "")
        break()
      endif()
      file(SHA256 "${file}" now)
      if(NOT now STREQUAL have)
        list(APPEND applied "${label}")
      endif()
      set(have "${now}")
    endforeach()
    if(NOT applied)
      continue()
    endif()
    set(key "${path} ${theirs}")
    if(NOT key IN_LIST made)
      list(APPEND made "${key}")
      file(MAKE_DIRECTORY "${work}/made")
      file(RENAME "${file}" "${work}/made/${theirs}")
      set("sources ${key}" "${applied}")
      set("branches ${key}" "")
    endif()
    list(APPEND "branches ${key}" "${branch}")
  endforeach()
endforeach()

# ---- What it gave ----

set(manifest "# Written by tools/fa-lua/Refresh.cmake; don't edit by hand.
# <SHA-256 of FAF's file> <game path> <replacement in this archive> <pull requests and local patches> <FAF branches>
")
file(REMOVE_RECURSE "${OUT}/files")
list(SORT made)
foreach(key IN LISTS made)
  string(REGEX MATCH "^(.+) (.+)$" place "${key}")
  set(path "${CMAKE_MATCH_1}")
  set(theirs "${CMAKE_MATCH_2}")
  string(SUBSTRING "${theirs}" 0 12 short)
  set(entry "files/${short}/${path}")
  get_filename_component(folder "${OUT}/${entry}" DIRECTORY)
  file(MAKE_DIRECTORY "${folder}")
  file(COPY_FILE "${work}/made/${theirs}" "${OUT}/${entry}")
  list(JOIN "sources ${key}" "," sources)
  list(JOIN "branches ${key}" "," of)
  string(APPEND manifest "${theirs} /${path} ${entry} ${sources} ${of}\n")
endforeach()
file(CONFIGURE OUTPUT "${OUT}/manifest.txt" CONTENT "${manifest}" @ONLY NEWLINE_STYLE LF)
file(REMOVE_RECURSE "${work}")

list(LENGTH made made)
list(LENGTH paths paths)
list(LENGTH numbers numbers)
list(LENGTH patches patches)
message("${made} replacements for ${paths} files from ${numbers} pull requests and ${patches} local patches")
if(clashes)
  cmake_language(EXIT 3)
endif()
