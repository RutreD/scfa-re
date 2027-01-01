# A module stays within its declared architecture

> A module with a file `architecture.module` keeps to it: each file lies in a **declared part**, and each part uses **only what the file permits**, never something further outside.

## Why

One include in a wrong direction still compiles, and from then on the inner part cannot be changed, tested or used without the outer one. In a review it is one line among hundreds.

## How

1. Before you add a file, read the duties in `architecture.module`, and take the part whose duty it is.
2. Run `cmake -P` with [`tools/architecture-guard/Check.cmake`](../../tools/architecture-guard/Check.cmake). Each finding names its place, its cause and its cure.
3. Something further outside is needed? The inner part owns a contract, and the outer one fulfils it.
4. A permission is missing? Add it with the code that needs it, and say in the pull request why.
5. A new module: [bring its declaration under the check](../development/architecture-guard/README.md#how-a-module-joins).

## Example

| | A rule of the checker needs the text of a file |
|---|---|
| wrong | the rule includes `adapters/outbound/tree/DiskTree.h` |
| right | a reader puts what the rule needs into the facts, and the rule reads those |

## Guard

[`Check.cmake`](../../tools/architecture-guard/Check.cmake), in [a workflow](../../.github/workflows/architecture-guard.yml) for every pull request; a merge waits for it only once a maintainer has made it a required check. [Every refusal with its cure](../development/architecture-guard/RULES.md).

A new file below [`tests/architecture-guard`](../../tests/architecture-guard/) and a new `architecture.module`, wherever it lies, are shown and [wait for a maintainer](a-change-to-a-check-needs-a-maintainer.md) like a change to one that is there.

## Exception

None. When a rule is wrong, [the rule is corrected](a-change-to-a-check-needs-a-maintainer.md) in a pull request of its own.
