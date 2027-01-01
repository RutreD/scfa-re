# NaN and zero

> A NaN and a zero keep the sign that they have on a PC.

## Standard

- **Use:** the functions of [`NanSign.h`](../../../src/platform/NanSign.h): `NanToPc` and `NanFromPc` where a number leaves or enters the engine, `Minus`, `Abs`, `SignBit` and `CopySign` inside.
- **Never:** `std::fabs`, `std::signbit`, `std::copysign`, `quiet_NaN`, or a minus before a product.
- **Why:** the sign is part of the bits that players compare. ARM64 gives the other one ([#978](https://github.com/Draiget/scfa-re/issues/978)).
- **Check:** [`NanSignTests.cpp`](../../../tests/platform/NanSignTests.cpp) reads the simulation's sources for these forms, and [`ScfaCheckNanSign.cmake`](../../../cmake/ScfaCheckNanSign.cmake) its ARM64 machine code.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Minus

A minus beside a product keeps the sign of a NaN.

| | |
|---|---|
| **Place** | [`NanSign.h`](../../../src/platform/NanSign.h) |
| **Differs** | ARM64 joins both into one instruction that turns the sign of the product, x86 does not. |
| **Right** | a NaN keeps its sign. |
| **Use** | platform::Minus(a) \* b |
| **Never** | -a \* b, or -(a \* b) |
| **Test** | [`NanSign.MinusTurnsEveryNumber`](../../../tests/platform/NanSignTests.cpp), and [`ScfaCheckNanSign.cmake`](../../../cmake/ScfaCheckNanSign.cmake) at each link. GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

### Remainder of zero

Fmod and frexp of a zero give +0.

| | |
|---|---|
| **Place** | [`X87Math.h`](../../../src/legacy/math/X87Math.h) |
| **Differs** | today's C libraries keep the sign of the zero. |
| **Right** | +0, as the original game's library. |
| **Use** | fa::fmod, fa::frexp |
| **Never** | std::fmod or std::frexp in the simulation. |
| **Test** | [`Existing_SimMath.GoldenParity`](../../../tests/sim_math/SimMathTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, Windows x64 on demand, Windows x86 on demand, macOS ARM64 |

### The sign of a nan

A NaN that leaves the engine has the sign that a PC gives it.

| | |
|---|---|
| **Place** | [`NanSign.h`](../../../src/platform/NanSign.h) |
| **Differs** | an invalid operation gives a negative NaN on x86 and x86-64, a positive one on ARM64. |
| **Right** | the PC's sign, in checksums, files, messages and scripts. |
| **Use** | platform::NanToPc and NanFromPc at the edge; platform::Abs, SignBit, CopySign and kPositiveNaN inside. |
| **Never** | std::fabs, std::signbit, std::copysign or quiet\_NaN in the simulation. |
| **Test** | [`NanSign.EachOperationOfTheEngineLeavesWithTheBitsOfAPc`](../../../tests/platform/NanSignTests.cpp), [`NanSignSource.TheSimulationTakesNoSignByItself`](../../../tests/platform/NanSignTests.cpp). GitHub runs each on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

## Gaps

None known.
