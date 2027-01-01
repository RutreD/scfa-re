# Runs a step beside the reader of its log, as in a workflow: with WORKS=ON one that counts on, else one that stands. For
# the test Programs.AWorkflowTellsAStepThatStandsFromOneThatWorks.
#
# The step stays at each number until the reader has said it, as nobody knows when a busy computer lets it look again.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

# Ends the step when the reader has not said <text> after two minutes.
function(wait_until_said text)
  foreach(look RANGE 1200)
    file(READ "${SAID}" said)
    string(FIND "${said}" "${text}" at)
    if(NOT at EQUAL -1)
      return()
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.1)
  endforeach()
  message(FATAL_ERROR "The reader never said '${text}'")
endfunction()

if(STEP)
  if(WORKS)
    message("[1/9] first ${ODD}")
    wait_until_said("step: 1 of 9, ")
    message("[2/9] next")
    wait_until_said("step: 2 of 9, ")
    message("[3/9] next")
    wait_until_said("step: 3 of 9, ")
  else()
    message("[1/9] first ${ODD}\n      Start  7: a_test_that_waits")
    wait_until_said("step: 1 of 9, the same for ")
  endif()
  message(FATAL_ERROR "the step fails") # status 1
endif()

if(NOT SAID) # what is said goes through a file, for the step to read
  file(MAKE_DIRECTORY "${WORK}/tmp/logs")
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DWORK=${WORK}" "-DWORKS=${WORKS}" "-DSAID=${WORK}/said"
    -P "${CMAKE_CURRENT_LIST_FILE}" OUTPUT_FILE "${WORK}/said" ERROR_FILE "${WORK}/said")
  file(READ "${WORK}/said" said)
  message("${said}")
  return()
endif()

cmake_path(SET checkout NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../..")
set(SCFA_COMMAND scfa)
set(SCFA_HOST linux-x64)
set(SCFA_ROOT "${checkout}")
include("${checkout}/cmake/launch/steps.cmake")
set(SCFA_PROGRESS_SECONDS 1)
set(SCFA_ROOT "${WORK}")
scfa_pack(odd "-DODD=a b;c]") # an argument that a list would break
string(REPEAT "clang x " 2000 long) # a command line in which one pattern for all of it looks for hours
scfa_run_with_progress(status tmp/logs/step.log step "${CMAKE_COMMAND}" -DSTEP=ON "-DWORKS=${WORKS}" "-DSAID=${SAID}"
  "${odd}" "-DLONG=${long}" -P "${CMAKE_CURRENT_LIST_FILE}")
message("status ${status}")
