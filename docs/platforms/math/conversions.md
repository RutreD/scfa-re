# Conversions

> A float becomes the same whole number everywhere, also outside the range.

## Standard

- **Use:** `fa::RoundToInt`, `fa::FloorToIntX87`, `fa::CeilToIntX87` and `fa::TruncateToInt` of [`X87Math.h`](../../../src/legacy/math/X87Math.h).
- **Never:** a cast of a float that may be a NaN or outside the range of the type.
- **Why:** each processor stores something else then, and C++ lets the compiler assume that it never happens.
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a new cast of a floor, a ceiling or a rounded float without a mark. It can't see a float in a plain `static_cast<int>(x)`. [One setting](../../../cmake/settings/exact.cmake) has every compiler give the nearest number there, so the systems agree, but not with the original game.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Floor ceiling and nearest

A float outside the range of int becomes the number that x87 stores.

| | |
|---|---|
| **Place** | [`X87Math.h`](../../../src/legacy/math/X87Math.h) |
| **Differs** | x86 stores 0x80000000, ARM64 the nearest int and 0 for a NaN; in C++ it is undefined. |
| **Right** | 0x80000000, and 0x7FFFFFFF for the floor of a NaN. |
| **Use** | fa::RoundToInt, fa::FloorToIntX87, fa::CeilToIntX87 |
| **Never** | static\_cast&lt;int>(std::floor(x)), where x may leave the range. |
| **Test** | [`X87Integer.NaNs`](../../../tests/x87_soft/X87IntegerTests.cpp), [`X87Integer.WholeNumbersHalvesAndTheRangesEnds`](../../../tests/x87_soft/X87IntegerTests.cpp), [`SimKernels.SseIntRoundingMatchesX87`](../../../tests/sim_math/SimKernelTests.cpp). GitHub runs `X87Integer.NaNs` on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64; `X87Integer.WholeNumbersHalvesAndTheRangesEnds` on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64; `SimKernels.SseIntRoundingMatchesX87` on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, Windows x64 on demand, Windows x86 on demand, macOS ARM64 |

### Truncation

The same for a cast, which cuts the fraction off.

| | |
|---|---|
| **Place** | [`X87Math.h`](../../../src/legacy/math/X87Math.h) |
| **Differs** | as with the floor: another number for the same float on each processor. |
| **Right** | 0x80000000, and 0x8000000000000000 for 64 bits. |
| **Use** | fa::TruncateToInt, fa::TruncateToInt64 |
| **Never** | static\_cast&lt;int>(x), where x may leave the range. |
| **Test** | [`X87Truncation.TheRangesEndsAndNaNs`](../../../tests/x87_soft/X87IntegerTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

## Gaps

None known.
