// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiGroupTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiGroupTypeInfo& AcquireCMauiGroupTypeInfo()
  {
    static CMauiGroupTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiGroupTypeInfoBootstrap
  {
    CMauiGroupTypeInfoBootstrap()
    {
      moho::register_CMauiGroupTypeInfoStartup();
    }
  };
  CMauiGroupTypeInfoBootstrap gCMauiGroupTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiGroup's reflected base, at offset 0. Without the base edge the reflection graph has
   * CMauiGroup standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiGroupTypeInfo::CMauiGroupTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiGroup), this);
}

CMauiGroupTypeInfo::~CMauiGroupTypeInfo() = default;

const char* CMauiGroupTypeInfo::GetName() const
{
  return "CMauiGroup";
}

/**
 * Sets the reflected size to 284 (0x11C), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiGroupTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiGroup);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiGroup` type-info object.
 */
void moho::register_CMauiGroupTypeInfoStartup()
{
  (void)AcquireCMauiGroupTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiGroupTypeInfoStartup_797130,
  moho::register_CMauiGroupTypeInfoStartup
)
