// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/RObjectTypeInfo.h"

#include <typeinfo>
#include "scfa/core/reflection/StaticInitPhase.h"

using TypeInfo = scfa::RObjectTypeInfo;

namespace
{
  [[nodiscard]] TypeInfo& Acquire()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      scfa::register_RObjectTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

scfa::RObjectTypeInfo::RObjectTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(scfa::RObject), this);
}

scfa::RObjectTypeInfo::~RObjectTypeInfo() = default;

const char* scfa::RObjectTypeInfo::GetName() const
{
  return "RObject";
}

void scfa::RObjectTypeInfo::Init()
{
  size_ = sizeof(scfa::RObject);
  scfa::RType::Init();
  Finish();
}

void scfa::register_RObjectTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_RObjectTypeInfoStartup_ff3b37,
  scfa::register_RObjectTypeInfoStartup
)
