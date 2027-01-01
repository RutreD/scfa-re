// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "lua/LuaCallGate.h"
#include "moho/sim/SOCellPos.h"
#include "platform/PlatformDefines.h"

/**
 * Added in our engine implementation (sim_NavigatorsAhead, 64-bit): what a navigator's turn mostly costs is asking
 * whether the unit fits on a cell and whether units stand in its way. While the armies tick, sim workers go through
 * the navigators that had a turn in the step before, in that order, and ask what each turn will ask. The turn itself
 * runs as before and takes the answers it finds. Nothing that an answer was read from changes meanwhile: whoever is
 * about to change any of it says so here first, which waits for the workers and ends the answers until the next step.
 */
namespace moho
{
  class CAiPathNavigator;
  class Sim;

  enum class ENavQuestion : std::uint8_t
  {
    Fits, // the unit fits on all cells of a step
    Step, // no unit in the way of a step
    Reach // the same from where the unit stands
  };

  /**
   * A question with its answer. `mMode` is the kind of units that count, 0 where none do.
   */
  struct SNavAnswer
  {
    SOCellPos mFrom;
    SOCellPos mTo;
    ENavQuestion mQuestion;
    std::uint8_t mMode;
    bool mYes;

    [[nodiscard]] bool Asks(
      const SNavAnswer& other
    ) const noexcept
    {
      return mFrom.x == other.mFrom.x && mFrom.z == other.mFrom.z && mTo.x == other.mTo.x && mTo.z == other.mTo.z &&
        mQuestion == other.mQuestion && mMode == other.mMode;
    }
  };

#if SCFA_ARCH_64BIT // sim_NavigatorsAhead
  extern bool sim_NavigatorsAhead;
  extern bool sim_NavigatorsAheadCheck;
  extern int sim_NavigatorsAheadMin;

  /**
   * Counts since the start (sim thread).
   */
  struct SNavigatorsAheadCounts
  {
    std::uint64_t mPhases = 0;      // armies phases with work ahead
    std::uint64_t mEnded = 0;       // of them, those whose answers ended before the last army
    std::uint64_t mTurns = 0;       // navigators' turns in them
    std::uint64_t mForeseen = 0;    // of them, those a worker was done with in time
    std::uint64_t mAsked = 0;       // questions of these turns
    std::uint64_t mTaken = 0;       // of them, answered ahead
    std::uint64_t mChecked = 0;     // sim_NavigatorsAheadCheck: taken answers worked out again
    std::uint64_t mDifferences = 0; // sim_NavigatorsAheadCheck: of them, those that came out otherwise
  };
  [[nodiscard]] const SNavigatorsAheadCounts& NAV_AheadCounts() noexcept;
  /**
   * Writes them to the log when a phase had work ahead.
   */
  void NAV_ReportAhead();

  /**
   * Around the ticks of the armies: the work ahead starts with it and ends with it.
   */
  class NavigatorsAheadPhase
  {
  public:
    explicit NavigatorsAheadPhase(Sim& sim);
    ~NavigatorsAheadPhase();
    NavigatorsAheadPhase(const NavigatorsAheadPhase&) = delete;
    NavigatorsAheadPhase& operator=(const NavigatorsAheadPhase&) = delete;

  private:
    bool mOwnGate = false;
  };

  /**
   * Around the turn of `navigator`, which finds the answers in `mAnswers` meanwhile.
   */
  class NavigatorTurn
  {
  public:
    explicit NavigatorTurn(CAiPathNavigator& navigator);
    ~NavigatorTurn();
    NavigatorTurn(const NavigatorTurn&) = delete;
    NavigatorTurn& operator=(const NavigatorTurn&) = delete;

  private:
    CAiPathNavigator& mNavigator;
  };

  /**
   * The answers of one turn: read by the turn, or written by the worker that foresees it.
   */
  class CNavAnswers
  {
  public:
    /**
     * For the worker: what follows is kept in `into`.
     */
    void Record(
      std::vector<SNavAnswer>& into
    ) noexcept
    {
      mInto = &into;
      into.clear();
    }

    /**
     * For the turn: `first` may be null when `count` is 0.
     */
    void Read(
      const SNavAnswer* const first,
      const std::uint32_t count
    ) noexcept
    {
      mFirst = first;
      mCount = count;
    }

    /**
     * The answer to `question`, whose `mYes` does not count: from here, or from `workOut`.
     */
    template <class TWorkOut>
    [[nodiscard]] bool Ask(
      SNavAnswer question,
      const TWorkOut& workOut
    )
    {
      if (mInto != nullptr) {
        for (const SNavAnswer& known : *mInto) {
          if (known.Asks(question)) {
            return known.mYes;
          }
        }
        question.mYes = workOut();
        mInto->push_back(question);
        return question.mYes;
      }
      const SNavAnswer* const known = Find(question);
      if (known == nullptr) {
        return workOut();
      }
      if (sim_NavigatorsAheadCheck) [[unlikely]] {
        const bool answer = workOut();
        Check(*known, answer);
        return answer;
      }
      return known->mYes;
    }

  private:
    [[nodiscard]] const SNavAnswer* Find(const SNavAnswer& question) const noexcept;
    static void Check(const SNavAnswer& known, bool answer);

    std::vector<SNavAnswer>* mInto = nullptr;
    const SNavAnswer* mFirst = nullptr;
    std::uint32_t mCount = 0u;
  };

  namespace navigators_ahead
  {
    /**
     * The answers hold, and workers may be at work on more (only the sim thread reads and writes this).
     */
    inline constinit bool gHold = false;

    void End() noexcept;
    void BeforeChange(const CAiPathNavigator& navigator) noexcept;
    void Gone(CAiPathNavigator& navigator) noexcept;
  } // namespace navigators_ahead

  /**
   * Something that an answer may have been read from is about to change or to go.
   */
  inline void NAV_AheadEnd() noexcept
  {
    if (navigators_ahead::gHold) [[unlikely]] {
      navigators_ahead::End();
    }
  }

  /**
   * `navigator` itself is about to change: no worker reads it any more.
   */
  inline void NAV_AheadBeforeChange(
    const CAiPathNavigator& navigator
  ) noexcept
  {
    if (navigators_ahead::gHold) [[unlikely]] {
      navigators_ahead::BeforeChange(navigator);
    }
  }

  /**
   * Before a script calls `function`, or a garbage collection (null): ends the answers unless the function is on the
   * list of those that change nothing the answers were read from.
   */
  void NAV_AheadScriptCall(LuaCFunctionPtr function);
#else
  class NavigatorsAheadPhase
  {
  public:
    explicit NavigatorsAheadPhase(
      Sim&
    ) noexcept
    {}
  };

  inline void NAV_AheadEnd() noexcept {}
  inline void NAV_AheadBeforeChange(
    const CAiPathNavigator&
  ) noexcept
  {}
#endif
} // namespace moho
