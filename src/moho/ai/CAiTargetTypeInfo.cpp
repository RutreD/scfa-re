// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiTargetTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiTarget.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiTargetTypeInfo* AcquireCAiTargetTypeInfo()
  {
    static CAiTargetTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

/**
 * Preregisters `CAiTarget` RTTI so lookup resolves to this type helper.
 */
CAiTargetTypeInfo::CAiTargetTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CAiTarget), this);
}

CAiTargetTypeInfo::~CAiTargetTypeInfo() = default;

/**
 * Returns the reflection type name literal for CAiTarget.
 */
const char* CAiTargetTypeInfo::GetName() const
{
  return "CAiTarget";
}

/**
 * Writes `size_` for CAiTarget, then performs base-init/finalization.
 */
void CAiTargetTypeInfo::Init()
{
  size_ = sizeof(CAiTarget);
  scfa::RType::Init();
  Finish();
}

/**
 * Registers `CAiTarget` type-info object and installs process-exit cleanup.
 */
void moho::register_CAiTargetTypeInfo()
{
  (void)AcquireCAiTargetTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAiTargetTypeInfo_7df6d1,
  moho::register_CAiTargetTypeInfo
)
