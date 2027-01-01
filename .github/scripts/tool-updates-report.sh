#!/usr/bin/env bash
# The report of .github/workflows/tool-updates.yml: writes the one issue of the nightly look from REPORT (the look's
# own text) and from FREE and PROOF, the words .github/scripts/raise-tools.sh decides for the two branches, and
# RAISE_RESULT, the result of the raise job. A leg that was refused is told with the refusal and its cure, a ready
# branch with the command by hand, and a leg that failed as failed - never as nothing.
# https://github.com/Draiget/scfa-re/blob/master/docs/development/TOOLCHAINS.md#changing-a-version
set -euo pipefail
: "${GH_TOKEN?}" "${GH_REPO?}" "${TOOL_ISSUE_TITLE?}" "${RUNNER_TEMP?}" "${GITHUB_SERVER_URL?}" "${GITHUB_RUN_ID?}" \
  "${REPORT?}" "${LOOKED?}" "${WHOLE?}" "${RAISE_RESULT?}"

report="$RUNNER_TEMP/report.md"
: > "$report"
# Lines alone are no report: the issue is closed then.
[[ $REPORT != *[![:space:]]* ]] || printf '%s' "$REPORT" > "$report"
for branch in bot/tools-free bot/tools-proof; do
  # The word of this branch, decided in raise-tools.sh alone. A leg that was skipped left its word empty.
  word=""
  case "$branch" in
    bot/tools-free) word=${FREE:-} ;;
    bot/tools-proof) word=${PROOF:-} ;;
    *) word="" ;;
  esac
  if [[ $word == refused* ]]; then
    {
      echo
      echo "**The branch \`$branch\` was refused by GitHub, so its rows are by hand**"
      if [[ $word == *ruleset* ]]; then
        echo "The ruleset \"Only admins change branches\" refuses every branch it does not except, this one included. Settings, Rulesets: exclude \`bot/tools-*\`, and the next night does the raise and opens its pull request."
      fi
      if [[ $word == *workflow* ]]; then
        echo "A workflow file changed on \`master\` between the checkout and the push, so the commit carried an older one, and a job's token can never push that. The next night takes the newest \`master\` and does it."
      fi
      echo "By hand: [Changing a version](https://github.com/Draiget/scfa-re/blob/master/docs/development/TOOLCHAINS.md#changing-a-version) says how, and once the branch is pushed \`gh pr create --head $branch --fill\` opens its pull request."
    } >> "$report"
  elif [[ $word == ready ]]; then
    {
      echo
      echo "**The branch \`$branch\` is ready, and this repository does not let a workflow open a pull request**"
      echo "(Settings, Actions, General: \"Allow GitHub Actions to create and approve pull requests\"). By hand:"
      echo "\`gh pr create --head $branch --fill\`"
    } >> "$report"
  elif [[ -z $word && $RAISE_RESULT != success && $RAISE_RESULT != skipped ]]; then
    {
      echo
      echo "**The raise of \`$branch\` failed, so its rows stand as they are**"
      echo "Its job ended red: $GITHUB_SERVER_URL/$GH_REPO/actions/runs/$GITHUB_RUN_ID. By hand: [Changing a version](https://github.com/Draiget/scfa-re/blob/master/docs/development/TOOLCHAINS.md#changing-a-version) says how."
    } >> "$report"
  fi
  # The newest one of the branch here, merged or not: a raise is done when its new abilities are taken in. A
  # fork's branch of this name is somebody else's.
  waits=$(gh pr list --head "$branch" --state all --limit 100 --json number,body,state,isCrossRepository \
    --jq 'map(select(.isCrossRepository | not))[0] // empty
    | select(.state != "CLOSED" and (.body | contains("- [ ] **New abilities taken:**"))) | .number')
  if [ -n "$waits" ]; then
    printf '\n**#%s waits for its new abilities:** nobody has written yet which are taken, and which not and why.\n' \
      "$waits" >> "$report"
  fi
done
if [ -s "$report" ] && [ "$LOOKED" != success ]; then
  printf '\n**Not every source has answered,** so more can be behind: %s\n' \
    "$GITHUB_SERVER_URL/$GH_REPO/actions/runs/$GITHUB_RUN_ID" >> "$report"
fi
issue=$(gh issue list --state open --author "github-actions[bot]" --limit 100 --json number,title \
  --jq "[.[] | select(.title == \"$TOOL_ISSUE_TITLE\")][0].number // empty")
if [ -n "$issue" ] && [ "$WHOLE" != yes ]; then
  echo "::warning::A part of the look is missing, and with it what stood in the issue. The issue stays as it is"
elif [ -s "$report" ]; then
  if [ -n "$issue" ]; then
    gh issue edit "$issue" --body-file "$report"
  else
    gh issue create --title "$TOOL_ISSUE_TITLE" --body-file "$report"
  fi
elif [ "$LOOKED" != success ]; then
  echo "::warning::The look has failed, so nobody knows whether something is behind. The issue stays as it is"
elif [ -n "$issue" ]; then
  gh issue close "$issue" --comment "Every tool is the newest one, and no known vulnerability is open. What is judged and what is not asked for stands in the log: $GITHUB_SERVER_URL/$GH_REPO/actions/runs/$GITHUB_RUN_ID"
fi
