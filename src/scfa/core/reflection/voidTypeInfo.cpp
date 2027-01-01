// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/voidTypeInfo.h"

#include <typeinfo>
#include "scfa/core/reflection/StaticInitPhase.h"

using TypeInfo = voidTypeInfo;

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
      register_voidTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

voidTypeInfo::voidTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(void), this);
}

voidTypeInfo::~voidTypeInfo() = default;

const char* voidTypeInfo::GetName() const
{
  return "void";
}

void voidTypeInfo::Init()
{
  size_ = 0;
  scfa::RType::Init();
  Finish();
}

void register_voidTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_voidTypeInfoStartup_e05f0b,
  register_voidTypeInfoStartup
)
