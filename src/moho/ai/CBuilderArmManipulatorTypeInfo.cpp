// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CBuilderArmManipulatorTypeInfo.h"

#include <cstdlib>
#include <typeinfo>

#include "moho/ai/CBuilderArmManipulator.h"
#include "moho/animation/IAniManipulator.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace moho
{
  scfa::RType* CBuilderArmManipulator::sType = nullptr;
}

namespace
{
  using TypeInfo = moho::CBuilderArmManipulatorTypeInfo;

  /**
   * Constructs the startup-owned `CBuilderArmManipulatorTypeInfo` object and
   * preregisters `CBuilderArmManipulator` RTTI binding.
   */
  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    scfa::PreRegisterRType(typeid(moho::CBuilderArmManipulator), &sInstance);
    return sInstance;
  }

  [[nodiscard]] scfa::RType* CachedCBuilderArmManipulatorType()
  {
    return scfa::CachedLookup<moho::CBuilderArmManipulator>(moho::CBuilderArmManipulator::sType);
  }

  /**
   * Resolves `IAniManipulator`'s descriptor for the base registration.
   */
  [[nodiscard]] scfa::RType* CachedIAniManipulatorType()
  {
    return scfa::CachedLookup<moho::IAniManipulator>(moho::IAniManipulator::sType);
  }

  /**
   * Builds one reflected reference for `moho::CBuilderArmManipulator`.
   */
  [[nodiscard]] scfa::RRef MakeBuilderArmManipulatorRef(
    moho::CBuilderArmManipulator* const object
  )
  {
    scfa::RType* const staticType = CachedCBuilderArmManipulatorType();

    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = staticType;
    if (object == nullptr) {
      return out;
    }

    scfa::RType* runtimeType = staticType;
    try {
      runtimeType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      runtimeType = staticType;
    }

    int baseOffset = 0;
    if (runtimeType != nullptr && staticType != nullptr && runtimeType->IsDerivedFrom(staticType, &baseOffset)) {
      out.mObj = scfa::CompleteObject(object, baseOffset);
      out.mType = runtimeType;
      return out;
    }

    out.mObj = object;
    out.mType = runtimeType != nullptr ? runtimeType : staticType;
    return out;
  }

  struct CBuilderArmManipulatorTypeInfoBootstrap
  {
    CBuilderArmManipulatorTypeInfoBootstrap()
    {
      moho::register_CBuilderArmManipulatorTypeInfo();
    }
  };

  [[maybe_unused]] CBuilderArmManipulatorTypeInfoBootstrap gCBuilderArmManipulatorTypeInfoBootstrap{};
} // namespace

namespace moho
{

  CBuilderArmManipulatorTypeInfo::~CBuilderArmManipulatorTypeInfo() = default;

  /**
   * Returns the reflected type-name literal for `CBuilderArmManipulator`.
   */
  const char* CBuilderArmManipulatorTypeInfo::GetName() const
  {
    return "CBuilderArmManipulator";
  }

  /**
   * Sets reflected size/callback lanes, registers reflected
   * `IAniManipulator` base, and finalizes type-info initialization.
   */
  void CBuilderArmManipulatorTypeInfo::Init()
  {
    size_ = sizeof(CBuilderArmManipulator);
    AssignAllLifecycleCallbacks(*this);
    AddBase_IAniManipulator(this);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Assigns all lifecycle callback slots (`NewRef`, `CtrRef`, `Delete`,
   * `Destruct`) on one type descriptor.
   */
  void CBuilderArmManipulatorTypeInfo::AssignAllLifecycleCallbacks(
    CBuilderArmManipulatorTypeInfo& typeInfo
  )
  {
    AssignCtorCallbacks(typeInfo);
    AssignDtorCallbacks(typeInfo);
  }

  /**
   * Assigns constructor-lane callback slots (`NewRef`, `CtrRef`) on one type
   * descriptor.
   */
  void CBuilderArmManipulatorTypeInfo::AssignCtorCallbacks(
    CBuilderArmManipulatorTypeInfo& typeInfo
  )
  {
    typeInfo.newRefFunc_ = &CBuilderArmManipulatorTypeInfo::NewRef;
    typeInfo.ctorRefFunc_ = &CBuilderArmManipulatorTypeInfo::CtrRef;
  }

  /**
   * Assigns destructor-lane callback slots (`Delete`, `Destruct`) on one
   * type descriptor.
   */
  void CBuilderArmManipulatorTypeInfo::AssignDtorCallbacks(
    CBuilderArmManipulatorTypeInfo& typeInfo
  )
  {
    typeInfo.deleteFunc_ = &CBuilderArmManipulatorTypeInfo::Delete;
    typeInfo.dtrFunc_ = &CBuilderArmManipulatorTypeInfo::Destruct;
  }

  /**
   * Allocates one `CBuilderArmManipulator` and returns a typed reflection
   * reference.
   */
  scfa::RRef CBuilderArmManipulatorTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CBuilderArmManipulator>();
  }

  /**
   * Placement-constructs one `CBuilderArmManipulator` in caller storage and
   * returns a typed reflection reference.
   */
  scfa::RRef CBuilderArmManipulatorTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const manipulator = scfa::ConstructInStorage<CBuilderArmManipulator>(objectStorage);

    return MakeBuilderArmManipulatorRef(manipulator);
  }

  void CBuilderArmManipulatorTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CBuilderArmManipulator*>(objectStorage);
  }

  void CBuilderArmManipulatorTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const manipulator = static_cast<CBuilderArmManipulator*>(objectStorage);
    if (!manipulator) {
      return;
    }

    manipulator->~CBuilderArmManipulator();
  }

  void CBuilderArmManipulatorTypeInfo::AddBase_IAniManipulator(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = CachedIAniManipulatorType();
    scfa::AddReflectedBaseType(typeInfo, baseType);
  }

  /**
   * Constructs the startup-owned `CBuilderArmManipulatorTypeInfo` object.
   */
  void register_CBuilderArmManipulatorTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CBuilderArmManipulatorTypeInfo_9cf0c1,
  moho::register_CBuilderArmManipulatorTypeInfo
)

SCFA_PREREGISTER_INIT(
  AcquireTypeInfo_9cf0c1,
  AcquireTypeInfo
)
