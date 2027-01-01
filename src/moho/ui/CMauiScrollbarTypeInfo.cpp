// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiScrollbarTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiScrollbarTypeInfo& AcquireCMauiScrollbarTypeInfo()
  {
    static CMauiScrollbarTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiScrollbarTypeInfoBootstrap
  {
    CMauiScrollbarTypeInfoBootstrap()
    {
      moho::register_CMauiScrollbarTypeInfoStartup();
    }
  };
  CMauiScrollbarTypeInfoBootstrap gCMauiScrollbarTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiScrollbar's reflected base, at offset 0. Without the base edge the reflection graph
   * has CMauiScrollbar standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiScrollbarTypeInfo::CMauiScrollbarTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiScrollbar), this);
}

CMauiScrollbarTypeInfo::~CMauiScrollbarTypeInfo() = default;

const char* CMauiScrollbarTypeInfo::GetName() const
{
  return "CMauiScrollbar";
}

/**
 * Sets the reflected size to 344 (0x158), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiScrollbarTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiScrollbar);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiScrollbar` type-info object.
 */
void moho::register_CMauiScrollbarTypeInfoStartup()
{
  (void)AcquireCMauiScrollbarTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiScrollbarTypeInfoStartup_7a0360,
  moho::register_CMauiScrollbarTypeInfoStartup
)
