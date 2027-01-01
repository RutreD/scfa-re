// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/SDecalInfoTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/render/CDecalTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * SDecalInfo registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query SDecalInfo RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::SDecalInfoTypeInfo* AcquireSDecalInfoTypeInfo()
  {
    static moho::SDecalInfoTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `SDecalInfo` RTTI so lookup resolves to this type helper.
   */
  SDecalInfoTypeInfo::SDecalInfoTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SDecalInfo), this);
  }

  SDecalInfoTypeInfo::~SDecalInfoTypeInfo() = default;

  /**
   * Returns the reflection type name literal for SDecalInfo.
   */
  const char* SDecalInfoTypeInfo::GetName() const
  {
    return "SDecalInfo";
  }

  /**
   * Writes `size_` for SDecalInfo, then performs base-init/finalization.
   */
  void SDecalInfoTypeInfo::Init()
  {
    size_ = sizeof(SDecalInfo);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `SDecalInfo` type-info object and installs process-exit cleanup.
   */
  void register_SDecalInfoTypeInfo()
  {
    (void)AcquireSDecalInfoTypeInfo();
  }
} // namespace moho

namespace
{
  struct SDecalInfoTypeInfoRegistration
  {
    SDecalInfoTypeInfoRegistration()
    {
      (void)moho::register_SDecalInfoTypeInfo();
    }
  };

  [[maybe_unused]] SDecalInfoTypeInfoRegistration gSDecalInfoTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SDecalInfoTypeInfo_e40ec1,
  moho::register_SDecalInfoTypeInfo
)
