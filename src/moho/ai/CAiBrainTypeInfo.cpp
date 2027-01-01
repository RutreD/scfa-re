// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiBrainTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiBrain.h"
#include "moho/script/CScriptObject.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiBrainTypeInfo& AcquireCAiBrainTypeInfo()
  {
    static CAiBrainTypeInfo sInstance;
    return sInstance;
  }

  /**
   * Registers `CScriptObject` as one reflected base lane for `CAiBrain`.
   */
  void AddCScriptObjectBaseToCAiBrainType(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<CScriptObject>(typeInfo);
  }

  struct CAiBrainTypeInfoStartupBootstrap
  {
    CAiBrainTypeInfoStartupBootstrap()
    {
      moho::register_CAiBrainTypeInfoStartup();
    }
  };

  CAiBrainTypeInfoStartupBootstrap gCAiBrainTypeInfoStartupBootstrap;
} // namespace

/**
 * Preregisters `CAiBrain` RTTI for this type-info helper.
 */
CAiBrainTypeInfo::CAiBrainTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CAiBrain), this);
}

CAiBrainTypeInfo::~CAiBrainTypeInfo() = default;

const char* CAiBrainTypeInfo::GetName() const
{
  return "CAiBrain";
}

void CAiBrainTypeInfo::Init()
{
  size_ = sizeof(CAiBrain);
  scfa::RType::Init();
  AddCScriptObjectBaseToCAiBrainType(this);
  Finish();
}

/**
 * Ensures startup construction of `CAiBrainTypeInfo`.
 */
void moho::register_CAiBrainTypeInfoStartup()
{
  (void)AcquireCAiBrainTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAiBrainTypeInfoStartup_776a4f,
  moho::register_CAiBrainTypeInfoStartup
)
