// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CLuaWldUIProviderTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CLuaWldUIProviderTypeInfo& AcquireCLuaWldUIProviderTypeInfo()
  {
    static CLuaWldUIProviderTypeInfo sInstance;
    return sInstance;
  }

  struct CLuaWldUIProviderTypeInfoBootstrap
  {
    CLuaWldUIProviderTypeInfoBootstrap()
    {
      moho::register_CLuaWldUIProviderTypeInfoStartup();
    }
  };
  CLuaWldUIProviderTypeInfoBootstrap gCLuaWldUIProviderTypeInfoBootstrap;

  /**
   * Declares CScriptObject as CLuaWldUIProvider's reflected base, at offset 0. Without the base edge the reflection
   * graph has CLuaWldUIProvider standing alone.
   */
  void AddCScriptObjectBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CScriptObject>(&typeInfo);
  }
} // namespace

CLuaWldUIProviderTypeInfo::CLuaWldUIProviderTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CLuaWldUIProvider), this);
}

CLuaWldUIProviderTypeInfo::~CLuaWldUIProviderTypeInfo() = default;

const char* CLuaWldUIProviderTypeInfo::GetName() const
{
  return "CLuaWldUIProvider";
}

/**
 * Sets the reflected size to 72 (0x48), declares the CScriptObject base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CLuaWldUIProviderTypeInfo::Init()
{
  size_ = sizeof(moho::CLuaWldUIProvider);
  AddCScriptObjectBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CLuaWldUIProvider` type-info object.
 */
void moho::register_CLuaWldUIProviderTypeInfoStartup()
{
  (void)AcquireCLuaWldUIProviderTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CLuaWldUIProviderTypeInfoStartup_86a3e0,
  moho::register_CLuaWldUIProviderTypeInfoStartup
)
