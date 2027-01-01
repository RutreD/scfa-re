// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CEconStorageTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/sim/CEconStorage.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CEconStorageTypeInfo& Acquire()
  {
    static CEconStorageTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      moho::register_CEconStorageTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

CEconStorageTypeInfo::CEconStorageTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CEconStorage), this);
}

CEconStorageTypeInfo::~CEconStorageTypeInfo() = default;

const char* CEconStorageTypeInfo::GetName() const
{
  return "CEconStorage";
}

void CEconStorageTypeInfo::Init()
{
  size_ = sizeof(moho::CEconStorage);
  scfa::RType::Init();
  Finish();
}

void moho::register_CEconStorageTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CEconStorageTypeInfoStartup_e016aa,
  moho::register_CEconStorageTypeInfoStartup
)
