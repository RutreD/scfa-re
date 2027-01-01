// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Faf.h"
#include "Home.h"
#include "HomeGame.h"

#include <atomic>
#include <functional>
#include <list>
#include <memory>
#include <set>
#include <string>
#include <thread>

namespace scfa::replays
{
  /**
   * Fetches recordings beside whatever else the program does.
   */
  class Fetching
  {
  public:
    using MakeFaf = std::function<std::unique_ptr<Faf>(double pauseSeconds)>;

    Fetching(const Home& home, MakeFaf faf);
    /**
     * Waits for the file that is coming just now.
     */
    ~Fetching();

    void Start(long long count);
    [[nodiscard]] bool Going() const
    {
      return going_;
    }
    void Stop();

  private:
    Home home_;
    MakeFaf faf_;
    std::atomic<bool> going_ = false;
    std::atomic<bool> stop_ = false;
    std::thread thread_;
  };

  /**
   * Plays the recordings of the pool on the build that lies at its place, and all again on the next one. It does what
   * control.json says, and is the only one that writes state.json.
   */
  class HomeRunner
  {
  public:
    /**
     * @param aloud Whether it prints its log too.
     */
    HomeRunner(Home home, bool aloud, Fetching::MakeFaf faf);

    /**
     * Runs until it is told to stop, or until <quits> says so. The games end with it.
     */
    void Run(const std::function<bool()>& quits);

    /**
     * One look at everything. Returns whether it shall end.
     */
    [[nodiscard]] bool Step();

  private:
    using Watch = std::chrono::steady_clock;

    void Say(const std::string& text) const;
    /**
     * Looks whether another program is to be tested, or a new build of it is there.
     */
    void FindBuild(const HomeConfig& config);
    [[nodiscard]] Build Snapshot(const fs::path& program, bool headless);
    [[nodiscard]] std::string Commit() const;
    void Finish(HomeGame& game, std::string verdict);
    void Keep(const HomeGame& game, const Ran& result) const;
    void Abort();
    /**
     * Lets as many go on as <count> says, and suspends the others. Returns whether one more may start.
     */
    [[nodiscard]] bool Share(std::size_t count);
    void Launch(const HomeConfig& config, const Control& control);
    void WriteState(bool running) const;

    Home home_;
    bool aloud_;
    Fetching fetching_;
    std::list<HomeGame> games_; ///< the oldest first
    std::optional<Build> build_;
    fs::path source_;
    std::string seen_;    ///< the size and the time of the build
    std::string missing_; ///< the program that wasn't there: it is said once
    std::optional<Watch::time_point> searched_;
    std::optional<Watch::time_point> launched_;
    std::set<long long> skipped_; ///< those that didn't start
    int deadStarts_ = 0;          ///< games in a row that ended before they were loaded
    bool idle_ = false;
  };
} // namespace scfa::replays
