// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaObjectTypeInfo.h"

#include <typeinfo>

#include "lua/LuaObject.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace LuaPlus;

/**
 * Builds the static descriptor on the first call - construction is what
 * preregisters `LuaObject` - and returns it.
 */
scfa::RType* LuaPlus::register_LuaObjectTypeInfo()
{
  static LuaObjectTypeInfo sInstance;
  return &sInstance;
}

LuaObjectTypeInfo::LuaObjectTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(LuaObject), this);
}

LuaObjectTypeInfo::~LuaObjectTypeInfo() = default;

const char* LuaObjectTypeInfo::GetName() const
{
  return "LuaObject";
}

void LuaObjectTypeInfo::Init()
{
  size_ = sizeof(LuaObject);
  scfa::RType::Init();
  Finish();
}

/**
 * Phase-1 pre-registration: publish the descriptor before any consumer calls
 * scfa::LookupRType(typeid(LuaObject)). See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_LuaObjectTypeInfo_be9ef0,
  LuaPlus::register_LuaObjectTypeInfo
)
