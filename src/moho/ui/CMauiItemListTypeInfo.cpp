// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiItemListTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiItemListTypeInfo& AcquireCMauiItemListTypeInfo()
  {
    static CMauiItemListTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiItemListTypeInfoBootstrap
  {
    CMauiItemListTypeInfoBootstrap()
    {
      moho::register_CMauiItemListTypeInfoStartup();
    }
  };
  CMauiItemListTypeInfoBootstrap gCMauiItemListTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiItemList's reflected base, at offset 0. Without the base edge the reflection graph
   * has CMauiItemList standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiItemListTypeInfo::CMauiItemListTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiItemList), this);
}

CMauiItemListTypeInfo::~CMauiItemListTypeInfo() = default;

const char* CMauiItemListTypeInfo::GetName() const
{
  return "CMauiItemList";
}

/**
 * Sets the reflected size to 344 (0x158), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiItemListTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiItemList);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiItemList` type-info object.
 */
void moho::register_CMauiItemListTypeInfoStartup()
{
  (void)AcquireCMauiItemListTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiItemListTypeInfoStartup_7991f0,
  moho::register_CMauiItemListTypeInfoStartup
)
