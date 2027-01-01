// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/ESiloBuildStageTypeInfo.h"

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] ESiloBuildStageTypeInfo* AcquireESiloBuildStageTypeInfo()
  {
    static ESiloBuildStageTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters the static `ESiloBuildStageTypeInfo` instance.
   */
  [[nodiscard]] scfa::REnumType* preregister_ESiloBuildStageTypeInfo()
  {
    ESiloBuildStageTypeInfo* const typeInfo = AcquireESiloBuildStageTypeInfo();
    scfa::PreRegisterRType(typeid(ESiloBuildStage), typeInfo);
    return typeInfo;
  }

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::ESiloBuildStage, int> gESiloBuildStagePrimitiveSerializer;
} // namespace

ESiloBuildStageTypeInfo::~ESiloBuildStageTypeInfo() = default;

const char* ESiloBuildStageTypeInfo::GetName() const
{
  return "ESiloBuildStage";
}

void ESiloBuildStageTypeInfo::Init()
{
  size_ = sizeof(ESiloBuildStage);
  scfa::RType::Init();
  Finish();
}

/**
 * Registers `ESiloBuildStage` enum type-info.
 */
void moho::register_ESiloBuildStageTypeInfo()
{
  (void)preregister_ESiloBuildStageTypeInfo();
}

namespace
{
  struct ESiloBuildStageReflectionBootstrap
  {
    ESiloBuildStageReflectionBootstrap()
    {
      moho::register_ESiloBuildStageTypeInfo();
    }
  };

  [[maybe_unused]] ESiloBuildStageReflectionBootstrap gESiloBuildStageReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_ESiloBuildStageTypeInfo_ea41ff,
  moho::register_ESiloBuildStageTypeInfo
)

SCFA_PREREGISTER_INIT(
  AcquireESiloBuildStageTypeInfo_ea41ff,
  AcquireESiloBuildStageTypeInfo
)
