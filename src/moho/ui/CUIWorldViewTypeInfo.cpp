// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CUIWorldViewTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/ui/UiRuntimeTypes.h"

using namespace moho;

namespace
{
  [[nodiscard]] CUIWorldViewTypeInfo& AcquireCUIWorldViewTypeInfo()
  {
    static CUIWorldViewTypeInfo sInstance;
    return sInstance;
  }

  struct CUIWorldViewTypeInfoBootstrap
  {
    CUIWorldViewTypeInfoBootstrap()
    {
      moho::register_CUIWorldViewTypeInfoStartup();
    }
  };
  CUIWorldViewTypeInfoBootstrap gCUIWorldViewTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CUIWorldView's reflected base at offset 0. The lineage is what lets `REF_UpcastPtr` walk a
   * control reference down to this class.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<moho::CMauiControl>(&typeInfo);
  }
} // namespace

/**
 * Runs the `scfa::RType` base constructor over the static descriptor storage, installs the `CUIWorldViewTypeInfo`
 * vtable, and pre-registers the descriptor against `CUIWorldView`'s RTTI type descriptor.
 */
CUIWorldViewTypeInfo::CUIWorldViewTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CUIWorldView), this);
}

CUIWorldViewTypeInfo::~CUIWorldViewTypeInfo() = default;

const char* CUIWorldViewTypeInfo::GetName() const
{
  return "CUIWorldView";
}

/**
 * Sets the reflected size to 0x2A8 - declares the CMauiControl base, then runs
 * the base initialiser and finishes the descriptor.
 */
void CUIWorldViewTypeInfo::Init()
{
  size_ = sizeof(moho::CUIWorldView);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the static `CUIWorldView` type-info object.
 */
void moho::register_CUIWorldViewTypeInfoStartup()
{
  (void)AcquireCUIWorldViewTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CUIWorldViewTypeInfoStartup_086dca0,
  moho::register_CUIWorldViewTypeInfoStartup
)
