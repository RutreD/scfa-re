// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/CUIWorldMeshTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/debug/RDebugOverlayReflectionHelpers.h"
#include "moho/ui/CUIWorldMesh.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CUIWorldMeshTypeInfo& Acquire()
  {
    static CUIWorldMeshTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      moho::register_CUIWorldMeshTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

CUIWorldMeshTypeInfo::CUIWorldMeshTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CUIWorldMesh), this);
}

CUIWorldMeshTypeInfo::~CUIWorldMeshTypeInfo() = default;

const char* CUIWorldMeshTypeInfo::GetName() const
{
  return "CUIWorldMesh";
}

void CUIWorldMeshTypeInfo::Init()
{
  size_ = sizeof(moho::CUIWorldMesh);
  debug_reflection::AddBaseCScriptObject(this);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs the `CUIWorldMesh` type-info object.
 */
void moho::register_CUIWorldMeshTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CUIWorldMeshTypeInfoStartup_9897a7,
  moho::register_CUIWorldMeshTypeInfoStartup
)
