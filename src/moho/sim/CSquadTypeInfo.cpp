// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CSquadTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/sim/CSquad.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * CSquad registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query CSquad RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::CSquadTypeInfo* AcquireCSquadTypeInfo()
  {
    static moho::CSquadTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `CSquad` RTTI so lookup resolves to this type helper.
   */
  CSquadTypeInfo::CSquadTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CSquad), this);
  }

  CSquadTypeInfo::~CSquadTypeInfo() = default;

  /**
   * Returns the reflection type name literal for CSquad.
   */
  const char* CSquadTypeInfo::GetName() const
  {
    return "CSquad";
  }

  /**
   * Writes `size_` for CSquad, then performs base-init/finalization.
   */
  void CSquadTypeInfo::Init()
  {
    size_ = sizeof(CSquad);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `CSquad` type-info object and installs process-exit cleanup.
   */
  void register_CSquadTypeInfo()
  {
    (void)AcquireCSquadTypeInfo();
  }
} // namespace moho

namespace
{
  struct CSquadTypeInfoRegistration
  {
    CSquadTypeInfoRegistration()
    {
      (void)moho::register_CSquadTypeInfo();
    }
  };

  [[maybe_unused]] CSquadTypeInfoRegistration gCSquadTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CSquadTypeInfo_e03500,
  moho::register_CSquadTypeInfo
)
