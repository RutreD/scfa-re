// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/ai/CAiPathSpline.h"
#include "moho/ai/NavigatorsAhead.h"
#include "moho/math/Vector3f.h"
#include "platform/PlatformDefines.h"

/**
 * Added in our engine implementation (sim_SteeringAhead, 64-bit): while an army's navigators run, sim workers compute
 * the new paths of its units that will need one, and the looks for collisions along them. Units whose navigator gives
 * them a new waypoint meanwhile are worked out after the navigators. In its turn a unit takes its path and what its
 * look found; where another unit's turn came out otherwise than foreseen, it looks as before. Nothing else writes what
 * the workers read: who changes a path, a collision record or a waypoint in between says so here first.
 */
namespace moho
{
  class CAiSteeringImpl;
  class CTaskStage;
  class Sim;
  class Unit;

  /**
   * A collision record by value, without the link that ends with its unit.
   */
  struct SContactRecord
  {
    const Unit* mUnit = nullptr;
    moho::math::Vector3f mPos{};
    ECollisionType mType = COLLISIONTYPE_None;
    std::int32_t mTickGate = -1;
  };

  /**
   * One of two units whose ways are compared: its path and the node it is at, or no path when it stands.
   */
  struct SContactSide
  {
    const Unit* mUnit = nullptr;
    const CAiPathSpline* mPath = nullptr;
    std::uint32_t mNode = 0;
  };

  /**
   * How a unit found near a path takes part in the look for collisions.
   */
  enum class ELookRole : std::uint8_t
  {
    None,
    Yielded, // the one that looks gives way to it
    Yields   // it gives way, so the contact goes into its own record
  };

  /**
   * How far around `owner` a look along `path` searches.
   */
  [[nodiscard]] float STEER_LookRadius(const Unit& owner, const CAiPathSpline* path) noexcept;

  /**
   * The role of `candidate` in a look of `owner`, when its path is `path`.
   */
  [[nodiscard]] ELookRole STEER_LookRole(const Unit& owner, const Unit& candidate, const CAiPathSpline* path) noexcept;

  /**
   * Follows both ways from step `tick` on. True when they meet sooner or nearer than `record` of `holder` says; then
   * it becomes what was found.
   */
  [[nodiscard]] bool STEER_FindContact(
    const SContactSide& holder,
    const SContactSide& other,
    std::int32_t tick,
    SContactRecord& record
  ) noexcept;

  /**
   * Looks for collisions as `CAiSteeringImpl::CheckCollisions` does, among `count` units already found near the path.
   */
  void STEER_LookAmong(CAiSteeringImpl& steering, Unit* const* units, std::size_t count);

#if SCFA_ARCH_64BIT // sim_SteeringAhead
  extern bool sim_SteeringAhead;
  extern bool sim_SteeringAheadCheck;
  extern int sim_SteeringAheadMin;

  /**
   * Counts since the start (sim thread).
   */
  struct SSteeringAheadCounts
  {
    std::uint64_t mStages = 0;      // stages with work ahead
    std::uint64_t mPaths = 0;       // paths computed ahead
    std::uint64_t mPathsTaken = 0;  // and taken in the unit's turn
    std::uint64_t mLooks = 0;       // looks computed ahead
    std::uint64_t mLooksTaken = 0;  // and taken as they were
    std::uint64_t mLooksAgain = 0;  // taken with only the units found near the path
    std::uint64_t mPairsAgain = 0;  // pairs of taken looks compared in the turn, for a record had changed
    std::uint64_t mChecked = 0;     // sim_SteeringAheadCheck: paths and looks computed again
    std::uint64_t mDifferences = 0; // sim_SteeringAheadCheck: answers that are not those of an ordinary turn
  };
  [[nodiscard]] const SSteeringAheadCounts& STEER_AheadCounts() noexcept;
  /**
   * Writes them to the log when a stage had work ahead.
   */
  void STEER_ReportAhead();

  /**
   * Around the navigators of an army and then the walk of `steerings`: the work ahead starts with it.
   */
  class SteeringAheadStage
  {
  public:
    SteeringAheadStage(const CTaskStage* steerings, Sim* sim);
    /**
     * Between the navigators and the walk: finishes the work ahead, with what the navigators changed.
     */
    void Ready();
    ~SteeringAheadStage();
    SteeringAheadStage(const SteeringAheadStage&) = delete;
    SteeringAheadStage& operator=(const SteeringAheadStage&) = delete;

  private:
    const CTaskStage* mStage;
    std::uint64_t mLooksBefore;
  };

  namespace steering_ahead
  {
    /**
     * Where the sim thread is (only it reads and writes this).
     */
    enum class EPhase : std::uint8_t
    {
      None,
      Navigators, // workers may be at work on the army's turns
      Walk        // the turns come, with work done ahead
    };
    inline constinit EPhase gPhase = EPhase::None;
    inline constinit std::uint64_t gLooks = 0; // looks for collisions since the start, done ahead or not

    void Changes(const CAiSteeringImpl& steering, bool wait);
    void WaypointsSet(CAiSteeringImpl& steering);
    void Abandon() noexcept;
    void TurnBegins(const CAiSteeringImpl& steering) noexcept;
    void TurnEnds(const CAiSteeringImpl& steering) noexcept;
    void RecordChanged(const Unit& unit) noexcept;
    [[nodiscard]] bool
    TakePath(CAiSteeringImpl& steering, int pathMode, const moho::math::Vector3f& destination, bool continues);
    [[nodiscard]] bool TakeLook(CAiSteeringImpl& steering);
  } // namespace steering_ahead

  /**
   * The path or the collision record of `steering` is about to change: no worker reads them any more.
   */
  inline void STEER_BeforeChange(
    const CAiSteeringImpl& steering
  )
  {
    if (steering_ahead::gPhase == steering_ahead::EPhase::Navigators) [[unlikely]] {
      steering_ahead::Changes(steering, true);
    }
  }

  /**
   * `steering` is about to get another waypoint or speed: fields that workers read with `SIM_SharedRead`.
   */
  inline void STEER_NoteWaypoint(
    const CAiSteeringImpl& steering
  )
  {
    if (steering_ahead::gPhase == steering_ahead::EPhase::Navigators) [[unlikely]] {
      steering_ahead::Changes(steering, false);
    }
  }

  /**
   * `steering` has its new waypoints and speed.
   */
  inline void STEER_WaypointsSet(
    CAiSteeringImpl& steering
  )
  {
    if (steering_ahead::gPhase == steering_ahead::EPhase::Navigators) [[unlikely]] {
      steering_ahead::WaypointsSet(steering);
    }
  }

  /**
   * Something else that the work ahead has read is about to change (a unit's footprint, the units of a grid cell) or to
   * go: none of it counts. Nor do the answers for the navigators.
   */
  inline void STEER_BeforeOther() noexcept
  {
    NAV_AheadEnd();
    if (steering_ahead::gPhase != steering_ahead::EPhase::None) [[unlikely]] {
      steering_ahead::Abandon();
    }
  }

  /**
   * The collision record of `unit` has changed or is about to.
   */
  inline void STEER_NoteRecord(
    const Unit& unit
  ) noexcept
  {
    if (steering_ahead::gPhase != steering_ahead::EPhase::None) [[unlikely]] {
      steering_ahead::RecordChanged(unit);
    }
  }
#else
  class SteeringAheadStage
  {
  public:
    SteeringAheadStage(
      const CTaskStage*,
      Sim*
    ) noexcept
    {}
    void Ready() noexcept {}
  };

  inline void STEER_BeforeChange(
    const CAiSteeringImpl&
  ) noexcept
  {}

  inline void STEER_NoteWaypoint(
    const CAiSteeringImpl&
  ) noexcept
  {}

  inline void STEER_WaypointsSet(
    CAiSteeringImpl&
  ) noexcept
  {}

  inline void STEER_BeforeOther() noexcept {}

  inline void STEER_NoteRecord(
    const Unit&
  ) noexcept
  {}

  inline void STEER_ReportAhead() noexcept {}
#endif
} // namespace moho
