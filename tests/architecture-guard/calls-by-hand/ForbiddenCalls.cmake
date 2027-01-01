# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# Links each library of forbidden calls and expects the linker to miss each of their functions, by its name. BUILD is
# the build of the tests, EXPECTED a row for each library: its target, and the parts whose functions it calls.

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

# Sets <out> to whether the linker says in <step> that it misses the function of <part>.
function(is_missed out step part)
  set(${out} OFF PARENT_SCOPE)
  if(step MATCHES "[^A-Za-z0-9_]${part}_is_here[^A-Za-z0-9_]")
    set(${out} ON PARENT_SCOPE)
  endif()
endfunction()

# As LLVM and GNU, Apple and Microsoft write it. The name of one part can be the end or the beginning of another one.
foreach(said IN ITEMS "undefined symbol: a_b_is_here()" "undefined reference to `a_b_is_here()'"
    "  \"a_b_is_here()\", referenced from:" "symbol \"void __cdecl a_b_is_here(void)\" (?a_b_is_here@@YAXXZ)")
  is_missed(whole "${said}" a_b)
  is_missed(ending "${said}" b)
  string(REPLACE a_b_is_here a_b_is_here_not said "${said}")
  is_missed(beginning "${said}" a_b)
  if(NOT whole OR ending OR beginning)
    message(FATAL_ERROR "A part is taken for another one: ${whole} ${ending} ${beginning} in ${said}")
  endif()
endforeach()

execute_process(COMMAND "${CMAKE_COMMAND}" --build "${BUILD}" --target architecture_guard_forbidden_calls -- -k 0
  OUTPUT_VARIABLE said ERROR_VARIABLE said RESULT_VARIABLE status)
if(status EQUAL 0)
  message(FATAL_ERROR "Every forbidden call was linked.")
endif()

# Ninja tells each step that failed as a block that begins with its file.
string(REPLACE ";" "," said "${said}")
string(REGEX REPLACE "\nFAILED: " ";" steps "\n${said}")
file(STRINGS "${EXPECTED}" rows)
set(linked "")
set(missed 0)
foreach(row IN LISTS rows)
  separate_arguments(row UNIX_COMMAND "${row}")
  list(POP_FRONT row target)
  set(step "")
  foreach(each IN LISTS steps)
    if(each MATCHES "^[^\n]*[/ ](lib)?${target}\\.") # libforbidden_x.so, forbidden_x.dll
      set(step "${each}")
    endif()
  endforeach()
  foreach(part IN LISTS row)
    is_missed(is_there "${step}" "${part}")
    if(is_there)
      math(EXPR missed "${missed} + 1")
    else()
      string(APPEND linked "\n  ${target}: ${part}")
    endif()
  endforeach()
endforeach()
if(linked)
  message("${said}")
  message(FATAL_ERROR "The linker did not miss the functions of these parts:${linked}")
endif()
if(missed EQUAL 0)
  message(FATAL_ERROR "No call was tried.")
endif()
message(STATUS "The linker missed the function of each of ${missed} forbidden calls.")
