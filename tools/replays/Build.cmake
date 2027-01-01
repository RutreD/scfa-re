# Builds scfa_replays (README.md) for who starts it by hand, and for the jobs at GitHub, from any folder:
#
#   cmake -P tools/replays/Build.cmake
#   build/replays-tool/scfa_replays --help
#
# It takes half a minute the first time, and does nothing when no source of the program changed. It needs CMake, Ninja
# and a C++ compiler. `scfa test <how> replays` and `scfa profile` do this by themselves. With -DTOOLS=ON before -P it
# first fetches those that this computer lacks or has too old, as the commands of scfa do.

# Engine addition: https://github.com/Draiget/scfa-re/issues/908
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaSmallTool.cmake")

if(TOOLS)
  include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaBringTools.cmake")
  set(tools "ALL cmake" "ALL ninja")
  if(CMAKE_HOST_WIN32) # the others have a compiler of their own
    list(APPEND tools "WINDOWS llvm")
  endif()
  scfa_bring_tools(folders wrong OFF ${tools})
  if(wrong)
    message(FATAL_ERROR "${wrong}\nWith a network, start it once more.")
  endif()
  scfa_tools_first(${folders})
  foreach(folder IN LISTS folders)
    if(folder MATCHES "/tool-llvm-")
      get_filename_component(root "${folder}" DIRECTORY)
      set(ENV{LLVM_ROOT} "${root}")
    endif()
  endforeach()
  execute_process(COMMAND cmake -P "${CMAKE_CURRENT_LIST_FILE}" COMMAND_ERROR_IS_FATAL ANY) # by the CMake that came
  return()
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
scfa_small_tool(program scfa_replays tools/replays "${ROOT}/build/replays-tool")
message(STATUS "${program}")
