// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/debug/RDebugGridTypeInfo.h"

#include "moho/debug/RDebugGrid.h"
#include "moho/debug/RDebugOverlayReflectionHelpers.h"

namespace
{
  /**
   * Registers one debug-overlay descriptor pair for world-grid rendering.
   */
  void RegisterRDebugGridOverlayClass(
    moho::RDebugOverlayClass* const typeInfo
  )
  {
    typeInfo->RegisterOverlayClass("Display the world grid", "Grid");
  }
} // namespace

namespace moho
{
  RDebugGridTypeInfo::~RDebugGridTypeInfo() = default;

  const char* RDebugGridTypeInfo::GetName() const
  {
    return "RDebugGrid";
  }

  void RDebugGridTypeInfo::Init()
  {
    size_ = sizeof(RDebugGrid);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &RDebugGridTypeInfo::NewRef,
      &RDebugGridTypeInfo::CtrRef,
      &RDebugGridTypeInfo::Delete,
      &RDebugGridTypeInfo::Destruct
    );
    AddBase_RDebugOverlay(this);
    scfa::RType::Init();
    RegisterRDebugGridOverlayClass(this);
    Finish();
  }

  scfa::RRef RDebugGridTypeInfo::NewRef()
  {
    return debug_reflection::NewRef<RDebugGrid>();
  }

  scfa::RRef RDebugGridTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    return debug_reflection::CtrRef<RDebugGrid>(objectStorage, RDebugGrid::sType);
  }

  void RDebugGridTypeInfo::Delete(
    void* const objectStorage
  )
  {
    debug_reflection::Delete<RDebugGrid>(objectStorage);
  }

  void RDebugGridTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    debug_reflection::Destruct<RDebugGrid>(objectStorage);
  }

  void RDebugGridTypeInfo::AddBase_RDebugOverlay(
    scfa::RType* const typeInfo
  )
  {
    debug_reflection::AddBaseRDebugOverlay(typeInfo);
  }
} // namespace moho
