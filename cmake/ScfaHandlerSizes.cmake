# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
# Added in our engine implementation.
#
#   scfa_check_handler_sizes(<program>)   each link of <program> for Linux or Android with a profile fails when an
#                                         instruction of the Lua interpreter has grown
#
# GUARDED(speed): the look at each program.
#   Why: an instruction ends in a jump to the next one's function (src/lua/LuaExecuteTail.inl). With a profile the
#     compiler guesses which one follows and copies it in, one into the other, unless the row interpreter-jumps of
#     cmake/settings/fast.cmake and the attribute noinline keep it from that. Nothing else shows it: the results are the
#     same, and the game is slower.
#   Evidence: copied into each other, the three below had 3,503 to 16,453 bytes, and a game with AIs took 6 % more
#     instructions than with 41 bytes each.
#   Guard: https://github.com/Draiget/scfa-re/blob/master/tests/launch/EffectRules.cpp keeps it in place.
#   To change it: a new name goes into the list below.
#   Not looked at: Windows, where the names are in the .pdb alone, and macOS, whose programs hold no sizes. Both have the
#     same row and the same attribute, and Android's ARM64 programs are compiled with the profile of macOS.

include("${CMAKE_CURRENT_LIST_DIR}/ScfaPolicy.cmake" NO_POLICY_SCOPE)

function(scfa_check_handler_sizes program)
  if(NOT SCFA_PLATFORM_LINUX OR NOT "PROFILE" IN_LIST SCFA_SWITCHES_ON) # Android too
    return()
  endif()
  set(script "${PROJECT_SOURCE_DIR}/cmake/ScfaHandlerSizes.cmake")
  add_custom_command(TARGET ${program} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:${program}>" "-DNM=${CMAKE_NM}" -P "${script}"
    COMMENT "Checking ${program}: the Lua interpreter's instructions are small"
    VERBATIM)
  set_property(TARGET ${program} APPEND PROPERTY LINK_DEPENDS "${script}")
endfunction()

if(NOT CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  return()
endif()

# ---- The look at one program ----

set(most 256) # bytes; the largest of the three has 41
get_filename_component(own "${PROGRAM}" NAME)
execute_process(COMMAND "${NM}" -S "${PROGRAM}" OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
foreach(handler IN ITEMS LeanTailMove LeanTailLoadK LeanTailJmp)
  string(LENGTH "${handler}" length)
  if(NOT symbols MATCHES "[0-9a-f]+ ([0-9a-f]+) [tT] _ZL?${length}${handler}P")
    message(FATAL_ERROR "${own}: cmake/ScfaHandlerSizes.cmake no longer finds the function ${handler} "
      "(src/lua/LuaExecuteTail.inl). Give it the new name.")
  endif()
  math(EXPR size "0x${CMAKE_MATCH_1}")
  if(size GREATER most)
    message(FATAL_ERROR "${own}: ${handler}, an instruction of the Lua interpreter, has ${size} bytes in place of about "
      "40: the compiler has copied the next ones into it, and unit scripts are slower. Look whether the row "
      "interpreter-jumps of cmake/settings/fast.cmake still reaches src/lua/LuaObject.cpp, and whether the functions "
      "of src/lua/LuaExecuteTail.inl are still noinline.")
  endif()
endforeach()
