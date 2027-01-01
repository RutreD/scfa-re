# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# FlatBuffers for the part that keeps facts, and for no other: its headers, and the C++ of KeptFacts.fbs, which its
# schema compiler makes while the guard is built. CMakeLists.txt of the guard includes this with the part as `part_target`.
#
# https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#a-store

# architecture_guard_flatbuffers(<out>)
#
# Sets <out> to the folder of the library that cmake/settings/tools.cmake pins, fetched when it is not there.
function(architecture_guard_flatbuffers out)
  set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../../../..")
  set(SCFA_DEPENDENCIES_ONLY flatbuffers)
  include("${root}/cmake/ScfaDependencies.cmake")
  scfa_library_folder(folder ours flatbuffers SCFA_FLATBUFFERS_DIR)
  if(NOT EXISTS "${folder}/include/flatbuffers/flatbuffers.h")
    message(FATAL_ERROR "Dependencies: flatbuffers not found in ${folder}")
  endif()
  set(${out} "${folder}" PARENT_SCOPE)
endfunction()

architecture_guard_flatbuffers(flatbuffers)

file(GLOB flatc_sources CONFIGURE_DEPENDS "${flatbuffers}/src/*.cpp" "${flatbuffers}/include/codegen/*.cc"
  "${flatbuffers}/grpc/src/compiler/*.cc")
list(FILTER flatc_sources EXCLUDE REGEX "/flathash\\.cpp$") # a program of its own
add_executable(architecture_guard_flatc EXCLUDE_FROM_ALL ${flatc_sources})
target_compile_features(architecture_guard_flatc PRIVATE cxx_std_17)
target_include_directories(architecture_guard_flatc SYSTEM PRIVATE "${flatbuffers}/include" "${flatbuffers}/grpc")
set_target_properties(architecture_guard_flatc PROPERTIES COMPILE_WARNING_AS_ERROR OFF) # nobody here changes its code
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(architecture_guard_flatc PRIVATE /EHsc)
endif()

set(schema "${CMAKE_CURRENT_LIST_DIR}/../schema/KeptFacts.fbs")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/kept-facts")
add_custom_command(OUTPUT "${generated}/KeptFacts_generated.h"
  # By its file: the toolchains name a system, and CMake does not take a target as a command then.
  COMMAND "$<TARGET_FILE:architecture_guard_flatc>" --cpp --cpp-std c++17 --scoped-enums --warnings-as-errors -o "${generated}"
    "${schema}"
  DEPENDS "${schema}" architecture_guard_flatc
  COMMENT "Making the C++ of KeptFacts.fbs" VERBATIM)
target_sources(${part_target} PRIVATE "${generated}/KeptFacts_generated.h")
target_include_directories(${part_target} SYSTEM PRIVATE "${flatbuffers}/include" "${generated}")
