# Rounding

> A step of the arithmetic rounds in the same way on every processor.

## Standard

- **Use:** a function of [`X87Math.h`](../../../src/legacy/math/X87Math.h), or [`fa::X87Float`](../../../src/legacy/math/X87Float.h), for what the 32-bit game computes in several steps.
- **Never:** the plain formula in its place, or another rounding mode.
- **Why:** the simulation has the results of a processor unit that 64-bit code and ARM64 do not use. [How they are computed](../../development/X87_MATH.md).
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a thread of the simulation that sets a part of its start by itself. Nothing refuses the plain formula. The functions are compared with the results of an Intel processor, and [each build's options](../../../cmake/ScfaCheckSettings.cmake) with the settings.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### 24 bit steps

Each step of the simulation's float arithmetic rounds to 24 bits and keeps a wide exponent.

| | |
|---|---|
| **Place** | [`X87Float.h`](../../../src/legacy/math/X87Float.h) |
| **Differs** | the 32-bit game computes on the x87 stack, which does that by itself. SSE and NEON round to a float after each step, and overflow where the stack does not. |
| **Right** | the 32-bit game's result. |
| **Use** | fa::X87Float, or a function of X87Math.h such as fa::MultiplyX87. |
| **Never** | the plain float formula, in code that the 32-bit game computes in several steps. |
| **Test** | [`X87Rounding.X87FloatOperationsRoundTheExactResultOnce`](../../../tests/x87_soft/X87RoundingTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, macOS ARM64 |

### Control registers

Each thread that computes for the simulation has its rounding mode.

| | |
|---|---|
| **Place** | [`FpControl.h`](../../../src/platform/FpControl.h), [`SimWorkerPool.cpp`](../../../src/moho/sim/SimWorkerPool.cpp) |
| **Differs** | x86 has a control word for x87 and MXCSR for SSE, ARM64 one FPCR for both, and a new thread starts with the system's own. |
| **Right** | to nearest, 24 bits on x87, denormals kept. |
| **Use** | platform::SetUpSimulationThread for a new thread of the simulation; a job of the worker pool gets it from SFpuControlState, too. |
| **Never** | \_controlfp, \_mm\_setcsr or fesetround beside them. |
| **Test** | [`LinuxToolchain.NewThreadStartsAtDefaultFpcr`](../../../tests/linux/ToolchainCheck.cpp), [`LinuxToolchain.NoFtzOrDazByDefault`](../../../tests/linux/ToolchainCheck.cpp). GitHub runs each on Linux x64, Android x64, ARM64 with Android's C library, macOS ARM64 |

### Square root on x86

A square root of the 32-bit build rounds as the x87 control word says.

| | |
|---|---|
| **Place** | [`X87SqrtCall.h`](../../../src/platform/X87SqrtCall.h) |
| **Differs** | the compiler puts the SSE instruction in place of the call, and that one does not read the control word. |
| **Right** | the call. |
| **Use** | std::sqrt; cmake/settings/exact.cmake gives this header to every file. |
| **Never** | an option that brings the instruction back. |
| **Test** | [`ScfaCheckSettings.cmake`](../../../cmake/ScfaCheckSettings.cmake), at each build |

### X87 in software

A processor without x87 gives the bits of Intel's, wrong last bits included.

| | |
|---|---|
| **Place** | [`X87Soft.h`](../../../src/legacy/math/X87Soft.h), [`X87Block.h`](../../../src/legacy/math/X87Block.h), [`X87Math.cpp`](../../../src/legacy/math/X87Math.cpp), [`X87Math.h`](../../../src/legacy/math/X87Math.h), [`X87MathSoft.h`](../../../src/legacy/math/X87MathSoft.h), [`X87SoftAngles.cpp`](../../../src/legacy/math/x87/X87SoftAngles.cpp), [`X87SoftArithmetic.cpp`](../../../src/legacy/math/x87/X87SoftArithmetic.cpp), [`X87SoftLogExp.cpp`](../../../src/legacy/math/x87/X87SoftLogExp.cpp), [`X87SoftTrig.cpp`](../../../src/legacy/math/x87/X87SoftTrig.cpp), [`HostFp.h`](../../../src/legacy/math/x87/common/HostFp.h) |
| **Differs** | ARM64 has no such unit, and AMD's rounds some results in another way than Intel's. |
| **Right** | what an Intel processor stores. |
| **Use** | the functions of legacy/math/X87Math.h, which choose. |
| **Never** | a correctly rounded function in their place. |
| **Test** | [`X87Soft.InstructionsGiveIntelsRegisters`](../../../tests/x87_soft/X87SoftTests.cpp), [`X87HardCases.SoftwareGivesIntelsBits`](../../../tests/x87_soft/X87HardCaseTests.cpp). GitHub runs each on Linux x64, Android x64, ARM64 with Android's C library, macOS ARM64 |

## Gaps

None known.
