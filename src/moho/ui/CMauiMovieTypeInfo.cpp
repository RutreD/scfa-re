// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CMauiMovieTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CMauiMovieTypeInfo& AcquireCMauiMovieTypeInfo()
  {
    static CMauiMovieTypeInfo sInstance;
    return sInstance;
  }

  struct CMauiMovieTypeInfoBootstrap
  {
    CMauiMovieTypeInfoBootstrap()
    {
      moho::register_CMauiMovieTypeInfoStartup();
    }
  };
  CMauiMovieTypeInfoBootstrap gCMauiMovieTypeInfoBootstrap;

  /**
   * Declares CMauiControl as CMauiMovie's reflected base, at offset 0. Without the base edge the reflection graph has
   * CMauiMovie standing alone.
   */
  void AddCMauiControlBase(
    scfa::RType& typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CMauiControl>(&typeInfo);
  }
} // namespace

CMauiMovieTypeInfo::CMauiMovieTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CMauiMovie), this);
}

CMauiMovieTypeInfo::~CMauiMovieTypeInfo() = default;

const char* CMauiMovieTypeInfo::GetName() const
{
  return "CMauiMovie";
}

/**
 * Sets the reflected size to 360 (0x168), declares the CMauiControl base, then
 * runs the base initialiser and finishes the descriptor.
 */
void CMauiMovieTypeInfo::Init()
{
  size_ = sizeof(moho::CMauiMovie);
  AddCMauiControlBase(*this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CMauiMovie` type-info object.
 */
void moho::register_CMauiMovieTypeInfoStartup()
{
  (void)AcquireCMauiMovieTypeInfo();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CMauiMovieTypeInfoStartup_79ecd0,
  moho::register_CMauiMovieTypeInfoStartup
)
