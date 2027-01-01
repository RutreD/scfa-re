# A document links what changes

> A document says what for, why and how. A name, number or list that **changes with the project** stands in its source, and the document links it.

## Why

A copy is wrong after the next change, and readers and AI assistants believe it. The README had 17 versions of libraries of its own ([#1092](https://github.com/Draiget/scfa-re/issues/1092)).

## How

1. Find the source in [the table of sources](every-fact-has-one-source-of-truth.md#how), and link it.
2. Name one or two values where the text speaks of just these. A list of them is a copy.
3. No source yet? Make one first.
4. Readers need the table itself? Let a command write it, as [`reference.cmake`](../../cmake/launch/reference.cmake) writes [the reference of the commands](../reference/COMMAND-REFERENCE.md).

## Example

| | A guide |
|---|---|
| wrong | "The switches of whole builds are", and six names |
| right | links [`modes.cmake`](../../cmake/settings/modes.cmake), which says what each is for |

## Guard

[`GuideRules.NoDocumentRepeatsASource`](../../tests/launch/GuideRules.cpp) finds a paragraph, list or table with three values of one source: presets, switches of a build, test programs, versions.

## Exception

- A command that one types, and a name that is itself the link to its source.
- What was true on a day: [the changelog](../changelog/) and [the measurements](../measurements/).
