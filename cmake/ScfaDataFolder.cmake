# The folder `scfa` beside the game's program: the engine's own Lua hooks, modules and effects, data/scfa. The engine mounts
# it at /scfa. It is a copy and no link to data/scfa: it holds scripts of the simulation, and a built game would start with
# those of another commit as soon as somebody switches the checkout.

include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/ScfaGlob.cmake")

# Sets <out> to the files below <folder>, and before them a file of the build folder that holds their names. Ninja looks at
# the files that are there: it runs nothing for one that is gone, nor for a new one that is older than its last run.
function(scfa_files_and_their_names out folder)
  scfa_glob_pattern(pattern "${folder}")
  file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${folder}" "${pattern}/*")
  list(SORT files)
  cmake_path(GET folder FILENAME name)
  set(names "${CMAKE_BINARY_DIR}/generated/files-of-${name}.txt")
  list(JOIN files "\n" text)
  file(CONFIGURE OUTPUT "${names}" CONTENT "${text}\n" @ONLY)
  list(TRANSFORM files PREPEND "${folder}/")
  set(${out} "${names}" ${files} PARENT_SCOPE)
endfunction()

# Copies data/scfa into `directory` (the folder <target>'s program is built into) when a file of it was changed, added or
# removed, or the copy is gone, also when the program isn't linked again. The folder is replaced, not copied over: a file moved or removed must
# not stay behind, where the engine would still take it as a hook of the FAF file of that path.
# Test: tests/launch/data-folder.cmake
function(scfa_stage_data_folder target directory)
  set(data "${PROJECT_SOURCE_DIR}/data/scfa")
  scfa_files_and_their_names(inputs "${data}")
  set(stamp "${CMAKE_BINARY_DIR}/generated/${target}-data.stamp")
  list(GET inputs 1 one) # its copy stands for all
  file(RELATIVE_PATH one "${data}" "${one}")
  set(one "${directory}/scfa/${one}")
  add_custom_command(
    OUTPUT "${stamp}" "${one}"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${directory}/scfa"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${data}" "${directory}/scfa"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}" "${one}"
    DEPENDS ${inputs}
    COMMENT "Copying the engine's own Lua and effects (data/scfa) beside ${target}"
    VERBATIM)
  add_custom_target(${target}_data DEPENDS "${stamp}")
  add_dependencies(${target} ${target}_data)
endfunction()
