// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #931): asks and gives back, each request on a thread of its own.
#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "platform/speed/Speed.h"

namespace platform::speed
{
  /**
   * Holds what a match needs. A service that does not answer holds up neither a frame nor another request, and the end
   * of the program does not wait for it: its thread is left behind, and says nothing any more.
   */
  class Keeper
  {
  public:
    using Clock = std::chrono::steady_clock;

    struct Setup
    {
      std::vector<std::unique_ptr<Request>> requests;
      std::function<bool()> savesPower;             ///< SystemSavesPower, on a thread of its own
      std::function<void(const std::string&)> tell; ///< a line for the log, from any thread
      std::chrono::milliseconds look{5000};         ///< how often what is held and the power saver are looked at
      std::chrono::milliseconds saverWait{1000};    ///< how long the first answer about the power saver may take
    };

    explicit Keeper(Setup setup);
    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;
    ~Keeper();

    /**
     * Each frame, from one thread; only a change does anything. `moment.saving` is the keeper's to fill in.
     */
    void Set(Moment moment);

    /**
     * Whether any request takes `Need::frameRate`: no rate is worked out where none does.
     */
    [[nodiscard]] bool TakesFrameRate() const noexcept
    {
      return mTakesFrameRate;
    }

    /**
     * Gives everything back and waits for that at most `most`. Nothing is asked afterwards.
     */
    void Stop(std::chrono::milliseconds most);

  private:
    struct Worker;
    struct Saver;

    std::vector<std::shared_ptr<Worker>> mWorkers;
    std::shared_ptr<Saver> mSaver;
    std::chrono::milliseconds mSaverWait;
    Clock::time_point mSaverAsked{};
    Need mNeed;
    bool mTakesFrameRate = false;
    bool mStopped = false;
  };
} // namespace platform::speed
