# profile [--compare|--store [--released]]: records what the game runs on this computer, and optimizes for it
#
# Group:     Make it faster
# For:       A faster game on this computer. The compiler makes fast what
#            recorded games ran often, and small what they never ran. The
#            results of the simulation stay the same.
# Runs:      The build of headless, the game without a window, with counters in
#            it. It plays a few recorded games one after another, each compared
#            beat by beat as by `test replays`. Their counts become one profile,
#            which stays in the shared cache for every checkout. From then on
#            `build`, `play`, `perf` and `test replays` take it by themselves, as
#            long as it fits the code: `health` says which profile they use.
# Arguments: --compare   records nothing: builds headless as people get the game,
#                        once with the stored profile and once with the one of
#                        this computer, and plays games that were not recorded
#                        with both, in turns
#            --store     records nothing: puts the profile of this computer into
#                        cmake/pgo, for a pull request: only the same kind of
#                        processor and the same compiler take it
#            --released  behind --store: under the name that releases and every
#                        computer without a profile of its own take it by
# Example:   scfa profile
# Time:      The build, then one to several hours: the games run slower with the
#            counters, one at a time. The first run also downloads.
# Results:   In the shared cache. The counts take at most 200 MB on the way, and
#            are deleted after each game. The games' reports are in
#            tmp/replays/profile. What --compare measured is printed and is in
#            tmp/replays/compare/compare.md.
# Exit:      0 when every game was compared and the profile is stored, else the
#            status of the step that failed.

set(SCFA_NEEDS curl) # for what scfa_replays gets from FAF

include("${SCFA_ROOT}/cmake/launch/replays.cmake")

# Different maps, two to twelve players, from the corpus of `test replays`: 28221755 has the most players, 28161683 is
# the longest, 28257003 has the built-in AI, and the last three are short ones with eight, six and two players.
set(SCFA_PROFILE_GAMES 28221755 28161683 28257003 28226258 28234073 28134984)

# What --compare plays, so often with each build: the games that were recorded gain more than others. Twelve and eight
# players, of the same corpus.
set(SCFA_PROFILE_COMPARED 28273167 28197354)
set(SCFA_PROFILE_ROUNDS 3)

# So many bytes may the games write for the counts, all together.
set(SCFA_PROFILE_BYTES 200000000)

# Sets <out> to llvm-profdata of the compiler of the build in <folder>: another LLVM may not read what this one wrote.
function(_scfa_profile_tool out folder)
  if(SCFA_DRY_RUN)
    set(${out} llvm-profdata PARENT_SCOPE)
    return()
  endif()
  scfa_compiler_program(compiler "${folder}")
  file(REAL_PATH "${compiler}" compiler)
  get_filename_component(programs "${compiler}" DIRECTORY)
  find_program(tool llvm-profdata HINTS "${programs}" NO_DEFAULT_PATH NO_CACHE)
  if(NOT tool)
    message("There is no llvm-profdata beside the compiler, ${compiler}. It belongs to LLVM and to Xcode.")
    scfa_exit(1)
  endif()
  set(${out} "${tool}" PARENT_SCOPE)
endfunction()

# Adds the counts in <raw> to the profile <all>, both in the build folder <folder>, and deletes them. Sets <bytes> to
# their size.
function(_scfa_profile_add bytes folder raw all tool)
  scfa_glob_pattern(pattern "${SCFA_ROOT}/${raw}")
  file(GLOB files "${pattern}/*.profraw")
  if(NOT files)
    message("Failed: the program with the counters wrote no counts.")
    scfa_exit(1)
  endif()
  set(size 0)
  foreach(file IN LISTS files)
    file(SIZE "${file}" more)
    math(EXPR size "${size} + ${more}")
  endforeach()
  set(before "")
  if(EXISTS "${SCFA_ROOT}/${all}")
    set(before "${all}")
  endif()
  list(TRANSFORM files REPLACE "^.*/" "${raw}/")
  scfa_run("" "${tool}" merge -sparse -o "${all}.new" ${before} ${files})
  set(build "${SCFA_ROOT}/${folder}")
  scfa_replace(failed "${build}" "${SCFA_ROOT}/${all}.new" "${SCFA_ROOT}/${all}")
  if(failed)
    message("${failed}")
    scfa_exit(1)
  endif()
  scfa_remove("${raw}")
  set(${bytes} ${size} PARENT_SCOPE)
endfunction()

# Makes the profile that is kept, in pgo/made of the build folder <folder>, from all counts so far, and writes beside it
# what the compiler finds in it.
function(_scfa_profile_make folder tool)
  set(work "${folder}/pgo")
  # The names of its functions without folders, so that every checkout finds them.
  scfa_run("" cmake -E make_directory "${work}/made")
  scfa_run("" cmake "-DSTORE=${work}/made/headless.profdata" "-DPROFDATA=${tool}" "-DRAW=${work}/all.profdata"
    -P cmake/ScfaPgoNames.cmake)
  if(SCFA_DRY_RUN)
    return()
  endif()
  set(made "${SCFA_ROOT}/${work}/made")
  scfa_jobs(build jobs)
  scfa_pgo_matches(matches "${SCFA_ROOT}/${folder}" "${made}/headless.profdata" ${jobs})
  scfa_profile_place(system arch row)
  string(TIMESTAMP day "%Y-%m-%d" UTC)
  execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${SCFA_ROOT}" OUTPUT_VARIABLE commit
    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  execute_process(COMMAND "${tool}" --version OUTPUT_VARIABLE llvm ERROR_QUIET)
  string(REGEX MATCH "LLVM version [^\r\n ]+" llvm "${llvm}")
  list(JOIN SCFA_PROFILE_GAMES " " games)
  list(JOIN matches "\n" matches)
  file(WRITE "${made}/headless.matches" "# Recorded by `scfa profile` on ${day}, ${system} ${row}, ${llvm}, commit ${commit}.
# Games: ${games}
# How many functions the compiler found in the profile then, for some sources (cmake/ScfaPgoShare.cmake).
${matches}\n")
endfunction()

function(_scfa_profile_record)
  scfa_replays_need(forged_alliance version)
  scfa_build_target(profile headless)
  scfa_build_folder(profile folder)
  set(headless "${folder}/${SCFA_HEADLESS}")
  set(work "${folder}/pgo")
  scfa_remove("${work}/raw" "${work}/all.profdata" "${work}/made")
  _scfa_profile_tool(tool "${folder}")

  # A start that plays nothing writes all but the few values that a game adds. Twice as much is taken for a run here.
  set(raw "${work}/raw")
  set(ENV{LLVM_PROFILE_FILE} "${SCFA_ROOT}/${raw}/%p.profraw")
  scfa_try(status "${headless}") # it prints its options, and fails because it got no game
  set(written 0)
  set(size 0)
  list(LENGTH SCFA_PROFILE_GAMES games)
  math(EXPR runs "2 * ${games}") # each game as a server and as a player
  if(NOT SCFA_DRY_RUN)
    _scfa_profile_add(size "${folder}" "${raw}" "${work}/all.profdata" "${tool}")
    set(written ${size})
    math(EXPR size "2 * ${size}")
    math(EXPR expected "${written} + ${runs} * ${size}")
    if(expected GREATER SCFA_PROFILE_BYTES)
      message("Not started: ${games} games could write ${expected} bytes of counts, and ${SCFA_PROFILE_BYTES} are allowed.
Fewer games: SCFA_PROFILE_GAMES in cmake/launch/commands/profile.cmake.")
      scfa_exit(1)
    endif()
  endif()

  # What comes after hours of games is tried before them, with the counts of that start.
  _scfa_profile_make("${folder}" "${tool}")

  foreach(game IN LISTS SCFA_PROFILE_GAMES)
    # Once as a server, which computes the view of each player, and once with what only a player's game reads: effects at
    # full detail, poses, models. Code that neither ran would be compiled as if nobody had measured it.
    foreach(options IN ITEMS "--parallel-views --view-bench views.csv" --keep-client-data)
      math(EXPR expected "${written} + ${size}")
      if(expected GREATER SCFA_PROFILE_BYTES)
        message("Stopped before game ${game}: the counts would take more than ${SCFA_PROFILE_BYTES} bytes.")
        scfa_exit(1)
      endif()
      scfa_play_replays(profile extended "${game}" 1 "${headless}" "${options}" "${forged_alliance}" "${version}"
        "test release replays")
      if(NOT SCFA_DRY_RUN)
        _scfa_profile_add(size "${folder}" "${raw}" "${work}/all.profdata" "${tool}")
        math(EXPR written "${written} + ${size}")
      endif()
    endforeach()
  endforeach()
  unset(ENV{LLVM_PROFILE_FILE})

  _scfa_profile_make("${folder}" "${tool}")
  if(SCFA_DRY_RUN)
    return()
  endif()
  scfa_profile_compiler(compiler "${folder}")
  scfa_keep_profile("${SCFA_ROOT}/${work}/made" "${compiler}")
  scfa_remove("${work}/all.profdata")
  scfa_print("Recorded. The next build of the game takes the profile by itself; it wrote ${written} bytes of counts.
To compare that build with the recorded games: ${SCFA_COMMAND} test release replays
To measure what it is worth:                  ${SCFA_COMMAND} profile --compare
To put the profile into a pull request:        ${SCFA_COMMAND} profile --store")
endfunction()

# Sets <out> to the tenths of a second that the games of <text>, the results of a run, took together.
function(_scfa_profile_tenths out text)
  string(REGEX MATCHALL "\"wall_s\": *[0-9]+([.][0-9])?" times "${text}")
  set(sum 0)
  foreach(time IN LISTS times)
    string(REGEX MATCH "([0-9]+)([.]([0-9]))?$" time "${time}")
    set(tenth "${CMAKE_MATCH_3}")
    if(tenth STREQUAL "")
      set(tenth 0)
    endif()
    math(EXPR sum "${sum} + ${CMAKE_MATCH_1} * 10 + ${tenth}")
  endforeach()
  set(${out} ${sum} PARENT_SCOPE)
endfunction()

# Sets <out> to a table of the rounds' tenths of a second in the lists <stored> and <own>, with their medians and what the
# second one is worth.
function(_scfa_profile_table out stored own)
  set(rows "| Profile | Seconds of each round | Median |\n|---|---|---|\n")
  foreach(which stored own)
    set(tenths "${${which}}")
    list(TRANSFORM tenths REPLACE "^(.*)(.)$" "\\1.\\2" OUTPUT_VARIABLE seconds)
    list(JOIN seconds " " seconds)
    list(SORT tenths COMPARE NATURAL)
    list(LENGTH tenths count)
    math(EXPR middle "${count} / 2")
    list(GET tenths ${middle} median_${which})
    string(REGEX REPLACE "^(.*)(.)$" "\\1.\\2" median "${median_${which}}")
    string(APPEND rows "| ${which} | ${seconds} | ${median} |\n")
  endforeach()
  math(EXPR change "(${median_own} - ${median_stored}) * 1000 / ${median_stored}") # tenths of a percent
  set(word "less")
  if(change GREATER 0)
    set(word "more")
  endif()
  string(REPLACE "-" "" change "${change}")
  math(EXPR whole "${change} / 10")
  math(EXPR tenth "${change} % 10")
  set(${out} "${rows}
The own profile takes ${whole}.${tenth} % ${word} time than the stored one." PARENT_SCOPE)
endfunction()

function(_scfa_profile_compare)
  scfa_replays_need(forged_alliance version)
  scfa_build_folder(profile folder)
  scfa_own_profile(own "${folder}")
  if(NOT own)
    message("There is no profile of this computer yet. To record one: ${SCFA_COMMAND} profile")
    scfa_exit(1)
  endif()
  scfa_profile_place(system arch row)
  scfa_profile_compiler(compiler "${folder}")
  scfa_processor_profile(stored "${row}" "${system}" "${compiler}")
  if(NOT stored)
    message("cmake/pgo has no profile for this computer, so there is nothing to compare with.")
    scfa_exit(1)
  endif()
  if(NOT SCFA_DRY_RUN)
    file(SHA256 "${stored}" stored_digest)
    file(SHA256 "${own}" own_digest)
    if(stored_digest STREQUAL own_digest)
      message("The stored profile is the one of this computer: ${stored}")
      scfa_exit(1)
    endif()
  endif()

  # ---- Both builds, in the folder of `play` ----
  set(work tmp/replays/compare)
  scfa_remove("${work}")
  scfa_run("" cmake -E make_directory "${work}")
  scfa_build_folder(play play)
  get_filename_component(ending "${SCFA_HEADLESS}" LAST_EXT)
  foreach(which stored own)
    scfa_build_target(play headless -DSCFA_PROFILE=ON "-DSCFA_PGO_PROFILE=${${which}}")
    scfa_run("" cmake -E copy "${play}/${SCFA_HEADLESS}" "${work}/headless-${which}${ending}")
    set(tenths_${which} "")
  endforeach()

  # ---- The games ----
  foreach(round RANGE 1 ${SCFA_PROFILE_ROUNDS})
    foreach(which stored own)
      scfa_play_replays("compare-${which}" extended "${SCFA_PROFILE_COMPARED}" 1 "${work}/headless-${which}${ending}" ""
        "${forged_alliance}" "${version}" "test release replays")
      if(NOT SCFA_DRY_RUN)
        file(READ "${SCFA_ROOT}/tmp/replays/compare-${which}/results/results.jsonl" results)
        _scfa_profile_tenths(tenths "${results}")
        list(APPEND tenths_${which} ${tenths})
      endif()
    endforeach()
  endforeach()
  if(SCFA_DRY_RUN)
    return()
  endif()
  _scfa_profile_table(table "${tenths_stored}" "${tenths_own}")
  list(JOIN SCFA_PROFILE_COMPARED ", " games)
  file(WRITE "${SCFA_ROOT}/${work}/compare.md" "Headless with each profile, games ${games}, in turns:\n\n${table}\n")
  scfa_print("${table}\nAlso in ${work}/compare.md. Another program that worked meanwhile makes it worthless.")
endfunction()

# Puts the profile of this computer into cmake/pgo, under the name of its processor and compiler, or with TRUE under that of
# its architecture, which a release takes.
function(_scfa_profile_store released)
  scfa_build_folder(profile folder)
  scfa_own_profile(own "${folder}")
  if(NOT own)
    message("There is no profile of this computer yet. To record one: ${SCFA_COMMAND} profile")
    scfa_exit(1)
  endif()
  scfa_profile_place(system arch row)
  scfa_profile_compiler(compiler "${folder}")
  if(released)
    scfa_processors(rows "${system}" "${arch}")
    list(GET rows 0 row)
    set(compiler "")
  endif()
  scfa_processor_profile_name(name "${row}" "${system}" "${compiler}")
  string(REGEX REPLACE "[.]profdata$" "" name "${name}")
  get_filename_component(copy "${own}" DIRECTORY)
  # The list beside a profile says that it was stored here. Another one can be somebody's own that git does not have.
  execute_process(COMMAND git status --porcelain --untracked-files=all --ignored -- "cmake/pgo/${name}.profdata"
    "cmake/pgo/${name}.matches"
    WORKING_DIRECTORY "${SCFA_ROOT}" OUTPUT_VARIABLE theirs)
  scfa_why_it_stays(why "${SCFA_ROOT}/cmake/pgo" "${SCFA_ROOT}/cmake/pgo/${name}.matches")
  if(theirs AND (why OR NOT EXISTS "${SCFA_ROOT}/cmake/pgo/${name}.matches") AND NOT SCFA_DRY_RUN)
    message("cmake/pgo has a ${name} that is not in git, and `profile` did not make it. Nothing was changed.")
    scfa_exit(1)
  endif()
  foreach(end profdata matches)
    scfa_run("" cmake -E copy "${copy}/headless.${end}" "cmake/pgo/${name}.${end}")
  endforeach()
  scfa_print("Stored as cmake/pgo/${name}.profdata, with what matched then beside it.
A table in cmake/settings names the profile of each processor: docs/development/BUILDING.md.")
endfunction()

function(scfa_profile)
  if(ARGC EQUAL 0)
    _scfa_profile_record()
  elseif(ARGC EQUAL 1 AND ARGV0 STREQUAL "--compare")
    _scfa_profile_compare()
  elseif(ARGC EQUAL 1 AND ARGV0 STREQUAL "--store")
    _scfa_profile_store(FALSE)
  elseif(ARGC EQUAL 2 AND "--store" IN_LIST ARGV AND "--released" IN_LIST ARGV)
    _scfa_profile_store(TRUE)
  else()
    scfa_refuse(profile "profile takes nothing, --compare, --store or --store --released.")
  endif()
endfunction()
