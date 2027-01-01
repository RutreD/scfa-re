# The compiler cache with the real ccache and the real compiler, on one small source: cmake/ScfaCompilerCache.cmake as the
# builds include it, with ScfaCompile.sh on Linux and macOS and ScfaCompile.h on Windows. The other tests of the cache
# read the files or ask the programs in memory; here the parts have to fit together. ctest runs it as `compiler_cache`:
#
#   cmake -DBUILD=<a configured build folder> -DWORK=<a folder of its own> -P tests/launch/compiler-cache.cmake
#
# It compiles the source two dozen times and writes less than 10 MB, all of it into WORK, the cache too. Without a ccache
# it says so and ends; with SCFA_CCACHE_NEEDED in the environment, as in the workflows, that is a failure.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

get_filename_component(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
load_cache("${BUILD}" READ_WITH_PREFIX THE_ CMAKE_CXX_COMPILER CMAKE_TOOLCHAIN_FILE CMAKE_MAKE_PROGRAM)
file(REMOVE_RECURSE "${WORK}")
set(ENV{CCACHE_DIR} "${WORK}/cache")
foreach(name CLANG_NO_DEFAULT_CONFIG CCACHE_DISABLE CCACHE_CONFIGPATH CCACHE_NAMESPACE CCACHE_REMOTE_STORAGE CL _CL_)
  unset(ENV{${name}})
endforeach()
set(WRONG 0)
set(SUFFIX o)
if(CMAKE_HOST_WIN32)
  set(SUFFIX obj)
endif()

# Two checkouts of one project, each with its build folder, as deep as those of the presets.
foreach(checkout first second)
  file(WRITE "${WORK}/${checkout}/CMakeLists.txt" "cmake_minimum_required(VERSION ${CMAKE_VERSION})\nproject(CompilerCache C CXX)\n"
    "set(SCFA_PGO_PROFILE_USED \"\")\nset(SCFA_PGO_NAMES_USED names.txt)\n"
    "file(TOUCH \"\${CMAKE_BINARY_DIR}/names.txt\")\n"
    "include(\"${SOURCE}/cmake/ScfaCompilerCache.cmake\")\nadd_library(one OBJECT src/one.cpp)\n"
    "target_include_directories(one PRIVATE src)\ntarget_compile_options(one PRIVATE \${OPTIONS})\n"
    # As cmake/ScfaPrecompiledHeaders.cmake gives the engine its own.
    "if(HEADER)\n  target_precompile_headers(one PRIVATE <one.h>)\n"
    "  set_property(TARGET one PROPERTY DISABLE_PRECOMPILE_HEADERS OFF)\nendif()\n")
  file(WRITE "${WORK}/${checkout}/src/one.cpp" "#include \"one.h\"\nnamespace\n{\n  int Hidden(int number)\n  {\n"
    "    return Times(number);\n  }\n} // namespace\nint One(int number)\n{\n  return Hidden(number) + SCFA_ADDED;\n}\n")
  # On Windows file(WRITE) ends each line with two letters, and a case below changes only that.
  file(CONFIGURE OUTPUT "${WORK}/${checkout}/src/one.h" NEWLINE_STYLE UNIX
    CONTENT "#pragma once\n#ifndef SCFA_ADDED\n#define SCFA_ADDED 0\n#endif\nconstexpr int kFactor = 3;\ninline int Times(int number)\n{\n  return number * kFactor;\n}\n")
endforeach()

# Runs a program, which has to succeed, and sets <out> to what it prints.
function(run out)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${ARGN} ended with ${status}:\n${text}")
  endif()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

set(HEADER OFF)

# Compiles the source of <checkout> anew with the options behind it. Its object has to come from the cache when <wanted>
# is hit, and from the compiler when that is miss. Sets OBJECT to the digest of the object.
function(compile what checkout wanted)
  set(build "${WORK}/${checkout}/build/one")
  set(toolchain "")
  if(THE_CMAKE_TOOLCHAIN_FILE)
    set(toolchain "-DCMAKE_TOOLCHAIN_FILE=${THE_CMAKE_TOOLCHAIN_FILE}")
  else()
    set(toolchain "-DCMAKE_CXX_COMPILER=${THE_CMAKE_CXX_COMPILER}")
  endif()
  run(text "${CMAKE_COMMAND}" -G Ninja "-DCMAKE_MAKE_PROGRAM=${THE_CMAKE_MAKE_PROGRAM}" ${toolchain}
    -DCMAKE_BUILD_TYPE=Release -DSCFA_COMPILER_CACHE=ON "-DHEADER=${HEADER}" "-DOPTIONS=${ARGN}" -S "${WORK}/${checkout}" -B "${build}")
  if(NOT text MATCHES "Compiler cache: ([^\n]+ccache[^\n]*)")
    string(REGEX MATCH "No compiler cache[^\n]*" why "${text}")
    if(DEFINED ENV{SCFA_CCACHE_NEEDED})
      message(FATAL_ERROR "${why}")
    endif()
    message("skipped: ${why}")
    file(REMOVE_RECURSE "${WORK}")
    cmake_language(EXIT 0)
  endif()
  set(ccache "${CMAKE_MATCH_1}")
  set(object "${build}/CMakeFiles/one.dir/src/one.cpp.${SUFFIX}")
  file(REMOVE "${object}")
  run(text "${ccache}" --zero-stats)
  run(text "${CMAKE_COMMAND}" --build "${build}")
  run(stats "${ccache}" --print-stats)
  set(got nothing)
  if("\n${stats}" MATCHES "\ncompile_failed\t1\n") # then the compiler ran once more without the cache
    set(got "a compile that failed")
  elseif("\n${stats}" MATCHES "\npreprocessed_cache_hit\t1\n")
    set(got hit)
  elseif("\n${stats}" MATCHES "\ncache_miss\t1\n")
    set(got miss)
  endif()
  file(GLOB left "${object}.*")
  if(CMAKE_HOST_WIN32) # ScfaCompile.h writes its one note anew at each compile
    list(REMOVE_ITEM left "${object}.text")
  endif()
  if(left)
    message("WRONG: ${what}: the compile left ${left}")
    math(EXPR WRONG "${WRONG} + 1")
    set(WRONG ${WRONG} PARENT_SCOPE)
  endif()
  if(got STREQUAL wanted)
    message("ok: ${what}: ${wanted}")
  else()
    string(REGEX REPLACE "[^\n]*\t0\n" "" stats "${stats}")
    message("WRONG: ${what}: ${wanted} expected, got ${got}\n${stats}")
    math(EXPR WRONG "${WRONG} + 1")
    set(WRONG ${WRONG} PARENT_SCOPE)
  endif()
  file(SHA256 "${object}" digest)
  set(OBJECT "${digest}" PARENT_SCOPE)
endfunction()

# Says whether <what> holds.
function(expect what)
  if(${ARGN})
    message("ok: ${what}")
  else()
    message("WRONG: ${what}")
    math(EXPR WRONG "${WRONG} + 1")
    set(WRONG ${WRONG} PARENT_SCOPE)
  endif()
endfunction()

compile("an empty cache" first miss)
set(compiled "${OBJECT}")
compile("the same once more" first hit)
expect("the object from the cache is the compiled one" OBJECT STREQUAL compiled)
set(ninja "${THE_CMAKE_MAKE_PROGRAM}" -C "${WORK}/first/build/one")
set(one "CMakeFiles/one.dir/src/one.cpp.${SUFFIX}")
run(list ${ninja} -t deps "${one}")
expect("Ninja knows its header" list MATCHES "one[.]h")
run(work ${ninja} -n "${one}")
expect("it has nothing to do" work MATCHES "no work to do")
compile("another checkout" second hit)
expect("its object is the one of the first" OBJECT STREQUAL compiled)

file(READ "${WORK}/first/src/one.h" header)
string(REPLACE "= 3" "= 5" changed "${header}")
file(WRITE "${WORK}/first/src/one.h" "${changed}")
run(work ${ninja} -n "${one}")
expect("Ninja compiles the source for another header" work MATCHES "one[.]cpp")
compile("another header" first miss)
expect("its object is another one" NOT OBJECT STREQUAL compiled)
file(CONFIGURE OUTPUT "${WORK}/first/src/one.h" CONTENT "${header}" NEWLINE_STYLE UNIX)
compile("the old header again" first hit)
expect("its object is the first one" OBJECT STREQUAL compiled)

# The object of clang-cl holds a digest of the header as it is on the drive.
file(CONFIGURE OUTPUT "${WORK}/first/src/one.h" CONTENT "${header}" NEWLINE_STYLE DOS)
if(CMAKE_HOST_WIN32)
  compile("only the ends of the header's lines" first miss)
endif()
file(CONFIGURE OUTPUT "${WORK}/first/src/one.h" CONTENT "${header}" NEWLINE_STYLE UNIX)
compile("the old ends again" first hit)

# Options that clang takes from a file, and no command shows. It has to count at once, without a configure of its own.
set(folder "--config-user-dir=${WORK}/clang")
compile("a folder for configuration files" first miss ${folder})
set(compiled "${OBJECT}")
get_filename_component(driver "${THE_CMAKE_CXX_COMPILER}" NAME_WLE)
set(inline -fno-inline)
if(CMAKE_HOST_WIN32)
  set(driver clang-cl)
  set(inline /clang:-fno-inline) # clang-cl leaves out the other form, and says so
elseif(NOT driver MATCHES "^clang[+][+]$")
  set(driver clang++)
endif()
file(WRITE "${WORK}/clang/${driver}.cfg" "${inline}\n")
compile("a configuration file that comes" first miss ${folder})
# The toolchain file of macOS tells clang to read none (--no-default-config).
file(STRINGS "${WORK}/first/build/one/CMakeFiles/rules.ninja" none REGEX " --no-default-config ")
if(none)
  expect("clang reads none here, so its object is the one without the file" OBJECT STREQUAL compiled)
else()
  expect("its option is in the object" NOT OBJECT STREQUAL compiled)
endif()
compile("the same file once more" first hit ${folder})
file(WRITE "${WORK}/clang/${driver}.cfg" "${inline} -fwrapv\n")
compile("one that changes" first miss ${folder})
file(WRITE "${WORK}/clang/more.cfg" "-O0\n")
file(WRITE "${WORK}/clang/${driver}.cfg" "@more.cfg\n")
compile("one that leads to another file" first nothing ${folder})
set(ENV{CLANG_NO_DEFAULT_CONFIG} 1)
compile("clang told to read none" first nothing ${folder})
expect("its object is the one without the file" OBJECT STREQUAL compiled)
unset(ENV{CLANG_NO_DEFAULT_CONFIG})
file(REMOVE_RECURSE "${WORK}/clang")
compile("the file gone" first hit ${folder})
expect("its object is the first one" OBJECT STREQUAL compiled)

# On macOS and Linux the compiler gets a text in which each condition has its result, so the counter would start later.
if(NOT CMAKE_HOST_WIN32)
  file(READ "${WORK}/first/src/one.cpp" source)
  file(WRITE "${WORK}/first/src/one.cpp" "#if __COUNTER__ == 0\nint Counted() { return __COUNTER__; }\n#endif\n")
  compile("a source that counts in a condition" first "a compile that failed")
  file(WRITE "${WORK}/first/src/one.cpp" "int Counted() { return 1; }\n")
  set(counted "${OBJECT}")
  compile("the number that it has to be" first miss)
  expect("both have the same object" OBJECT STREQUAL counted)
  file(WRITE "${WORK}/first/src/one.cpp" "${source}")
endif()

compile("another macro" first miss -DSCFA_ADDED=7)
expect("its object is another one" NOT OBJECT STREQUAL compiled)
set(option -fwrapv)
if(CMAKE_HOST_WIN32) # one that ccache refuses by itself
  set(option /clang:-fwrapv)
endif()
compile("another option" first miss ${option})

# Above 8,192 letters ccache gives the command to ScfaCompile.h in a file. The other systems have no such limit.
set(many "")
foreach(number RANGE 400)
  list(APPEND many "-DSCFA_LONG_COMMAND_${number}=1")
endforeach()
compile("a long command" first miss ${many})
set(compiled "${OBJECT}")
compile("the long command once more" first hit ${many})
expect("its object is the compiled one" OBJECT STREQUAL compiled)

# Windows takes a path of more than 260 letters only in a form of its own. clang uses it, and so finds the file.
string(REPEAT "long" 40 long)
file(WRITE "${WORK}/first/src/${long}/${long}/asked.h" "")
file(READ "${WORK}/first/src/one.cpp" source)
file(WRITE "${WORK}/first/src/one.cpp" "#if !__has_include(\"${long}/${long}/asked.h\")\n#error \"not found\"\n#endif\n${source}")
compile("a file with a long path that a source asks for" first miss)
compile("the long path once more" first hit)

# A precompiled header: only ScfaCompile.h proves what is in one.
if(CMAKE_HOST_WIN32)
  file(WRITE "${WORK}/first/src/one.cpp" "${source}")
  set(HEADER ON)
  set(precompiled "${WORK}/first/build/one/CMakeFiles/one.dir/cmake_pch.cxx.pch")
  compile("with a precompiled header" first miss)
  set(compiled "${OBJECT}")
  expect("the header was made, and its text noted" EXISTS "${precompiled}" AND EXISTS "${precompiled}.text")
  compile("with it once more" first hit)
  expect("its object is the compiled one" OBJECT STREQUAL compiled)
  file(REMOVE "${precompiled}")
  compile("the header made again" first hit)
  expect("its object is the first one" OBJECT STREQUAL compiled)
  compile("the header of another checkout" second hit)
  expect("its object is the one of the first" OBJECT STREQUAL compiled)
  # clang names the files of the header from the drive on, and a debugger would open those of the first checkout.
  foreach(checkout first second)
    file(REMOVE_RECURSE "${WORK}/cache") # each compiles it itself
    compile("for a debugger, in the ${checkout} checkout" ${checkout} miss /Z7)
    set(${checkout} "${OBJECT}")
    file(STRINGS "${WORK}/${checkout}/build/one/${one}" names REGEX "one[.]h")
    expect("the object names the header" names MATCHES "one[.]h")
    expect("and no folder" NOT names MATCHES "${checkout}.src")
  endforeach()
  expect("both have the same object" first STREQUAL second)
  file(WRITE "${WORK}/first/src/one.h" "${changed}")
  compile("a header of another text" first miss)
  expect("its object is another one" NOT OBJECT STREQUAL compiled)
  file(WRITE "${precompiled}.text" "")
  compile("a header that nobody noted" first nothing)
endif()

file(REMOVE_RECURSE "${WORK}")
if(WRONG)
  message(FATAL_ERROR "${WRONG} of the lines above are wrong. The compiler cache would compile everything again, or hand out "
    "an object of other sources: docs/reference/SWITCHES.md, \"Compiler cache\".")
endif()
