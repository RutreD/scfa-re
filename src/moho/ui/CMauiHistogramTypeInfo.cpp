// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiHistogramTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiHistogramTypeInfo& AcquireCMauiHistogramTypeInfo()
  {
    static CMauiHistogramTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiHistogramTypeInfoBootstrap
  {
    CMauiHistogramTypeInfoBootstrap()
    {
      moho::register_CMauiHistogramTypeInfoStartup();
    }
  };
  CMauiHistogramTypeInfoBootstrap gCMauiHistogramTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiHistogram's reflected base, at offset 0. Without the base edge the reflection graph
   * has CMauiHistogram standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiHistogramTypeInfo::CMauiHistogramTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiHistogram), this);
}

CMauiHistogramTypeInfo::~CMauiHistogramTypeInfo() = default;

const char* CMauiHistogramTypeInfo::GetName() const
{
  return "CMauiHistogram";
}

/**
 * Sets the reflected size to 308 (0x134), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiHistogramTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiHistogram);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiHistogram` type-info object.
 */
void moho::register_CMauiHistogramTypeInfoStartup()
{
  (void)AcquireCMauiHistogramTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiHistogramTypeInfoStartup_797650,
  moho::register_CMauiHistogramTypeInfoStartup
)
