// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/SPickUpInfoTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/SPickUpInfo.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * SPickUpInfo registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query SPickUpInfo RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::SPickUpInfoTypeInfo* AcquireSPickUpInfoTypeInfo()
  {
    static moho::SPickUpInfoTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `SPickUpInfo` RTTI so lookup resolves to this type helper.
   */
  SPickUpInfoTypeInfo::SPickUpInfoTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SPickUpInfo), this);
  }

  SPickUpInfoTypeInfo::~SPickUpInfoTypeInfo() = default;

  /**
   * Returns the reflection type name literal for SPickUpInfo.
   */
  const char* SPickUpInfoTypeInfo::GetName() const
  {
    return "SPickUpInfo";
  }

  /**
   * Writes `size_` for SPickUpInfo, then performs base-init/finalization.
   */
  void SPickUpInfoTypeInfo::Init()
  {
    size_ = sizeof(SPickUpInfo);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `SPickUpInfo` type-info object and installs process-exit cleanup.
   */
  void register_SPickUpInfoTypeInfo()
  {
    (void)AcquireSPickUpInfoTypeInfo();
  }
} // namespace moho

namespace
{
  struct SPickUpInfoTypeInfoRegistration
  {
    SPickUpInfoTypeInfoRegistration()
    {
      (void)moho::register_SPickUpInfoTypeInfo();
    }
  };

  [[maybe_unused]] SPickUpInfoTypeInfoRegistration gSPickUpInfoTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SPickUpInfoTypeInfo_eafc01,
  moho::register_SPickUpInfoTypeInfo
)
