// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/debug/RDebugNavSteeringTypeInfo.h"

#include "moho/debug/RDebugNavSteering.h"
#include "moho/debug/RDebugOverlayReflectionHelpers.h"

namespace
{
  /**
   * Registers one debug-overlay descriptor pair for navigator-steering
   * rendering.
   */
  void RegisterRDebugNavSteeringOverlayClass(
    moho::RDebugOverlayClass* const typeInfo
  )
  {
    typeInfo->RegisterOverlayClass("Display the navigator steering", "NavSteering");
  }
} // namespace

namespace moho
{
  RDebugNavSteeringTypeInfo::~RDebugNavSteeringTypeInfo() = default;

  const char* RDebugNavSteeringTypeInfo::GetName() const
  {
    return "RDebugNavSteering";
  }

  void RDebugNavSteeringTypeInfo::Init()
  {
    size_ = sizeof(RDebugNavSteering);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &RDebugNavSteeringTypeInfo::NewRef,
      &RDebugNavSteeringTypeInfo::CtrRef,
      &RDebugNavSteeringTypeInfo::Delete,
      &RDebugNavSteeringTypeInfo::Destruct
    );
    AddBase_RDebugOverlay(this);
    scfa::RType::Init();
    RegisterRDebugNavSteeringOverlayClass(this);
    Finish();
  }

  scfa::RRef RDebugNavSteeringTypeInfo::NewRef()
  {
    return debug_reflection::NewRef<RDebugNavSteering>();
  }

  scfa::RRef RDebugNavSteeringTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    return debug_reflection::CtrRef<RDebugNavSteering>(objectStorage, RDebugNavSteering::sType);
  }

  void RDebugNavSteeringTypeInfo::Delete(
    void* const objectStorage
  )
  {
    debug_reflection::Delete<RDebugNavSteering>(objectStorage);
  }

  void RDebugNavSteeringTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    debug_reflection::Destruct<RDebugNavSteering>(objectStorage);
  }

  void RDebugNavSteeringTypeInfo::AddBase_RDebugOverlay(
    scfa::RType* const typeInfo
  )
  {
    debug_reflection::AddBaseRDebugOverlay(typeInfo);
  }
} // namespace moho
