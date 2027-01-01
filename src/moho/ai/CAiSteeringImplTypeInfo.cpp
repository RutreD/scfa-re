// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiSteeringImplTypeInfo.h"
#include "scfa/core/reflection/Reflection.h"

#include <cstdlib>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiSteeringImpl.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiSteeringImplTypeInfo* AcquireCAiSteeringImplTypeInfo()
  {
    static CAiSteeringImplTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Allocates one `CAiSteeringImpl`, runs constructor initialization, and
   * returns a typed reflection reference.
   */
  [[nodiscard]] scfa::RRef CreateAiSteeringImplRefOwned()
  {
    return scfa::MakeTypedRef(new CAiSteeringImpl(), scfa::CachedLookup<CAiSteeringImpl>(CAiSteeringImpl::sType));
  }

  void DeleteAiSteeringImplOwned(
    void* object
  )
  {
    delete static_cast<CAiSteeringImpl*>(object);
  }

  void DestroyAiSteeringImplInPlace(
    void* object
  )
  {
    auto* const steering = static_cast<CAiSteeringImpl*>(object);
    if (steering) {
      steering->~CAiSteeringImpl();
    }
  }

  /**
   * Assigns all lifecycle callback slots (`NewRef`, `CtrRef`, `Delete`,
   * `Destruct`) on one `CAiSteeringImplTypeInfo` descriptor.
   */
  [[nodiscard]] CAiSteeringImplTypeInfo* AssignCAiSteeringImplLifecycleCallbacks(
    CAiSteeringImplTypeInfo* const typeInfo
  ) noexcept
  {
    typeInfo->newRefFunc_ = &CreateAiSteeringImplRefOwned;
    typeInfo->ctorRefFunc_ = &CAiSteeringImplTypeInfo::CtrRef;
    typeInfo->deleteFunc_ = &DeleteAiSteeringImplOwned;
    typeInfo->dtrFunc_ = &DestroyAiSteeringImplInPlace;
    return typeInfo;
  }

  struct CAiSteeringImplTypeInfoBootstrap
  {
    CAiSteeringImplTypeInfoBootstrap()
    {
      (void)moho::register_CAiSteeringImplTypeInfo();
    }
  };

  [[maybe_unused]] CAiSteeringImplTypeInfoBootstrap gCAiSteeringImplTypeInfoBootstrap;
} // namespace

CAiSteeringImplTypeInfo::~CAiSteeringImplTypeInfo() = default;

/**
 * Preregisters `CAiSteeringImpl` RTTI so lookup resolves to this type helper.
 */
CAiSteeringImplTypeInfo::CAiSteeringImplTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CAiSteeringImpl), this);
}

const char* CAiSteeringImplTypeInfo::GetName() const
{
  return "CAiSteeringImpl";
}

void CAiSteeringImplTypeInfo::AddBase_IAiSteering(
  scfa::RType* const typeInfo
)
{
  scfa::AddBaseIfPresent(typeInfo, scfa::RTypeOf<IAiSteering>(), 0);
}

/**
 * CTask is the second base, after IAiSteering.
 */
void CAiSteeringImplTypeInfo::AddBase_CTask(
  scfa::RType* const typeInfo
)
{
  scfa::AddBaseIfPresent(typeInfo, scfa::RTypeOf<CTask>(), scfa::BaseSubobjectOffset<CAiSteeringImpl, CTask>());
}

void CAiSteeringImplTypeInfo::Init()
{
  size_ = sizeof(CAiSteeringImpl);
  (void)AssignCAiSteeringImplLifecycleCallbacks(this);
  scfa::RType::Init();
  AddBase_IAiSteering(this);
  AddBase_CTask(this);
  Finish();
}

/**
 * Placement-constructs one `CAiSteeringImpl` in caller storage and returns a
 * typed reflection reference.
 */
scfa::RRef CAiSteeringImplTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const steering = scfa::ConstructInStorage<CAiSteeringImpl>(objectStorage);
  return scfa::MakeTypedRef(steering, scfa::CachedLookup<CAiSteeringImpl>(CAiSteeringImpl::sType));
}

/**
 * Constructs startup-owned `CAiSteeringImplTypeInfo` storage and installs
 * process-exit cleanup.
 */
void moho::register_CAiSteeringImplTypeInfo()
{
  CAiSteeringImplTypeInfo* const typeInfo = AcquireCAiSteeringImplTypeInfo();
  CAiSteeringImpl::sType = typeInfo;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAiSteeringImplTypeInfo_8b6b3f,
  moho::register_CAiSteeringImplTypeInfo
)
