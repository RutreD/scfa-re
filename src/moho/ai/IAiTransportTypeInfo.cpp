// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiTransportTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiTransport.h"
#include "moho/unit/Broadcaster.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] IAiTransportTypeInfo* AcquireIAiTransportTypeInfo()
  {
    static IAiTransportTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Registers `Broadcaster<EAiTransportEvent>` as the base at the listener-link subobject inside
   * `IAiTransport`.
   */
  void AddBaseBroadcasterToIAiTransportTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    using BroadcasterEvent = Broadcaster<EAiTransportEvent>;
    if (BroadcasterEvent::sType == nullptr) {
      BroadcasterEvent::sType = scfa::LookupRType(typeid(BroadcasterEvent));
    }

    scfa::RType* const baseType = BroadcasterEvent::sType;
    if (baseType == nullptr) {
      return;
    }

    scfa::AddReflectedBaseType(typeInfo, baseType, scfa::BaseSubobjectOffset<IAiTransport, BroadcasterEvent>());
  }
} // namespace

/**
 * Preregisters `IAiTransport` RTTI so lookup resolves to this type helper.
 */
IAiTransportTypeInfo::IAiTransportTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(IAiTransport), this);
}

IAiTransportTypeInfo::~IAiTransportTypeInfo() = default;

const char* IAiTransportTypeInfo::GetName() const
{
  return "IAiTransport";
}

void IAiTransportTypeInfo::Init()
{
  size_ = sizeof(IAiTransport);
  scfa::RType::Init();

  AddBaseBroadcasterToIAiTransportTypeInfo(this);

  Finish();
}

/**
 * Registers `IAiTransport` type-info object and installs process-exit
 * cleanup.
 */
void moho::register_IAiTransportTypeInfo()
{
  (void)AcquireIAiTransportTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_IAiTransportTypeInfo_a7ca8a,
  moho::register_IAiTransportTypeInfo
)
