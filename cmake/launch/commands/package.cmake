# package [game|app] [--target <system>]: makes the package that people download
#
# Group:     Publish
# For:       A release. The packages of a release on GitHub are made by this
#            command too, so yours are built alike. Whoever passes one on
#            offers its source code under the same licence, and a changed game
#            has a name of its own: LEGAL.md.
# Runs:      The build of the preset release-<package> of CMakePresets.json,
#            with every setting that makes the game fast; it fails when one is
#            missing. Then it puts the package together and looks into it:
#            whether all its files are there, and whether it starts on the
#            oldest system that it is for. It publishes nothing.
# Arguments: game, for this computer or for the system that --target names:
#            windows-x64, windows-x86, linux-x64, macos-arm64; app is the
#            same as game --target android-arm64. Without a part it is the game.
#            --processor <row>  only the package for these processors, a row of
#                               cmake/settings/processors.cmake. Without it,
#                               one for each row that is released
#            --version <tag>    the version that the game has to report, which
#                               git knows as a tag of this commit
#            --fa-lua <folder>  newer files of FAF for scfa-lua.nx2
#            -D<name>=<value>   a setting of this build, as for `build`
#            --list             only names the packages of every system, as JSON
# Example:   scfa package --version 2026.12.004
# Time:      As long as a first `build`: a package is made from its sources,
#            without the compiled code of other builds.
# Results:   In tmp/release, and the last lines name each file.
# Exit:      0 when each package was made and is right, else not 0.

include("${SCFA_ROOT}/cmake/launch/change.cmake")
include("${SCFA_ROOT}/cmake/ScfaSettings.cmake")

set(SCFA_NEEDS python3)
set(SCFA_RELEASES tmp/release)

# Sets <out> to the packages: each has a build preset release-<package>.
function(scfa_release_packages out)
  file(READ "${SCFA_ROOT}/CMakePresets.json" json)
  string(JSON count LENGTH "${json}" buildPresets)
  math(EXPR last "${count} - 1")
  set(packages "")
  foreach(index RANGE ${last})
    string(JSON name GET "${json}" buildPresets ${index} name)
    if(name MATCHES "^release-(.+)$")
      list(APPEND packages "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  set(${out} "${packages}" PARENT_SCOPE)
endfunction()

# Sets <system> and <arch> to those of <package> as the tables of the settings write them.
function(scfa_release_system package system arch)
  string(TOUPPER "${package}" package)
  string(REPLACE "-" ";" package "${package}")
  list(GET package 0 name)
  set(${system} "${name}" PARENT_SCOPE)
  list(GET package 1 name)
  set(${arch} "${name}" PARENT_SCOPE)
endfunction()

# Ends the command when <package> is not built, or not for <processor>. Asks no program, so that a wrong word gets the same
# answer without Git and outside a checkout.
function(scfa_refuse_package package processor)
  scfa_release_system("${package}" system arch)
  scfa_support_of(support why ${system} ${arch})
  if(support STREQUAL "not built")
    scfa_refuse(package "${package} is ${support}: ${why}")
  endif()
  scfa_processors(rows ${system} ${arch})
  if(NOT "${processor}" STREQUAL "" AND NOT processor IN_LIST rows)
    list(JOIN rows ", " rows)
    scfa_refuse(package "${package} knows no processors ${processor}. Those it knows: ${rows}.")
  endif()
endfunction()

# Sets <out> to the processors that <package> is made for, the ones that every player has first, and tells why each
# other row of the table is not among them. With <processor> only that one; the script ends when nobody may get it.
function(scfa_release_processors out package processor)
  scfa_refuse_package("${package}" "${processor}")
  scfa_release_system("${package}" system arch)
  scfa_support_of(support why ${system} ${arch})
  if(support STREQUAL "legacy" AND NOT quiet)
    scfa_print("${package} is ${support}: ${why}")
  endif()
  scfa_processors(rows ${system} ${arch})
  set(made "")
  foreach(row IN LISTS rows)
    scfa_processor_release(state reason "${row}" ${system})
    if(state STREQUAL "released")
      if(NOT processor OR row STREQUAL processor)
        list(APPEND made "${row}")
      endif()
    elseif(row STREQUAL processor)
      scfa_refuse(package "${package} for ${row} is ${state}: ${reason}")
    elseif(NOT processor AND NOT quiet)
      scfa_print("${package} for ${row} is ${state}: ${reason}")
    endif()
  endforeach()
  if(NOT made)
    scfa_refuse(package "cmake/settings/processors.cmake releases ${package} for no processors.")
  endif()
  set(${out} "${made}" PARENT_SCOPE)
endfunction()

# Sets <out> to what the name of <package> for <processor> ends with: nothing for the one that runs on every player's
# computer. FAF, the installer and the game's updates take that one by its name. With "-unproved" nobody has played the
# recorded games with it, and tools/release/Release.cmake lets no such package out. The program does not say so
# itself: it has to stay the one that is played.
function(scfa_release_suffix out package processor)
  scfa_release_system("${package}" system arch)
  scfa_processors(rows ${system} ${arch})
  list(GET rows 0 floor)
  set(suffix "")
  if(NOT processor STREQUAL floor)
    set(suffix "-${processor}")
  endif()
  scfa_unplayed(switches ${system} ${arch})
  if(switches)
    string(APPEND suffix "-unproved")
  endif()
  set(${out} "${suffix}" PARENT_SCOPE)
endfunction()

# Prints <packages> as the list of jobs that a workflow makes of it. A workflow builds other commits than its own, so
# what it types behind `package` are the words of the commit that is built, and stand in the list.
function(scfa_release_list packages processor)
  set(json "[]")
  set(quiet ON) # nothing but the JSON
  foreach(package IN LISTS packages)
    scfa_release_processors(rows "${package}" "${processor}")
    foreach(row IN LISTS rows)
      scfa_release_suffix(suffix "${package}" "${row}")
      set(everybody false)
      if(suffix STREQUAL "")
        set(everybody true)
      endif()
      string(JSON at LENGTH "${json}")
      string(JSON json SET "${json}" ${at}
        "{\"package\": \"${package}\", \"words\": \"game --target ${package} --processor ${row}\", \"processor\": \"${row}\", \"name\": \"${package}${suffix}\", \"everybody\": ${everybody}}")
    endforeach()
  endforeach()
  string(REGEX REPLACE "\n *" " " json "${json}") # GitHub reads a value up to the end of its line
  scfa_print("${json}")
endfunction()

# Names <ARGN>, files in tmp/release, as results.
function(scfa_release_made)
  foreach(file IN LISTS ARGN)
    set_property(GLOBAL APPEND PROPERTY SCFA_RELEASE_RESULTS "${SCFA_RELEASES}/${file}")
  endforeach()
endfunction()

# Ends the script when the package in <folder> lacks one of the files <ARGN>.
function(scfa_release_has folder)
  foreach(file IN LISTS ARGN)
    if(NOT SCFA_DRY_RUN AND NOT EXISTS "${SCFA_ROOT}/${folder}/${file}")
      message("The package has no ${file}. What it has is in ${folder}")
      scfa_exit(1)
    endif()
  endforeach()
endfunction()

# Ends the script when the package in <folder> lacks <archive>, what the interface takes as files, or that lacks a file
# of the typeface: the interface then shows another one and says nothing.
function(scfa_release_has_typeface folder archive)
  scfa_release_has("${folder}" "${archive}")
  if(SCFA_DRY_RUN)
    return()
  endif()
  include("${SCFA_ROOT}/cmake/ScfaUiFonts.cmake")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${SCFA_ROOT}/${folder}/${archive}" OUTPUT_VARIABLE names
    COMMAND_ERROR_IS_FATAL ANY)
  string(REGEX REPLACE "\r?\n" ";" names "${names}")
  foreach(font IN LISTS SCFA_UI_FONTS)
    get_filename_component(font "${font}" NAME)
    if(NOT "fonts/${font}" IN_LIST names)
      message("The package's ${archive} has no fonts/${font}, a file of the interface's typeface.")
      scfa_exit(1)
    endif()
  endforeach()
endfunction()

# Ends the script when <folder> of a package for <system> lacks a licence of the engine or of a library inside it.
function(scfa_release_has_licences folder system)
  include("${SCFA_ROOT}/cmake/ScfaLicences.cmake")
  scfa_licences_of(files "${system}")
  list(TRANSFORM files REPLACE "[|].*$" "")
  scfa_release_has("${folder}" README.txt ${files})
endfunction()

# Takes every setting from the build folder <folder>, so that none of an earlier call stays in a package. Sets <out> to
# --fresh, which deletes the object files too, or to "" when the compiler and the SDK of now have made them: Ninja then
# compiles what has changed. A package with the version of a release always starts over. Sets <key> to what
# scfa_note_objects keeps after the configure. https://github.com/Draiget/scfa-re/issues/848
function(scfa_release_anew out key folder preset)
  set(${out} --fresh PARENT_SCOPE)
  set(${key} "" PARENT_SCOPE)
  if(SCFA_DRY_RUN)
    return()
  endif()
  set(now "")
  if(NOT "${ARGN}" MATCHES "-DSCFA_EXPECT_VERSION=")
    scfa_objects_key(now "${preset}" ${ARGN})
  endif()
  set(note "${SCFA_ROOT}/${folder}/scfa-objects.txt")
  set(was "")
  if(EXISTS "${note}")
    file(READ "${note}" was)
  endif()
  if(NOT now STREQUAL "" AND now STREQUAL was)
    scfa_remove("${folder}/CMakeCache.txt")
    set(${out} "" PARENT_SCOPE)
  elseif(EXISTS "${note}")
    file(WRITE "${note}" "") # emptied, as only `clean` deletes. A configure that fails leaves none
  endif()
  set(${key} "${now}" PARENT_SCOPE)
endfunction()

# Keeps <key> of scfa_release_anew in the build folder <folder>, once it is configured.
function(scfa_note_objects folder key)
  if(NOT key STREQUAL "")
    file(WRITE "${SCFA_ROOT}/${folder}/scfa-objects.txt" "${key}")
  endif()
endfunction()

# Makes <package> for <processor> as <version>. The rest goes to configure.
function(scfa_release_package package processor version)
  string(REGEX MATCH "^[a-z]+" system "${package}")
  include("${SCFA_ROOT}/cmake/launch/release/${system}.cmake")
  set(preset "release-${package}")
  scfa_preset_folder("${preset}" build)
  scfa_release_suffix(suffix "${package}" "${processor}")
  if(suffix MATCHES "^-${processor}")
    list(APPEND ARGN "-DSCFA_PROCESSOR=${processor}")
  endif()
  set(refuse "")
  scfa_refuse_unread(refuse)
  scfa_print("${package} for ${processor}:")
  if(suffix MATCHES "-unproved$")
    scfa_print("No three recorded games came out equal with this game yet, so its package is called unproved, and no release publishes it: cmake/settings/released.cmake")
  endif()
  scfa_lock("${build}")
  scfa_lock(dependencies) # configure fills it
  scfa_release_anew(anew key "${build}" "${preset}" ${ARGN})
  scfa_run_logged("What this machine lacks: ${SCFA_COMMAND_ALONE} health" "${preset}-configure"
    cmake ${anew} --preset "${preset}" ${refuse} ${ARGN})
  scfa_note_objects("${build}" "${key}")
  scfa_unlock(dependencies)
  scfa_run_logged("" "${preset}-plan" cmake "-DBUILD=${build}" -P cmake/ScfaCheckPlanPaths.cmake)
  scfa_profile_of_release("${build}")
  scfa_build_command(command "${preset}")
  scfa_run_logged("" "${preset}-build" ${command})
  set(folder "${SCFA_RELEASES}/${package}${suffix}")
  scfa_remove("${folder}")
  scfa_run("" cmake -E make_directory "${folder}")
  scfa_release_pack("${package}" "${build}" "${folder}" "${version}" "${suffix}")
  scfa_unlock("${build}")
endfunction()

function(scfa_package)
  scfa_release_packages(all)
  set(packages "")
  set(settings "")
  set(tag "")
  set(processor "")
  set(only_list OFF)
  set(arguments "")
  if("--list" IN_LIST ARGV) # it only names packages, for the release on GitHub
    if(NOT ARGC EQUAL 1)
      scfa_refuse(package "package --list stands alone.")
    endif()
    set(arguments ${ARGV})
  else()
    set(words ${ARGV})
    # The parts stand in front of the flags, whose values may be called the same.
    set(parts "")
    foreach(word IN LISTS words)
      if(word MATCHES "^-")
        break()
      endif()
      list(APPEND parts "${word}")
    endforeach()
    if("app" IN_LIST parts AND NOT "game" IN_LIST parts AND NOT "all" IN_LIST parts AND NOT "--target" IN_LIST words)
      list(APPEND words --target "${SCFA_TARGET_ANDROID}") # it is for no other system
    endif()
    scfa_read_words(it package ${words})
    set(arguments ${it_OPTIONS})
    set(packages "${it_TARGET}") # for Android the game is the app
  endif()
  while(NOT "${arguments}" STREQUAL "") # `while(arguments)` ends at a word like OFF
    list(POP_FRONT arguments word)
    if(word MATCHES "^--(version|fa-lua|processor)$")
      set(option "${CMAKE_MATCH_1}")
      list(POP_FRONT arguments value)
      scfa_unpack(value "${value}")
      if(value STREQUAL "")
        scfa_refuse(package "--${option} needs a value.")
      elseif(option STREQUAL "version")
        set(tag "${value}")
      elseif(option STREQUAL "processor")
        set(processor "${value}")
      else()
        cmake_path(ABSOLUTE_PATH value BASE_DIRECTORY "${SCFA_ROOT}" NORMALIZE)
        if(NOT IS_DIRECTORY "${value}")
          scfa_refuse(package "There is no folder ${value} for --fa-lua.")
        endif()
        scfa_pack(value "${value}")
        list(APPEND settings "-DSCFA_FA_LUA_DIR=${value}")
      endif()
    elseif(word STREQUAL "--list")
      set(only_list ON)
    elseif(word MATCHES "^-DSCFA_PROCESSOR=(.*)$")
      scfa_refuse(package "Write --processor ${CMAKE_MATCH_1}, so that the package's name says it too.")
    elseif(word MATCHES "^-DSCFA_(MODE|RELEASED|COMPILER_CACHE)=")
      scfa_refuse(package "A game that people download is always built with the settings of a release.")
    elseif(word MATCHES "^-DSCFA_WARNINGS_AS_ERRORS=")
      scfa_refuse(package "In a game that people download, a warning always stops the build.")
    elseif(word MATCHES "^-D[A-Za-z0-9_]+=")
      list(APPEND settings "${word}")
    else()
      scfa_refuse(package "package does not know ${word}.")
    endif()
  endwhile()

  string(REGEX MATCH "^[a-z]+" here "${SCFA_HOST}")
  if(only_list)
    scfa_release_list("${all}" "${processor}")
    return()
  endif()
  foreach(package IN LISTS packages)
    string(REGEX MATCH "^[a-z]+" system "${package}")
    include("${SCFA_ROOT}/cmake/launch/release/${system}.cmake")
    if(NOT here IN_LIST SCFA_RELEASE_HOSTS)
      list(JOIN SCFA_RELEASE_HOSTS " or " hosts)
      scfa_refuse(package "${package} is made on ${hosts}, not on ${here}.")
    endif()
    scfa_refuse_package("${package}" "${processor}")
  endforeach()

  if(tag)
    if(NOT tag MATCHES "^[A-Za-z0-9._-]+$")
      scfa_refuse(package "${tag} cannot be a part of a file's name.")
    endif()
    list(APPEND settings "-DSCFA_EXPECT_VERSION=${tag}")
    set(version "${tag}")
  else()
    scfa_git(version "" describe --tags --always --dirty)
    if(version MATCHES "^[0-9][0-9][0-9][0-9][.][0-9][0-9][.][0-9]+(-nightly)?$") # cmake/ScfaBuildInfo.cmake reports it too
      list(APPEND settings -DSCFA_TOOLS_OF_RELEASE=ON)
    endif()
  endif()

  scfa_lock("${SCFA_RELEASES}")
  foreach(package IN LISTS packages)
    scfa_release_processors(rows "${package}" "${processor}")
    foreach(row IN LISTS rows)
      scfa_release_package("${package}" "${row}" "${version}" ${settings})
    endforeach()
  endforeach()
  get_property(results GLOBAL PROPERTY SCFA_RELEASE_RESULTS)
  if(tag)
    # What the program itself reports: one with a commit or "-dirty" in its version never updates itself.
    set(programs ${results})
    list(FILTER programs INCLUDE REGEX "/scfa-engine-")
    scfa_run("" cmake -P tools/release/Release.cmake version "${tag}" ${programs})
  elseif(NOT version MATCHES "^[0-9]+[.][0-9]+[.][0-9]+(-nightly)?$")
    scfa_print("${version} is no release: the game never updates itself, and says so. --version <tag> makes one.")
  endif()
  scfa_unlock()
  list(JOIN results "\n  " lines)
  scfa_print("\nMade:\n  ${lines}")
endfunction()
