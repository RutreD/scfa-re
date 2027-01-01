// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/script/ScriptedDecalTypeInfo.h"

#include <typeinfo>

#include "moho/script/ScriptedDecal.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  /**
   * Registers CScriptObject as reflected base at zero offset.
   */
  void AddBase_CScriptObject(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* baseType = CScriptObject::StaticGetClass();
    if (!baseType) {
      baseType = scfa::LookupRType(typeid(CScriptObject));
    }

    scfa::AddReflectedBaseType(typeInfo, baseType);
  }
} // namespace

ScriptedDecalTypeInfo::~ScriptedDecalTypeInfo() = default;

const char* ScriptedDecalTypeInfo::GetName() const
{
  return "ScriptedDecal";
}

void ScriptedDecalTypeInfo::Init()
{
  size_ = sizeof(ScriptedDecal);
  AddBase_CScriptObject(this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs/preregisters RTTI metadata for `moho::ScriptedDecal`.
 */
[[nodiscard]] scfa::RType* preregister_ScriptedDecalTypeInfo()
{
  static ScriptedDecalTypeInfo typeInfo;
  scfa::PreRegisterRType(typeid(ScriptedDecal), &typeInfo);
  return &typeInfo;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_ScriptedDecalTypeInfo_3ff0a1,
  preregister_ScriptedDecalTypeInfo
)
