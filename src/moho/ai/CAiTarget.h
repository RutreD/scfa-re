// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/EAiTargetType.h"
#include "moho/misc/WeakPtr.h"
#include "moho/math/Vector3.h"

namespace LuaPlus
{
  class LuaObject;
  class LuaStackObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class Entity;
  class Sim;
  struct SSTITarget;
  enum EImpactType : std::int32_t;

  class CAiTarget
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    CAiTarget() = default;

    /**
     * Copy-constructs target payload/link state from another target object.
     */
    CAiTarget(const CAiTarget& source);

    /**
     * Assigns payload/link state from another target object.
     */
    CAiTarget& operator=(const CAiTarget& source);

    /**
     * Unlinks this target node from its current entity weak-link chain.
     */
    ~CAiTarget();

    /**
     * Rebinds this target to `entity`, then recomputes mobility/target-point data.
     */
    CAiTarget* UpdateTarget(Entity* entity);

    /**
     * Parses one Lua stack target payload as entity or `{x,y,z}` table and
     * updates this target object, raising a Lua error on invalid payload type.
     */
    CAiTarget* SetTarget(LuaPlus::LuaState* state, const char* contextName, LuaPlus::LuaStackObject targetObject);

    /**
     * Parses one Lua target object (`Type` + payload fields) and updates this
     * target to entity or ground form.
     */
    CAiTarget* GetLuaTarget(Sim* sim, const LuaPlus::LuaObject& object);

    /**
     * Resolves one weapon-target world position from this target payload and
     * either uses exact live position lanes or selected target-point lanes.
     */
    [[nodiscard]] moho::math::Vector3f GetTargetPosGun(bool useActualPos);

    /**
     * Reports whether this target currently resolves to a valid alive target
     * payload (entity or ground target).
     */
    [[nodiscard]] bool HasTarget() const;

    /**
     * Returns whether both targets resolve to the same live target-entity lane.
     */
    [[nodiscard]] bool HasSameTargetEntity(const CAiTarget& other) const;

    /**
     * Returns `targetIsMobile` when the raw weak target-entity lane resolves to an object
     * (`targetEntity.GetObjectPtr()`, not `GetEntity()`), false otherwise.
     */
    [[nodiscard]] bool IsMobile() const;

    /**
     * Returns true when this target has a bound weak-entity lane but resolves
     * to either a missing entity or a dead entity.
     */
    [[nodiscard]] bool NoTarget() const;

    /**
     * Returns the current entity target; when target is a recon blip this
     * resolves to that blip's source unit entity.
     */
    [[nodiscard]] Entity* GetEntity() const;

    /**
     * Tests this target's entity against the simulation map bounds, the same test `Entity::IsInBounds` runs, and
     * answers false when the target does not resolve to a live entity.
     */
    [[nodiscard]] bool IsInBounds(bool wholeMap, float border) const;

    /**
     * Tests whether one impact event actually hit this target's entity/ground
     * payload, including one-level parent-attach fallback for entity targets.
     */
    [[nodiscard]] bool ImpactDidHitEntity(Entity* entity, EImpactType impactType);

    /**
     * Refreshes `targetIsMobile` by checking the target entity category bitset.
     */
    void UpdateTargetIsMobile(Sim* sim);

    /**
     * Selects a target-point index for unit/recon-blip entity targets.
     */
    void PickTargetPoint();

    /**
     * Decodes command-network `SSTITarget` payload into this runtime target object.
     */
    CAiTarget* DecodeFromSSTITarget(const SSTITarget& source, Sim* sim);

    /**
     * Encodes this runtime target object into command-network `SSTITarget` payload.
     */
    void EncodeToSSTITarget(SSTITarget& out) const;

  private:
    /**
     * Core link/payload copier used by copy-ctor and assignment.
     */
    void CopyFromLinkedTarget(const CAiTarget& source);

    /**
     * Unlinks this target from owner weak-link slot chain.
     */
    void UnlinkEntityTargetRef();

  public:
    static scfa::RType* sType;

    /**
     * `position` is left as it comes, as there; `targetPoint` is set by the
     * owners that need it.
     */
    EAiTargetType targetType = EAiTargetType::AITARGET_None;
    WeakPtr<Entity> targetEntity;
    moho::math::Vector3f position;
    std::int32_t targetPoint;
    bool targetIsMobile = false;
  };

  /**
   * Returns whether this target currently resolves to a live entity in
   * `LAYER_Air`.
   */
  [[nodiscard]] bool CAiTargetEntityIsAirLayer(const CAiTarget& target) noexcept;

  /**
   * Serializes one AI target payload into Lua table form.
   */
  void SCR_ToLua_CAiTarget(LuaPlus::LuaObject& outObject, LuaPlus::LuaState* state, const CAiTarget& target);

  /**
   * Parses one Lua target table (`Type` + payload fields) into `outTarget`.
   */
  void SCR_FromLuaCopy_CAiTarget(CAiTarget& outTarget, const LuaPlus::LuaObject& object);
} // namespace moho
