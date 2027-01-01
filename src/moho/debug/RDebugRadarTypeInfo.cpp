// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/debug/RDebugRadarTypeInfo.h"

#include "moho/debug/RDebugOverlayReflectionHelpers.h"
#include "moho/debug/RDebugRadar.h"

#include <cstdint>

namespace
{
  /**
   * Registers one debug-overlay descriptor pair for world-radar rendering.
   */
  void RegisterRDebugRadarOverlayClass(
    moho::RDebugOverlayClass* const typeInfo
  )
  {
    typeInfo->RegisterOverlayClass("Display the world radar", "Radar");
  }

} // namespace

namespace moho
{
  RDebugRadarTypeInfo::~RDebugRadarTypeInfo() = default;

  const char* RDebugRadarTypeInfo::GetName() const
  {
    return "RDebugRadar";
  }

  void RDebugRadarTypeInfo::Init()
  {
    size_ = sizeof(RDebugRadar);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &RDebugRadarTypeInfo::NewRef,
      &RDebugRadarTypeInfo::CtrRef,
      &RDebugRadarTypeInfo::Delete,
      &RDebugRadarTypeInfo::Destruct
    );
    AddBase_RDebugOverlay(this);
    scfa::RType::Init();
    RegisterRDebugRadarOverlayClass(this);
    Finish();
  }

  scfa::RRef RDebugRadarTypeInfo::NewRef()
  {
    return debug_reflection::NewRef<RDebugRadar>();
  }

  scfa::RRef RDebugRadarTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    return debug_reflection::CtrRef<RDebugRadar>(objectStorage, RDebugRadar::sType);
  }

  void RDebugRadarTypeInfo::Delete(
    void* const objectStorage
  )
  {
    debug_reflection::Delete<RDebugRadar>(objectStorage);
  }

  void RDebugRadarTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    debug_reflection::Destruct<RDebugRadar>(objectStorage);
  }

  void RDebugRadarTypeInfo::AddBase_RDebugOverlay(
    scfa::RType* const typeInfo
  )
  {
    debug_reflection::AddBaseRDebugOverlay(typeInfo);
  }
} // namespace moho
