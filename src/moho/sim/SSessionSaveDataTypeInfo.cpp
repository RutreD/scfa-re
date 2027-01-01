// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SSessionSaveDataTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/sim/CWldSession.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] scfa::RRef MakeSSessionSaveDataRef(
    SSessionSaveData* const object
  )
  {
    scfa::RRef out{};
    out = scfa::MakeRRef<moho::SSessionSaveData>(object);
    return out;
  }

  [[nodiscard]] SSessionSaveDataTypeInfo& AcquireSSessionSaveDataTypeInfo()
  {
    static SSessionSaveDataTypeInfo sInstance;
    return sInstance;
  }

  struct SSessionSaveDataTypeInfoBootstrap
  {
    SSessionSaveDataTypeInfoBootstrap()
    {
      moho::register_SSessionSaveDataTypeInfoStartup();
    }
  };
  SSessionSaveDataTypeInfoBootstrap gSSessionSaveDataTypeInfoBootstrap;
} // namespace

SSessionSaveDataTypeInfo::SSessionSaveDataTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(SSessionSaveData), this);
}

SSessionSaveDataTypeInfo::~SSessionSaveDataTypeInfo() = default;

const char* SSessionSaveDataTypeInfo::GetName() const
{
  return "SSessionSaveData";
}

void SSessionSaveDataTypeInfo::Init()
{
  size_ = sizeof(moho::SSessionSaveData);
  scfa::RType::Init();
  (void)scfa::BindRTypeLifecycleCallbacks(
    this,
    &SSessionSaveDataTypeInfo::NewRef,
    &SSessionSaveDataTypeInfo::CtrRef,
    &SSessionSaveDataTypeInfo::Delete,
    &SSessionSaveDataTypeInfo::Destruct
  );
  Finish();
}

scfa::RRef SSessionSaveDataTypeInfo::NewRef()
{
  return scfa::NewObjectRef<SSessionSaveData>();
}

scfa::RRef SSessionSaveDataTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const object = scfa::ConstructInStorage<SSessionSaveData>(objectStorage);
  return MakeSSessionSaveDataRef(object);
}

void SSessionSaveDataTypeInfo::Delete(
  void* const objectStorage
)
{
  auto* const object = static_cast<SSessionSaveData*>(objectStorage);
  if (object == nullptr) {
    return;
  }

  delete object;
}

void SSessionSaveDataTypeInfo::Destruct(
  void* const objectStorage
)
{
  auto* const object = static_cast<SSessionSaveData*>(objectStorage);
  object->~SSessionSaveData();
}

void moho::register_SSessionSaveDataTypeInfoStartup()
{
  (void)AcquireSSessionSaveDataTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SSessionSaveDataTypeInfoStartup_c53156,
  moho::register_SSessionSaveDataTypeInfoStartup
)
