# What a configure does with the folder of a downloaded library that has to be made again: one that is as the script made
# it goes, and one that somebody edited is kept under another name. ctest runs it as `kept_edits`:
#
#   cmake -DWORK=<a folder of its own> -P tests/launch/kept-edits.cmake
#
# A copy of cmake/ in WORK gets a libplum of two small files in place of the real one, so nothing is downloaded.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

get_filename_component(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(REMOVE_RECURSE "${WORK}")
file(COPY "${SOURCE}/cmake" DESTINATION "${WORK}")
set(DEPS "${WORK}/dependencies")
set(LIB "${DEPS}/libplum")
set(PATCH "${DEPS}/patches/libplum_scfa_permanent_lease.patch")
file(READ "${SOURCE}/cmake/settings/tools.cmake" SETTINGS)
if(NOT SETTINGS MATCHES "scfa_library\\(libplum RELEASE ([0-9.]+)")
  message(FATAL_ERROR "cmake/settings/tools.cmake has no row for libplum: name another library with a patch here")
endif()
set(RELEASE "${CMAKE_MATCH_1}")

# Packs the library with <text> in its second file and pins that archive.
function(pin text)
  set(folder "${WORK}/pack/libplum-${RELEASE}")
  file(WRITE "${folder}/src/plum.c" "one\ntwo\nthree\n")
  file(WRITE "${folder}/src/other.c" "${text}\n")
  file(MAKE_DIRECTORY "${DEPS}/.downloads")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${WORK}/libplum.tar.gz" "libplum-${RELEASE}"
    WORKING_DIRECTORY "${WORK}/pack" COMMAND_ERROR_IS_FATAL ANY)
  file(SHA256 "${WORK}/libplum.tar.gz" digest)
  string(REGEX MATCH "scfa_library\\(libplum RELEASE.*" rest "${SETTINGS}")
  string(REGEX MATCH "SHA256 any ([0-9a-f]+)" old "${rest}")
  string(REPLACE "${CMAKE_MATCH_1}" "${digest}" settings "${SETTINGS}")
  file(WRITE "${WORK}/cmake/settings/tools.cmake" "${settings}")
  string(REPLACE "https://github.com/paullouisageneau/libplum/archive/refs/tags/v<release>.tar.gz"
    "file://${WORK}/libplum.tar.gz" settings "${settings}")
  file(WRITE "${WORK}/cmake/settings/tools.cmake" "${settings}")
endfunction()

# Writes the patch, which makes <line> of the second line.
function(patch line)
  file(WRITE "${PATCH}" "--- a/src/plum.c\n+++ b/src/plum.c\n@@ -1,3 +1,3 @@\n one\n-two\n+${line}\n three\n")
endfunction()

# Runs the script. <line> is what the patch must have made of the second line, and <kept> how many folders are kept then.
function(update what line kept)
  execute_process(COMMAND "${CMAKE_COMMAND}" -DSCFA_DEPENDENCIES_ONLY=libplum -DSCFA_CACHE_DIR=OFF
    -P "${WORK}/cmake/ScfaDependencies.cmake" RESULT_VARIABLE status OUTPUT_VARIABLE text ERROR_VARIABLE text)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${what}: it ended with ${status}:\n${text}")
  endif()
  file(READ "${LIB}/src/plum.c" made)
  if(NOT made STREQUAL "one\n${line}\nthree\n")
    message(SEND_ERROR "${what}: plum.c is\n${made}")
  endif()
  file(GLOB folders "${DEPS}/.downloads/libplum.kept-????????")
  list(LENGTH folders count)
  if(NOT count EQUAL kept)
    message(SEND_ERROR "${what}: ${count} folders are kept and not ${kept}\n${text}")
  endif()
  if(text MATCHES "is kept as" AND kept EQUAL before)
    message(SEND_ERROR "${what}: it tells of a kept folder, and there is no new one:\n${text}")
  endif()
  set(before ${kept} PARENT_SCOPE)
  set(KEPT "${folders}" PARENT_SCOPE)
endfunction()

set(before 0)
pin(first)
patch(TWO)
update("a new folder" TWO 0)
update("nothing changed" TWO 0)
patch(ZWEI)
update("a new patch, no edit" ZWEI 0)
pin(second)
update("a new archive, no edit" ZWEI 0)

file(APPEND "${LIB}/src/other.c" "mine\n")
file(WRITE "${LIB}/src/new.c" "mine\n")
update("an edit alone" ZWEI 0)
patch(DEUX)
update("a new patch after an edit" DEUX 1)
file(READ "${KEPT}/src/other.c" edited)
if(NOT edited STREQUAL "second\nmine\n" OR NOT EXISTS "${KEPT}/src/new.c")
  message(SEND_ERROR "the kept folder has not the edits: ${edited}")
endif()
if(EXISTS "${LIB}/src/new.c")
  message(SEND_ERROR "the new folder has a file of the old one")
endif()

file(APPEND "${LIB}/src/other.c" "mine again\n")
pin(third)
update("a new archive after an edit" DEUX 2)

file(REMOVE "${LIB}/.scfa-tree")
patch(DOS)
update("a folder from before the record" DOS 3)
file(REMOVE_RECURSE "${WORK}")
