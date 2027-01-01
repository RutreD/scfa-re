// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiTransportImplTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiTransportImpl.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiTransportImplTypeInfo* AcquireCAiTransportImplTypeInfo()
  {
    static CAiTransportImplTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Registers `IAiTransport` as the zero-offset base of the transport implementation type, caching the descriptor in
   * `IAiTransport::sType` on first lookup.
   */
  void AddBaseIAiTransportToCAiTransportImplTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<IAiTransport>(typeInfo);
  }
} // namespace

/**
 * Preregisters `CAiTransportImpl` RTTI so lookup resolves to this type
 * helper.
 */
CAiTransportImplTypeInfo::CAiTransportImplTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CAiTransportImpl), this);
}

CAiTransportImplTypeInfo::~CAiTransportImplTypeInfo() = default;

const char* CAiTransportImplTypeInfo::GetName() const
{
  return "CAiTransportImpl";
}

void CAiTransportImplTypeInfo::Init()
{
  size_ = sizeof(CAiTransportImpl);
  scfa::RType::Init();

  AddBaseIAiTransportToCAiTransportImplTypeInfo(this);

  Finish();
}

/**
 * Registers `CAiTransportImpl` type-info object and installs process-exit
 * cleanup.
 */
void moho::register_CAiTransportImplTypeInfo()
{
  (void)AcquireCAiTransportImplTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAiTransportImplTypeInfo_aad447,
  moho::register_CAiTransportImplTypeInfo
)
