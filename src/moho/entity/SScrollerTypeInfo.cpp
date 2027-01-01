// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/SScrollerTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/entity/CTextureScroller.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * SScroller registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query SScroller RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::SScrollerTypeInfo* AcquireSScrollerTypeInfo()
  {
    static moho::SScrollerTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `SScroller` RTTI so lookup resolves to this type helper.
   */
  SScrollerTypeInfo::SScrollerTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SScroller), this);
  }

  SScrollerTypeInfo::~SScrollerTypeInfo() = default;

  /**
   * Returns the reflection type name literal for SScroller.
   */
  const char* SScrollerTypeInfo::GetName() const
  {
    return "SScroller";
  }

  /**
   * Writes `size_` for SScroller, then performs base-init/finalization.
   */
  void SScrollerTypeInfo::Init()
  {
    size_ = sizeof(SScroller);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `SScroller` type-info object and installs process-exit cleanup.
   */
  void register_SScrollerTypeInfo()
  {
    (void)AcquireSScrollerTypeInfo();
  }
} // namespace moho

namespace
{
  struct SScrollerTypeInfoRegistration
  {
    SScrollerTypeInfoRegistration()
    {
      (void)moho::register_SScrollerTypeInfo();
    }
  };

  [[maybe_unused]] SScrollerTypeInfoRegistration gSScrollerTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SScrollerTypeInfo_cf675b,
  moho::register_SScrollerTypeInfo
)
