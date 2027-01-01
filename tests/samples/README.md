# Samples

What the engine writes or sends and a Go program in `tools/` has its own copy of. A test of the engine and a test of the program read the same file, and neither needs the other's build. They find a change on one side only.

| Sample | What it is | The engine's test | The program's test |
|---|---|---|---|
| `launcher-handoff.txt` | a launcher starts a game: every line, in both directions | `tests/online/LauncherHandoffTests.cpp` | `tools/handoff` |
| `desync-dump.zip`, `desync-dump.tar.gz` | a desync dump, as the player keeps it and as it is uploaded | `tests/core/ToolSampleTests.cpp` | `tools/cmd/desync-diff` |
| `net-packets.txt` | a packet of each type in use, with its values | `tests/core/ToolSampleTests.cpp` | `tools/netfuzz` |

After a change to the engine, its test fails. Change the sample, run `go test ./...` in `tools`, and change the program until that passes. For a dump, the failed test leaves a new one and prints where.

A sample covers what is in it: add a new key or packet here too.
