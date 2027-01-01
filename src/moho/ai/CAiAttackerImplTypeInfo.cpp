// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstddef>
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiAttackerImplTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/LAiAttackerImplTypeInfo.h"
#include "moho/ai/IAiAttacker.h"
#include "moho/script/CScriptObject.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiAttackerImplTypeInfo* AcquireCAiAttackerImplTypeInfo()
  {
    static CAiAttackerImplTypeInfo sInstance;
    return &sInstance;
  }

  struct AiAttackerRecoveryBootstrap
  {
    AiAttackerRecoveryBootstrap()
    {
      (void)moho::register_CAiAttackerImplTypeInfo();
      (void)moho::register_LAiAttackerImplTypeInfo();
    }
  };

  [[maybe_unused]] AiAttackerRecoveryBootstrap gAiAttackerRecoveryBootstrap;
} // namespace

/**
 * Preregisters `CAiAttackerImpl` RTTI so the reflection table resolves to the
 * helper.
 */
CAiAttackerImplTypeInfo::CAiAttackerImplTypeInfo()
{
  scfa::PreRegisterRType(typeid(CAiAttackerImpl), this);
}

CAiAttackerImplTypeInfo::~CAiAttackerImplTypeInfo() = default;

const char* CAiAttackerImplTypeInfo::GetName() const
{
  return "CAiAttackerImpl";
}

void CAiAttackerImplTypeInfo::AddBase_IAiAttacker(
  scfa::RType* const typeInfo
)
{
  scfa::AddBaseIfPresent(typeInfo, scfa::RTypeOf<IAiAttacker>(), 0x00);
}

/**
 * CScriptObject is the second base, after IAiAttacker.
 */
void CAiAttackerImplTypeInfo::AddBase_CScriptObject(
  scfa::RType* const typeInfo
)
{
  scfa::AddBaseIfPresent(
    typeInfo, scfa::RTypeOf<CScriptObject>(), scfa::BaseSubobjectOffset<CAiAttackerImpl, CScriptObject>()
  );
}

void CAiAttackerImplTypeInfo::Init()
{
  size_ = sizeof(moho::CAiAttackerImpl);
  scfa::RType::Init();

  AddBase_IAiAttacker(this);
  AddBase_CScriptObject(this);

  Finish();
}

/**
 * Registers `CAiAttackerImpl` type-info object and installs process-exit
 * cleanup.
 */
void moho::register_CAiAttackerImplTypeInfo()
{
  (void)AcquireCAiAttackerImplTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAiAttackerImplTypeInfo_5671da,
  moho::register_CAiAttackerImplTypeInfo
)
