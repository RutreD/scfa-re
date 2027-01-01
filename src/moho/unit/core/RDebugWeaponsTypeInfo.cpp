// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/RDebugWeaponsTypeInfo.h"

#include "moho/debug/RDebugOverlayReflectionHelpers.h"
#include "moho/unit/core/RDebugWeapons.h"

namespace
{
  /**
   * Registers one debug-overlay descriptor pair for weapon-range rendering.
   */
  void RegisterRDebugWeaponsOverlayClass(
    moho::RDebugOverlayClass* const typeInfo
  )
  {
    typeInfo->RegisterOverlayClass("Display weapon ranges", "Weapons");
  }
} // namespace

namespace moho
{
  RDebugWeaponsTypeInfo::~RDebugWeaponsTypeInfo() = default;

  const char* RDebugWeaponsTypeInfo::GetName() const
  {
    return "RDebugWeapons";
  }

  void RDebugWeaponsTypeInfo::Init()
  {
    size_ = sizeof(RDebugWeapons);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &RDebugWeaponsTypeInfo::NewRef,
      &RDebugWeaponsTypeInfo::CtrRef,
      &RDebugWeaponsTypeInfo::Delete,
      &RDebugWeaponsTypeInfo::Destruct
    );
    AddBase_RDebugOverlay(this);
    scfa::RType::Init();
    RegisterRDebugWeaponsOverlayClass(this);
    Finish();
  }

  scfa::RRef RDebugWeaponsTypeInfo::NewRef()
  {
    return debug_reflection::NewRef<RDebugWeapons>();
  }

  scfa::RRef RDebugWeaponsTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    return debug_reflection::CtrRef<RDebugWeapons>(objectStorage, RDebugWeapons::sType);
  }

  void RDebugWeaponsTypeInfo::Delete(
    void* const objectStorage
  )
  {
    debug_reflection::Delete<RDebugWeapons>(objectStorage);
  }

  void RDebugWeaponsTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    debug_reflection::Destruct<RDebugWeapons>(objectStorage);
  }

  void RDebugWeaponsTypeInfo::AddBase_RDebugOverlay(
    scfa::RType* const typeInfo
  )
  {
    debug_reflection::AddBaseRDebugOverlay(typeInfo);
  }
} // namespace moho
