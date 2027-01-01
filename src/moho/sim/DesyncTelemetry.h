// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "legacy/containers/String.h"
#include "scfa/core/diagnostics/CrashReport.h"

namespace moho
{
  /**
   * Added in our engine implementation (issues #218, #219): desync telemetry, off by default and
   * sent to the scfa-re desync server (`kTelemetryDefaultHost`); `/telemetry` (the player's consent)
   * turns it on, `/notelemetry` off. Only live multiplayer games send: one `faf.desync` log
   * record per player whose hash differed from ours at the first desync, and one `faf.game.end`
   * record at the game's end, as OTLP/HTTP JSON to `telemetry_Endpoint` (+ `/v1/logs`). Off,
   * nothing starts: no thread, no file, no connection.
   */
  extern bool telemetry_Enabled;

  /**
   * The scfa-re desync server, behind Cloudflare. The Windows build posts `https://`; the Linux
   * build has no TLS library and posts plain `http://`, which the server also accepts.
   */
  inline constexpr const char kTelemetryDefaultHost[] = "scfa-metrics.draiget.dev";

  /**
   * Collector base URL, `http://host:port` or `https://host` (`/telemetryendpoint URL`).
   */
  extern fa::string telemetry_Endpoint;

  /**
   * Ingest token sent as `Authorization: Bearer <token>` when set (`/telemetrytoken T`). The
   * default ships with every build, so it only keeps casual junk out; reading needs another one.
   */
  extern fa::string telemetry_Token;

  /**
   * Where the recorder's dump goes, as a `.tar.gz` POSTed to this URL as given
   * (`/telemetrydumpendpoint URL`; default the desync server's `/dumps`). Empty uploads nothing.
   * Unlike the records, the dump holds player names and the sync log; the token and user folder
   * names are masked (`TELEMETRY_Scrub`).
   */
  extern fa::string telemetry_DumpEndpoint;

  /**
   * Issue #779: after a played game, one `faf.simspeed` record (headless/SimSpeedReport.h) goes to
   * `telemetry_Endpoint`: this PC's sim-speed curve and how the game's beats ran. A consent of its own,
   * off by default: `/telemetrysimspeed` or the console variable; `/telemetry` doesn't include it.
   */
  extern bool telemetry_SimSpeed;

  /**
   * One log record's attributes, built as OTLP JSON (`{"key": ..., "value": {...}}` items).
   */
  class CTelemetryAttributes
  {
  public:
    void Add(const char* key, const std::string& value);
    void Add(const char* key, std::int64_t value);
    void AddBool(const char* key, bool value);
    void AddDouble(const char* key, double value);

    [[nodiscard]] const std::string& Json() const noexcept
    {
      return mJson;
    }

  private:
    void Key(const char* key);

    std::string mJson;
  };

  /**
   * Reads the startup flags and, unless this run sends nothing, retries what an earlier session left in the outbox.
   * Call once at startup, before `/con` runs, so the switch values it notes for `faf.switches.changed` are the
   * defaults.
   */
  void TELEMETRY_Startup();

  /**
   * What the crash window does about its report, from the startup flags. `/notelemetry`, or `/nobugreport` (every FAF
   * client passes it) without `/telemetry`, is `Never`: such a run sends nothing at all, not even earlier reports.
   */
  [[nodiscard]] scfa::diag::ECrashReportSending
  TELEMETRY_CrashReportSending(bool telemetryOn, bool refused, bool noBugReport) noexcept;

  /**
   * Whether records are sent: `telemetry_Enabled` with an endpoint set.
   */
  [[nodiscard]] bool TELEMETRY_IsOn();

  /**
   * Whether sim-speed reports are sent: `telemetry_SimSpeed` with an endpoint set, unless `/notelemetry` refuses. The
   * switch is off until the player turns it on, so it counts beside `/nobugreport`, which a FAF client always passes.
   */
  [[nodiscard]] bool TELEMETRY_SimSpeedOn();

  /**
   * Whether a queued record or upload may be posted. A run that sends no desync or crash record (`simSpeedOnly`) posts
   * sim-speed reports alone; what an earlier run queued besides them stays in the outbox.
   */
  [[nodiscard]] bool TELEMETRY_MayPost(const std::string& body, bool simSpeedOnly);

  /**
   * Removes what an earlier game wrote to `/simspeedreport <file>`, so a client never uploads it for another game.
   */
  void TELEMETRY_RemoveSimSpeedFile();

  /**
   * Where desync dumps and the outbox of records go: the folder of `/log <file>`, else the working folder.
   */
  [[nodiscard]] std::filesystem::path TELEMETRY_ReportFolder();

  /**
   * Whether dumps are uploaded: records are sent and `telemetry_DumpEndpoint` is set.
   */
  [[nodiscard]] bool TELEMETRY_DumpUploadOn();

  /**
   * Queues the file at `path` (a packed dump; UTF-8 text, as DISK_PathText gives it) for upload to
   * `telemetry_DumpEndpoint`, through the same outbox and attempts as a record. The file is deleted once it is sent or
   * dropped.
   */
  void TELEMETRY_SendFile(const std::string& path);

  /**
   * Masks what a dump must not carry off the machine: the ingest token, and the user's folder
   * name in `...\Users\<name>\...` and `/home/<name>/` paths.
   */
  void TELEMETRY_Scrub(std::string& text);

  /**
   * Queues one log record (`eventName`, OTLP severity number and text, attributes) for the sender thread, which writes
   * it to the outbox file and posts it. Any thread; never blocks on the network.
   */
  void TELEMETRY_Send(
    const char* eventName,
    int severityNumber,
    const char* severityText,
    const CTelemetryAttributes& attributes
  );

  /**
   * TELEMETRY_Send for a record the player agreed to on its own (a crash report's "Send report"): needs an endpoint
   * only.
   */
  void TELEMETRY_SendConsented(
    const char* eventName,
    int severityNumber,
    const char* severityText,
    const CTelemetryAttributes& attributes
  );

  /**
   * TELEMETRY_SendFile for a file the player agreed to on its own: needs a dump endpoint only.
   */
  void TELEMETRY_SendFileConsented(const std::string& path);

  /**
   * Waits up to `timeoutMs` until every queued record had its attempt, so the game-end record is posted before the
   * process exits. Returns at once when nothing was queued.
   */
  void TELEMETRY_WaitIdle(int timeoutMs);

  /**
   * JSON string literal for `text`, quotes included.
   */
  [[nodiscard]] std::string TELEMETRY_JsonString(const std::string& text);
} // namespace moho
