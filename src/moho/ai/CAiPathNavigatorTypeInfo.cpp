// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPathNavigatorTypeInfo.h"

#include <cstdlib>
#include <typeinfo>

#include "moho/ai/CAiPathNavigator.h"
#include "moho/misc/Listener.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{

  /**
   * They are not called BY this function either -- `CAiPathNavigatorTypeInfo::Init()` calls this full-4-field version
   * directly, and this body inlines all four `mov` stores itself rather than delegating to the two half-functions.
   */
  void BindCAiPathNavigatorTypeInfoCallbacks(
    CAiPathNavigatorTypeInfo& typeInfo
  )
  {
    typeInfo.newRefFunc_ = &CAiPathNavigatorTypeInfo::NewRef;
    typeInfo.ctorRefFunc_ = &CAiPathNavigatorTypeInfo::CtrRef;
    typeInfo.deleteFunc_ = &CAiPathNavigatorTypeInfo::Delete;
    typeInfo.dtrFunc_ = &CAiPathNavigatorTypeInfo::Destruct;
  }

  /**
   * Builds a reflected `RRef` for one `CAiPathNavigator` into caller storage.
   */
  scfa::RRef* PopulateCAiPathNavigatorRef(
    scfa::RRef* const out,
    CAiPathNavigator* const value
  )
  {
    scfa::RRef temp{};
    temp = scfa::MakeRRef<moho::CAiPathNavigator>(value);
    *out = temp;
    return out;
  }

  [[nodiscard]] CAiPathNavigatorTypeInfo* AcquireCAiPathNavigatorTypeInfo()
  {
    static CAiPathNavigatorTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

/**
 * Preregisters `CAiPathNavigator` RTTI for this type-info helper.
 */
CAiPathNavigatorTypeInfo::CAiPathNavigatorTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CAiPathNavigator), this);
}

CAiPathNavigatorTypeInfo::~CAiPathNavigatorTypeInfo() = default;

const char* CAiPathNavigatorTypeInfo::GetName() const
{
  return "CAiPathNavigator";
}

void CAiPathNavigatorTypeInfo::Init()
{
  size_ = sizeof(CAiPathNavigator);
  BindCAiPathNavigatorTypeInfoCallbacks(*this);
  scfa::RType::Init();
  AddBase_Listener_NavPath(this);
  Version(1);
  Finish();
}

void __stdcall CAiPathNavigatorTypeInfo::AddBase_Listener_NavPath(
  scfa::RType* const typeInfo
)
{
  scfa::AddReflectedBase<moho::Listener<const moho::SNavPath&>>(typeInfo);
}

/**
 * Allocates one detached `CAiPathNavigator` and returns a typed reflection
 * reference for it.
 */
scfa::RRef CAiPathNavigatorTypeInfo::NewRef()
{
  return scfa::NewObjectRef<CAiPathNavigator>();
}

/**
 * Constructs one detached `CAiPathNavigator` in caller-provided storage and
 * returns a typed reflection reference for it.
 */
scfa::RRef CAiPathNavigatorTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const navigator = scfa::ConstructInStorage<CAiPathNavigator>(objectStorage);

  scfa::RRef out{};
  PopulateCAiPathNavigatorRef(&out, navigator);
  return out;
}

void CAiPathNavigatorTypeInfo::Delete(
  void* const objectStorage
)
{
  SCFA_NONVIRTUAL_DESTROY(delete static_cast<CAiPathNavigator*>(objectStorage));
}

void CAiPathNavigatorTypeInfo::Destruct(
  void* const objectStorage
)
{
  static_cast<CAiPathNavigator*>(objectStorage)->CAiPathNavigator::~CAiPathNavigator();
}

/**
 * Forces startup construction of `CAiPathNavigatorTypeInfo` and installs
 * process-exit cleanup.
 */
void moho::register_CAiPathNavigatorTypeInfo()
{
  (void)AcquireCAiPathNavigatorTypeInfo();
}

namespace
{
  struct CAiPathNavigatorTypeInfoBootstrap
  {
    CAiPathNavigatorTypeInfoBootstrap()
    {
      moho::register_CAiPathNavigatorTypeInfo();
    }
  };

  [[maybe_unused]] CAiPathNavigatorTypeInfoBootstrap gCAiPathNavigatorTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAiPathNavigatorTypeInfo_7e1f6e,
  moho::register_CAiPathNavigatorTypeInfo
)
