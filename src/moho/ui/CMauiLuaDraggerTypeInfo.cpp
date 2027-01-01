// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiLuaDraggerTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/script/CScriptObject.h"
#include "moho/ui/UiRuntimeTypes.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiLuaDraggerTypeInfo& AcquireCMauiLuaDraggerTypeInfo()
  {
    static CMauiLuaDraggerTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiLuaDraggerTypeInfoBootstrap
  {
    CMauiLuaDraggerTypeInfoBootstrap()
    {
      moho::register_CMauiLuaDraggerTypeInfoStartup();
    }
  };
  CMauiLuaDraggerTypeInfoBootstrap gCMauiLuaDraggerTypeInfoBootstrap;

  /**
   * Declares CScriptObject as CMauiLuaDragger's reflected base, at offset 0. The lineage is what lets `REF_UpcastPtr`
   * walk from the `CScriptObject` reference `SCR_MakeScriptObjectRef` builds down to this class.
   */
  void AddCScriptObjectBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<moho::CScriptObject>(&typeInfo);
  }
} // namespace

/**
 * Runs the `scfa::RType` base constructor over the static descriptor storage, installs the `CMauiLuaDraggerTypeInfo`
 * vtable, and pre-registers the descriptor against `CMauiLuaDragger`'s RTTI type descriptor.
 */
CMauiLuaDraggerTypeInfo::CMauiLuaDraggerTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiLuaDragger), this);
}

CMauiLuaDraggerTypeInfo::~CMauiLuaDraggerTypeInfo() = default;

const char* CMauiLuaDraggerTypeInfo::GetName() const
{
  return "CMauiLuaDragger";
}

/**
 * Sets the reflected size to 60 (0x3C), declares the CScriptObject base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiLuaDraggerTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiLuaDragger);
  AddCScriptObjectBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the static `CMauiLuaDragger` type-info object.
 */
void moho::register_CMauiLuaDraggerTypeInfoStartup()
{
  (void)AcquireCMauiLuaDraggerTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiLuaDraggerTypeInfoStartup_078dc70,
  moho::register_CMauiLuaDraggerTypeInfoStartup
)
