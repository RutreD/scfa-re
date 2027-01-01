// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/RTypeTypeInfo.h"
#include "scfa/core/reflection/Reflection.h"

#include <typeinfo>
#include "scfa/core/reflection/StaticInitPhase.h"

using TypeInfo = scfa::RTypeTypeInfo;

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
      scfa::register_RTypeTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

scfa::RTypeTypeInfo::RTypeTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(scfa::RType), this);
}

scfa::RTypeTypeInfo::~RTypeTypeInfo() = default;

const char* scfa::RTypeTypeInfo::GetName() const
{
  return "RType";
}

/**
 * Registers `RObject` as `RType`'s reflected base at offset 0.
 */
void scfa::RTypeTypeInfo::AddBase_RObject(
  scfa::RType* const typeInfo
)
{
  static scfa::RType* sRObjectType = nullptr;
  if (!sRObjectType) {
    sRObjectType = scfa::LookupRType(typeid(scfa::RObject));
  }
  scfa::AddBaseIfPresent(typeInfo, sRObjectType, 0);
}

void scfa::RTypeTypeInfo::Init()
{
  size_ = sizeof(scfa::RType);
  scfa::RType::Init();
  AddBase_RObject(this);
  Finish();
}

void scfa::register_RTypeTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_RTypeTypeInfoStartup_668427,
  scfa::register_RTypeTypeInfoStartup
)
