// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/SAiReservedTransportBoneTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/SAiReservedTransportBone.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

scfa::RType* SAiReservedTransportBone::sType = nullptr;

namespace
{
  [[nodiscard]] SAiReservedTransportBoneTypeInfo* AcquireSAiReservedTransportBoneTypeInfo()
  {
    static SAiReservedTransportBoneTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Initializes the startup-owned `SAiReservedTransportBoneTypeInfo` instance
   * and preregisters RTTI for `SAiReservedTransportBone`.
   */
  [[nodiscard]] scfa::RType* preregister_SAiReservedTransportBoneTypeInfoStartup()
  {
    SAiReservedTransportBoneTypeInfo* const typeInfo = AcquireSAiReservedTransportBoneTypeInfo();
    scfa::PreRegisterRType(typeid(SAiReservedTransportBone), typeInfo);
    return typeInfo;
  }
} // namespace

SAiReservedTransportBoneTypeInfo::~SAiReservedTransportBoneTypeInfo() = default;

const char* SAiReservedTransportBoneTypeInfo::GetName() const
{
  return "SAiReservedTransportBone";
}

void SAiReservedTransportBoneTypeInfo::Init()
{
  size_ = sizeof(SAiReservedTransportBone);
  scfa::RType::Init();
  Finish();
}

/**
 * Registers `SAiReservedTransportBone` type-info.
 */
void moho::register_SAiReservedTransportBoneTypeInfo()
{
  (void)preregister_SAiReservedTransportBoneTypeInfoStartup();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SAiReservedTransportBoneTypeInfo_147354,
  moho::register_SAiReservedTransportBoneTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_SAiReservedTransportBoneTypeInfoStartup_147354,
  preregister_SAiReservedTransportBoneTypeInfoStartup
)
