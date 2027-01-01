# build dev|release|debug [<part>...] [-D...]: builds, and starts nothing
#
# Group:     Change the engine
# For:       A build without starting it, for example after a change.
# Runs:      `cmake --preset`, which configures the build folder, then
#            `cmake --build --preset` with the parts. The first runs every
#            time, so a preset that changed reaches a folder made before the
#            change; `dev` and `debug` leave it out when nothing that it reads
#            has changed.
# Arguments: How and which part: `scfa help` has the words. Without a part it
#            builds the game and the server; `all` is every part that is built
#            on this system; `changed` alone is the programs that the change
#            against upstream's master reaches, by the plan that `check` can
#            print, and all of them where the plan does not bound the change.
#            `build profile headless` is the game that `profile` records with.
#            What only tests need is built by `test <how> -N`, which then lists
#            the tests and runs none.
#            --configure  has CMake configure the folder in any case
#            -D<NAME>=<VALUE>, an option of the build that its folder keeps. An
#            option that the preset sets itself, like SCFA_COMPILER_CACHE, comes
#            back with the next command. What the toolchain file reads, like
#            another compiler, and SCFA_DEPENDENCIES_DIR count for every profile
#            when release has them.
# Example:   scfa build dev headless
# Time:      Long in a new folder, where the shader compiler is built from
#            source too; later only what changed.
# Results:   In build/<os>-<arch>-dev, -play for release, or -debug: the
#            programs, which the last line names, and
#            CMakeFiles/CMakeConfigureLog.yaml with what configure tried.
# Exit:      0, or the status of the step that failed.

include("${SCFA_ROOT}/cmake/launch/plan.cmake")

function(scfa_build)
  scfa_read_words(it build ${ARGV})
  # For CMake an option that is only declared has been read when it was given without a type. With one it would be
  # refused where nobody asks for it.
  set(options ${it_OPTIONS})
  if("--configure" IN_LIST options)
    set(SCFA_CONFIGURE_ANYWAY ON) # scfa_configure reads it
    list(REMOVE_ITEM options --configure)
  endif()
  list(TRANSFORM options REPLACE "^(-D[^:=]+):([Bb][Oo][Oo][Ll]|[Ss][Tt][Rr][Ii][Nn][Gg])=" "\\1=")
  list(JOIN it_PARTS " " parts)
  foreach(option IN LISTS options)
    if(NOT option MATCHES "^-D[A-Za-z0-9_.:-]+=") # with a * in it, CMake would forget every option that fits
      scfa_refuse_words("build takes -D<NAME>=<VALUE> behind the parts, not ${option}."
        build "${it_HOW}" "${it_SYSTEM}" ${it_PARTS})
    elseif(option MATCHES "^-DSCFA_MODE[:=]") # a dev build would call itself the release whose commit it has
      scfa_refuse_words("dev, release and debug choose the mode, and no -DSCFA_MODE."
        build "${it_HOW}" "${it_SYSTEM}" ${it_PARTS})
    endif()
  endforeach()

  scfa_build_of(profile build "${it_HOW}")
  scfa_build_folder("${profile}" folder)
  set(reached "")
  if(it_CHANGED)
    scfa_plan_here(state why _ _ reached)
    if(NOT state STREQUAL "planned")
      scfa_print("changed: every program, because ${why}")
    elseif(NOT reached)
      scfa_print("changed: nothing to build, the change reaches no program of ${SCFA_HOST}")
      return()
    endif()
  endif()
  set(targets "")
  set(files "")
  foreach(part IN LISTS it_PARTS)
    scfa_cell(target build "${it_HOW}" "${part}" "${it_SYSTEM}")
    if(reached AND NOT target IN_LIST reached)
      continue()
    endif()
    list(APPEND targets "${target}")
    list(APPEND files "${folder}/${SCFA_FILE_OF_${part}}")
  endforeach()
  scfa_say_what_is_left(${it_LEFT})
  scfa_build_target("${profile}" "${targets}" ${options})
  list(JOIN files " " files)
  scfa_note("Built: ${files}")
  if(NOT SCFA_DRY_RUN)
    set_property(GLOBAL APPEND PROPERTY SCFA_DONE "${files}")
  endif()
endfunction()
