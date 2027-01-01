# Every fact has one source of truth

> A setting, a version, a list, a command or a rule is written in **one place**. Everything else reads it or links it.

## Why

Copies drift apart, and nobody is told: the compilers' versions stood in 21 files ([#825](https://github.com/Draiget/scfa-re/issues/825)), and one of five released games was fully optimized ([#869](https://github.com/Draiget/scfa-re/issues/869)).

## How

1. Find the source of the fact:

   | Fact | Source | Read by | A copy fails in |
   |---|---|---|---|
   | build setting | [`cmake/settings`](../../cmake/settings) | every build | [its rule](every-build-setting-stands-in-cmake-settings.md) |
   | version of a tool, a library or an image | [`tools.cmake`](../../cmake/settings/tools.cmake) | builds, commands, workflows | [its rule](every-version-stands-in-one-file.md) |
   | systems and processors | [`support.cmake`](../../cmake/settings/support.cmake) | builds, [the table of commands](../development/COMMANDS.md#on-each-system) | [`EachSystemHasItOrAReason`](../../tests/launch/CommandRules.cpp) |
   | released game | [`CMakePresets.json`](../../CMakePresets.json), `release-<package>` | `scfa package`, [the nightly](../../.github/workflows/nightly-release.yml) | [`EachReleasedPackageHasItsJob`](../../tests/launch/ReleaseRules.cpp) |
   | linter | [`linters`](../../cmake/launch/linters) | `format`, `test`, `check`, GitHub | [`TheWorkflowHasNoListOfItsOwn`](../../tests/launch/LintRules.cpp) |
   | rule | this folder | [CONTRIBUTING](../../CONTRIBUTING.md#rules) | [`EachRuleFileIsNamedByItsRule`](../../tests/launch/GuideRules.cpp) |

2. Read it. [In a text, link it](a-document-links-what-changes.md) and leave the value out.
3. A new kind of fact gets its source, its guard and a row above.

## Example

| | A guide |
|---|---|
| wrong | lists the options that keep the simulation equal |
| right | links [`exact.cmake`](../../cmake/settings/exact.cmake), which has them |

## Guard

The last column, such as [`LintRules.TheWorkflowHasNoListOfItsOwn`](../../tests/launch/LintRules.cpp) for a second list.

## Exception

A format that cannot read another file, such as a workflow's `container:` or the default of an input. A **test compares** that copy with the source: [`ToolRules.CopiesInWorkflowsAreEqual`](../../tests/launch/ToolRules.cpp).
