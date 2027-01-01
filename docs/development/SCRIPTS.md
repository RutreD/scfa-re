# Scripts beside the command

What builds, checks, tests or releases the project is C++ or CMake, and [`scfa`](COMMANDS.md) starts it. These scripts are left from the time before, or cannot be either. [#940](https://github.com/Draiget/scfa-re/issues/940) says why.

- **A new script** is not the way: [One command does each task](../rules/one-command-does-each-task.md) says where a new command goes.
- **A script that nobody uses** is deleted with its row. The history keeps it.
- **A script that needs a larger change** becomes a command, or a program in C++, first.
- A folder has the names of its scripts behind it. Only `launch/`, whose files are all of one form, stands for them all.
- JavaScript is not listed: GitHub runs that of the workflows, and a browser the rest.

The test [`EntryRules.EachScriptHasItsRow`](../../tests/launch/EntryRules.cpp) fails for a script without a row, and for a path without a script.

## Shell, PowerShell and batch

| Files | What they do | Who starts them | Why they stay |
|---|---|---|---|
| [`launch/`](../../launch/) | the files for a double click, all of one form | people | a file manager starts nothing else |
| [`scfa`](../../scfa), [`scfa.cmd`](../../scfa.cmd) | find CMake for the command, in a shell and in cmd | everybody | before CMake is found, CMake cannot run |
| [`android/gradlew`](../../android/gradlew), [`android/gradlew.bat`](../../android/gradlew.bat) | Gradle's own starters | the build of the Android app | Gradle brings it |
| [`build.ps1`](../../build.ps1) | builds x86, x64 and the editor, and copies them into FAF's folder | people on Windows | the command builds neither x86 nor the editor |
| [`run_tracy.bat`](../../run_tracy.bat) | fetches and starts the Tracy profiler | people on Windows | the profiler is no part of the project |
| [`.github/actions/android-build/get-ndk.sh`](../../.github/actions/android-build/get-ndk.sh), [`.github/actions/windows-build/get-llvm.ps1`](../../.github/actions/windows-build/get-llvm.ps1) | fetch a compiler by its row in `tools.cmake` | the action in the same folder | they run before anything is configured |
| [`.github/scripts/raise-tools.sh`](../../.github/scripts/raise-tools.sh) | opens the pull request that raises a tool | [`tool-updates.yml`](../../.github/workflows/tool-updates.yml) | it only calls git and GitHub |
| [`.github/scripts/tool-updates-report.sh`](../../.github/scripts/tool-updates-report.sh) | writes the issue of the nightly look at the tools | [`tool-updates.yml`](../../.github/workflows/tool-updates.yml) | it only calls git and GitHub |
| [`cmake/ScfaCompile.sh`](../../cmake/ScfaCompile.sh), [`cmake/ScfaPreprocess.sh`](../../cmake/ScfaPreprocess.sh) | stand between Ninja and the compiler, for the compiler cache | each compile on macOS and Linux | they start once for each source, where CMake is too slow |
| [`cmake/launch/linters/analyze.ps1`](../../cmake/launch/linters/analyze.ps1) | runs PSScriptAnalyzer | `scfa check script-lint` | that linter is a module of PowerShell |
| [`cmake/launch/systems/`](../../cmake/launch/systems/) `linux-programs.sh` `linux-terminal.sh` `wsl-programs.sh` | find the programs of ours that run, and give one a terminal | `scfa` on Linux and with WSL | they read `/proc` and call `script` |
| [`tests/launch/compile.sh`](../../tests/launch/compile.sh), [`tests/launch/same-object.sh`](../../tests/launch/same-object.sh) | try the two files of the compiler cache | [`CompilerCacheRules`](../../tests/launch/CompilerCacheRules.cpp) | they stand where the compiler does |
| [`tools/linux/toolchain.sh`](../../tools/linux/toolchain.sh) | installs the Linux compiler | the workflows, people on Linux | it runs before CMake is there |
| [`tools/perf/`](../../tools/perf/) `perf.sh` `sample.sh` | start the system's own sampler | `scfa perf` | they are one command line each |
| [`tools/release/linux/`](../../tools/release/linux/) `package.sh` `check-package.sh` `scfa-launch`, [`tools/release/macos/`](../../tools/release/macos/) `build.sh` `sign.sh` `check-app.sh` `launcher.sh` | make, sign and check a system's package; `scfa-launch` and `launcher.sh` lie in it and start the game | `scfa package`, the nightly release, people on a Mac | they call the system's own tools |
| [`tools/coverage/tour/drive.ps1`](../../tools/coverage/tour/drive.ps1), [`tools/scenarios/ui-fixes/drive.ps1`](../../tools/scenarios/ui-fixes/drive.ps1) | use the mouse in a game window | people, for a scenario | it calls Windows' window functions |
| [`tools/scenarios/mesh-lod/capture.ps1`](../../tools/scenarios/mesh-lod/capture.ps1), [`tools/scenarios/range-rings/capture.ps1`](../../tools/scenarios/range-rings/capture.ps1), [`tools/scenarios/ring-gpu/`](../../tools/scenarios/ring-gpu/) `capture.ps1` `analyze.ps1` `diffimage.ps1` | save pictures of a game window and compare them | people, for a scenario | it calls Windows' window functions |
| [`tests/featab/featab.ps1`](../../tests/featab/featab.ps1) | plays a scene with a graphics feature on and off | people who change a renderer | it moves when it is next changed |
| [`scripts/effects/check_bonetex_meshfx.ps1`](../../scripts/effects/check_bonetex_meshfx.ps1) | checks what `make_bonetex_meshfx.py` beside it writes | people who change that effect | it calls Windows' old shader compiler |
| [`tools/build.ps1`](../../tools/build.ps1) | builds the Go tools | people on Windows | it goes with Go, last of all |
| [`tools/deploy/`](../../tools/deploy/) `deploy-remote.ps1` `install-windows.ps1` | set up the hub of the test players on a server or a PC | people | it goes with Go, last of all |
| [`tools/provision/cloud-init.sh.tmpl`](../../tools/provision/cloud-init.sh.tmpl) | the first start of a rented game server | [the control service](../servers/PROVISIONING.md) | the new server runs it, with nothing of ours on it yet |
| [`tools/msvc-x86.bat`](../../tools/msvc-x86.bat), [`tools/retail-recorder/build.bat`](../../tools/retail-recorder/build.bat) | find the compiler and build what runs inside the original game | [`replay-check.yml`](../../.github/workflows/replay-check.yml), people | it takes Microsoft's 32-bit compiler, which no preset uses |
| [`tools/retail-recorder/check_replay_sets.ps1`](../../tools/retail-recorder/check_replay_sets.ps1), [`tools/retail-recorder/run_one.ps1`](../../tools/retail-recorder/run_one.ps1) | compare our functions with those of the original game during a replay | [`replay-check.yml`](../../.github/workflows/replay-check.yml), people | the original game runs only on Windows |
| [`tools/netcompare/carried.sh`](../../tools/netcompare/carried.sh), [`tools/netcompare/takeover.sh`](../../tools/netcompare/takeover.sh) | play one game of a network comparison | people | it moves when it is next changed |
| [`tools/meeting-test/run.sh`](../../tools/meeting-test/run.sh) | plays joins between two computers behind simulated routers | people | it only calls the system's network tools |
| [`tools/replay-parity/parity.cmd`](../../tools/replay-parity/parity.cmd) | builds and starts `scfa_replays runner` | people on Windows | it only starts that program |
| [`tools/test-lua-arena.sh`](../../tools/test-lua-arena.sh) | builds and runs the tests of Lua's memory alone | people | no command builds without the engine |
| [`tools/watersimlab/build.ps1`](../../tools/watersimlab/build.ps1) | builds the water lab | people who change the water | it is one command line |

## Python

Each moves to C++ or CMake with its issue. Where that is [#940](https://github.com/Draiget/scfa-re/issues/940), it moves when it is next changed, not before.

| Files | What they do | Who starts them | Why they stay | Issue |
|---|---|---|---|---|
| [`tools/docs/`](../../tools/docs/) `build.py` `changelog.py` `graphics.py` `index.py` `lua_api.py` `markdown.py` `platforms.py` `switches.py` `website.py` `test_changelog.py` `test_graphics.py` `test_index.py` `test_lua_api.py` `test_markdown.py` `test_platforms.py` `test_switches.py` `test_website.py`, [`docs/network/launcherlink/sync_doc.py`](../../docs/network/launcherlink/sync_doc.py) | write the changelog, the reference pages and the website | [`docs.yml`](../../.github/workflows/docs.yml), the nightly release | these pages are written from the code | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/simspeed/`](../../tools/simspeed/) `lobby.py` `lobby_vectors.py` `predict.py` `probe.py` `report.py` `simspeed.py` `test_lobby.py` `test_probe.py` `test_simspeed.py` | hold the model of the lobby's speed estimate, with its tests | [`simspeed.yml`](../../.github/workflows/simspeed.yml), [`replay-parity.yml`](../../.github/workflows/replay-parity.yml) | the game has the numbers that they compute | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/neural-bot/`](../../tools/neural-bot/) `convert.py` `obs.py` `plan.py` `test_convert.py` | turn games into data for training a computer player | [`release-checks.yml`](../../.github/workflows/release-checks.yml), people | the training reads their format | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/editor/`](../../tools/editor/) `gen_lua_api.py` `package_editor.py`, [`tools/editor/icon_font/make_icon_font.py`](../../tools/editor/icon_font/make_icon_font.py) | write the map editor's icon font and list of functions, and package it | people who change the editor | what they write lies in the repository | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`scripts/effects/make_bonetex_meshfx.py`](../../scripts/effects/make_bonetex_meshfx.py) | writes a `mesh.fx` of Direct3D 9 that reads bones from a texture | people who change that | no file of the game has it yet, so it leaves together with the engine's side of it | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/netbench/`](../../tools/netbench/) `fourway.py` `report.py` `run.py` `svgchart.py`, [`tools/netcompare/`](../../tools/netcompare/) `carried_report.py` `charts.py` `lab.py` `matches.py` `model_charts.py` `model_check.py` `profiles.py` `quality.py` `report.py` `schedule.py` `sniff.py` `takeover_windows.py` | measure our network code, compare it with others and draw the charts | people who change the network code | they repeat [the comparison](../measurements/NETWORK_COMPARISON.md) | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`scripts/test_own_crowd_prediction.py`](../../scripts/test_own_crowd_prediction.py) | measures how far own units shown ahead are from where the server puts them | people who change what is shown ahead | it plays against a real server program | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/retail-recorder/`](../../tools/retail-recorder/) `compare_sets.py` `probe_values.py` `replay_sets.py` `spec.py` `spec_compare.py` `spec_slice.py` | read what the original game computed, and compare our functions with it | [`replay-check.yml`](../../.github/workflows/replay-check.yml), people who change the simulation | only the original game says what is right | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/lua-badcalls/badcalls.py`](../../tools/lua-badcalls/badcalls.py) | writes the list of engine functions for the check with bad values, and groups what it found | people who add or change script functions | it reads the generated list of functions, and headless does the calls | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/waterrec.py`](../../tools/waterrec.py), [`tools/watersimlab.py`](../../tools/watersimlab.py) | record and measure the water | people who change [the water](../graphics/WATER_SIMULATION.md) | they repeat its measurements | [#940](https://github.com/Draiget/scfa-re/issues/940) |
| [`tools/scenarios/mesh-lod/analyze.py`](../../tools/scenarios/mesh-lod/analyze.py), [`tools/scenarios/water-levels/`](../../tools/scenarios/water-levels/) `make_map.py` `scmap.py`, [`tools/scenarios/water-rivers/`](../../tools/scenarios/water-rivers/) `make_map.py` `make_junction_map.py` | make the maps of scenarios and sum up their runs | people, for a scenario | the scenario beside them needs them | [#940](https://github.com/Draiget/scfa-re/issues/940) |
