// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace scfa::replays
{
  // What the runner at home needs of the system beside platform/Process.h.

  /**
   * A game that runs. It ends with this program. When that was killed, see EndLeftOver.
   */
  class Program
  {
  public:
    virtual ~Program() = default;
    [[nodiscard]] virtual bool Running() = 0;
    [[nodiscard]] virtual int ExitCode() const = 0;
    [[nodiscard]] virtual long long Id() const = 0;
    /**
     * Ends it. It has ended, and its files are free, when this returns.
     */
    virtual void Stop() = 0;
    /**
     * Keeps its window as it was asked for, and closes its boxes with an error. Returns what stood in those.
     */
    virtual Words Tend()
    {
      return {};
    }
  };

  /**
   * A user profile for one game, in <folder>, which is emptied before and deleted after it: the game's preferences,
   * replays and saves and the shader cache that FAF's init file empties are then not the player's. Failure when the
   * system would still give a game the player's folders; no game may be started then.
   */
  class GameProfile
  {
  public:
    explicit GameProfile(fs::path folder);
    ~GameProfile();
    GameProfile(const GameProfile&) = delete;
    GameProfile& operator=(const GameProfile&) = delete;

    /**
     * Calls <start> with the program and words that start <program> in this profile.
     */
    void
    Start(const fs::path& program, Words args, const std::function<void(const fs::path&, const Words&)>& start) const;

    /**
     * Where the game keeps the recording of what it plays.
     */
    [[nodiscard]] fs::path Replay() const;

  private:
    fs::path folder_;
  };

  /**
   * Starts the game itself. Its window is hidden (without a button in the taskbar), minimized or normal. Windows only,
   * Failure elsewhere: it needs a window that nobody sees and that the game runs on behind.
   */
  [[nodiscard]] std::unique_ptr<Program>
  StartWithWindow(const fs::path& program, const Words& args, const std::string& window);

  /**
   * Stops all threads of a program for a while, or lets them go on.
   */
  bool SetSuspended(long long id, bool suspended);

  /**
   * Ends the program <id>, a game of a runner that was killed, when <title> stands on its command line; the number may
   * be another program's by now. Windows ended it with the runner. Linux does so too, but not when it is suspended.
   */
  void EndLeftOver(long long id, const std::string& title);

  /**
   * This program goes on when the console that started it is closed.
   */
  void LeaveConsole();

  /**
   * The console: it takes colours and gives each key at once, Ctrl+C too (kInterrupt), until this goes.
   */
  class Keys
  {
  public:
    static constexpr char kInterrupt = '\x03';

    Keys();
    ~Keys();
    Keys(const Keys&) = delete;
    Keys& operator=(const Keys&) = delete;

    /**
     * The next letter that was typed, if any.
     */
    [[nodiscard]] std::optional<char> Next();

  private:
    struct Before;
    std::unique_ptr<Before> before_;
  };

  /**
   * The columns and rows of the console.
   */
  [[nodiscard]] std::pair<std::size_t, std::size_t> ScreenSize();
} // namespace scfa::replays
