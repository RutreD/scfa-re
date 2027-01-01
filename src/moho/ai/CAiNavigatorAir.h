// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/ai/CAiNavigatorImpl.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/SOCellPos.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class CAiNavigatorAir : public CAiNavigatorImpl
  {
  public:
    CAiNavigatorAir();

    explicit CAiNavigatorAir(Unit* unit);

    ~CAiNavigatorAir() override;

    /**
     * Builds a new `CAiNavigatorAir` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads base navigator state, destination weak link, current target, goal
     * position, and formation-tracking flag.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves base navigator state, destination weak link, current target, goal
     * position, and formation-tracking flag.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    void SetGoal(const SAiNavigatorGoal& goal) override;

    void SetDestUnit(Entity* destinationEntity) override;

    void AbortMove() override;

    void SetSpeedThroughGoal(bool enabled) override;

    [[nodiscard]]
    moho::math::Vector3f GetCurrentTargetPos() const override;

    [[nodiscard]]
    moho::math::Vector3f GetGoalPos() const override;

    [[nodiscard]]
    bool HasGoodPath() const override;

    [[nodiscard]]
    bool FollowingLeader() const override;

    /**
     * What `FollowingLeader` answers for a unit in a formation that `leader` leads.
     */
    [[nodiscard]]
    static bool FollowsLeader(const Unit& unit, const Unit* leader) noexcept;

    void IgnoreFormation(bool ignore) override;

    [[nodiscard]]
    bool IsIgnoringFormation() const override;

    [[nodiscard]]
    bool AtGoal() const override;

    [[nodiscard]]
    bool CanPathTo(moho::math::Vector3f* outTargetPos, const SAiNavigatorGoal& goal) const override;

    int Execute() override;

  private:
    /**
     * Chooses the goal rectangle's perimeter cell nearest the unit (the
     * rectangle's only cell for a single-cell goal).
     */
    [[nodiscard]]
    SOCellPos BuildGoalCell(const SAiNavigatorGoal& goal) const;

    /**
     * Sends `mCurrentTargetPos` to unit motion with layer fallback logic.
     */
    void ApplyCurrentTargetToMotion();

    /**
     * Retargets motion at the destination entity, or aborts the move when that
     * entity is gone.
     */
    void UpdateCurrentTargetFromDestinationEntity();

    /**
     * Updates leader-follow target when formation-tracking is active.
     */
    void UpdateCurrentTargetFromFormation();

  public:
    static scfa::RType* sType;

    /**
     * What this navigator is chasing, if anything. Reflected as
     * `WeakPtr<Entity>` by both serializers - an attack order on something seen
     * only on radar puts a `ReconBlip` in here, not a `Unit`.
     */
    WeakPtr<Entity> mDestinationEntity;
    moho::math::Vector3f mCurrentTargetPos;
    moho::math::Vector3f mGoalPos;
    std::uint8_t mTrackFormationTarget;
  };
} // namespace moho
