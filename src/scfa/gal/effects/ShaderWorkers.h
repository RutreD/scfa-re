// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_BackgroundShaders`): the threads that prepare shaders ahead of use.

#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "ShaderJobQueue.h"

namespace scfa::gal::effects
{
  /**
   * Threads of below-normal priority, so they take only time the game leaves idle. They start with the first job.
   * `Stop` ends them; an owner that lives to the end of the program calls it, as nothing else does.
   */
  class ShaderWorkers
  {
  public:
    explicit ShaderWorkers(
      const unsigned count
    )
      : mCount(count)
    {}
    ShaderWorkers(const ShaderWorkers&) = delete;
    ShaderWorkers& operator=(const ShaderWorkers&) = delete;

    /**
     * Queues a job. After `Stop` it is dropped. Throws when the system gives not a single thread.
     */
    void Submit(ShaderTurn turn, ShaderJobQueue::Job job);

    /**
     * Whether `Stop` was called: a job with many steps ends early then.
     */
    [[nodiscard]] bool Stopping() const;

    /**
     * Drops what waits, lets each job that runs come to its end, and joins the threads.
     */
    void Stop();

  private:
    void Run();

    const unsigned mCount;
    mutable std::mutex mMutex;
    std::condition_variable mWake;
    ShaderJobQueue mJobs;
    std::vector<std::thread> mThreads;
    bool mStopping = false;
  };
} // namespace scfa::gal::effects
