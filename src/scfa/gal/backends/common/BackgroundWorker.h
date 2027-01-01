// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace scfa::gal::backend
{
  /**
   * Added in our engine implementation: one thread that runs jobs in the order they were given, for driver calls that
   * can take milliseconds and that no frame waits for. It starts with the first job. Give and Stop belong to one
   * thread; a job must not throw.
   */
  class BackgroundWorker
  {
  public:
    using Job = std::function<void()>;

    BackgroundWorker() = default;

    ~BackgroundWorker()
    {
      Stop();
    }

    BackgroundWorker(const BackgroundWorker&) = delete;
    BackgroundWorker& operator=(const BackgroundWorker&) = delete;

    /**
     * Runs `job` on the thread, or here when the system gives no thread.
     */
    void Give(
      Job job
    )
    {
      if (!mThread.joinable()) {
        mStop = false;
        try {
          mThread = std::thread([this] {
            Run();
          });
        } catch (...) {
          job();
          return;
        }
      }
      {
        const std::lock_guard<std::mutex> lock(mLock);
        mJobs.push_back(std::move(job));
        // A moved std::function may keep its content (libc++ copies a small one). Emptied before the thread can take
        // the job, so that what it holds is always let go there.
        job = nullptr;
      }
      mGiven.notify_one();
    }

    /**
     * Whether every job given so far has ended.
     */
    [[nodiscard]] bool Idle() const
    {
      const std::lock_guard<std::mutex> lock(mLock);
      return mJobs.empty() && !mRunning;
    }

    /**
     * Runs what is left and ends the thread; the next Give starts it again.
     */
    void Stop() noexcept
    {
      if (!mThread.joinable()) {
        return;
      }
      {
        const std::lock_guard<std::mutex> lock(mLock);
        mStop = true;
      }
      mGiven.notify_one();
      mThread.join();
    }

  private:
    void Run()
    {
      std::unique_lock<std::mutex> lock(mLock);
      for (;;) {
        mGiven.wait(lock, [this] {
          return mStop || !mJobs.empty();
        });
        if (mJobs.empty()) {
          return;
        }
        Job job = std::move(mJobs.front());
        mJobs.pop_front();
        mRunning = true;
        lock.unlock();
        job();
        job = nullptr; // what it held goes on this thread too
        lock.lock();
        mRunning = false;
      }
    }

    mutable std::mutex mLock;
    std::condition_variable mGiven;
    std::deque<Job> mJobs;
    std::thread mThread;
    bool mStop = false;
    bool mRunning = false;
  };
} // namespace scfa::gal::backend
