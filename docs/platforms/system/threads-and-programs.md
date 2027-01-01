# Threads and programs

> The system decides when a thread runs and how a program ends, and nothing of the game follows from it.

## Standard

- **Use:** [`PlaceCurrentThread`](../../../src/moho/core/ThreadPlacement.h) at the start of a thread, and [`platform::process`](../../../src/platform/Process.h) for another program.
- **Never:** a priority, a set of processors or a new process written by hand.
- **Why:** each system has its own classes of work, and a phone has slow cores beside fast ones. A thread in the wrong class makes the game stutter.
- **Check:** [`ThreadRules.cpp`](../../../tests/launch/ThreadRules.cpp) refuses the start of a thread that its list does not have.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Another program

Another program is started, watched and ended.

| | |
|---|---|
| **Place** | [`Process.h`](../../../src/platform/Process.h), [`DesyncTelemetry.cpp`](../../../src/moho/sim/DesyncTelemetry.cpp), [`ReplayTimeline.cpp`](../../../src/moho/sim/ReplayTimeline.cpp) |
| **Simulation** | it cannot reach it |
| **Differs** | Windows gives a handle that keeps the number of the program, elsewhere the number is free once its end was read. An app on Android starts no program of its own. |
| **Right** | the program ends with the game, and no other one is hit by its number. |
| **Use** | platform::process::Run, Child and Start. |
| **Never** | CreateProcess, fork or a shell elsewhere. |
| **Test** | [`ThreadWork.AProgramStartedBehindTellsHowItEnded`](../../../tests/core/ThreadWorkTests.cpp), [`ExitWithParent.AProgramEndsWhenTheOneThatStartedItIsKilled`](../../../tests/linux/ExitWithParentTests.cpp). GitHub runs `ThreadWork.AProgramStartedBehindTellsHowItEnded` on Linux x64, Windows x64, macOS ARM64; `ExitWithParent.AProgramEndsWhenTheOneThatStartedItIsKilled` on Linux x64, macOS ARM64 |

### Call stack

The functions that led to a place, for a report about a fault.

| | |
|---|---|
| **Place** | [`Backtrace.h`](../../../src/platform/posix/Backtrace.h), [`WinPlatform.cpp`](../../../src/moho/misc/WinPlatform.cpp), [`PlatformPosix.cpp`](../../../src/moho/misc/posix/PlatformPosix.cpp) |
| **Simulation** | it cannot reach it |
| **Differs** | Windows walks the stack by its debug library, with other registers on each processor, Linux and macOS by backtrace, Android by its unwinder. |
| **Right** | the innermost function first. |
| **Use** | moho::PLAT\_GetCallStack in the engine. |
| **Never** | anything of the game by it: the addresses differ in every build. |
| **Test** | [`CrashReport.EndsWhileAnotherThreadHoldsTheHeapLock`](../../../tests/core/CrashReportTests.cpp), [`CrashReportDeathTest.ACrashInTheReportLeavesTheReasonAndTheStack`](../../../tests/core/CrashReportTests.cpp), [`CrashReportDeathTest.ABrokenHeapEndsTheProgramBeforeItsHooks`](../../../tests/core/CrashReportTests.cpp). GitHub runs each on Linux x64, Windows x64, macOS ARM64 |

### Urgency of a thread

The threads of the frame and of the simulation come first.

| | |
|---|---|
| **Place** | [`ThreadPlacement.h`](../../../src/moho/core/ThreadPlacement.h), [`LuaGcUpdate.inl`](../../../src/lua/LuaGcUpdate.inl), [`CpuBudget.cpp`](../../../src/moho/core/CpuBudget.cpp), [`PaceLog.cpp`](../../../src/moho/core/PaceLog.cpp), [`Thread.cpp`](../../../src/moho/core/Thread.cpp), [`ThreadPlacement.cpp`](../../../src/moho/core/ThreadPlacement.cpp), [`SimDriver.cpp`](../../../src/moho/sim/SimDriver.cpp) |
| **Simulation** | it cannot reach it |
| **Differs** | Windows has priorities and groups of processors, Linux and Android a nice value and a set of processors, macOS classes of work. |
| **Right** | the frame and the simulation run first, and no result follows from it. |
| **Use** | moho::PlaceCurrentThread and moho::PlaceNetworkThread. |
| **Never** | SetThreadPriority, nice or an affinity in the code of a thread. |
| **Test** | [`ThreadWork.EachWorkHasItsUrgency`](../../../tests/core/ThreadWorkTests.cpp), [`ThreadWork.TheSchedulerPutsFrameAndSimFirstAndLiftsAWaitedForLoader`](../../../tests/core/ThreadWorkTests.cpp). GitHub runs each on Linux x64, Windows x64, macOS ARM64 |

## Gaps

None known.
