# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# Whether the build takes the same parts from a declaration as the program, whatever stands in its comments and duties,
# compiles whatever the reader of C++ reads, and leaves no test out for its name.

set(declaration "${CMAKE_CURRENT_BINARY_DIR}/architecture.module")
file(WRITE "${declaration}" [=[
module m
duty   One; two [three; four
layer  x # five; six \
use    x/c
part   x/a
duty   Seven]; eight \
use    x/b
part   x/b
]=])
architecture_guard_parts("${declaration}")
set(found "${PARTS}|${USES_x/a}|${USES_x/b}")
if(NOT found STREQUAL "x/a;x/b|x/c;x/b|x/c")
  message(FATAL_ERROR "The build takes other parts from ${declaration}: ${found}")
endif()

set(folder "${CMAKE_CURRENT_BINARY_DIR}/part")
set(sources c cc cpp cppm cxx m mm)
set(headers h hh hpp hxx inc inl ipp)
foreach(ending IN LISTS sources headers ITEMS txt)
  file(WRITE "${folder}/a.${ending}" "")
endforeach()
architecture_guard_code("${folder}")
set(expected "${sources};${headers}")
list(TRANSFORM expected PREPEND "${folder}/a.")
if(NOT "${SOURCES};${HEADERS}" STREQUAL expected)
  message(FATAL_ERROR "The build takes other files than the reader of C++: ${SOURCES};${HEADERS}")
endif()

set(folder "${CMAKE_CURRENT_BINARY_DIR}/tests")
foreach(file IN ITEMS a/OneTests.cpp a/OneTests.cc a/OneTest.cpp a/One.h Two.cpp TwoTests.cpp notes.txt)
  file(WRITE "${folder}/${file}" "")
endforeach()
architecture_guard_tests("${folder}")
set(expected Two.cpp a/OneTest.cpp a/OneTests.cc TwoTests.cpp a/OneTests.cpp)
list(TRANSFORM expected PREPEND "${folder}/")
if(NOT "${NO_TESTS};${TESTS}" STREQUAL expected)
  message(FATAL_ERROR "The build leaves out or takes other tests: ${NO_TESTS};${TESTS}")
endif()
