// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiTarget.h"

#include <utility>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <typeinfo>

#include "moho/command/SSTITarget.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/entity/EntityDb.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/EImpactTypeTypeInfo.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/Reflection.h"
#include "platform/NumberText.h"

using namespace moho;

namespace
{
  constexpr std::uint32_t kMissingTargetEntityId = 0xF0000000u;

  /**
   * `CAiTarget::DecodeFromSSTITarget` resolves an id with `std::map<EntId, Entity*>::find` over `EntityDB::mAllUnits`,
   * collapsing a miss onto the head node -- which is exactly `EntityDB::FindEntityById`.
   */
  [[nodiscard]] Entity* FindEntityById(
    EntityDB* entityDb,
    const EntId entityId
  )
  {
    return entityDb != nullptr ? entityDb->FindEntityById(static_cast<std::uint32_t>(entityId)) : nullptr;
  }

  [[nodiscard]] const char* ToAiTargetTypeLexical(
    const EAiTargetType targetType
  ) noexcept
  {
    switch (targetType) {
    case EAiTargetType::AITARGET_Entity:
      return "Entity";
    case EAiTargetType::AITARGET_Ground:
      return "Ground";
    default:
      return "None";
    }
  }

  [[nodiscard]] EAiTargetType ParseAiTargetTypeLexical(
    const char* const lexical
  ) noexcept
  {
    if (!lexical) {
      return EAiTargetType::AITARGET_None;
    }

    if (std::strcmp(lexical, "Entity") == 0 || std::strcmp(lexical, "AITARGET_Entity") == 0) {
      return EAiTargetType::AITARGET_Entity;
    }
    if (std::strcmp(lexical, "Ground") == 0 || std::strcmp(lexical, "AITARGET_Ground") == 0) {
      return EAiTargetType::AITARGET_Ground;
    }
    return EAiTargetType::AITARGET_None;
  }

  [[nodiscard]] const moho::math::Vector3f& InvalidTargetVector() noexcept
  {
    static bool initialized = false;
    static moho::math::Vector3f invalid{};
    if (!initialized) {
      invalid = moho::math::Vector3f::NaN();
      initialized = true;
    }
    return invalid;
  }
} // namespace

scfa::RType* CAiTarget::sType = nullptr;

/**
 * Copy-constructs target payload/link state from another target object.
 */
CAiTarget::CAiTarget(
  const CAiTarget& source
)
{
  CopyFromLinkedTarget(source);
}

/**
 * Assigns payload/link state from another target object.
 */
CAiTarget& CAiTarget::operator=(
  const CAiTarget& source
)
{
  if (this == &source) {
    return *this;
  }

  CopyFromLinkedTarget(source);
  return *this;
}

/**
 * Unlinks this target node from its current entity weak-link chain.
 */
CAiTarget::~CAiTarget()
{
  UnlinkEntityTargetRef();
}

/**
 * Core link/payload copier used by copy-ctor and assignment.
 */
void CAiTarget::CopyFromLinkedTarget(
  const CAiTarget& source
)
{
  targetType = source.targetType;
  // `WeakPtr::operator=`: nothing when both name one chain, else unlink and
  // relink.
  targetEntity = source.targetEntity;
  position = source.position;
  targetPoint = source.targetPoint;
  targetIsMobile = source.targetIsMobile;
}

/**
 * Unlinks this target from owner weak-link slot chain.
 */
void CAiTarget::UnlinkEntityTargetRef()
{
  targetEntity.UnlinkFromOwnerChain();
}

/**
 * Rebinds this target to `entity`, then recomputes mobility/target-point data.
 */
CAiTarget* CAiTarget::UpdateTarget(
  Entity* const entity
)
{
  targetType = EAiTargetType::AITARGET_Entity;
  targetEntity.ResetFromObject(entity);
  targetPoint = -1;
  targetIsMobile = false;

  if (entity) {
    UpdateTargetIsMobile(entity->SimulationRef);
  }

  PickTargetPoint();
  return this;
}

/**
 * Accepts one Lua target payload and maps it to entity/ground/none target
 * lanes; non-entity payloads must be one `{x,y,z}` table.
 */
CAiTarget* CAiTarget::SetTarget(
  LuaPlus::LuaState* const state,
  const char* const contextName,
  const LuaPlus::LuaStackObject targetObject
)
{
  lua_State* const rawState = targetObject.m_state != nullptr ? targetObject.m_state->m_state : nullptr;
  const int targetLuaType = rawState != nullptr ? lua_type(rawState, targetObject.m_stackIndex) : LUA_TNIL;

  if (targetLuaType != LUA_TNIL) {
    const LuaPlus::LuaObject objectValue(targetObject);
    if (Entity* const entity = moho::SCR_FromLuaNoError_Entity(objectValue); entity != nullptr) {
      (void)UpdateTarget(entity);
      return this;
    }

    if (targetLuaType != LUA_TTABLE || lua_getn(rawState, targetObject.m_stackIndex) != 3) {
      const char* const typeName = objectValue.TypeName();
      LuaPlus::LuaState::Error(
        state,
        "Illegal target set in %s; expected an entity or a Vec3 but got a %s",
        contextName,
        typeName != nullptr ? typeName : "<null>"
      );
    }

    lua_rawgeti(rawState, targetObject.m_stackIndex, 3);
    const LuaPlus::LuaStackObject zComponent(targetObject.m_state, lua_gettop(rawState));
    lua_rawgeti(rawState, targetObject.m_stackIndex, 2);
    const LuaPlus::LuaStackObject yComponent(targetObject.m_state, lua_gettop(rawState));
    lua_rawgeti(rawState, targetObject.m_stackIndex, 1);
    const LuaPlus::LuaStackObject xComponent(targetObject.m_state, lua_gettop(rawState));

    targetType = EAiTargetType::AITARGET_Ground;
    position.x = static_cast<float>(xComponent.ToNumber());
    position.y = static_cast<float>(yComponent.ToNumber());
    position.z = static_cast<float>(zComponent.ToNumber());
  } else {
    targetType = EAiTargetType::AITARGET_None;
  }

  targetEntity.ClearLinkState();
  targetIsMobile = false;
  targetPoint = -1;
  return this;
}

/**
 * Parses one Lua target table; reads either `"EntityId"` for entity targets
 * or `"Position"` for ground targets.
 */
CAiTarget* CAiTarget::GetLuaTarget(
  Sim* const sim,
  const LuaPlus::LuaObject& object
)
{
  const LuaPlus::LuaObject typeObject = object.GetByName("Type");
  const char* const typeLexical = typeObject.GetString();
  if (_stricmp(typeLexical, "entity") == 0) {
    const LuaPlus::LuaObject entityIdObject = object.GetByName("EntityId");
    const EntId entityId = static_cast<EntId>(platform::ReadInt(entityIdObject.GetString()));
    Entity* const entity = FindEntityById(sim ? sim->mEntityDB : nullptr, entityId);
    (void)UpdateTarget(entity);
    return this;
  }

  const LuaPlus::LuaObject positionObject = object.GetByName("Position");
  const moho::math::Vector3f targetPosition = SCR_FromLuaCopy<moho::math::Vector3f>(positionObject);
  targetType = EAiTargetType::AITARGET_Ground;
  position = targetPosition;
  targetEntity.ClearLinkState();
  targetPoint = -1;
  targetIsMobile = false;
  return this;
}

/**
 * Reports whether this target currently resolves to a valid alive target
 * payload (entity or ground target).
 */
bool CAiTarget::HasTarget() const
{
  switch (targetType) {
  case EAiTargetType::AITARGET_None:
    return false;

  case EAiTargetType::AITARGET_Entity: {
    Entity* const entity = targetEntity.GetObjectPtr();
    if (entity == nullptr) {
      return false;
    }

    if (Unit* const unit = entity->IsUnit(); unit != nullptr) {
      return !unit->IsDead();
    }

    if (ReconBlip* const reconBlip = entity->IsReconBlip(); reconBlip != nullptr) {
      return reconBlip->mVarDat.mIsDead == 0u;
    }

    return true;
  }

  case EAiTargetType::AITARGET_Ground:
    return true;
  }

  return false;
}

/**
 * Returns true when this target and `other` both resolve to the same
 * non-sentinel entity target lane.
 */
bool CAiTarget::HasSameTargetEntity(
  const CAiTarget& other
) const
{
  Entity* const thisEntity = targetEntity.GetObjectPtr();
  if (thisEntity == nullptr) {
    return false;
  }

  if (!other.targetEntity.HasValue()) {
    return false;
  }

  return other.targetEntity.GetObjectPtr() == thisEntity;
}

/**
 * Returns `targetIsMobile` when the raw weak target-entity lane resolves to an object, false otherwise. Caller:
 * `Projectile::Projectile` launch ctor (bomb-drop prediction gate).
 */
bool CAiTarget::IsMobile() const
{
  return targetEntity.GetObjectPtr() != nullptr && targetIsMobile;
}

/**
 * Returns true when this target has a non-sentinel weak-owner slot and either
 * no resolved entity or a resolved dead entity.
 */
bool CAiTarget::NoTarget() const
{
  if (!targetEntity.HasValue()) {
    return false;
  }

  Entity* const entity = GetEntity();
  return entity == nullptr || entity->mVarDat.mIsDead != 0u;
}

/**
 * Returns whether this target currently resolves to a live entity in
 * `LAYER_Air`.
 */
bool moho::CAiTargetEntityIsAirLayer(
  const CAiTarget& target
) noexcept
{
  Entity* const entity = target.GetEntity();
  return entity != nullptr && entity->mVarDat.mLayerMask == LAYER_Air;
}

/**
 * Resolves one weapon-target world position from this target payload and
 * either uses exact live position lanes or selected target-point lanes.
 */
moho::math::Vector3f CAiTarget::GetTargetPosGun(
  const bool useActualPos
)
{
  if (targetType == EAiTargetType::AITARGET_Ground) {
    return position;
  }

  if (targetType != EAiTargetType::AITARGET_Entity) {
    return InvalidTargetVector();
  }

  Entity* const entity = targetEntity.GetObjectPtr();
  if (!entity) {
    return InvalidTargetVector();
  }

  if (Unit* const unit = entity->IsUnit(); unit != nullptr) {
    if (useActualPos) {
      return unit->GetPosition();
    }
    return unit->GetTargetPoint(targetPoint);
  }

  if (ReconBlip* const reconBlip = entity->IsReconBlip(); reconBlip != nullptr) {
    if (useActualPos) {
      return reconBlip->GetCurrentPosition();
    }
    return reconBlip->GetTargetPoint(targetPoint);
  }

  return entity->GetBoneWorldTransform(-1).pos_;
}

/**
 * Tests this target's entity against the simulation map bounds; false when the weak target link no longer resolves.
 */
bool CAiTarget::IsInBounds(
  const bool wholeMap,
  const float border
) const
{
  const Entity* const entity = targetEntity.GetObjectPtr();
  if (entity == nullptr) {
    return false;
  }

  return entity->IsInBounds(wholeMap, border);
}

/**
 * Returns the current entity target. When the target resolves to a recon blip,
 * it returns that blip's source unit entity when available.
 */
Entity* CAiTarget::GetEntity() const
{
  Entity* const entity = targetEntity.GetObjectPtr();
  if (entity == nullptr) {
    return nullptr;
  }

  if (ReconBlip* const reconBlip = entity->IsReconBlip(); reconBlip != nullptr) {
    if (Unit* const sourceUnit = reconBlip->GetSourceUnit(); sourceUnit != nullptr) {
      return static_cast<Entity*>(sourceUnit);
    }
    return nullptr;
  }

  return entity;
}

/**
 * Confirms one impact lane against this target: - entity targets only accept projectile-or-later impacts against either
 * the exact target entity or the impact entity's attached parent.
 */
bool CAiTarget::ImpactDidHitEntity(
  Entity* const entity,
  const EImpactType impactType
)
{
  if (targetType == EAiTargetType::AITARGET_Entity) {
    if (entity == nullptr || impactType < EImpactType::IMPACT_Projectile) {
      return false;
    }

    if (entity != GetEntity()) {
      const Entity* const attachedParent = entity->mAttachInfo.GetAttachTargetEntity();
      if (attachedParent != GetEntity()) {
        return false;
      }
    }

    return true;
  }

  if (targetType != EAiTargetType::AITARGET_Ground) {
    return true;
  }

  const std::int32_t impactOrdinal = std::to_underlying(impactType);
  return entity == nullptr && static_cast<std::uint32_t>(impactOrdinal - 1) <= 3u;
}

/**
 * Refreshes `targetIsMobile` by checking the target entity category bitset.
 */
void CAiTarget::UpdateTargetIsMobile(
  Sim* const sim
)
{
  Entity* const entity = targetEntity.GetObjectPtr();
  if (!entity || !entity->BluePrint) {
    return;
  }

  // The MOBILE set is looked up and bit-tested with no further guards; an index
  // outside the set's words stores false.
  const EntityCategorySet* const mobileRange = sim->mRules->GetEntityCategory("MOBILE");
  targetIsMobile = mobileRange->ContainsBit(entity->BluePrint->mBlueprintOrdinal);
}

/**
 * Selects a target-point index for unit/recon-blip entity targets.
 */
void CAiTarget::PickTargetPoint()
{
  Entity* const entity = targetEntity.GetObjectPtr();
  if (!entity) {
    return;
  }

  if (Unit* const unit = entity->IsUnit()) {
    unit->PickTargetPoint(targetPoint);
    return;
  }

  auto* const blip = entity->IsReconBlip();
  if (!blip) {
    return;
  }

  if (Unit* const sourceUnit = blip->GetSourceUnit()) {
    sourceUnit->PickTargetPoint(targetPoint);
    return;
  }

  targetPoint = -1;
}

/**
 * Decodes command-network `SSTITarget` payload into this runtime target object.
 */
CAiTarget* CAiTarget::DecodeFromSSTITarget(
  const SSTITarget& source,
  Sim* const sim
)
{
  targetEntity.ClearLinkState();
  targetIsMobile = false;

  switch (source.mType) {
  case EAiTargetType::AITARGET_Entity: {
    CAiTarget updated{};
    Entity* const entity = FindEntityById(sim ? sim->mEntityDB : nullptr, static_cast<EntId>(source.mEntityId));
    updated.UpdateTarget(entity);
    *this = updated;
    break;
  }
  case EAiTargetType::AITARGET_Ground: {
    CAiTarget updated{};
    updated.targetType = EAiTargetType::AITARGET_Ground;
    updated.position = source.mPos;
    updated.targetPoint = -1;
    updated.targetIsMobile = false;
    *this = updated;
    break;
  }
  default: {
    CAiTarget updated{};
    updated.targetType = EAiTargetType::AITARGET_None;
    updated.targetPoint = -1;
    updated.targetIsMobile = false;
    *this = updated;
    break;
  }
  }

  UpdateTargetIsMobile(sim);
  return this;
}

/**
 * Encodes this runtime target object into command-network `SSTITarget` payload.
 */
void CAiTarget::EncodeToSSTITarget(
  SSTITarget& out
) const
{
  if (targetType == EAiTargetType::AITARGET_Entity) {
    out.mType = EAiTargetType::AITARGET_Entity;
    if (targetEntity.HasValue()) {
      const Entity* const entity = targetEntity.GetObjectPtr();
      out.mEntityId = entity ? static_cast<std::uint32_t>(entity->id_) : kMissingTargetEntityId;
    } else {
      out.mEntityId = kMissingTargetEntityId;
    }
    out.mPos = moho::math::Vector3f::Zero();
    return;
  }

  if (targetType == EAiTargetType::AITARGET_Ground) {
    out.mType = EAiTargetType::AITARGET_Ground;
    out.mEntityId = kMissingTargetEntityId;
    out.mPos = position;
    return;
  }

  out.mType = EAiTargetType::AITARGET_None;
  out.mEntityId = kMissingTargetEntityId;
  out.mPos = moho::math::Vector3f::Zero();
}

/**
 * Serializes one AI target payload into Lua table form.
 */
void moho::SCR_ToLua_CAiTarget(
  LuaPlus::LuaObject& outObject,
  LuaPlus::LuaState* const state,
  const CAiTarget& target
)
{
  outObject.AssignNewTable(state, 2, 0);
  outObject.SetString("Type", ToAiTargetTypeLexical(target.targetType));

  if (target.targetType == EAiTargetType::AITARGET_Entity) {
    if (Entity* const entity = target.targetEntity.GetObjectPtr(); entity != nullptr) {
      outObject.SetObject("Entity", entity->mLuaObj);
    }
    return;
  }

  if (target.targetType == EAiTargetType::AITARGET_Ground) {
    const LuaPlus::LuaObject positionObject = SCR_ToLua<moho::math::Vector3<float>>(state, target.position);
    outObject.SetObject("Position", positionObject);
  }
}

/**
 * Parses one Lua target table (`Type` + payload fields) into `outTarget`.
 */
void moho::SCR_FromLuaCopy_CAiTarget(
  CAiTarget& outTarget,
  const LuaPlus::LuaObject& object
)
{
  const LuaPlus::LuaObject typeObject = object.GetByName("Type");
  const EAiTargetType parsedType = ParseAiTargetTypeLexical(typeObject.GetString());

  if (parsedType == EAiTargetType::AITARGET_Entity) {
    const LuaPlus::LuaObject entityObject = object.GetByName("Entity");
    Entity* const entity = SCR_FromLua_Entity(entityObject, object.GetActiveState());
    outTarget.UpdateTarget(entity);
    return;
  }

  if (parsedType == EAiTargetType::AITARGET_Ground) {
    const LuaPlus::LuaObject positionObject = object.GetByName("Position");
    outTarget.targetType = EAiTargetType::AITARGET_Ground;
    outTarget.targetEntity.ClearLinkState();
    outTarget.position = SCR_FromLuaCopy<moho::math::Vector3<float>>(positionObject);
    outTarget.targetPoint = -1;
    outTarget.targetIsMobile = false;
    return;
  }

  outTarget.targetType = EAiTargetType::AITARGET_None;
  outTarget.targetEntity.ClearLinkState();
  outTarget.targetPoint = -1;
  outTarget.targetIsMobile = false;
}

namespace moho
{
  /**
   * Deserializes reflected CAiTarget payload fields in fixed binary order.
   */
  void CAiTarget::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<EAiTargetType>(), &targetType, nullOwner);
    archive->Read(scfa::RTypeOf<WeakPtr<Entity>>(), &targetEntity, nullOwner);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &position, nullOwner);
    archive->ReadInt(&targetPoint);
    archive->ReadBool(&targetIsMobile);
  }

  /**
   * Serializes reflected CAiTarget payload fields in fixed binary order.
   */
  void CAiTarget::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Write(scfa::RTypeOf<EAiTargetType>(), &targetType, nullOwner);
    archive->Write(scfa::RTypeOf<WeakPtr<Entity>>(), &targetEntity, nullOwner);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &position, nullOwner);
    archive->WriteInt(targetPoint);
    archive->WriteBool(targetIsMobile);
  }
} // namespace moho

namespace moho
{
  struct CAiTargetSerializer : scfa::SerSaveLoadHelper<CAiTarget>
  {};
} // namespace moho

namespace
{
  moho::CAiTargetSerializer gCAiTargetSerializer;
} // namespace
