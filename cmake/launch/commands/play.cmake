# play dev|release|debug [game|server] [--processor <row>] [--map <map>] [--ais <number>] [game options]: builds the game and starts it on FAF's files
#
# Group:     Play
# For:       Playing this checkout's engine, or trying a change in the game or in its server.
# Runs:      The search for the game's files (Forged Alliance, FAF's data folder
#            and the vault), the build of the game and of the server that it
#            starts for games on your own computer, and the game.
# Arguments: dev      for daily work, to try a change: optimized, without
#                     optimization across files and without the recorded
#                     profile. Not to judge the speed
#            release  optimized, as players get the game: to play, and to
#                     judge the speed
#            debug    not optimized, so slow: to look for a fault. `debug`
#                     starts the same build in a debugger
#            server   starts a match at once in which a server on this computer
#                     runs the simulation, against computer players. It needs no
#                     sign-in, no lobby and no network: the server takes this
#                     game alone, on a free port, and ends with it. With --map,
#                     a map's folder name (scmp_019, Finn's Revenge, for two, by default), and --ais,
#                     0 to 15 computer players (default 1), as many as the map
#                     has starting points for beside yours
#            Behind it the game's. This command adds only what finds the game's files,
#            names the log and starts that server, no option for the simulation, the network or speed:
#            the game's defaults are the set to play with. Which options are
#            safe with other players, and when to add one:
#            docs/reference/SWITCHES.md, "Options in a network game".
#            --processor <row>, only with release, builds for a row of
#            cmake/settings/processors.cmake, to try one that recorded games
#            have not proved; without it the build takes the highest proved one
#            that this computer has. `any` is the one that starts everywhere.
#            A file's path starts at the checkout's folder, or is complete.
#            Folders in unusual places: the environment variables SCFA_FA_PATH,
#            SCFA_DATA_DIR and SCFA_VAULT_PATH; on Windows only SCFA_DATA_DIR,
#            because FAF's client names the others in its fa_path.lua.
# Example:   scfa play release /windowed 1920 1080
#            scfa play dev server --map scmp_009 --ais 3
# Time:      Long in a new folder, where everything is built first; later only
#            what changed. Ends when the game does.
# Results:   In build/<os>-<arch>-play, -dev or -debug: the programs of the game and its server,
#            a log for each game, logs/<time of its start>.sclog, and after a
#            crash scfa_crash_latest.txt. The last lines name the files of this game.
# Exit:      The game's own status, or that of the step that failed.

function(scfa_play)
  scfa_read_words(it play ${ARGV})
  scfa_build_of(profile play "${it_HOW}")
  set(options ${it_OPTIONS})
  # cmake/launch/line.cmake puts this command's own flags first, each with its value.
  set(row "")
  set(map "")
  set(ais "")
  while(options)
    list(GET options 0 flag)
    if(flag STREQUAL "--processor")
      list(GET options 1 row)
    elseif(flag STREQUAL "--map")
      list(GET options 1 map)
    elseif(flag STREQUAL "--ais")
      list(GET options 1 ais)
    else()
      break()
    endif()
    list(REMOVE_AT options 0 1)
  endwhile()
  if(NOT row STREQUAL "")
    if(NOT it_HOW STREQUAL "release")
      scfa_refuse_words("--processor is for `play release` only." play release "${it_SYSTEM}" game)
    endif()
    scfa_profile_place(system arch _)
    scfa_processors(rows "${system}" "${arch}")
    set(SCFA_PLAY_PROCESSOR "${row}") # scfa_configure reads it
    if(SCFA_PLAY_PROCESSOR STREQUAL "any")
      list(GET rows 0 SCFA_PLAY_PROCESSOR)
    elseif(NOT SCFA_PLAY_PROCESSOR IN_LIST rows)
      list(JOIN rows ", " rows)
      scfa_refuse(play "There is no processor \"${row}\" for ${system} ${arch}, but any, ${rows}.")
    endif()
  endif()
  # A server of the game's own is asked for by an option of the game (src/moho/app/OwnServer.h).
  if("server" IN_LIST it_PARTS)
    if("game" IN_LIST it_PARTS)
      scfa_refuse_words("One game at a time: `game` starts it as players do, `server` in a match." play "${it_HOW}" "${it_SYSTEM}" server)
    endif()
    if("${map}" STREQUAL "")
      set(map scmp_019) # Finn's Revenge, for two players, comes with the game
    endif()
    if("${ais}" STREQUAL "")
      set(ais 1)
    elseif(NOT ais MATCHES "^([0-9]|1[0-5])$")
      scfa_refuse(play "--ais takes 0 to 15 computer players, not \"${ais}\".")
    endif()
    list(PREPEND options /ownserver "${map}" "${ais}")
  elseif(NOT "${map}${ais}" STREQUAL "")
    scfa_refuse_words("--map and --ais are for `play ${it_HOW} server` only." play "${it_HOW}" "${it_SYSTEM}" server)
  endif()
  scfa_start_game("${profile}" "${SCFA_LAUNCHER}" "" ${options})
endfunction()
