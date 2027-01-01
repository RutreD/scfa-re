// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace scfa::replays
{
  // The runner at home (tools/replay-parity/README.md) plays recordings day and night on one computer. All that it
  // knows is in the files of one folder: another program there, such as its console, reads them while they are written.

  /**
   * config.json, which its user edits. It is read again before each game.
   */
  struct HomeConfig
  {
    bool headless = true; ///< mode: headless, or the game itself (gui)
    fs::path game;
    fs::path headlessExe;
    bool followExe = true; ///< a new build of the program is tested as soon as it is there
    Words args;
    Words headlessArgs;
    long long width = 0;
    long long height = 0;
    std::string windowMode; ///< hidden, minimized or normal
    double stallSeconds = 0;
    double startupSeconds = 0;
    double mostMinutes = 0;
    long long gameVersion = 0;
    double leastMinutes = 0;
    long long leastPlayers = 0;
    std::pair<long long, long long> scan; ///< the first and the last id that fetch looks at
    double pause = 0;                     ///< seconds between two requests to FAF
    long long autoFetch = 0;
    std::vector<fs::path> moreMaps;
    double launchGapSeconds = 0;

    /**
     * The program under test.
     */
    [[nodiscard]] const fs::path& Tested() const
    {
      return headless ? headlessExe : game;
    }
  };

  /**
   * control.json: what the runner is told to do. It looks each second.
   */
  struct Control
  {
    long long instances = 4;
    bool paused = false;
    bool stop = false;
    bool stopNow = false;
    bool autoFetch = true;
  };

  /**
   * A recording of the pool.
   */
  struct Pooled
  {
    long long id = 0;
    std::optional<long long> version;
    std::string mod;
    std::optional<long long> players;
    std::optional<double> minutes; ///< by the clock, with the lobby and the pauses
    std::optional<long long> beats;
    std::string map;
    std::optional<long long> m28;
    std::string reason; ///< why it can't be played; empty for one that can
    bool again = false; ///< a download was at fault, so that the command retry may help
  };

  /**
   * A game that was played.
   */
  struct Ran
  {
    long long replay = 0;
    std::string build;
    std::string finished;
    std::string verdict;
    std::optional<long long> firstBeat;
    double gameSeconds = 0;
    double wallSeconds = 0;
    std::string note;
  };

  struct Build
  {
    std::string name; ///< the first letters of its checksum
    fs::path exe;     ///< the copy that is played
    bool headless = true;
    std::string commit;
    std::string made;
  };

  /**
   * Whether <verdict> says something about the build, so that it doesn't play the recording again.
   */
  [[nodiscard]] bool IsFinal(std::string_view verdict);
  /**
   * The local time: 2026-12-29 01:02:03
   */
  [[nodiscard]] std::string LocalTime();
  /**
   * The time in seconds, for the files that say how old they are.
   */
  [[nodiscard]] double SecondsNow();

  /**
   * A file with a JSON object in each line. It only grows, and one program at a time writes it.
   */
  class Journal
  {
  public:
    explicit Journal(fs::path path);
    void Add(const JsonNode& entry) const;
    /**
     * The whole lines that came since the last call.
     */
    [[nodiscard]] std::vector<JsonNode> More();

  private:
    fs::path path_;
    std::uintmax_t read_ = 0;
  };

  /**
   * The folder and what is in it. Each thread has its own.
   */
  class Home
  {
  public:
    /**
     * @param data The folder, tmp/parity of the checkout. @param checkout Where the hook and the corpus are.
     */
    Home(fs::path data, fs::path checkout);

    [[nodiscard]] fs::path operator/(std::string_view name) const;
    /**
     * pool/<id>.<ending>
     */
    [[nodiscard]] fs::path Recording(long long id, std::string_view ending) const;
    [[nodiscard]] fs::path InTree(std::string_view name) const;

    /**
     * Makes the folder with its settings, where they are missing.
     */
    void Make() const;

    [[nodiscard]] HomeConfig Config() const;
    void SetHeadless(bool headless) const;
    [[nodiscard]] Control Told() const;
    /**
     * Changes what the runner is told, and returns the whole of it.
     */
    Control Tell(const std::function<void(Control&)>& change) const;

    /**
     * The object in <name>; an empty one when there is none. A file that somebody is writing is read again.
     */
    [[nodiscard]] JsonNode Read(std::string_view name) const;
    /**
     * Puts <value> in the place of the file at once, so that nobody reads half of it.
     */
    void Write(std::string_view name, const JsonNode& value) const;

    /**
     * A line for runner.log, behind the time.
     */
    void Log(const std::string& text, bool aloud = false) const;

    /**
     * The runner that is going, by the file that it writes each second.
     */
    [[nodiscard]] std::optional<long long> Runner() const;
    /**
     * Whether somebody fetches recordings now.
     */
    [[nodiscard]] bool Fetches() const;

    // ---- What was found ----

    /**
     * Reads what came into the files since the last time.
     */
    void Refresh();
    void Add(const Pooled& recording);
    /**
     * <started> and the rest only stand in the file, for who looks into it.
     */
    void Add(const Ran& game, JsonNode more);
    void Add(const Build& build);
    void Looked(long long id, const std::string& found);

    [[nodiscard]] const std::map<long long, Pooled>& Pool() const
    {
      return pool_;
    }
    [[nodiscard]] const std::vector<Ran>& Games() const
    {
      return games_;
    }
    /**
     * The builds, the oldest first.
     */
    [[nodiscard]] const std::vector<Build>& Builds() const
    {
      return builds_;
    }
    [[nodiscard]] const Build* BuildNamed(std::string_view name) const;
    [[nodiscard]] const std::set<long long>& LookedAt() const
    {
      return looked_;
    }
    [[nodiscard]] std::size_t Ready() const;
    /**
     * The recordings that <build> has still to play, in their order: the core set, the extended one, the others.
     */
    [[nodiscard]] std::vector<const Pooled*> Waiting(std::string_view build) const;
    /**
     * How many recordings each verdict of <build> has.
     */
    [[nodiscard]] std::map<std::string, std::size_t> Verdicts(std::string_view build) const;

  private:
    fs::path data_;
    fs::path checkout_;
    Journal poolFile_;
    Journal gamesFile_;
    Journal buildsFile_;
    Journal lookedFile_;
    std::map<long long, Pooled> pool_;
    std::vector<Ran> games_;
    std::vector<Build> builds_;
    std::set<long long> looked_;
  };
} // namespace scfa::replays
