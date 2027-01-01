// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "WldSessionInfo.h"

#include <chrono>
#include <cstring>
#include <limits>
#include <optional>
#include <system_error>

#include "legacy/thread/Thread.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/CZipFile.h"
#include "moho/sim/CBackgroundTaskControl.h"
#include "lua/LuaObject.h"
#include "moho/net/IClientManager.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SimWorkerPool.h"
#include "platform/SimulationThread.h"

namespace moho
{
  namespace
  {
    /**
     * scfa::SetThreadName's "the thread calling me" id.
     */
    constexpr unsigned int kCurrentThreadId = 0xFFFFFFFFu;

    struct ScopedLoadControlLock
    {
      explicit ScopedLoadControlLock(
        scfa::core::Mutex& lock
      )
        : mLock(lock)
      {
        mLock.lock();
      }

      ~ScopedLoadControlLock()
      {
        mLock.unlock();
      }

      ScopedLoadControlLock(const ScopedLoadControlLock&) = delete;
      ScopedLoadControlLock& operator=(const ScopedLoadControlLock&) = delete;

    private:
      scfa::core::Mutex& mLock;
    };

    void CloseHandleIfValid(
      void*& handle
    )
    {
      if (!handle) {
        return;
      }

      CloseHandle(static_cast<HANDLE>(handle));
      handle = nullptr;
    }
  } // namespace

  /**
   * Releases owned client-manager bootstrap pointer before regular member
   * destruction tears down launch-info and map-name lanes.
   */
  SWldSessionInfo::~SWldSessionInfo()
  {
    if (mClientManager != nullptr) {
      delete mClientManager;
      mClientManager = nullptr;
    }
  }

  /**
   * Teardown helper for a transient `SWldGameData` holder. Releases the owned `CWldMap` (scalar deleting destructor +
   * `operator delete`), releases the `RRuleGameRules` through its virtual deleting destructor.
   */
  void ReleaseWldGameDataHandles(
    SWldGameData* const gameData
  )
  {
    if (gameData == nullptr) {
      return;
    }

    if (CWldMap* const ownedMap = gameData->mWldMap; ownedMap != nullptr) {
      delete ownedMap;
      gameData->mWldMap = nullptr;
    }

    if (RRuleGameRules* const ownedRules = gameData->mGameRules; ownedRules != nullptr) {
      delete ownedRules;
      gameData->mGameRules = nullptr;
    }

    if (LuaPlus::LuaState* const ownedState = gameData->mState; ownedState != nullptr) {
      delete ownedState;
      gameData->mState = nullptr;
    }
  }

  /**
   * Copy-constructs background-task-aborted exception state.
   */
  XBackgroundTaskAborted::XBackgroundTaskAborted(
    const XBackgroundTaskAborted& other
  ) noexcept
    : std::exception(other)
  {}

  namespace
  {
    /**
     * Added in our engine implementation: the first and the last of the refusals of the map reader's thread that
     * follow one another. The loader asks in every frame, so a longer pause means that it stopped asking.
     */
    struct SMapReaderRefusals
    {
      // GUARDED(platform):
      // https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-of-the-engine
      using Clock = std::chrono::steady_clock;
      static constexpr auto kLongestPause = std::chrono::seconds(2);
      std::optional<Clock::time_point> first;
      Clock::time_point last{};

      [[nodiscard]] bool GoOn() const
      {
        return first && Clock::now() - last < kLongestPause;
      }
    };
    /**
     * The sim-speed probe has a loader of its own on its thread.
     */
    thread_local SMapReaderRefusals sMapReaderRefusals;
  } // namespace

  double WLD_MapReaderRefusedSeconds()
  {
    return sMapReaderRefusals.GoOn()
      ? std::chrono::duration<double>(sMapReaderRefusals.last - *sMapReaderRefusals.first).count()
      : 0.0;
  }

  /**
   * Destroys background-task-aborted exception instance.
   */
  XBackgroundTaskAborted::~XBackgroundTaskAborted() noexcept = default;

  SWldScenarioLoadWakeSet::SWldScenarioLoadWakeSet()
    : mWakeEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr))
    , mQueueSemaphore(CreateSemaphoreW(nullptr, 0, std::numeric_limits<LONG>::max(), nullptr))
    , mCountersMutex(CreateMutexW(nullptr, FALSE, nullptr))
    , mGoneCount(0)
    , mBlockedCount(0)
    , mWaitingCount(0)
  {}

  SWldScenarioLoadWakeSet::~SWldScenarioLoadWakeSet()
  {
    CloseHandleIfValid(mWakeEvent);
    CloseHandleIfValid(mQueueSemaphore);
    CloseHandleIfValid(mCountersMutex);
  }

  void SWldScenarioLoadWakeSet::SignalOne() const
  {
    if (!mWakeEvent) {
      return;
    }

    SetEvent(static_cast<HANDLE>(mWakeEvent));
  }

  void SWldScenarioLoadWakeSet::WaitOne() const
  {
    if (!mWakeEvent) {
      return;
    }

    WaitForSingleObject(static_cast<HANDLE>(mWakeEvent), INFINITE);
  }

  void SWldScenarioLoadCallbackStorage::Bind(
    const WldScenarioLoadEntryFn entryPoint,
    SWldScenarioInfo* const scenario
  )
  {
    mDispatchOwner = nullptr;
    mEntryPoint = entryPoint;
    mScenario = scenario;

    if (mEntryPoint && mScenario) {
      mDispatchOwner = mScenario;
    }
  }

  void SWldScenarioLoadCallbackStorage::Invoke(
    CBackgroundTaskControl* const loadControl
  ) const
  {
    if (!mEntryPoint || !mScenario) {
      return;
    }

    mEntryPoint(mScenario, loadControl);
  }

  SWldScenarioLoadControl::SWldScenarioLoadControl(
    const char* const workerName,
    SWldScenarioInfo* const owner,
    const WldScenarioLoadEntryFn entryPoint
  )
    : mMutex()
    , mThreadName(workerName ? workerName : "")
    , mCallback{}
    , mState(EWldScenarioLoadControlState::kNotStarted)
    , mProgressToken(0)
    , mPauseRequested(false)
    , mStopRequested(false)
    , mWakeSet()
    , mDisposeAfterWorkerExit(false)
  {
    mMutex.init_critical_section();
    mCallback.Bind(entryPoint, owner);
  }

  SWldScenarioLoadControl::~SWldScenarioLoadControl()
  {
    mCallback.Bind(nullptr, nullptr);
    mThreadName = "";
  }

  EWldScenarioLoadControlState SWldScenarioLoadControl::State()
  {
    ScopedLoadControlLock lock(mMutex);
    return mState;
  }

  void SWldScenarioLoadControl::RequestPause()
  {
    ScopedLoadControlLock lock(mMutex);
    if (!mPauseRequested) {
      mPauseRequested = true;
    }
  }

  void SWldScenarioLoadControl::RequestStop()
  {
    ScopedLoadControlLock lock(mMutex);
    if (mStopRequested) {
      return;
    }

    mStopRequested = true;
    if (mState == EWldScenarioLoadControlState::kPaused) {
      mWakeSet.SignalOne();
    } else if (
      mState == EWldScenarioLoadControlState::kNotStarted || mState == EWldScenarioLoadControlState::kCompleted
    ) {
      mState = EWldScenarioLoadControlState::kReadyForDestroy;
    }
  }

  void SWldScenarioLoadControl::StartOrResume(
    SWldScenarioLoadTask& ownerTask
  )
  {
    ScopedLoadControlLock lock(mMutex);
    if (mPauseRequested) {
      mPauseRequested = false;
    }

    if (mState == EWldScenarioLoadControlState::kNotStarted) {
      // The announcement is made before the state moves to running, so the log
      // reads start -> running -> finished for every task.
      if (!sMapReaderRefusals.GoOn()) {
        scfa::Logf("Starting background work \"%s\"", mThreadName.c_str());
      }
      mState = EWldScenarioLoadControlState::kRunning;

      fa::thread* worker = nullptr;
      if (mCallback.mEntryPoint && mCallback.mScenario) {
        // Added in our engine implementation: refused, the work stays not started and the loader's next update asks
        // again. A session that waits for it gives up after a while (WLD_MapReaderRefusedSeconds).
        try {
          CSimWorkerPool::StartNeededThread(ENeededThread::MapReader, [this, &worker] {
            worker = new fa::thread([this]() {
              RunWorkerThread();
            });
          });
        } catch (const std::system_error& error) {
          mState = EWldScenarioLoadControlState::kNotStarted;
          const bool said = sMapReaderRefusals.GoOn();
          // GUARDED(platform):
          // https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-of-the-engine
          sMapReaderRefusals.last = std::chrono::steady_clock::now();
          if (!said) {
            sMapReaderRefusals.first = sMapReaderRefusals.last;
            scfa::Warnf("The system gave no thread for \"%s\", asking again: %s", mThreadName.c_str(), error.what());
          }
          return;
        }
        sMapReaderRefusals.first.reset();
      }

      fa::thread* const previousWorker = ownerTask.mWorkerThread;
      ownerTask.mWorkerThread = worker;
      if (previousWorker) {
        delete previousWorker;
      }
    } else if (mState == EWldScenarioLoadControlState::kPaused) {
      // Same shape on the resume arm - log, then state, then wake.
      scfa::Logf("Resuming background work \"%s\"", mThreadName.c_str());
      mState = EWldScenarioLoadControlState::kRunning;
      mWakeSet.SignalOne();
    }
  }

  /**
   * Names the worker thread after the task, runs the bound load entry point with this control as its progress sink,
   * then records how the task ended and disposes of itself if the requester asked it to.
   */
  void SWldScenarioLoadControl::RunWorkerThread()
  {
    {
      ScopedLoadControlLock lock(mMutex);
      scfa::SetThreadName(kCurrentThreadId, mThreadName.c_str());
      scfa::Logf("Background work \"%s\" is busy.", mThreadName.c_str());
    }
    platform::SetUpSimulationThread();

    // The entry point receives a handle to this control, not an empty one: it
    // is what every UpdateLoadingProgress call made anywhere inside the load
    // eventually locks and signals.
    CBackgroundTaskControl loadControl{this};
    EWldScenarioLoadControlState finalState = EWldScenarioLoadControlState::kCompleted;
    try {
      const CZipFileReadScope archives;
      mCallback.Invoke(&loadControl);
    } catch (const std::exception& error) {
      scfa::Warnf("Error in background work: %s", error.what());
      finalState = EWldScenarioLoadControlState::kReadyForDestroy;
    } catch (...) {
      finalState = EWldScenarioLoadControlState::kReadyForDestroy;
    }

    bool disposeAfterExit = false;
    {
      ScopedLoadControlLock lock(mMutex);
      disposeAfterExit = mDisposeAfterWorkerExit;
      mState = finalState;
      scfa::Logf(
        "Background work \"%s\" %s.",
        mThreadName.c_str(),
        finalState == EWldScenarioLoadControlState::kReadyForDestroy ? "aborted" : "finished"
      );
    }

    if (disposeAfterExit) {
      delete this;
    }
  }

  /**
   * Updates progress token, blocks while pause is requested, and throws
   * `XBackgroundTaskAborted` when stop is requested.
   */
  void SWldScenarioLoadControl::UpdateLoadingProgress()
  {
    mMutex.lock();
    mProgressToken = 0;

    if (mStopRequested) {
      mMutex.unlock();
      throw XBackgroundTaskAborted{};
    }

    while (mPauseRequested) {
      if (mState != EWldScenarioLoadControlState::kPaused) {
        scfa::Logf("Background work \"%s\" paused.", mThreadName.c_str());
        mState = EWldScenarioLoadControlState::kPaused;
      }

      mMutex.unlock();
      mWakeSet.WaitOne();
      mMutex.lock();

      if (mStopRequested) {
        mMutex.unlock();
        throw XBackgroundTaskAborted{};
      }
    }

    if (mState != EWldScenarioLoadControlState::kRunning) {
      scfa::Logf("Background work \"%s\" woke up.", mThreadName.c_str());
      mState = EWldScenarioLoadControlState::kRunning;
    }

    mMutex.unlock();
  }

  SWldScenarioLoadTask* SWldScenarioLoadTask::Create(
    const char* const workerName,
    SWldScenarioInfo* const owner,
    const WldScenarioLoadEntryFn entryPoint
  )
  {
    auto* const task = new SWldScenarioLoadTask{};

    task->mControl = new SWldScenarioLoadControl(workerName, owner, entryPoint);
    task->mWorkerThread = nullptr;
    return task;
  }

  void SWldScenarioLoadTask::AssignWithRelease(
    SWldScenarioLoadTask*& slot,
    SWldScenarioLoadTask* const replacement
  )
  {
    SWldScenarioLoadTask* const previous = slot;
    slot = replacement;
    if (!previous) {
      return;
    }

    previous->ReleaseOwnedResources();
    delete previous;
  }

  void SWldScenarioLoadTask::ReleaseOwnedResources()
  {
    SWldScenarioLoadControl* control = mControl;
    bool destroyControlNow = false;

    if (control) {
      {
        ScopedLoadControlLock lock(control->mMutex);
        switch (control->mState) {
        case EWldScenarioLoadControlState::kNotStarted:
        case EWldScenarioLoadControlState::kReadyForDestroy:
        case EWldScenarioLoadControlState::kCompleted:
          destroyControlNow = true;
          break;
        case EWldScenarioLoadControlState::kPaused:
        case EWldScenarioLoadControlState::kRunning:
          control->mStopRequested = true;
          control->mWakeSet.SignalOne();
          control->mDisposeAfterWorkerExit = true;
          break;
        default:
          break;
        }
      }

      if (destroyControlNow) {
        delete control;
        control = nullptr;
      }
    }

    mControl = nullptr;
    if (mWorkerThread) {
      delete mWorkerThread;
      mWorkerThread = nullptr;
    }
  }

  SWldScenarioInfo::SWldScenarioInfo(
    const char* const mapName,
    const fa::string& gameMods
  )
  {
    mMapName = scfa::STR_ToLower(mapName ? mapName : "");
    mGameMods = gameMods;
    mUnloadRequested = false;
    mLoaded = false;
    mLoadFlags = 0;
    mLoadTask = nullptr;
    mWldMap = nullptr;
    mState = nullptr;
    mGameRules = nullptr;
  }

  void SWldScenarioInfo::ResetAndUnlink()
  {
    if (mGameRules) {
      delete mGameRules;
      mGameRules = nullptr;
    }

    if (mState) {
      delete mState;
      mState = nullptr;
    }

    if (mWldMap) {
      delete mWldMap;
      mWldMap = nullptr;
    }

    if (mLoadTask) {
      mLoadTask->ReleaseOwnedResources();
      delete mLoadTask;
      mLoadTask = nullptr;
    }

    mGameMods = "";
    mMapName = "";
    ListUnlink();
  }
} // namespace moho
