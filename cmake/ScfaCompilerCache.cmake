# SCFA_COMPILER_CACHE: takes each object that was compiled before from ccache instead of compiling it again, in every
# checkout and build folder of this user. Without ccache the build is the same, only slower.
# Include this before the first target.
#
# What is saved, how it was measured and what guards it:
# https://github.com/Draiget/scfa-re/blob/master/docs/reference/SWITCHES.md#compiler-cache
option(SCFA_COMPILER_CACHE "Take objects that were compiled before from ccache, when it is installed" OFF)

# An object names its sources from the checkout on, what the build itself makes from the build folder on, and no time.
# So it is the same in every checkout, and on macOS also with this option off. ccache gives the compiler the names as
# they are seen from the build folder, hence the second prefix, of real paths: behind a link `..` leads elsewhere. Where
# two prefixes fit, the compiler takes the later one.
set(_scfa_c_family "$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>")
set(SCFA_OBJECTS_NAME_NO_FOLDER FALSE)
if((SCFA_COMPILER_CACHE AND NOT MSVC) OR APPLE)
  set(SCFA_OBJECTS_NAME_NO_FOLDER TRUE)
  file(REAL_PATH "${PROJECT_SOURCE_DIR}" _scfa_checkout)
  file(REAL_PATH "${CMAKE_BINARY_DIR}" _scfa_build)
  cmake_path(RELATIVE_PATH _scfa_checkout BASE_DIRECTORY "${_scfa_build}")
  add_compile_options(
    "$<${_scfa_c_family}:-ffile-prefix-map=${PROJECT_SOURCE_DIR}/=>"
    "$<${_scfa_c_family}:-ffile-prefix-map=${_scfa_checkout}/=>"
    "$<${_scfa_c_family}:-ffile-prefix-map=${CMAKE_BINARY_DIR}/=>"
    "$<${_scfa_c_family}:-ffile-compilation-dir=.>"
    # A source that uses one of these does not compile. -Werror=date-time would let a dependency pass that has -w.
    "$<${_scfa_c_family}:-U__DATE__;-U__TIME__;-U__TIMESTAMP__;-Wno-builtin-macro-redefined>")
  # A debugger looks for such names in the folder that it was started in. This file tells it where they are:
  # lldb -S <build folder>/lldbinit -- <program>
  file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/lldbinit" @ONLY CONTENT [[
# Written by cmake/ScfaCompilerCache.cmake: the folders of the files that the program names.
settings set target.source-map "." "@PROJECT_SOURCE_DIR@" "." "@CMAKE_BINARY_DIR@"
]])
endif()

# Sets <out> to the launcher for a `make` that runs the C compiler in <folder>, as words for a shell; "" without the cache.
function(scfa_launcher_for_make out folder)
  set(words "")
  if(CMAKE_C_COMPILER_LAUNCHER MATCHES "^[^;]*/ScfaCompile\\.sh;")
    set(words ${CMAKE_C_COMPILER_LAUNCHER})
    list(REMOVE_AT words 1)
    list(INSERT words 1 "${folder}")
    list(TRANSFORM words REPLACE "'" "'\\\\''")
    list(TRANSFORM words REPLACE "(.+)" "'\\1'")
    list(JOIN words " " words)
  endif()
  set(${out} "${words}" PARENT_SCOPE)
endfunction()

# Why no object comes from the cache, or "".
set(SCFA_NO_CCACHE "SCFA_COMPILER_CACHE is off, or the compilers have a launcher already")
if(NOT SCFA_COMPILER_CACHE OR CMAKE_C_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER)
  return() # a launcher of the developer's own stays
endif()

# What decides an object beside the program of the compiler: the libraries that hold most of a clang from a package of
# LLVM, what its sanitizers leave out, and the SDK, whose version is in every object.
file(REAL_PATH "${CMAKE_CXX_COMPILER}" _scfa_compiler)
cmake_path(GET _scfa_compiler PARENT_PATH _scfa_compiler_folder)
include("${CMAKE_CURRENT_LIST_DIR}/ScfaGlob.cmake")
scfa_glob_pattern(_scfa_pattern "${_scfa_compiler_folder}")
file(GLOB _scfa_found "${_scfa_pattern}/../lib/libLLVM*${CMAKE_SHARED_LIBRARY_SUFFIX}*"
  "${_scfa_pattern}/../lib/libclang-cpp*${CMAKE_SHARED_LIBRARY_SUFFIX}*"
  "${_scfa_pattern}/../lib/clang/*/share/*_ignorelist.txt")
set(_scfa_compiler_files "")
foreach(_scfa_file IN LISTS _scfa_found)
  file(REAL_PATH "${_scfa_file}" _scfa_file)
  list(APPEND _scfa_compiler_files "${_scfa_file}")
endforeach()
list(REMOVE_DUPLICATES _scfa_compiler_files)
# Where clang looks for its configuration files. ScfaCompile.sh and ScfaCompile.h read them at each compile, as one can
# come, change or go between two configures: https://github.com/Draiget/scfa-re/issues/1030
set(_scfa_configurations "${_scfa_compiler_folder}")
foreach(_scfa_program IN LISTS CMAKE_C_COMPILER CMAKE_CXX_COMPILER)
  # It names the folders only when a file is not there, and the file that it reads only with --version alone.
  foreach(_scfa_words "--config=scfa-no-such-file.cfg;--version" --version)
    execute_process(COMMAND "${_scfa_program}" ${_scfa_words} OUTPUT_VARIABLE _scfa_found ERROR_VARIABLE _scfa_found)
    string(REGEX MATCHALL "(searched for in the directory|Configuration file): [^\r\n;]+" _scfa_found "${_scfa_found}")
    foreach(_scfa_folder IN LISTS _scfa_found)
      string(REGEX REPLACE "^[^:]+: " "" _scfa_folder "${_scfa_folder}")
      if(_scfa_folder MATCHES "[.]cfg$")
        cmake_path(GET _scfa_folder PARENT_PATH _scfa_folder)
      endif()
      file(TO_CMAKE_PATH "${_scfa_folder}" _scfa_folder)
      list(APPEND _scfa_configurations "${_scfa_folder}")
    endforeach()
  endforeach()
endforeach()
list(REMOVE_DUPLICATES _scfa_configurations)
list(JOIN _scfa_configurations "|" _scfa_configurations)
if(EXISTS "${CMAKE_OSX_SYSROOT}/SDKSettings.json")
  list(APPEND _scfa_compiler_files "${CMAKE_OSX_SYSROOT}/SDKSettings.json")
endif()
# These files count as the compiler does. ccache compares only that an option like -ffile-prefix-map is there, and not
# what it says, which is in this one. And no object outlives a mistake in them.
set(_scfa_compared_files "${CMAKE_CURRENT_LIST_FILE}" ${_scfa_compiler_files})
foreach(_scfa_file ScfaCompile.sh ScfaCompileFiles.json.in ScfaPreprocess.sh)
  list(APPEND _scfa_compared_files "${CMAKE_CURRENT_LIST_DIR}/${_scfa_file}")
endforeach()
if(MSVC)
  # Windows divides a list of paths by a semicolon, as CMake divides its own. So ccache gets one file with the digests.
  set(_scfa_digests "")
  foreach(_scfa_file IN LISTS _scfa_compared_files ITEMS "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.h" "${CMAKE_CURRENT_LIST_DIR}/ScfaCompilerCacheWindows.cmake")
    file(SHA256 "${_scfa_file}" _scfa_found)
    string(APPEND _scfa_digests "${_scfa_found}\n")
  endforeach()
  set(_scfa_compared_files "${CMAKE_BINARY_DIR}/CMakeFiles/ScfaCompared.txt")
  file(CONFIGURE OUTPUT "${_scfa_compared_files}" CONTENT "${_scfa_digests}")
endif()
list(JOIN _scfa_compared_files ":" _scfa_compared_files)

# The settings that decide which object is taken. They stand on ccache's command line, so that neither the environment
# nor a configuration file changes them. Where the cache is and how large it may grow stay the developer's.
#
# GUARDED(sim-parity): an object from the cache is the one that this compiler would make of these sources now.
#   Why: in the simulation an object of other code is a desync with every other player. What each one keeps out:
#     direct_mode, depend_mode  a new header that hides one of those a source read last time: these modes, ccache's
#       faster ways to look, compare only the files of that time
#     compiler_check, extra_files_to_hash  another compiler in the place of this one, or only another of the files
#       above, also with the same size and time: Homebrew gives every build of a package the same times. And an object
#       that the options in this file made before they were changed
#     ignore_options, ignore_headers_in_manifest  an option or a header that would not count
#     ScfaCompile.sh  any other text than the one that names the object, a file that a source embeds, a value of
#       __COUNTER__ that the text does not have, options that clang takes from the environment and from its configuration
#       files, where ccache does not look, and an object that another build in the same folder has written meanwhile
#     ScfaPreprocess.sh  another text: ccache compares the digest that this prints
#     -fpch-preprocess (below)  another definition on the command line
#     -frewrite-includes (below)  code that has moved, with its old columns in the debug information
#   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/reference/SWITCHES.md#compiler-cache
#   Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/CompilerCacheRules.cpp
#   To change it: repeat the comparison of the objects that the page describes, then change the guard with it.
set(_scfa_hash_dir "")
if(MSVC) # the objects of clang-cl name no folder (below), and ccache does not know the option that sees to it
  set(_scfa_hash_dir hash_dir=false)
endif()
set(_scfa_ccache_settings
  direct_mode=false depend_mode=false
  compiler_check=content "extra_files_to_hash=${_scfa_compared_files}"
  ignore_options= ignore_headers_in_manifest=
  # Without this ccache leaves out every source with -fpch-preprocess (below). What it no longer looks for are the
  # macros that do not compile above.
  # https://ccache.dev/manual/latest.html#_precompiled_headers
  sloppiness=time_macros
  # What is in the checkout has the same name in every checkout, seen from the build folder. A message of the compiler
  # that comes from the cache still names this one's files.
  "base_dir=${PROJECT_SOURCE_DIR}" absolute_paths_in_stderr=true
  # The compiler of the command runs, known as what it is. ScfaCompile.sh sets what runs before it.
  compiler= compiler_type=auto
  # No file of the build folder is a file of the cache: a change to one leaves the other as it is.
  hard_link=false ${_scfa_hash_dir}
  # `scfa clean cache` empties this and leaves the objects of other projects.
  namespace=scfa-re)

# The path stays in the build folder: a configure from a program with another PATH must not change every command of the
# build.
include("${CMAKE_CURRENT_LIST_DIR}/ScfaFindCcache.cmake")
set(_scfa_ccache "${SCFA_CCACHE}")
scfa_find_ccache(_scfa_ccache SCFA_NO_CCACHE "${CMAKE_CXX_COMPILER}" "${CMAKE_BINARY_DIR}/CMakeFiles"
  ${_scfa_ccache_settings})
set(SCFA_CCACHE "${_scfa_ccache}" CACHE FILEPATH "The ccache that SCFA_COMPILER_CACHE uses" FORCE)
if(SCFA_CCACHE AND MSVC)
  include("${CMAKE_CURRENT_LIST_DIR}/ScfaCompilerCacheWindows.cmake")
endif()
if(NOT SCFA_CCACHE OR SCFA_NO_CCACHE)
  message(STATUS "No compiler cache: ${SCFA_NO_CCACHE}")
  return()
endif()
message(STATUS "Compiler cache: ${SCFA_CCACHE}")

# No precompiled header: the digest is of the whole text of a source (ScfaCompile.sh), and with one the compiler would
# read that in the place of the headers. The objects are the same. On Windows ScfaCompile.h proves that such a header was
# made of what the text has, so the engine keeps its own there (cmake/ScfaPrecompiledHeaders.cmake). The one of SDL names
# the folder of the checkout, so it stays off.
# https://github.com/Draiget/scfa-re/blob/master/docs/reference/SWITCHES.md#a-file-that-is-saved-during-a-compile
set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)

if(MSVC)
  # An object names its sources from the checkout on, and no folder, command or time: it is the same in each checkout.
  file(TO_NATIVE_PATH "${_scfa_from_build}/" _scfa_prefix)
  set(SCFA_OBJECTS_NAME_NO_FOLDER TRUE)
  add_compile_options("$<${_scfa_c_family}:-ffile-compilation-dir=.;-gno-codeview-command-line;/Brepro>"
    "$<${_scfa_c_family}:/clang:-ffile-prefix-map=${_scfa_prefix}=>")

  # The linker writes whole paths for the debugger, and would put the build folder before these names.
  file(TO_NATIVE_PATH "${PROJECT_SOURCE_DIR}" _scfa_checkout)
  add_link_options("/PDBSOURCEPATH:${_scfa_checkout}")

  foreach(_scfa_language C CXX)
    set(CMAKE_${_scfa_language}_COMPILER_LAUNCHER "${_scfa_program}" "${PROJECT_SOURCE_DIR}"
      "${_scfa_from_build}" "${SCFA_CCACHE}" "${_scfa_configurations}" ${_scfa_ccache_settings})
  endforeach()
  return()
endif()

foreach(_scfa_file SCFA_PGO_PROFILE_USED SCFA_PGO_NAMES_USED)
  if(NOT DEFINED ${_scfa_file}) # without them each profiled source would be compiled past the cache, and nobody told
    message(FATAL_ERROR "cmake/ScfaCompilerCache.cmake needs ${_scfa_file} of cmake/ScfaApplySettings.cmake")
  endif()
endforeach()
include("${CMAKE_CURRENT_LIST_DIR}/ScfaCompileFiles.cmake")
set(_scfa_files "${CMAKE_BINARY_DIR}/CMakeFiles/ScfaCompileFiles.json")
scfa_write_compile_files("${_scfa_files}" "${SCFA_PGO_PROFILE_USED}" "${CMAKE_BINARY_DIR}/${SCFA_PGO_NAMES_USED}")
foreach(_scfa_language C CXX OBJC OBJCXX)
  set(CMAKE_${_scfa_language}_COMPILER_LAUNCHER "${CMAKE_CURRENT_LIST_DIR}/ScfaCompile.sh"
    "${CMAKE_BINARY_DIR}" "${_scfa_files}" "${SCFA_CCACHE}" "${_scfa_configurations}" ${_scfa_ccache_settings})
endforeach()

# ccache compares the text of a source with all that it includes, as the compiler prints it. With the first option that
# is the text as it was written, with every space and comment; with the second, every option of the command counts too.
# The others change only what a debugger reads: the fifth version of its format has a digest of each header, which the
# text of a source cannot give, and some builds of clang write their whole command there. The code stays the same.
add_compile_options("$<${_scfa_c_family}:-frewrite-includes;-fpch-preprocess>"
  "$<${_scfa_c_family}:-fdebug-default-version=4;-gno-record-command-line>")
