<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches: diagnostics

Each switch with the first sentence of its row. The whole row, with its measurements and the reason for its default, is in [SWITCHES.md](SWITCHES.md) (search for the name) and in [data/switches.json](data/switches.json). [All areas](switches-by-area.md).

| Switch | What it does |
|---|---|
| `dbg_FrameSampler` | A frame of this many milliseconds and more is looked into: a thread samples the main thread's call stack about once a millisecond, and the log says which functions the samples were in (`[FRAMESAMPLE]`), for the longest ...<br><sub>Default: 0 · At start: `/con`, and Options > Video > Log the cause of stutter (On sets 25) · Applies: live</sub> |
| `dbg_RulesTraceAlways` | 1 writes the rules checksum's text trace to a temporary file at every session start (13.5 MB, about 0.23 s), as before<br><sub>Default: 0 · At start: `/con` · Applies: session start</sub> |
| `log_Background` | The `/log` file is written on a thread of its own: a message hands its text to the writer, which writes at once or within 100 ms<br><sub>Default: 1 · At start: `/con`, `/logsync` · Applies: at every flush (`/logsync`: the file stays in the logging thread)</sub> |
| `sys_FastCores` | Android only: 1 runs the threads that draw and simulate on a phone's fast cores, every CPU but the slowest kind by the kernel's rating (`cpu_capacity`), where those are at least half of them, and leaves the other ...<br><sub>Default: 0 · At start: `/con` · Applies: within a second</sub> |
| `sys_ThreadPlacement` | Thread placement on cores (0 leaves it to the OS)<br><sub>Default: 0 · At start: `/threadplacement N` · Applies: next thread start</sub> |
| `telemetry_DumpEndpoint` | Where the recorder's dump is POSTed as `.tar.gz`, `http://host:port/path` or `https://host/path`, used as given<br><sub>Default: `https://scfa-metrics.draiget.dev/dumps` (Linux: `http://`) · At start: `/telemetrydumpendpoint URL` or `/con` · Applies: next dump</sub> |
| `telemetry_Enabled` | Sends the records (live multiplayer games only)<br><sub>Default: 0 · At start: `/telemetry`, `/notelemetry` or `/con` · Applies: next record</sub> |
| `telemetry_Endpoint` | Collector base URL, `http://host:port` or `https://host`<br><sub>Default: `https://scfa-metrics.draiget.dev` (Linux: `http://`) · At start: `/telemetryendpoint URL` or `/con` · Applies: next record</sub> |
| `telemetry_SimSpeed` | Sends one `faf.simspeed` record after each played game ([Sim-speed reports](SWITCHES.md#sim-speed-reports))<br><sub>Default: 0 · At start: `/telemetrysimspeed`, `/notelemetry` or `/con` · Applies: next game's end</sub> |
| `telemetry_Token` | Sent as `Authorization: Bearer T`<br><sub>Default: the desync server's upload token · At start: `/telemetrytoken T` or `/con` · Applies: next record</sub> |
