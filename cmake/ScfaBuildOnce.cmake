# Steps of a build that take minutes and give the same files in every checkout and in every mode. The first build folder
# makes them; the others copy them from the cache that the checkouts of a user share:
# https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCache.cmake
#
#   scfa_build_once(<target>
#     NAME <name>                 of the entry in the cache, built/<name>-<digest>
#     TITLE <text>                what it makes, for the build's output
#     FOLDER <folder>             for this step alone; the files come into result/ there
#     FILES <file>...             those of them that the rest of the build uses, as named in result/
#     COMMAND <program> <arg>...  makes them; COMMAND can be repeated. All run in an empty folder. <WORK> in an argument
#                                 is that folder, <RESULT> the one for the files, <JOBS> how many jobs may run at once
#     ENVIRONMENT <name=value>... all variables that the programs get, not on Windows. Without it they get the build's
#     INPUTS <path>...            files and folders whose content decides the result
#     ASK <program> <arg>...)     prints what else decides it, such as a version; ASK can be repeated
#     CROSS <target>              cross-built target triple: ignores the host kernel release/version in the digest
#
# The digest covers this call, so also every option of the commands; the content of the INPUTS; the answers; and the
# computer's system. Paths of this checkout, of its build folder and of dependencies/ count as names, so that another
# checkout gets the same digest. A result that holds one of these paths is not shared, because it would name a checkout
# to others that is not theirs.
#
# The step runs once in every build folder, and again when the call, a file of the INPUTS, the pinned version of a folder
# of the INPUTS or a file in a submodule there changes. It says whether it made the files or took them, and leaves in FOLDER:
#   recipe.cmake   the call
#   key.txt        the text under the digest. Two builds that should share but do not differ here
#   files.txt      the size and the name of each file in result/. When one is gone or has another size at a later build,
#                  lost.txt gets its name and the step runs again
#   log.txt        what the commands printed, if they ran
#   work/          where they ran, if they failed
# Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/SharedCacheRules.cpp

# Engine addition: https://github.com/Draiget/scfa-re/issues/641
include_guard(GLOBAL)

# Sets <out> to the file that changes with the submodule <dir>, with its commit and with an edit in it. A target of each
# build, <target>_state_<name>, writes it below <folder>.
function(scfa_submodule_state out target dir folder)
  set(git git)
  if(SCFA_GIT) # the one that cmake/ScfaDependencies.cmake found
    set(git "${SCFA_GIT}")
  endif()
  get_filename_component(name "${dir}" NAME)
  set(state "${folder}/state-${name}.txt")
  add_custom_target(${target}_state_${name}
    COMMAND "${CMAKE_COMMAND}" "-DSCFA_GIT=${git}" "-DSOURCE=${dir}" "-DOUT=${state}"
      -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ScfaSubmoduleState.cmake"
    BYPRODUCTS "${state}"
    COMMENT "Looking for edits in ${name}" VERBATIM)
  set(${out} "${state}" PARENT_SCOPE)
endfunction()

# Sets <out> to the file that changes when one of the files is gone that the build put into the folders <part>... of
# <folder>, and <out>_list to the command that notes them once they are there. The step that makes them depends on the
# file: it says nothing of them itself, as Ninja knows only those that the build names. A target of each build,
# <target>_lost_files, looks.
function(scfa_lost_files out target folder)
  set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ScfaLostFiles.cmake")
  add_custom_target(${target}_lost_files
    COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${folder}" -P "${script}"
    BYPRODUCTS "${folder}/lost.txt"
    COMMENT "Looking for lost files in ${folder}" VERBATIM)
  list(JOIN ARGN "," parts)
  set(${out}_list "${CMAKE_COMMAND}" "-DFOLDER=${folder}" "-DPARTS=${parts}" -DLIST=ON -P "${script}" PARENT_SCOPE)
  set(${out} "${folder}/lost.txt" PARENT_SCOPE)
endfunction()

function(scfa_build_once target)
  # ---- The call as a script ----
  # Not cmake_parse_arguments, which would join the words of all COMMANDs.
  set(keywords NAME TITLE FOLDER FILES COMMAND ENVIRONMENT INPUTS ASK CROSS)
  foreach(keyword IN LISTS keywords)
    set(${keyword} "")
  endforeach()
  set(recipe "# The build target ${target}, for cmake/ScfaBuildOnceRun.cmake\n")
  set(end "")
  math(EXPR last "${ARGC} - 1")
  foreach(index RANGE 1 ${last})
    set(word "${ARGV${index}}")
    if(word IN_LIST keywords)
      set(keyword "${word}")
      string(APPEND recipe "${end}scfa_recipe(${keyword}")
      set(end ")\n")
    else()
      list(APPEND ${keyword} "${word}")
      string(REGEX REPLACE "([\\\"$])" "\\\\\\1" word "${word}")
      string(APPEND recipe "\n  \"${word}\"")
    endif()
  endforeach()
  # Written only when it differs: a newer file makes the step run again.
  file(GENERATE OUTPUT "${FOLDER}/recipe.cmake" CONTENT "${recipe}${end}")

  # ---- When the step runs again ----
  set(step "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ScfaBuildOnceRun.cmake")
  set(watched "${FOLDER}/recipe.cmake" "${step}")
  foreach(input IN LISTS INPUTS)
    if(NOT IS_DIRECTORY "${input}")
      list(APPEND watched "${input}")
    elseif(EXISTS "${input}/.scfa-download") # cmake/ScfaDependencies.cmake writes it with every version it unpacks
      list(APPEND watched "${input}/.scfa-download")
    elseif(EXISTS "${input}/.git") # a submodule
      scfa_submodule_state(state ${target} "${input}" "${FOLDER}")
      list(APPEND watched ${state})
    endif()
  endforeach()

  scfa_lost_files(lost ${target} "${FOLDER}" result)

  # Each of these starts as many jobs as the build has, so two at once would be twice what the computer can do. Ninja
  # runs one of them at a time beside its own jobs. https://github.com/Draiget/scfa-re/issues/887
  get_property(pools GLOBAL PROPERTY JOB_POOLS)
  if(NOT pools)
    set(pools "${CMAKE_JOB_POOLS}") # what CMake takes only while the property is empty
  endif()
  if(NOT "scfa_made_once=1" IN_LIST pools)
    list(APPEND pools scfa_made_once=1)
    set_property(GLOBAL PROPERTY JOB_POOLS "${pools}")
  endif()

  list(TRANSFORM FILES PREPEND "${FOLDER}/result/")
  add_custom_command(OUTPUT ${FILES}
    COMMAND "${CMAKE_COMMAND}" "-DRECIPE=${FOLDER}/recipe.cmake" "-DBUILD=${CMAKE_BINARY_DIR}"
      "-DDEPENDENCIES=${SCFA_DEPENDENCIES_DIR}" "-DSCFA_CACHE_DIR=${SCFA_CACHE_DIR}" -P "${step}"
    COMMAND ${lost_list}
    DEPENDS ${watched} "${lost}"
    # Ninja shows what a step prints only when it has ended, so a wait has to be told before.
    COMMENT "${TITLE} (made once: waits while another build makes it)"
    JOB_POOL scfa_made_once
    VERBATIM)
  add_custom_target(${target} DEPENDS ${FILES})
endfunction()
