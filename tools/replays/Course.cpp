// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Course.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>

namespace scfa::replays
{
  namespace
  {
    /**
     * The names that report.json has for the numbers of headless's lines, in their order.
     */
    constexpr std::array kSpyNames =
      {"keys", "view_beats", "no_route", "outside", "raw", "undecoded", "unmarked", "unrouted_writes", "guard"};
    constexpr std::array kSpyFailing = {"outside", "raw", "undecoded", "guard"};

    /**
     * The line's numbers under the names.
     */
    template <std::size_t Count>
    JsonNode Named(
      const std::array<const char*, Count>& names,
      const std::vector<std::string_view>& values
    )
    {
      JsonNode node = Object({});
      for (std::size_t n = 0; n < Count; ++n) {
        Set(node, names[n], Whole(n < values.size() ? WholeOf(values[n]) : 0));
      }
      return node;
    }
  } // namespace

  Course::Course(
    std::function<Checksums()> recorded
  )
    : ask_(std::move(recorded))
  {}

  bool Course::Read(
    std::string_view line
  )
  {
    // A difference, in the words of our engine (moho/sim/SimChecksumMessage.h) or of the original game, which older
    // logs have.
    for (const char* const words :
         {"Beat %d checksum does not match: %x (sim) != %x (%s).",
          "Checksum for beat %d mismatched: %x (sim) != %x (%s)."}) {
      if (const auto found = Match(line, words)) {
        const auto& at = *found;
        Differs(WholeOf(at[0]), std::string(at[1]), std::string(at[2]), std::string(at[3]));
        return true;
      }
    }
    // What headless prints (src/headless/ReplayRunner.cpp, HeadlessMain.cpp), behind "[<label>] ".
    const auto reached = [&](std::string_view text) {
      beat = std::max(beat, WholeOf(text));
    };
    if (const auto found = Match(line, "] beat %d game time %d:%d:%d after")) {
      reached(found->front());
    } else if (const auto end = Match(line, "] GAME-ENDED beat %d")) {
      reached(end->front());
      ended = true;
    } else if (Match(line, "] loaded in %fs")) {
      beat = std::max(beat, 0LL);
    } else if (const auto sums = Match(line, "] beats=%d last-beat=%d game-over=%w")) {
      reached((*sums)[1]);
      over = (*sums)[2] == "True";
    } else if (const auto verdict = Match(line, "] VERDICT ended=%w %scrash=%w")) {
      crashed_ = (*verdict)[2] == "True";
    } else if (const auto seen = Match(line, "] oracle check: focus %d, %d beats, %d entity-beats differ")) {
      std::vector<std::string_view> values(seen->begin() + 1, seen->end());
      if (const auto spatial = Match(line, "differ; spatial oracle: %d army-beats, %d differ")) {
        values.insert(values.end(), spatial->begin(), spatial->end());
      }
      oracle = Named(std::array{"beats", "differ", "spatial_beats", "spatial_differ"}, values);
    } else if (
      const auto sent = Match(
        line,
        "lua spy: %d keys over %d view beats, %d ids (%d in marked fields); %d keys with no route, %d outside "
        "their audience, %d renumbered ids sent raw, %d that did not decode; %d unmarked ids of other armies; "
        "%d writes of unrouted keys, %d fan-out guard flags"
      )
    ) {
      std::vector<std::string_view> values = *sent;
      values.erase(values.begin() + 2, values.begin() + 4); // the ids: nobody asks how many there were
      spy = Named(kSpyNames, values);
    } else if (line.contains("] FATAL ") || line.contains("] CRASH ") || line.contains("] ERROR ")) {
      notes.push_back(FromLatin1(Strip(line).substr(0, 200)));
    } else {
      return false;
    }
    return true;
  }

  void Course::Differs(
    long long at,
    const std::string& sim,
    const std::string& theirs,
    const std::string& client
  )
  {
    if (left_.contains(client)) {
      return; // theirs was another game from an earlier beat on, and stays one
    }
    if (!recorded_) {
      try {
        recorded_ = ask_();
      } catch (const Failure&) {
        recorded_.emplace();
      }
    }
    if (LiveGameSplit(*recorded_, at, sim, theirs)) {
      left_.insert(client);
      split.emplace_back(client, at);
      return;
    }
    ++differences;
    firstDifference = firstDifference.value_or(at);
  }

  std::optional<std::string> Course::Verdict(
    const Checks& checks,
    bool outOfTime,
    const std::string& exitCode
  )
  {
    if (firstDifference) {
      return "desync";
    }
    if (outOfTime) { // the job's time and no fault of the replay: a later run plays it
      notes.push_back(std::format("stopped at the job's time limit at beat {}", std::max(0LL, beat)));
      return "not-run";
    }
    if (Crashed()) {
      notes.push_back(std::format("exit code {}{}", exitCode, crashed_ ? "" : ", no verdict"));
      return "crash";
    }
    if (checks.oracle) {
      if (!Says(&oracle)) {
        notes.emplace_back("no oracle summary");
        return "oracle";
      }
      if (WholeIn(oracle, "differ") != 0 || WholeIn(oracle, "spatial_differ") != 0) {
        return "oracle";
      }
    }
    if (checks.spy) {
      if (!Says(&spy)) {
        notes.emplace_back("no spy summary");
        return "spy";
      }
      if (std::ranges::any_of(kSpyFailing, [&](const char* name) {
        return WholeIn(spy, name) != 0;
      })) {
        return "spy";
      }
    }
    return std::nullopt;
  }

  std::string Course::WholeGame(
    std::optional<long long> beats
  )
  {
    if (ended || over || (beats.value_or(0) != 0 && beat >= *beats - 2)) {
      return "pass";
    }
    const bool known = beats.value_or(0) != 0;
    notes.push_back(std::format("stopped at beat {} of {}", beat, known ? std::to_string(*beats) : "?"));
    return "incomplete";
  }
} // namespace scfa::replays
