// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiReconDBTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiReconDB.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] IAiReconDBTypeInfo* AcquireIAiReconDBTypeInfo()
  {
    static IAiReconDBTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

/**
 * Preregisters `IAiReconDB` RTTI into the reflection lookup table.
 */
IAiReconDBTypeInfo::IAiReconDBTypeInfo()
{
  scfa::PreRegisterRType(typeid(IAiReconDB), this);
}

IAiReconDBTypeInfo::~IAiReconDBTypeInfo() = default;

/**
 * Returns `"IAiReconDB"` for reflection name lookup.
 */
const char* IAiReconDBTypeInfo::GetName() const
{
  return "IAiReconDB";
}

/**
 * Sets reflected size to `sizeof(IAiReconDB)`, runs base `RType::Init()`,
 * then closes registration with `Finish()`.
 */
void IAiReconDBTypeInfo::Init()
{
  size_ = sizeof(IAiReconDB);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `IAiReconDBTypeInfo` helper and installs process-exit cleanup.
 */
void moho::register_IAiReconDBTypeInfo()
{
  (void)AcquireIAiReconDBTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_IAiReconDBTypeInfo_254042,
  moho::register_IAiReconDBTypeInfo
)
