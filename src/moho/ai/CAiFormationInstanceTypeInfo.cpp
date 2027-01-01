// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiFormationInstanceTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiFormationInstance.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiFormationInstanceTypeInfo* AcquireCAiFormationInstanceTypeInfo()
  {
    static CAiFormationInstanceTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RRef MakeFormationInstanceRef(
    CAiFormationInstance* const object
  )
  {
    scfa::RRef out{};
    out = scfa::MakeRRef<moho::CAiFormationInstance>(object);
    return out;
  }

  /**
   * Registers `CFormationInstance` as one reflected base lane for
   * `CAiFormationInstance`.
   */
  void AddCFormationInstanceBaseToCAiFormationInstanceType(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<CFormationInstance>(typeInfo);
  }

} // namespace

/**
 * Initializes RTTI base lanes and preregisters `CAiFormationInstance`
 * reflection ownership.
 */
CAiFormationInstanceTypeInfo::CAiFormationInstanceTypeInfo()
{
  scfa::PreRegisterRType(typeid(CAiFormationInstance), this);
}

CAiFormationInstanceTypeInfo::~CAiFormationInstanceTypeInfo() = default;

const char* CAiFormationInstanceTypeInfo::GetName() const
{
  return "CAiFormationInstance";
}

void CAiFormationInstanceTypeInfo::Init()
{
  size_ = sizeof(CAiFormationInstance);
  (void)InitializeAllocationCallbacks(this);

  scfa::RType::Init();
  AddCFormationInstanceBaseToCAiFormationInstanceType(this);
  Finish();
}

/**
 * Wires `newRef/ctorRef/delete/dtr` callback lanes for
 * `CAiFormationInstance` reflection ownership.
 */
scfa::RType* CAiFormationInstanceTypeInfo::InitializeAllocationCallbacks(
  scfa::RType* const typeInfo
)
{
  typeInfo->newRefFunc_ = &CAiFormationInstanceTypeInfo::NewRef;
  typeInfo->ctorRefFunc_ = &CAiFormationInstanceTypeInfo::CtrRef;
  typeInfo->deleteFunc_ = &CAiFormationInstanceTypeInfo::Delete;
  typeInfo->dtrFunc_ = &CAiFormationInstanceTypeInfo::Destruct;
  return typeInfo;
}

/**
 * `::operator new` followed by the inlined `CAiFormationInstance` default constructor (the base
 * `CFormationInstance` state, the derived vtable and a null `mSim`), wrapped into a reflected reference.
 */
scfa::RRef CAiFormationInstanceTypeInfo::NewRef()
{
  return scfa::NewObjectRef<CAiFormationInstance>();
}

/**
 * The placement form of `NewRef`: runs the same default constructor on
 * caller-provided storage.
 */
scfa::RRef CAiFormationInstanceTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const object = scfa::ConstructInStorage<CAiFormationInstance>(objectStorage);
  return MakeFormationInstanceRef(object);
}

void CAiFormationInstanceTypeInfo::Delete(
  void* const objectStorage
)
{
  delete static_cast<CAiFormationInstance*>(objectStorage);
}

void CAiFormationInstanceTypeInfo::Destruct(
  void* const objectStorage
)
{
  // `p->~T()` on a virtual destructor is a slot-0 dispatch with the free bit
  // clear, which is this whole function.
  static_cast<CAiFormationInstance*>(objectStorage)->~CAiFormationInstance();
}

/**
 * Constructs startup-owned `CAiFormationInstanceTypeInfo` storage and installs
 * process-exit cleanup.
 */
void moho::register_CAiFormationInstanceTypeInfo()
{
  (void)AcquireCAiFormationInstanceTypeInfo();
}

namespace
{
  struct CAiFormationInstanceTypeInfoBootstrap
  {
    CAiFormationInstanceTypeInfoBootstrap()
    {
      moho::register_CAiFormationInstanceTypeInfo();
    }
  };

  [[maybe_unused]] CAiFormationInstanceTypeInfoBootstrap gCAiFormationInstanceTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAiFormationInstanceTypeInfo_0197ce,
  moho::register_CAiFormationInstanceTypeInfo
)
