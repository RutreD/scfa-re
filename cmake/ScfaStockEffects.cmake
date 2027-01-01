# Puts the effect files of FAF's game into a folder, for the tests that apply our changes to them (tests/StockEffects.h):
# LIBRARY faf-effects of cmake/settings/tools.cmake. https://github.com/Draiget/scfa-re/issues/1271
#
#   cmake -DFOLDER=<folder> -P cmake/ScfaStockEffects.cmake    then run the tests with SCFA_STOCK_FX_DIR=<folder>

include("${CMAKE_CURRENT_LIST_DIR}/ScfaPolicy.cmake" NO_POLICY_SCOPE)
include("${CMAKE_CURRENT_LIST_DIR}/ScfaDownloads.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ScfaTools.cmake")

if(NOT FOLDER)
  message(FATAL_ERROR "Say where to: cmake -DFOLDER=<folder> -P cmake/ScfaStockEffects.cmake")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}" DIRECTORY)
if(NOT SCFA_DEPENDENCIES_DIR)
  set(SCFA_DEPENDENCIES_DIR "${root}/dependencies")
endif()
foreach(name IN ITEMS mesh.fx terrain.fx water2.fx particle.fx frame.fx)
  scfa_library_of(effect ${name})
  scfa_use_download("faf-effects-${name}" "${effect_FILE}" "${effect_SHA256}")
  scfa_download(file "${effect_FILE}" "${effect_SHA256}" ${effect_URLS})
  if(NOT file)
    message(FATAL_ERROR "${name} of FAF's game could not be downloaded:${file_failure}")
  endif()
  configure_file("${file}" "${FOLDER}/${name}" COPYONLY)
endforeach()
message(STATUS "The effect files of FAF's game ${effect_RELEASE} are in ${FOLDER}")
