// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace scfa
{
  struct MD5Digest;
}

namespace moho
{
  class CTelemetryAttributes;
  class ICommandSink;
  class Sim;

  /**
   * Added in our engine implementation (issue #216): `sim_DesyncRecorder`, a user-side switch for the full sync-log
   * recording, which costs sim time. 0, the default, never records; 1 always does; -1 records live multiplayer games
   * only. Seeded by `/desyncrecorder` (1) and `/nodesyncrecorder` (0). Read when a sim is created, so a change takes
   * effect at the next game. It never reaches the sim: the recorder only reads state and writes text.
   */
  extern int sim_DesyncRecorder;

  /**
   * Added in our engine implementation (issue #216): memory cap in MB for the recorded beats;
   * the oldest go first.
   */
  extern int sim_DesyncRecorderMB;

  /**
   * Added in our engine implementation: `sim_DesyncDump`. Without `sim_DesyncRecorder`, the
   * recorder keeps the state each beat hashes (`Sim::UpdateChecksum`'s values, copied as bytes
   * into memory, nothing formatted) for the recent beats, and a desync writes a dump whose beat
   * logs are that state. -1, the default, does it in live multiplayer games only; 0 never, 1
   * always. Seeded by `/desyncdump` (1) and `/nodesyncdump` (0); read when a sim is created.
   */
  extern int sim_DesyncDump;

  /**
   * Added in our engine implementation (issue #216), test only: at this beat, this client alone
   * raises the health of its lowest-id live unit by one float step, a real difference in hashed
   * state that the other clients don't have. -1, the default, does nothing. Seeded by
   * `/desynctestbeat N`.
   */
  extern int sim_DesyncTestNudgeBeat;

  /**
   * Added in our engine implementation (issue #217): the recorder writes its dump at this beat
   * whether or not a checksum mismatched, so a headless replay can rebuild the side of a desync
   * nobody sent. -1, the default, waits for a mismatch. Seeded by `/desyncdumpbeat N`; read when a
   * sim is created.
   */
  extern int sim_DesyncDumpBeat;

  /**
   * Added in our engine implementation: the largest dump zip, FAF's upload limit for a desync report (10 MB).
   */
  inline constexpr std::size_t kDesyncDumpMaxBytes = 10u * 1024u * 1024u;

  /**
   * Added in our engine implementation: beats a dump leaves out, the newest and the oldest.
   */
  struct SDesyncDumpTrim
  {
    std::size_t mNewest = 0;
    std::size_t mOldest = 0;
  };

  /**
   * Added in our engine implementation: the beats (zip bytes each, oldest first) a dump leaves out to fit `limitBytes`
   * with `fixedBytes`: first the newest from index `spreadFrom` on, the beats after the mismatch, then the oldest.
   */
  [[nodiscard]] SDesyncDumpTrim DESYNC_DumpBeatsToDrop(
    std::span<const std::size_t> beatBytes,
    std::size_t spreadFrom,
    std::size_t fixedBytes,
    std::size_t limitBytes
  ) noexcept;

  /**
   * Added in our engine implementation (issue #216): the desync recorder. While a game runs it
   * keeps the sync-log text of recent beats in memory, one compressed buffer per beat, plus every
   * player's reported checksum. When a checksum mismatches it records on to the mismatched beat +
   * 30 (the same beat on every client) and then writes one zip next to the game log; nothing goes
   * to disk before.
   *
   * The text is the `/synclog` text: `Sim::Logf` feeds both, and `Sim::IsSyncLogOn` makes the call
   * sites that format their lines only while logging run while either is on. Every `Sim::Logf`
   * call runs on the sim thread; compression and the dump run on the recorder's own thread.
   */
  class CDesyncRecorder
  {
  public:
    /**
     * Creates the recorder for `sim` when `sim_DesyncRecorder` applies to this game, or for
     * telemetry's checksums alone. Called once the sim exists.
     */
    static void Attach(Sim& sim);

    /**
     * Writes a dump still owed, waits for the recorder's thread and drops the recorder.
     */
    static void Detach(const Sim& sim);

    /**
     * Sim thread: the buffer `Sim::UpdateChecksum` appends this beat's hashed state to (`sim_DesyncDump`), or null when
     * none is kept.
     */
    [[nodiscard]] std::string* StateTap() noexcept;

    /**
     * The recorder recording `sim`, or null.
     */
    [[nodiscard]] static CDesyncRecorder* For(
      const Sim* const sim
    ) noexcept
    {
      return sim != nullptr && sim == sSim ? sInstance : nullptr;
    }

    /**
     * The user side's session facts for the next dump header (map, game mods, replay or live game)
     * and for telemetry, which is sent for live multiplayer games only.
     */
    static void SetSessionInfo(const char* mapName, const char* gameMods, bool isReplay, bool isMultiplayer);

    /**
     * Issue #218: `source`'s orders were proven altered on their way to this client.
     */
    static void NoteOrdersAltered(int source);

    /**
     * Issue #218: notes the console switch values as they are before `/con` runs, so telemetry
     * can list the ones a player changed. Called by `TELEMETRY_Startup`.
     */
    static void NoteSwitchDefaults();

    /**
     * The online game's id, from `/savereplay gpgnet://host:port/<id>/...`; empty without one. Any thread.
     */
    [[nodiscard]] static std::string OnlineGameId();

    /**
     * The dump file this game writes, empty until the first mismatch. Any thread.
     */
    [[nodiscard]] static std::string DumpPath();

    /**
     * Adds one line to the dump's notes, also after the dump is written. Any thread.
     */
    static void AddNote(const std::string& line);

    /**
     * True while beats are recorded (stops once the dump is taken).
     */
    [[nodiscard]] bool IsRecording() const noexcept;

    /**
     * One sync-log line, formatted. Sim thread.
     */
    void Append(const char* format, va_list args);

    /**
     * Raw sync-log text. Sim thread.
     */
    void Append(const char* text, std::size_t length);

    /**
     * Closes `beat`'s text (`Sim::FlushLog`); takes the dump when it is due. Sim thread.
     */
    void EndBeat(Sim& sim, int beat);

    /**
     * One command (not an advance, source switch or checksum) decoded for `sink`'s next beat.
     */
    static void NoteCommandFor(const ICommandSink* sink) noexcept;

    /**
     * One checksum report `VerifyChecksum` compared: who sent which hash for which beat.
     */
    void NoteChecksum(Sim& sim, int beat, int source, const scfa::MD5Digest& reported, const scfa::MD5Digest& ours);

    CDesyncRecorder(const CDesyncRecorder&) = delete;
    CDesyncRecorder& operator=(const CDesyncRecorder&) = delete;
    ~CDesyncRecorder();

  private:
    explicit CDesyncRecorder(Sim& sim);

    /**
     * Names the dump `desync_<game id>_<tag>_army<local army>.zip` next to the game log.
     */
    void ChooseDumpPath(const Sim& sim, const std::string& tag);

    /**
     * Issue #218: telemetry is on and this is a live multiplayer game.
     */
    [[nodiscard]] bool TelemetryApplies() const;

    /**
     * Issue #218: the attributes both telemetry records carry (game, settings, switches).
     */
    void AddGameAttributes(const Sim& sim, CTelemetryAttributes& out) const;

    /**
     * Issue #218: one `faf.desync` record per player that disagreed at the first mismatched beat,
     * sent from the recorder's thread after the dump. Sim thread.
     */
    void SendDesyncTelemetry(const Sim& sim);

    /**
     * Issue #218: the `faf.game.end` record. Sim thread, from `Detach`.
     */
    void SendGameEnd(const Sim& sim);

    /**
     * Stops recording and hands the dump to the recorder's thread. Sim thread.
     */
    void TakeDump(const Sim& sim);

    struct Impl;
    std::unique_ptr<Impl> mImpl;

    static const Sim* sSim;
    static CDesyncRecorder* sInstance;
  };

  /**
   * Added in our engine implementation (issue #216): every live entity (id, blueprint, army, health, position, rotation
   * and velocity with their float bits, layer, current command) and every army's economy, as text.
   */
  void SIM_DescribeStateForDesync(const Sim& sim, std::string& out);

  /**
   * Added in our engine implementation (issue #216): applies `sim_DesyncTestNudgeBeat`
   * when its beat comes.
   */
  void SIM_ApplyDesyncTestNudge(Sim& sim);

  /**
   * Added in our engine implementation (issue #216): the sim-side `sim_ChecksumPeriod`,
   * for the dump header.
   */
  [[nodiscard]] int SIM_GetChecksumPeriod(const Sim& sim);
} // namespace moho
