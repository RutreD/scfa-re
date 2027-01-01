# What the commands need to know about the change in this checkout: every commit that upstream's master does not have,
# and the files not committed yet. They only read git.

include_guard()

include("${SCFA_ROOT}/cmake/ScfaNetwork.cmake")
include("${SCFA_ROOT}/cmake/launch/workflows.cmake")

if(NOT DEFINED SCFA_UPSTREAM) # tests/launch/with.cmake has a small one of its own
  set(SCFA_UPSTREAM https://github.com/Draiget/scfa-re.git)
endif()

# Runs git; sets <status> and <text>, all that it said, or with SCFA_GIT_STDOUT_ONLY only what it printed.
function(scfa_ask_git status text)
  set(errors said)
  if(SCFA_GIT_STDOUT_ONLY)
    set(errors complained)
  endif()
  execute_process(COMMAND git ${SCFA_GIT_SILENCE} ${ARGN} WORKING_DIRECTORY "${SCFA_ROOT}" RESULT_VARIABLE result
    OUTPUT_VARIABLE said ERROR_VARIABLE ${errors} OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE)
  set(${status} "${result}" PARENT_SCOPE)
  set(${text} "${said}" PARENT_SCOPE)
endfunction()

# Sets <out> to the output of `git <arguments>`; ends the script when git fails, with <hint>.
function(scfa_git out hint)
  # A file's name as it is, not quoted.
  execute_process(COMMAND git -c core.quotePath=off ${ARGN} WORKING_DIRECTORY "${SCFA_ROOT}"
    RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE error OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT status EQUAL 0)
    message("${error}")
    scfa_failed("${status}" "${hint}" git ${ARGN})
  endif()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Sets <out> to the files that git names in <text>, one to a line, each as scfa_pack makes it: a name can have every
# letter that ends a word of a list. git puts one with a quote, a backslash or a line break in quotes.
function(scfa_git_names out text)
  scfa_pack(lines "${text}")
  string(REPLACE "\n" ";" lines "${lines}")
  set(names "")
  foreach(name IN LISTS lines)
    if(name MATCHES "^\"(.*)\"$")
      scfa_unpack(name "${CMAKE_MATCH_1}")
      string(REPLACE "\\\\" "${SCFA_BACKSLASH}" name "${name}")
      string(REPLACE "\\\"" "\"" name "${name}")
      string(REPLACE "\\n" "\n" name "${name}")
      string(REPLACE "\\t" "\t" name "${name}")
      string(REPLACE "\\r" "\r" name "${name}")
      scfa_pack(name "${name}")
    endif()
    if(NOT name STREQUAL SCFA_EMPTY)
      list(APPEND names "${name}")
    endif()
  endforeach()
  set(${out} "${names}" PARENT_SCOPE)
endfunction()

# Sets <out> to the name of upstream's master here: that of https://github.com/Draiget/scfa-re, which in a fork's
# checkout is not `origin`. In the folder that cmake/launch/with.cmake made it is the one its pull requests went on.
function(scfa_upstream_master out)
  scfa_ask_git(status text rev-parse --verify --quiet refs/worktree/scfa-master)
  if(status EQUAL 0)
    set(${out} refs/worktree/scfa-master PARENT_SCOPE)
    return()
  endif()
  scfa_git(remotes "" remote --verbose)
  set(remote origin)
  if("\n${remotes}" MATCHES "\n([^\t\n]+)\t[^\n]*[/:]Draiget/scfa-re(\\.git)?/? \\(fetch\\)")
    set(remote "${CMAKE_MATCH_1}")
  endif()
  set(${out} "${remote}/master" PARENT_SCOPE)
endfunction()

# Sets <out> to the commit the change starts from: where it left upstream's master. `check --plan --base` names another
# one in SCFA_CHANGE_BASE_GIVEN (cmake/launch/plan.cmake).
function(scfa_change_base out)
  if(NOT "${SCFA_CHANGE_BASE_GIVEN}" STREQUAL "")
    set(${out} "${SCFA_CHANGE_BASE_GIVEN}" PARENT_SCOPE)
    return()
  endif()
  scfa_upstream_master(master)
  string(REPLACE "/" " " fetch "${master}")
  scfa_git(base "Upstream's master is not in this checkout: git fetch ${fetch}" merge-base "${master}" HEAD)
  set(${out} "${base}" PARENT_SCOPE)
endfunction()

# Sets <out> to a commit that also holds what is not committed yet, for a tool that compares commits: HEAD when that is
# nothing. git makes it without a change to a file, to the index or to the stash.
function(scfa_change_head out)
  set(head "")
  if(NOT SCFA_DRY_RUN)
    scfa_git(head "" -c user.name=scfa-re -c user.email=scfa-re@localhost stash create)
  endif()
  if(head STREQUAL "")
    set(head HEAD)
  endif()
  set(${out} "${head}" PARENT_SCOPE)
endfunction()

# Sets <out> to ON when git can tell here what changed: not in a copy without git's files or without upstream's master.
function(scfa_change_is_known out)
  set(${out} OFF PARENT_SCOPE)
  execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${SCFA_ROOT}"
    RESULT_VARIABLE status OUTPUT_QUIET ERROR_QUIET)
  if(status EQUAL 0)
    scfa_upstream_master(master)
    execute_process(COMMAND git merge-base "${master}" HEAD WORKING_DIRECTORY "${SCFA_ROOT}"
      RESULT_VARIABLE status OUTPUT_QUIET ERROR_QUIET)
    if(status EQUAL 0)
      set(${out} ON PARENT_SCOPE)
    endif()
  endif()
endfunction()

# Sets <out> to the names of the files that git does not know yet, as scfa_git_names has them. <ARGN> are git's pathspecs that limit them. Left out
# are Finder's own file, which it leaves in the folders it shows, and the crash or freeze report of a game that `play` started.
function(scfa_new_files out)
  scfa_git(names "" ls-files --others --exclude-standard --exclude=.DS_Store --exclude=/scfa_crash_* --exclude=/scfa_freeze_* -- ${ARGN})
  scfa_git_names(names "${names}")
  set(${out} "${names}" PARENT_SCOPE)
endfunction()

# Sets <out> to the names of the files, as scfa_git_names has them, that differ from upstream's master where the change left it, committed or not,
# new ones included. <ARGN> are git's pathspecs that limit them; without any it is every file. With a commit in
# SCFA_CHANGE_HEAD_GIVEN the change ends there and not at the files as they are now. SCFA_CHANGE_CACHE keeps each
# answer for the rest of the script, for a command that changes no file between two questions.
function(scfa_changed_files out)
  string(SHA1 key "${ARGN}")
  if(SCFA_CHANGE_CACHE)
    get_property(known GLOBAL PROPERTY "SCFA_CHANGED_FILES_${key}" SET)
    if(known)
      get_property(kept GLOBAL PROPERTY "SCFA_CHANGED_FILES_${key}")
      set(${out} "${kept}" PARENT_SCOPE)
      return()
    endif()
  endif()
  scfa_change_base(base)
  # Both names of a moved file.
  if(NOT "${SCFA_CHANGE_HEAD_GIVEN}" STREQUAL "")
    scfa_git(names "" diff --name-only --no-renames "${base}" "${SCFA_CHANGE_HEAD_GIVEN}" -- ${ARGN})
    scfa_git_names(names "${names}")
  else()
    scfa_git(names "" diff --name-only --no-renames "${base}" -- ${ARGN})
    scfa_git_names(names "${names}")
    scfa_new_files(new ${ARGN})
    set(names "${names};${new}")
  endif()
  list(REMOVE_ITEM names "")
  if(SCFA_CHANGE_CACHE)
    set_property(GLOBAL PROPERTY "SCFA_CHANGED_FILES_${key}" "${names}")
  endif()
  set(${out} "${names}" PARENT_SCOPE)
endfunction()

# Sets <out> to a changed file that belongs to code that a build or a test reads, "" without one. Tests are built from
# the C++ files of tools/ too. cmake/launch is these commands, no part of a build.
function(scfa_changed_code out)
  scfa_changed_files(changed src tests dependencies cmake ":!cmake/launch" CMakeLists.txt
    CMakePresets.json tools/*.cpp tools/*.c tools/*.h tools/*CMakeLists.txt)
  list(POP_FRONT changed file)
  set(${out} "${file}" PARENT_SCOPE)
endfunction()

# Sets <out> to a changed file that starts .github/workflows/<workflow>.yml, "" when none does. It reads the workflow's
# first list of `paths`, so that nothing here repeats it, with GitHub's patterns; without that list every file does.
# https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#filter-pattern-cheat-sheet
function(scfa_changed_for_workflow out workflow)
  scfa_changed_files(changed)
  scfa_read_workflow(text "${workflow}")
  string(REPLACE ";" " " text "${text}")
  if(NOT text MATCHES "\n +paths:[^\n]*((\n[ \n]*(-|#)[^\n]*)+)")
    list(POP_FRONT changed file)
    set(${out} "${file}" PARENT_SCOPE)
    return()
  endif()
  string(REGEX MATCHALL "\n *- [^\n]+" lines "${CMAKE_MATCH_1}")
  set(patterns "")
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "^\n *- +| +#.*$| +$" "" pattern "${line}")
    string(REGEX REPLACE "^[\"'](.*)[\"']$" "\\1" pattern "${pattern}")
    string(REGEX REPLACE "([][.+^$()|\\\\])" "\\\\\\1" pattern "${pattern}")
    # The placeholder keeps the `*` of a finished ** from being read again.
    string(REPLACE "**/" "<any>" pattern "${pattern}")
    string(REPLACE "**" ".<star>" pattern "${pattern}")
    string(REPLACE "*" "[^/]<star>" pattern "${pattern}")
    string(REPLACE "<any>" "(.*/)?" pattern "${pattern}")
    string(REPLACE "<star>" "*" pattern "${pattern}")
    list(APPEND patterns "${pattern}")
  endforeach()
  set(${out} "" PARENT_SCOPE)
  foreach(file IN LISTS changed)
    set(starts OFF)
    foreach(pattern IN LISTS patterns) # the last that fits decides
      if(pattern MATCHES "^!(.*)")
        if(file MATCHES "^${CMAKE_MATCH_1}$")
          set(starts OFF)
        endif()
      elseif(file MATCHES "^${pattern}$")
        set(starts ON)
      endif()
    endforeach()
    if(starts)
      set(${out} "${file}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
endfunction()

# Sets <out> to a changed file that belongs to the simulation, "" without one. The folders are the ones that
# .github/scripts/pr-sim-impact.js asks replays of a pull request for.
function(scfa_changed_simulation out)
  file(READ "${SCFA_ROOT}/.github/scripts/pr-sim-impact.js" text)
  string(REPLACE ";" "" text "${text}")
  if(NOT text MATCHES "\nconst SIM_PATHS = \\[([^]]*)\\]")
    message(FATAL_ERROR ".github/scripts/pr-sim-impact.js has no list SIM_PATHS.")
  endif()
  string(REGEX MATCHALL "/\\^[^\n]*/," patterns "${CMAKE_MATCH_1}")
  set(${out} "" PARENT_SCOPE)
  scfa_changed_files(changed)
  foreach(file IN LISTS changed)
    foreach(pattern IN LISTS patterns)
      string(REGEX REPLACE "^/|/,$" "" pattern "${pattern}")
      string(REPLACE "\\/" "/" pattern "${pattern}")
      if(file MATCHES "${pattern}")
        set(${out} "${file}" PARENT_SCOPE)
        return()
      endif()
    endforeach()
  endforeach()
endfunction()

# Sets <out> to a changed file that gives a pull request the <label>, "" without one, by the patterns in
# .github/scripts/pr-labels.js.
function(scfa_changed_for_label out label)
  file(READ "${SCFA_ROOT}/.github/scripts/pr-labels.js" text)
  string(REPLACE ";" "" text "${text}")
  if(NOT text MATCHES "'${label}': \\[(/\\^[^\n]*)\\],")
    message(FATAL_ERROR ".github/scripts/pr-labels.js has no patterns for the label ${label}.")
  endif()
  string(REGEX MATCHALL "/\\^[^ ,]*/i?" patterns "${CMAKE_MATCH_1}")
  set(${out} "" PARENT_SCOPE)
  scfa_changed_files(changed)
  foreach(file IN LISTS changed)
    foreach(pattern IN LISTS patterns)
      set(name "${file}")
      if(pattern MATCHES "/i$") # large and small letters alike
        string(TOLOWER "${pattern}" pattern)
        string(TOLOWER "${name}" name)
      endif()
      string(REGEX REPLACE "^/|/i?$" "" pattern "${pattern}")
      string(REPLACE "\\/" "/" pattern "${pattern}")
      if(name MATCHES "${pattern}")
        set(${out} "${file}" PARENT_SCOPE)
        return()
      endif()
    endforeach()
  endforeach()
endfunction()

# Sets <out> to a changed file for which `check` plays the recorded games: one of the simulation, of the network or of
# the replays, "" without one. The last two are the labels `area: net` and `area: replay`; a pull request that changes
# only those doesn't have to list games.
function(scfa_changed_for_replays out)
  scfa_changed_simulation(file)
  if("${file}" STREQUAL "")
    scfa_changed_for_label(file "area: net")
  endif()
  if("${file}" STREQUAL "")
    scfa_changed_for_label(file "area: replay")
  endif()
  set(${out} "${file}" PARENT_SCOPE)
endfunction()

# Sets <out> to a changed file for which those games must be the extended set, "" without one: CONTRIBUTING.md, "Sim
# parity", asks for it after a change to pathfinding, formations, x87 math, what the AI calls, or the simulation's
# threads. All shared math counts as x87 math, whose rounding it has to match, and as threads the files that name the
# worker pool.
function(scfa_changed_for_extended_replays out)
  set(${out} "" PARENT_SCOPE)
  scfa_changed_files(changed src)
  foreach(file IN LISTS changed)
    set(threads "")
    if(NOT "${SCFA_CHANGE_HEAD_GIVEN}" STREQUAL "") # the file as that commit has it
      scfa_unpack(name "${file}")
      execute_process(COMMAND git show "${SCFA_CHANGE_HEAD_GIVEN}:${name}" WORKING_DIRECTORY "${SCFA_ROOT}"
        OUTPUT_VARIABLE text ERROR_QUIET)
      string(REGEX MATCH "SimWorkerPool|SimThreadRole" threads "${text}")
    elseif(EXISTS "${SCFA_ROOT}/${file}")
      file(STRINGS "${SCFA_ROOT}/${file}" threads REGEX "SimWorkerPool|SimThreadRole" LIMIT_COUNT 1)
    endif()
    if(threads OR file MATCHES "^src/(moho/(ai|path)|legacy/math)/|Formation|X87|x87|SimWorkerPool|SimThreadRole")
      set(${out} "${file}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
endfunction()

# Sets <out> to the function, with its arguments, that finds a changed file for which the part <part> of `check` runs:
# a part that plays the recorded games runs after a change to what they show, every other one after a change that
# starts its workflow. Here and not with `check`, because the plan of `build` and `test` asks it too.
function(scfa_check_finder out part)
  file(READ "${SCFA_ROOT}/cmake/launch/checks/${part}.cmake" text)
  if(text MATCHES "scfa_check_games")
    set(${out} scfa_changed_for_replays PARENT_SCOPE)
  else()
    set(${out} scfa_changed_for_workflow "${part}" PARENT_SCOPE)
  endif()
endfunction()

# Sets <out> to why something must run, "" when the change does not ask for it. <finder>, one of the functions above or
# one like them, is called with the other arguments after its first.
function(scfa_reason out finder)
  scfa_change_is_known(known)
  if(known)
    cmake_language(CALL "${finder}" reason ${ARGN})
    if(reason)
      scfa_unpack(reason "${reason}")
      string(APPEND reason " changed")
    endif()
  else()
    set(reason "git does not say here what changed")
  endif()
  set(${out} "${reason}" PARENT_SCOPE)
endfunction()

# Sets <out> to ON when the change asks for <part>, which the other arguments decide as in scfa_reason. One line says
# why it runs, or why it does not.
function(scfa_asks_for part out)
  scfa_reason(because ${ARGN})
  if(because)
    scfa_print("${part}: runs, because ${because}")
    set(${out} ON PARENT_SCOPE)
  else()
    scfa_print("${part}: skipped, no file that it is about changed")
    set(${out} OFF PARENT_SCOPE)
  endif()
endfunction()
