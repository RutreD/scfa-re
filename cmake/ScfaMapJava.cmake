# Puts the Java that FAF's map generator runs with into a folder, as the Android app packs it: LIBRARY map-java of
# cmake/settings/tools.cmake. https://github.com/Draiget/scfa-re/issues/940
#
#   cmake -DABI=<arm64-v8a|x86_64> -DFOLDER=<folder> -P cmake/ScfaMapJava.cmake
#
# <folder>/libscfa_java.so is the program `java`, which Android starts only from among the app's libraries, and
# <folder>/runtime the rest of it. android/app/build.gradle.kts calls it before it builds the app.

include("${CMAKE_CURRENT_LIST_DIR}/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/ScfaDownloads.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ScfaTools.cmake")

if(ABI STREQUAL "arm64-v8a")
  set(programs bin-arm64)
elseif(ABI STREQUAL "x86_64")
  set(programs bin-x86_64)
endif()
if(NOT programs OR NOT FOLDER)
  message(FATAL_ERROR
    "Say for what and where to: cmake -DABI=<arm64-v8a|x86_64> -DFOLDER=<folder> -P cmake/ScfaMapJava.cmake")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}" DIRECTORY)
if(NOT SCFA_DEPENDENCIES_DIR)
  set(SCFA_DEPENDENCIES_DIR "${root}/dependencies")
endif()

# What the app needs of it. The generator draws no text, and this libfreetype.so is aligned for memory pages of 4 KB.
# Only the debugger and Java agents need libtinyiconv.so, whose license legal/ does not have.
set(wanted "^(\\./)?(bin/java|release|(lib|legal|conf)/.+)$")
string(CONCAT unwanted "^(\\./)?lib/(fonts/.*|(.*/)?(ct\\.sym|jexec|jspawnhelper|"
  "lib(fontmanager|freetype|instrument|jdwp|tinyiconv)\\.so))$")

file(REMOVE_RECURSE "${FOLDER}") # an older one may have had files that this one has not
file(MAKE_DIRECTORY "${FOLDER}/runtime")
foreach(name IN ITEMS universal ${programs})
  scfa_library_of(java ${name})
  scfa_use_download("map-java-${name}" "${java_FILE}" "${java_SHA256}")
  scfa_download(archive "${java_FILE}" "${java_SHA256}" ${java_URLS})
  if(NOT archive)
    message(FATAL_ERROR "Java for the map generator could not be downloaded:${archive_failure}")
  endif()
  # Files alone: each link in legal/ stands for a license that java.base has, and Windows makes links only for some.
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tvf "${archive}" OUTPUT_VARIABLE entries COMMAND_ERROR_IS_FATAL ANY)
  string(REPLACE "\n" ";" entries "${entries}")
  set(files "")
  foreach(entry IN LISTS entries)
    # Mode, links, owner, group, size, day, month, time or year, name.
    if(entry MATCHES "^-[^ ]+ +[0-9]+ +[^ ]+ +[^ ]+ +[0-9]+ +[^ ]+ +[^ ]+ +[^ ]+ (.+)$")
      set(file "${CMAKE_MATCH_1}")
      if(file MATCHES "${wanted}" AND NOT file MATCHES "${unwanted}")
        string(APPEND files "${file}\n")
      endif()
    endif()
  endforeach()
  file(WRITE "${FOLDER}/files" "${files}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${archive}" --touch "--files-from=${FOLDER}/files"
                  WORKING_DIRECTORY "${FOLDER}/runtime" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
file(REMOVE "${FOLDER}/files")
# Some files in the archive are only for reading, and the app's next build has to write over them.
file(CHMOD_RECURSE "${FOLDER}" FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
     DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
if(EXISTS "${FOLDER}/runtime/bin/java")
  file(RENAME "${FOLDER}/runtime/bin/java" "${FOLDER}/libscfa_java.so")
  file(REMOVE_RECURSE "${FOLDER}/runtime/bin")
endif()
foreach(file IN ITEMS libscfa_java.so runtime/lib/modules runtime/lib/server/libjvm.so runtime/lib/libjli.so)
  if(NOT EXISTS "${FOLDER}/${file}")
    message(FATAL_ERROR "The archives of LIBRARY map-java in cmake/settings/tools.cmake have no ${file}")
  endif()
endforeach()
