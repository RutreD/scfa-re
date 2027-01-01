#!/usr/bin/env bash
# Opens or refreshes the pull request of .github/workflows/tool-updates.yml for the rows of KIND: enters RAISES, a list by
# cmake/ScfaToolUpdates.cmake, into the files of this checkout, and pushes them as the one commit of BRANCH. What became
# of the branch is decided here alone and told in GITHUB_OUTPUT under the name OUTCOME (free or proof, one name for each
# leg of the matrix job): pushed, ready, refused-ruleset, refused-workflow (both suffixes when GitHub answers both),
# or nothing. A failure writes no word.
# https://github.com/Draiget/scfa-re/blob/master/docs/development/TOOLCHAINS.md#changing-a-version
set -euo pipefail
: "${RAISES?}" "${ANSWERS:?}" "${KIND:?}" "${BRANCH:?}" "${TITLE:?}" "${GITHUB_REPOSITORY:?}" "${GH_TOKEN:?}" "${OUTCOME:?}" "${GITHUB_OUTPUT:?}"

outcome=nothing
# The word is written once, here, and only on a green end: a failure that stops the script earlier writes none, so the
# job stays red and no word stands in its place.
write_outcome() {
  [[ $1 -ne 0 ]] || printf '%s=%s\n' "$OUTCOME" "$outcome" >> "$GITHUB_OUTPUT"
}
trap 'write_outcome $?' EXIT

# The whole body stands in this one function, called by the last line: bash has read it whole before the checkout
# below can change this script's own file on master.
main() {
  folder=$(mktemp -d)
  printf '%s\n' "$RAISES" | grep -v '^$' > "$folder/raises.txt" || true
  # Anybody's fork can have a branch of this name, and its pull request is not this job's to edit or close.
  pull=$(gh pr list --head "$BRANCH" --state open --json number,isCrossRepository --limit 100 \
    --jq 'map(select(.isCrossRepository | not))[0].number // empty')
  # A source that gave no answer has no line in RAISES, which reads as "nothing new": its row would leave the pull request, and
  # the last one would close it.
  if [[ -n "$pull" && "$ANSWERS" != success ]]; then
    echo "::warning::Not every source answered, so #$pull stays as it is"
    exit 0
  fi
  if [[ -n "$pull" ]]; then
    gh pr view "$pull" --json body --jq .body > "$folder/former.md"
  fi

  # The token reaches git for the push alone.
  git config user.name "github-actions[bot]"
  git config user.email "41898282+github-actions[bot]@users.noreply.github.com"
  remote="https://github.com/$GITHUB_REPOSITORY.git"

  # On the newest master before any row is entered, with no rebase after: cmake/ScfaToolRaise.cmake then judges
  # HELD and "taken already" on the newest files, and the one commit stands on that master, so it never carries a
  # workflow file older than master's - a job's token can never create or update one, and GitHub refuses such a push.
  git fetch --quiet "$remote" refs/heads/master
  git checkout --quiet FETCH_HEAD

  cmake "-DRAISES=$folder/raises.txt" "-DKIND=$KIND" "-DBODY=$folder/body.md" "-DFORMER=$folder/former.md" \
    -P cmake/ScfaToolRaise.cmake

  if [[ ! -s "$folder/body.md" ]]; then
    echo "Nothing of this kind is behind"
    if [[ -n "$pull" ]]; then
      gh pr close "$pull" --comment "Every row of this kind has its newest release now." --delete-branch
    fi
    exit 0
  fi

  git add --update
  # No difference left against master: the word stays nothing, and there is no commit to push.
  if git diff --cached --quiet; then
    echo "Nothing of this kind is behind"
    exit 0
  fi
  git commit --quiet --message "$TITLE" --message "https://github.com/Draiget/scfa-re/issues/1090" --message "Player-Note: none"

  # The branch as GitHub has it now, asked of git alone: no line is no branch, and a failed answer stops here,
  # red, before a push could name a lease it did not see.
  seen=$(git ls-remote "$remote" "refs/heads/$BRANCH")
  branch_sha=""
  if [[ -n "$seen" ]]; then
    branch_sha=${seen%%[[:space:]]*}
  fi
  if [[ -n "$branch_sha" ]]; then
    git fetch --quiet --depth 1 "$remote" "refs/heads/$BRANCH"
  fi

  # The whole tree of the branch's commit against this one, not the settings file alone: rows that stand already
  # keep the branch, its approval and its checks, but a branch that differs anywhere else is replaced. With no
  # pull request the fall-through below opens it, or tells ready when GitHub will not let a workflow do that.
  if [[ -n "$branch_sha" ]] && git diff --quiet "$branch_sha" HEAD; then
    echo "$BRANCH has these rows already"
    outcome=pushed
  elif git -c credential.helper='!gh auth git-credential' push --quiet \
    "--force-with-lease=refs/heads/$BRANCH:$branch_sha" "$remote" "HEAD:refs/heads/$BRANCH" \
    2> "$folder/push-error.txt"; then
    outcome=pushed
  else
    # GitHub's answer is read once, here, in its remote lines. The GH013 line and the link below it
    # are only the header of a refusal, never a reason: green ("refused-...") only where every reason line is one of the two known
    # refusals, by their own words. GH013 alone, an unknown reason beside a known one, and every other failure
    # stay red, with GitHub's text.
    ruleset=0
    workflow=0
    reasons=0
    unknown=0
    while IFS= read -r line || [[ -n "$line" ]]; do
      while [[ "$line" == [[:space:]]* ]]; do
        line=${line#?}
      done
      # Only GitHub's own lines are reasons: git's summary of the failed push is not one.
      from_github=0
      while [[ "$line" == "remote:"* ]]; do
        from_github=1
        line=${line#remote:}
        while [[ "$line" == [[:space:]]* ]]; do
          line=${line#?}
        done
      done
      if [[ "$from_github" == 0 ]]; then
        continue
      fi
      if [[ -z "$line" || "$line" == "GH013:"* || "$line" == "error: GH013:"* ||
        "$line" == "Review all repository rules at https://github.com/"* ]]; then
        continue
      fi
      reasons=$((reasons + 1))
      while [[ "$line" == *[[:space:]] ]]; do
        line=${line%?}
      done
      line=${line#error: }
      line=${line#- }
      line=${line%.}
      if [[ "$line" == "refusing to allow a GitHub App to create or update workflow "* ]]; then
        workflow=1
      elif [[ "$line" == "Cannot create ref due to creations being restricted" ]]; then
        ruleset=1
      else
        unknown=1
      fi
    done < "$folder/push-error.txt"
    if [[ "$reasons" == 0 || "$unknown" == 1 ]]; then
      cat "$folder/push-error.txt" >&2
      exit 1
    fi
    outcome=refused
    if [[ "$ruleset" == 1 ]]; then
      outcome="$outcome-ruleset"
    fi
    if [[ "$workflow" == 1 ]]; then
      outcome="$outcome-workflow"
    fi
    echo "::warning::GitHub refused the push of $BRANCH, so the nightly report names what stops it and how a maintainer does the raise by hand"
    exit 0
  fi

  if [[ -n "$pull" ]]; then
    gh pr edit "$pull" --title "$TITLE" --body-file "$folder/body.md"
  elif gh pr create --head "$BRANCH" --title "$TITLE" --body-file "$folder/body.md" 2> "$folder/pr-error.txt"; then
    outcome=pushed
  elif grep -qF "GitHub Actions is not permitted to create or approve pull requests" "$folder/pr-error.txt"; then
    outcome=ready
    echo "::warning::This repository does not let a workflow open a pull request. The issue has the command to run by hand"
  else
    cat "$folder/pr-error.txt" >&2
    exit 1
  fi
}

main "$@"
