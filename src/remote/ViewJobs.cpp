// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/ViewJobs.h"

#include <system_error>
#include <utility>

#include "moho/sim/SimThreadRole.h"
#include "scfa/core/utils/Logging.h"

// Added in our engine implementation, server mode: see ViewJobs.h.

namespace scfa::remote
{
  namespace
  {
    /**
     * While one exists the caller counts as a thread of ours, so storage the jobs take takes no number from the sim's
     * list (ViewJobs.h). Also undone when a job throws.
     */
    class CAsViewThread
    {
    public:
      CAsViewThread() noexcept = default;

      ~CAsViewThread()
      {
        moho::tIsSimThread = mWasSim;
        moho::tIsSimWorkerThread = mWasWorker;
      }

      CAsViewThread(const CAsViewThread&) = delete;
      CAsViewThread& operator=(const CAsViewThread&) = delete;

    private:
      bool mWasSim = std::exchange(moho::tIsSimThread, false);
      bool mWasWorker = std::exchange(moho::tIsSimWorkerThread, true);
    };
  } // namespace

  CViewJobs::CViewJobs(
    const unsigned int threads
  )
  {
    mThreads.reserve(threads);
    try {
      for (unsigned int index = 0; index < threads; ++index) {
        moho::CheckWorkerStartLimit(mThreads.size());
        mThreads.emplace_back([this] {
          ThreadMain();
        });
      }
    } catch (const std::system_error& error) {
      scfa::Warnf(
        "The system gave %zu of %u view threads (%s)%s",
        mThreads.size(),
        threads,
        error.what(),
        mThreads.empty() ? "; the sim's thread does their work" : ""
      );
    }
  }

  CViewJobs::~CViewJobs()
  {
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mStopping = true;
    }
    mWake.notify_all();
    for (std::thread& thread : mThreads) {
      thread.join();
    }
  }

  void CViewJobs::Start(
    const std::size_t count,
    std::function<void(std::size_t)> job
  )
  {
    if (mThreads.empty()) {
      const CAsViewThread role;
      for (std::size_t index = 0; index < count; ++index) {
        job(index);
      }
      return; // `Wait` has nothing to wait for
    }
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mJob = std::move(job);
      mCount = count;
      mNext = 0u;
      mFinished = 0u;
      mFpu = moho::SFpuControlState::Capture();
    }
    mWake.notify_all();
  }

  void CViewJobs::Wait()
  {
    std::unique_lock<std::mutex> lock(mMutex);
    mDone.wait(lock, [this] {
      return mFinished == mCount;
    });
  }

  void CViewJobs::ThreadMain()
  {
    moho::tIsSimWorkerThread = true; // the same rules as the sim's workers: no Lua, no nested batches
    std::unique_lock<std::mutex> lock(mMutex);
    for (;;) {
      mWake.wait(lock, [this] {
        return mStopping || mNext < mCount;
      });
      if (mStopping) {
        return;
      }
      const std::size_t index = mNext++;
      const moho::SFpuControlState fpu = mFpu;
      lock.unlock();
      fpu.Apply();
      mJob(index);
      lock.lock();
      if (++mFinished == mCount) {
        mDone.notify_all();
      }
    }
  }
} // namespace scfa::remote
