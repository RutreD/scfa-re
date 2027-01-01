# What tools/release/Release.cmake does with whole packages: which files in them it looks at, and what it refuses. With
# small packages of the test's own, and the real program. ReleaseCheckTests.cpp has the checks of a single file. ctest
# runs it as `release_files`:
#
#   cmake -DWORK=<a folder of its own> -P tests/launch/release-files.cmake
#
# It uses no network and writes some kB into WORK, and the program of the checks into build/release-tool.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

set(TAG 2026.11.016)
set(DIRTY ${TAG}-51b37d2-dirty)
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/packages")

# Makes the program <file> of a game that says <version>. The label in a program ends with a zero, which CMake writes in no
# text: an archive that is not packed has zeros behind each file.
function(make_game file version)
  file(WRITE "${WORK}/label" "scfa-re, Draiget & contributors, build ${version} x64")
  get_filename_component(folder "${file}" DIRECTORY)
  file(MAKE_DIRECTORY "${folder}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${file}" label WORKING_DIRECTORY "${WORK}"
    COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# Makes the package <name> of the files after it, in the folder <content>.
function(make_package name content)
  set(how czf)
  set(form "")
  if(name MATCHES "\\.(zip|apk)$")
    set(how cf)
    set(form --format=zip)
  endif()
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar ${how} "${WORK}/packages/${name}" ${form} -- ${ARGN}
    WORKING_DIRECTORY "${content}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# The check has to end with <wanted> and to say <text>.
function(expect what wanted text)
  execute_process(COMMAND "${CMAKE_COMMAND}" -P "${ROOT}/tools/release/Release.cmake" ${ARGN}
    WORKING_DIRECTORY "${WORK}/packages" RESULT_VARIABLE status OUTPUT_VARIABLE said ERROR_VARIABLE said)
  if(NOT status EQUAL wanted OR NOT "${said}" MATCHES "${text}")
    message(SEND_ERROR "${what}: ended with ${status} and not with ${wanted}, or does not say \"${text}\":\n${said}")
  endif()
endfunction()

# A package for each system that has no version resource, each with files that are no game.
foreach(version IN ITEMS ${TAG} ${DIRTY})
  set(made "${WORK}/${version}")
  make_game("${made}/linux/ForgedAlliance" ${version})
  make_game("${made}/android/lib/arm64-v8a/libscfa_client.so" ${version})
  file(WRITE "${made}/android/classes.dex" "x")
  set(app "Forged Alliance.app/Contents/MacOS")
  make_game("${made}/mac/${app}/scfa_client" ${version})
  file(WRITE "${made}/mac/${app}/ForgedAlliance" "#!/bin/bash\n") # the script that starts the game there
  make_package(${version}-linux-x64.tar.gz "${made}/linux" ./ForgedAlliance)
  make_package(${version}-android-arm64.apk "${made}/android" lib classes.dex)
  make_package(${version}-macos-arm64.zip "${made}/mac" "Forged Alliance.app")
endforeach()

expect("a package for each system" 0 "libscfa_client\\.so.*scfa_client" version ${TAG}
  ${TAG}-linux-x64.tar.gz ${TAG}-android-arm64.apk ${TAG}-macos-arm64.zip)
foreach(package IN ITEMS linux-x64.tar.gz android-arm64.apk macos-arm64.zip)
  expect("changed sources in ${package}" 1 "${DIRTY}" version ${TAG} ${DIRTY}-${package})
endforeach()
expect("one wrong package among right ones" 1 "${DIRTY}-macos" version ${TAG}
  ${TAG}-linux-x64.tar.gz ${DIRTY}-macos-arm64.zip ${TAG}-android-arm64.apk)

# A game by another name, and a Mac app with only its script, are not passed over.
make_game("${WORK}/other/renamed.exe" ${TAG})
make_package(other.zip "${WORK}/other" renamed.exe)
expect("no game in it" 1 "other\\.zip has no game program" version ${TAG} other.zip)
make_package(script.zip "${WORK}/${TAG}/mac" "${app}/ForgedAlliance")
expect("only a script in it" 1 "script\\.zip has no game program" version ${TAG} script.zip)
file(WRITE "${WORK}/packages/half.zip" "PK")
expect("a package that was cut off" 1 "half\\.zip" version ${TAG} half.zip)

# The data of the engine is in the programs for Windows, and not beside them.
expect("a package for Windows without the game" 1 "other\\.zip: has no main_x64\\.exe or main\\.exe" embedded-data other.zip)
make_game("${WORK}/loose/main_x64.exe" ${TAG})
file(WRITE "${WORK}/loose/scfa/lua/one.lua" "x")
file(WRITE "${WORK}/loose/scfa-ui.nx2" "x")
make_package(loose.zip "${WORK}/loose" main_x64.exe scfa scfa-ui.nx2)
expect("data beside the game" 1 "loose\\.zip: carries scfa/, scfa-ui\\.nx2 next to the exe" embedded-data loose.zip)
make_package(empty.zip "${WORK}/loose" main_x64.exe)
expect("no data in the game" 1 "empty\\.zip: main_x64\\.exe" embedded-data empty.zip)

# The gate has a number of its own for "no", so that a job tells it from a check that broke.
set(replays "")
foreach(id RANGE 1 10)
  list(APPEND replays "{\"id\": ${id}, \"verdict\": \"pass\"}")
endforeach()
list(JOIN replays ", " replays)
file(WRITE "${WORK}/packages/good.json" "{\"replays\": [${replays}]}")
string(REPLACE "\"pass\"" "\"desync\"" replays "${replays}")
file(WRITE "${WORK}/packages/bad.json" "{\"replays\": [${replays}]}")
expect("a good report" 0 "" parity-gate good.json)
expect("a report with new desyncs" 3 "" parity-gate bad.json)
expect("no report" 1 "none\\.json" parity-gate none.json)

expect("a word that is no check" 1 "There is no check 'versions'" versions ${TAG})
expect("no package" 1 "needs 2 words or more" version ${TAG})
file(REMOVE_RECURSE "${WORK}")
