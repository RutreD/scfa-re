# test dev|release|debug [<part>...] [ctest options]: builds the tests and runs them
#
# Group:     Change the engine
# For:       Every change, before its commit.
# Runs:      The tests of each part that `scfa help` names, all of them without a
#            part. The C++ tests of the parts are one build and one run of ctest,
#            as many at a time as this computer has threads and memory for; the
#            scripts and the recorded games follow, each also after one that
#            failed. When something does not build, the build goes on with
#            the rest, and the tests that need it count as failed. Before a build
#            `cmake --preset` configures its folder; only `dev` and `debug` leave
#            it out when nothing that it reads has changed.
# Arguments: dev      optimized, in the build folder of the game that `play dev`
#                     starts: while you work
#            release  optimized: what a change has to pass
#            debug    not optimized, so slow: to look for a fault, or for one
#                     that only one of the two builds has
#            memory, races, coverage and shipped have a help of their own:
#                     scfa help test memory
#            Behind it the parts, or `changed` alone: the C++ tests, of the rest
#            what the change against upstream's master reaches, and after a
#            change to code the C++ tests again for memory errors and races.
#            Behind them ctest's options, which choose from the C++ tests, and
#            then only those run: -R <regex> the ones whose name matches,
#            --rerun-failed the ones that failed last time, -N lists them and
#            runs none. ctest looks at them before anything is built.
#            --no-cpp  leaves out the C++ tests, for a computer without a
#                      compiler
#            --plan    with `changed`: of the C++ tests only those that the
#                      change reaches, by `check --plan`, and all of them where
#                      the plan does not bound the change. While you work; a
#                      change has to pass them all
# Example:   scfa test dev server
# Time:      Long in a new folder, where everything is built first; later only
#            what changed is built, and the tests take minutes.
# Results:   In Testing/Temporary of build/<os>-<arch>-test, -dev or -debug:
#            LastTest.log with the output of every test,
#            LastTestsFailed.log with the names of the tests that failed. The
#            parts have their own places.
# Exit:      0 when everything was built and passed; else not 0, and the last
#            lines name what failed and how to repeat only that. A part that
#            another system does is named and is no failure; a program that this
#            computer lacks is one.

include("${SCFA_ROOT}/cmake/launch/change.cmake")
include("${SCFA_ROOT}/cmake/launch/plan.cmake")

# Each file in test/ is a part or a way to test, with a function scfa_test_<name>. A part that a change can ask for names
# in SCFA_TEST_FINDER_<part> the function that finds the changed file (scfa_reason); one without it runs with `changed`
# every time. SCFA_TEST_NEEDS_<part> are the programs that a part needs: its SCFA_NEEDS.
set(SCFA_TEST_PARTS "")
scfa_glob_pattern(_scfa_pattern "${CMAKE_CURRENT_LIST_DIR}")
file(GLOB _files "${_scfa_pattern}/test/*.cmake")
foreach(_file IN LISTS _files)
  include("${_file}")
endforeach()
set(SCFA_NEEDS "") # what one part needs, the others do not

# Sets SCFA_TEST_PARTS_ASKED and SCFA_BUILD_TARGETS for the C++ parts <...>, or neither for all of them.
macro(scfa_choose_cpp)
  set(SCFA_TEST_PARTS_ASKED ${ARGN})
  set(SCFA_BUILD_TARGETS ${ARGN})
  list(TRANSFORM SCFA_BUILD_TARGETS PREPEND "scfa_tests_")
endmacro()

# Runs `scfa test <how> <part>` in a process of its own, as a part may end its script, and without the C++ tests, which
# run once for all parts. Sets <out> to the status.
function(scfa_test_apart out how part)
  if(SCFA_DRY_RUN)
    if(part STREQUAL "replays")
      scfa_test_replays("${how}")
    else()
      cmake_language(CALL "scfa_test_${part}")
    endif()
    scfa_unlock()
    set(${out} 0 PARENT_SCOPE)
    return()
  endif()
  set(words test "${how}" "${part}")
  if(part IN_LIST SCFA_CPP_PARTS) # its C++ tests run with the others
    list(APPEND words --no-cpp)
  endif()
  set(ENV{SCFA_PART_OF} 1) # it leaves the last line to this command
  scfa_try(status cmake -P cmake/launch/scfa.cmake -- ${words})
  unset(ENV{SCFA_PART_OF})
  if(status EQUAL 0)
    set_property(GLOBAL APPEND PROPERTY SCFA_DONE "${part}")
  endif()
  set(${out} "${status}" PARENT_SCOPE)
endfunction()

function(scfa_test)
  scfa_read_words(it test ${ARGV})
  set(options ${it_OPTIONS})
  set(planned OFF)
  if("--plan" IN_LIST options)
    if(NOT it_CHANGED)
      scfa_refuse_words("--plan chooses from what changed, so it stands behind `changed`." test "${it_HOW}"
        "${it_SYSTEM}" changed)
    endif()
    list(REMOVE_ITEM options --plan)
    set(planned ON)
  endif()
  if("--no-cpp" IN_LIST options AND "replays" IN_LIST it_PARTS)
    if("replays" IN_LIST it_NAMED)
      scfa_refuse_words("The recorded games are played by a C++ program, so not with --no-cpp." test "${it_HOW}"
        "${it_SYSTEM}" ${it_NAMED})
    endif()
    list(REMOVE_ITEM it_PARTS replays)
    list(APPEND it_LEFT "replays (a C++ program plays them)")
  endif()
  if(it_PARTS STREQUAL "replays")
    scfa_test_replays("${it_HOW}" ${options})
    return()
  endif()

  set(cpp "")
  set(every "") # the C++ parts of this system
  set(others "")
  foreach(part IN LISTS SCFA_PARTS)
    if(part IN_LIST SCFA_CPP_PARTS)
      scfa_can(runs test "${it_HOW}" "${part}" "${it_SYSTEM}")
      if(runs)
        list(APPEND every "${part}")
      endif()
      if(part IN_LIST it_PARTS)
        list(APPEND cpp "${part}")
      endif()
    endif()
    if(part IN_LIST it_PARTS AND COMMAND "scfa_test_${part}")
      list(APPEND others "${part}")
    endif()
  endforeach()
  set(chosen ${cpp})
  if(cpp STREQUAL every)
    set(chosen "")
  endif()
  set(no_cpp OFF)
  if("--no-cpp" IN_LIST options)
    set(no_cpp ON)
    list(REMOVE_ITEM options --no-cpp)
    set(cpp "")
    if(NOT others)
      scfa_refuse_words("With --no-cpp nothing of it is left to run." test "${it_HOW}" "${it_SYSTEM}" ${it_PARTS})
    endif()
  endif()
  # What was named is run or refused. Only what `all`, or no word, brought may stay out where the options need it.
  if(options AND cpp)
    if(it_CHANGED)
      scfa_refuse_words("`changed` chooses by itself, so it takes none of ctest's options." test "${it_HOW}"
        "${it_SYSTEM}" changed)
    endif()
    foreach(part IN LISTS others)
      if(part IN_LIST it_NAMED AND NOT part IN_LIST SCFA_CPP_PARTS)
        scfa_refuse_words("ctest's options choose from the C++ tests, and ${part} has none." test "${it_HOW}"
          "${it_SYSTEM}" ${cpp})
      endif()
    endforeach()
  endif()

  if(NOT it_HOW MATCHES "^(dev|release|debug)$") # memory, races, coverage, shipped: builds of their own of the C++ tests
    list(REMOVE_ITEM others ${SCFA_CPP_PARTS}) # of `tools` its C++ tests, not those in other languages
    if(options)
      set(others "") # ctest's options choose from the C++ tests
    endif()
    if(NOT cpp AND others MATCHES "^[a-z]+$")
      cmake_language(CALL "scfa_test_${others}")
      return()
    endif()
    set(status 0)
    foreach(part IN LISTS others) # first, as the C++ tests end the script when they fail
      scfa_test_apart(part_status "${it_HOW}" "${part}")
      if(NOT part_status EQUAL 0)
        message("again: ${SCFA_COMMAND} test ${it_HOW} ${part}")
        set(status "${part_status}")
      endif()
    endforeach()
    if(cpp)
      set(SCFA_CPP_PARTS_ASKED ${cpp}) # by name, for WSL, which has other parts
      scfa_make_for("${it_TARGET}")
      scfa_choose_cpp(${chosen})
      cmake_language(CALL "scfa_test_${it_HOW}" ${options})
    endif()
    if(NOT status EQUAL 0)
      scfa_exit("${status}")
    endif()
    return()
  endif()
  if(options AND NOT (others STREQUAL "scripts" AND NOT cpp)) # ctest's: they choose from the C++ tests alone
    if(NOT cpp)
      scfa_refuse_words("${it_PARTS} takes no options, not ${options}." test "${it_HOW}" "${it_SYSTEM}" ${it_PARTS})
    endif()
    list(REMOVE_ITEM others ${SCFA_CPP_PARTS})
    set(it_LEFT "")
    if(others)
      list(JOIN others " and " left)
      set(it_LEFT "${left} (these options choose from the C++ tests)")
    endif()
    set(others "")
  endif()
  if(NOT cpp AND others MATCHES "^[a-z]+$") # one part alone
    cmake_language(CALL "scfa_test_${others}" ${options})
    return()
  endif()

  set(status 0)
  set(failed "")
  if(cpp AND planned)
    scfa_plan_here(state why targets tests products)
    if(NOT state STREQUAL "planned")
      scfa_print("C++ tests: all of them, because ${why}")
    elseif(NOT tests)
      scfa_print("C++ tests: none, the change reaches no test of ${SCFA_HOST}")
      set(cpp "")
    else()
      if(DEFINED ENV{SCFA_TEST_QUICK})
        scfa_build_of(profile test "${it_HOW}")
        scfa_plan_slow_tests(slow "${profile}" ${tests})
        if(slow)
          list(REMOVE_ITEM tests ${slow})
          list(JOIN slow ", " slow)
          list(APPEND it_LEFT "${slow} (more than ${SCFA_PLAN_QUICK_SECONDS} s a run here, so --quick leaves \
${SCFA_COMMAND} check to run it)")
        endif()
      endif()
      list(LENGTH tests count)
      if(count EQUAL 0)
        scfa_print("C++ tests: none, the change reaches only tests that --quick leaves out")
        set(cpp "")
      else()
        scfa_print("C++ tests: the ${count} that the change reaches; ${SCFA_COMMAND} check --plan says why")
      endif()
    endif()
  endif()
  if(cpp)
    scfa_choose_cpp(${chosen})
    set(only "")
    if(planned AND state STREQUAL "planned")
      # The programs of these tests and what starts them, and no program that only a player starts.
      list(REMOVE_ITEM targets ${products})
      set(SCFA_BUILD_TARGETS ${targets})
      set(SCFA_TEST_PARTS_ASKED "")
      list(TRANSFORM tests REPLACE "([][+.*()^$?|\\\\])" "\\\\\\1")
      list(JOIN tests "|" names)
      set(only -R "^(${names})$")
    endif()
    scfa_build_of(profile test "${it_HOW}")
    scfa_build_tests(test "${profile}" failure ${options} ${only})
    scfa_try_tests(status "${profile}" "test ${it_HOW}" "${failure}" ${options} ${only})
    scfa_unlock()
    if(NOT status EQUAL 0)
      list(APPEND failed "${status_AGAIN}")
    endif()
  endif()

  # A failed part says nothing about the others, so each runs.
  set(follow $ENV{SCFA_PARTS_FOLLOW}) # `check` runs these itself
  foreach(part IN LISTS others)
    if(part IN_LIST follow OR (it_CHANGED AND part STREQUAL "replays"))
      continue()
    endif()
    if(it_CHANGED AND DEFINED SCFA_TEST_FINDER_${part})
      scfa_asks_for("${part}" asks "${SCFA_TEST_FINDER_${part}}")
      if(NOT asks)
        continue()
      endif()
    endif()
    if(part STREQUAL "replays")
      scfa_replays_lack(lacks)
      if(lacks AND "replays" IN_LIST it_NAMED)
        message("failed: test ${it_HOW} replays: ${lacks}")
        list(APPEND failed "${SCFA_COMMAND} test ${it_HOW} replays")
        set(status 1)
        continue()
      elseif(lacks) # nobody can install the game for this
        list(APPEND it_LEFT "replays (${lacks})")
        continue()
      endif()
    endif()
    scfa_test_apart(part_status "${it_HOW}" "${part}")
    if(NOT part_status EQUAL 0)
      list(APPEND failed "${SCFA_COMMAND} test ${it_HOW} ${part}")
      set(status "${part_status}")
    endif()
  endforeach()

  # The same C++ tests once more, for memory errors and for data races, when code or its build changed.
  if(it_CHANGED AND NOT no_cpp AND DEFINED ENV{SCFA_TEST_QUICK})
    list(APPEND it_LEFT "memory and races (--quick leaves them to ${SCFA_COMMAND} check)")
  elseif(it_CHANGED AND NOT no_cpp)
    foreach(how IN ITEMS memory races)
      scfa_asks_for("${how}" asks "${SCFA_TEST_FINDER_${how}}")
      if(asks AND DEFINED SCFA_IN_WSL_test_${how} AND NOT SCFA_DRY_RUN)
        scfa_wsl_lacks(lacks _)
        if(lacks) # WSL is no part of Windows, so without it the change has not failed
          list(APPEND it_LEFT "${how} (${lacks})")
          continue()
        endif()
      endif()
      if(asks AND SCFA_DRY_RUN)
        cmake_language(CALL "scfa_test_${how}")
        scfa_unlock()
      elseif(asks)
        scfa_try(part_status cmake -P cmake/launch/scfa.cmake -- test ${how})
        if(NOT part_status EQUAL 0)
          list(APPEND failed "${SCFA_COMMAND} test ${how}")
          set(status "${part_status}")
        endif()
      endif()
    endforeach()
  endif()
  if(it_CHANGED)
    scfa_reason(because scfa_changed_for_replays)
    if(because)
      list(APPEND it_LEFT "replays (${because}: ${SCFA_COMMAND} test ${it_HOW} replays)")
    endif()
  endif()

  scfa_say_what_is_left(${it_LEFT})
  if(failed)
    list(JOIN failed "\nagain: " failed)
    message("again: ${failed}")
    scfa_exit("${status}")
  endif()
endfunction()
