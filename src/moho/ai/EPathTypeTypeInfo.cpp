// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/EPathTypeTypeInfo.h"

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiPathSpline.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] EPathTypeTypeInfo* AcquireEPathTypeTypeInfo()
  {
    static EPathTypeTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EPathType, int> gEPathTypePrimitiveSerializer;
} // namespace

/**
 * Constructs the `EPathType` enum reflection descriptor and hands it to
 * `scfa::PreRegisterRType` so the enum resolves through `scfa::LookupRType`.
 */
EPathTypeTypeInfo::EPathTypeTypeInfo()
  : scfa::REnumType()
{
  scfa::PreRegisterRType(typeid(EPathType), this);
}

EPathTypeTypeInfo::~EPathTypeTypeInfo() = default;

const char* EPathTypeTypeInfo::GetName() const
{
  return "EPathType";
}

void EPathTypeTypeInfo::Init()
{
  size_ = sizeof(EPathType);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs/preregisters startup RTTI descriptor for `EPathType`.
 */
void moho::register_EPathTypeTypeInfo()
{
  (void)AcquireEPathTypeTypeInfo();
}

namespace
{
  struct EPathTypeTypeInfoBootstrap
  {
    EPathTypeTypeInfoBootstrap()
    {
      moho::register_EPathTypeTypeInfo();
    }
  };

  [[maybe_unused]] EPathTypeTypeInfoBootstrap gEPathTypeTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EPathTypeTypeInfo_22c3ce,
  moho::register_EPathTypeTypeInfo
)

SCFA_PREREGISTER_INIT(
  AcquireEPathTypeTypeInfo_22c3ce,
  AcquireEPathTypeTypeInfo
)
