# Desync diagnostics

A desync is a multiplayer game whose players' sims stop agreeing. Every 50 beats by default (one beat is one 100 ms sim tick) each client hashes its game state and sends the hash to the others. A hash that differs from a client's own is a desync. The engine has three aids for finding out why. The recorder is on by default in live multiplayer games; telemetry only with the player's consent (`/telemetry`, #337):

| Aid | What it does | Issue | Switches |
|---|---|---|---|
| Desync recorder | On by default in live multiplayer: keeps the state each beat hashes for the recent beats in memory, copied as bytes (`/nodesyncdump` turns it off). After a mismatch it writes `desync_<game id>_beat<N>_army<A>.zip` into the folder of the game's log file (`/log`; the working folder without it); the log names the folder at game start. `/desyncrecorder` records the full sync log instead, call trace included, at a sim-time cost | #216 | [Desync recorder](../reference/SWITCHES.md#desync-recorder) |
| `tools/cmd/desync-diff` | Compares two players' dumps and prints the first value that differs: beat, entity, field; also the desync server's dump receiver | #217 | [README](../../tools/cmd/desync-diff/README.md) |
| Desync telemetry | Off unless the player agreed: `/telemetry` on the command line, which the FAF client passes (#337); `/notelemetry` turns it off and wins. With it, a live multiplayer game sends one small record per desync and one per game end to the scfa-re desync server's OpenTelemetry collector, and uploads the dump as `.tar.gz` to its dump receiver; the switches point both at a server of your own | #218 | [Desync telemetry](../reference/SWITCHES.md#desync-telemetry) |
| Crash reports | A crash report the player chose to send (the crash window's "Send report"), or every one under `/telemetry`, goes to the same servers on the next start: the report's text to the dump receiver, one `faf.crash` record to the collector ([Crash reports](#crash-reports)) | | |

This page is the setup side: what reaches the servers, how to run them, and how to check it works. Every field and switch is listed in [SWITCHES.md](../reference/SWITCHES.md#desync-telemetry). A ready server with both parts, for Docker Compose or Kubernetes, is [tools/desync-server](../../tools/desync-server/README.md).

## What the servers receive

Two servers, both optional:

- **OpenTelemetry collector** (records): OTLP/HTTP JSON log records, `POST <telemetry_Endpoint>/v1/logs`. No player names, FAF user ids, command line, file paths or dump contents.
- **Dump receiver** (files): one `POST <telemetry_DumpEndpoint>` per dump, body a `.tar.gz` with the same files as the local zip, header `X-FAF-Dump: desync_<game id>_beat<N>_army<A>.tar.gz`. A dump holds player names, the sync log and the command line, with the tokens shown as `[redact]` and the user's folder in `\Users\<name>\` and `/home/<name>/` paths as `<user>`.

Both get `Authorization: Bearer <telemetry_Token>` when a token is set. The token ships with the game, so it only keeps casual junk out.

A `faf.desync` record from a test game (`tools/scenarios/2p-desync-dump-upload.yaml`, client 1 nudged one unit's health at beat 300), attributes only:

```json
{
  "faf.game.id": "424242", "faf.game.version": "3835", "faf.map": "scfa_re_lockstep",
  "faf.game.mods_md5": "fba282cd5faca1f7619e4b7969a27f66", "faf.checksum_period": "50",
  "faf.players": "2", "faf.army.local": "0", "faf.sim.workers": "0",
  "faf.switches.hash": "4ac2958328f7dd61d7fedfc3d585d2ed", "faf.switches.changed": "sim_DesyncRecorder=1",
  "faf.desync.beat": "300", "faf.desync.last_agreed_beat": "250", "faf.desync.delay_beats": "4",
  "faf.hash.local": "9333968e601bd1ec605902120867e932", "faf.hash.remote": "6b5be1abbd4ac492166c7c9b23a1f247",
  "faf.army.remote": "1", "faf.desync.players_disagreeing": "1", "faf.desync.players_reported": "2",
  "faf.fpu.x87_control": "0x0000", "faf.fpu.mxcsr": "0x00001f80", "faf.orders_altered": false,
  "faf.dump.file": "desync_424242_beat300_army0.zip", "faf.dump.bytes": "1226486",
  "faf.dump.upload": "desync_424242_beat300_army0.tar.gz",
  "faf.dump.url": "https://dumps.example.org/dumps/424242/desync_424242_beat300_army0.tar.gz"
}
```

`faf.dump.url` is the dump endpoint plus `/<game id>/<file>`, where `desync-diff serve` serves the stored file (with the read token).

Every request also carries the process as the OTLP resource: `service.name` `faf-engine`, `service.version` (the commit), `faf.engine.version`, `faf.engine.dirty`, `host.arch`, `faf.arch`, `os.type`, `os.description`, `faf.cpu.logical_count`. A `faf.game.end` record follows at the end of every game, desync or not, with `faf.game.beats`, `faf.desync` and `faf.desync.later_records`. Records of one game pair up by `faf.game.id`; a record pairs with its uploaded dump by `faf.dump.upload`.

## Collector

Any OpenTelemetry Collector with an OTLP/HTTP receiver takes the records. The core distribution is enough; the local tests ran `otelcol` for Windows from the [collector releases](https://github.com/open-telemetry/opentelemetry-collector-releases/releases) (`otelcol_<version>_windows_amd64.tar.gz`).

`collector.yaml` that prints every record and appends it to a file:

```yaml
receivers:
  otlp:
    protocols:
      http:
        endpoint: 0.0.0.0:4318        # 127.0.0.1:4318 for local tests only
        include_metadata: true        # keeps the Authorization header for the processor below

processors:
  attributes/token:                   # optional: record which token a request came with
    actions:
      - key: received.authorization
        from_context: metadata.authorization
        action: insert
  batch: {}

exporters:
  debug:
    verbosity: detailed               # each record on the collector's console
  file:
    path: ./received.jsonl            # one OTLP JSON request per line

service:
  pipelines:
    logs:
      receivers: [otlp]
      processors: [attributes/token, batch]
      exporters: [debug, file]
```

Run it: `otelcol --config collector.yaml`. To keep the records somewhere searchable, add an exporter for your backend (for example `otlphttp` to Grafana Loki, or any OTLP-compatible log store) to the `logs` pipeline.

With Docker, the same file mounted as the image's config (not run in this repository's tests):

```sh
docker run -d --name scfa-otel -p 4318:4318 \
  -v "$PWD/collector.yaml:/etc/otelcol/config.yaml" -v "$PWD/data:/data" \
  otel/opentelemetry-collector:<release>
```

with `path: /data/received.jsonl` in the `file` exporter, so the file lands in `./data` on the host.

The core collector does not check the token. To refuse requests without it, put the collector behind a reverse proxy that checks `Authorization`, or use the contrib distribution (`otel/opentelemetry-collector-contrib`) with its `bearertokenauth` extension on the receiver, as [tools/desync-server/collector.yaml](../../tools/desync-server/collector.yaml) does: a request without the token or with a wrong one gets 401.

HTTPS: the Windows build posts `https://` URLs through WinHTTP; the Linux build posts plain `http://` only. A public collector normally sits behind a reverse proxy that terminates TLS and forwards to port 4318.

## Dump receiver

`desync-diff serve` ([tools/cmd/desync-diff](../../tools/cmd/desync-diff/README.md), Go with the standard library only; `tools/build.ps1` builds it into `tools/bin`) is the receiver:

```sh
desync-diff serve --host 0.0.0.0 --port 4319 --prefix /dumps --out /srv/faf-dumps \
  --token <upload token> --read-token <read token> --max-mb 64
```

| Option | Default | Meaning |
|---|---|---|
| `--host` | `127.0.0.1` | Address to listen on |
| `--port` | `4319` | Port |
| `--prefix` | `/dumps` | Path the dumps are read under; uploads are taken at any path |
| `--out` | `received-dumps` | Storage folder; each dump goes to `<out>/<game id>/<name>.tar.gz`, each crash report to `<out>/<game id>/<name>.txt.gz`, each bug report to `<out>/bugs/<name>.zip` |
| `--token` | `FAF_UPLOAD_TOKEN` | Required `Authorization: Bearer` token for uploads; empty accepts any |
| `--read-token` | `FAF_READ_TOKEN` | Required token for reads (`Authorization: Bearer` or `?token=`); empty lets anyone read |
| `--max-mb` | 64 | Largest body accepted |

Uploads are answered with:

- 201 for a stored dump, crash report or bug report, with its path;
- 401 for a wrong token;
- 400 for a name that is none of these, or a body that doesn't fit its name: `header.json` missing from a dump's archive, or a crash report that isn't gzip'd text starting with the report's title or unpacks to more than 16 MB, or a bug report that isn't a zip whose `report.txt` starts with its title or unpacks to more than 128 MB;
- 413 for an empty or oversized body;
- 507 for a bug report when those stored take 2 GB together: delete the ones that were read. Dumps and crash reports are still taken.

A crash report never starts a compare.

Once a game has dumps from two armies, it compares them and writes `<out>/<game id>/report.txt`: the report `desync-diff compare A B` prints for dumps on disk. Reads: `GET <prefix>/` lists the games, `<prefix>/<game id>/` a game's dumps and report, `<prefix>/<game id>/<file>` downloads one; the upload token never reads, since it ships with the game. `GET /healthz` answers `ok` without a token.

It has no TLS: for a public server, run it behind a reverse proxy that terminates TLS ([tools/desync-server](../../tools/desync-server/README.md)). The engine posts to the URL as given; with `--prefix` equal to that URL's path, `faf.dump.url` points at the stored file.

The client deletes its `.tar.gz` once the receiver answers 2xx, after six failed attempts (when queued, with the game-end record, then at up to four later starts), or at once on a 4xx other than 408 and 429. The zip stays on the player's disk either way.

## Game side

Without `/telemetry` on its command line a game sends nothing: no records, no dump (#337). With it, a live multiplayer game sends its records to `https://scfa-metrics.draiget.dev/v1/logs` and its dump to `https://scfa-metrics.draiget.dev/dumps` (the Linux build posts plain `http://`: it has no TLS library), the scfa-re desync server behind Cloudflare. `/notelemetry` sends nothing, even with `/telemetry`. To use a server of your own, add to the game's command line (or set the switches in the console):

```
/telemetryendpoint https://collector.example.org /telemetrytoken <token>
/telemetrydumpendpoint https://dumps.example.org/dumps
```

The token is this client's alone (#336): the launcher passes it, and no other player may see it. It never reaches the game log, the replay, a crash report or the dump (whose copy of the command line shows `/telemetrytoken [redact]`), and Lua never gets it: `GetCommandLineArg('/telemetrytoken', n)` answers `false`, and the values of an option given before it end before it. `/servertoken` and the launcher's nonce (the second value of `/scfahandoff`) are kept out the same way.

The first line moves the records. The second moves the dump the recorder writes (an empty URL uploads none); the recorder is on by default in live multiplayer, and with `/nodesyncdump` there is no dump to upload. `/v1/logs` is appended to the collector URL unless it already ends with it. Records and dumps are only sent from live multiplayer games, never from replays.

The game log shows it working:

```
Telemetry: on, endpoint https://collector.example.org
Telemetry: dumps go to https://dumps.example.org/dumps
Desync recorder: wrote ...\desync_424242_beat300_army0.zip (1226486 bytes)
Desync recorder: wrote ...\desync_424242_beat300_army0.tar.gz (766498 bytes) for upload
Telemetry: dump desync_424242_beat300_army0.tar.gz (766498 bytes) posted, HTTP status 201
Telemetry: 2 record(s) sent, 0 dropped, 0 kept for a retry (last HTTP status 201)
```

What isn't sent yet waits in `scfa_telemetry_outbox_<pid>.txt` next to the game log and goes out with the next record or at the next start. That start needs no `/telemetry`, as the record was agreed to when it was queued. It does not go out with `/notelemetry`, nor in a start with `/nobugreport` and without `/telemetry`.

## Desync reports to FAF

FAF's API stores one desync report per player and game: `POST /game/{gameId}/desync/report` with the zip as the multipart part `file`, under the player's own sign-in with the OAuth scope `upload_desync_report`. It answers 204 when stored, 403 when the player wasn't in that game and 422 for an empty file or one over 10 MB; a second upload for the same game replaces the first (FAForever/faf-java-api#1210). The engine sends nothing there itself: it has no FAF sign-in, so the FAF client uploads, and only for a player who opted in (#708).

What the client needs from the game:

- **Where:** the recorder writes `desync_<game id>_beat<N>_army<A>.zip` into the folder of the `/log` file the client passes. `<game id>` is the FAF game id from the client's `/savereplay gpgnet://<host>:<port>/<game id>/<name>.SCFAreplay`, the same id the endpoint takes. A game writes at most one dump, so one zip per game.
- **When:** after the game has ended. The zip is written about 30 beats after the mismatch, and a note found later (a player's orders that reached us altered) rewrites its `notes.txt`; the game log says `Desync recorder: wrote <path> (<bytes> bytes)` once it is on disk.
- **Size:** at most 10 MB. A dump that would be larger leaves out beats until it fits: first those recorded after the mismatch, newest first, which only show the difference spreading, then the oldest; `notes.txt` and the game log say which went. A forced dump (`sim_DesyncDumpBeat`) keeps its newest beats and leaves out the oldest. Notes found after the zip is written stop at 32 KB, so the zip can't grow past the limit later. A dump still over 10 MB without any beats logs a warning, as FAF would refuse it.

## Crash reports

A game that crashes writes `scfa_crash_<YYYYMMDD_HHMMSS>.txt` beside the exe, on macOS beside `scfa_client.app` or, for the installed app, in `~/Library/Logs/scfa-re` (`_assert` before `.txt` for a failed assertion's report, after which the game went on), and on Windows shows the crash window. Its "Send report" button leaves `<report>.send` beside the report: the player's consent for this one report. Nothing is sent from the crashing process.

A FAF client passes `/nobugreport` on every start and `/telemetry` only for a player who opted in. Started with `/nobugreport` and without `/telemetry`, or with `/notelemetry`, the game sends no desync or crash record and the crash window has no "Send report"; with `/telemetry` the window asks nothing and marks the report itself ("Sent on next start").

On the next start the game sends, newest first and at most five at a time, each report from the last 14 days that has `<report>.send`, or every unsent one when it runs with `/telemetry`; with `/notelemetry`, or `/nobugreport` without `/telemetry`, none. Linux and Android show no crash window (the report's path goes to stderr), so only `/telemetry` sends theirs. Headless and the game server send none. Each report goes through the same scrub as a dump (tokens `[redact]`, the user's folder `<user>`), then:

- to the dump receiver as `crash_<game id>_<YYYYMMDD_HHMMSS>[_assert]_<8 hex>.txt.gz`, the report's text gzip'd; `<game id>` is the FAF game the crash happened in, from the report's Game section, or `local` outside an online game;
- to the collector as one `faf.crash` record (severity 17, `ERROR`). Its fields are `faf.game.id`, `faf.crash.kind` (`crash` or `assert`), `faf.crash.reason` (the exception, or the engine's reason), `faf.crash.signature`, `faf.crash.map`, `faf.crash.stamp`, `faf.crash.file`, `faf.crash.url` and `faf.crash.bytes`. The signature is up to five function names from the top of the crashing thread's stack, joined by ` < `, for grouping the same crash.

`<report>.sent`, holding the upload's name, marks it done once it is queued; an upload that fails (no network, a server error) waits in the outbox like a dump and goes out at a later start. The report stays on the player's disk. The game log says `Crash reports: scfa_crash_... queued as crash_...`, then the upload's HTTP status as for a dump.

## Sim-speed reports

A player who agrees (`/telemetrysimspeed` or `telemetry_SimSpeed 1`, off by default) sends one `faf.simspeed` record after each played game: this PC's sim-speed curve and how the game's beats ran ([fields](../reference/SWITCHES.md#sim-speed-reports)). The collector takes it like any record. With [`collector-bucket.yaml`](../../tools/desync-server/README.md#sim-speed-reports-in-a-bucket) it also goes to an S3-compatible bucket.

A FAF client passes `/telemetrysimspeed` for a player who opted in; beside its `/nobugreport`, and without `/telemetry`, the game then sends these reports and nothing else. With `/notelemetry` it sends nothing.

A client that uploads to a service of its own passes `/simspeedreport <file>` instead and uploads that file after the game; the engine then sends nothing.

## Bug reports from the launcher

The bug icon in the launcher's top bar opens **Report a bug** (`data/scfa/modules/lua/ui/launcher/bugreport.lua`): the player writes what went wrong, leaves a contact if they want an answer, and presses **Send bug report**. No sign-in is needed. After a crash whose report wasn't sent, the next start shows a notice that opens the same dialog, once per crash; there the words may stay empty.

One zip goes to the dump receiver as `bug_<YYYYMMDD_HHMMSS>_<8 hex>.zip` (UTC), which keeps it under `<out>/bugs/`; the eight digits are the number the player is shown. In it:

| File | What |
|---|---|
| `report.txt` | the words, the contact, the FAF login when signed in, the build, the graphics API and card, and the files that went along |
| `environment.txt` | a crash report's build, process and system part, with the command line |
| `log.txt` | this run's log since the launcher came up, the last 1 MB, also without `/log` |
| `crash/` | the three newest crash reports of the last two weeks, each with its `.dmp` |
| `logs/` | the `/log` file and the two newest beside it that share its first name (`game.previous.log`), the last 2 MB of each, and `scfa_diag.log`; the game keeps the last run's log under that name at each start, so a report after a crash or a freeze has it |

The box **Attach the logs and the last crashes** leaves out the last three. Texts go through the same scrub as a dump, and user names with spaces go too; in a `.dmp` the user's folder name and the token are overwritten in place. A `.dmp` still holds the threads' stacks.

A report that can't be sent stays in the launcher's data folder under `bugreports` (the five newest), and the dialog offers to open it. With `/notelemetry` it is only saved. `/nobugreport`, which our own setup's shortcut has, stops neither the notice after a crash nor the button: only the player's press of Send sends anything. A crash report that went along is marked `.sent`, so it isn't sent a second time.

A report goes to our server over `https`, also from Linux, macOS and Android, where the other records use plain `http`. It goes on when the dialog is closed; a notice then says how it went.

The receiver has to know this kind of upload: one from before it answers 400, and the player is told the report wasn't sent. Update the server before the release that has the button.

## Checking a setup locally

Two scenarios run a real two-player desync against local servers (`tools/cmd/mpemu`, see [tools/README.md](../../tools/README.md)): start the collector on `127.0.0.1:4318` and, for the second, `desync-diff serve --port 4319 --token test-token`, then

```bat
tools\bin\mpemu.exe run tools\scenarios\2p-desync-telemetry.yaml
tools\bin\mpemu.exe run tools\scenarios\2p-desync-dump-upload.yaml
```

Both expect the build staged as `bin_x64\desync_test.exe`. The first checks the records; the second also checks that both clients post their `.tar.gz` with HTTP 201, after which the receiver holds both dumps of game 424242 and a `report.txt` naming the nudged field (`beat 300 ... field: health`).
