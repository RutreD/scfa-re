// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #779): the thread that makes the lobby's sim-speed predictions. One for 16
// players took 1.3 s, which the lobby's UI thread can't wait for.

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "headless/SimProbe.h"
#include "headless/SimSpeedPredict.h"

namespace scfa::headless
{
  /**
   * What the lobby asks: each player's curve text ("" without one), the game, and the form to answer from.
   */
  struct SSimSpeedQuestion
  {
    std::vector<std::string> curves;
    SSimSpeedGame game;
    bool compact = false; // ui_SimSpeedCompact when it was asked
  };

  struct SSimSpeedAnswer
  {
    SSimSpeedGamePrediction prediction;
    std::vector<bool> known; // which curves could be read
    bool finishing = false;  // its estimates are still to be replaced by exact figures
    std::string refused;     // why no thread works on that now: it has to be asked for again; else empty
  };

  /**
   * How a prediction is made, on the worker's thread. `curves` holds null for a player without one.
   */
  struct SSimSpeedMakers
  {
    using Curves = std::vector<const SProbeCurve*>;
    std::function<SSimSpeedGamePrediction(const SSimSpeedQuestion& question, const Curves& curves)> predict;
    /**
     * The same without estimates, from a prediction with some; nothing when `stop` says true.
     */
    std::function<std::optional<SSimSpeedGamePrediction>(
      const SSimSpeedQuestion& question,
      const Curves& curves,
      const SSimSpeedGamePrediction& quick,
      const std::function<bool()>& stop
    )>
      finish;
    std::function<void(const std::string& what)> warn;
    /**
     * Runs before each start of the thread, and throws std::system_error to refuse it (a test); may be empty.
     */
    std::function<void()> beforeStart;
  };

  /**
   * Only the newest question waits to be answered. An answer with estimates is finished while no other one waits.
   */
  class SimSpeedWorker
  {
  public:
    explicit SimSpeedWorker(SSimSpeedMakers makers);
    ~SimSpeedWorker();
    SimSpeedWorker(const SimSpeedWorker&) = delete;
    SimSpeedWorker& operator=(const SimSpeedWorker&) = delete;

    /**
     * The answer when it is there; else nothing, and it is made. Answers are kept, as the lobby asks at each refresh.
     */
    [[nodiscard]] std::optional<SSimSpeedAnswer> Ask(const SSimSpeedQuestion& question);
    /**
     * Whether a question has no answer yet.
     */
    [[nodiscard]] bool Answering() const;
    /**
     * Whether anything is being worked out, exact figures included.
     */
    [[nodiscard]] bool Working() const;
    /**
     * Ends the thread; no question is answered after it.
     */
    void Stop();

  private:
    struct SJob
    {
      std::string key;
      SSimSpeedQuestion question;
    };

    void QueueLocked(SJob job);
    void Run();
    void Answer(const SJob& job);
    void Keep(const std::string& key, SSimSpeedAnswer answer);

    const SSimSpeedMakers mMakers;
    mutable std::mutex mLock; // the fields below
    std::map<std::string, SSimSpeedAnswer> mAnswers;
    std::optional<SJob> mQueued;
    std::string mRunningKey; // the question being answered now, until its first answer
    bool mRunning = false;
    bool mStopping = false;
    std::thread mThread;
  };
} // namespace scfa::headless
