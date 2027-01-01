// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPathSplineTypeInfo.h"
#include "scfa/core/reflection/Reflection.h"

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiPathSpline.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiPathSplineTypeInfo* AcquireCAiPathSplineTypeInfo()
  {
    static CAiPathSplineTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters startup RTTI descriptor for `CAiPathSpline`.
   */
  [[nodiscard]] scfa::RType* preregister_CAiPathSplineTypeInfo()
  {
    CAiPathSplineTypeInfo* const typeInfo = AcquireCAiPathSplineTypeInfo();
    scfa::PreRegisterRType(typeid(CAiPathSpline), typeInfo);
    return typeInfo;
  }

  /**
   * Allocates and default-constructs one `CAiPathSpline`, then returns the
   * typed reflection reference used by RTTI new-ref lanes.
   */
  [[nodiscard]] scfa::RRef CreateAiPathSplineRefOwned()
  {
    return scfa::NewObjectRef<CAiPathSpline>();
  }

  /**
   * Destroys one heap-owned `CAiPathSpline` and frees its storage. Installed as `deleteFunc_` by the
   * lifecycle-callbacks helper.
   */
  void DeleteAiPathSplineOwned(
    void* object
  )
  {
    delete static_cast<CAiPathSpline*>(object);
  }

  /**
   * Placement-constructs one `CAiPathSpline` over caller-provided storage and wraps it in a typed `scfa::RRef` lane.
   * Installed as `ctorRefFunc_` by the lifecycle-callbacks helper.
   */
  [[nodiscard]] scfa::RRef ConstructAiPathSplineRefInPlace(
    void* objectStorage
  )
  {
    auto* const spline = scfa::ConstructInStorage<CAiPathSpline>(objectStorage);
    return scfa::MakeTypedRef(spline, scfa::RTypeOf<CAiPathSpline>());
  }

  /**
   * Runs the `CAiPathSpline` destructor in place over caller-provided storage without freeing it. Installed as
   * `dtrFunc_` by the lifecycle-callbacks helper.
   */
  void DestroyAiPathSplineInPlace(
    void* object
  )
  {
    auto* const spline = static_cast<CAiPathSpline*>(object);
    if (spline) {
      spline->~CAiPathSpline();
    }
  }

  /**
   * Assigns `CAiPathSpline` lifecycle callback lanes (`newRefFunc_`, `deleteFunc_`, `ctorRefFunc_`, `dtrFunc_`) on one
   * reflected type descriptor and returns the same descriptor pointer.
   */
  [[nodiscard]] CAiPathSplineTypeInfo* ConfigureCAiPathSplineTypeInfoLifecycleCallbacks(
    CAiPathSplineTypeInfo* const typeInfo
  )
  {
    if (typeInfo == nullptr) {
      return nullptr;
    }

    typeInfo->newRefFunc_ = &CreateAiPathSplineRefOwned;
    typeInfo->deleteFunc_ = &DeleteAiPathSplineOwned;
    typeInfo->ctorRefFunc_ = &ConstructAiPathSplineRefInPlace;
    typeInfo->dtrFunc_ = &DestroyAiPathSplineInPlace;
    return typeInfo;
  }

} // namespace

CAiPathSplineTypeInfo::~CAiPathSplineTypeInfo() = default;

const char* CAiPathSplineTypeInfo::GetName() const
{
  return "CAiPathSpline";
}

void CAiPathSplineTypeInfo::Init()
{
  size_ = sizeof(CAiPathSpline);
  (void)ConfigureCAiPathSplineTypeInfoLifecycleCallbacks(this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs/preregisters startup RTTI descriptor for `CAiPathSpline` and
 * installs process-exit cleanup.
 */
void moho::register_CAiPathSplineTypeInfo()
{
  (void)preregister_CAiPathSplineTypeInfo();
}

namespace
{
  struct CAiPathSplineTypeInfoBootstrap
  {
    CAiPathSplineTypeInfoBootstrap()
    {
      (void)moho::register_CAiPathSplineTypeInfo();
    }
  };

  [[maybe_unused]] CAiPathSplineTypeInfoBootstrap gCAiPathSplineTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAiPathSplineTypeInfo_62956f,
  moho::register_CAiPathSplineTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_CAiPathSplineTypeInfo_62956f,
  preregister_CAiPathSplineTypeInfo
)
