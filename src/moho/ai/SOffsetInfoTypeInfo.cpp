// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/SOffsetInfoTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiFormationInstance.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * SOffsetInfo registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query SOffsetInfo RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::SOffsetInfoTypeInfo* AcquireSOffsetInfoTypeInfo()
  {
    static moho::SOffsetInfoTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `SOffsetInfo` RTTI so lookup resolves to this type helper.
   */
  SOffsetInfoTypeInfo::SOffsetInfoTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SOffsetInfo), this);
  }

  SOffsetInfoTypeInfo::~SOffsetInfoTypeInfo() = default;

  /**
   * Returns the reflection type name literal for SOffsetInfo.
   */
  const char* SOffsetInfoTypeInfo::GetName() const
  {
    return "SOffsetInfo";
  }

  /**
   * Writes `size_` for SOffsetInfo, then performs base-init/finalization.
   */
  void SOffsetInfoTypeInfo::Init()
  {
    size_ = sizeof(SOffsetInfo);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `SOffsetInfo` type-info object and installs process-exit cleanup.
   */
  void register_SOffsetInfoTypeInfo()
  {
    (void)AcquireSOffsetInfoTypeInfo();
  }
} // namespace moho

namespace
{
  struct SOffsetInfoTypeInfoRegistration
  {
    SOffsetInfoTypeInfoRegistration()
    {
      (void)moho::register_SOffsetInfoTypeInfo();
    }
  };

  [[maybe_unused]] SOffsetInfoTypeInfoRegistration gSOffsetInfoTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SOffsetInfoTypeInfo_99627c,
  moho::register_SOffsetInfoTypeInfo
)
