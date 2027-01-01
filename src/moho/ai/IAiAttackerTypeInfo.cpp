// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiAttackerTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiAttacker.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] IAiAttackerTypeInfo* AcquireIAiAttackerTypeInfo()
  {
    static IAiAttackerTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Initializes the startup-owned `IAiAttackerTypeInfo` instance and
   * preregisters RTTI for `IAiAttacker`.
   */
  [[nodiscard]] scfa::RType* preregister_IAiAttackerTypeInfoStartup()
  {
    auto* const typeInfo = AcquireIAiAttackerTypeInfo();
    scfa::PreRegisterRType(typeid(IAiAttacker), typeInfo);
    return typeInfo;
  }

} // namespace

IAiAttackerTypeInfo::~IAiAttackerTypeInfo() = default;

const char* IAiAttackerTypeInfo::GetName() const
{
  return "IAiAttacker";
}

void IAiAttackerTypeInfo::Init()
{
  size_ = sizeof(IAiAttacker);
  scfa::RType::Init();

  AddBase_Broadcaster_EAiAttackerEvent(this);

  Finish();
}

/**
 * Resolves and caches the `Broadcaster<EAiAttackerEvent>` reflected type, then adds it as a base field of `typeInfo` at
 * the subobject's offset. Unlike the offset-0 AddBase helpers this base is not at the start of `IAiAttacker`.
 */
void IAiAttackerTypeInfo::AddBase_Broadcaster_EAiAttackerEvent(
  scfa::RType* const typeInfo
)
{
  scfa::RType* baseType = Broadcaster<EAiAttackerEvent>::sType;
  if (!baseType) {
    baseType = scfa::LookupRType(typeid(Broadcaster<EAiAttackerEvent>));
    Broadcaster<EAiAttackerEvent>::sType = baseType;
  }

  if (typeInfo == nullptr || baseType == nullptr) {
    return;
  }

  scfa::AddReflectedBaseType(typeInfo, baseType, offsetof(IAiAttacker, mListeners));
}

/**
 * Registers `IAiAttacker` type-info object and installs process-exit cleanup.
 */
void moho::register_IAiAttackerTypeInfo()
{
  auto* const type = static_cast<IAiAttackerTypeInfo*>(preregister_IAiAttackerTypeInfoStartup());
  IAiAttacker::sType = type;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_IAiAttackerTypeInfo_d7aa45,
  moho::register_IAiAttackerTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_IAiAttackerTypeInfoStartup_d7aa45,
  preregister_IAiAttackerTypeInfoStartup
)
