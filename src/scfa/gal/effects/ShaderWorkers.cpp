// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see ShaderWorkers.h.

#include "ShaderWorkers.h"

#include <Windows.h>

#include <chrono>
#include <system_error>
#include <utility>

#include "platform/PlatformDefines.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"

namespace scfa::gal::effects
{
  void ShaderWorkers::Submit(
    const ShaderTurn turn,
    ShaderJobQueue::Job job
  )
  {
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      if (mStopping) {
        return;
      }
      mJobs.Push(turn, std::move(job));
      if (mThreads.empty()) {
        mThreads.reserve(mCount);
        for (unsigned index = 0U; index < mCount; ++index) {
          try {
            mThreads.emplace_back([this] {
              Run();
            });
          } catch (const std::system_error&) {
            if (mThreads.empty()) {
              throw;
            }
            break; // those that started do the work
          }
        }
      }
    }
    mWake.notify_one();
  }

  bool ShaderWorkers::Stopping() const
  {
    const std::lock_guard<std::mutex> lock(mMutex);
    return mStopping;
  }

  void ShaderWorkers::Stop()
  {
    std::vector<std::thread> threads;
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mStopping = true;
      mJobs = ShaderJobQueue{};
      threads.swap(mThreads);
    }
    mWake.notify_all();
    const auto from = std::chrono::steady_clock::now();
    for (std::thread& thread : threads) {
#if SCFA_PLATFORM_WINDOWS // the player waits for its shader now
      ::SetThreadPriority(thread.native_handle(), THREAD_PRIORITY_NORMAL);
#endif
      thread.join();
    }
    const auto waited =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    if (waited >= 100) {
      scfa::Logf("effects: the end waited %d ms for shaders that were being compiled", static_cast<int>(waited));
    }
  }

  void ShaderWorkers::Run()
  {
    scfa::SetThreadName(0xFFFFFFFFu, "Shaders ahead");
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
      ShaderJobQueue::Job job;
      {
        std::unique_lock<std::mutex> lock(mMutex);
        mWake.wait(lock, [this] {
          return mStopping || !mJobs.Empty();
        });
        if (mStopping) {
          return;
        }
        job = mJobs.Pop();
      }
      RunShaderJob(job, [](const char* const what) {
        scfa::Logf("effects: a shader job ended with an exception: %s", what);
      });
    }
  }
} // namespace scfa::gal::effects
