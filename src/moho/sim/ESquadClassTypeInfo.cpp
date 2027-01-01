// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/ESquadClassTypeInfo.h"

#include <utility>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  /**
   * Constructs one static `ESquadClassTypeInfo` object and pre-registers RTTI
   * ownership for `ESquadClass`.
   */
  scfa::REnumType* ConstructESquadClassTypeInfo()
  {
    static moho::ESquadClassTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(moho::ESquadClass), &sInstance);
    return &sInstance;
  }

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::ESquadClass, int> gESquadClassSerializer;
} // namespace

namespace moho
{
  ESquadClassTypeInfo::~ESquadClassTypeInfo() = default;

  const char* ESquadClassTypeInfo::GetName() const
  {
    return "ESquadClass";
  }

  void ESquadClassTypeInfo::Init()
  {
    size_ = sizeof(ESquadClass);
    scfa::RType::Init();
    AddEnums();
    Finish();
  }

  void ESquadClassTypeInfo::AddEnums()
  {
    mPrefix = "SQUADCLASS_";
    AddEnum(StripPrefix("SQUADCLASS_Unassigned"), std::to_underlying(ESquadClass::Unassigned));
    AddEnum(StripPrefix("SQUADCLASS_Attack"), std::to_underlying(ESquadClass::Attack));
    AddEnum(StripPrefix("SQUADCLASS_Artillery"), std::to_underlying(ESquadClass::Artillery));
    AddEnum(StripPrefix("SQUADCLASS_Guard"), std::to_underlying(ESquadClass::Guard));
    AddEnum(StripPrefix("SQUADCLASS_Support"), std::to_underlying(ESquadClass::Support));
    AddEnum(StripPrefix("SQUADCLASS_Scout"), std::to_underlying(ESquadClass::Scout));
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  ConstructESquadClassTypeInfo_542e07,
  ConstructESquadClassTypeInfo
)
