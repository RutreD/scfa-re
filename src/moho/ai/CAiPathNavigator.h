// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/NavigatorsAhead.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/SOCellPos.h"
#include "moho/unit/Broadcaster.h"
#include "moho/math/Vector3.h"

struct lua_State;

namespace moho
{
  class CAiPathFinder;
  class Sim;
  class Unit;

  /**
   * CAiPathNavigator runtime state.
   */
  enum EAiPathNavigatorState : std::int32_t
  {
    AIPATHNAVSTATE_Idle = 0,
    AIPATHNAVSTATE_Failed = 1,
    AIPATHNAVSTATE_Thinking = 2,
    AIPATHNAVSTATE_PathEvent3 = 3,
    AIPATHNAVSTATE_PathEvent4 = 4,
    AIPATHNAVSTATE_HasPath = 5,
    AIPATHNAVSTATE_FollowingLeader = 6,
  };

  /**
   * finder's ring; the one vtable slot is `OnEvent`.
   */
  class CAiPathNavigator : public Listener<const SNavPath&>
  {
  public:
    /**
     * Initializes one detached navigator object with null pathfinder/sim lanes
     * for reflection-managed construction paths.
     */
    CAiPathNavigator();

    explicit CAiPathNavigator(Unit* unit);

    ~CAiPathNavigator();

    /**
     * Consumes one pathfinding callback payload and updates path-state machine.
     */
    void OnEvent(const SNavPath& path) override;

    /**
     * Replaces active goal payload and resets formation-follow sidecars.
     */
    void ConfigureGoal(const SAiNavigatorGoal& goal, bool ignoreFormation);

    /**
     * Clears active path/state/link flags and returns to idle path state.
     */
    void ResetPathState();

    /**
     * Enters thinking state and initializes formation-follow gating flags.
     */
    void BeginThinking();

    /**
     * Starts or refreshes one path-query request cycle for the current goal.
     */
    void RequestPath(std::int32_t requestMode);

    /**
     * Converts world position to current-cell position using active footprint.
     */
    void SetCurrentPosition(const moho::math::Vector3f& position);

    /**
     * Main path tick update: progresses state, formation-follow, and repath gates.
     */
    void UpdateCurrentPosition(const moho::math::Vector3f& position);

    /**
     * Added in our engine implementation (sim_PathAheadExpected): whether the countdown before a path request, or after
     * a search that failed, ends in `stepsLeft` steps. `finder` is then set up as the search will find it.
     */
    [[nodiscard]]
    bool WouldAsk(CAiPathNavigator& copy, CAiPathFinder& finder, std::int32_t stepsLeft) const;

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_NavigatorsAhead): asks, on `copy`, what the turn in step `tick` will ask,
     * as far as this shows now.
     */
    void ForeseeTurn(CAiPathNavigator& copy, std::uint32_t tick) const;
#endif

    [[nodiscard]]
    bool IsCellInGoal(const SOCellPos& cellPos) const;

    [[nodiscard]]
    moho::math::Vector3f GetTargetPos() const;

    [[nodiscard]]
    bool CanPathTo(const SAiNavigatorGoal& goal, moho::math::Vector3f* outTargetPos) const;

    /**
     * Loads one serialized navigator state payload from archive storage.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version);

    /**
     * Saves one serialized navigator state payload to archive storage.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version);

    [[nodiscard]]
    SNavPath* GetPath() noexcept
    {
      return &mPath;
    }

    [[nodiscard]]
    const SNavPath* GetPath() const noexcept
    {
      return &mPath;
    }

  private:
    /**
     * Issues a short-horizon continuation path request from the current active path front.
     */
    void RequestContinuationPath(std::int32_t requestMode);

    /**
     * Pops the consumed path prefix, updates current target cell, and enters has-path state.
     */
    void SetTargetPoint(std::int32_t targetIndex);

    /**
     * Chooses one reachable target point from the active path and applies it.
     */
    [[nodiscard]]
    bool TryAdvanceTargetPoint();

    /**
     * Every change of `mState` but the construction and a load.
     */
    void SetState(EAiPathNavigatorState state);

  public:
    static scfa::RType* sType;

    EAiPathNavigatorState mState;
    CAiPathFinder* mPathFinder;
    SNavPath mPath;
    SOCellPos mCurrentPos;
    SOCellPos mTargetPos;
    Sim* mSim;
    std::int32_t mPathRetryDelayFrames;
    std::int32_t mNoForwardDistanceFailCount;
    float mRepathDistanceThreshold;
    std::int32_t mLastRepathTick;
    std::int32_t mNoProgressTickCount;
    std::int32_t mLastFormationSyncTick;
    moho::math::Vector3f mLeaderTargetPos;
    std::uint8_t mIsInFormation;
    std::uint8_t mLeaderBusy; // leader builder busy gate
    std::uint8_t mHasLeaderTargetPos;
    std::uint8_t mHasForwardProbe;
    std::uint8_t mRepathRequested;
    std::uint8_t mUseExtendedPathProbe;
    std::uint8_t mTargetWithinOneCell;
    std::int32_t mPathRequestMode;
    std::int32_t mPathRequestCountdown;
    std::int32_t mTickBucket7;
    std::uint32_t mLastBlockedCell;
    SAiNavigatorGoal mGoal;
    std::uint32_t mLastPathLayerToken;
    std::int32_t mLastPathNodeIndex;
    std::int32_t mPathSearchFailCount;
    WeakPtr<Unit> mLeaderLink;
    std::int32_t mTickBucket13;

    /**
     * Added in our engine implementation (sim_PathAheadExpected), neither saved nor part of the sim's state.
     */
    CAiPathFinder* mAskInto = nullptr; // set in the copy of `WouldAsk`: it only sets this finder up
    bool mAheadWatched = false;        // in the list of PATH_AheadWatch
#if SCFA_ARCH_64BIT
    std::uint32_t mAheadSlot = 0u;   // the same for sim_NavigatorsAhead: where it is in the order of the turns
    CNavAnswers* mAnswers = nullptr; // in its turn, or in the copy of `ForeseeTurn`
#endif
  };

  class CScrLuaInitForm;

  /**
   * The farthest a path node may lie from the unit's cell and still become its
   * next target point. FAF's sim scripts set it to 9999 when a game starts and
   * after a load (`SetupPathfinding` in simInit.lua). It is sim state that lives
   * outside the sim, so an exact save carries it (`Sim::SerializeSaveBody`).
   */
  extern float gNavigatorPersonalPosMaxDistance;

  /**
   * Extended in our engine implementation: stores `luaL_optnumber(L, 1, 50)` as the farthest a path node may lie from
   * the unit and still become its next target point.
   */
  int cfunc_SetNavigatorPersonalPosMaxDistance(lua_State* luaContext);

  /**
   * Publishes the FAF global `SetNavigatorPersonalPosMaxDistance(distance)`
   * Lua binder definition.
   */
  CScrLuaInitForm* func_SetNavigatorPersonalPosMaxDistance_LuaFuncDef();
} // namespace moho
