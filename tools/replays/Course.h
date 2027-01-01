// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Recording.h"

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace scfa::replays
{
  /**
   * What headless looked at beside the checksums: the two checks of a game server's view.
   */
  struct Checks
  {
    bool oracle = false; ///< --oracle-check: what the server lets each army see, against what the sim publishes
    bool spy = false;    ///< --spy: what each player is sent, against who may see it
  };

  /**
   * What the output of headless told of one game so far.
   */
  class Course
  {
  public:
    /**
     * @param recorded The checksums of the players. It is asked for them at the first difference, if there is one.
     */
    explicit Course(std::function<Checksums()> recorded);

    /**
     * Takes in a line. Returns whether it was one that is known.
     */
    bool Read(std::string_view line);

    /**
     * The verdict on a game whose program has ended or was stopped, but for that of a stretch: nothing then.
     */
    [[nodiscard]] std::optional<std::string> Verdict(const Checks& checks, bool outOfTime, const std::string& exitCode);
    /**
     * pass, or incomplete when the game ended before its recording did.
     */
    [[nodiscard]] std::string WholeGame(std::optional<long long> beats);
    /**
     * Whether headless said so, or ended without its last word.
     */
    [[nodiscard]] bool Crashed() const
    {
      return crashed_.value_or(true);
    }

    long long beat = -1; ///< the last one that was heard of
    bool ended = false;  ///< the recording did
    bool over = false;   ///< somebody has won
    std::optional<long long> firstDifference;
    long long differences = 0;
    std::vector<std::pair<std::string, long long>> split; ///< who differed in the live game already, and from when on
    Words notes;
    JsonNode oracle;
    JsonNode spy;

  private:
    void Differs(long long beat, const std::string& sim, const std::string& theirs, const std::string& client);

    std::function<Checksums()> ask_;
    std::optional<Checksums> recorded_;
    std::set<std::string> left_;
    std::optional<bool> crashed_; ///< what headless itself said at its end
  };
} // namespace scfa::replays
