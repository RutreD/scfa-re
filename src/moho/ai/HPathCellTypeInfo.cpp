// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/HPathCellTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiPathFinder.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * HPathCell registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query HPathCell RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::HPathCellTypeInfo* AcquireHPathCellTypeInfo()
  {
    static moho::HPathCellTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `HPathCell` RTTI so lookup resolves to this type helper.
   */
  HPathCellTypeInfo::HPathCellTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(HPathCell), this);
  }

  HPathCellTypeInfo::~HPathCellTypeInfo() = default;

  /**
   * Returns the reflection type name literal for HPathCell.
   */
  const char* HPathCellTypeInfo::GetName() const
  {
    return "HPathCell";
  }

  /**
   * Writes `size_` for HPathCell, then performs base-init/finalization.
   */
  void HPathCellTypeInfo::Init()
  {
    size_ = sizeof(HPathCell);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `HPathCell` type-info object and installs process-exit cleanup.
   */
  void register_HPathCellTypeInfo()
  {
    (void)AcquireHPathCellTypeInfo();
  }
} // namespace moho

namespace
{
  struct HPathCellTypeInfoRegistration
  {
    HPathCellTypeInfoRegistration()
    {
      (void)moho::register_HPathCellTypeInfo();
    }
  };

  [[maybe_unused]] HPathCellTypeInfoRegistration gHPathCellTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_HPathCellTypeInfo_05227f,
  moho::register_HPathCellTypeInfo
)
