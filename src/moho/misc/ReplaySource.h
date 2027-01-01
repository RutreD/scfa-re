// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "moho/misc/ReplaySeal.h"

namespace scfa
{
  class Stream;
}

/**
 * Added in our engine implementation (issue #1473): where the replay of the match that plays, or of the last one, was
 * really written, for the interface's "Save Replay" (CopyCurrentReplay). Whoever starts a match says so once: the
 * session when it takes the match's simulation (CMatchStart), or the part of the game that starts a simulating program,
 * which writes the replay itself (app/SimulateStart.cpp). Main thread only, but for `state`.
 */
namespace moho
{
  enum class ERecordingState : std::uint8_t
  {
    Written, ///< by the match that plays
    Whole,   ///< closed by its writer: the file has all of the match that was recorded
    Failed,  ///< never opened, or a write failed (a full disk): the file isn't the match, or ends too early
  };

  /**
   * One match's recording.
   */
  struct SMatchRecording
  {
    SMatchRecording(std::string path, bool byProgram);

    /**
     * Its writer is gone. The seal tells this match's replay from what others put in its file later; none when the
     * recording failed.
     */
    void End(const std::optional<SReplaySeal>& written);

    const std::string file; ///< on this computer; empty: a launcher's stream took it
    const bool program;     ///< another program writes it, and has it open until the player leaves the game
    std::optional<SReplaySeal> seal; ///< set before `state` says Whole
    std::atomic<ERecordingState> state{ERecordingState::Written};
  };

  /**
   * A recording that goes to `target`, a file or a launcher's address; null for an empty one. A file's name is made
   * whole: a simulating program (`program`) runs in another folder.
   */
  [[nodiscard]] std::shared_ptr<SMatchRecording> REPLAY_Recording(const std::string& target, bool program = false);

  /**
   * `sink`, which says in `recording` what became of it once it is closed and gone, or has refused a write: then it is
   * given up, and what is written later goes nowhere. Whoever writes never hears of it.
   */
  [[nodiscard]] std::unique_ptr<scfa::Stream>
  REPLAY_WatchRecording(std::unique_ptr<scfa::Stream> sink, std::shared_ptr<SMatchRecording> recording);

  /**
   * A recording that another program writes, from before that program starts until it is gone. What it wrote is what
   * it leaves in `sealFile` (REPLAY_SealRecording): without that an older match's replay may still stand in the file.
   */
  class CProgramRecording
  {
  public:
    CProgramRecording(const std::string& target, std::filesystem::path sealFile);
    ~CProgramRecording();
    CProgramRecording(const CProgramRecording&) = delete;
    CProgramRecording& operator=(const CProgramRecording&) = delete;

    [[nodiscard]] const std::shared_ptr<SMatchRecording>& Get() const
    {
      return mRecording;
    }

  private:
    std::shared_ptr<SMatchRecording> mRecording;
    std::filesystem::path mSealFile;
  };

  /**
   * A match starts: its recording, or null when it has none on this computer. The one before is forgotten.
   */
  void REPLAY_SetMatchRecording(std::shared_ptr<SMatchRecording> recording);

  /**
   * A match that is loading, and its recording, held back until a session takes the match's simulation. A load given up
   * before that leaves the match before it as it was (issue #1477).
   */
  class CMatchStart
  {
  public:
    /**
     * The match has this recording, or null: none on this computer. Never called: what loads is no match.
     */
    void SetRecording(std::shared_ptr<SMatchRecording> recording);
    /**
     * A session took the simulation: from now on Save Replay copies this match. Does nothing when no match loads.
     */
    void Take();

  private:
    std::optional<std::shared_ptr<SMatchRecording>> mRecording;
  };

  /**
   * Copies the match's replay to `folder`, made when missing, as `name`, which it gets once it is there whole. A file
   * that no longer has the match's own bytes isn't copied (issue #1488). An error is a sentence for the player
   * (enginetext.lua has it in their language); the log has the details. While a replay plays (`watching`) nothing is
   * copied, as the match before it would be taken for the one on the screen.
   */
  [[nodiscard]] std::expected<void, std::string>
  REPLAY_SaveMatchRecording(const std::string& folder, const std::string& name, bool watching = false);
} // namespace moho
