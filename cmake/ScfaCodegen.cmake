# What every library and program of the engine takes, each static library under cmake/deps too (zlib and the image codecs
# get the same rules, so that no object differs by accident): the rows of cmake/settings that are FOR engine and FOR
# programs. The engine's own sources take those FOR own as well.
#
# The MSVC build of the shipped game gets its results with /fp:precise, /arch:SSE2 on x86 and the x87 helpers in
# src/legacy/math. clang has to be held to the same code, which cmake/settings/exact.cmake does:
#
#  - /fp:precise without contraction. clang's precise model contracts a*b+c into FMA where the target has it; MSVC's
#    /fp:precise never does.
#
#  - Math library calls stay calls. With the functions recognised as builtins, LLVM folds them on constant arguments with
#    the compiler's own libm, rewrites pow(x, 2.0) to x*x and pow(2.0, x) to exp2, and - because it then treats them as not
#    reading memory - may move them across the _controlfp calls that set the precision. The game's results come from the
#    x87 bodies of the original's CRT at 24 bits (pow(21.4163856f, 2) is not x*x there), so the transcendental functions
#    are not builtins. Exact functions (fabs, floor, ceil, trunc, fmod, ldexp, ...) are unaffected and keep their builtins.
#
#  - x86: sqrt is a CRT call as well, the clang counterpart of platform/X87SqrtCall.h's `#pragma function(sqrt)`. These
#    options are what hold it: with them, clang reports that pragma as ignored (-Wignored-pragma-intrinsic). Under the
#    sim's _PC_24 control word the CRT's fsqrt rounds to 24 bits where an inlined sqrtsd would not. x64 keeps sqrt inline:
#    MSVC x64 inlines sqrtsd too.
#
#  - Undefined behaviour MSVC does not exploit stays unexploited: no type-based alias analysis, wrapping signed overflow,
#    null checks kept, no forward-progress assumption for loops, and no "unreachable" after a missing return. A float
#    outside the range of its integer gives the nearest integer and NaN gives 0, on every system. The original's code gives
#    0x80000000 there (cvttss2si), so code that must match it calls fa::TruncateToInt.

add_library(scfa_codegen INTERFACE)

# Sets <out> to what is compiled in the source folder <dir> and those below it, without the code of other projects.
function(_scfa_own_targets out dir)
  get_property(all DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
  set(own "")
  foreach(target IN LISTS all)
    get_target_property(type ${target} TYPE)
    if(type MATCHES "^(EXECUTABLE|(STATIC|SHARED|MODULE|OBJECT)_LIBRARY)$")
      list(APPEND own ${target})
    endif()
  endforeach()
  get_property(folders DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(folder IN LISTS folders)
    foreach(others "${PROJECT_SOURCE_DIR}/cmake/deps" "${PROJECT_SOURCE_DIR}/dependencies" "${SCFA_DEPENDENCIES_DIR}")
      cmake_path(IS_PREFIX others "${folder}" NORMALIZE is_theirs)
      if(is_theirs)
        break()
      endif()
    endforeach()
    if(NOT is_theirs)
      _scfa_own_targets(below "${folder}")
      list(APPEND own ${below})
    endif()
  endforeach()
  set(${out} "${own}" PARENT_SCOPE)
endfunction()

# Every build of a program or library of ours first looks whether the commands have the options of cmake/settings, on
# whatever way they were set. For the project's last line, when all of them are there.
function(scfa_check_settings)
  list(JOIN SCFA_SETTINGS_PLACE "+" place)
  list(JOIN SCFA_SWITCHES_ON "+" on)
  scfa_glob_pattern(pattern "${PROJECT_SOURCE_DIR}")
  file(GLOB files CONFIGURE_DEPENDS "${pattern}/cmake/settings/*.cmake")
  set(stamp "${CMAKE_BINARY_DIR}/settings-checked.stamp")
  add_custom_command(OUTPUT "${stamp}"
    COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}" "-DPLACE=${place}" "-DON=${on}"
            "-DPROFILE=${SCFA_PGO_PROFILE_USED}" "-DPROFILE_NAMES=${SCFA_PGO_NAMES_USED}" "-DSOURCE=${PROJECT_SOURCE_DIR}"
            -P "${PROJECT_SOURCE_DIR}/cmake/ScfaCheckSettings.cmake"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS "${PROJECT_SOURCE_DIR}/cmake/ScfaCheckSettings.cmake" "${PROJECT_SOURCE_DIR}/cmake/ScfaSettings.cmake"
            ${files} "${CMAKE_BINARY_DIR}/compile_commands.json"
    COMMENT "Checking the settings of the engine"
    VERBATIM)
  add_custom_target(engine_check DEPENDS "${stamp}")
  _scfa_own_targets(targets "${PROJECT_SOURCE_DIR}")
  foreach(target IN LISTS targets)
    add_dependencies(${target} engine_check)
  endforeach()
  if(SCFA_PGO_PROFILE_USED)
    _scfa_check_profile()
  endif()
endfunction()

# Each build of the game or a server that uses a profile says when it no longer fits the code (cmake/ScfaPgoShare.cmake).
# It compiles one source in 64 a second time, so only the programs that players and servers run wait for it, and the tests
# that start one of them.
function(_scfa_check_profile)
  set(stamp "${CMAKE_BINARY_DIR}/profile-checked.stamp")
  add_custom_command(OUTPUT "${stamp}"
    COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}" -DSCFA_PGO_WHILE_BUILDING=ON
            -P "${PROJECT_SOURCE_DIR}/cmake/ScfaPgoShare.cmake"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPFILE "${stamp}.d" # the .matches, and git's list of what was checked out, so that new commits are looked at too
    DEPENDS "${PROJECT_SOURCE_DIR}/cmake/ScfaPgoShare.cmake" "${SCFA_PGO_PROFILE_STORED}"
            "${CMAKE_BINARY_DIR}/compile_commands.json"
    COMMENT "Checking whether the game's profile still fits the code"
    VERBATIM)
  add_custom_target(profile_check DEPENDS "${stamp}")
  foreach(target IN ITEMS scfa_main scfa_client headless server scfa_server)
    if(TARGET ${target})
      add_dependencies(${target} profile_check)
    endif()
  endforeach()
endfunction()
add_library(scfa::codegen ALIAS scfa_codegen)

scfa_options_for(_scfa_options compile engine)
target_compile_options(scfa_codegen INTERFACE ${_scfa_options})

if(SCFA_PLATFORM_POSIX)
  # What a C++ command gets from the toolchain, the directory's own options and this file, in order, one option a line:
  # codegen-CXX.txt.
  # - Read by: cmake/ScfaCheckX87Commands.cmake, which allows the software x87 these and the options of
  #   cmake/ScfaX87Codegen.cmake only.
  # - Not for a multi-configuration generator: the file would differ between its configurations.
  get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(NOT _multi_config)
    get_directory_property(_everywhere COMPILE_OPTIONS)
    get_target_property(_options scfa_codegen INTERFACE_COMPILE_OPTIONS)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _config)
    separate_arguments(_flags NATIVE_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_config}}")
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/codegen-$<COMPILE_LANGUAGE>.txt"
         CONTENT "$<$<COMPILE_LANGUAGE:CXX>:$<JOIN:${_flags};${_everywhere};${_options},\n>>\n")
  endif()
endif()

scfa_options_for(_scfa_options link programs)
target_link_options(scfa_codegen INTERFACE ${_scfa_options})
