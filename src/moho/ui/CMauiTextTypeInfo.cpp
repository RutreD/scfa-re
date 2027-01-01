// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiTextTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiTextTypeInfo& AcquireCMauiTextTypeInfo()
  {
    static CMauiTextTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiTextTypeInfoBootstrap
  {
    CMauiTextTypeInfoBootstrap()
    {
      moho::register_CMauiTextTypeInfoStartup();
    }
  };
  CMauiTextTypeInfoBootstrap gCMauiTextTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiText's reflected base, at offset 0. Without the base edge the reflection graph has
   * CMauiText standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiTextTypeInfo::CMauiTextTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiText), this);
}

CMauiTextTypeInfo::~CMauiTextTypeInfo() = default;

const char* CMauiTextTypeInfo::GetName() const
{
  return "CMauiText";
}

/**
 * Sets the reflected size to 404 (0x194), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiTextTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiText);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiText` type-info object.
 */
void moho::register_CMauiTextTypeInfoStartup()
{
  (void)AcquireCMauiTextTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiTextTypeInfoStartup_7a2a90,
  moho::register_CMauiTextTypeInfoStartup
)
