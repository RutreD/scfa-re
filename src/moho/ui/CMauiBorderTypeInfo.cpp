// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiBorderTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiBorderTypeInfo& AcquireCMauiBorderTypeInfo()
  {
    static CMauiBorderTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiBorderTypeInfoBootstrap
  {
    CMauiBorderTypeInfoBootstrap()
    {
      moho::register_CMauiBorderTypeInfoStartup();
    }
  };
  CMauiBorderTypeInfoBootstrap gCMauiBorderTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiBorder's reflected base, at offset 0. Without the base edge the reflection graph has
   * CMauiBorder standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiBorderTypeInfo::CMauiBorderTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiBorder), this);
}

CMauiBorderTypeInfo::~CMauiBorderTypeInfo() = default;

const char* CMauiBorderTypeInfo::GetName() const
{
  return "CMauiBorder";
}

/**
 * Sets the reflected size to 372 (0x174), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiBorderTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiBorder);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiBorder` type-info object.
 */
void moho::register_CMauiBorderTypeInfoStartup()
{
  (void)AcquireCMauiBorderTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiBorderTypeInfoStartup_7848c0,
  moho::register_CMauiBorderTypeInfoStartup
)
