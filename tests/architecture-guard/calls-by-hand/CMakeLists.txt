# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# A function that a file declares by hand is called without any include, so no reader sees which part it belongs to. The
# linker does: each part of the program is linked with the parts that it may use and no others. This calls, from each
# part, a function of every other one. What is permitted must link; of the rest ForbiddenCalls.cmake expects that the
# linker misses each function by its name.

architecture_guard_parts("${ARCHITECTURE_GUARD_DECLARATION}")

# LLVM's linker stops after twenty missing functions; the others name all. Its form for Windows writes the option in its
# own way and only warns of the other one, so a trial would choose the wrong one.
set(name_all "")
if(CMAKE_CXX_COMPILER_LINKER_ID STREQUAL "LLD")
  if(CMAKE_CXX_COMPILER_LINKER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(name_all LINKER:/errorlimit:0)
  else()
    set(name_all LINKER:--error-limit=0)
  endif()
endif()

# calls_of(<target> <part> <called part>...)
#
# A library <target> that is linked like <part> and calls a function of each <called part>, declared by hand.
function(calls_of target part)
  set(text "")
  set(calls "")
  foreach(called IN LISTS ARGN)
    string(MAKE_C_IDENTIFIER "${called}" called)
    string(APPEND text "void ${called}_is_here();\n")
    string(APPEND calls "  ${called}_is_here();\n")
  endforeach()
  set(source "${CMAKE_CURRENT_BINARY_DIR}/${target}.cpp")
  file(CONFIGURE OUTPUT "${source}" CONTENT "${text}\nvoid ${target}()\n{\n${calls}}\n" @ONLY)
  add_library(${target} SHARED EXCLUDE_FROM_ALL "${source}")
  string(MAKE_C_IDENTIFIER "${part}" name)
  get_target_property(libraries links_${name} LINK_LIBRARIES)
  get_target_property(options links_${name} LINK_OPTIONS)
  if(libraries)
    target_link_libraries(${target} PRIVATE ${libraries})
  endif()
  if(options)
    target_link_options(${target} PRIVATE ${options})
  endif()
endfunction()

# row_of_links(<rows> <part> <target>)
#
# Adds to <rows> what <target>, which stands for <part>, is linked with: read from the target when the build is written,
# so that a link which somebody adds anywhere, at any time, stands there too.
function(row_of_links rows part target)
  set(${rows} "${${rows}}${part} $<JOIN:$<TARGET_PROPERTY:${target},LINK_LIBRARIES>, >\n" PARENT_SCOPE)
endfunction()

add_custom_target(architecture_guard_permitted_calls)
add_custom_target(architecture_guard_forbidden_calls)
set(expected "")
set(links "")
foreach(part IN LISTS PARTS)
  string(MAKE_C_IDENTIFIER "${part}" name)
  calls_of(permitted_${name} "${part}" ${USES_${part}})
  add_dependencies(architecture_guard_permitted_calls permitted_${name})
  row_of_links(links "${part}" links_${name})

  set(others ${PARTS})
  list(REMOVE_ITEM others "${part}" ${USES_${part}})
  calls_of(forbidden_${name} "${part}" ${others})
  target_link_options(forbidden_${name} PRIVATE ${name_all})
  add_dependencies(architecture_guard_forbidden_calls forbidden_${name})
  list(TRANSFORM others REPLACE "[^A-Za-z0-9]" "_")
  list(JOIN others " " others)
  string(APPEND expected "forbidden_${name} ${others}\n")
endforeach()

# What the build links each part with, for the test that compares it with what the program itself reads. The planted row
# is the innermost part's with a link to the next one, added when the row stands already.
list(GET PARTS 0 inner)
list(GET PARTS 1 outer)
string(MAKE_C_IDENTIFIER "${outer}" outer)
calls_of(planted_link "${inner}")
set(planted "")
row_of_links(planted "${inner}" planted_link)
target_link_libraries(planted_link PRIVATE links_${outer})
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/links.txt" CONTENT "${links}")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/planted-link.txt" CONTENT "${planted}")

file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/expected.txt" CONTENT "${expected}" @ONLY)
add_test(NAME architecture-guard-forbidden-calls
  COMMAND "${CMAKE_COMMAND}" "-DBUILD=${CMAKE_BINARY_DIR}" "-DEXPECTED=${CMAKE_CURRENT_BINARY_DIR}/expected.txt"
    -P "${CMAKE_CURRENT_LIST_DIR}/ForbiddenCalls.cmake")
