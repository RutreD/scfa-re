// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiBitmapTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiBitmapTypeInfo& AcquireCMauiBitmapTypeInfo()
  {
    static CMauiBitmapTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiBitmapTypeInfoBootstrap
  {
    CMauiBitmapTypeInfoBootstrap()
    {
      moho::register_CMauiBitmapTypeInfoStartup();
    }
  };
  CMauiBitmapTypeInfoBootstrap gCMauiBitmapTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiBitmap's reflected base, at offset 0. Without the base edge the reflection graph has
   * CMauiBitmap standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiBitmapTypeInfo::CMauiBitmapTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiBitmap), this);
}

CMauiBitmapTypeInfo::~CMauiBitmapTypeInfo() = default;

const char* CMauiBitmapTypeInfo::GetName() const
{
  return "CMauiBitmap";
}

/**
 * Sets the reflected size to 396 (0x18C), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiBitmapTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiBitmap);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiBitmap` type-info object.
 */
void moho::register_CMauiBitmapTypeInfoStartup()
{
  (void)AcquireCMauiBitmapTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  CMauiBitmapTypeInfoStartupPreregister,
  moho::register_CMauiBitmapTypeInfoStartup
)
