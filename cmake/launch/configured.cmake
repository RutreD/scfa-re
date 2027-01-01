# What decides the result of a configure, so that scfa_configure (cmake/launch/steps.cmake) can leave CMake out when
# nothing of it changed. In doubt CMake runs: what cannot be read or asked gives no key.

include_guard()

include("${SCFA_ROOT}/cmake/ScfaGlob.cmake")
include("${SCFA_ROOT}/cmake/launch/change.cmake")

# What configure does not read, or only lists by name, as git's pathspecs. Not cmake/: configure hashes
# cmake/ScfaCompile.cpp. Everything else counts, docs too: a kind of file nobody thought of must count.
set(SCFA_NOT_READ ":(exclude)data")
foreach(_folder src tests tools)
  foreach(_end c cc cpp h hpp inl inc)
    list(APPEND SCFA_NOT_READ ":(exclude,glob)${_folder}/**/*.${_end}")
  endforeach()
endforeach()

# Sets <out> to a digest of the checkout, "" when git cannot tell: the names of the files that are there, and the content
# of those that configure may read. It depends on the files on the disk alone, so `git add` and a commit leave it as it is.
function(scfa_checkout_digest out)
  set(${out} "" PARENT_SCOPE)
  set(SCFA_GIT_STDOUT_ONLY ON) # git prints some of its warnings only at times
  # A folder inside another repository has a prefix: git would answer for that one.
  scfa_ask_git(status prefix rev-parse --show-prefix)
  if(NOT status STREQUAL "0" OR NOT prefix STREQUAL "")
    return()
  endif()
  # A name as it is, not quoted.
  set(files -c core.quotePath=off ls-files)
  set(untracked ${files} --others --exclude-standard --exclude=.DS_Store --exclude=/scfa_crash_* --exclude=/scfa_freeze_*)
  scfa_ask_git(status1 tracked ${files})
  scfa_ask_git(status2 new ${untracked})
  scfa_ask_git(status3 deleted ${files} -d)
  scfa_ask_git(status4 staged ${files} -s -- ${SCFA_NOT_READ})
  scfa_ask_git(status5 modified ${files} -m -- ${SCFA_NOT_READ})
  scfa_ask_git(status6 added ${untracked} -- ${SCFA_NOT_READ})
  # A file marked assume-unchanged (a lower-case tag) or skip-worktree (S): `ls-files -m` does not show its edits.
  scfa_ask_git(status7 tags ${files} -v -- ${SCFA_NOT_READ})
  if(NOT "${status1}${status2}${status3}${status4}${status5}${status6}${status7}" STREQUAL "0000000"
      OR tags MATCHES "(^|\n)[a-zS] ")
    return()
  endif()

  # As git prints them, a quoted one too: thousands of names, which scfa_git_names takes seconds for.
  scfa_pack(names "${tracked}\n${new}")
  string(REPLACE "\n" ";" names "${names}")
  scfa_pack(deleted "${deleted}")
  string(REPLACE "\n" ";" deleted "${deleted}")
  list(REMOVE_ITEM names "" ${deleted}) # "": the line between the two answers, when one is empty
  list(SORT names)
  list(REMOVE_DUPLICATES names)

  # "<name><tab><blob>" of each file: the index has the blob of an unchanged one, and git computes the others'. A
  # submodule (160000) is under dependencies/, which the key looks at on its own.
  scfa_pack(staged "\n${staged}")
  string(REGEX REPLACE "\n160000 [^\n]*" "" staged "${staged}")
  string(REGEX REPLACE "\n[0-9]+ ([0-9a-f]+) [0-3]\t([^\n]*)" "\n\\2\t\\1" staged "${staged}")
  string(ASCII 8 stale)
  scfa_pack(changed "${modified}")
  string(REPLACE "\n" ";" changed "${changed}")
  foreach(name IN LISTS changed)
    string(REPLACE "\n${name}\t" "\n${stale}" staged "${staged}")
  endforeach()
  string(REGEX REPLACE "\n${stale}[0-9a-f]+" "" staged "${staged}")
  string(REPLACE "\n" ";" blobs "${staged}")

  scfa_git_names(hashed "${modified}\n${added}")
  list(REMOVE_DUPLICATES hashed)
  list(REMOVE_ITEM hashed "") # the line between the two answers, when one is empty
  set(there "")
  set(paths "")
  foreach(name IN LISTS hashed)
    scfa_unpack(path "${name}")
    if(name MATCHES "/$") # an untracked repository inside this one
      return()
    elseif(EXISTS "${SCFA_ROOT}/${path}" AND NOT IS_DIRECTORY "${SCFA_ROOT}/${path}") # a folder: a submodule
      list(APPEND there "${name}")
      string(APPEND paths "${path}\n")
    endif()
  endforeach()
  if(there)
    # A command line does not hold them all. The caller's lock of dependencies/ keeps the file to one command.
    set(list "${SCFA_ROOT}/tmp/locks/configure-paths")
    file(WRITE "${list}" "${paths}")
    execute_process(COMMAND git hash-object --stdin-paths WORKING_DIRECTORY "${SCFA_ROOT}" INPUT_FILE "${list}"
      RESULT_VARIABLE status OUTPUT_VARIABLE said ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT status STREQUAL "0")
      return()
    endif()
    string(REPLACE "\n" ";" said "${said}")
    foreach(name blob IN ZIP_LISTS there said)
      list(APPEND blobs "${name}\t${blob}")
    endforeach()
  endif()
  list(REMOVE_ITEM blobs "")
  list(SORT blobs)
  string(SHA256 digest "${names}\n${blobs}")
  set(${out} "${digest}" PARENT_SCOPE)
endfunction()

# Sets <out> to one line for each environment variable that is set and that configure may read: those behind ENV, and each
# word SCFA_... of a build file, as some are read through a function that is given the name (cmake/ScfaLibraryFolder.cmake).
function(_scfa_key_environment out)
  set(${out} "" PARENT_SCOPE)
  # git ends with 1 when it finds none, which here only a broken checkout does.
  set(SCFA_GIT_STDOUT_ONLY ON)
  scfa_ask_git(status said grep --untracked -hoE "ENV\\{[^}$]+\\}|SCFA_[A-Z0-9_]+" --
    "*.cmake" "*CMakeLists.txt" CMakePresets.json
    ":(exclude)cmake/launch" ":(exclude)tests" ":(exclude)tools")
  if(NOT status STREQUAL "0")
    return()
  endif()
  string(REGEX MATCHALL "[^\n]+" found "${said}")
  list(TRANSFORM found REPLACE "^ENV{|}$|\\\\" "")
  list(APPEND found PATH CMAKE_PREFIX_PATH PKG_CONFIG_PATH PYTHONPATH)
  # The compiler and CMake read these themselves, so no build file has to name them.
  list(APPEND found CC CXX CFLAGS CXXFLAGS OBJCFLAGS LDFLAGS CL _CL_ INCLUDE LIB CPATH C_INCLUDE_PATH
    CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH LIBRARY_PATH COMPILER_PATH CCC_OVERRIDE_OPTIONS SDKROOT MACOSX_DEPLOYMENT_TARGET)
  # cmake/ScfaLegacyNames.cmake still takes the old spelling.
  set(old ${found})
  list(FILTER old INCLUDE REGEX "^SCFA_")
  list(TRANSFORM old REPLACE "^SCFA_" "FAF_")
  list(APPEND found ${old})
  list(REMOVE_ITEM found CMAKE_BUILD_PARALLEL_LEVEL) # scfa sets it itself, and only the build reads it
  list(REMOVE_DUPLICATES found)
  list(SORT found)
  set(text "")
  foreach(name IN LISTS found)
    if(DEFINED ENV{${name}})
      string(APPEND text "environment ${name}=$ENV{${name}}\n")
    endif()
  endforeach()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Sets <out> to the programs that configure looks for.
function(_scfa_key_programs out)
  set(text "")
  foreach(name ccache git ninja pkg-config python3 python)
    unset(program)
    find_program(program NAMES ${name} NO_CACHE)
    if(NOT program)
      string(APPEND text "program ${name} missing\n")
      continue()
    endif()
    file(SIZE "${program}" size)
    file(TIMESTAMP "${program}" time "%s%f" UTC)
    string(APPEND text "program ${program} ${size} ${time}\n")
  endforeach()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Runs the toolchain file <toolchain> of the checkout as a script with the -D arguments <...>, in a scratch folder of its
# own. Sets <status>, <output> and <error>, and <suffix> to the random end of that folder's name.
function(scfa_run_toolchain status output error suffix toolchain)
  set(arguments "")
  set(count 0)
  foreach(argument IN LISTS ARGN)
    scfa_unpack(argument_${count} "${argument}")
    string(APPEND arguments " \"\${argument_${count}}\"")
    math(EXPR count "${count} + 1")
  endforeach()
  # A toolchain file may write its probes into the build folder, which for a script is the current one.
  set(scratch "/tmp")
  foreach(variable TEMP TMPDIR)
    if(NOT "$ENV{${variable}}" STREQUAL "")
      file(TO_CMAKE_PATH "$ENV{${variable}}" scratch)
    endif()
  endforeach()
  string(RANDOM LENGTH 12 end)
  set(scratch "${scratch}/scfa-toolchain-${end}")
  scfa_made("${scratch}")
  file(MAKE_DIRECTORY "${scratch}")
  cmake_language(EVAL CODE "execute_process(COMMAND \"\${CMAKE_COMMAND}\" ${arguments}
    \"-DTOOLCHAIN=\${SCFA_ROOT}/\${toolchain}\" -P \"\${SCFA_ROOT}/cmake/launch/toolchain.cmake\"
    WORKING_DIRECTORY \"\${scratch}\" RESULT_VARIABLE result OUTPUT_VARIABLE said ERROR_VARIABLE complained)")
  get_filename_component(folder "${scratch}" DIRECTORY)
  scfa_delete(kept "${folder}" "${scratch}")
  set(${status} "${result}" PARENT_SCOPE)
  set(${output} "${said}" PARENT_SCOPE)
  set(${error} "${complained}" PARENT_SCOPE)
  set(${suffix} "${end}" PARENT_SCOPE)
endfunction()

# Sets <out> to a digest of what the toolchain file of <preset> finds: the compiler and the SDK, also new ones in the
# same place. "" when it fails. <...> are the -D arguments of configure.
function(_scfa_key_toolchain out folder preset)
  set(${out} "" PARENT_SCOPE)
  scfa_configure_preset_field("${preset}" toolchainFile toolchain)
  scfa_settings_of(settings "${folder}" "${toolchain}")
  set(definitions ${ARGN})
  list(FILTER definitions INCLUDE REGEX "^-D")
  scfa_run_toolchain(status said _ suffix "${toolchain}" ${settings} ${definitions} -DVARIABLES=ON)
  if(status EQUAL 0)
    string(REPLACE "${suffix}" "" said "${said}") # the scratch folder's name is new each time
    string(SHA256 digest "${said}")
    set(${out} "${digest}" PARENT_SCOPE)
  endif()
endfunction()

# Sets <out> to what is in the dependencies folder of the build folder <folder>.
function(_scfa_key_dependencies out folder)
  set(${out} "" PARENT_SCOPE)
  set(top "")
  if(EXISTS "${SCFA_ROOT}/${folder}/CMakeCache.txt")
    scfa_cached("${folder}" SCFA_DEPENDENCIES_DIR top)
  endif()
  if(top STREQUAL "")
    set(top "${SCFA_ROOT}/dependencies")
  endif()
  scfa_glob_pattern(pattern "${top}")
  file(GLOB names RELATIVE "${top}" "${pattern}/*")
  file(GLOB marks RELATIVE "${top}" "${pattern}/*/.faf-download" "${pattern}/*/.scfa-download"
    "${pattern}/*/.scfa-patches")
  set(text "dependencies ${top}: ${names}\n")
  foreach(mark IN LISTS marks)
    file(SHA256 "${top}/${mark}" sum)
    string(APPEND text "dependency ${mark} ${sum}\n")
  endforeach()
  # Submodules that are not on their pinned commit.
  set(SCFA_GIT_STDOUT_ONLY ON)
  scfa_ask_git(status said -c core.quotePath=off diff --no-ext-diff --no-textconv --full-index -- dependencies)
  if(status STREQUAL "0")
    set(${out} "${text}${said}\n" PARENT_SCOPE)
  endif()
endfunction()

# Sets <out> to what decides the result of a configure of <preset> in the build folder <folder>, one fact a line; ""
# when <checkout>, the digest of scfa_checkout_digest, is "" or something cannot be asked. <...> are the arguments of the
# cmake command.
function(scfa_configure_key out folder preset checkout)
  set(${out} "" PARENT_SCOPE)
  if(checkout STREQUAL "")
    return()
  endif()
  _scfa_key_environment(environment)
  _scfa_key_toolchain(toolchain "${folder}" "${preset}" ${ARGN})
  _scfa_key_dependencies(dependencies "${folder}")
  if(environment STREQUAL "" OR toolchain STREQUAL "" OR dependencies STREQUAL "")
    return()
  endif()
  _scfa_key_programs(programs)
  set(generated "none")
  set(ninja "${SCFA_ROOT}/${folder}/build.ninja")
  if(EXISTS "${ninja}") # each configure writes it, also one by hand or by Ninja
    file(TIMESTAMP "${ninja}" time "%s%f" UTC)
    file(SIZE "${ninja}" size)
    set(generated "${time} ${size}")
  endif()
  set(${out} "checkout ${checkout}\npreset ${preset}\narguments ${ARGN}\ncmake ${CMAKE_COMMAND} ${CMAKE_VERSION}\n\
build.ninja ${generated}\ntoolchain ${toolchain}\n${environment}${programs}${dependencies}" PARENT_SCOPE)
endfunction()

# Sets <out> to what the object files of <preset> are made with, beside what their commands and their sources say: the
# compiler, the SDK, and what both read from the environment. "" when something cannot be asked. <...> are the arguments
# of a configure that finds no settings in its build folder.
function(scfa_objects_key out preset)
  set(${out} "" PARENT_SCOPE)
  _scfa_key_environment(environment)
  _scfa_key_toolchain(toolchain cmake "${preset}" ${ARGN}) # cmake/: a folder without a CMakeCache.txt
  if(NOT environment STREQUAL "" AND NOT toolchain STREQUAL "")
    set(${out} "cmake ${CMAKE_VERSION}\ntoolchain ${toolchain}\n${environment}" PARENT_SCOPE)
  endif()
endfunction()

# Sets <out> to ON when the build folder <folder> is what a configure with <key> would leave.
function(scfa_is_configured out folder key)
  set(${out} OFF PARENT_SCOPE)
  set(top "${SCFA_ROOT}/${folder}")
  if(key STREQUAL "")
    return()
  endif()
  foreach(file build.ninja CMakeCache.txt scfa-configured.txt scfa-watched.txt)
    if(NOT EXISTS "${top}/${file}")
      return()
    endif()
  endforeach()
  file(READ "${top}/scfa-configured.txt" was)
  file(READ "${top}/scfa-watched.txt" text)
  if(NOT was STREQUAL key OR text STREQUAL "")
    return()
  endif()
  # Ninja would else start CMake itself, without the lock of dependencies/.
  scfa_pack(text "${text}")
  string(REPLACE "\n" ";" files "${text}")
  foreach(file IN LISTS files)
    scfa_unpack(file "${file}")
    # IS_NEWER_THAN is true for equal times too, which CMakeCache.txt has when a configure takes a few milliseconds.
    if(NOT file STREQUAL "" AND (NOT EXISTS "${file}" OR ("${file}" IS_NEWER_THAN "${top}/build.ninja"
        AND NOT "${top}/build.ninja" IS_NEWER_THAN "${file}")))
      return()
    endif()
  endforeach()
  set(${out} ON PARENT_SCOPE)
endfunction()

# Keeps <key> in the build folder <folder>, and the files that make Ninja configure it again.
function(scfa_note_configured folder key)
  set(top "${SCFA_ROOT}/${folder}")
  if(key STREQUAL "" OR NOT EXISTS "${top}/build.ninja" OR NOT EXISTS "${top}/CMakeCache.txt")
    return()
  endif()
  file(READ "${top}/build.ninja" text)
  # cmake/ScfaFafUidKey.cmake: the next configure tries the download again.
  scfa_cached("${folder}" SCFA_FAF_UID_DOWNLOAD_FAILED offline)
  # cmake/ScfaFindCcache.cmake: the next configure tries the cache again.
  scfa_cached("${folder}" SCFA_COMPILER_CACHE cache)
  scfa_cached("${folder}" SCFA_CCACHE_FAILED failed)
  if(offline OR (cache AND failed))
    return()
  endif()
  if(NOT text MATCHES "\nbuild build\\.ninja[^\n]*: RERUN_CMAKE ([^\n]*)")
    return()
  endif()
  scfa_pack(line "${CMAKE_MATCH_1}")
  # Ninja's escapes: $$, $ and $:
  string(ASCII 6 dollar)
  string(ASCII 7 space)
  string(REPLACE "$$" "${dollar}" line "${line}")
  string(REPLACE "$ " "${space}" line "${line}")
  string(REPLACE "$:" ":" line "${line}")
  string(REPLACE " " ";" line "${line}")
  set(files "")
  foreach(file IN LISTS line)
    if(file MATCHES "^\\|*$")
      continue()
    endif()
    scfa_unpack(file "${file}")
    string(REPLACE "${dollar}" "$" file "${file}")
    string(REPLACE "${space}" " " file "${file}")
    cmake_path(SET file "${file}")
    cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${top}")
    string(APPEND files "${file}\n")
  endforeach()
  if(NOT files STREQUAL "")
    file(WRITE "${top}/scfa-watched.txt" "${files}")
    file(WRITE "${top}/scfa-configured.txt" "${key}")
  endif()
endfunction()
