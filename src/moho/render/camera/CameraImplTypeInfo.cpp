// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/camera/CameraImplTypeInfo.h"

#include <typeinfo>

#include "moho/render/camera/CameraImpl.h"
#include "moho/script/CScriptEvent.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{

  /**
   * Registers `CScriptEvent` as one reflected `CameraImpl` base lane.
   */
  void AddCScriptEventBaseToCameraImplType(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<CScriptEvent>(typeInfo, scfa::BaseSubobjectOffset<CameraImpl, CScriptEvent>());
  }

  [[nodiscard]] CameraImplTypeInfo& AcquireCameraImplTypeInfo()
  {
    static CameraImplTypeInfo sInstance;
    return sInstance;
  }

  struct CameraImplTypeInfoBootstrap
  {
    CameraImplTypeInfoBootstrap()
    {
      moho::register_CameraImplTypeInfoStartup();
    }
  };
  CameraImplTypeInfoBootstrap gCameraImplTypeInfoBootstrap;
} // namespace

CameraImplTypeInfo::CameraImplTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CameraImpl), this);
}

CameraImplTypeInfo::~CameraImplTypeInfo() = default;

const char* CameraImplTypeInfo::GetName() const
{
  return "CameraImpl";
}

void CameraImplTypeInfo::Init()
{
  size_ = sizeof(moho::CameraImpl);
  AddCScriptEventBaseToCameraImplType(this);
  scfa::RType::Init();
  Finish();
}

void moho::register_CameraImplTypeInfoStartup()
{
  (void)AcquireCameraImplTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CameraImplTypeInfoStartup_035071,
  moho::register_CameraImplTypeInfoStartup
)
