// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Course.h"
#include "Home.h"
#include "HomeSystem.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string>

namespace scfa::replays
{
  /**
   * One recording that the runner at home plays, in headless or in the game itself.
   */
  class HomeGame
  {
  public:
    /**
     * What it is called on its command line.
     */
    [[nodiscard]] static std::string TitleOf(long long id);

    /**
     * Starts it.
     */
    HomeGame(const Home& home, HomeConfig config, Pooled recording, Build build);

    /**
     * Looks how far it is. Returns the verdict once there is one; the program may still run then.
     */
    [[nodiscard]] std::optional<std::string> Look();
    void Suspend(bool suspended);
    void Stop();

    [[nodiscard]] const Pooled& Recording() const
    {
      return recording_;
    }
    [[nodiscard]] const Build& Played() const
    {
      return build_;
    }
    [[nodiscard]] bool Suspended() const
    {
      return suspended_;
    }
    /**
     * Whether the game was loaded.
     */
    [[nodiscard]] bool Loaded() const
    {
      return course_.beat >= 0;
    }
    /**
     * How long it has run, without the time that it was suspended.
     */
    [[nodiscard]] double Seconds() const
    {
      return seconds_;
    }
    /**
     * All that it said of itself, on one line.
     */
    [[nodiscard]] std::string Notes() const;
    /**
     * What it wrote: the engine's log, and what headless said.
     */
    [[nodiscard]] std::vector<fs::path> Logs() const
    {
      return {log_, said_};
    }
    /**
     * What the runner writes down of it.
     */
    [[nodiscard]] Ran Result(const std::string& verdict) const;
    [[nodiscard]] JsonNode More() const;
    /**
     * How it is, for the console.
     */
    [[nodiscard]] JsonNode State() const;

  private:
    using Watch = std::chrono::steady_clock;

    void Read(bool all);
    void ReadGame(std::string_view line);
    [[nodiscard]] std::optional<std::string> LookAtHeadless();
    [[nodiscard]] std::optional<std::string> LookAtGame();
    [[nodiscard]] double GameSeconds() const;

    HomeConfig config_;
    Pooled recording_;
    Build build_;
    fs::path log_;
    fs::path said_; ///< the file that tells how far it is
    std::uintmax_t read_ = 0;
    Course course_;
    std::string started_ = LocalTime();
    double seconds_ = 0;
    double moved_ = 0; ///< when a beat came last, in seconds_
    Watch::time_point looked_ = Watch::now();
    double gameSeconds_ = 0;
    bool suspended_ = false;
    GameProfile profile_; ///< goes after the program that uses it
    std::unique_ptr<Program> program_;
  };

  /**
   * Writes the init file of a game, init_parity.lua or that of a version of M28AI, beside its program. It is the
   * init_faf.lua that is there, with the maps and the mod of the runner's folder and the hook that lets the game run as
   * fast as it can. Returns its name.
   */
  std::string
  WriteHomeInit(const Home& home, const HomeConfig& config, const fs::path& folder, std::optional<long long> m28);
} // namespace scfa::replays
