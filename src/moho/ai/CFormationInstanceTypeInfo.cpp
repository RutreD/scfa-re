// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CFormationInstanceTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/IFormationInstance.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  /**
   * Registers `IFormationInstance` as one reflected base lane for
   * `CFormationInstance`.
   */
  void AddIFormationInstanceBaseToCFormationInstanceType(
    scfa::RType* const typeInfo
  )
  {
    if (!IFormationInstance::sType) {
      IFormationInstance::sType = scfa::LookupRType(typeid(IFormationInstance));
    }

    typeInfo->AddBase(scfa::RField{IFormationInstance::sType->GetName(), IFormationInstance::sType, 0});
  }

  [[nodiscard]] CFormationInstanceTypeInfo& CFormationInstanceTypeInfoSingleton()
  {
    static CFormationInstanceTypeInfo sInstance;
    return sInstance;
  }
} // namespace

CFormationInstanceTypeInfo::CFormationInstanceTypeInfo()
{
  scfa::PreRegisterRType(typeid(CFormationInstance), this);
}

const char* CFormationInstanceTypeInfo::GetName() const
{
  return "CFormationInstance";
}

void CFormationInstanceTypeInfo::Init()
{
  size_ = sizeof(CFormationInstance);
  scfa::RType::Init();
  AddIFormationInstanceBaseToCFormationInstanceType(this);
  Finish();
}

void moho::register_CFormationInstanceTypeInfo()
{
  (void)CFormationInstanceTypeInfoSingleton();
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CFormationInstanceTypeInfo_4a1f9d,
  moho::register_CFormationInstanceTypeInfo
)
