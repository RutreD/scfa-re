// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CUIMapPreviewTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CUIMapPreviewTypeInfo& AcquireCUIMapPreviewTypeInfo()
  {
    static CUIMapPreviewTypeInfo sInstance;
    return sInstance;
  }

  struct CUIMapPreviewTypeInfoBootstrap
  {
    CUIMapPreviewTypeInfoBootstrap()
    {
      moho::register_CUIMapPreviewTypeInfoStartup();
    }
  };
  CUIMapPreviewTypeInfoBootstrap gCUIMapPreviewTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CUIMapPreview's reflected base, at offset 0. Without the base edge the reflection graph
   * has CUIMapPreview standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CUIMapPreviewTypeInfo::CUIMapPreviewTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CUIMapPreview), this);
}

CUIMapPreviewTypeInfo::~CUIMapPreviewTypeInfo() = default;

const char* CUIMapPreviewTypeInfo::GetName() const
{
  return "CUIMapPreview";
}

/**
 * Sets the reflected size to 292 (0x124), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CUIMapPreviewTypeInfo::Init()
{
  size_ = sizeof(moho::CUIMapPreview);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CUIMapPreview` type-info object.
 */
void moho::register_CUIMapPreviewTypeInfoStartup()
{
  (void)AcquireCUIMapPreviewTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CUIMapPreviewTypeInfoStartup_850620,
  moho::register_CUIMapPreviewTypeInfoStartup
)
