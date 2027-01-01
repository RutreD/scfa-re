// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/NavigatorsAhead.h"

#if SCFA_ARCH_64BIT // sim_NavigatorsAhead

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/console/CConCommand.h"
#include "moho/path/PathAhead.h"
#include "moho/sim/HarmlessCalls.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/UnitTickStamps.h"
#include "platform/SpinPause.h"
#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  bool sim_NavigatorsAhead = true;
  TConVar<bool> gTConVar_sim_NavigatorsAhead(
    "sim_NavigatorsAhead",
    "64-bit: while the armies tick, sim workers ask what the navigators' turns will ask of the ground and the units "
    "in the way. A turn takes the answers it finds (same results). Needs more than one worker (sim_Workers).",
    &sim_NavigatorsAhead
  );

  bool sim_NavigatorsAheadCheck = false;
  TConVar<bool> gTConVar_sim_NavigatorsAheadCheck(
    "sim_NavigatorsAheadCheck",
    "Checks sim_NavigatorsAhead: every answer a navigator's turn takes is worked out again and compared (NAVAHEAD "
    "lines for differences, and the counts when the game ends).",
    &sim_NavigatorsAheadCheck
  );

  int sim_NavigatorsAheadMin = 48;
  TConVar<int> gTConVar_sim_NavigatorsAheadMin(
    "sim_NavigatorsAheadMin",
    "sim_NavigatorsAhead starts its workers when the navigators' turns asked at least this many questions in the step "
    "before.",
    &sim_NavigatorsAheadMin
  );

  namespace
  {
    using navigators_ahead::gHold;

    /**
     * The turns of this phase are noted for the next step.
     */
    constinit bool sNotes = false;

    /**
     * Who has a navigator: until its turn, or before something else changes it, a worker may take it.
     */
    enum EState : std::uint8_t
    {
      kOpen,
      kForeseen, // a worker is at it
      kDone,     // its answers can be read
      kSettled   // no worker takes it any more
    };

    struct SPlace
    {
      const SNavAnswer* mFirst = nullptr;
      std::uint32_t mCount = 0u;
    };

    constexpr std::size_t kGrain = 8u;
    constexpr std::size_t kMostHelpers = 8u;

    struct SHelper
    {
      static constexpr std::size_t kBlock = 1024u;

      /**
       * Keeps the answers of `mFound` where they stay until the next step.
       */
      [[nodiscard]] SPlace Keep()
      {
        const std::size_t count = mFound.size();
        if (count == 0u || count > kBlock) {
          return {};
        }
        if (mBlocksUsed == 0u || mUsed + count > kBlock) {
          if (mBlocksUsed == mBlocks.size()) {
            mBlocks.push_back(std::make_unique<SNavAnswer[]>(kBlock));
          }
          ++mBlocksUsed;
          mUsed = 0u;
        }
        SNavAnswer* const first = mBlocks[mBlocksUsed - 1u].get() + mUsed;
        std::ranges::copy(mFound, first);
        mUsed += count;
        return {first, static_cast<std::uint32_t>(count)};
      }

      void Run() noexcept;

      CAiPathNavigator mCopy;
      std::vector<SNavAnswer> mFound;
      std::vector<std::unique_ptr<SNavAnswer[]>> mBlocks;
      std::size_t mBlocksUsed = 0u;
      std::size_t mUsed = 0u; // of the last block
      std::int32_t mTicket = CSimJobStream::kRanInline;
    };

    struct SAhead
    {
      const Sim* mSim = nullptr;
      std::uint32_t mTick = 0u;
      std::vector<CAiPathNavigator*> mNow;  // those that had a turn in the step before, in its order
      std::vector<CAiPathNavigator*> mNext; // those that had one in this step; null: gone since
      std::size_t mRoom = 0u;
      std::unique_ptr<std::atomic<std::uint8_t>[]> mStates; // of `mNow`
      std::unique_ptr<SPlace[]> mPlaces;
      std::vector<SHelper*> mHelpers; // never deleted: the engine's tables may be gone by then
      std::size_t mHelpersUsed = 0u;
      std::uint64_t mAskedBefore = 0u;
      CNavAnswers mTurn;
      SNavigatorsAheadCounts mCounts;
      alignas(64) std::atomic<std::size_t> mCursor{0u};
      alignas(64) std::atomic<bool> mStop{false};
    };
    SAhead sAhead;

    void SHelper::Run() noexcept
    {
      if (!IsSimWorkerThread()) {
        return; // the sim thread has its own turns to do
      }
      SCFA_PROFILE_ZONE_NAMED("Army::NavigatorsAhead");
      SAhead& ahead = sAhead;
      const std::size_t count = ahead.mNow.size();
      for (;;) {
        const std::size_t begin = ahead.mCursor.fetch_add(kGrain, std::memory_order_relaxed);
        if (begin >= count) {
          return;
        }
        for (std::size_t i = begin; i < std::min(begin + kGrain, count); ++i) {
          if (ahead.mStop.load(std::memory_order_relaxed)) {
            return;
          }
          std::uint8_t open = kOpen;
          if (!ahead.mStates[i].compare_exchange_strong(
                open, kForeseen, std::memory_order_acquire, std::memory_order_relaxed
              )) {
            continue;
          }
          SPlace place;
          try {
            CNavAnswers answers;
            answers.Record(mFound);
            mCopy.mAnswers = &answers;
            ahead.mNow[i]->ForeseeTurn(mCopy, ahead.mTick);
            place = Keep();
          } catch (...) {
            place = {}; // the turn works it out
          }
          mCopy.mAnswers = nullptr;
          mCopy.mPathFinder = nullptr;
          ahead.mPlaces[i] = place;
          ahead.mStates[i].store(kDone, std::memory_order_release);
        }
      }
    }

    void StopHelpers() noexcept
    {
      SAhead& ahead = sAhead;
      ahead.mStop.store(true, std::memory_order_relaxed);
      CSimJobStream& stream = CSimJobStream::Get();
      for (std::size_t i = 0u; i < ahead.mHelpersUsed; ++i) {
        if (!stream.TryDrop(ahead.mHelpers[i]->mTicket)) {
          stream.Finish(ahead.mHelpers[i]->mTicket);
        }
      }
      ahead.mHelpersUsed = 0u;
    }

    void StartHelpers(
      const std::size_t helpers
    )
    {
      SAhead& ahead = sAhead;
      const std::size_t count = ahead.mNow.size();
      if (ahead.mRoom < count) {
        ahead.mStates.reset();
        ahead.mPlaces.reset();
        ahead.mRoom = 0u;
        ahead.mStates = std::make_unique<std::atomic<std::uint8_t>[]>(count + count / 4u);
        ahead.mPlaces = std::make_unique<SPlace[]>(count + count / 4u);
        ahead.mRoom = count + count / 4u;
      }
      for (std::size_t i = 0u; i < count; ++i) {
        ahead.mStates[i].store(ahead.mNow[i] != nullptr ? kOpen : kSettled, std::memory_order_relaxed);
      }
      while (ahead.mHelpers.size() < helpers) {
        ahead.mHelpers.push_back(nullptr);
        ahead.mHelpers.back() = new SHelper;
      }
      ahead.mCursor.store(0u, std::memory_order_relaxed);
      ahead.mStop.store(false, std::memory_order_relaxed);
      // From here on a note of a change ends the answers (UnitTickStamps.h).
      gHold = true;
      tUnitTicksAhead = EUnitTicksAhead::Navigators;
      CSimJobStream& stream = CSimJobStream::Get();
      for (std::size_t i = 0u; i < helpers; ++i) {
        SHelper& helper = *ahead.mHelpers[i];
        helper.mBlocksUsed = 0u;
        helper.mTicket = stream.Enqueue([](void* const context) {
          static_cast<SHelper*>(context)->Run();
        }, &helper);
        ahead.mHelpersUsed = i + 1u;
      }
      stream.Publish();
    }

    /**
     * Where `navigator` is in `mNow`, or its size when it had no turn in the step before.
     */
    [[nodiscard]] std::size_t PlaceOf(
      const CAiPathNavigator& navigator
    ) noexcept
    {
      const std::size_t slot = navigator.mAheadSlot;
      const std::size_t count = sAhead.mNow.size();
      return slot < count && sAhead.mNow[slot] == &navigator ? slot : count;
    }

    /**
     * From here on no worker reads the navigator at `place`. True when it has answers.
     */
    [[nodiscard]] bool Settle(
      const std::size_t place
    ) noexcept
    {
      std::atomic<std::uint8_t>& state = sAhead.mStates[place];
      std::uint8_t now = state.load(std::memory_order_acquire);
      if (now == kOpen && state.compare_exchange_strong(now, kSettled, std::memory_order_acquire)) {
        return false;
      }
      for (std::uint32_t waits = 1u; now == kForeseen; ++waits) {
        if (waits % 4096u == 0u) {
          std::this_thread::yield(); // the worker may have lost its core
        }
        platform::SpinPause();
        now = state.load(std::memory_order_acquire);
      }
      return now == kDone;
    }
  } // namespace

  const SNavigatorsAheadCounts& NAV_AheadCounts() noexcept
  {
    return sAhead.mCounts;
  }

  void NAV_ReportAhead()
  {
    const SNavigatorsAheadCounts& counts = sAhead.mCounts;
    if (counts.mPhases == 0u) {
      return;
    }
    scfa::Logf(
      "sim_NavigatorsAhead: %llu steps, %llu ended early; %llu of %llu turns foreseen, %llu of %llu questions answered "
      "ahead",
      static_cast<unsigned long long>(counts.mPhases),
      static_cast<unsigned long long>(counts.mEnded),
      static_cast<unsigned long long>(counts.mForeseen),
      static_cast<unsigned long long>(counts.mTurns),
      static_cast<unsigned long long>(counts.mTaken),
      static_cast<unsigned long long>(counts.mAsked)
    );
    if (counts.mChecked != 0u) {
      scfa::Logf(
        "NAVAHEAD %llu checked, %llu differences",
        static_cast<unsigned long long>(counts.mChecked),
        static_cast<unsigned long long>(counts.mDifferences)
      );
    }
  }

  NavigatorsAheadPhase::NavigatorsAheadPhase(
    Sim& sim
  )
  {
    SAhead& ahead = sAhead;
    const bool wanted = sim_NavigatorsAhead && CSimWorkerPool::ParallelEnabled() &&
      CSimWorkerPool::Get().WantedWorkerCount() > 1u && sim.mOGrid != nullptr;
    if (!wanted) {
      ahead.mNext.clear();
      return;
    }
    if (sim_NavigatorsAheadCheck && sim.mCurTick % 100u == 0u) {
      NAV_ReportAhead();
    }
    // The order of another game, or of one before a load, says nothing here.
    const bool goesOn = ahead.mSim == &sim && sim.mCurTick == ahead.mTick + 1u;
    ahead.mSim = &sim;
    ahead.mTick = sim.mCurTick;
    ahead.mNow.swap(ahead.mNext);
    ahead.mNext.clear();
    sNotes = true;
    const std::uint64_t asked = ahead.mCounts.mAsked - std::exchange(ahead.mAskedBefore, ahead.mCounts.mAsked);
    if (!goesOn || asked < static_cast<std::uint64_t>(std::max(sim_NavigatorsAheadMin, 1))) {
      return;
    }
    ++ahead.mCounts.mPhases;
    if (!gPathAheadActive.load(std::memory_order_relaxed)) {
      LUA_SetCallGate(&NAV_AheadScriptCall); // else the gate of the searches ahead calls it
      mOwnGate = true;
    }
    StartHelpers(std::min<std::size_t>(CSimWorkerPool::Get().WantedWorkerCount(), kMostHelpers));
  }

  NavigatorsAheadPhase::~NavigatorsAheadPhase()
  {
    sNotes = false;
    if (gHold) {
      gHold = false;
      tUnitTicksAhead = EUnitTicksAhead::Off;
      StopHelpers();
    }
    if (mOwnGate) {
      LUA_SetCallGate(nullptr);
    }
  }

  NavigatorTurn::NavigatorTurn(
    CAiPathNavigator& navigator
  )
    : mNavigator(navigator)
  {
    SAhead& ahead = sAhead;
    if (!sNotes) {
      return;
    }
    ahead.mTurn.Read(nullptr, 0u);
    if (gHold) {
      ++ahead.mCounts.mTurns;
      if (const std::size_t place = PlaceOf(navigator); place != ahead.mNow.size() && Settle(place)) {
        ++ahead.mCounts.mForeseen;
        ahead.mTurn.Read(ahead.mPlaces[place].mFirst, ahead.mPlaces[place].mCount);
      }
    }
    navigator.mAheadSlot = static_cast<std::uint32_t>(ahead.mNext.size());
    ahead.mNext.push_back(&navigator);
    navigator.mAnswers = &ahead.mTurn;
  }

  NavigatorTurn::~NavigatorTurn()
  {
    mNavigator.mAnswers = nullptr;
  }

  const SNavAnswer* CNavAnswers::Find(
    const SNavAnswer& question
  ) const noexcept
  {
    ++sAhead.mCounts.mAsked;
    if (!gHold) {
      return nullptr; // what they were read from has changed
    }
    const SNavAnswer* const last = mFirst + mCount;
    const SNavAnswer* const found = std::find_if(mFirst, last, [&](const SNavAnswer& known) {
      return known.Asks(question);
    });
    if (found == last) {
      return nullptr;
    }
    ++sAhead.mCounts.mTaken;
    return found;
  }

  void CNavAnswers::Check(
    const SNavAnswer& known,
    const bool answer
  )
  {
    SNavigatorsAheadCounts& counts = sAhead.mCounts;
    ++counts.mChecked;
    if (known.mYes != answer && ++counts.mDifferences <= 20u) {
      scfa::Warnf(
        "NAVAHEAD mismatch: beat %u, question %d (mode %d) from %d,%d to %d,%d: %d ahead, %d now",
        sAhead.mTick,
        static_cast<int>(known.mQuestion),
        int{known.mMode},
        int{known.mFrom.x},
        int{known.mFrom.z},
        int{known.mTo.x},
        int{known.mTo.z},
        known.mYes ? 1 : 0,
        answer ? 1 : 0
      );
    }
  }

  void navigators_ahead::End() noexcept
  {
    gHold = false;
    tUnitTicksAhead = EUnitTicksAhead::Off;
    StopHelpers();
    ++sAhead.mCounts.mEnded;
  }

  void navigators_ahead::BeforeChange(
    const CAiPathNavigator& navigator
  ) noexcept
  {
    if (const std::size_t place = PlaceOf(navigator); place != sAhead.mNow.size()) {
      (void)Settle(place);
    }
  }

  void navigators_ahead::Gone(
    CAiPathNavigator& navigator
  ) noexcept
  {
    NAV_AheadBeforeChange(navigator);
    std::vector<CAiPathNavigator*>& next = sAhead.mNext;
    if (navigator.mAheadSlot < next.size() && next[navigator.mAheadSlot] == &navigator) {
      next[navigator.mAheadSlot] = nullptr;
    }
  }

  void NAV_AheadScriptCall(
    const LuaCFunctionPtr function
  )
  {
    if (!gHold) {
      return;
    }
    // Every other function ends the answers, also one that is new or that a mod adds.
    if (function != nullptr && (SIM_IsHarmlessCall(function) || LUA_IsLibraryCFunction(function))) {
      return;
    }
    navigators_ahead::End();
  }
} // namespace moho

#endif
