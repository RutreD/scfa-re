# What differs between platforms

> Each place where the system, the processor, the compiler or a library could change a result, with the one way to write it.

All players compute the whole game, and one other bit on one computer ends it for all ([Sim parity](../../CONTRIBUTING.md#sim-parity-the-rule-that-decides-most-reviews)). So each such difference has one owner in the code, with a mark, and these pages are made from the marks:

- **You write or change code:** open the page of its class and take what stands behind **Use**.
- **You look for a game that comes out differently:** [the faster paths](faster-paths.md) each have a switch that turns them off.
- **You add a branch for one platform:** [the rule](../rules/every-platform-difference-has-one-owner-and-a-mark.md) says which mark it needs.
- **A gap** is a known place without a test, or without an owner. Its issue says what is left to do.
- **A test shows the systems it runs on.** The table below counts them. Where it says 0, only recorded and played games can show a fault.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Classes

| Layer | Class | Places | Gaps |
|---|---|---:|---:|
| Math | [Rounding](math/rounding.md) | 4 | 0 |
| Math | [NaN and zero](math/nan-and-zero.md) | 3 | 0 |
| Math | [Math library](math/math-library.md) | 4 | 0 |
| Math | [Conversions](math/conversions.md) | 2 | 0 |
| Math | [SIMD](math/simd.md) | 2 | 0 |
| Data | [Types and layout](data/types-and-layout.md) | 4 | 0 |
| Data | [Text and numbers](data/text-and-numbers.md) | 5 | 0 |
| Order | [Containers and sorting](order/containers-and-sorting.md) | 5 | 0 |
| Order | [Threads and memory](order/threads-and-memory.md) | 3 | 0 |
| System | [Files and paths](system/files-and-paths.md) | 5 | 0 |
| System | [Threads and programs](system/threads-and-programs.md) | 3 | 0 |
| System | [Network](system/network.md) | 2 | 0 |
| System | [Time](system/time.md) | 3 | 0 |
| System | [Window and input](system/window-and-input.md) | 0 | 0 |
| Build | [The compiler's options](../../cmake/settings/exact.cmake) | | |

## Where GitHub runs the tests

The marks name 73 tests.

| System | Tests |
|---|---:|
| Linux x64 | 71 |
| Android x64 | 34 |
| ARM64 with Android's C library | 30 |
| Windows x64 | 65 |
| Windows x64 on demand | 3 |
| Windows x86 on demand | 3 |
| macOS ARM64 | 62 |

## Branches without a mark

`#if` and `#elif` in the simulation's code that ask for the system, processor, compiler or library. A new one needs a mark, and [the count of each file](branches.json) only falls.

| Folder | Branches |
|---|---:|
| **all** | **0** |

## Raw forms without a mark

What a class forbids in a decision, in the simulation's files: a clock for a measurement is no fault, and no program can tell. So each file has [its count](branches.json) here, too, and a new one needs a mark. For texts and numbers it counts the programs around the simulation: its own files may have none.

| Class | Places |
|---|---:|
| [`data/text-and-numbers`](data/text-and-numbers.md) | 87 |
| [`data/types-and-layout`](data/types-and-layout.md) | 90 |
| [`math/conversions`](math/conversions.md) | 11 |
| [`math/math-library`](math/math-library.md) | 6 |
| [`math/simd`](math/simd.md) | 10 |
| [`order/containers-and-sorting`](order/containers-and-sorting.md) | 48 |
| [`system/files-and-paths`](system/files-and-paths.md) | 7 |
| [`system/network`](system/network.md) | 9 |
| [`system/time`](system/time.md) | 128 |
