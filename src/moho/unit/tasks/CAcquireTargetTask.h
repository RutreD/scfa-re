// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/entity/ECollisionBeamEvent.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/WeakObject.h"
#include "moho/projectile/EProjectileImpactEvent.h"
#include "moho/task/CTask.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"

namespace moho
{
  class CAcquireTargetTask :
    public CTask,
    public ManyToOneListener_EProjectileImpactEvent,
    public ManyToOneListener_ECollisionBeamEvent,
    public InstanceCounter<CAcquireTargetTask>
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    static scfa::RType* sType;
    static scfa::RType* sPointerType;

    /**
     * Lazily resolves and caches reflected RTTI for `CAcquireTargetTask*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Initializes the task, both listener lanes, and the weapon/attacker state
     * tracked by the acquire-target scheduler.
     */
    CAcquireTargetTask(UnitWeapon* weapon, CAiAttackerImpl* attacker);

    /**
     * Decrements acquire-target instance stats, clears both listener weak-link
     * chains, and runs base-task teardown.
     */
    ~CAcquireTargetTask() override;

    /**
     * Advances target acquisition for the bound weapon and attacker.
     */
    int Execute() override;

    /**
     * Dispatches listener action handling for projectile-impact callbacks:
     * retarget probe on action==1, reset/counter-clear on action==0/2.
     */
    int OnEvent(EProjectileImpactEvent event) override;

    /**
     * Dispatches listener action handling for collision-beam callbacks: retarget probe on event==1, reset/counter-clear
     * on event==0/2.
     */
    int OnEvent(ECollisionBeamEvent event) override;

  private:
    /**
     * Copies one linked `CAiTarget` payload from `sourceTarget` into `outTarget`, inserting the copied weak-entity node
     * at the owner-chain head when the source carries a live owner-link slot.
     */
    static CAiTarget* CopyLinkedTargetFromPointer(CAiTarget* outTarget, const CAiTarget* sourceTarget);

    /**
     * Resolves one desired target from the attacker's attached parent unit and returns it when this attacker can engage
     * and the weapon range test reports `TRS_Available`.
     */
    static Entity* ResolveAttachedParentDesiredTarget(CAiAttackerImpl* attacker, UnitWeapon* weapon);

    /**
     * Applies moving-target retarget heuristics, including aim-spot repick, cooldown tagging, and blacklist/reset
     * behavior after repeated stalled target probes.
     */
    void HandleRetargetProbeOnListenerTick();

  public:
    /**
     * Loads the reflected base task, weapon pointer, attacker pointer, owning
     * unit.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Saves the reflected base task, weapon pointer, attacker pointer, owning
     * unit.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef) const;

    /**
     * Evaluates whether the current command queue state should auto-initiate a
     * target-change action.
     */
    bool CheckAutoInitiate() const;

  public:
    UnitWeapon* mWeapon;
    CAiAttackerImpl* mAttacker;
    Unit* mUnit;
    std::int32_t mTargetCooldown;
    std::uint8_t mUpdateAttackerState;
  };
} // namespace moho
