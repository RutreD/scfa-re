# clean [mode...]: deletes the builds, logs and temporary files here
#
# Group:     Free space
# For:       Disk space, or a build whose state is in doubt. A change needs no
#            clean: every build looks at what changed.
# Runs:      First it shows what goes and how much space that frees, then it
#            deletes it: the build folders of these commands, with the logs of
#            the tests and of the games you played with them, and what `test
#            coverage`, `perf`, `check`, the recorded games and the short output
#            (--quiet) left in tmp/. After a double click it waits for Return in
#            between. The rest stays: the sources, dependencies/, every other
#            folder of build/ and tmp/, the game and its settings. So does a
#            folder in which a command works or from which a program runs. Crash
#            reports stay too: those in a build folder move to the checkout's
#            folder.
# Arguments: mode...   only the build folders of these: play, dev, test,
#                      debug, coverage, profile, races, memory, shipped.
#            cache, unused and all are commands of their own:
#            scfa help clean cache
#            --dry-run, right after `clean`, shows all this and deletes nothing.
# Example:   scfa clean --dry-run
# Time:      Seconds. The next build takes what it can from the shared cache.
# Results:   The list with the sizes, what stays and why, and the free space.
# Exit:      0 when all of it is gone, 1 when something stays, 2 for an argument
#            that is no mode or whose folder is no build of this checkout.

include("${SCFA_ROOT}/cmake/launch/change.cmake")
include("${SCFA_ROOT}/cmake/launch/disk.cmake")

function(scfa_clean)
  scfa_configure_presets(presets)
  scfa_made_here(systems)
  list(JOIN systems "|" pattern)
  list(TRANSFORM presets REPLACE "^(${pattern})-" "" OUTPUT_VARIABLE modes)
  list(REMOVE_DUPLICATES modes)
  if(DEFINED SCFA_WSL_BUILD)
    list(APPEND modes races)
  endif()
  foreach(mode IN LISTS ARGV)
    if(NOT mode IN_LIST modes)
      list(JOIN modes ", " modes)
      scfa_refuse(clean "clean takes a mode (${modes}), or one of cache, unused and all, not ${mode}.")
    endif()
    set(folders "")
    foreach(system IN LISTS systems)
      if("${system}-${mode}" IN_LIST presets)
        list(APPEND folders "build/${system}-${mode}")
      endif()
    endforeach()
    if(mode STREQUAL "races" AND DEFINED SCFA_WSL_BUILD)
      set(folders "${SCFA_WSL_BUILD}")
    endif()
    foreach(folder IN LISTS folders)
      scfa_look_at_build("${folder}" user foreign)
      if(foreign)
        scfa_refuse(clean "clean deletes only builds of this checkout, and ${folder} is none: ${foreign}")
      endif()
      scfa_list_file("${folder}" "${user}")
    endforeach()
  endforeach()
  if(NOT ARGV)
    scfa_list_checkout()
  endif()
  scfa_clean_listed()
endfunction()
