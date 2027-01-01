// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Linux, macOS and Android half of platform/LoaderLift.h.
#include "platform/LoaderLift.h"

#if SCFA_PLATFORM_POSIX

#include <mutex>
#include <utility>

#include <pthread.h>
#if SCFA_PLATFORM_MACOS // quality-of-service overrides
#include <pthread/qos.h>
#else
#include <sched.h>
#include <unistd.h>
#endif

/**
 * Shared, so that a waiting thread may outlive the loader; the lock keeps the loader from ending during a call on it.
 */
struct platform::SLoader
{
  std::mutex lock;
  bool ended = false;
#if SCFA_PLATFORM_MACOS // quality-of-service overrides
  pthread_t thread = ::pthread_self();
#else
  pid_t thread = ::gettid();
  int waiting = 0;
  bool batch = false; // the batch policy is to be given back; stays after a refusal, for the next lift's end
#endif
};

namespace
{
  struct SOwnLoader
  {
    std::shared_ptr<platform::SLoader> loader = std::make_shared<platform::SLoader>();

    SOwnLoader() = default;
    SOwnLoader(const SOwnLoader&) = delete;
    SOwnLoader& operator=(const SOwnLoader&) = delete;

    ~SOwnLoader()
    {
      const std::lock_guard<std::mutex> guard(loader->lock);
      loader->ended = true;
    }
  };

#if !SCFA_PLATFORM_MACOS // scheduling policies
  bool SetPolicy(
    const pid_t thread,
    const int policy
  )
  {
    const sched_param none{};
    return ::sched_setscheduler(thread, policy, &none) == 0;
  }
#endif
} // namespace

platform::LoaderId platform::LoaderId::Current() noexcept
{
  try { // the thread's own state allocates on its first call; out of memory there must not throw past a claim flag
    thread_local const SOwnLoader own;
    LoaderId id;
    id.mLoader = own.loader;
    return id;
  } catch (...) {
    return {};
  }
}

platform::LoaderLift::LoaderLift(
  const LoaderId& loader
)
  : mLoader(loader.mLoader)
{
  if (mLoader == nullptr) { // no thread has begun
    return;
  }
  const std::lock_guard<std::mutex> guard(mLoader->lock);
  if (mLoader->ended) {
    mLoader = nullptr;
    return;
  }
#if SCFA_PLATFORM_MACOS // quality-of-service overrides
  mLift = ::pthread_override_qos_class_start_np(mLoader->thread, ::qos_class_self(), 0);
#else
  ++mLoader->waiting;
  // The first to wait asks, and so do the next ones while the system refuses.
  if (!mLoader->batch && ::sched_getscheduler(mLoader->thread) == SCHED_BATCH) {
    mLoader->batch = SetPolicy(mLoader->thread, SCHED_OTHER);
  }
#endif
}

platform::LoaderLift::~LoaderLift()
{
#if SCFA_PLATFORM_MACOS // quality-of-service overrides
  if (mLift != nullptr) {
    (void)::pthread_override_qos_class_end_np(static_cast<pthread_override_t>(mLift));
  }
#else
  if (mLoader == nullptr) {
    return;
  }
  const std::lock_guard<std::mutex> guard(mLoader->lock);
  if (!mLoader->ended && --mLoader->waiting == 0 && mLoader->batch) {
    mLoader->batch = !SetPolicy(mLoader->thread, SCHED_BATCH);
  }
#endif
}

#endif
