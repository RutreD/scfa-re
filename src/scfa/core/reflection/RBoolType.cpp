// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/RBoolType.h"

#include <cstring>
#include <typeinfo>
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  [[nodiscard]] boolTypeInfo& Acquire()
  {
    static boolTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      register_boolTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

/**
 * Parses "0"/"false"/"no" as false and "1"/"true"/"yes" as true
 * (case-insensitive). Returns true on success.
 */
bool RBoolType::SetLexical(
  const scfa::RRef& ref,
  const char* const str
) const
{
  auto* const out = static_cast<bool*>(ref.mObj);
  if (_stricmp(str, "0") == 0 || _stricmp(str, "false") == 0 || _stricmp(str, "no") == 0) {
    *out = false;
    return true;
  }
  if (_stricmp(str, "1") == 0 || _stricmp(str, "true") == 0 || _stricmp(str, "yes") == 0) {
    *out = true;
    return true;
  }
  return false;
}

/**
 * Returns "true" or "false" based on the bool value referenced by ref.mObj.
 */
fa::string RBoolType::GetLexical(
  const scfa::RRef& ref
) const
{
  const auto* const value = static_cast<const bool*>(ref.mObj);
  return *value ? fa::string{"true"} : fa::string{"false"};
}

RBoolType::~RBoolType() = default;

boolTypeInfo::boolTypeInfo()
  : RBoolType()
{
  scfa::PreRegisterRType(typeid(bool), this);
}

boolTypeInfo::~boolTypeInfo() = default;

const char* boolTypeInfo::GetName() const
{
  return "bool";
}

/**
 * Sets size = 1 and finalizes.
 */
void boolTypeInfo::Init()
{
  size_ = sizeof(bool);
  scfa::RType::Init();
  Finish();
}

void register_boolTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_boolTypeInfoStartup_ca8f89,
  register_boolTypeInfoStartup
)
