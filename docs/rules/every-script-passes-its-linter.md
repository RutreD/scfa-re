# Every script passes its linter

> Every shell, Python and PowerShell script and every workflow passes the **strictest** linter and formatter of its kind.

## Why

Nothing looked at them ([#871](https://github.com/Draiget/scfa-re/issues/871)), and they fail where nobody looks: on another system, or in the branch for an error.

## How

- **Changed a file:** `scfa format` lays it out, `scfa check` looks for faults, as GitHub does.
- **New file:** nothing to do. Its ending, name or first line says its kind.
- **New language:** a file in [`linters`](../../cmake/launch/linters), with its programs, their digests and settings. One that no program should look at: [`nothing.cmake`](../../cmake/launch/linters/nothing.cmake), with the reason.
- **Old findings:** in a file of [`not-clean.txt`](../../cmake/launch/linters/not-clean.txt) only changed lines count. The list only gets shorter.
- **Workflow YAML** is laid out by yamlfmt: [`programs`](../../cmake/launch/linters/programs).
- **JavaScript of the workflows** passes TypeScript's type check, with the types in comments: [`javascript.cmake`](../../cmake/launch/linters/javascript.cmake). What it uses of GitHub and Node stands in [`types.d.ts`](../../.github/scripts/types.d.ts).
- **Go:** `go vet`, staticcheck and gofmt look at all of it: [`game-hosting.yml`](../../.github/workflows/game-hosting.yml), with the version in [`go.mod`](../../tools/go.mod).
- **Links** in Markdown: a test follows each to its file and heading.
- **CMake and batch files** have no good linter: [`tests/launch`](../../tests/launch) has rules for the faults we had.

## Example

```bash
# wrong: the whole file, no reason
# shellcheck disable=SC2086

# right: one line, and why
run $words # shellcheck disable=SC2086 # split on purpose
```

## Guard

- [`LintRules.NothingIsLeftOutWithoutAWord`](../../tests/launch/LintRules.cpp)
- [`LintRules.EachCheckThatIsOffHasItsReason`](../../tests/launch/LintRules.cpp)
- [`LintRules.NoCheckIsSwitchedOffForAllFiles`](../../tests/launch/LintRules.cpp)
- [`GuideRules.EachLinkLeadsSomewhere`](../../tests/launch/GuideRules.cpp)

## Exception

- **For all files** only a check goes that is about another way to write the same.
- **Work of others:** `linguist-vendored` in [`.gitattributes`](../../.gitattributes).
- **A missing program** counts as not run: `check` names it, `health` says how to install it.
