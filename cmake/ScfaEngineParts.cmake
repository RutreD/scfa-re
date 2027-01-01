# scfa_engine_parts(<target> FOLDERS <folder>... FILES <file>...)
#
# Links the engine's objects of these sources into a test program, and no other: the folders and files are named from
# src/. The rest of the engine is not compiled for it, so a check of a pull request can build it in minutes. What the
# parts call outside themselves is the program's to bring.
#
# The objects are scfa_engine's own, named as files that the build makes. Through $<TARGET_OBJECTS:scfa_engine>, or in a
# folder where another target uses scfa_engine as a library, CMake has the program wait for all of them.
include("${PROJECT_SOURCE_DIR}/src/sources.cmake")

function(scfa_engine_parts target)
  cmake_parse_arguments(PARSE_ARGV 1 parts "" "" "FOLDERS;FILES")
  set(chosen "")
  foreach(source IN LISTS SCFA_ENGINE_SOURCES)
    foreach(folder IN LISTS parts_FOLDERS)
      string(FIND "${source}" "${folder}/" at)
      if(at EQUAL 0)
        list(APPEND chosen "${source}")
      endif()
    endforeach()
  endforeach()
  foreach(source IN LISTS parts_FILES)
    if(NOT source IN_LIST SCFA_ENGINE_SOURCES)
      message(FATAL_ERROR "${target}: ${source} is not a source of the engine (src/sources.cmake).")
    endif()
    list(APPEND chosen "${source}")
  endforeach()
  set(folder "${PROJECT_BINARY_DIR}/src/CMakeFiles/scfa_engine.dir")
  set(objects "")
  get_target_property(precompiled scfa_engine PRECOMPILE_HEADERS)
  if(precompiled)
    list(APPEND objects "${folder}/cmake_pch.cxx.obj")
  endif()
  foreach(source IN LISTS chosen)
    list(APPEND objects "${folder}/${source}.obj")
  endforeach()
  set_source_files_properties(${objects} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
  target_sources(${target} PRIVATE ${objects})
  # The engine's own settings, without its libraries.
  target_link_libraries(${target} PRIVATE scfa_sim_settings)
endfunction()
