# A changed, added, renamed or removed file of data/scfa reaches the folder beside the built game, also when nothing else
# has changed: with the real Ninja and the functions of cmake/ScfaDataFolder.cmake. ctest runs it as `data_folder`:
#
#   cmake -DBUILD=<a configured build folder> -DWORK=<a folder of its own> -P tests/launch/data-folder.cmake
#
# It builds a few times and writes some kB, all of them into WORK. Nothing is compiled.
# https://github.com/Draiget/scfa-re/issues/1205
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

get_filename_component(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
load_cache("${BUILD}" READ_WITH_PREFIX THE_ CMAKE_MAKE_PROGRAM)
file(REMOVE_RECURSE "${WORK}")
set(MADE "${WORK}/build")
set(DATA "${WORK}/data/scfa")

# `game` stands for the program: it is made once, and no Lua file is an input of it. `packed` stands for the archive inside
# the Windows program, which takes the same list.
file(WRITE "${WORK}/CMakeLists.txt" "cmake_minimum_required(VERSION ${CMAKE_VERSION})\nproject(DataFolder LANGUAGES NONE)\n"
  "include(\"${SOURCE}/cmake/ScfaDataFolder.cmake\")\n" [[
add_custom_command(OUTPUT game.bin COMMAND "${CMAKE_COMMAND}" -E touch game.bin)
add_custom_target(game ALL DEPENDS game.bin)
scfa_stage_data_folder(game "${CMAKE_BINARY_DIR}")
scfa_files_and_their_names(inputs "${PROJECT_SOURCE_DIR}/data/scfa")
add_custom_command(OUTPUT packed.txt COMMAND "${CMAKE_COMMAND}" -E echo x >> packed.txt DEPENDS ${inputs})
add_custom_target(packed ALL DEPENDS packed.txt)
]])
file(WRITE "${DATA}/lua/one.lua" "one\n")
file(WRITE "${DATA}/lua/ui/two.lua" "two\n")
file(WRITE "${DATA}/effects/three.fx" "three\n")

set(times 0)
function(build what)
  execute_process(COMMAND "${CMAKE_COMMAND}" --build "${MADE}" RESULT_VARIABLE status OUTPUT_VARIABLE text
    ERROR_VARIABLE text)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${what}: the build ended with ${status}:\n${text}")
  endif()
  # Both folders hold the same files with the same text.
  foreach(side wanted there)
    set(folder "${DATA}")
    if(side STREQUAL "there")
      set(folder "${MADE}/scfa")
    endif()
    file(GLOB_RECURSE files RELATIVE "${folder}" "${folder}/*")
    set(${side} "")
    foreach(file IN LISTS files)
      file(SHA256 "${folder}/${file}" digest)
      string(APPEND ${side} "  ${file} ${digest}\n")
    endforeach()
  endforeach()
  if(NOT there STREQUAL wanted)
    message(SEND_ERROR "${what}: beside the program stand\n${there}and not\n${wanted}")
  endif()
  math(EXPR times "${times} + 1")
  file(STRINGS "${MADE}/packed.txt" packed)
  list(LENGTH packed packed)
  if(NOT packed EQUAL times)
    message(SEND_ERROR "${what}: the archive inside the program was made ${packed} times and not ${times}")
  endif()
  set(times "${times}" PARENT_SCOPE)
endfunction()

execute_process(COMMAND "${CMAKE_COMMAND}" -G Ninja "-DCMAKE_MAKE_PROGRAM=${THE_CMAKE_MAKE_PROGRAM}" -S "${WORK}"
  -B "${MADE}" OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
build("the first build")
file(WRITE "${DATA}/lua/one.lua" "another one\n")
build("a file was edited")
file(REMOVE "${DATA}/effects/three.fx")
build("a file was deleted")
file(RENAME "${DATA}/lua/ui/two.lua" "${DATA}/lua/ui/renamed.lua")
build("a file was renamed")
# It keeps its old time, as one from an archive or of another folder does.
file(COPY "${SOURCE}/LICENSE" DESTINATION "${DATA}/lua")
build("an older file was added")

file(REMOVE_RECURSE "${MADE}/scfa")
math(EXPR times "${times} - 1") # no file of the project was changed, so the archive is not made again
build("the copy was deleted")

execute_process(COMMAND "${CMAKE_COMMAND}" --build "${MADE}" OUTPUT_VARIABLE text COMMAND_ERROR_IS_FATAL ANY)
if(NOT text MATCHES "no work to do")
  message(SEND_ERROR "nothing was changed, and yet the build did something:\n${text}")
endif()
