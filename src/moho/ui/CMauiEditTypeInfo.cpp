// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiEditTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiEditTypeInfo& AcquireCMauiEditTypeInfo()
  {
    static CMauiEditTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiEditTypeInfoBootstrap
  {
    CMauiEditTypeInfoBootstrap()
    {
      moho::register_CMauiEditTypeInfoStartup();
    }
  };
  CMauiEditTypeInfoBootstrap gCMauiEditTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiEdit's reflected base, at offset 0. Without the base edge the reflection graph has
   * CMauiEdit standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiEditTypeInfo::CMauiEditTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiEdit), this);
}

CMauiEditTypeInfo::~CMauiEditTypeInfo() = default;

const char* CMauiEditTypeInfo::GetName() const
{
  return "CMauiEdit";
}

/**
 * Sets the reflected size to 408 (0x198), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiEditTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiEdit);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiEdit` type-info object.
 */
void moho::register_CMauiEditTypeInfoStartup()
{
  (void)AcquireCMauiEditTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiEditTypeInfoStartup_78ee90,
  moho::register_CMauiEditTypeInfoStartup
)
