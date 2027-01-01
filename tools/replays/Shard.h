// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Course.h"
#include "Measure.h"
#include "Prepare.h"
#include "Stretch.h"

#include "platform/Process.h"

#include <chrono>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace scfa::replays
{
  /**
   * How the replays of a shard are played.
   */
  struct Playing
  {
    fs::path headless;
    fs::path out; ///< gets the results and the logs
    double minutes = 300;
    std::size_t slots = 1;
    long long simWorkers = 1;
    std::string engineArgs; ///< more switches for headless; {id} becomes the replay's id
    Checks checks;
    bool perf = false;
    bool loadTrace = false;
  };

  /**
   * Splits <text> as a shell does: at blanks, but not in '...' or "...", and \ takes the next letter as it is.
   */
  [[nodiscard]] Words ShellWords(std::string_view text);

  /**
   * What headless is told for every game: what it plays, its log, and <engineArgs>, where {id} becomes the replay's id.
   */
  [[nodiscard]] Words HeadlessWords(
    const Prepared& prepared,
    const fs::path& log,
    long long minutes,
    long long simWorkers,
    std::string engineArgs
  );

  /**
   * Plays the replays of one job and writes a result for each.
   */
  class Shard
  {
  public:
    /**
     * A replay of the plan: what the plan says of it.
     */
    struct Item
    {
      long long id = 0;
      long long ticks = 0;
      long long players = 0;
      long long seconds = 0;
    };

    /**
     * @param replays The longest first, as a plan has them.
     */
    Shard(Playing how, std::vector<Item> replays, Preparer& preparer, std::unique_ptr<Stretch> stretch);
    virtual ~Shard() = default;

    void Run();

    [[nodiscard]] const std::vector<JsonNode>& Results() const
    {
      return results_;
    }

  protected:
    using Watch = std::chrono::steady_clock;

    struct Game
    {
      Item item;
      Prepared prepared;
      Course course{[] {
        return Checksums{};
      }};
      std::optional<StretchedGame> stretched;
      Watch::time_point began;
      Spent before; ///< what the programs that had ended before it took
      std::unique_ptr<platform::process::Child> program;
      std::uintmax_t read = 0; ///< how much of its output was looked at
      double memory = 0;
      std::string mass; ///< the mass points of its map, as JSON
    };

    /**
     * Starts headless on it.
     */
    virtual void Launch(Game& game);
    void Record(JsonNode entry, const Game* game = nullptr);

  private:
    [[nodiscard]] double Seconds() const;
    [[nodiscard]] double Left() const;
    [[nodiscard]] double Factor() const;
    [[nodiscard]] std::optional<Item> NextFitting();
    void Start(const Item& item);
    void Read(Game& game);
    void Finish(Game& game, bool outOfTime);
    void WriteSeries(const Game& game) const;
    void Progress();
    void Probe();

    Playing how_;
    std::vector<Item> waiting_;
    Preparer& preparer_;
    std::unique_ptr<Stretch> stretch_;
    std::list<Game> running_;
    std::vector<JsonNode> results_;
    std::size_t total_;
    Watch::time_point began_ = Watch::now();
    Watch::time_point shown_ = began_;
  };

  /**
   * The replays of a plan's shard.
   */
  [[nodiscard]] std::vector<Shard::Item> ItemsOf(const JsonNode& plan, long long number);
} // namespace scfa::replays
