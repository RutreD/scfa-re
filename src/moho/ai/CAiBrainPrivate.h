// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Private to moho/ai: helpers the pieces of the former CAiBrain.cpp share.

#include "moho/ai/CAiBrain.h"
#include "platform/Interlocked.h"
#include "legacy/math/X87Math.h"

#include "legacy/algorithms/Sort.h"
#include "legacy/exceptions/StdExcept.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <new>
#include <string>
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/ai/CAiPersonality.h"
#include "moho/ai/EEconResourceTypeInfo.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"

#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptEvent.h"
#include "moho/serialization/SBuildReserveInfo.h"
#include "moho/serialization/typeinfo/SBuildReserveInfoTypeInfo.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CArmyStats.h"
#include "moho/sim/CInfluenceMap.h"
#include "moho/sim/SConditionTriggerTypes.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/CPlatoon.h"
#include "moho/sim/CSquad.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/resource/CSimResources.h"
#include "moho/resource/ResourceDeposit.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "moho/sim/STIMap.h"
#include "moho/math/Vector3f.h"
#include "moho/math/Segment3.h"
#include "platform/Platform.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/unit/core/Unit.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;
namespace moho
{

  int cfunc_CAiBrainCreateUnitNearSpot(lua_State* luaContext);
  int cfunc_CAiBrainCreateUnitNearSpotL(LuaPlus::LuaState* state);
  int cfunc_CAiBrainCreateResourceBuildingNearest(lua_State* luaContext);
  int cfunc_CAiBrainCreateResourceBuildingNearestL(LuaPlus::LuaState* state);
  int cfunc_CAiBrainFindPlaceToBuild(lua_State* luaContext);
  int cfunc_CAiBrainFindPlaceToBuildL(LuaPlus::LuaState* state);

  /**
   * in CUnitCallTeleport.cpp; forward-declared here so the build-order helper below can invoke it by name. The
   * top-level `const` on every pointer parameter is required.
   */
  [[nodiscard]] bool TryBuildStructureAt(
    SCoordsVec2* const tryPos,
    const RUnitBlueprint* const blueprint,
    Sim* const sim,
    const int border,
    const bool wholeMap,
    const bool doCoerce,
    const bool useSkirt
  );

  /**
   * Records one `(builder, command)` weak reservation pair in
   * `brain->mBuildStructureMap` at `where`.
   */
  void func_ScheduleBuildStructure(Unit* builder, CAiBrain* brain, CUnitCommand* command, moho::math::Vector2i where);
} // namespace moho

namespace
{

  struct SAttackVectorGridRow
  {
    std::int32_t mNextColumn = 0;      // next cell to record
    fa::vector<int> mOccupancyWords{}; // one bit per column
  };

  /**
   * Drops one reservation out of both owners' weak chains, command lane first and unit lane second. Each lane is
   * `~WeakPtr<T>`'s own body: splice the node out of the chain its `ownerLinkSlot` names.
   */
  void UnlinkBuildReservation(
    SBuildReserveInfo& reservation
  ) noexcept
  {
    reservation.mCom.UnlinkFromOwnerChain();
    reservation.mUnit.UnlinkFromOwnerChain();
  }

  /**
   * Moves one reservation's two weak lanes onto the owners `source` names, unlinking each from whatever chain it is in
   * first -- `WeakPtr<T>::operator=` on each lane, i.e. `ResetFromOwnerLinkSlot(source-lane's slot)`.
   */
  void RebindBuildReservation(
    SBuildReserveInfo& destination,
    const SBuildReserveInfo& source
  ) noexcept
  {
    destination.mUnit = source.mUnit;
    destination.mCom = source.mCom;
  }

  using BuildReserveMapStorage = moho::SBuildStructurePositionMap;

  [[nodiscard]] scfa::RType* ResolveBuildReserveKeyType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(moho::math::Vector2i));
      if (!type) {
        type = scfa::REF_FindFirstTypeNamed({"Wm3::IVector2<int>", "Wm3::Vector2i", "Vector2i"});
      }
    }
    return type;
  }

  [[nodiscard]] scfa::RType* ResolveBuildReserveValueType()
  {
    scfa::RType* type = moho::SBuildReserveInfo::sType;
    if (!type) {
      type = scfa::LookupRType(typeid(moho::SBuildReserveInfo));
      if (!type) {
        type = moho::preregister_SBuildReserveInfoTypeInfo();
      }
      moho::SBuildReserveInfo::sType = type;
    }
    return type;
  }

  class BuildReserveMapTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Frees the `RType` base's two `fa::vector<RField>` storage lanes (`bases_` and `fields_`), and conditionally
     * deletes `this`.
     */
    ~BuildReserveMapTypeInfo() override = default;

    /**
     * Builds `"map<key,value>"` once from the reflected key and value
     * descriptors' own names and returns it.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName = scfa::STR_Printf(
        "map<%s,%s>", ResolveBuildReserveKeyType()->GetName(), ResolveBuildReserveValueType()->GetName()
      );
      return sName.c_str();
    }

    /**
     * Renders the reflected map as `"<base RType lexical>, size=<count>"`.
     */
    [[nodiscard]] fa::string GetLexical(
      const scfa::RRef& ref
    ) const override
    {
      const fa::string base = scfa::RType::GetLexical(ref);
      const auto* const mapObject = static_cast<const BuildReserveMapStorage*>(ref.mObj);
      const int count = mapObject ? static_cast<int>(mapObject->size()) : 0;
      return scfa::STR_Printf("%s, size=%d", base.c_str(), count);
    }

    /**
     * Clears destination storage, then reads `count` serialized `moho::math::IVector2<int> -> moho::SBuildReserveInfo`
     * pairs from the archive and inserts them by key.
     */
    static void SerLoad(
      scfa::ReadArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      auto* const mapObject = static_cast<BuildReserveMapStorage*>(objectPtr);
      if (!archive || !mapObject) {
        return;
      }

      unsigned int count = 0u;
      archive->ReadCount(&count);
      mapObject->clear();

      scfa::RType* const keyType = ResolveBuildReserveKeyType();
      scfa::RType* const valueType = ResolveBuildReserveValueType();
      SCFA_ASSERT(keyType != nullptr);
      SCFA_ASSERT(valueType != nullptr);
      if (!keyType || !valueType) {
        return;
      }

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (unsigned int i = 0u; i < count; ++i) {
        moho::math::Vector2i key{};
        moho::SBuildReserveInfo value{};
        archive->Read(keyType, &key, owner);
        archive->Read(valueType, &value, owner);

        // The deserialized value's two weak lanes are already linked into their
        // owners' chains, so the map entry takes them over by rebinding rather
        // than by copying the raw link fields - the same hand-off
        // `func_ScheduleBuildStructure` performs from its staging pair.
        RebindBuildReservation((*mapObject)[key], value);
        UnlinkBuildReservation(value);
      }
    }

    /**
     * Serializes one `std::map<moho::math::IVector2<int>,moho::SBuildReserveInfo>` payload by writing each key/value
     * pair through reflected type lanes.
     */
    static void SerSave(
      scfa::WriteArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      const auto* const mapObject = static_cast<const BuildReserveMapStorage*>(objectPtr);
      if (!archive || !mapObject) {
        return;
      }

      archive->WriteUInt(static_cast<unsigned int>(mapObject->size()));

      scfa::RType* const keyType = ResolveBuildReserveKeyType();
      scfa::RType* const valueType = ResolveBuildReserveValueType();
      SCFA_ASSERT(keyType != nullptr);
      SCFA_ASSERT(valueType != nullptr);
      if (!keyType || !valueType) {
        return;
      }

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (auto it = mapObject->begin(); it != mapObject->end(); ++it) {
        moho::math::Vector2i key = it->first;
        moho::SBuildReserveInfo value = it->second;
        archive->Write(keyType, &key, owner);
        archive->Write(valueType, &value, owner);
      }
    }

    /**
     * Sets reflected size/version metadata (`size_ = 0x0C`, matching every other `RMapType<K,V>` specialization's
     * shared tree control-block size) and binds the key/value pair (de)serialize callbacks.
     */
    void Init() override
    {
      size_ = sizeof(moho::SBuildStructurePositionMap);
      version_ = 1;
      serLoadFunc_ = &BuildReserveMapTypeInfo::SerLoad;
      serSaveFunc_ = &BuildReserveMapTypeInfo::SerSave;
    }
  };

  [[nodiscard]] BuildReserveMapTypeInfo& AcquireBuildReserveMapTypeInfo()
  {
    static BuildReserveMapTypeInfo sInstance;
    return sInstance;
  }

  /**
   * Constructs/preregisters reflection metadata for
   * `std::map<moho::math::IVector2<int>,moho::SBuildReserveInfo>`.
   */
  [[maybe_unused]] [[nodiscard]] scfa::RType* preregister_BuildReserveMapTypeInfo()
  {
    BuildReserveMapTypeInfo& typeInfo = AcquireBuildReserveMapTypeInfo();
    scfa::PreRegisterRType(typeid(BuildReserveMapStorage), &typeInfo);
    return &typeInfo;
  }

  constexpr int kAiBrainAllianceAnySentinel = 3;
} // namespace
