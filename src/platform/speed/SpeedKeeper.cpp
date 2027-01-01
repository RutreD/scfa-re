// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see SpeedKeeper.h.

#include "platform/speed/SpeedKeeper.h"

#include <condition_variable>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

namespace platform::speed
{
  /**
   * One request and its thread, which owns it together with the keeper.
   */
  struct Keeper::Worker
  {
    std::mutex mutex;
    std::condition_variable wake;
    Need wanted;
    bool started = false;
    bool stopping = false;
    bool done = false;
    bool silent = false; ///< the program ends without this thread
    bool takesFrameRate = false;
    std::unique_ptr<Request> request;
    std::function<void(const std::string&)> tell;
    std::chrono::milliseconds look{};

    /**
     * With the lock held, so that no line comes after `silent`.
     */
    void Tell(
      const std::string& line
    ) const
    {
      if (!silent && tell) {
        tell(std::string(request->Name()) + ": " + line);
      }
    }

    void Run()
    {
      Need applied;
      bool held = false;
      std::string said;
      std::unique_lock<std::mutex> lock(mutex);
      for (;;) {
        const auto changed = [this, &applied] {
          return stopping || wanted != applied;
        };
        const bool due = held ? !wake.wait_for(lock, look, changed) : (wake.wait(lock, changed), false);
        const Need need = stopping ? Need{} : wanted;
        const bool last = stopping;
        lock.unlock();

        std::optional<Request::Answer> answer;
        bool gaveBack = false;
        if (due) {
          answer = request->Look();
        } else if (need.speed && takesFrameRate && need.frameRate <= 0.0f) {
          // A rate of 0 is never asked: what is held is given back, and no rate is told.
          if (held) {
            request->GiveBack();
          }
          answer = Request::Answer{false, "the game keeps to no rate of its own"};
        } else if (need.speed) {
          answer = request->Ask(need);
        } else {
          if (held) {
            request->GiveBack();
            gaveBack = true;
          }
          if (applied.match && !need.match) {
            request->Over();
          }
        }

        lock.lock();
        applied = need;
        if (answer.has_value()) {
          held = answer->held;
          std::string line = (held ? "held, " : "not held, ") + answer->says;
          if (line != said) {
            Tell(line);
            said = std::move(line);
          }
        } else if (gaveBack) {
          held = false;
          said.clear();
          Tell("given back");
        }
        if (last) {
          done = true;
          wake.notify_all();
          return;
        }
      }
    }
  };

  /**
   * Whether the computer saves power, looked at by a thread of its own while a match runs.
   */
  struct Keeper::Saver
  {
    std::mutex mutex;
    std::condition_variable wake;
    std::function<bool()> ask;
    std::chrono::milliseconds look{};
    bool wanted = false;
    bool started = false;
    bool stopping = false;
    std::optional<bool> saves;

    void Run()
    {
      std::unique_lock<std::mutex> lock(mutex);
      for (;;) {
        wake.wait(lock, [this] {
          return stopping || wanted;
        });
        if (stopping) {
          return;
        }
        lock.unlock();
        const bool answer = ask();
        lock.lock();
        saves = answer;
        (void)wake.wait_for(lock, look, [this] {
          return stopping || !wanted;
        });
      }
    }
  };

  Keeper::Keeper(
    Setup setup
  )
    : mSaverWait(setup.saverWait)
  {
    for (std::unique_ptr<Request>& request : setup.requests) {
      auto worker = std::make_shared<Worker>();
      worker->takesFrameRate = request->TakesFrameRate();
      mTakesFrameRate = mTakesFrameRate || worker->takesFrameRate;
      worker->request = std::move(request);
      worker->tell = setup.tell;
      worker->look = setup.look;
      mWorkers.push_back(std::move(worker));
    }
    if (setup.savesPower) {
      mSaver = std::make_shared<Saver>();
      mSaver->ask = std::move(setup.savesPower);
      mSaver->look = setup.look;
    }
  }

  Keeper::~Keeper()
  {
    Stop(std::chrono::milliseconds(0));
  }

  namespace
  {
    /**
     * Runs `Run` on a thread that owns what it works on. False when the system gives no thread.
     */
    template <class Work>
    [[nodiscard]] bool Start(
      const std::shared_ptr<Work>& work
    )
    {
      try {
        std::thread([work] {
          work->Run();
        }).detach();
        return true;
      } catch (const std::system_error&) {
        return false;
      }
    }
  } // namespace

  void Keeper::Set(
    Moment moment
  )
  {
    if (mStopped || mWorkers.empty()) {
      return;
    }
    moment.saving = false;
    if (mSaver != nullptr) {
      const bool matters = NeedOf(moment).speed;
      const std::lock_guard<std::mutex> lock(mSaver->mutex);
      if (matters != mSaver->wanted) {
        mSaver->wanted = matters;
        if (matters) {
          mSaver->saves.reset(); // the last answer is that of another match
          mSaverAsked = Clock::now();
          mSaver->started = mSaver->started || Start(mSaver);
        }
        mSaver->wake.notify_all();
      }
      // Without an answer a computer saves none, but only after a moment: otherwise each match on a battery would begin
      // with speed that is taken back.
      moment.saving = matters && mSaver->started && mSaver->saves.value_or(Clock::now() - mSaverAsked < mSaverWait);
    }
    const Need need = NeedOf(moment);
    if (need == mNeed) {
      return;
    }
    mNeed = need;
    for (const std::shared_ptr<Worker>& worker : mWorkers) {
      const std::lock_guard<std::mutex> lock(worker->mutex);
      worker->wanted = need;
      if (!worker->takesFrameRate) {
        worker->wanted.frameRate = 0.0f;
      }
      worker->started = worker->started || Start(worker);
      worker->wake.notify_all();
    }
  }

  void Keeper::Stop(
    const std::chrono::milliseconds most
  )
  {
    if (std::exchange(mStopped, true)) {
      return;
    }
    if (mSaver != nullptr) {
      const std::lock_guard<std::mutex> lock(mSaver->mutex);
      mSaver->stopping = true;
      mSaver->wake.notify_all();
    }
    for (const std::shared_ptr<Worker>& worker : mWorkers) {
      const std::lock_guard<std::mutex> lock(worker->mutex);
      worker->stopping = true;
      worker->wake.notify_all();
    }
    const Clock::time_point until = Clock::now() + most;
    for (const std::shared_ptr<Worker>& worker : mWorkers) {
      std::unique_lock<std::mutex> lock(worker->mutex);
      if (worker->started) {
        (void)worker->wake.wait_until(lock, until, [&worker] {
          return worker->done;
        });
      }
      worker->silent = true;
    }
  }
} // namespace platform::speed
