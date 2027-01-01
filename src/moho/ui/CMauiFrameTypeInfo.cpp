// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiFrameTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiFrameTypeInfo& AcquireCMauiFrameTypeInfo()
  {
    static CMauiFrameTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiFrameTypeInfoBootstrap
  {
    CMauiFrameTypeInfoBootstrap()
    {
      moho::register_CMauiFrameTypeInfoStartup();
    }
  };
  CMauiFrameTypeInfoBootstrap gCMauiFrameTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiFrame's reflected base, at offset 0.
   *
   * Without this the reflection graph has CMauiFrame standing alone.
   */
  [[nodiscard]] scfa::RType* CachedCMauiControlType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::CMauiControl));
    }
    return cached;
  }

  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::RType* const baseType = CachedCMauiControlType();

    scfa::RField baseField{};
    baseField.mName = baseType->GetName();
    baseField.mType = baseType;
    baseField.mOffset = 0;
    baseField.mFlags = 0;
    baseField.mDesc = nullptr;
    typeInfo.AddBase(baseField);
  }
} // namespace

CMauiFrameTypeInfo::CMauiFrameTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiFrame), this);
}

CMauiFrameTypeInfo::~CMauiFrameTypeInfo() = default;

const char* CMauiFrameTypeInfo::GetName() const
{
  return "CMauiFrame";
}

void CMauiFrameTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiFrame);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiFrame` type-info object.
 */
void moho::register_CMauiFrameTypeInfoStartup()
{
  (void)AcquireCMauiFrameTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiFrameTypeInfoStartup_050fa0,
  moho::register_CMauiFrameTypeInfoStartup
)
