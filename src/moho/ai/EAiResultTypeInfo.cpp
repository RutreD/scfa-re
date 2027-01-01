// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/EAiResultTypeInfo.h"

#include <cstdlib>
#include <cstdint>
#include <new>
#include "moho/ai/EAiResult.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EAiResult, int> gEAiResultPrimitiveSerializer;

  /**
   * Constructs the static `EAiResult` enum type-info object and preregisters RTTI.
   */
  scfa::REnumType* construct_EAiResultTypeInfo()
  {
    static moho::EAiResultTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(moho::EAiResult), &sInstance);
    return &sInstance;
  }

} // namespace

EAiResultTypeInfo::~EAiResultTypeInfo() = default;

/**
 * Returns the reflection type name literal for EAiResult.
 */
const char* EAiResultTypeInfo::GetName() const
{
  return "EAiResult";
}

/**
 * Writes enum width and finalizes metadata.
 */
void EAiResultTypeInfo::Init()
{
  size_ = sizeof(EAiResult);
  scfa::RType::Init();
  Finish();
}

namespace moho
{
  /**
   * Registers the static `EAiResult` type-info object.
   */
  void register_EAiResultTypeInfo()
  {
    (void)construct_EAiResultTypeInfo();
  }

} // namespace moho

namespace
{
  struct EAiResultTypeInfoBootstrap
  {
    EAiResultTypeInfoBootstrap()
    {
      moho::register_EAiResultTypeInfo();
    }
  };

  EAiResultTypeInfoBootstrap gEAiResultTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EAiResultTypeInfo_003fd7,
  moho::register_EAiResultTypeInfo
)

SCFA_PREREGISTER_INIT(
  construct_EAiResultTypeInfo_003fd7,
  construct_EAiResultTypeInfo
)
