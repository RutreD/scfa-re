// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitLoadUnitsTypeInfo.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitLoadUnits.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{

  struct CachedDerivedTypeEntry
  {
    const std::type_info* typeInfo;
    scfa::RType* rType;
  };

  thread_local std::array<CachedDerivedTypeEntry, 3> gDerivedTypeCache{};

  [[nodiscard]] scfa::RType* LookupCachedDerivedType(
    const std::type_info& dynamicTypeInfo
  )
  {
    for (std::size_t index = 0; index < gDerivedTypeCache.size(); ++index) {
      const CachedDerivedTypeEntry& entry = gDerivedTypeCache[index];
      if (entry.typeInfo == nullptr || entry.rType == nullptr) {
        continue;
      }

      if (entry.typeInfo == &dynamicTypeInfo || (*entry.typeInfo == dynamicTypeInfo)) {
        scfa::RType* const cachedType = entry.rType;
        for (std::size_t shift = index; shift > 0; --shift) {
          gDerivedTypeCache[shift] = gDerivedTypeCache[shift - 1];
        }
        gDerivedTypeCache[0] = CachedDerivedTypeEntry{&dynamicTypeInfo, cachedType};
        return cachedType;
      }
    }

    scfa::RType* const resolvedType = scfa::LookupRType(dynamicTypeInfo);
    for (std::size_t shift = gDerivedTypeCache.size() - 1; shift > 0; --shift) {
      gDerivedTypeCache[shift] = gDerivedTypeCache[shift - 1];
    }
    gDerivedTypeCache[0] = CachedDerivedTypeEntry{&dynamicTypeInfo, resolvedType};
    return resolvedType;
  }
} // namespace

namespace moho
{
  /**
   * Chains `scfa::RType()` and preregisters the `CUnitLoadUnits` descriptor.
   */
  CUnitLoadUnitsTypeInfo::CUnitLoadUnitsTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitLoadUnits), this);
  }

  /**
   * Constructs the static descriptor in place on first call and returns it.
   */
  scfa::RType* preregister_CUnitLoadUnitsTypeInfo()
  {
    static moho::CUnitLoadUnitsTypeInfo sInstance;
    return &sInstance;
  }

  CUnitLoadUnitsTypeInfo::~CUnitLoadUnitsTypeInfo() = default;

  const char* CUnitLoadUnitsTypeInfo::GetName() const
  {
    return "CUnitLoadUnits";
  }

  void CUnitLoadUnitsTypeInfo::Init()
  {
    size_ = sizeof(CUnitLoadUnits);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitLoadUnitsTypeInfo::NewRef,
      &CUnitLoadUnitsTypeInfo::CtrRef,
      &CUnitLoadUnitsTypeInfo::Delete,
      &CUnitLoadUnitsTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitLoadUnitsTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitLoadUnitsTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitLoadUnits>();
  }

  scfa::RRef CUnitLoadUnitsTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitLoadUnits>(objectStorage);

    scfa::RRef out{};
    (void)scfa::RRef_CUnitLoadUnits(&out, task);
    return out;
  }

  void CUnitLoadUnitsTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitLoadUnits*>(objectStorage);
  }

  void CUnitLoadUnitsTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    static_cast<CUnitLoadUnits*>(objectStorage)->~CUnitLoadUnits();
  }
} // namespace moho

namespace scfa
{
  scfa::RRef* RRef_CUnitLoadUnits(
    scfa::RRef* const outRef,
    moho::CUnitLoadUnits* const value
  )
  {
    if (!outRef) {
      return nullptr;
    }

    scfa::RType* const staticType = scfa::RTypeOf<moho::CUnitLoadUnits>();
    outRef->mType = staticType;
    outRef->mObj = value;

    if (value == nullptr) {
      return outRef;
    }

    const std::type_info& dynamicTypeInfo = typeid(*value);
    if (dynamicTypeInfo == typeid(moho::CUnitLoadUnits)) {
      return outRef;
    }

    scfa::RType* const dynamicType = LookupCachedDerivedType(dynamicTypeInfo);
    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType != nullptr && dynamicType->IsDerivedFrom(staticType, &baseOffset);
    SCFA_ASSERT(isDerived);

    outRef->mType = dynamicType;
    outRef->mObj = scfa::CompleteObject(value, baseOffset);
    return outRef;
  }

} // namespace scfa

// Phase-1 pre-registration: run this descriptor registration ahead of every
// consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitLoadUnitsTypeInfo_624e90,
  moho::preregister_CUnitLoadUnitsTypeInfo
)
