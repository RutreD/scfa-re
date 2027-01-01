// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #931): while a match runs, the client asks the system for the speed that it
// gives a game. Client only. Each system has its requests in a file of its own (SystemRequests).
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace platform::speed
{
  /**
   * What goes on in the client.
   */
  struct Moment
  {
    bool loading = false; ///< a match or a replay loads
    bool playing = false; ///< one runs
    bool here = false;    ///< the player is in the window
    bool others = false;  ///< other computers wait for this one
    bool saving = false;  ///< the player's computer saves power
    float frameRate = 0.0f; ///< the fixed frame rate that the game keeps to; 0 for none
  };

  /**
   * What a request is asked for.
   */
  struct Need
  {
    bool speed = false;   ///< the speed of a game; without it the rest but `match` is false as well
    bool display = false; ///< the display stays on
    bool loading = false; ///< a match loads
    bool others = false;  ///< others wait, so the match can't be stopped
    bool match = false;   ///< a match loads or runs, also when it needs no speed now
    float frameRate = 0.0f; ///< Moment's, while the match runs and the player is here; only for a request that takes it

    [[nodiscard]] bool operator==(const Need&) const = default;
  };

  /**
   * The rule of every system: speed while a match or a replay loads or runs, and the player is in its window or other
   * computers wait for this one. A computer that saves power is asked for nothing.
   */
  [[nodiscard]] constexpr Need NeedOf(
    const Moment& moment
  ) noexcept
  {
    const bool match = moment.loading || moment.playing;
    if (!match || !(moment.here || moment.others) || moment.saving) {
      return {.match = match};
    }
    return {
      .speed = true,
      .display = moment.here,
      .loading = moment.loading,
      .others = moment.others,
      .match = true,
      .frameRate = moment.here && moment.playing ? moment.frameRate : 0.0f
    };
  }

  /**
   * One thing that a system gives a game. The calls come from a thread of the request's own, one at a time, so they may
   * wait for a service. The system has to take back by itself what a program holds that is gone.
   */
  class Request
  {
  public:
    struct Answer
    {
      bool held = false; ///< the system gives it, and GiveBack is called later
      std::string says;  ///< for the log: what the system reports
    };

    Request() = default;
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;
    virtual ~Request() = default;

    [[nodiscard]] virtual const char* Name() const = 0;
    /**
     * Whether it takes `Need::frameRate`, which is 0 for all others: a new rate is no reason to ask them again.
     */
    [[nodiscard]] virtual bool TakesFrameRate() const
    {
      return false;
    }
    /**
     * `need.speed` is set. Called again when the need changes.
     */
    [[nodiscard]] virtual Answer Ask(const Need& need) = 0;
    /**
     * After an answer that held something.
     */
    virtual void GiveBack() = 0;
    /**
     * The match is over: what was ended in it may be asked for in the next one.
     */
    virtual void Over() {}
    /**
     * Every few seconds while something is held: whether it still is.
     */
    [[nodiscard]] virtual Answer Look() = 0;
  };

  /**
   * What this system gives a game, none where nothing is known.
   */
  [[nodiscard]] std::vector<std::unique_ptr<Request>> SystemRequests();

  /**
   * Whether the computer saves power by the player's or the system's choice. May wait for a service.
   */
  [[nodiscard]] bool SystemSavesPower();
} // namespace platform::speed
