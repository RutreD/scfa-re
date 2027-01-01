// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// For tests of what sim workers do ahead: the workers stand at a known point, however busy the machine is.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerPool.h"

namespace scfa::tests
{
  /**
   * Once this is there, every job queued before has ended, and no worker begins one that is queued later. The workers
   * go on when this goes, or when the sim thread finishes all jobs: then it runs the last one of these, which frees
   * them, before it waits for any. The test fails when not all of them have come within 20 seconds, less than ctest
   * gives any of these programs; the next ones of these then don't wait.
   */
  class HeldWorkers
  {
  public:
    HeldWorkers()
    {
      moho::CSimJobStream& stream = moho::CSimJobStream::Get();
      const int workers =
        moho::CSimWorkerPool::ParallelEnabled() ? static_cast<int>(moho::CSimWorkerPool::Get().WantedWorkerCount()) : 0;
      for (int i = 0; i < workers; ++i) {
        mTickets.push_back(stream.Enqueue([](void* const context) {
          auto& held = *static_cast<HeldWorkers*>(context);
          if (std::this_thread::get_id() == held.mSimThread) {
            return; // no worker took it
          }
          std::unique_lock<std::mutex> lock(held.mMutex);
          ++held.mStanding;
          held.mChanged.notify_all();
          held.mChanged.wait(lock, [&held] {
            return held.mFree;
          });
        }, this));
        stream.Publish(); // each time: a publish wakes one sleeping worker, and every one of them has to come
      }
      {
        std::unique_lock<std::mutex> lock(mMutex);
        static bool allCome = true;
        allCome = mChanged.wait_for(lock, std::chrono::seconds(allCome ? 20 : 0), [this, workers] {
          return mStanding == workers; // each stands in a job of its own, so nobody is left in an earlier one
        });
        if (!allCome) {
          ADD_FAILURE() << mStanding << " of " << workers << " sim workers came within 20 seconds";
        }
      }
      mTickets.push_back(stream.Enqueue([](void* const context) {
        static_cast<HeldWorkers*>(context)->Free();
      }, this));
    }

    HeldWorkers(const HeldWorkers&) = delete;
    HeldWorkers& operator=(const HeldWorkers&) = delete;

    ~HeldWorkers()
    {
      Free();
      for (const std::int32_t ticket : mTickets) {
        moho::CSimJobStream::Get().Finish(ticket);
      }
    }

  private:
    void Free()
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mFree = true;
      mChanged.notify_all();
    }

    const std::thread::id mSimThread = std::this_thread::get_id();
    std::vector<std::int32_t> mTickets;
    std::mutex mMutex;
    std::condition_variable mChanged;
    int mStanding = 0;
    bool mFree = false;
  };

  /**
   * Waits until the workers have run every job queued so far.
   */
  inline void WaitForTheWorkers()
  {
    const HeldWorkers all;
  }
} // namespace scfa::tests
