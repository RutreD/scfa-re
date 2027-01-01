# Looks whether the files of a release are right, and writes the list and the notes that go with them. The release's
# workflow, `scfa package` and people run the same lines, from the root:
#
#   cmake -P tools/release/Release.cmake version <tag> <package or program>...
#     The game's program in each reports the release <tag> as its version, and nothing else (check/ProgramVersion.h).
#   cmake -P tools/release/Release.cmake embedded-data <package or program>...
#     The programs for Windows carry this commit's data/scfa and the textures of the interface (check/EmbeddedData.h),
#     and no package has them loose beside the exe, where only a development build looks.
#   cmake -P tools/release/Release.cmake glibc report|weaken <file>...
#     Nothing for Linux needs a newer glibc than the oldest that players have (check/GlibcVersions.h), the row LINUX
#     oldest-glibc of cmake/settings/tools.cmake. `weaken` first makes the needs of a file weak, in the file.
#   cmake -P tools/release/Release.cmake parity-gate <report.json>
#     Whether the replay checks allow a release (check/ParityGate.h): it prints a line and ends with 0 or, for no, with 3.
#   cmake -P tools/release/Release.cmake unproved <package>...
#     None of them is one that nobody has played the recorded games with (cmake/settings/released.cmake).
#   TAG=... SHA=... [PARITY_RUN=...] [CHANNEL=faf-develop] cmake -P tools/release/Release.cmake manifest <release.json>
#     Writes the list (check/Manifest.h) from SHA256SUMS.txt beside it and from report/report.json, when that is there.
#   TAG=... SHA=... PREVIOUS=... [RELEASE=true] [NOTE=...] [PARITY_RUN=... PARITY_URL=...] [MACOS_NOTARIZED=true]
#     cmake -P tools/release/Release.cmake notes <folder of the packages> <notes.md> <player-notes.md>
#     Writes the page of a nightly or a release and the short notes for players (check/ReleaseNotes.h).
#   cmake -P tools/release/Release.cmake faf-draft [sha=<commit>] [tag=<tag>] [previous=<tag>] [out=<file>]
#     [print] [force]
#     Drafts the notes for FAF (check/FafNotes.h) into tools/release/faf/<tag>.md, or prints them. Without the words: up
#     to origin/master, as this month's next release, since the last release that went to FAF. `force` replaces the file.
#   cmake -P tools/release/Release.cmake faf-notes tag=<tag> in=<file> out=<faf-notes.json> [markdown=<file>]
#     [page=<url>]
#     Checks such a file, once a person has cut it down, and writes from it what FAF's changelog takes.
#
# Paths go by the folder in which it is started. It needs CMake, Ninja and a C++ compiler, and unpacks with CMake.
# The notes also need Git and, to know which releases went to FAF, GitHub's gh.

# Engine addition: https://github.com/Draiget/scfa-re/issues/942
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaTools.cmake")

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(BUILD "${ROOT}/build/release-tool")

# The programs that a player starts, by the names that they have in the packages, and those with the engine's data.
set(GAMES main_x64.exe main.exe ForgedAlliance scfa_client libscfa_client.so)
set(WINDOWS_GAMES main_x64.exe main.exe)
set(WITH_DATA ${WINDOWS_GAMES} server_x64.exe)

# The words after this script's name.
set(words "")
set(own FALSE)
math(EXPR last "${CMAKE_ARGC} - 1")
foreach(at RANGE ${last})
  if(own)
    list(APPEND words "${CMAKE_ARGV${at}}")
  elseif("${CMAKE_ARGV${at}}" MATCHES "(^|[/\\])Release\\.cmake$")
    set(own TRUE)
  endif()
endforeach()
list(POP_FRONT words check)
set(needed 1)
if("${check}" MATCHES "^(version|glibc)$")
  set(needed 2)
elseif("${check}" MATCHES "^(notes|faf-notes)$")
  set(needed 3)
elseif("${check}" STREQUAL "faf-draft")
  set(needed 0)
elseif(NOT "${check}" MATCHES "^(embedded-data|parity-gate|unproved|manifest)$")
  message(FATAL_ERROR "There is no check '${check}'. This file's first lines list them.")
endif()
list(LENGTH words count)
if(count LESS needed)
  message(FATAL_ERROR "'${check}' needs ${needed} words or more, and got ${count}. This file's first lines list them.")
endif()

scfa_small_tool(program scfa_release_check tools/release/check "${BUILD}")
set(wrong FALSE)

# Starts the program and notes what it refuses.
function(look)
  execute_process(COMMAND "${program}" ${ARGN} RESULT_VARIABLE status)
  if(NOT status EQUAL 0)
    set(wrong TRUE PARENT_SCOPE)
  endif()
endfunction()

macro(refuse text)
  set(wrong TRUE)
  if("$ENV{GITHUB_ACTIONS}" STREQUAL "")
    message("FAILED ${text}")
  else()
    message("::error::${text}")
  endif()
endmacro()

# Unpacks <archive> into the empty folder <folder>: all of it, or the files named after them.
function(unpack archive folder)
  file(REMOVE_RECURSE "${folder}")
  file(MAKE_DIRECTORY "${folder}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${archive}" -- ${ARGN} WORKING_DIRECTORY "${folder}"
    RESULT_VARIABLE status OUTPUT_VARIABLE said ERROR_VARIABLE said)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${archive} was not unpacked (${status}): ${said}")
  endif()
endfunction()

# Sets <names> to what the package <file> holds, and <found> to the files among it with one of the names after them.
function(look_into names found file)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${file}" OUTPUT_VARIABLE list ERROR_VARIABLE said
    RESULT_VARIABLE status OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${file} cannot be read (${status}): ${said}")
  endif()
  string(REPLACE "\n" ";" list "${list}")
  set(programs "")
  foreach(entry IN LISTS list)
    string(REGEX REPLACE "^.*/" "" name "${entry}") # "" for a folder
    if(name IN_LIST ARGN)
      list(APPEND programs "${entry}")
    endif()
  endforeach()
  set(${names} "${list}" PARENT_SCOPE)
  set(${found} "${programs}" PARENT_SCOPE)
endfunction()

# Sets <out> to what `git <the words after it>` answers.
function(ask_git out)
  execute_process(COMMAND git ${ARGN} WORKING_DIRECTORY "${ROOT}" OUTPUT_VARIABLE answer OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
  set(${out} "${answer}" PARENT_SCOPE)
endfunction()

# Sets <out> to the releases that <commit> has behind it, without the nightlies, the newest first. One made beside
# master counts too: only its changelog is not behind <commit>, so the commit before the tag's is.
function(releases_before out commit)
  ask_git(merged tag --merged "${commit}")
  string(REPLACE "\n" ";" merged "${merged}")
  ask_git(tags tag --sort=-creatordate)
  string(REPLACE "\n" ";" tags "${tags}")
  list(FILTER tags INCLUDE REGEX "^[0-9][0-9][0-9][0-9]\\.[0-9][0-9]\\.[0-9][0-9][0-9]+$")
  set(before "")
  foreach(tag IN LISTS tags)
    if(NOT tag IN_LIST merged)
      execute_process(COMMAND git merge-base --is-ancestor "${tag}~1" "${commit}" WORKING_DIRECTORY "${ROOT}"
        RESULT_VARIABLE beside ERROR_QUIET)
      execute_process(COMMAND git merge-base --is-ancestor "${commit}" "${tag}" WORKING_DIRECTORY "${ROOT}"
        RESULT_VARIABLE later ERROR_QUIET)
      if(NOT beside EQUAL 0 OR later EQUAL 0)
        continue()
      endif()
    endif()
    list(APPEND before "${tag}")
  endforeach()
  set(${out} "${before}" PARENT_SCOPE)
endfunction()

# Has Git write the commits since <previous>, or all when that is empty, up to <commit> into <file>, oldest first, for
# ReadLog of check/Notes.h. A file, as CMake keeps no zero in a variable and may take the text for another encoding.
function(read_log file previous commit)
  set(range "${commit}")
  if(NOT previous STREQUAL "")
    set(range "${previous}..${commit}")
  endif()
  execute_process(COMMAND git log --no-merges --reverse --encoding=UTF-8 "--format=%x00%h%x01%s%x01%B%x01" ${ARGN}
    "${range}" -- WORKING_DIRECTORY "${ROOT}" OUTPUT_FILE "${file}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(PACKAGE "\\.(zip|apk|tar\\.gz)$")
set(unpacked "${BUILD}/unpacked")

if(check STREQUAL "version")
  list(POP_FRONT words tag)
  foreach(file IN LISTS words)
    get_filename_component(file "${file}" ABSOLUTE)
    get_filename_component(shown "${file}" NAME)
    if(NOT file MATCHES "${PACKAGE}")
      look(version "tag=${tag}" "name=${shown}: ${shown}" "program=${file}")
      continue()
    endif()
    look_into(names games "${file}" ${GAMES})
    set(count 0)
    if(games)
      unpack("${file}" "${unpacked}" ${games})
    endif()
    foreach(game IN LISTS games)
      file(READ "${unpacked}/${game}" first LIMIT 2 HEX)
      if(first STREQUAL "2321") # "#!": the Mac app starts with a script, ForgedAlliance
        continue()
      endif()
      math(EXPR count "${count} + 1")
      look(version "tag=${tag}" "name=${shown}: ${game}" "program=${unpacked}/${game}")
    endforeach()
    if(count EQUAL 0) # so that one with another name is not passed over
      list(JOIN GAMES ", " games)
      refuse("${shown} has no game program (${games})")
    endif()
  endforeach()

elseif(check STREQUAL "embedded-data")
  # Looks at the program <file>, which goes by the name <shown>.
  macro(look_at_data file shown)
    execute_process(COMMAND "${program}" resource "program=${file}" "name=${shown}" "out=${BUILD}/scfa.tar.zst"
      RESULT_VARIABLE status)
    if(status EQUAL 0)
      unpack("${BUILD}/scfa.tar.zst" "${BUILD}/archive")
      unpack("${BUILD}/archive/scfa.nx2" "${BUILD}/carried")
      look(data "carried=${BUILD}/carried" "data=${ROOT}/data/scfa" "name=${shown}")
    else()
      set(wrong TRUE)
    endif()
  endmacro()

  foreach(file IN LISTS words)
    get_filename_component(file "${file}" ABSOLUTE)
    get_filename_component(shown "${file}" NAME)
    if(NOT file MATCHES "${PACKAGE}")
      look_at_data("${file}" "${shown}")
      continue()
    endif()
    look_into(names programs "${file}" ${WITH_DATA})
    set(loose ${names})
    list(FILTER loose INCLUDE REGEX "^(\\./)?(scfa/|scfa-ui\\.nx2)")
    if(loose)
      list(TRANSFORM loose REPLACE "^(\\./)?(scfa/|scfa-ui\\.nx2).*" "\\2")
      list(REMOVE_DUPLICATES loose)
      list(JOIN loose ", " loose)
      refuse("${shown}: carries ${loose} next to the exe")
    endif()
    set(games ${programs})
    list(FILTER games EXCLUDE REGEX "server_x64\\.exe$")
    if(NOT games)
      list(JOIN WINDOWS_GAMES " or " games)
      refuse("${shown}: has no ${games}")
    endif()
    if(programs)
      unpack("${file}" "${unpacked}" ${programs})
    endif()
    foreach(one IN LISTS programs)
      look_at_data("${unpacked}/${one}" "${shown}: ${one}")
    endforeach()
  endforeach()

elseif(check STREQUAL "glibc")
  list(POP_FRONT words how)
  if(NOT how MATCHES "^(report|weaken)$")
    message(FATAL_ERROR "glibc report or glibc weaken, not '${how}'")
  endif()
  scfa_tool_of(newest LINUX oldest-glibc RELEASE)
  list(TRANSFORM words PREPEND "file=")
  look(glibc "how=${how}" "newest=${newest}" ${words})

elseif(check STREQUAL "parity-gate")
  execute_process(COMMAND "${program}" parity-gate "report=${words}" RESULT_VARIABLE status)
  if(status EQUAL 3)
    cmake_language(EXIT 3)
  elseif(NOT status EQUAL 0)
    set(wrong TRUE)
  endif()

elseif(check STREQUAL "unproved")
  list(TRANSFORM words PREPEND "file=")
  look(unproved ${words})

elseif(check STREQUAL "manifest")
  get_filename_component(folder "${words}" DIRECTORY)
  if(folder STREQUAL "")
    set(folder ".")
  endif()
  set(report "")
  if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/report/report.json") # the folder in which this was started
    set(report "report/report.json")
  endif()
  string(STRIP "$ENV{CHANNEL}" mark)
  string(TIMESTAMP now "%Y-%m-%dT%H:%M:%SZ" UTC)
  look(manifest "out=${words}" "sums=${folder}/SHA256SUMS.txt" "root=${ROOT}" "report=${report}" "written=${now}"
    "tag=$ENV{TAG}" "commit=$ENV{SHA}" "run=$ENV{PARITY_RUN}" "mark=${mark}")

elseif(check STREQUAL "notes")
  list(GET words 0 packages)
  list(GET words 1 out)
  list(GET words 2 players)
  set(report "")
  if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/report/report.json")
    set(report "report/report.json")
  endif()
  # A release says what changed since the release before it, a nightly since the nightly or release before it.
  set(since "$ENV{PREVIOUS}")
  if("$ENV{RELEASE}" STREQUAL "true" OR since STREQUAL "")
    releases_before(releases "$ENV{SHA}")
    if(releases)
      list(GET releases 0 since)
    endif()
  endif()
  read_log("${BUILD}/log" "$ENV{PREVIOUS}" "$ENV{SHA}")
  read_log("${BUILD}/changes" "${since}" "$ENV{SHA}")
  look(notes "packages=${packages}" "out=${out}" "players=${players}" "report=${report}" "root=${ROOT}" "since=${since}"
    "tag=$ENV{TAG}" "commit=$ENV{SHA}" "log=${BUILD}/log" "changes=${BUILD}/changes")

elseif(check STREQUAL "faf-draft")
  set(sha origin/master)
  set(tag "")
  set(previous "")
  set(out "")
  set(print FALSE)
  set(force FALSE)
  foreach(word IN LISTS words)
    if(word MATCHES "^(print|force)$")
      set(${word} TRUE)
    elseif(word MATCHES "^(sha|tag|previous|out)=(.+)$")
      set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    else()
      message(FATAL_ERROR "faf-draft has no word '${word}'. This file's first lines list them.")
    endif()
  endforeach()
  ask_git(commit rev-parse --verify "${sha}^{commit}")
  if(tag STREQUAL "") # releases and nightlies share the numbers of a month, as in the job `plan` of the workflow
    string(TIMESTAMP month "%Y.%m" UTC)
    ask_git(tags tag --list "${month}.*")
    set(newest 0)
    string(REPLACE "\n" ";" tags "${tags}")
    foreach(name IN LISTS tags)
      if(name MATCHES "^[0-9]+\\.[0-9]+\\.([0-9]+)(-nightly)?$" AND CMAKE_MATCH_1 GREATER newest)
        set(newest "${CMAKE_MATCH_1}")
      endif()
    endforeach()
    math(EXPR number "${newest} + 1001")
    string(REGEX REPLACE "^1(...)$" "\\1" number "${number}")
    set(tag "${month}.${number}")
  endif()
  if(previous STREQUAL "")
    releases_before(releases "${commit}")
    foreach(release IN LISTS releases)
      # One without a file of its own went to FAF with a draft that nobody cut down: GitHub has its notes then.
      execute_process(COMMAND git cat-file -e "${commit}:tools/release/faf/${release}.md" WORKING_DIRECTORY "${ROOT}"
        RESULT_VARIABLE status ERROR_QUIET)
      set(files "")
      if(NOT status EQUAL 0)
        execute_process(COMMAND gh release view "${release}" -R Draiget/scfa-re --json assets --jq ".assets[].name"
          RESULT_VARIABLE status OUTPUT_VARIABLE files ERROR_QUIET TIMEOUT 60)
      endif()
      if(status EQUAL 0 AND (files STREQUAL "" OR "\n${files}\n" MATCHES "\nfaf-notes\\.json\n"))
        set(previous "${release}")
        break()
      endif()
    endforeach()
    if(previous STREQUAL "" AND releases)
      list(GET releases 0 previous)
    endif()
  endif()
  if(NOT print)
    if(out STREQUAL "")
      set(out "${ROOT}/tools/release/faf/${tag}.md")
    endif()
    get_filename_component(out "${out}" ABSOLUTE)
    if(EXISTS "${out}" AND NOT force)
      message(FATAL_ERROR "${out} exists: read it, or add the word force to draft it again")
    endif()
    get_filename_component(folder "${out}" DIRECTORY)
    file(MAKE_DIRECTORY "${folder}")
  endif()
  read_log("${BUILD}/log" "${previous}" "${commit}" --name-only)
  look(faf-draft "tag=${tag}" "previous=${previous}" "out=${out}" "log=${BUILD}/log")

elseif(check STREQUAL "faf-notes")
  look(faf-notes ${words})
endif()

file(REMOVE_RECURSE "${unpacked}" "${BUILD}/archive" "${BUILD}/carried" "${BUILD}/scfa.tar.zst"
  "${BUILD}/log" "${BUILD}/changes")
if(wrong)
  message(FATAL_ERROR "${check}: not right, see above")
endif()
