// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaStateTypeInfo.h"

#include <typeinfo>

#include "lua/LuaObject.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace LuaPlus;

/**
 * Builds the static descriptor on the first call - construction is what
 * preregisters `LuaState` - and returns it.
 */
scfa::RType* LuaPlus::register_LuaStateTypeInfo()
{
  static LuaStateTypeInfo sInstance;
  return &sInstance;
}

LuaStateTypeInfo::LuaStateTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(LuaState), this);
}

LuaStateTypeInfo::~LuaStateTypeInfo() = default;

const char* LuaStateTypeInfo::GetName() const
{
  return "LuaState";
}

void LuaStateTypeInfo::Init()
{
  size_ = sizeof(LuaState);
  scfa::RType::Init();
  Finish();
}

/**
 * Phase-1 pre-registration: publish the descriptor before any consumer calls
 * scfa::LookupRType(typeid(LuaState)). See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_LuaStateTypeInfo_bea040,
  LuaPlus::register_LuaStateTypeInfo
)
