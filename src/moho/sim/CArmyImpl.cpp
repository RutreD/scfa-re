// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CArmyImpl.h"

#include "moho/sim/FafGameVersion.h"
#include "scfa/core/profiling/Profiler.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>
#include <typeinfo>

#include "CArmyLuaFunctionRegistrations.h"
#include "CArmyStats.h"
#include "CPlatoon.h"
#include "CSquad.h"
#include "CEconomy.h"
#include "moho/ai/SteeringAhead.h"
#include "CInfluenceMap.h"
#include "UserArmy.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "legacy/math/X87Math.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/containers/BVIntSet.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/entity/EntityDb.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/path/PathAhead.h"
#include "moho/path/PathTables.h"
#include "moho/sim/ArmyUnitSetVectorReflection.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/CSimConCommand.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptObject.h"
#include "moho/unit/core/Unit.h"
#include "moho/task/CTaskThread.h"
#include "moho/console/CConCommand.h"
#include "scfa/core/utils/Logging.h"
#include "Sim.h"
#include "SSTIArmyConstantData.h"
#include "platform/NumberText.h"

namespace
{
  void DestroyPlatoonPool(
    moho::ArmyPool& pool
  )
  {
    // Binary dispatches the slot-2 scalar deleting destructor per platoon,
    // which is exactly what `delete` emits through CScriptObject's virtual dtor.
    for (moho::CPlatoon** it = pool.platoons.begin(); it != pool.platoons.end(); ++it) {
      delete *it;
    }

    pool.platoons.ResetStorageToInline();
  }

  /**
   * Installs a new path queue on the army, tearing down whatever it replaces. The teardown lives with the queue
   * (`PathQueue::Move`).
   */
  void ReplacePathFinderOwnedPointer(
    moho::PathQueue*& field,
    moho::PathQueue* const value
  )
  {
    moho::PathQueue::Move(&field, value);
  }

  void DestroyArmyEconomyInfo(
    moho::CEconomy*& economyInfo
  )
  {
    if (economyInfo == nullptr) {
      return;
    }

    // `CEconomy` deleting destructor -- `mConsumptionData` unlinks, then
    // `mExtraStorage` takes its storage back out (Chng(-1)).
    delete economyInfo;
    economyInfo = nullptr;
  }

  /**
   * Per element across `[first, last)`: releases the category set's own heap-backed entity storage (if any), rebinds it
   * to inline storage.
   */
  void TeardownEntitySetRange(
    moho::EntitySetTemplate<moho::Unit>* const first,
    moho::EntitySetTemplate<moho::Unit>* const last
  )
  {
    for (moho::EntitySetTemplate<moho::Unit>* it = first; it != last; ++it) {
      it->mVec.ResetStorageToInline();

      if (it->mNext != nullptr && it->mPrev != nullptr) {
        it->ListUnlink();
        continue;
      }

      it->mNext = it;
      it->mPrev = it;
    }
  }

  constexpr const char* kCAiBrainTypeNames[] = {"Moho::CAiBrain", "CAiBrain"};
  constexpr const char* kCAiReconDBImplTypeNames[] = {"Moho::CAiReconDBImpl", "CAiReconDBImpl"};
  constexpr const char* kIAiReconDBTypeNames[] = {"Moho::IAiReconDB", "IAiReconDB"};
  constexpr const char* kCEconomyTypeNames[] = {"Moho::CEconomy", "CEconomy"};
  constexpr const char* kPathQueueTypeNames[] = {"Moho::PathQueue", "PathQueue"};
  constexpr const char* kCPlatoonTypeNames[] = {"Moho::CPlatoon", "CPlatoon"};
  constexpr const char* kEntitySetTemplateUnitVectorTypeNames[] = {
    "vector<Moho::EntitySetTemplate<Moho::Unit>>",
    "vector<Moho::EntitySetTemplate<Moho::Unit> >",
    "vector<EntitySetTemplate<Unit>>"
  };

  scfa::RType* gCAiBrainType = nullptr;
  scfa::RType* gCAiReconDBImplType = nullptr;
  scfa::RType* gIAiReconDBType = nullptr;
  scfa::RType* gCEconomyType = nullptr;
  scfa::RType* gPathQueueType = nullptr;
  scfa::RType* gCPlatoonType = nullptr;
  scfa::RType* gEntitySetTemplateUnitVectorType = nullptr;

  template <std::size_t NameCount>
  [[nodiscard]] scfa::RType* ResolveTypeByNames(
    scfa::RType*& slot,
    const char* const (&typeNames)[NameCount]
  )
  {
    if (slot) {
      return slot;
    }

    for (const char* const typeName : typeNames) {
      if (!typeName || !*typeName) {
        continue;
      }

      slot = scfa::REF_FindTypeNamed(typeName);
      if (slot != nullptr) {
        return slot;
      }
    }

    return nullptr;
  }

  [[nodiscard]] scfa::RType* ResolveCAiBrainType()
  {
    return ResolveTypeByNames(gCAiBrainType, kCAiBrainTypeNames);
  }

  [[nodiscard]] scfa::RType* ResolveCAiReconDBImplType()
  {
    return ResolveTypeByNames(gCAiReconDBImplType, kCAiReconDBImplTypeNames);
  }

  [[nodiscard]] scfa::RType* ResolveIAiReconDBType()
  {
    return ResolveTypeByNames(gIAiReconDBType, kIAiReconDBTypeNames);
  }

  [[nodiscard]] scfa::RType* ResolveCEconomyType()
  {
    return ResolveTypeByNames(gCEconomyType, kCEconomyTypeNames);
  }

  [[nodiscard]] scfa::RType* ResolvePathQueueType()
  {
    return ResolveTypeByNames(gPathQueueType, kPathQueueTypeNames);
  }

  [[nodiscard]] scfa::RType* ResolveCPlatoonType()
  {
    return ResolveTypeByNames(gCPlatoonType, kCPlatoonTypeNames);
  }

  /**
   * Upcasts one reflected reference lane to `CPlatoon` and returns the
   * resulting object pointer (or null on mismatch).
   */
  [[nodiscard]] moho::CPlatoon* UpcastCPlatoonRef(
    const scfa::RRef& source
  )
  {
    return static_cast<moho::CPlatoon*>(scfa::REF_UpcastPtr(source, ResolveCPlatoonType()).mObj);
  }

  /**
   * Reads one tracked pointer lane, enforces owned-pointer transition
   * (`Unowned -> Owned`), and upcasts to `CPlatoon`.
   */
  [[nodiscard]] moho::CPlatoon* ReadOwnedCPlatoonPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    if (tracked.state != scfa::TrackedPointerState::Unowned) {
      throw scfa::SerializationError("Ownership clash while loading an archive");
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    moho::CPlatoon* const platoon = UpcastCPlatoonRef(source);
    if (!platoon) {
      scfa::RType* expectedType = moho::CPlatoon::sType;
      if (!expectedType) {
        expectedType = scfa::LookupRType(typeid(moho::CPlatoon));
        moho::CPlatoon::sType = expectedType;
      }

      const char* const expectedName = expectedType ? expectedType->GetName() : "CPlatoon";
      const char* const actualName = tracked.type ? tracked.type->GetName() : "null";
      const fa::string message = scfa::STR_Printf(
        "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
        "instead",
        expectedName ? expectedName : "CPlatoon",
        actualName ? actualName : "null"
      );
      throw scfa::SerializationError(message.c_str());
    }

    tracked.state = scfa::TrackedPointerState::Owned;
    return platoon;
  }

  /**
   * Writes one `CPlatoon` tracked-pointer lane as `Owned` through archive
   * pointer serialization.
   */
  void WriteOwnedCPlatoonPointer(
    scfa::WriteArchive* archive,
    moho::CPlatoon* platoon,
    const scfa::RRef& ownerRef
  )
  {
    archive->WritePointer<moho::CPlatoon>(platoon, scfa::TrackedPointerState::Owned, ownerRef);
  }

  /**
   * Writes one `CPlatoon` tracked-pointer lane as `Unowned` through archive
   * pointer serialization.
   */
  void WriteUnownedCPlatoonPointer(
    scfa::WriteArchive* archive,
    moho::CPlatoon* platoon,
    const scfa::RRef& ownerRef
  )
  {
    archive->WritePointer<moho::CPlatoon>(platoon, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  [[nodiscard]] scfa::RType* ResolveEntitySetTemplateUnitVectorType()
  {
    if (!gEntitySetTemplateUnitVectorType) {
      gEntitySetTemplateUnitVectorType = scfa::ResolveEntitySetTemplateUnitVectorType();
      if (!gEntitySetTemplateUnitVectorType) {
        gEntitySetTemplateUnitVectorType =
          ResolveTypeByNames(gEntitySetTemplateUnitVectorType, kEntitySetTemplateUnitVectorTypeNames);
      }
    }
    return gEntitySetTemplateUnitVectorType;
  }

  template <class TObject>
  [[nodiscard]] scfa::RType* ResolveDynamicTypeOr(
    scfa::RType* const fallbackType,
    const TObject* const object
  )
  {
    if (object == nullptr) {
      return fallbackType;
    }

    if constexpr (std::is_polymorphic_v<TObject>) {
      if (scfa::RType* const dynamicType = scfa::LookupRType(typeid(*object)); dynamicType != nullptr) {
        return dynamicType;
      }
    }

    return fallbackType;
  }

  void PromoteTrackedPointerToOwned(
    scfa::TrackedPointerInfo& tracked
  )
  {
    if (tracked.object == nullptr) {
      return;
    }

    if (tracked.state == scfa::TrackedPointerState::Unowned) {
      tracked.state = scfa::TrackedPointerState::Owned;
      return;
    }

    SCFA_ASSERT(tracked.state == scfa::TrackedPointerState::Owned);
  }

  template <class TObject>
  [[nodiscard]] TObject* DecodeTrackedPointer(
    const scfa::TrackedPointerInfo& tracked,
    scfa::RType* const expectedType
  )
  {
    if (tracked.object == nullptr) {
      return nullptr;
    }

    if (expectedType != nullptr && tracked.type != nullptr) {
      scfa::RRef source{};
      source.mObj = tracked.object;
      source.mType = tracked.type;
      const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
      return static_cast<TObject*>(upcast.mObj);
    }

    return static_cast<TObject*>(tracked.object);
  }

  template <class TObject>
  [[nodiscard]] TObject* ReadPointerTyped(
    scfa::ReadArchive* const archive,
    const scfa::RRef& owner,
    scfa::RType* const expectedType,
    bool owned
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, owner);
    if (owned) {
      PromoteTrackedPointerToOwned(tracked);
    }
    return DecodeTrackedPointer<TObject>(tracked, expectedType);
  }

  template <class TObject>
  void WritePointerTyped(
    scfa::WriteArchive* const archive,
    const TObject* const object,
    scfa::RType* const objectType,
    const scfa::TrackedPointerState trackedState,
    const scfa::RRef& owner
  )
  {
    scfa::RRef objectRef{};
    objectRef.mObj = const_cast<TObject*>(object);
    objectRef.mType = (object != nullptr) ? objectType : nullptr;
    scfa::WriteRawPointer(archive, objectRef, trackedState, owner);
  }

  template <class TObject>
  void ReplaceDeleteOwnedPointer(
    TObject*& field,
    TObject* const value
  )
  {
    TObject* const prior = field;
    if (prior == value) {
      return;
    }

    field = value;
    SCFA_NONVIRTUAL_DESTROY(delete prior);
  }

  void ReplaceEconomyOwnedPointer(
    moho::CEconomy*& field,
    moho::CEconomy* const value
  )
  {
    moho::CEconomy* prior = field;
    if (prior == value) {
      return;
    }

    field = value;
    DestroyArmyEconomyInfo(prior);
  }

  [[nodiscard]] moho::BVIntSet& CategoryWordRangeAsBitset(
    moho::EntityCategorySet& range
  ) noexcept
  {
    return range.mBits;
  }

  void MarkAllArmyUnitsNeedSyncGameData(
    moho::CArmyImpl& army
  )
  {
    if (army.Simulation == nullptr || army.Simulation->mEntityDB == nullptr) {
      return;
    }

    const std::uint32_t armyIndex = static_cast<std::uint32_t>(army.mConstDat.mArmyIndex);
    moho::CEntityDbAllUnitsNode* node = army.Simulation->mEntityDB->AllUnitsEnd(armyIndex);
    const moho::CEntityDbAllUnitsNode* const endNode = army.Simulation->mEntityDB->AllUnitsEnd(armyIndex + 1u);
    while (node != endNode) {
      moho::Unit* const unit = moho::EntityDB::UnitFromAllUnitsNode(node);
      if (unit == nullptr) {
        break;
      }

      unit->MarkNeedsSyncGameData();
      node = moho::EntityDB::NextAllUnitsNode(node);
    }
  }

  void ResetArmyPoolPlatoons(
    moho::ArmyPool& pool
  )
  {
    pool.platoons.RebindInlineNoFree();
  }

  void ReserveArmyPoolPlatoons(
    moho::ArmyPool& pool,
    const std::size_t requiredCount
  )
  {
    auto& platoons = pool.platoons;
    const std::size_t currentCap = platoons.Capacity();
    if (requiredCount <= currentCap) {
      return;
    }

    moho::CPlatoon** const currentBegin = platoons.Data();
    const std::size_t currentSize = platoons.Size();
    auto* const newBegin = static_cast<moho::CPlatoon**>(operator new[](requiredCount * sizeof(moho::CPlatoon*)));
    if (currentSize > 0u) {
      memmove_s(newBegin, requiredCount * sizeof(moho::CPlatoon*), currentBegin, currentSize * sizeof(moho::CPlatoon*));
    }

    if (!platoons.UsingInlineStorage()) {
      operator delete[](currentBegin);
    } else {
      // Preserve fastvector_n inline header contract before switching to heap storage.
      platoons.SaveInlineCapacityHeader();
    }

    platoons.AdoptRawBufferNoFree(newBegin, currentSize, requiredCount);
  }

  void CopyArmyPoolPlatoons(
    moho::ArmyPool& dst,
    const moho::ArmyPool& src
  )
  {
    if (&dst == &src) {
      return;
    }

    auto& dstPlatoons = dst.platoons;
    const auto& srcPlatoons = src.platoons;
    const std::size_t dstSize = dstPlatoons.Size();
    const std::size_t srcSize = srcPlatoons.Size();
    const moho::CPlatoon* const* srcBegin = srcPlatoons.Data();
    moho::CPlatoon** dstBegin = dstPlatoons.Data();

    if (dstSize >= srcSize) {
      if (srcSize > 0u) {
        memmove_s(dstBegin, srcSize * sizeof(moho::CPlatoon*), srcBegin, srcSize * sizeof(moho::CPlatoon*));
      }
      dstPlatoons.SetSizeUnchecked(srcSize);
      return;
    }

    const std::size_t dstCap = dstPlatoons.Capacity();
    if (srcSize > dstCap) {
      ReserveArmyPoolPlatoons(dst, srcSize);
      dstBegin = dstPlatoons.Data();
    }

    if (dstSize > 0u) {
      memmove_s(dstBegin, dstSize * sizeof(moho::CPlatoon*), srcBegin, dstSize * sizeof(moho::CPlatoon*));
    }

    const std::size_t tailCount = srcSize - dstSize;
    if (tailCount > 0u) {
      memmove_s(
        dstBegin + dstSize, tailCount * sizeof(moho::CPlatoon*), srcBegin + dstSize, tailCount * sizeof(moho::CPlatoon*)
      );
    }
    dstPlatoons.SetSizeUnchecked(srcSize);
  }

  [[nodiscard]] fa::string GetUnitUniqueName(
    const moho::Unit* unit
  )
  {
    if (unit == nullptr) {
      return fa::string();
    }

    const moho::Entity* const entity = static_cast<const moho::Entity*>(unit);
    return entity->GetUniqueName();
  }

  [[nodiscard]] fa::string GetSquadClassLexical(
    const moho::ESquadClass squadClass
  )
  {
    switch (squadClass) {
    case moho::ESquadClass::Unassigned:
      return fa::string("Unassigned");
    case moho::ESquadClass::Attack:
      return fa::string("Attack");
    case moho::ESquadClass::Artillery:
      return fa::string("Artillery");
    case moho::ESquadClass::Guard:
      return fa::string("Guard");
    case moho::ESquadClass::Support:
      return fa::string("Support");
    case moho::ESquadClass::Scout:
      return fa::string("Scout");
    default:
      break;
    }

    char numeric[32] = {};
    std::snprintf(numeric, sizeof(numeric), "%d", static_cast<int>(squadClass));
    return fa::string(numeric);
  }

  [[nodiscard]] moho::EntitySetTemplate<moho::Unit>* ResolveCategorySetForUnit(
    moho::CArmyImpl* army,
    moho::Unit* unit
  )
  {
    if (army == nullptr || unit == nullptr) {
      return nullptr;
    }

    const moho::RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint == nullptr) {
      return nullptr;
    }

    const std::uint32_t categoryBitIndex = blueprint->mBlueprintOrdinal;
    if (categoryBitIndex < army->UnitCategoryBaseIndex || categoryBitIndex > army->UnitCategoryMaxIndex) {
      return nullptr;
    }

    moho::EntitySetTemplate<moho::Unit>* const setsBegin = army->UnitCategorySets.begin();
    if (setsBegin == nullptr) {
      return nullptr;
    }

    const std::size_t relativeIndex = static_cast<std::size_t>(categoryBitIndex - army->UnitCategoryBaseIndex);
    moho::EntitySetTemplate<moho::Unit>* const target = setsBegin + relativeIndex;
    if (
      moho::EntitySetTemplate<moho::Unit>* const setsEnd = army->UnitCategorySets.end();
      setsEnd != nullptr && target >= setsEnd
    ) {
      return nullptr;
    }

    return target;
  }

  struct CategoryRuleCursor
  {
    moho::RRuleGameRules* rules;
    const moho::BVIntSet* categoryOrdinals;
    unsigned int currentOrdinal;
  };

  /**
   * Initializes one category-rule traversal cursor with game-rules owner,
   * category ordinal bitset pointer, and first selected ordinal.
   */
  [[nodiscard]] CategoryRuleCursor* InitializeCategoryRuleCursor(
    CategoryRuleCursor* const outCursor,
    moho::RRuleGameRules* const rules,
    const moho::BVIntSet& categoryOrdinals
  ) noexcept
  {
    if (outCursor == nullptr) {
      return nullptr;
    }

    outCursor->rules = rules;
    outCursor->categoryOrdinals = &categoryOrdinals;
    outCursor->currentOrdinal = categoryOrdinals.GetNext(std::numeric_limits<unsigned int>::max());
    return outCursor;
  }

  [[nodiscard]] float GetUnitCapCost(
    const moho::Unit* unit
  )
  {
    if (unit == nullptr) {
      return 0.0f;
    }

    const moho::RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint == nullptr) {
      return 0.0f;
    }

    return blueprint->General.CapCost;
  }

  constexpr const char* kConVarPathArmyBudget = "path_ArmyBudget";
  constexpr const char* kConVarRenderDebugAttackVectors = "AI_RenderDebugAttackVectors";
  constexpr const char* kConVarDebugArmyIndex = "AI_DebugArmyIndex";
  constexpr const char* kConVarRenderDebugPlayableRect = "AI_RenderDebugPlayableRect";
  constexpr const char* kArmyPoolName = "ArmyPool";
  constexpr const char* kOnDestroyScriptName = "OnDestroy";

  void SetArmyFloatStatValue(
    moho::CArmyStats* const stats,
    const char* const statPath,
    const float value
  )
  {
    if (stats == nullptr || statPath == nullptr || *statPath == '\0') {
      return;
    }

    moho::CArmyStatItem* const statItem = stats->GetStringItemCached(statPath);
    if (statItem == nullptr) {
      return;
    }

    statItem->SynchronizeAsFloat();
    statItem->mPrimaryValueBits = std::bit_cast<std::int32_t>(value);
  }

  [[nodiscard]] LuaPlus::LuaObject LuaField(
    const LuaPlus::LuaObject& table,
    const char* const key
  )
  {
    return table[key];
  }

  [[nodiscard]] const char* GetLuaStringField(
    const LuaPlus::LuaObject& table,
    const char* const key,
    const char* const fallback = ""
  )
  {
    LuaPlus::LuaObject value = LuaField(table, key);
    if (value.IsNil()) {
      return fallback;
    }

    const char* const result = value.GetString();
    return result != nullptr ? result : fallback;
  }

  [[nodiscard]] int GetLuaIntegerField(
    const LuaPlus::LuaObject& table,
    const char* const key,
    const int fallback = 0
  )
  {
    LuaPlus::LuaObject value = LuaField(table, key);
    return value.IsNil() ? fallback : value.GetInteger();
  }

  [[nodiscard]] bool GetLuaBooleanField(
    const LuaPlus::LuaObject& table,
    const char* const key,
    const bool fallback = false
  )
  {
    LuaPlus::LuaObject value = LuaField(table, key);
    return value.IsNil() ? fallback : value.GetBoolean();
  }

  [[nodiscard]] LuaPlus::LuaObject LookupScenarioGlobal(
    moho::Sim* const sim,
    const char* const path
  )
  {
    if (sim == nullptr || sim->mLuaState == nullptr || path == nullptr) {
      return LuaPlus::LuaObject{};
    }

    LuaPlus::LuaObject globals = sim->mLuaState->GetGlobals();
    return globals.Lookup(path);
  }

  [[nodiscard]] float ReadScenarioGlobalNumber(
    moho::Sim* const sim,
    const char* const path,
    const float fallback,
    bool* const wasPresent = nullptr
  )
  {
    LuaPlus::LuaObject value = LookupScenarioGlobal(sim, path);
    const bool present = !value.IsNil();
    if (wasPresent != nullptr) {
      *wasPresent = present;
    }
    return present ? static_cast<float>(value.GetNumber()) : fallback;
  }

  [[nodiscard]] int ReadScenarioGlobalInt(
    moho::Sim* const sim,
    const char* const path,
    const int fallback
  )
  {
    bool present = false;
    const float value = ReadScenarioGlobalNumber(sim, path, static_cast<float>(fallback), &present);
    return present ? static_cast<int>(value) : fallback;
  }

  [[nodiscard]] int ResolveMapMaxExtent(
    const moho::Sim* const sim
  ) noexcept
  {
    const moho::CHeightField* const field =
      (sim != nullptr && sim->mMapData != nullptr) ? sim->mMapData->mHeightField.get() : nullptr;
    if (field == nullptr) {
      return 0;
    }

    const int widthExtent = field->width > 0 ? field->width - 1 : 0;
    const int heightExtent = field->height > 0 ? field->height - 1 : 0;
    return std::max(widthExtent, heightExtent);
  }

  [[nodiscard]] int ResolveInfluenceMapGridSize(
    const int mapMaxExtent
  ) noexcept
  {
    return std::max(32, mapMaxExtent / 16);
  }

  [[nodiscard]] int ResolveDefaultPathCapacity(
    const int mapMaxExtent
  ) noexcept
  {
    if (mapMaxExtent < 512) {
      return 500;
    }
    if (mapMaxExtent < 1024) {
      return 1000;
    }
    if (mapMaxExtent < 2048) {
      return 2000;
    }
    if (mapMaxExtent < 4096) {
      return 10000;
    }
    return 20000;
  }

  [[nodiscard]] int ResolveUnitCap(
    const LuaPlus::LuaObject& scenarioInfoOptions
  )
  {
    LuaPlus::LuaObject unitCap = LuaField(scenarioInfoOptions, "UnitCap");
    if (!unitCap.IsString()) {
      return 500;
    }

    const int parsed = platform::ReadInt(unitCap.GetString());
    return parsed != 0 ? parsed : 500;
  }

  [[nodiscard]] int ResolveNoRushTicks(
    const char* const noRushOption
  ) noexcept
  {
    if (noRushOption == nullptr) {
      return 0;
    }

    const std::size_t length = std::strlen(noRushOption);
    std::uint16_t minutes = 0;
    for (std::size_t index = 0; index < length; ++index) {
      minutes = static_cast<std::uint16_t>(minutes * 10u);
      const auto digit = static_cast<std::uint8_t>(noRushOption[index] - '0');
      const auto lowByte = static_cast<std::uint8_t>((minutes & 0xFFu) + digit);
      minutes = static_cast<std::uint16_t>((minutes & 0xFF00u) | lowByte);
    }
    const int ticks = static_cast<std::uint16_t>(minutes * 600u);

    if (std::strcmp(noRushOption, "Off") == 0) {
      return 0;
    }
    return ticks;
  }

  void ApplyNoRushScenarioOptions(
    moho::CArmyImpl& army,
    moho::Sim* const sim,
    const LuaPlus::LuaObject& scenarioInfoOptions
  )
  {
    LuaPlus::LuaObject noRushObject = LuaField(scenarioInfoOptions, "NoRushOption");
    if (noRushObject.IsNil()) {
      return;
    }

    army.mVarDat.mNoRushTimer = ResolveNoRushTicks(noRushObject.GetString());
    army.mVarDat.mNoRushRadius = ReadScenarioGlobalNumber(sim, "ScenarioInfo.norushradius", 100.0f);

    const char* const armyName = army.mConstDat.mArmyName.data();
    char offsetXPath[128] = {};
    char offsetYPath[128] = {};
    std::snprintf(offsetXPath, sizeof(offsetXPath), "ScenarioInfo.norushoffsetX_%s", armyName);
    std::snprintf(offsetYPath, sizeof(offsetYPath), "ScenarioInfo.norushoffsetY_%s", armyName);

    bool hasOffsetX = false;
    bool hasOffsetY = false;
    const float offsetX = ReadScenarioGlobalNumber(sim, offsetXPath, 0.0f, &hasOffsetX);
    const float offsetY = ReadScenarioGlobalNumber(sim, offsetYPath, 0.0f, &hasOffsetY);
    if (!hasOffsetX || !hasOffsetY) {
      army.mVarDat.mNoRushOffset.x = 0.0f;
      army.mVarDat.mNoRushOffset.y = 0.0f;
      return;
    }

    army.mVarDat.mNoRushOffset.x = offsetX;
    army.mVarDat.mNoRushOffset.y = offsetY;
  }

  void ApplyPathCapacityScenarioOptions(
    moho::CArmyImpl& army,
    moho::Sim* const sim,
    const int mapMaxExtent
  )
  {
    const int defaultPathCapacity = ResolveDefaultPathCapacity(mapMaxExtent);
    army.PathCapacityLand = defaultPathCapacity;
    army.PathCapacitySea = defaultPathCapacity;
    army.PathCapacityBoth = defaultPathCapacity;

    army.PathCapacityLand = ReadScenarioGlobalInt(sim, "ScenarioInfo.pathcap_land", army.PathCapacityLand);
    army.PathCapacitySea = ReadScenarioGlobalInt(sim, "ScenarioInfo.pathcap_sea", army.PathCapacitySea);
    army.PathCapacityBoth = ReadScenarioGlobalInt(sim, "ScenarioInfo.pathcap_both", army.PathCapacityBoth);
  }

  /**
   * The getter's copy holds one reference; the field takes its own and `source` lets go at return.
   */
  void AssignRetainedReconGrid(
    std::shared_ptr<moho::CIntelGrid>& destination,
    const std::shared_ptr<moho::CIntelGrid>& source
  ) noexcept
  {
    destination = source;
  }

  void CopyReconGridsFromDatabase(
    moho::CArmyImpl& army
  )
  {
    moho::CAiReconDBImpl* const reconDb = army.AiReconDb;
    if (reconDb == nullptr) {
      return;
    }

    AssignRetainedReconGrid(army.mConstDat.mRadarReconGrid, reconDb->ReconGetRadarGrid());
    AssignRetainedReconGrid(army.mConstDat.mSonarReconGrid, reconDb->ReconGetSonarGrid());
    AssignRetainedReconGrid(army.mConstDat.mVisionReconGrid, reconDb->ReconGetVisionGrid());
    AssignRetainedReconGrid(army.mConstDat.mWaterReconGrid, reconDb->ReconGetWaterGrid());
    AssignRetainedReconGrid(army.mConstDat.mOmniReconGrid, reconDb->ReconGetOmniGrid());
    AssignRetainedReconGrid(army.mConstDat.mRciReconGrid, reconDb->ReconGetRCIGrid());
    AssignRetainedReconGrid(army.mConstDat.mSciReconGrid, reconDb->ReconGetSCIGrid());
    AssignRetainedReconGrid(army.mConstDat.mVciReconGrid, reconDb->ReconGetVCIGrid());
  }
  /**
   * Absorbs binary helpers: The InitializeArmyUnitCategorySets walks the source map directly via
   * VisitUnitBlueprintNodes — no defensive copy, no cleanup destructor.
   */
  void InitializeArmyUnitCategorySets(
    moho::CArmyImpl& army
  )
  {
    army.UnitCategoryBaseIndex = std::numeric_limits<std::uint32_t>::max();
    army.UnitCategoryMaxIndex = 0u;

    if (army.Simulation == nullptr || army.Simulation->mRules == nullptr) {
      return;
    }

    const moho::RRuleGameRulesBlueprintMap& unitBlueprints = army.Simulation->mRules->GetUnitBlueprints();
    if (unitBlueprints.empty()) {
      return;
    }

    std::uint32_t minCategoryBit = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t maxCategoryBit = 0u;
    for (const auto& entry : unitBlueprints) {
      if (auto* const blueprint = static_cast<moho::RUnitBlueprint*>(entry.second); blueprint != nullptr) {
        const auto categoryBit = static_cast<std::uint32_t>(blueprint->mBlueprintOrdinal);
        minCategoryBit = std::min(minCategoryBit, categoryBit);
        maxCategoryBit = std::max(maxCategoryBit, categoryBit);
      }
    }
    if (minCategoryBit == std::numeric_limits<std::uint32_t>::max() || maxCategoryBit < minCategoryBit) {
      return;
    }

    const std::size_t categorySetCount = static_cast<std::size_t>(maxCategoryBit - minCategoryBit) + 1u;
    army.UnitCategorySets.resize(categorySetCount);
    army.UnitCategoryBaseIndex = minCategoryBit;
    army.UnitCategoryMaxIndex = maxCategoryBit;
  }

  void AssignAllUnitsCategoryFilter(
    moho::CArmyImpl& army
  )
  {
    if (army.Simulation == nullptr || army.Simulation->mRules == nullptr) {
      army.mVarDat.mCategoryFilterSet.ResetToEmpty(moho::EntityCategoryHelper{});
      return;
    }

    if (
      const moho::EntityCategorySet* const allUnits = army.Simulation->mRules->GetEntityCategory("ALLUNITS");
      allUnits != nullptr
    ) {
      army.mVarDat.mCategoryFilterSet = *allUnits;
    }
  }

  /**
   * The queue's owner is the sim's `PathTables`; the queue reads its
   * per-footprint cluster maps back out of it during query setup.
   */
  [[nodiscard]] moho::PathTables* PathQueueOwnerLane(
    const moho::Sim* const sim
  ) noexcept
  {
    return (sim != nullptr) ? sim->mPathTables : nullptr;
  }

  [[nodiscard]] bool PlatoonDisbandsOnIdle(
    const moho::CPlatoon* const platoon
  )
  {
    return platoon != nullptr && platoon->mDisbandOnIdle;
  }

  [[nodiscard]] bool IsPlatoonUniqueNameEmpty(
    const moho::CPlatoon* const platoon
  )
  {
    if (platoon == nullptr) {
      return true;
    }

    return ::_stricmp(platoon->mUniqueName.c_str(), "") == 0;
  }

  [[nodiscard]] std::size_t CountPlatoonUnits(
    const moho::CPlatoon* const platoon
  )
  {
    if (platoon == nullptr) {
      return 0u;
    }

    std::size_t unitCount = 0u;
    for (const moho::CSquad* const squad : platoon->mSquadList) {
      if (squad == nullptr) {
        continue;
      }

      unitCount += squad->mUnits.mVec.size();
    }

    return unitCount;
  }

  void RunPlatoonOnDestroyAndDelete(
    moho::CPlatoon* const platoon
  )
  {
    if (platoon == nullptr) {
      return;
    }

    platoon->RunScript(kOnDestroyScriptName);
    delete platoon;
  }

} // namespace

namespace moho
{
  scfa::RType* CArmyImpl::sType = nullptr;

  scfa::RType* CArmyImpl::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CArmyImpl));
    }
    return sType;
  }

  /**
   * Initializes CArmyImpl-owned runtime pointer lanes and binds platoon-pool
   * storage pointers to inline storage.
   */
  CArmyImpl::CArmyImpl()
    : Simulation(nullptr)
    , AiBrain(nullptr)
    , AiReconDb(nullptr)
    , EconomyInfo(nullptr)
    , ArmyPlans()
    , Stats(nullptr)
    , InfluenceMap(nullptr)
    , PathFinder(nullptr)
    , UnknownShared220{}
    , UnitCategorySets()
  {
    PlatoonPool.platoons.RebindInlineNoFree();
  }

  /**
   * Constructs a full scenario-launched army from launch data and Lua setup, then creates the owned economy, AI, recon,
   * influence-map, army-pool, unit-category, and path queue runtime lanes.
   */
  CArmyImpl::CArmyImpl(
    Sim* const sim,
    const std::int32_t armyIndex,
    const ArmyLaunchInfo& launchInfo,
    const LuaPlus::LuaObject& armySetup,
    const LuaPlus::LuaObject& scenarioInfoOptions,
    const bool isFocusArmy
  )
    : CArmyImpl()
  {
    Simulation = sim;
    EconomyInfo = new CEconomy(sim, armyIndex);

    UnitCategoryBaseIndex = std::numeric_limits<std::uint32_t>::max();
    UnitCategoryMaxIndex = 0u;
    UnitCapacity = 1.0f;
    IgnoreUnitCapFlag = 0u;
    PathCapacityLand = 2000;
    PathCapacitySea = 2000;
    PathCapacityBoth = 2000;

    GenerateArmyStart();

    mConstDat.mArmyIndex = armyIndex;
    mConstDat.mArmyName.assign_owned(GetLuaStringField(armySetup, "ArmyName"));
    mConstDat.mPlayerName.assign_owned(GetLuaStringField(armySetup, "PlayerName"));
    ReadProductionScale();
    mConstDat.mIsCivilian = static_cast<std::uint8_t>(GetLuaBooleanField(armySetup, "Civilian") ? 1u : 0u);

    const bool isHuman = GetLuaBooleanField(armySetup, "Human");
    mVarDat.mArmyType.assign_owned(isHuman ? "Human" : GetLuaStringField(armySetup, "AIPersonality"));

    if (mConstDat.mIsCivilian != 0u) {
      const std::uint32_t civilianColor = GetCivilianArmyColor();
      mVarDat.mArmyColorBgra = civilianColor;
      mVarDat.mPlayerColorBgra = civilianColor;
    } else {
      mVarDat.mArmyColorBgra = GetArmyColor(GetLuaIntegerField(armySetup, "ArmyColor") - 1);
      mVarDat.mPlayerColorBgra = GetPlayerColor(GetLuaIntegerField(armySetup, "PlayerColor") - 1);
    }

    mVarDat.mFaction = GetLuaIntegerField(armySetup, "Faction") - 1;
    // The variable data starts as a copy of the new economy's totals (one
    // whole-struct copy, so the u64 max-storage pair is copied whole) and
    // its sharing flag -- the same copy `CopyArmyVariableData` takes at every
    // sync.
    mVarDat.mEconomyTotals = EconomyInfo->mTotals;
    mVarDat.mIsResourceSharingEnabled = EconomyInfo->mResourceSharing;

    mVarDat.mIsAlly = static_cast<std::uint8_t>(isFocusArmy ? 1u : 0u);
    (void)mVarDat.mAllies.Add(static_cast<std::uint32_t>(armyIndex));
    mVarDat.mValidCommandSources = launchInfo.mUnitSources;
    AssignAllUnitsCategoryFilter(*this);

    const int mapMaxExtent = ResolveMapMaxExtent(sim);
    ReplaceDeleteOwnedPointer(InfluenceMap, new CInfluenceMap(ResolveInfluenceMapGridSize(mapMaxExtent), sim, this));
    ReplaceDeleteOwnedPointer(AiBrain, new CAiBrain(this));

    // Defaulting to "none" here disabled fog for every army whenever the
    // scenario carried no FogOfWar option: `CAiReconDBImpl` then skipped its
    // vision and water grids entirely, `GetNewReconFor` took the
    // null-vision-grid arm and answered RECON_LOSNow for every probe, and the
    // whole map -- enemy meshes, blips and build effects alike -- was visible
    // with no intel at all.
    const char* const fogOfWar = GetLuaStringField(scenarioInfoOptions, "FogOfWar");
    ReplaceDeleteOwnedPointer(AiReconDb, CAiReconDBImpl::Create(this, std::strcmp(fogOfWar, "none") != 0));
    CopyReconGridsFromDatabase(*this);

    if (CPlatoon* const pool = MakePlatoon("Pool", "PoolAI"); pool != nullptr) {
      (void)CSquad::AllocateOnPlatoon(pool, ESquadClass::Unassigned, nullptr);
      pool->mUniqueName.assign_owned("ArmyPool");
    }

    ReplaceDeleteOwnedPointer(Stats, new CArmyStats(AiBrain));
    ReplacePathFinderOwnedPointer(PathFinder, new PathQueue(PathQueueOwnerLane(sim)));
    InitializeArmyUnitCategorySets(*this);

    UnitCapacity = static_cast<float>(ResolveUnitCap(scenarioInfoOptions));
    ApplyNoRushScenarioOptions(*this, sim, scenarioInfoOptions);
    ApplyPathCapacityScenarioOptions(*this, sim, mapMaxExtent);
  }

  /**
   * Allocates one scenario army object and forwards the typed launch, Lua army
   * setup, and scenario option payloads into the full CArmyImpl constructor.
   */
  CArmyImpl* AllocateScenarioArmy(
    Sim* const sim,
    const std::int32_t armyIndex,
    const ArmyLaunchInfo& launchInfo,
    const LuaPlus::LuaObject& armySetup,
    const LuaPlus::LuaObject& scenarioInfoOptions,
    const bool isFocusArmy
  )
  {
    void* const storage = ::operator new(sizeof(CArmyImpl));

    try {
      return ::new (storage) CArmyImpl(sim, armyIndex, launchInfo, armySetup, scenarioInfoOptions, isFocusArmy);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Tears down owned CArmyImpl runtime allocations and pointer-owned subsystems.
   */
  CArmyImpl::~CArmyImpl()
  {
    DestroyPlatoonPool(PlatoonPool);

    if (
      moho::EntitySetTemplate<moho::Unit>* const categorySetsBegin = UnitCategorySets.begin();
      categorySetsBegin != nullptr
    ) {
      TeardownEntitySetRange(categorySetsBegin, UnitCategorySets.end());
      operator delete(categorySetsBegin);
    }
    UnitCategorySets.release_storage_without_free();

    DestroyPlatoonPool(PlatoonPool);
    UnknownShared220.reset();
    ReplacePathFinderOwnedPointer(PathFinder, nullptr);

    delete InfluenceMap;
    InfluenceMap = nullptr;

    if (Stats != nullptr) {
      SCFA_NONVIRTUAL_DESTROY(delete Stats);
      Stats = nullptr;
    }

    DestroyArmyEconomyInfo(EconomyInfo);

    delete AiReconDb;
    AiReconDb = nullptr;

    delete AiBrain;
    AiBrain = nullptr;
  }

  Sim* CArmyImpl::GetSim()
  {
    return Simulation;
  }

  bool CArmyImpl::IsHuman()
  {
    return mVarDat.mArmyType.equals_no_case("Human");
  }

  const char* CArmyImpl::GetArmyType()
  {
    return mVarDat.mArmyType.raw_data_unsafe();
  }

  void CArmyImpl::SetArmyPlans(
    const fa::string& armyPlans
  )
  {
    ArmyPlans.assign(armyPlans, 0, fa::string::npos);
  }

  const char* CArmyImpl::GetArmyPlans()
  {
    return ArmyPlans.raw_data_unsafe();
  }

  CInfluenceMap* CArmyImpl::GetIGrid()
  {
    return InfluenceMap;
  }

  CAiBrain* CArmyImpl::GetArmyBrain()
  {
    return AiBrain;
  }

  CAiReconDBImpl* CArmyImpl::GetReconDB()
  {
    return AiReconDb;
  }

  CEconomy* CArmyImpl::GetEconomy()
  {
    return EconomyInfo;
  }

  void CArmyImpl::DeserializePlatoons(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    while (true) {
      CPlatoon* const platoon = ReadOwnedCPlatoonPointer(archive, owner);
      if (!platoon) {
        break;
      }

      PlatoonPool.platoons.PushBack(platoon);
    }
  }

  void CArmyImpl::SerializePlatoons(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    for (CPlatoon* const* it = PlatoonPool.platoons.begin(); it != PlatoonPool.platoons.end(); ++it) {
      WriteOwnedCPlatoonPointer(archive, *it, owner);
    }

    WriteUnownedCPlatoonPointer(archive, nullptr, owner);
  }

  void CArmyImpl::ReadProductionScale()
  {
    const int percent = SCFA_SessionResourceBonus(mConstDat.mPlayerName.c_str());
    ProductionScale = 1.0f + static_cast<float>(percent) * 0.01f;
  }

  void CArmyImpl::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Read(SimArmy::StaticGetClass(), static_cast<SimArmy*>(this), owner);
    ReadProductionScale();

    Simulation = ReadPointerTyped<Sim>(archive, owner, scfa::RTypeOf<moho::Sim>(), false);
    ReplaceDeleteOwnedPointer(AiBrain, ReadPointerTyped<CAiBrain>(archive, owner, ResolveCAiBrainType(), true));
    ReplaceDeleteOwnedPointer(
      AiReconDb, ReadPointerTyped<CAiReconDBImpl>(archive, owner, ResolveCAiReconDBImplType(), true)
    );
    ReplaceEconomyOwnedPointer(EconomyInfo, ReadPointerTyped<CEconomy>(archive, owner, ResolveCEconomyType(), true));

    archive->ReadString(&ArmyPlans);

    ReplaceDeleteOwnedPointer(
      Stats, ReadPointerTyped<CArmyStats>(archive, owner, scfa::RTypeOf<moho::CArmyStats>(), true)
    );
    ReplaceDeleteOwnedPointer(
      InfluenceMap, ReadPointerTyped<CInfluenceMap>(archive, owner, scfa::RTypeOf<moho::CInfluenceMap>(), true)
    );
    {
      // Canonical PathQueue owned-pointer read; binary stores the pointer as
      // `void*` on CArmyImpl but the archive lane is typed PathQueue and the
      // upcast/ownership transition must match.
      moho::PathQueue* loadedPathQueue = nullptr;
      (void)archive->ReadPointerOwned(&loadedPathQueue, &owner);
      ReplacePathFinderOwnedPointer(PathFinder, loadedPathQueue);
    }

    scfa::RType* const categoryVectorType = ResolveEntitySetTemplateUnitVectorType();
    SCFA_ASSERT(categoryVectorType != nullptr);
    if (categoryVectorType != nullptr) {
      // `RVectorType<EntitySetTemplate<Unit>>::Init()` sets `size_ =
      // sizeof(fa::vector<EntitySetTemplate<Unit>>)` (0x10) and its
      // SubscriptIndex/GetCount/SetCount cast `obj` straight to the real
      // vector type -- the reflected object is `UnitCategorySets` itself,
      // not a 3-word begin/end/capacityEnd view starting 4 bytes into it.
      archive->Read(categoryVectorType, &UnitCategorySets, owner);
    }

    archive->ReadUInt(&UnitCategoryBaseIndex);
    archive->ReadUInt(&UnitCategoryMaxIndex);
    archive->ReadFloat(&UnitCapacity);

    bool ignoreUnitCap = false;
    archive->ReadBool(&ignoreUnitCap);
    IgnoreUnitCapFlag = static_cast<std::uint8_t>(ignoreUnitCap);

    archive->ReadInt(&PathCapacityLand);
    archive->ReadInt(&PathCapacitySea);
    archive->ReadInt(&PathCapacityBoth);
    DeserializePlatoons(archive);
  }

  void CArmyImpl::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Write(SimArmy::StaticGetClass(), static_cast<const SimArmy*>(this), owner);

    WritePointerTyped(
      archive,
      Simulation,
      ResolveDynamicTypeOr(scfa::RTypeOf<moho::Sim>(), Simulation),
      scfa::TrackedPointerState::Unowned,
      owner
    );
    WritePointerTyped(
      archive, AiBrain, ResolveDynamicTypeOr(ResolveCAiBrainType(), AiBrain), scfa::TrackedPointerState::Owned, owner
    );

    scfa::RType* reconType = ResolveIAiReconDBType();
    if (!reconType) {
      reconType = ResolveCAiReconDBImplType();
    }
    WritePointerTyped(
      archive, AiReconDb, ResolveDynamicTypeOr(reconType, AiReconDb), scfa::TrackedPointerState::Owned, owner
    );

    WritePointerTyped(archive, EconomyInfo, ResolveCEconomyType(), scfa::TrackedPointerState::Owned, owner);
    archive->WriteString(const_cast<fa::string*>(&ArmyPlans));

    WritePointerTyped(
      archive,
      Stats,
      ResolveDynamicTypeOr(scfa::RTypeOf<moho::CArmyStats>(), Stats),
      scfa::TrackedPointerState::Owned,
      owner
    );
    WritePointerTyped(
      archive,
      InfluenceMap,
      ResolveDynamicTypeOr(scfa::RTypeOf<moho::CInfluenceMap>(), InfluenceMap),
      scfa::TrackedPointerState::Owned,
      owner
    );
    WritePointerTyped(archive, PathFinder, ResolvePathQueueType(), scfa::TrackedPointerState::Owned, owner);

    scfa::RType* const categoryVectorType = ResolveEntitySetTemplateUnitVectorType();
    SCFA_ASSERT(categoryVectorType != nullptr);
    if (categoryVectorType != nullptr) {
      archive->Write(categoryVectorType, &UnitCategorySets, owner);
    }

    archive->WriteUInt(UnitCategoryBaseIndex);
    archive->WriteUInt(UnitCategoryMaxIndex);
    archive->WriteFloat(UnitCapacity);
    archive->WriteBool(IgnoreUnitCapFlag != 0);
    archive->WriteInt(PathCapacityLand);
    archive->WriteInt(PathCapacitySea);
    archive->WriteInt(PathCapacityBoth);
    SerializePlatoons(archive);
  }

  void CArmyImpl::GenerateArmyStart()
  {
    if (!Simulation || !Simulation->mRngState) {
      mVarDat.mArmyStart.x = 0.0f;
      mVarDat.mArmyStart.y = 0.0f;
      return;
    }

    const auto* const heightField =
      (Simulation->mMapData != nullptr) ? Simulation->mMapData->GetHeightField() : nullptr;
    const auto width = (heightField != nullptr) ? heightField->width : 0;
    const auto height = (heightField != nullptr) ? heightField->height : 0;

    CMersenneTwister& rng = Simulation->mRngState->twister;

    // `cfunc_CreateInitialArmyUnitL` feeds this straight into the initial unit's
    // construction transform, so an army whose start is generated rather than
    // authored got its commander built outside the playable area.
    //
    // The scale is 0x2F4CCCCC: (0.9f - 0.1f) folded with 2^-32, one ulp below
    // 0.8f * 2^-32 (0x2F4CCCCD). The word multiplies it directly
    // (`fild; fadd 2^32; fmul`), a single rounding, not a unit float times 0.8f.
    constexpr float kStartFractionScale = 0x1.999998p-33f;
    constexpr float kStartFractionMargin = 0.1f;

    const float rx = fa::MulTwisterWord(kStartFractionScale, rng.NextUInt32()) + kStartFractionMargin;
    const float ry = fa::MulTwisterWord(kStartFractionScale, rng.NextUInt32()) + kStartFractionMargin;

    mVarDat.mArmyStart.x = (width > 0) ? static_cast<float>(width - 1) * rx : 0.0f;
    mVarDat.mArmyStart.y = (height > 0) ? static_cast<float>(height - 1) * ry : 0.0f;
  }

  void CArmyImpl::SetArmyStart(
    const moho::math::Vector2f& startPosition
  )
  {
    mVarDat.mArmyStart = startPosition;
  }

  void CArmyImpl::GetArmyStartPos(
    moho::math::Vector2f& outStartPosition
  )
  {
    outStartPosition = mVarDat.mArmyStart;
  }

  void CArmyImpl::SetAlliance(
    const std::uint32_t armyId,
    const int relationIndex
  )
  {
    BVIntSet* relationSets[3] = {&mVarDat.mNeutrals, &mVarDat.mAllies, &mVarDat.mEnemies};

    for (int i = 0; i < 3; ++i) {
      BVIntSet& relation = *relationSets[i];
      if (i == relationIndex) {
        (void)relation.Add(armyId);
      } else {
        (void)relation.Remove(armyId);
      }
    }

    // The alliance change can flip what everything this army owns is visible
    // to, so every entity of this army goes to the tail of the Sim coord-dirty
    // list. That map also holds the recon blips (0x3xxxxxxx), owned by the army
    // that sees them, so the army's blips follow its units. Walking only the
    // army's unit-id range skipped them and reordered the dirty list, which the
    // beat checksum hashes in order (replay 27049782, beat 200).
    for (const auto& [entityId, entity] : Simulation->mEntityDB->mAllUnits) {
      if (entity->ArmyRef == this) {
        entity->LinkDirty(*Simulation);
      }
    }
  }

  /**
   * Updates per-army ally visibility against the current focused army id.
   */
  void CArmyImpl::SetCanSee(
    const std::int32_t focusArmyIndex
  )
  {
    if (focusArmyIndex < 0) {
      mVarDat.mIsAlly = 1u;
      return;
    }

    mVarDat.mIsAlly = mVarDat.mAllies.Contains(static_cast<std::uint32_t>(focusArmyIndex)) ? 1u : 0u;
  }

  /**
   * Draws this army's playable-rect bounds to the sim debug canvas when
   * corresponding debug convars are enabled.
   */
  void CArmyImpl::RenderDebugPlayableRect()
  {
    if (Simulation == nullptr || mVarDat.mUseWholeMap != 0u) {
      return;
    }

    bool renderPlayableRect = false;
    if (
      !moho::ReadSimConVarValue<bool>(Simulation, kConVarRenderDebugPlayableRect, renderPlayableRect) ||
      !renderPlayableRect
    ) {
      return;
    }

    if (Simulation->mSyncFilter.focusArmy != mConstDat.mArmyIndex) {
      return;
    }

    CDebugCanvas* const debugCanvas = Simulation->GetDebugCanvas();
    STIMap* const mapData = Simulation->mMapData;
    CHeightField* const heightField = (mapData != nullptr) ? mapData->GetHeightField() : nullptr;
    if (debugCanvas == nullptr || mapData == nullptr || heightField == nullptr) {
      return;
    }

    const scfa::Rect2i& playableRect = mapData->mPlayableRect;

    const moho::math::Vector2f lowerLeft{static_cast<float>(playableRect.x0), static_cast<float>(playableRect.z0)};
    const moho::math::Vector2f upperLeft{static_cast<float>(playableRect.x0), static_cast<float>(playableRect.z1)};
    const moho::math::Vector2f upperRight{static_cast<float>(playableRect.x1), static_cast<float>(playableRect.z1)};
    const moho::math::Vector2f lowerRight{static_cast<float>(playableRect.x1), static_cast<float>(playableRect.z0)};

    constexpr std::uint32_t kPlayableRectColor = 0xFF7F7F7Fu;
    debugCanvas->AddContouredLine(upperLeft, lowerLeft, kPlayableRectColor, *heightField);
    debugCanvas->AddContouredLine(upperRight, upperLeft, kPlayableRectColor, *heightField);
    debugCanvas->AddContouredLine(lowerRight, upperRight, kPlayableRectColor, *heightField);
    debugCanvas->AddContouredLine(lowerLeft, lowerRight, kPlayableRectColor, *heightField);
  }

  /**
   * Removes disbanded or empty uniquely-named platoons from this army and
   * dispatches script destruction callbacks.
   */
  void CArmyImpl::CleanUpPlatoons()
  {
    fa::vector<CPlatoon*> platoonsToDestroy;
    CPlatoon* const armyPool = GetPlatoonByName(kArmyPoolName);

    auto& platoons = PlatoonPool.platoons;
    for (CPlatoon** platoonIt = platoons.begin(); platoonIt != platoons.end();) {
      CPlatoon* const platoon = *platoonIt;
      bool shouldDisband = false;

      if (PlatoonDisbandsOnIdle(platoon) && platoon != nullptr && platoon->AssignedSquadsAreIdle()) {
        if (armyPool != nullptr && platoon != armyPool) {
          platoon->ReturnUnitsTo(armyPool);
        }
        shouldDisband = true;
      }

      if (!shouldDisband && IsPlatoonUniqueNameEmpty(platoon) && CountPlatoonUnits(platoon) == 0u) {
        shouldDisband = true;
      }

      if (!shouldDisband) {
        ++platoonIt;
        continue;
      }

      platoonsToDestroy.push_back(platoon);
      platoonIt = platoons.erase(platoonIt);
    }

    for (CPlatoon** destroyIt = platoonsToDestroy.begin(); destroyIt != platoonsToDestroy.end(); ++destroyIt) {
      RunPlatoonOnDestroyAndDelete(*destroyIt);
    }
  }

  /**
   * Executes one per-army simulation tick: refreshes visibility and platoon cleanup, updates selected stat lanes,
   * advances AI task stages, processes pathing budget work, and renders enabled AI debug overlays.
   */
  void CArmyImpl::OnTick()
  {
    if (Stats != nullptr && Stats->mItem.get() != nullptr) {
      Stats->mItem->ClearChildren(1);
    }

    if (mVarDat.mNoRushTimer > 0) {
      --mVarDat.mNoRushTimer;
    }

    if (Simulation != nullptr) {
      SetCanSee(Simulation->mSyncFilter.focusArmy);
    }

    {
      SCFA_PROFILE_ZONE_NAMED("Army::CleanUpPlatoons");
      CleanUpPlatoons();
    }

    // That is the tick's only economy work: nothing between it and the
    // `mCurTick > 10` test refreshes `mVarDat`, whose economy copy is taken
    // only by the constructor and by `CopyArmyVariableData` at sync time.
    {
      SCFA_PROFILE_ZONE_NAMED("Army::Economy");
      ProcessArmyEconomy(*EconomyInfo);
    }

    if (Simulation != nullptr && Simulation->mCurTick > 10u && Stats != nullptr) {
      SCFA_PROFILE_ZONE_NAMED("Army::StatsUpdate");
      Stats->Update();
    }

    if (
      Simulation != nullptr && static_cast<std::uint32_t>(mConstDat.mArmyIndex) == (Simulation->mCurTick % 30u) &&
      InfluenceMap != nullptr
    ) {
      SCFA_PROFILE_ZONE_NAMED("Army::InfluenceMap");
      InfluenceMap->Update();
    }

    if (CArmyStats* const armyStats = GetArmyStats(); armyStats != nullptr) {
      SetArmyFloatStatValue(armyStats, "UnitCap_Current", GetArmyUnitCostTotal());
      SetArmyFloatStatValue(armyStats, "UnitCap_MaxCap", GetUnitCap());
    }

    if (AiBrain != nullptr) {
      SCFA_PROFILE_ZONE_NAMED("Army::AiStages");
      {
        SteeringAheadStage ahead(AiBrain->mAttackerThreadStage, Simulation); // added in our engine implementation
        if (AiBrain->mAiThreadStage != nullptr) {
          AiBrain->mAiThreadStage->UserFrame();
        }
        ahead.Ready();
        if (AiBrain->mAttackerThreadStage != nullptr) {
          AiBrain->mAttackerThreadStage->UserFrame();
        }
      }
      if (AiBrain->mReservedThreadStage != nullptr) {
        AiBrain->mReservedThreadStage->UserFrame();
      }
    }

    int pathBudget = 2500;
    if (Simulation != nullptr) {
      (void)moho::ReadSimConVarValue<int>(Simulation, kConVarPathArmyBudget, pathBudget);
    }
    if (PathFinder != nullptr && Simulation != nullptr) {
      PATH_ArmyWork(*Simulation, *PathFinder, pathBudget); // Added in our engine implementation (sim_PathWorkLater)
    }

    RenderDebugPlayableRect();

    bool renderAttackVectors = false;
    if (Simulation != nullptr) {
      (void)moho::ReadSimConVarValue<bool>(Simulation, kConVarRenderDebugAttackVectors, renderAttackVectors);
    }

    if (!renderAttackVectors || AiBrain == nullptr) {
      return;
    }
    PATH_FinishArmyWork(); // the overlay shows the paths as they are after this turn

    int debugArmyIndex = -1;
    if (Simulation != nullptr) {
      (void)moho::ReadSimConVarValue<int>(Simulation, kConVarDebugArmyIndex, debugArmyIndex);
    }

    if (debugArmyIndex >= 0 && Simulation != nullptr) {
      CArmyImpl* debugArmy = nullptr;
      const std::size_t armyIndex = static_cast<std::size_t>(debugArmyIndex);
      if (armyIndex < Simulation->mArmiesList.size()) {
        debugArmy = Simulation->mArmiesList[armyIndex];
      }

      AiBrain->mCurrentEnemy = debugArmy;
      AiBrain->ProcessAttackVectors();
    }

    (void)CAiBrain::DrawDebug(AiBrain);
  }

  /**
   * Removes one platoon from this army and dispatches its `OnDestroy` script.
   */
  void CArmyImpl::DisbandPlatoon(
    CPlatoon* platoon
  )
  {
    CPlatoon* const armyPool = GetPlatoonByName(kArmyPoolName);

    auto& platoons = PlatoonPool.platoons;
    for (CPlatoon** platoonIt = platoons.begin(); platoonIt != platoons.end(); ++platoonIt) {
      CPlatoon* const current = *platoonIt;
      if (current != platoon || current == armyPool) {
        continue;
      }

      if (armyPool != nullptr) {
        current->ReturnUnitsTo(armyPool);
      }
      platoons.erase(platoonIt);
      RunPlatoonOnDestroyAndDelete(current);
      return;
    }
  }

  /**
   * Locates one platoon by unique-name string, removes it from this army, and
   * dispatches its `OnDestroy` script.
   */
  void CArmyImpl::DisbandPlatoonUniquelyNamed(
    const char* platoonName
  )
  {
    if (platoonName == nullptr) {
      return;
    }

    CPlatoon* const armyPool = GetPlatoonByName(kArmyPoolName);
    auto& platoons = PlatoonPool.platoons;
    for (CPlatoon** platoonIt = platoons.begin(); platoonIt != platoons.end(); ++platoonIt) {
      CPlatoon* const platoon = *platoonIt;
      if (::_stricmp(platoon->mUniqueName.c_str(), platoonName) != 0) {
        continue;
      }

      if (armyPool != nullptr && platoon != armyPool) {
        platoon->ReturnUnitsTo(armyPool);
      }

      platoons.erase(platoonIt);
      RunPlatoonOnDestroyAndDelete(platoon);
      return;
    }
  }

  /**
   * Removes all input units from their existing platoons, resolves one named
   * platoon, and appends those units into its unassigned squad lane.
   */
  void CArmyImpl::AssignUnitsToPlatoon(
    const EntitySetTemplate<Unit>* const units,
    const char* const platoonName
  )
  {
    RemoveUnitsFromPlatoons(units);
    CPlatoon* const platoon = GetPlatoonByName(platoonName);
    if (platoon == nullptr) {
      return;
    }

    platoon->AppendUnitsToSquad(ESquadClass::Unassigned, *units);
  }

  /**
   * Resolves the platoon currently owning one unit and removes that unit from
   * the first matching squad lane.
   */
  void CArmyImpl::RemoveFromPlatoon(
    Unit* const unit
  )
  {
    ESquadClass squadClass = static_cast<ESquadClass>(0);
    CPlatoon* const platoon = GetPlatoonFor(unit, &squadClass);
    if (platoon != nullptr) {
      platoon->RemoveUnit(unit);
    }
  }

  /**
   * Iterates one unit-set entity storage and detaches each decoded unit from
   * its owning platoon.
   */
  void CArmyImpl::RemoveUnitsFromPlatoons(
    const EntitySetTemplate<Unit>* const units
  )
  {
    // Each entry is the unit's `Entity` subobject.
    for (Entity* const entity : units->mVec) {
      RemoveFromPlatoon(static_cast<Unit*>(entity));
    }
  }

  /**
   * Counts platoon lanes whose template-name string matches `templateName`
   * case-insensitively.
   */
  int CArmyImpl::GetNumPlatoonsTemplateNamed(
    const char* const templateName
  )
  {
    // The template name is the platoon's `mName`.
    int count = 0;
    for (const CPlatoon* const platoon : PlatoonPool.platoons) {
      if (::_stricmp(platoon->mName.c_str(), templateName) == 0) {
        ++count;
      }
    }

    return count;
  }

  /**
   * Counts platoon lanes whose active plan string matches `planName`
   * case-insensitively.
   */
  int CArmyImpl::GetNumPlatoonWithPlan(
    const char* const planName
  )
  {
    int count = 0;
    for (const CPlatoon* const platoon : PlatoonPool.platoons) {
      if (::_stricmp(platoon->mPlan.c_str(), planName) == 0) {
        ++count;
      }
    }

    return count;
  }

  void CArmyImpl::OnCommandSourceTerminated(
    const std::uint32_t sourceId
  )
  {
    (void)mVarDat.mValidCommandSources.Remove(sourceId);
    if (mVarDat.mValidCommandSources.WordCount() == 0u && AiBrain != nullptr) {
      AiBrain->CallbackStr("AbandonedByPlayer");
    }
  }

  SSTIArmyConstantData* CArmyImpl::CopyArmyConstantData(
    SSTIArmyConstantData* outBuffer
  )
  {
    if (outBuffer == nullptr) {
      return outBuffer;
    }

    // The destination is the sync packet's per-army `mNewGrids` slot;
    // `UserArmy` reaches the same lane through its `SSTIArmyConstantData` base
    // when the client rebuilds an army from it.
    (void)AssignArmyConstantData(mConstDat, outBuffer);
    return outBuffer;
  }

  SSTIArmyVariableData* CArmyImpl::CopyArmyVariableData(
    SSTIArmyVariableData* outBuffer
  )
  {
    // The economy's totals block goes into `mVarDat` whole, so the 64-bit max-storage lanes keep their high
    // halves. There is no null test on `EconomyInfo` or `outBuffer`; the army always owns an
    // economy. (This used to copy field by field and truncate max storage to 32 bits, as the
    // constructor's copy also did.)
    mVarDat.mEconomyTotals = EconomyInfo->mTotals;
    mVarDat.mIsResourceSharingEnabled = EconomyInfo->mResourceSharing;

    return AssignArmyVariableData(mVarDat, outBuffer);
  }

  CArmyStats* CArmyImpl::GetArmyStats()
  {
    return Stats;
  }

#if SCFA_ARCH_64BIT
  bool sim_SubsetUnitCap = true;
  TConVar<bool> gTConVar_sim_SubsetUnitCap(
    "sim_SubsetUnitCap",
    "With sim_EntitySubsets: an army's unit-cap total (every army, every tick, and every unit made) sums a kept list "
    "of its units' cap costs in id order instead of reading every unit (same sum, same order).",
    &sim_SubsetUnitCap
  );

  float CUnitCapLists::Total(
    const std::uint32_t armyIndex
  )
  {
    if (armyIndex >= mArmies.size()) {
      return 0.0f; // no unit id was ever made in the range
    }
    SArmy& army = mArmies[armyIndex];
    if (!army.mDirty) {
      return army.mTotal;
    }
    // From the first id up, `cost + total` (addss) for each unit that is not
    // NoCost, stopping at an id whose entity is not stored yet.
    float total = 0.0f;
    for (SEntry& entry : army.mEntries) {
      if (entry.mEntity == nullptr) {
        break;
      }
      if (entry.mState == 0u) {
        Unit* const unit = static_cast<Unit*>(entry.mEntity);
        entry.mState = unit->IsUnitState(UNITSTATE_NoCost) ? 2u : 1u;
        entry.mCost = GetUnitCapCost(unit);
      }
      if (entry.mState == 1u) {
        total = entry.mCost + total;
      }
    }
    army.mTotal = total;
    army.mDirty = false;
    return total;
  }
#endif

  float CArmyImpl::GetArmyUnitCostTotal()
  {
    if (Simulation == nullptr || Simulation->mEntityDB == nullptr) {
      return 0.0f;
    }

    const std::uint32_t armyIndex = static_cast<std::uint32_t>(mConstDat.mArmyIndex);

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_SubsetUnitCap): the kept list's sum; in check mode the walk
    // below runs too and any difference is logged.
    const bool useList = sim_EntitySubsets && sim_SubsetUnitCap && armyIndex < 256u;
    float listTotal = 0.0f;
    if (useList) {
      listTotal = Simulation->mEntityDB->mUnitCaps.Total(armyIndex);
      if (!sim_EntitySubsetsCheck) {
        return listTotal;
      }
    }
#endif

    float currentCap = 0.0f;
    CEntityDbAllUnitsNode* node = Simulation->mEntityDB->AllUnitsEnd(armyIndex);
    CEntityDbAllUnitsNode* const endNode = Simulation->mEntityDB->AllUnitsEnd(armyIndex + 1u);
    while (node != endNode) {
      Unit* const unit = EntityDB::UnitFromAllUnitsNode(node);
      if (unit == nullptr) {
        break;
      }

      if (!unit->IsUnitState(UNITSTATE_NoCost)) {
        currentCap += GetUnitCapCost(unit);
      }

      node = EntityDB::NextAllUnitsNode(node);
    }

#if SCFA_ARCH_64BIT
    if (static bool sNoted = false; useList && !sNoted) {
      sNoted = true;
      scfa::Logf("sim_EntitySubsetsCheck: comparing unit-cap totals with the walk\n");
    }
    if (useList && std::bit_cast<std::uint32_t>(listTotal) != std::bit_cast<std::uint32_t>(currentCap)) {
      static int sReported = 0;
      if (++sReported <= 20) {
        scfa::Warnf(
          "SUBSETS-CHECK: unit-cap total of army %u is %.9g from the list, %.9g from the walk (tick %u)",
          armyIndex,
          static_cast<double>(listTotal),
          static_cast<double>(currentCap),
          Simulation->mCurTick
        );
      }
    }
#endif
    return currentCap;
  }

  void* CArmyImpl::GetPathFinder()
  {
    return PathFinder;
  }

  std::shared_ptr<void>* CArmyImpl::SetUnknownSharedRef(
    std::shared_ptr<void>* value
  )
  {
    if (value == nullptr) {
      return nullptr;
    }

    UnknownShared220 = *value;

    return value;
  }

  std::shared_ptr<void>* CArmyImpl::GetUnknownSharedRef(
    std::shared_ptr<void>* outValue
  )
  {
    if (outValue == nullptr) {
      return nullptr;
    }

    *outValue = UnknownShared220;

    return outValue;
  }

  void CArmyImpl::SetPathPreview(
    const SArmyPathPreview& preview
  )
  {
    mVarDat.mPathPreview = preview;
  }

  void CArmyImpl::GetPlatoonsList(
    ArmyPool& outPool
  )
  {
    // - Then copies platoon pointer payload.
    ResetArmyPoolPlatoons(outPool);
    CopyArmyPoolPlatoons(outPool, PlatoonPool);
  }

  /**
   * Creates one platoon object owned by this army/sim and appends it to the
   * platoon pool vector.
   */
  CPlatoon* CArmyImpl::MakePlatoon(
    const char* const platoonName,
    const char* const aiPlan
  )
  {
    CPlatoon* const platoon = CPlatoon::Create(Simulation, this, platoonName, aiPlan);
    PlatoonPool.platoons.PushBack(platoon);
    return platoon;
  }

  CPlatoon* CArmyImpl::GetPlatoonByName(
    const char* const platoonName
  )
  {
    if (platoonName == nullptr) {
      return nullptr;
    }

    for (CPlatoon* const platoon : PlatoonPool.platoons) {
      if (platoon == nullptr) {
        continue;
      }

      if (::_stricmp(platoon->mUniqueName.c_str(), platoonName) == 0) {
        return platoon;
      }
    }

    return nullptr;
  }

  CPlatoon* CArmyImpl::GetPlatoonFor(
    Unit* const queryUnit,
    ESquadClass* const outSquadClass
  )
  {
    for (CPlatoon* const platoon : PlatoonPool.platoons) {
      if (platoon == nullptr || !platoon->IsInPlatoon(queryUnit)) {
        continue;
      }

      if (outSquadClass != nullptr) {
        *outSquadClass = platoon->GetSquadClass(queryUnit);
      }

      return platoon;
    }

    return nullptr;
  }

  int CArmyImpl::CountUnitsInBoundsXZ(
    const moho::math::Vector3f& minBounds,
    const moho::math::Vector3f& maxBounds,
    const EntitySetTemplate<Unit>& unitSet
  )
  {
    int count = 0;
    for (Entity* const* it = unitSet.mVec.start_; it != unitSet.mVec.end_; ++it) {
      Unit* const unit = static_cast<Unit*>(*it);
      if (unit == nullptr) {
        continue;
      }

      const moho::math::Vector3f& pos = unit->GetPosition();
      if (minBounds.x <= pos.x && pos.x <= maxBounds.x && minBounds.z <= pos.z && pos.z <= maxBounds.z) {
        ++count;
      }
    }

    return count;
  }

  /**
   * Updates three AIDebug string stats for a unit's platoon: - `<AIDebug_UnitName>_PlatoonName` -
   * `<AIDebug_UnitName>_SquadClass` - `<AIDebug_UnitName>_AIPlan`
   */
  void CArmyImpl::UpdateAIDebugPlatoonStats(
    Unit* unit
  )
  {
    if (unit == nullptr || Stats == nullptr) {
      return;
    }

    const fa::string debugPrefix = fa::string("AIDebug_") + GetUnitUniqueName(unit);

    ESquadClass squadClass = ESquadClass::Unassigned;
    CPlatoon* const platoon = GetPlatoonFor(unit, &squadClass);
    if (platoon == nullptr) {
      return;
    }

    const fa::string platoonNameKey = debugPrefix + "_PlatoonName";
    const fa::string squadClassKey = debugPrefix + "_SquadClass";
    const fa::string aiPlanKey = debugPrefix + "_AIPlan";

    // The platoon-name stat is `mUniqueName` (capacity word)
    // and the AI-plan stat is `mPlan` (capacity word), each
    // copied through its `c_str()`.
    Stats->SetStringValueByPath(platoonNameKey.data(), fa::string(platoon->mUniqueName.c_str()));
    Stats->SetStringValueByPath(squadClassKey.data(), GetSquadClassLexical(squadClass));
    Stats->SetStringValueByPath(aiPlanKey.data(), fa::string(platoon->mPlan.c_str()));
  }

  void CArmyImpl::AddUnitToCategorySet(
    Unit* unit
  )
  {
    EntitySetTemplate<Unit>* const set = ResolveCategorySetForUnit(this, unit);
    if (set == nullptr) {
      return;
    }

    (void)set->Add(unit);
  }

  bool CArmyImpl::ConsumeUnitFromCategorySet(
    Unit* unit
  )
  {
    EntitySetTemplate<Unit>* const set = ResolveCategorySetForUnit(this, unit);
    if (set == nullptr) {
      return false;
    }

    return set->Remove(unit);
  }

  /**
   * Resets `outUnits`, then unions all per-category cached unit sets whose
   * blueprint ordinals are selected in `filterBuckets`.
   */
  void* CArmyImpl::GetUnits(
    void* const outUnits,
    void* const filterBuckets
  )
  {
    auto* const resultSet = static_cast<EntitySetTemplate<Unit>*>(outUnits);
    if (resultSet == nullptr) {
      return nullptr;
    }

    resultSet->ListResetLinks();
    resultSet->mVec.RebindInlineNoFree();

    if (filterBuckets == nullptr || Simulation == nullptr || Simulation->mRules == nullptr) {
      return resultSet;
    }

    auto* const categorySet = static_cast<const EntityCategorySet*>(filterBuckets);
    const BVIntSet& categoryOrdinals = categorySet->Bits();
    CategoryRuleCursor cursor{};
    (void)InitializeCategoryRuleCursor(&cursor, Simulation->mRules, categoryOrdinals);
    const unsigned int sentinel = categoryOrdinals.Max();

    for (unsigned int ordinal = cursor.currentOrdinal; ordinal != sentinel;
         ordinal = cursor.categoryOrdinals->GetNext(ordinal)) {
      const RBlueprint* const blueprint = cursor.rules->GetBlueprintFromOrdinal(static_cast<int>(ordinal));
      if (blueprint == nullptr) {
        continue;
      }

      const auto categoryBitIndex = static_cast<std::uint32_t>(blueprint->mBlueprintOrdinal);
      if (categoryBitIndex < UnitCategoryBaseIndex || categoryBitIndex > UnitCategoryMaxIndex) {
        continue;
      }

      EntitySetTemplate<Unit>* const setsBegin = UnitCategorySets.begin();
      if (setsBegin == nullptr) {
        continue;
      }

      const std::size_t relativeIndex = static_cast<std::size_t>(categoryBitIndex - UnitCategoryBaseIndex);
      EntitySetTemplate<Unit>* const set = setsBegin + relativeIndex;
      if (EntitySetTemplate<Unit>* const setsEnd = UnitCategorySets.end(); setsEnd != nullptr && set >= setsEnd) {
        continue;
      }

      if (set->mVec.begin() == set->mVec.end()) {
        continue;
      }

      resultSet->AddRange(set->mVec.begin(), set->mVec.end());
    }

    return resultSet;
  }

  /**
   * Walks the allied bitset, looks up each remote `CArmyImpl*` by army index.
   * The slow body is the helper `fa::detail::LegacyVectorDwordInsertN`.
   */
  fa::vector<CArmyImpl*>* CArmyImpl::GetAlliedArmies(
    fa::vector<CArmyImpl*>* outArmyList
  )
  {
    if (outArmyList == nullptr) {
      return nullptr;
    }

    // _Tidy() is that plus a free of the block, which is a no-op on the empty
    // input this is always given.
    *outArmyList = fa::vector<CArmyImpl*>{};

    if (mVarDat.mAllies.mWords.start_ == nullptr || mVarDat.mAllies.mWords.end_ == nullptr) {
      return outArmyList;
    }

    const std::uint32_t wordCount =
      static_cast<std::uint32_t>(mVarDat.mAllies.mWords.end_ - mVarDat.mAllies.mWords.start_);
    for (std::uint32_t wordOffset = 0; wordOffset < wordCount; ++wordOffset) {
      // A BVIntSet word holds 32 army IDs, starting at mFirstWordIndex.
      const std::int32_t absoluteWord =
        static_cast<std::int32_t>(mVarDat.mAllies.mFirstWordIndex) + static_cast<std::int32_t>(wordOffset);
      if (absoluteWord < 0) {
        continue;
      }

      std::uint32_t bits = mVarDat.mAllies.mWords.start_[wordOffset];
      for (std::uint32_t bit = 0; bit < 32; ++bit) {
        const std::uint32_t mask = (1u << bit);
        if ((bits & mask) == 0u) {
          continue;
        }

        bits &= ~mask;

        // Army ID = (word index * 32) + bit position.
        const std::uint32_t armyIndex = (static_cast<std::uint32_t>(absoluteWord) << 5u) + bit;
        if (armyIndex == static_cast<std::uint32_t>(mConstDat.mArmyIndex)) {
          continue;
        }

        CArmyImpl* allyArmy = nullptr;
        if (Simulation != nullptr && armyIndex < Simulation->mArmiesList.size()) {
          allyArmy = Simulation->mArmiesList[armyIndex];
        }

        outArmyList->push_back(allyArmy);
      }
    }

    return outArmyList;
  }

  float CArmyImpl::GetUnitCap()
  {
    return UnitCapacity;
  }

  void CArmyImpl::SetUnitCap(
    const float unitCap
  )
  {
    UnitCapacity = unitCap;
  }

  bool CArmyImpl::IgnoreUnitCap()
  {
    return IgnoreUnitCapFlag != 0;
  }

  void CArmyImpl::SetUseUnitCap(
    const bool useUnitCap
  )
  {
    IgnoreUnitCapFlag = static_cast<std::uint8_t>(useUnitCap);
  }

  void CArmyImpl::SetIgnorePlayableRect(
    const bool ignorePlayableRect
  )
  {
    mVarDat.mUseWholeMap = static_cast<std::uint8_t>(ignorePlayableRect);
  }

  bool CArmyImpl::UseWholeMap()
  {
    return mVarDat.mUseWholeMap != 0;
  }

  /**
   * Removes category bits from the army-level build-allow set and marks
   * all army units dirty for sync-game-data refresh.
   */
  void CArmyImpl::AddBuildRestriction(
    void* const restriction
  )
  {
    if (restriction == nullptr) {
      return;
    }

    auto* const categorySet = static_cast<const EntityCategorySet*>(restriction);
    CategoryWordRangeAsBitset(mVarDat.mCategoryFilterSet).RemoveAllFrom(&categorySet->Bits());
    MarkAllArmyUnitsNeedSyncGameData(*this);
  }

  /**
   * Adds category bits back into the army-level build-allow set and marks
   * all army units dirty for sync-game-data refresh.
   */
  void CArmyImpl::RemoveBuildRestriction(
    void* const restriction
  )
  {
    if (restriction == nullptr) {
      return;
    }

    auto* const categorySet = static_cast<const EntityCategorySet*>(restriction);
    (void)EntityCategory::Add(&mVarDat.mCategoryFilterSet, categorySet);
    MarkAllArmyUnitsNeedSyncGameData(*this);
  }

  void CArmyImpl::SetNoRushTimer(
    const float seconds
  )
  {
    mVarDat.mNoRushTimer = fa::TruncateToInt(seconds * 600.0f);
  }

  void CArmyImpl::SetNoRushRadius(
    const float radius
  )
  {
    mVarDat.mNoRushRadius = radius;
  }

  void CArmyImpl::SetNoRushOffset(
    const float offsetX,
    const float offsetY
  )
  {
    mVarDat.mNoRushOffset.x = offsetX;
    mVarDat.mNoRushOffset.y = offsetY;
  }

  std::int32_t CArmyImpl::GetPathcapLand()
  {
    return PathCapacityLand;
  }

  std::int32_t CArmyImpl::GetPathcapSea()
  {
    return PathCapacitySea;
  }

  std::int32_t CArmyImpl::GetPathcapBoth()
  {
    return PathCapacityBoth;
  }
} // namespace moho

namespace moho
{
  struct CArmyImplSerializer : scfa::SerSaveLoadHelper<CArmyImpl>
  {};
} // namespace moho

namespace
{
  moho::CArmyImplSerializer gCArmyImplSerializer;
} // namespace
