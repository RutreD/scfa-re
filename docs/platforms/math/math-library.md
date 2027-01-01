# Math library

> The simulation computes sine, power and the like itself.

## Standard

- **Use:** the functions of [`X87Math.h`](../../../src/legacy/math/X87Math.h), such as `fa::sinf`; `Random` in a script.
- **Never:** `std::sin`, `std::pow`, `std::rand` and their neighbours in the simulation.
- **Why:** the library of each system, and each version of it, rounds them in its own way ([#1069](https://github.com/Draiget/scfa-re/issues/1069)).
- **Check:** [`MathCalls.h`](../../../cmake/gates/MathCalls.h) stops a build whose simulation calls one that is not in the [reviewed list](../../../tests/linux/libm_allowlist.txt). `python tools/docs/platforms.py check` refuses `rand` in the simulation's files, and a new `std::random_device`, engine or distribution there without a mark.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Exponential logarithm arcsine

The doubles that fa::expf, logf and asinf round to float come from the engine.

| | |
|---|---|
| **Place** | [`Libm.h`](../../../src/legacy/math/Libm.h), [`Libm.cpp`](../../../src/legacy/math/Libm.cpp) |
| **Differs** | each system's library may round the last bit of the double in another way. |
| **Right** | the bits of tests/sim\_math/golden.txt. |
| **Use** | fa::expf, fa::logf, fa::asinf |
| **Never** | std::exp and the like, also when the result becomes a float. |
| **Test** | [`Existing_SimMath.GoldenParity`](../../../tests/sim_math/SimMathTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, Windows x64 on demand, Windows x86 on demand, macOS ARM64 |

### Fma3 in the windows library

The functions of the Windows library take the same way on every processor.

| | |
|---|---|
| **Place** | [`FpControl.h`](../../../src/platform/FpControl.h) |
| **Differs** | on Windows x64 they have another code path for processors with FMA3, which rounds otherwise. |
| **Right** | the path without FMA3. |
| **Use** | this function at the start of each program that runs the simulation. |
| **Never** | a new program without it. |
| **Test** | [`CrtMathPath.BaselinePathAfterUseBaselineCrtMath`](../../../tests/sim_math/CrtMathPathTests.cpp), which only Windows x64 can fail. GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, Windows x64 on demand, Windows x86 on demand, macOS ARM64 |

### Random numbers

The simulation draws from its own random numbers.

| | |
|---|---|
| **Place** | [`LuaObjectTableMathLib.inl`](../../../src/lua/LuaObjectTableMathLib.inl) |
| **Differs** | each system's rand has its own sequence, so this function has that of Windows. It starts anew on each thread and is in no saved game. |
| **Right** | the simulation's stream, which is saved and compared. |
| **Use** | Random in a script. The game's own lua/system/config.lua puts it in the place of math.random. In the engine CRandomStream. |
| **Never** | std::rand, std::random\_device; math.random in a state of the simulation that did not load that file. |
| **Test** | [`LuaMathLib.RandomHasTheSequenceOfWindows`](../../../tests/lua/LuaMathLibTests.cpp). GitHub runs it on Linux x64, Android x64, Windows x64, macOS ARM64 |

### Sine power and the like

The simulation computes sine, power, logarithm and the like itself.

| | |
|---|---|
| **Place** | [`X87Math.h`](../../../src/legacy/math/X87Math.h), [`X87Routines.h`](../../../src/legacy/math/X87Routines.h) |
| **Differs** | each system's library, and each version of it, rounds them in its own way. |
| **Right** | the bits of Intel's x87 unit. |
| **Use** | fa::sinf, fa::atan2f, fa::pow and their neighbours here. |
| **Never** | std::sin and the like in the simulation. |
| **Test** | [`X87HardCases.SoftwareGivesIntelsBits`](../../../tests/x87_soft/X87HardCaseTests.cpp), [`Existing_SimMath.GoldenParity`](../../../tests/sim_math/SimMathTests.cpp). GitHub runs `X87HardCases.SoftwareGivesIntelsBits` on Linux x64, Android x64, ARM64 with Android's C library, macOS ARM64; `Existing_SimMath.GoldenParity` on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, Windows x64 on demand, Windows x86 on demand, macOS ARM64 |

## Gaps

None known.
