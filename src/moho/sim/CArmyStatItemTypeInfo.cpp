// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CArmyStatItemTypeInfo.h"

#include <cstdint>
#include <new>
#include <typeinfo>

#include "moho/misc/StatItem.h"
#include "moho/sim/CArmyStats.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  moho::CArmyStatItemTypeInfo gCArmyStatItemTypeInfo;

  [[nodiscard]] scfa::RRef MakeCArmyStatItemRef(
    moho::CArmyStatItem* const object
  )
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = moho::CArmyStatItem::StaticGetClass();
    return out;
  }
} // namespace

namespace moho
{
  CArmyStatItemTypeInfo::CArmyStatItemTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CArmyStatItem), this);
  }

  /**
   * Forces CArmyStatItem RTTI preregistration bootstrap and mirrors CRT
   * startup registration shape.
   */
  void register_CArmyStatItemTypeInfo()
  {
    (void)gCArmyStatItemTypeInfo;
  }

  CArmyStatItemTypeInfo::~CArmyStatItemTypeInfo() = default;

  const char* CArmyStatItemTypeInfo::GetName() const
  {
    return "CArmyStatItem";
  }

  void CArmyStatItemTypeInfo::Init()
  {
    size_ = sizeof(CArmyStatItem);
    (void)AssignLifecycleCallbacks(this);
    scfa::RType::Init();
    AddBase_StatItem(this);
    Finish();
  }

  scfa::RType* CArmyStatItemTypeInfo::AssignLifecycleCallbacks(
    scfa::RType* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &CArmyStatItemTypeInfo::NewRef;
    typeInfo->ctorRefFunc_ = &CArmyStatItemTypeInfo::CtrRef;
    typeInfo->deleteFunc_ = &CArmyStatItemTypeInfo::Delete;
    typeInfo->dtrFunc_ = &CArmyStatItemTypeInfo::Destruct;
    return typeInfo;
  }

  scfa::RRef CArmyStatItemTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CArmyStatItem>("Root");
  }

  scfa::RRef CArmyStatItemTypeInfo::CtrRef(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<CArmyStatItem*>(objectPtr);
    if (object) {
      new (object) CArmyStatItem("Root");
    }
    return MakeCArmyStatItemRef(object);
  }

  void CArmyStatItemTypeInfo::Delete(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<CArmyStatItem*>(objectPtr);
    delete object;
  }

  void CArmyStatItemTypeInfo::Destruct(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<CArmyStatItem*>(objectPtr);
    if (!object) {
      return;
    }

    object->~CArmyStatItem();
  }

  void CArmyStatItemTypeInfo::AddBase_StatItem(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<StatItem>(typeInfo);
  }
} // namespace moho

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CArmyStatItem*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CArmyStatItem(
    scfa::RRef* const outRef,
    moho::CArmyStatItem* const value
  )
  {
    if (!outRef) {
      return nullptr;
    }

    scfa::RType* const baseType = moho::CArmyStatItem::StaticGetClass();
    outRef->mType = baseType;
    outRef->mObj = value;
    if (!value) {
      return outRef;
    }

    scfa::RType* dynamicType = baseType;
    try {
      dynamicType = scfa::LookupRType(typeid(*value));
    } catch (...) {
      dynamicType = baseType;
    }

    if (!dynamicType || dynamicType == baseType) {
      return outRef;
    }

    std::int32_t baseOffset = 0;
    if (!dynamicType->IsDerivedFrom(baseType, &baseOffset)) {
      outRef->mType = dynamicType;
      outRef->mObj = value;
      return outRef;
    }

    outRef->mType = dynamicType;
    outRef->mObj = scfa::CompleteObject(value, baseOffset);
    return outRef;
  }

} // namespace scfa

namespace
{
  struct CArmyStatItemTypeInfoBootstrap
  {
    CArmyStatItemTypeInfoBootstrap()
    {
      moho::register_CArmyStatItemTypeInfo();
    }
  };

  CArmyStatItemTypeInfoBootstrap gCArmyStatItemTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CArmyStatItemTypeInfo_657ad0,
  moho::register_CArmyStatItemTypeInfo
)
