# .github/scripts/raise-tools.sh and .github/scripts/tool-updates-report.sh with the real git against a bare
# repository of its own in WORK, and only gh imitated: the remote is reached as https://github.com/One/checkout.git
# through GIT_CONFIG_GLOBAL (url.<bare>.insteadOf, in the state folder of each case), and a pre-receive hook in the
# bare repository prints GitHub's refusal lines and refuses the push.
#
# The two refusal literals are GitHub's own words, quoted in the issue
# https://github.com/Draiget/scfa-re/issues/1446
# from its runs:
# https://github.com/Draiget/scfa-re/actions/runs/52433947695
#   "Cannot create ref due to creations being restricted" (the ruleset), and
# https://github.com/Draiget/scfa-re/actions/runs/52885717066
#   "refusing to allow a GitHub App to create or update workflow .github/workflows/asan.yml without workflows permission"
# (the workflow file, in backticks there). The hook prints the whole answer of those runs, line by line;
# git puts its "remote: " before each.
#
# Cases, each set up alone and judged alone (a failure in one never hides the next): that ruleset and that workflow
# file and both together (refused-..., green); GH013 alone and a known refusal beside an unknown one (red, no word,
# GitHub's text kept); another refusal (red, no word); a master that moved on (the pushed commit stands on the
# newest master and carries its workflow file); a master that held a row since the look (not raised, red by the
# raise's own judgment) and one that took the row already (nothing); rows that stand already on the branch (the
# branch does not move, though a difference in any other file pushes); gh refusing the pull request with the one
# known sentence (ready) and with another error (red); an open pull request (edited, not created); nothing to raise
# (nothing); both legs, FREE and PROOF. The report script is then run with the words of the raise, and its lines
# are read back: which refusal, each cure, a ready branch, and a leg that failed - never "nothing" for it.
# ctest runs it as `launch_raise_tools`, chosen with the other launch tests (check-files.yml runs -R "^launch_"):
#
#   cmake -DWORK=<a folder of its own> [-DRAISE_SCRIPT=<script>] [-DREPORT_SCRIPT=<script>] -P tests/launch/raise-tools.cmake
#
# RAISE_SCRIPT and REPORT_SCRIPT default to the two scripts of this checkout; with the script of master there,
# this test is red. It needs bash and git, as the scripts themselves do (on Windows: the bash of Git, found by
# path). Without bash it fails, on every system alike, never skipped.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ScfaPolicy.cmake" NO_POLICY_SCOPE)

if(NOT IS_ABSOLUTE "${WORK}")
  message(FATAL_ERROR "Give WORK the full path of a folder for the raise-tools test")
endif()
get_filename_component(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT DEFINED RAISE_SCRIPT OR RAISE_SCRIPT STREQUAL "")
  set(RAISE_SCRIPT "${SOURCE}/.github/scripts/raise-tools.sh")
endif()
get_filename_component(RAISE_SCRIPT "${RAISE_SCRIPT}" ABSOLUTE)
if(NOT EXISTS "${RAISE_SCRIPT}")
  message(FATAL_ERROR "There is no script ${RAISE_SCRIPT} for the raise-tools test")
endif()
if(NOT DEFINED REPORT_SCRIPT OR REPORT_SCRIPT STREQUAL "")
  set(REPORT_SCRIPT "${SOURCE}/.github/scripts/tool-updates-report.sh")
endif()
get_filename_component(REPORT_SCRIPT "${REPORT_SCRIPT}" ABSOLUTE)
if(NOT EXISTS "${REPORT_SCRIPT}")
  message(FATAL_ERROR "There is no script ${REPORT_SCRIPT} for the raise-tools test")
endif()
find_program(BASH bash)
if(NOT BASH)
  set(_git_bash_paths "C:/Program Files/Git/bin" "C:/Program Files (x86)/Git/bin")
  if(DEFINED ENV{ProgramFiles})
    list(APPEND _git_bash_paths "$ENV{ProgramFiles}/Git/bin")
  endif()
  find_program(BASH NAMES bash.exe bash PATHS ${_git_bash_paths} NO_DEFAULT_PATH)
endif()
if(NOT BASH)
  message(FATAL_ERROR "The raise-tools test needs bash (on Windows: the bash of Git in PATH or under Program Files), and there is none here: .github/scripts/raise-tools.sh cannot run")
endif()
find_program(RAISE_TOOLS_GIT git)
if(NOT RAISE_TOOLS_GIT)
  message(FATAL_ERROR "The raise-tools test needs git, and PATH has none")
endif()
if(CMAKE_HOST_WIN32)
  set(path_sep ";")
else()
  set(path_sep ":")
endif()

# Only gh is imitated. State in $FAKE_STATE: gh-mode (ok, refuse-pr with the one known sentence, or pr-other),
# pull-number and issue-number when an open pull request or issue stands.
set(bin "${WORK}/bin")
file(MAKE_DIRECTORY "${bin}")
file(WRITE "${bin}/gh" [=[#!/usr/bin/env bash
printf '%s\n' "$*" >> "$FAKE_STATE/gh-calls.log"
mode=$(cat "$FAKE_STATE/gh-mode" 2> /dev/null || echo ok)
case "${1-} ${2-}" in
  'pr list')
    if [[ $* == *"--state all"* ]]; then
      :
    elif [[ -f $FAKE_STATE/pull-number ]]; then
      cat "$FAKE_STATE/pull-number"
    fi
    ;;
  'pr create')
    if [[ $mode == refuse-pr ]]; then
      echo "GraphQL: GitHub Actions is not permitted to create or approve pull requests." >&2
      exit 1
    elif [[ $mode == pr-other ]]; then
      echo "some other refusal of GitHub" >&2
      exit 1
    fi
    echo "https://github.com/One/checkout/pull/1"
    ;;
  'pr view') echo "the former body" ;;
  'pr edit'|'pr close') ;;
  'issue list')
    if [[ -f $FAKE_STATE/issue-number ]]; then
      cat "$FAKE_STATE/issue-number"
    fi
    ;;
  'issue create'|'issue edit'|'issue close') ;;
  *) printf 'fake gh does not know: %s\n' "$*" >&2; exit 1 ;;
esac
]=])
file(CHMOD "${bin}/gh" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

string(REPEAT "1" 64 digest)
set(tools_text "scfa_tool(ALL cmake RELEASE 4.0\n  FREE \"builds or checks, and is in nothing that a player gets\"\n  NEWEST github:Kitware/CMake\n  URL any https://example.org/cmake-<release>.tar.gz\n  SHA256 any ${digest})\n\nscfa_library(first RELEASE 1.0\n  FREE \"drawing alone\"\n  NEWEST github:One/first\n  URL any https://github.com/One/first/releases/download/v<release>/first-<release>.tar.gz\n  SHA256 any ${digest})\n\nscfa_library(second RELEASE 1.0\n  PROOF \"recorded games\"\n  NEWEST github:One/second\n  URL any https://github.com/One/second/releases/download/v<release>/second-<release>.tar.gz\n  SHA256 any ${digest})\n")
set(raise_free "LIBRARY first RELEASE 2.0")
set(raise_proof "LIBRARY second RELEASE 2.0")

# A git command in dir, which has to stand; anything else stops the test at once, with git's own words.
function(git_ok dir)
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" ${ARGN} WORKING_DIRECTORY "${dir}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "git ${ARGN} in ${dir} ended with ${rc}: ${out} ${err}")
  endif()
endfunction()

# Sets up one case in WORK/<name>: a bare remote.git (the remote), a seed that pushes master to it, and a checkout
# cloned from it before anything moves on. The pre-receive hook reads push-mode in the bare repository: ok lets the
# push through, every other mode prints a refusal and stops it. Sets case_dir, state, bare, seed and checkout.
function(setup_case case_name)
  set(case_dir "${WORK}/${case_name}")
  set(state "${case_dir}/state")
  set(bare "${case_dir}/remote.git")
  set(seed "${case_dir}/seed")
  set(checkout "${case_dir}/checkout")
  file(REMOVE_RECURSE "${case_dir}")
  file(MAKE_DIRECTORY "${state}" "${seed}/cmake/settings" "${seed}/.github/workflows")
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" init --bare --quiet --initial-branch=master "${bare}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "git init --bare ${bare} ended with ${rc}: ${out} ${err}")
  endif()
  file(WRITE "${bare}/hooks/pre-receive" [=[#!/bin/sh
mode=$(cat "$GIT_DIR/push-mode" 2> /dev/null || cat push-mode 2> /dev/null || echo ok)
header() {
  printf '%s\n' \
    'error: GH013: Repository rule violations found for refs/heads/bot/tools-free.' \
    'Review all repository rules at https://github.com/Draiget/scfa-re/rules?ref=refs%2Fheads%2Fbot%2Ftools-free' \
    '' >&2
}
ruleset() {
  printf '%s\n' '- Cannot create ref due to creations being restricted.' '' >&2
}
workflow() {
  printf '%s\n' \
    '- refusing to allow a GitHub App to create or update workflow `.github/workflows/asan.yml` without `workflows` permission' \
    '' >&2
}
case "$mode" in
  ok) exit 0 ;;
  ruleset) header; ruleset ;;
  workflow) header; workflow ;;
  both) header; ruleset; workflow ;;
  gh013) header ;;
  mixed)
    header
    ruleset
    printf '%s\n' '- Some other refusal of GitHub.' >&2
    ;;
  *)
    printf '%s\n' \
      'error: an answer this script does not know' >&2
    ;;
esac
exit 1
]=])
  file(CHMOD "${bare}/hooks/pre-receive" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
  file(WRITE "${bare}/push-mode" "ok\n")
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" init --quiet --initial-branch=master "${seed}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "git init ${seed} ended with ${rc}: ${out} ${err}")
  endif()
  git_ok("${seed}" config user.name "raise-tools test")
  git_ok("${seed}" config user.email "raise-tools-test@example.org")
  foreach(copy IN ITEMS ScfaToolRaise.cmake ScfaTools.cmake ScfaPolicy.cmake ScfaGitVariables.cmake ScfaXcode.cmake)
    file(COPY "${SOURCE}/cmake/${copy}" DESTINATION "${seed}/cmake")
  endforeach()
  file(WRITE "${seed}/cmake/settings/tools.cmake" "${tools_text}")
  file(WRITE "${seed}/.github/workflows/asan.yml" "name: asan-old\n")
  git_ok("${seed}" add -A)
  git_ok("${seed}" commit --quiet -m "the base of the test")
  git_ok("${seed}" push --quiet "${bare}" HEAD:refs/heads/master)
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" clone --quiet "${bare}" "${checkout}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "No copy of the test's own repository ${bare}: ${rc}: ${out} ${err}")
  endif()
  file(TO_CMAKE_PATH "${bare}" bare_cmake)
  file(WRITE "${state}/gitconfig" "[url \"${bare_cmake}\"]\n\tinsteadOf = https://github.com/One/checkout.git\n")
  file(WRITE "${state}/gh-mode" "ok\n")
  set(case_dir "${case_dir}" PARENT_SCOPE)
  set(state "${state}" PARENT_SCOPE)
  set(bare "${bare}" PARENT_SCOPE)
  set(seed "${seed}" PARENT_SCOPE)
  set(checkout "${checkout}" PARENT_SCOPE)
endfunction()

# Runs the real raise script in the checkout of the case, against its bare remote as https://github.com/One/checkout.git,
# for one leg: raises for kind on branch, told as outcome_name. Sets rc, out, err and outcome_name.
function(run_case raises kind branch outcome_name)
  set(ENV{PATH} "${bin}${path_sep}$ENV{PATH}")
  set(ENV{FAKE_STATE} "${state}")
  set(ENV{RAISES} "${raises}")
  set(ENV{ANSWERS} "success")
  set(ENV{KIND} "${kind}")
  set(ENV{BRANCH} "${branch}")
  set(ENV{TITLE} "build(deps): raise tools in the test")
  set(ENV{GITHUB_REPOSITORY} "One/checkout")
  set(ENV{GH_TOKEN} "fake")
  set(ENV{OUTCOME} "${outcome_name}")
  set(ENV{GITHUB_OUTPUT} "${state}/github-output.txt")
  set(ENV{GIT_CONFIG_GLOBAL} "${state}/gitconfig")
  set(ENV{GIT_CONFIG_NOSYSTEM} "1")
  file(REMOVE "${state}/github-output.txt")
  execute_process(COMMAND "${BASH}" "${RAISE_SCRIPT}"
    WORKING_DIRECTORY "${checkout}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  set(rc "${rc}" PARENT_SCOPE)
  set(out "${out}" PARENT_SCOPE)
  set(err "${err}" PARENT_SCOPE)
  set(outcome_name "${outcome_name}" PARENT_SCOPE)
endfunction()

# Runs the real report script with the words of the two legs and the result of their job. Sets rc, out, err, and
# <outvar> to the report it wrote ("" when it wrote none).
function(run_report free proof result outvar)
  set(ENV{PATH} "${bin}${path_sep}$ENV{PATH}")
  set(ENV{FAKE_STATE} "${state}")
  set(ENV{GH_TOKEN} "fake")
  set(ENV{GH_REPO} "One/checkout")
  set(ENV{TOOL_ISSUE_TITLE} "Build: newer releases of the tools are out")
  set(ENV{RUNNER_TEMP} "${state}/runner")
  set(ENV{GITHUB_SERVER_URL} "https://github.com")
  set(ENV{GITHUB_RUN_ID} "1")
  set(ENV{REPORT} " ") # one blank: an empty value would take REPORT out of the environment altogether
  set(ENV{LOOKED} "success")
  set(ENV{WHOLE} "yes")
  set(ENV{FREE} "${free}")
  set(ENV{PROOF} "${proof}")
  set(ENV{RAISE_RESULT} "${result}")
  file(MAKE_DIRECTORY "${state}/runner")
  file(REMOVE "${state}/runner/report.md" "${state}/gh-calls.log")
  execute_process(COMMAND "${BASH}" "${REPORT_SCRIPT}"
    WORKING_DIRECTORY "${checkout}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  set(rc "${rc}" PARENT_SCOPE)
  set(out "${out}" PARENT_SCOPE)
  set(err "${err}" PARENT_SCOPE)
  set(text "")
  if(EXISTS "${state}/runner/report.md")
    file(READ "${state}/runner/report.md" text)
  endif()
  set(${outvar} "${text}" PARENT_SCOPE)
endfunction()

# One judged case: a failure is noted and the test goes on to the next case, never hidden by this one.
function(expect_word label wanted)
  if(NOT EXISTS "${state}/github-output.txt")
    message(SEND_ERROR "${label}: the script told no word. Exit ${rc}, output: ${out} ${err}")
    return()
  endif()
  file(READ "${state}/github-output.txt" got)
  string(STRIP "${got}" got)
  if(NOT got STREQUAL "${outcome_name}=${wanted}")
    message(SEND_ERROR "${label}: the word is \"${got}\", not \"${outcome_name}=${wanted}\". Exit ${rc}, output: ${out} ${err}")
  endif()
endfunction()

function(expect_no_word label)
  if(EXISTS "${state}/github-output.txt")
    file(READ "${state}/github-output.txt" got)
    if(got MATCHES "${outcome_name}=")
      message(SEND_ERROR "${label}: a failure told a word: ${got}")
    endif()
  endif()
endfunction()

function(expect_has label text part)
  string(FIND "${text}" "${part}" at)
  if(at EQUAL -1)
    message(SEND_ERROR "${label}: no \"${part}\" in:\n${text}")
  endif()
endfunction()

function(expect_lacks label text part)
  string(FIND "${text}" "${part}" at)
  if(NOT at EQUAL -1)
    message(SEND_ERROR "${label}: still has \"${part}\" in:\n${text}")
  endif()
endfunction()

function(expect_green label)
  if(NOT rc EQUAL 0)
    message(SEND_ERROR "${label}: the script ended with ${rc}, not green: ${out} ${err}")
  endif()
endfunction()

function(expect_red label)
  if(rc EQUAL 0)
    message(SEND_ERROR "${label}: the script went through as green")
  endif()
endfunction()

# The tip of refs/heads/<ref> in the bare remote of the case, or "" when there is none.
function(branch_tip out ref)
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" "--git-dir=${bare}" rev-parse --verify --quiet "refs/heads/${ref}"
    OUTPUT_VARIABLE tip RESULT_VARIABLE rc)
  string(STRIP "${tip}" tip)
  if(NOT rc EQUAL 0)
    set(tip "")
  endif()
  set(${out} "${tip}" PARENT_SCOPE)
endfunction()

# The parent of <ref> in the bare remote of the case, or "" when there is none: a missing ref is a
# judged failure of the case, noted like any other, and the next case still runs.
function(commit_parent out ref)
  set(parent "")
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" "--git-dir=${bare}" rev-parse --verify --quiet "${ref}^"
    OUTPUT_VARIABLE got_parent RESULT_VARIABLE rc ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(SEND_ERROR "git rev-parse ${ref}^ in ${bare} ended with ${rc}: ${err}")
  else()
    string(STRIP "${got_parent}" parent)
  endif()
  set(${out} "${parent}" PARENT_SCOPE)
endfunction()

# The text of <path> at <ref> in the bare remote of the case, by git itself, or "" when there is none.
function(bare_show out ref path)
  set(text "")
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" "--git-dir=${bare}" show "${ref}:${path}"
    OUTPUT_VARIABLE got_text RESULT_VARIABLE rc ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(SEND_ERROR "git show ${ref}:${path} in ${bare} ended with ${rc}: ${err}")
  else()
    set(text "${got_text}")
  endif()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# The text of <path>, or "" when it is not there.
function(read_or_empty out path)
  set(text "")
  if(EXISTS "${path}")
    file(READ "${path}" text)
  endif()
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# The branch <branch> stands in the bare remote and carries <part> in its settings file.
function(expect_raised label branch part)
  branch_tip(tip "${branch}")
  if(tip STREQUAL "")
    message(SEND_ERROR "${label}: no branch ${branch} stands in the bare remote")
    return()
  endif()
  bare_show(text "${branch}" cmake/settings/tools.cmake)
  expect_has("${label}" "${text}" "${part}")
endfunction()

# A branch bot/tools-free made by hand in a helper clone: the raised first row, and with extra, one more file too.
# Sets before to its tip in the bare remote.
function(standing_branch extra)
  set(helper "${case_dir}/helper")
  execute_process(COMMAND "${RAISE_TOOLS_GIT}" clone --quiet "${bare}" "${helper}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "No copy of the test's own repository ${bare} for the branch that stands: ${rc}: ${out} ${err}")
  endif()
  git_ok("${helper}" config user.name "raise-tools test")
  git_ok("${helper}" config user.email "raise-tools-test@example.org")
  git_ok("${helper}" checkout --quiet -b bot/tools-free)
  file(READ "${helper}/cmake/settings/tools.cmake" helper_tools)
  string(REPLACE "first RELEASE 1.0" "first RELEASE 2.0" helper_tools "${helper_tools}")
  file(WRITE "${helper}/cmake/settings/tools.cmake" "${helper_tools}")
  if(extra)
    file(WRITE "${helper}/extra.txt" "stands here alone\n")
  endif()
  git_ok("${helper}" add -A)
  git_ok("${helper}" commit --quiet -m "the raised rows, made by hand in the test")
  git_ok("${helper}" push --quiet "${bare}" HEAD:refs/heads/bot/tools-free)
  branch_tip(tip bot/tools-free)
  set(before "${tip}" PARENT_SCOPE)
endfunction()

# ---- The refusal of the ruleset: green, refused-ruleset, no branch ----
setup_case(ruleset)
file(WRITE "${bare}/push-mode" "ruleset\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("the refusal of the ruleset")
expect_word("the refusal of the ruleset" refused-ruleset)
branch_tip(tip bot/tools-free)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "the refusal of the ruleset left a branch ${tip} standing")
endif()

# ---- The refusal of a workflow file: green, refused-workflow, no branch ----
setup_case(workflow)
file(WRITE "${bare}/push-mode" "workflow\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("the refusal of a workflow file")
expect_word("the refusal of a workflow file" refused-workflow)
branch_tip(tip bot/tools-free)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "the refusal of a workflow file left a branch ${tip} standing")
endif()

# ---- Both refusals in one answer: green, both words, no branch ----
setup_case(both)
file(WRITE "${bare}/push-mode" "both\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("both refusals together")
expect_word("both refusals together" refused-ruleset-workflow)
branch_tip(tip bot/tools-free)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "both refusals together left a branch ${tip} standing")
endif()

# ---- GH013 alone, without its reason: red, no word, GitHub's text kept ----
setup_case(gh013)
file(WRITE "${bare}/push-mode" "gh013\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_red("GH013 alone")
expect_no_word("GH013 alone")
expect_has("GH013 alone" "${err}" "GH013")

# ---- A known refusal beside an unknown one: red, no word, GitHub's text kept ----
setup_case(mixed)
file(WRITE "${bare}/push-mode" "mixed\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_red("a known refusal beside an unknown one")
expect_no_word("a known refusal beside an unknown one")
expect_has("a known refusal beside an unknown one" "${err}" "Some other refusal of GitHub")

# ---- An answer that is none of the refusals: red, and no word ----
setup_case(unknown)
file(WRITE "${bare}/push-mode" "other\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_red("a failure of the push that is none of the refusals")
expect_no_word("a failure of the push that is none of the refusals")

# ---- The refusal of the ruleset, on the PROOF leg ----
setup_case(ruleset-proof)
file(WRITE "${bare}/push-mode" "ruleset\n")
run_case("${raise_proof}" PROOF bot/tools-proof proof)
expect_green("the refusal of the ruleset on the PROOF leg")
expect_word("the refusal of the ruleset on the PROOF leg" refused-ruleset)
branch_tip(tip bot/tools-proof)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "the refusal on the PROOF leg left a branch ${tip} standing")
endif()

# ---- A master that moved on with a changed workflow file: the pushed commit stands on it ----
setup_case(moved)
file(WRITE "${seed}/.github/workflows/asan.yml" "name: asan-new\n")
git_ok("${seed}" add -A)
git_ok("${seed}" commit --quiet -m "master changed the workflow file")
git_ok("${seed}" push --quiet "${bare}" HEAD:refs/heads/master)
branch_tip(master_tip master)
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("a master that moved on")
expect_word("a master that moved on" pushed)
commit_parent(parent bot/tools-free)
if(NOT parent STREQUAL "${master_tip}")
  message(SEND_ERROR "the pushed commit's parent is ${parent}, not the newest master ${master_tip}")
endif()
bare_show(pushed_asan bot/tools-free .github/workflows/asan.yml)
if(NOT pushed_asan STREQUAL "name: asan-new\n")
  message(SEND_ERROR "the pushed commit carries a workflow file older than master's: ${pushed_asan}")
endif()
expect_raised("a master that moved on" bot/tools-free "first RELEASE 2.0")

# ---- A push that stands, on each leg ----
setup_case(accepted)
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("a push that stands")
expect_word("a push that stands" pushed)
expect_raised("a push that stands" bot/tools-free "first RELEASE 2.0")

setup_case(accepted-proof)
run_case("${raise_proof}" PROOF bot/tools-proof proof)
expect_green("a push that stands on the PROOF leg")
expect_word("a push that stands on the PROOF leg" pushed)
expect_raised("a push that stands on the PROOF leg" bot/tools-proof "second RELEASE 2.0")

# ---- The same rows are there already: the branch does not move, and its pull request is opened ----
setup_case(already)
standing_branch(FALSE)
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("rows that stand already")
expect_word("rows that stand already" pushed)
branch_tip(after bot/tools-free)
if(NOT after STREQUAL before)
  message(SEND_ERROR "rows that stand already moved the branch from ${before} to ${after}")
endif()
read_or_empty(calls "${state}/gh-calls.log")
expect_has("rows that stand already" "${calls}" "pr create")

# ---- The same rows, but the branch differs in another file: the new commit is pushed ----
setup_case(already-elsewhere)
standing_branch(TRUE)
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("rows that stand already elsewhere")
expect_word("rows that stand already elsewhere" pushed)
branch_tip(after bot/tools-free)
if(after STREQUAL before)
  message(SEND_ERROR "a branch that differs in another file was not replaced")
endif()
expect_raised("rows that stand already elsewhere" bot/tools-free "first RELEASE 2.0")

# ---- The same rows already, and no pull request may be opened by a workflow: ready, branch unmoved ----
setup_case(already-ready)
standing_branch(FALSE)
file(WRITE "${state}/gh-mode" "refuse-pr\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("rows that stand already without a pull request")
expect_word("rows that stand already without a pull request" ready)
branch_tip(after bot/tools-free)
if(NOT after STREQUAL before)
  message(SEND_ERROR "rows that stand already without a pull request moved the branch from ${before} to ${after}")
endif()

# ---- gh refuses the pull request with the known sentence: ready, and the branch stands ----
setup_case(ready)
file(WRITE "${state}/gh-mode" "refuse-pr\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("gh refusing the pull request")
expect_word("gh refusing the pull request" ready)
expect_raised("gh refusing the pull request" bot/tools-free "first RELEASE 2.0")

# ---- gh refuses the pull request with another error: red, no word ----
setup_case(pr-other)
file(WRITE "${state}/gh-mode" "pr-other\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_red("gh refusing the pull request with another error")
expect_no_word("gh refusing the pull request with another error")
expect_has("gh refusing the pull request with another error" "${err}" "some other refusal of GitHub")

# ---- An open pull request stands: it is edited, and none is created ----
setup_case(existing-pr)
file(WRITE "${state}/pull-number" "7\n")
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("an open pull request")
expect_word("an open pull request" pushed)
read_or_empty(calls "${state}/gh-calls.log")
expect_has("an open pull request" "${calls}" "pr edit 7")
expect_lacks("an open pull request" "${calls}" "pr create")
expect_raised("an open pull request" bot/tools-free "first RELEASE 2.0")

# ---- Nothing to raise: nothing, and no branch ----
setup_case(nothing)
run_case("\n" FREE bot/tools-free free) # Windows gives a program no variable without a text; the script drops blank lines
expect_green("nothing to raise")
expect_word("nothing to raise" nothing)
branch_tip(tip bot/tools-free)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "nothing to raise left a branch ${tip} standing")
endif()

# ---- A row held on the newer master: not raised (the raise's judgment stops it, red, no word) ----
setup_case(held)
file(READ "${seed}/cmake/settings/tools.cmake" seed_tools)
string(REPLACE "FREE \"drawing alone\"\n" "FREE \"drawing alone\"\n  HELD \"waits in the test\"\n" seed_tools "${seed_tools}")
file(WRITE "${seed}/cmake/settings/tools.cmake" "${seed_tools}")
git_ok("${seed}" add -A)
git_ok("${seed}" commit --quiet -m "master holds the row back")
git_ok("${seed}" push --quiet "${bare}" HEAD:refs/heads/master)
run_case("${raise_free}" FREE bot/tools-free free)
expect_red("a row held on the newer master")
expect_no_word("a row held on the newer master")
branch_tip(tip bot/tools-free)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "a row held on the newer master was pushed as ${tip}")
endif()
file(READ "${checkout}/cmake/settings/tools.cmake" judged_tools)
expect_has("a row held on the newer master" "${judged_tools}" "HELD \"waits in the test\"")
expect_lacks("a row held on the newer master" "${judged_tools}" "first RELEASE 2.0")

# ---- A row the newer master took already: nothing, and no branch ----
setup_case(taken)
file(READ "${seed}/cmake/settings/tools.cmake" seed_tools)
string(REPLACE "first RELEASE 1.0" "first RELEASE 2.0" seed_tools "${seed_tools}")
file(WRITE "${seed}/cmake/settings/tools.cmake" "${seed_tools}")
git_ok("${seed}" add -A)
git_ok("${seed}" commit --quiet -m "master took the row already")
git_ok("${seed}" push --quiet "${bare}" HEAD:refs/heads/master)
run_case("${raise_free}" FREE bot/tools-free free)
expect_green("a row the newer master took already")
expect_word("a row the newer master took already" nothing)
branch_tip(tip bot/tools-free)
if(NOT tip STREQUAL "")
  message(SEND_ERROR "a row the newer master took already left a branch ${tip} standing")
endif()

# ---- The report: each refusal with its own cure ----
setup_case(report-refused)
run_report("refused-ruleset" "refused-workflow" "success" text)
expect_green("the report of the two refusals")
string(FIND "${text}" "bot/tools-proof" proof_at)
if(proof_at EQUAL -1)
  message(SEND_ERROR "the report of the two refusals has no line for bot/tools-proof:\n${text}")
  set(proof_at 0)
endif()
string(SUBSTRING "${text}" 0 ${proof_at} free_part)
string(SUBSTRING "${text}" ${proof_at} -1 proof_part)
expect_has("the report of the ruleset refusal" "${free_part}" "Only admins change branches")
expect_has("the report of the ruleset refusal" "${free_part}" "exclude `bot/tools-*`")
expect_lacks("the report of the ruleset refusal" "${free_part}" "workflow file changed on")
expect_has("the report of the workflow refusal" "${proof_part}" "workflow file changed on")
expect_has("the report of the workflow refusal" "${proof_part}" "next night takes the newest")
expect_lacks("the report of the workflow refusal" "${proof_part}" "Only admins change branches")

# ---- The report: a leg that failed is told as failed, never as nothing ----
setup_case(report-failed)
run_report("" "pushed" "failure" text)
expect_green("the report of a failed leg")
expect_has("the report of a failed leg" "${text}" "**The raise of `bot/tools-free` failed")
expect_lacks("the report of a failed leg" "${text}" "nothing")
read_or_empty(calls "${state}/gh-calls.log")
expect_has("the report of a failed leg" "${calls}" "issue create")

# ---- The report: a ready branch ----
setup_case(report-ready)
run_report("ready" "nothing" "success" text)
expect_green("the report of a ready branch")
expect_has("the report of a ready branch" "${text}" "`bot/tools-free` is ready")
