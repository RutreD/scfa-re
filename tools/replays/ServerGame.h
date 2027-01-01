// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/940

#include "Files.h"
#include "Views.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::replays
{
  /**
   * What came of holding the beats of a server's game against those of the same game somewhere else.
   */
  struct Held
  {
    std::string what;
    std::size_t common = 0;         ///< beats that both have
    std::size_t different = 0;      ///< of these
    std::optional<long long> first; ///< of the different ones
    std::string failure;            ///< why it says nothing, or not enough
    [[nodiscard]] bool Same() const
    {
      return failure.empty() && common != 0 && different == 0;
    }
  };

  /**
   * With <whole>, each beat of the server has to be in the other one too.
   */
  [[nodiscard]] Held HoldAgainst(std::string what, const BeatLines& server, const BeatLines& other, bool whole = false);

  /**
   * The checksums in the logs of the original game's /synclog, in <folder> or in the newest folder in it. A beat
   * without a checksum has zeros there and is left out.
   */
  [[nodiscard]] BeatLines BeatsOfSyncLogs(fs::path folder);

  /**
   * Puts the verdict into the server's result.json as "verification", for whoever reads the result.
   */
  void WriteVerification(const fs::path& result, const std::vector<Held>& held, long long period);

  /**
   * Reads the events of a server (text/event-stream) as they come, in pieces of any size.
   */
  class ServerEvents
  {
  public:
    void Read(std::string_view piece);

    BeatLines checksums;
    bool ended = false; ///< the game did

  private:
    std::string rest_; ///< a line that is not whole yet
    std::string name_;
  };

  /**
   * Compares the checksums of a game that still runs, as they come from both sides.
   */
  class LiveComparison
  {
  public:
    /**
     * What to tell the server.
     */
    struct Word
    {
      std::string verdict; ///< ok, mismatch or stopped
      long long beat = 0;
      std::string reason;
    };

    explicit LiveComparison(
      std::size_t every
    )
      : every_(every)
    {}

    /**
     * Looks at the beats that are new on both sides: the first difference, and ok after so many equal ones.
     */
    [[nodiscard]] std::vector<Word> Look(const BeatLines& server, const BeatLines& own);
    /**
     * What to say when headless has ended; nothing after a mismatch, which was told.
     */
    [[nodiscard]] std::optional<Word> End(int exitCode) const;

    [[nodiscard]] std::size_t Compared() const
    {
      return compared_;
    }
    [[nodiscard]] bool Differs() const
    {
      return mismatch_.has_value();
    }

  private:
    std::size_t every_;
    std::size_t compared_ = 0;
    std::size_t since_ = 0; ///< the last word
    long long last_ = -1;   ///< the last beat that was compared
    std::optional<long long> mismatch_;
  };
} // namespace scfa::replays
