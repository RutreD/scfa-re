// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiCursorTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/script/CScriptObject.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiCursorTypeInfo& AcquireCMauiCursorTypeInfo()
  {
    static CMauiCursorTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiCursorTypeInfoBootstrap
  {
    CMauiCursorTypeInfoBootstrap()
    {
      moho::register_CMauiCursorTypeInfoStartup();
    }
  };
  CMauiCursorTypeInfoBootstrap gCMauiCursorTypeInfoBootstrap;

  /**
   * Declares CScriptObject as CMauiCursor's reflected base, at offset 0. Without a descriptor for CMauiCursor at all,
   * `LookupRType` throws for the type.
   */
  void AddCScriptObjectBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<moho::CScriptObject>(&typeInfo);
  }
} // namespace

CMauiCursorTypeInfo::CMauiCursorTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiCursor), this);
}

CMauiCursorTypeInfo::~CMauiCursorTypeInfo() = default;

const char* CMauiCursorTypeInfo::GetName() const
{
  return "CMauiCursor";
}

/**
 * Sets the reflected size to 88 (0x58), declares the CScriptObject base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiCursorTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiCursor);
  AddCScriptObjectBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiCursor` type-info object.
 */
void moho::register_CMauiCursorTypeInfoStartup()
{
  (void)AcquireCMauiCursorTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiCursorTypeInfoStartup_078ca00,
  moho::register_CMauiCursorTypeInfoStartup
)
