// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/diagnostics/FreezeWatch.h"

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <thread>

#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"

namespace scfa::diag
{
  namespace
  {
    std::atomic<std::uint64_t> gFrames{0};
    std::atomic<void*> gWindow{nullptr};
    std::atomic<bool> gInMatch{false};

    class FreezeWatcher
    {
    public:
      explicit FreezeWatcher(
        const DWORD windowThread
      )
        : mWindowThread(windowThread)
      {
        mThread = std::thread([this] {
          Watch();
        });
      }

      ~FreezeWatcher()
      {
        {
          const std::lock_guard<std::mutex> guard(mLock);
          mStop = true;
        }
        mWake.notify_all();
        mThread.join();
      }

      FreezeWatcher(const FreezeWatcher&) = delete;
      FreezeWatcher& operator=(const FreezeWatcher&) = delete;

    private:
      /**
       * False when the program ends meanwhile.
       */
      bool Wait(
        const std::chrono::seconds time
      )
      {
        std::unique_lock<std::mutex> lock(mLock);
        return !mWake.wait_for(lock, time, [this] {
          return mStop;
        });
      }

      static bool WindowAnswers()
      {
        const auto window = static_cast<HWND>(gWindow.load(std::memory_order_relaxed));
        DWORD_PTR result = 0;
        // A window that is gone has nothing to freeze.
        return ::IsWindow(window) == FALSE ||
          ::SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_NORMAL, 1000, &result) != 0;
      }

      void Watch()
      {
        using namespace std::chrono_literals;
        FreezeJudge judge;
        char report[MAX_PATH * 2] = {};
        auto lastFrame = std::chrono::steady_clock::now();
        const auto sinceLastFrame = [&lastFrame] {
          const auto since = std::chrono::steady_clock::now() - lastFrame;
          return static_cast<int>(std::chrono::round<std::chrono::seconds>(since).count());
        };
        while (Wait(1s)) {
          const int limit = *static_cast<volatile const int*>(&dbg_FreezeReportSeconds);
          const bool watched = gInMatch.load(std::memory_order_relaxed) && ::IsDebuggerPresent() == FALSE;
          const FreezeJudge::Verdict verdict =
            judge.Look(gFrames.load(std::memory_order_relaxed), watched, limit, &WindowAnswers);
          switch (verdict) {
          case FreezeJudge::Verdict::Fine:
            break;
          case FreezeJudge::Verdict::Frozen:
            // The report first: a thread that stands still may hold the log.
            report[0] = '\0';
            if (BeginFreezeReport(report, sizeof(report), sinceLastFrame())) {
              AddFreezeStacks(report, mWindowThread, FreezeLook::First);
              if (Wait(2s)) {
                AddFreezeStacks(report, mWindowThread, FreezeLook::Second);
                AddFreezeModules(report);
              }
            } else {
              report[0] = '\0';
            }
            scfa::Warnf(
              "The window has not responded for %d s; what every thread does is in %s",
              sinceLastFrame(),
              report[0] != '\0' ? report : "no file, as none could be written"
            );
            break;
          case FreezeJudge::Verdict::Recovered: {
            const int lasted = sinceLastFrame();
            EndFreezeReport(report, lasted);
            scfa::Warnf("The window responds again after about %d s", lasted);
            break;
          }
          }
          if (judge.Silent() == 0) {
            lastFrame = std::chrono::steady_clock::now();
          }
        }
      }

      const DWORD mWindowThread;
      std::mutex mLock; // mStop
      std::condition_variable mWake;
      bool mStop = false;
      std::thread mThread;
    };

    /**
     * The window's thread alone.
     */
    FreezeWatcher* gWatcher = nullptr;
    bool gStarted = false;
  } // namespace

  void StartFreezeWatch()
  {
    if (gStarted) {
      return;
    }
    gStarted = true;
    try {
      gWatcher = new FreezeWatcher(::GetCurrentThreadId());
    } catch (const std::system_error& error) { // the system gives no thread: the game goes on without the watch
      scfa::Logf("No watch for a frozen window: %s", error.what());
    }
  }

  void StopFreezeWatch()
  {
    gInMatch.store(false, std::memory_order_relaxed);
    delete gWatcher;
    gWatcher = nullptr;
  }

  void FreezeWatchFrame(
    void* const window,
    const bool inMatch
  ) noexcept
  {
    gWindow.store(window, std::memory_order_relaxed);
    gInMatch.store(inMatch, std::memory_order_relaxed);
    gFrames.fetch_add(1, std::memory_order_relaxed);
  }
} // namespace scfa::diag

#else

void scfa::diag::StartFreezeWatch() {}

void scfa::diag::StopFreezeWatch() {}

void scfa::diag::FreezeWatchFrame(
  void* const,
  const bool
) noexcept
{}

#endif
