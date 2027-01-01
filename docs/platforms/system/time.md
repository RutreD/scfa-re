# Time

> No clock decides anything in the simulation.

## Standard

- **Use:** the number of the tick; `GetGameTick` in a script.
- **Never:** a clock of the system in a decision of the simulation.
- **Why:** every computer has its own, and each run another. [Nothing local reaches the simulation](../../../CONTRIBUTING.md#sim-parity-the-rule-that-decides-most-reviews).
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a new use of a clock without a mark, in the engine's code. A script of the simulation can ask for the time of the computer: none of ours does.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Clock in a script

A script of the simulation can read the clock, to measure.

| | |
|---|---|
| **Place** | [`SimLuaGetters.cpp`](../../../src/moho/sim/SimLuaGetters.cpp), [`LuaProfile.cpp`](../../../src/lua/LuaProfile.cpp) |
| **Differs** | every computer, at every run. |
| **Right** | nothing of the game follows from it. |
| **Use** | it to print how long something took. |
| **Never** | a decision by it: GetGameTick has the time of the game. |
| **Test** | [`ClockRules.NoScriptOfOursReadsTheClockInTheSimulation`](../../../tests/launch/ClockRules.cpp). GitHub runs it on Linux x64, Windows x64 |

### Clock of the engine

What measures, waits or draws asks this clock, and nothing of the game follows from it.

| | |
|---|---|
| **Place** | [`Timer.h`](../../../src/scfa/core/time/Timer.h), [`LuaScriptWatch.cpp`](../../../src/lua/LuaScriptWatch.cpp), [`PeerFeatures.h`](../../../src/moho/net/PeerFeatures.h), [`PathTables.cpp`](../../../src/moho/path/PathTables.cpp), [`CWldSessionCore.cpp`](../../../src/moho/sim/CWldSessionCore.cpp), [`CWldSessionLoaderImpl.cpp`](../../../src/moho/sim/CWldSessionLoaderImpl.cpp), [`SimDriver.cpp`](../../../src/moho/sim/SimDriver.cpp), [`WldSessionControl.cpp`](../../../src/moho/sim/WldSessionControl.cpp), [`WldSessionInfo.cpp`](../../../src/moho/sim/WldSessionInfo.cpp) |
| **Simulation** | it cannot reach it |
| **Differs** | each system has clocks of its own, with other steps, and some go back when the time is set. |
| **Right** | a clock that only goes forward. |
| **Use** | scfa::time::Timer. In a file of the simulation the line with this address stands before it. |
| **Never** | a decision of the simulation by it: the number of the tick says how late it is in the game. |
| **Test** | [`ScfaTimer.GetCycleNeverGoesBack`](../../../tests/core/UtilTests.cpp). GitHub runs it on Linux x64, Windows x64, macOS ARM64 |

### Local time

The C library has one function for it on Windows and another elsewhere.

| | |
|---|---|
| **Place** | [`LocalTime.h`](../../../src/platform/LocalTime.h) |
| **Simulation** | it cannot reach it |
| **Differs** | localtime\_s and localtime\_r take their arguments the other way round and tell a failure differently. |
| **Right** | the local time, or nothing for a time that the calendar can't hold. |
| **Use** | platform::LocalTime, for the name of a file or a line for a person. |
| **Never** | a decision of the simulation by it: every computer has its own. |
| **Test** | [`PlatformLocalTime.GivesTheTimeThatMktimeTakesBack`](../../../tests/platform/OpenFileTests.cpp). GitHub runs it on Linux x64, Android x64, ARM64 with Android's C library, Windows x64, macOS ARM64 |

## Gaps

None known.
