// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CInfluenceMapTypeInfo.h"

#include <utility>
#include <typeinfo>

#include "moho/sim/CInfluenceMap.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  moho::CInfluenceMapTypeInfo gCInfluenceMapTypeInfo;
  moho::EThreatTypeTypeInfo gEThreatTypeTypeInfo;

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EThreatType, int> gEThreatTypeSerializer;
} // namespace

namespace moho
{
  CInfluenceMapTypeInfo::CInfluenceMapTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CInfluenceMap), this);
  }

  /**
   * Forces CInfluenceMap RTTI preregistration bootstrap.
   */
  void register_CInfluenceMapTypeInfo()
  {
    (void)gCInfluenceMapTypeInfo;
  }

  /**
   * Forces EThreatType enum-type reflection preregistration storage.
   */
  void register_EThreatTypeTypeInfo()
  {
    (void)gEThreatTypeTypeInfo;
  }

  CInfluenceMapTypeInfo::~CInfluenceMapTypeInfo() = default;

  const char* CInfluenceMapTypeInfo::GetName() const
  {
    return "CInfluenceMap";
  }

  void CInfluenceMapTypeInfo::Init()
  {
    size_ = sizeof(CInfluenceMap);
    scfa::RType::Init();
    Finish();
  }

  EThreatTypeTypeInfo::EThreatTypeTypeInfo()
    : scfa::REnumType()
  {
    scfa::PreRegisterRType(typeid(EThreatType), this);
  }

  EThreatTypeTypeInfo::~EThreatTypeTypeInfo() = default;

  const char* EThreatTypeTypeInfo::GetName() const
  {
    return "EThreatType";
  }

  void EThreatTypeTypeInfo::Init()
  {
    size_ = sizeof(EThreatType);
    scfa::RType::Init();
    AddEnums();
    Finish();
  }

  void EThreatTypeTypeInfo::AddEnums()
  {
    mPrefix = "THREATTYPE_";
    AddEnum(StripPrefix("THREATTYPE_Overall"), std::to_underlying(THREATTYPE_Overall));
    AddEnum(StripPrefix("THREATTYPE_OverallNotAssigned"), std::to_underlying(THREATTYPE_OverallNotAssigned));
    AddEnum(StripPrefix("THREATTYPE_StructuresNotMex"), std::to_underlying(THREATTYPE_StructuresNotMex));
    AddEnum(StripPrefix("THREATTYPE_Structures"), std::to_underlying(THREATTYPE_Structures));
    AddEnum(StripPrefix("THREATTYPE_Naval"), std::to_underlying(THREATTYPE_Naval));
    AddEnum(StripPrefix("THREATTYPE_Air"), std::to_underlying(THREATTYPE_Air));
    AddEnum(StripPrefix("THREATTYPE_Land"), std::to_underlying(THREATTYPE_Land));
    AddEnum(StripPrefix("THREATTYPE_Experimental"), std::to_underlying(THREATTYPE_Experimental));
    AddEnum(StripPrefix("THREATTYPE_Commander"), std::to_underlying(THREATTYPE_Commander));
    AddEnum(StripPrefix("THREATTYPE_Artillery"), std::to_underlying(THREATTYPE_Artillery));
    AddEnum(StripPrefix("THREATTYPE_AntiAir"), std::to_underlying(THREATTYPE_AntiAir));
    AddEnum(StripPrefix("THREATTYPE_AntiSurface"), std::to_underlying(THREATTYPE_AntiSurface));
    AddEnum(StripPrefix("THREATTYPE_AntiSub"), std::to_underlying(THREATTYPE_AntiSub));
    AddEnum(StripPrefix("THREATTYPE_Economy"), std::to_underlying(THREATTYPE_Economy));
    AddEnum(StripPrefix("THREATTYPE_Unknown"), std::to_underlying(THREATTYPE_Unknown));
  }
} // namespace moho

namespace
{
  struct CInfluenceMapTypeInfoBootstrap
  {
    CInfluenceMapTypeInfoBootstrap()
    {
      moho::register_CInfluenceMapTypeInfo();
      moho::register_EThreatTypeTypeInfo();
    }
  };

  CInfluenceMapTypeInfoBootstrap gCInfluenceMapTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CInfluenceMapTypeInfo_50df3b,
  moho::register_CInfluenceMapTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_EThreatTypeTypeInfo_50df3b,
  moho::register_EThreatTypeTypeInfo
)
