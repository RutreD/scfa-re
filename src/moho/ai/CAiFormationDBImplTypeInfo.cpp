// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiFormationDBImplTypeInfo.h"

#include <cstdint>
#include <cstdlib>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/IAiFormationDB.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/misc/Stats.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiFormationDBImplTypeInfo* AcquireCAiFormationDBImplTypeInfo()
  {
    static CAiFormationDBImplTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCAiFormationDBImplRef(
    CAiFormationDBImpl* const object
  ) noexcept
  {
    scfa::RRef out{};
    out = scfa::MakeRRef<moho::CAiFormationDBImpl>(object);
    return out;
  }

} // namespace

/**
 * Preregisters `CAiFormationDBImpl` RTTI so lookup resolves to this type
 * helper.
 */
CAiFormationDBImplTypeInfo::CAiFormationDBImplTypeInfo()
{
  scfa::PreRegisterRType(typeid(CAiFormationDBImpl), this);
}

CAiFormationDBImplTypeInfo::~CAiFormationDBImplTypeInfo() = default;

const char* CAiFormationDBImplTypeInfo::GetName() const
{
  return "CAiFormationDBImpl";
}

/**
 * Registers `IAiFormationDB` as this type's reflected base at offset 0. The null guard on the looked-up type is ours.
 * Kept because a failed lookup would otherwise crash here.
 */
void CAiFormationDBImplTypeInfo::AddBase_IAiFormationDB(
  scfa::RType* const typeInfo
)
{
  static scfa::RType* sCachedIAiFormationDBType = nullptr;
  if (!sCachedIAiFormationDBType) {
    sCachedIAiFormationDBType = scfa::LookupRType(typeid(IAiFormationDB));
  }

  scfa::RType* const baseType = sCachedIAiFormationDBType;
  if (baseType == nullptr) {
    return;
  }

  scfa::AddReflectedBaseType(typeInfo, baseType);
}

void CAiFormationDBImplTypeInfo::Init()
{
  size_ = sizeof(CAiFormationDBImpl);
  (void)InitializeAllocationCallbacks(this);
  scfa::RType::Init();

  AddBase_IAiFormationDB(this);

  Finish();
}

/**
 * Wires `newRef/ctorRef/delete/dtr` callback lanes for
 * `CAiFormationDBImpl` reflection ownership.
 */
scfa::RType* CAiFormationDBImplTypeInfo::InitializeAllocationCallbacks(
  scfa::RType* const typeInfo
)
{
  typeInfo->newRefFunc_ = &CAiFormationDBImplTypeInfo::NewRef;
  typeInfo->ctorRefFunc_ = &CAiFormationDBImplTypeInfo::CtrRef;
  typeInfo->deleteFunc_ = &CAiFormationDBImplTypeInfo::Delete;
  typeInfo->dtrFunc_ = &CAiFormationDBImplTypeInfo::Destruct;
  return typeInfo;
}

/**
 * Allocates a reflected `CAiFormationDBImpl` (its constructor nulls `mSim` and
 * arms the inline `mFormInstances` storage) and returns it as a typed `scfa::RRef`.
 */
scfa::RRef CAiFormationDBImplTypeInfo::NewRef()
{
  return scfa::NewObjectRef<CAiFormationDBImpl>();
}

/**
 * Placement-constructs one `CAiFormationDBImpl` in caller storage and returns
 * a typed `scfa::RRef`.
 */
scfa::RRef CAiFormationDBImplTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const object = scfa::ConstructInStorage<CAiFormationDBImpl>(objectStorage);

  return MakeCAiFormationDBImplRef(object);
}

/**
 * Runs deleting-dtor behavior for one reflected `CAiFormationDBImpl`
 * storage lane.
 */
void CAiFormationDBImplTypeInfo::Delete(
  void* const objectStorage
)
{
  auto* const object = static_cast<CAiFormationDBImpl*>(objectStorage);
  if (!object) {
    return;
  }

  object->~CAiFormationDBImpl();
  ::operator delete(object);
}

/**
 * Runs in-place teardown for one reflected `CAiFormationDBImpl` storage lane
 * without freeing the backing allocation.
 */
void CAiFormationDBImplTypeInfo::Destruct(
  void* const objectStorage
)
{
  auto* const object = static_cast<CAiFormationDBImpl*>(objectStorage);
  if (!object) {
    return;
  }

  object->~CAiFormationDBImpl();
}

/**
 * Constructs startup-owned `CAiFormationDBImplTypeInfo` storage and installs
 * process-exit cleanup.
 */
void moho::register_CAiFormationDBImplTypeInfo()
{
  (void)AcquireCAiFormationDBImplTypeInfo();
}

namespace
{
  struct CAiFormationDBImplTypeInfoBootstrap
  {
    CAiFormationDBImplTypeInfoBootstrap()
    {
      moho::register_CAiFormationDBImplTypeInfo();
    }
  };

  [[maybe_unused]] CAiFormationDBImplTypeInfoBootstrap gCAiFormationDBImplTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAiFormationDBImplTypeInfo_700dc3,
  moho::register_CAiFormationDBImplTypeInfo
)
