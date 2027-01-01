// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimWorkerOrder.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <mutex>
#include <numeric>
#include <utility>

#include "moho/console/CConCommand.h"
#include "moho/sim/SimWorkerPool.h"
#include "scfa/core/diagnostics/CrashHooks.h"

#if defined(SCFA_WORKER_ORDER_CHECK)

namespace moho
{
  int sim_WorkerOrderCheck = 0;

  TConVar<int> gTConVar_sim_WorkerOrderCheck(
    "sim_WorkerOrderCheck",
    "Debug: the dispatching thread runs every piece of a parallel sim phase itself, 1 = last to first, 2 and up = "
    "shuffled the same way in every run; odd = as early, even = as late as the phase allows (0 = workers run them). "
    "Needs sim_Workers above 0; results are identical with any value.",
    &sim_WorkerOrderCheck
  );

  namespace worker_order
  {
    namespace
    {
      struct SPhase
      {
        const void* mFunction = nullptr;
        std::uint64_t mSingle = 0;    // dispatches with one piece, which have no order
        std::uint64_t mSeveral = 0;   // dispatches with two pieces or more
        std::uint64_t mReordered = 0; // those of them that ran in another order than the serial one
        std::uint64_t mPieces = 0;
        std::uint64_t mPlaces[3] = {}; // the reordered ones by EPlace
        std::uint64_t mMoved = 0;      // its jobs of a stream that ran in another's place (NoteJob)
        bool mMovedNow = false;        // the group's present job is one of them
        std::uint64_t mCancelled = 0;  // pieces of reordered dispatches that did nothing (NoteCancelled)
        std::size_t mLeft = 0;       // of the present dispatch, when it is reordered: its pieces but the cancelled ones
        EPlace mPlace = EPlace::Run; // of the present dispatch
        std::uint64_t mShuffles = 0; // dispatches shuffled with the present value: the next one's seed
      };

      /**
       * The sim's pool, the collectors' pool and tests may dispatch from different threads.
       */
      std::mutex sLock;
      std::vector<SPhase> sPhases;
      int sValue = 0; // the value the phases count their shuffles for

      /**
       * The next number of a small generator of its own; the sim's random numbers are never drawn here.
       */
      [[nodiscard]] std::uint64_t NextNumber(
        std::uint64_t& state
      ) noexcept
      {
        state += 0x9E3779B97F4A7C15ull;
        std::uint64_t mixed = state;
        mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ull;
        mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBull;
        return mixed ^ (mixed >> 31);
      }
    } // namespace

    std::vector<std::size_t> NextOrder(
      const int value,
      const void* const phase,
      const std::size_t pieces,
      const EPlace place
    )
    {
      std::vector<std::size_t> order(pieces);
      std::iota(order.begin(), order.end(), std::size_t{0});

      const std::lock_guard<std::mutex> lock(sLock);
      if (value != sValue) {
        sValue = value;
        for (SPhase& known : sPhases) {
          known.mShuffles = 0;
        }
      }
      auto entry = std::ranges::find(sPhases, phase, &SPhase::mFunction);
      if (entry == sPhases.end()) {
        entry = sPhases.insert(sPhases.end(), SPhase{phase});
      }
      entry->mPieces += pieces;
      entry->mLeft = 0;
      if (pieces < 2u) {
        ++entry->mSingle;
        return order;
      }

      if (value == 1) {
        std::ranges::reverse(order);
      } else {
        // Each phase counts its own: one that ran once more or less in another run leaves the others' orders alone.
        std::uint64_t state = (static_cast<std::uint64_t>(value) << 40) + entry->mShuffles++;
        for (std::size_t left = pieces; left > 1u; --left) {
          std::swap(order[left - 1u], order[static_cast<std::size_t>(NextNumber(state) % left)]);
        }
      }
      ++entry->mSeveral;
      if (!std::ranges::is_sorted(order)) {
        ++entry->mReordered;
        ++entry->mPlaces[static_cast<std::size_t>(place)];
        entry->mLeft = pieces;
        entry->mPlace = place;
      }
      return order;
    }

    void NoteJob(
      const void* const phase,
      const bool moved
    )
    {
      const std::lock_guard<std::mutex> lock(sLock);
      auto entry = std::ranges::find(sPhases, phase, &SPhase::mFunction);
      if (entry == sPhases.end()) {
        entry = sPhases.insert(sPhases.end(), SPhase{phase});
      }
      entry->mMoved += moved ? 1u : 0u;
      entry->mMovedNow = moved;
    }

    void NoteCancelled(
      const void* const phase
    )
    {
      const std::lock_guard<std::mutex> lock(sLock);
      const auto entry = std::ranges::find(sPhases, phase, &SPhase::mFunction);
      if (entry != sPhases.end() && std::exchange(entry->mMovedNow, false)) {
        --entry->mMoved;
      }
      if (entry == sPhases.end() || entry->mLeft == 0u) {
        return; // the switch is off, or the piece runs by itself
      }
      ++entry->mCancelled;
      if (--entry->mLeft == 1u) {
        --entry->mReordered;
        --entry->mPlaces[static_cast<std::size_t>(entry->mPlace)];
      }
    }

    void EndDispatch(
      const void* const phase
    )
    {
      const std::lock_guard<std::mutex> lock(sLock);
      for (SPhase& known : sPhases) {
        known.mMovedNow = false;
        if (known.mFunction == phase) {
          known.mLeft = 0;
        }
      }
    }

    std::string Report()
    {
      const std::lock_guard<std::mutex> lock(sLock);
      std::string text = std::format(
        "sim_WorkerOrderCheck={} sim_Workers={}: {} phases", sim_WorkerOrderCheck, sim_Workers, sPhases.size()
      );
      for (const SPhase& phase : sPhases) {
        char name[1024]{};
        scfa::diag::DiagDescribeAddress(phase.mFunction, name, sizeof(name));
        text += std::format(
          "\n{}: several={} reordered={} (in a run {}, early {}, late {}) single={} pieces={}{}{}{}",
          static_cast<const char*>(name),
          phase.mSeveral,
          phase.mReordered,
          phase.mPlaces[0],
          phase.mPlaces[1],
          phase.mPlaces[2],
          phase.mSingle,
          phase.mPieces,
          phase.mMoved > 0u ? std::format(" moved={}", phase.mMoved) : "",
          phase.mCancelled > 0u ? std::format(" cancelled={}", phase.mCancelled) : "",
          phase.mReordered == 0u && phase.mMoved == 0u ? " NOT COVERED" : ""
        );
      }
      return text;
    }
  } // namespace worker_order
} // namespace moho

#endif
