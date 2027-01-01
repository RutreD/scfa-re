// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiControlTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiControlTypeInfo& AcquireCMauiControlTypeInfo()
  {
    static CMauiControlTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiControlTypeInfoBootstrap
  {
    CMauiControlTypeInfoBootstrap()
    {
      moho::register_CMauiControlTypeInfoStartup();
    }
  };
  CMauiControlTypeInfoBootstrap gCMauiControlTypeInfoBootstrap;
  /**
   * Declares CScriptObject as CMauiControl's reflected base, at offset 0. It is the link that lets IsDerivedFrom walk
   * CMauiFrame -> CMauiControl -> CScriptObject.
   */
  void AddCScriptObjectBase(
    scfa::RType& typeInfo
  )
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::CScriptObject));
    }

    scfa::RField baseField{};
    baseField.mName = cached->GetName();
    baseField.mType = cached;
    baseField.mOffset = 0;
    baseField.mFlags = 0;
    baseField.mDesc = nullptr;
    typeInfo.AddBase(baseField);
  }
} // namespace

CMauiControlTypeInfo::CMauiControlTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiControl), this);
}

CMauiControlTypeInfo::~CMauiControlTypeInfo() = default;

const char* CMauiControlTypeInfo::GetName() const
{
  return "CMauiControl";
}

void CMauiControlTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiControl);
  AddCScriptObjectBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiControl` type-info object.
 */
void moho::register_CMauiControlTypeInfoStartup()
{
  (void)AcquireCMauiControlTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiControlTypeInfoStartup_6e4932,
  moho::register_CMauiControlTypeInfoStartup
)
