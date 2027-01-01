// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "moho/sim/SimWorkerPool.h"

// Added in our engine implementation, server mode (plan WPR.35): a batch of jobs that run while the
// sim goes on, for the part of a view's beat that reads only what the view keeps. CSimWorkerPool's
// batches block the sim thread, and its workers have pose jobs to run during the next tick, so these
// threads are their own.
//
// The sim thread never takes a job itself, even while it waits: storage it allocates can take a number
// from the sim's list (moho/sim/SimBlockLane.h), and this work must not touch that. Only when the system
// gives no thread at all does it run them, all of them in `Start` and as a thread that is not the sim's:
// then the server goes on, just slower.

namespace scfa::remote
{
  class CViewJobs
  {
  public:
    /**
     * With the threads the system gives, which can be fewer or none (`Threads`): the caller runs the jobs then.
     */
    explicit CViewJobs(unsigned int threads);
    ~CViewJobs();

    [[nodiscard]] std::size_t Threads() const noexcept
    {
      return mThreads.size();
    }

    CViewJobs(const CViewJobs&) = delete;
    CViewJobs& operator=(const CViewJobs&) = delete;

    /**
     * Starts `job(0)` .. `job(count - 1)` and returns. The last batch must have been waited for.
     */
    void Start(std::size_t count, std::function<void(std::size_t)> job);
    /**
     * Returns when the batch is over.
     */
    void Wait();

  private:
    void ThreadMain();

    std::mutex mMutex;
    std::condition_variable mWake;
    std::condition_variable mDone;
    std::function<void(std::size_t)> mJob;
    std::size_t mCount = 0;
    std::size_t mNext = 0;
    std::size_t mFinished = 0;
    moho::SFpuControlState mFpu{};
    bool mStopping = false;
    std::vector<std::thread> mThreads;
  };
} // namespace scfa::remote
