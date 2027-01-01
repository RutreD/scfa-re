// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/SAttachPointTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiTransportImpl.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] SAttachPointTypeInfo* AcquireSAttachPointTypeInfo()
  {
    static SAttachPointTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Initializes the startup-owned `SAttachPointTypeInfo` instance and
   * preregisters RTTI for `SAttachPoint`.
   */
  [[nodiscard]] scfa::RType* preregister_SAttachPointTypeInfoStartup()
  {
    SAttachPointTypeInfo* const typeInfo = AcquireSAttachPointTypeInfo();
    scfa::PreRegisterRType(typeid(SAttachPoint), typeInfo);
    return typeInfo;
  }
} // namespace

SAttachPointTypeInfo::~SAttachPointTypeInfo() = default;

const char* SAttachPointTypeInfo::GetName() const
{
  return "SAttachPoint";
}

void SAttachPointTypeInfo::Init()
{
  size_ = sizeof(SAttachPoint);
  scfa::RType::Init();
  Finish();
}

/**
 * Registers `SAttachPoint` type-info.
 */
void moho::register_SAttachPointTypeInfo()
{
  (void)preregister_SAttachPointTypeInfoStartup();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SAttachPointTypeInfo_1ad790,
  moho::register_SAttachPointTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_SAttachPointTypeInfoStartup_1ad790,
  preregister_SAttachPointTypeInfoStartup
)
