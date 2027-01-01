// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "../../scfa/core/containers/FastVector.h"
#include "../containers/BVIntSet.h"
#include "../../legacy/containers/String.h"
#include "../../legacy/containers/Vector.h"
#include "../entity/EntityCategoryReflection.h"
#include "ESquadClass.h"
#include "SimArmy.h"
#include "STIMap.h"
#include "moho/math/Vector2.h"

namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  class Entity;
  class Sim;
  class CInfluenceMap;
  class CAiBrain;
  class CAiReconDBImpl;
  class CArmyStats;
  class CPlatoon;
  class CEconomy;
  class CIntelGrid;
  class UserArmy;
  class Unit;
  struct ArmyLaunchInfo;

  struct ArmyPool
  {
    /**
     * The army's platoons, with inline storage for the first eight.
     */
    scfa::fastvector_n<CPlatoon*, 8> platoons;
  };

  class CArmyImpl : public SimArmy
  {
  public:
    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * An empty army: no sim, brain or other systems yet, and an empty platoon
     * pool.
     */
    CArmyImpl();

    /**
     * Builds one army from its Lua setup, launch info and the scenario options, and creates its economy, AI brain,
     * recon database, influence map, platoon pool and path queue.
     */
    CArmyImpl(
      Sim* sim,
      std::int32_t armyIndex,
      const ArmyLaunchInfo& launchInfo,
      const LuaPlus::LuaObject& armySetup,
      const LuaPlus::LuaObject& scenarioInfoOptions,
      bool isFocusArmy
    );

    /**
     * Destroys the army and the systems it owns.
     */
    ~CArmyImpl() override;

    Sim* GetSim() override;
    bool IsHuman() override;
    const char* GetArmyType() override;
    void SetArmyPlans(const fa::string& armyPlans) override;
    const char* GetArmyPlans() override;
    CInfluenceMap* GetIGrid() override;
    CAiBrain* GetArmyBrain() override;
    CAiReconDBImpl* GetReconDB() override;
    CEconomy* GetEconomy() override;
    void GenerateArmyStart() override;
    void SetArmyStart(const moho::math::Vector2f& startPosition) override;
    void GetArmyStartPos(moho::math::Vector2f& outStartPosition) override;
    void SetAlliance(std::uint32_t armyId, int relationIndex) override;

    /**
     * Sets the ally flag: whether this army lists the focus army as an ally (with no
     * focus army, every army counts as allied).
     */
    void SetCanSee(std::int32_t focusArmyIndex);

    /**
     * Draws the playable area's outline when its debug console variable is on.
     */
    void RenderDebugPlayableRect();

    /**
     * Disbands idle platoons that disband when idle (their units go back to the
     * army pool) and unnamed empty platoons, then runs their destroy callbacks.
     */
    void CleanUpPlatoons();

    void OnCommandSourceTerminated(std::uint32_t sourceId) override;

    /**
     * One sim tick for this army: visibility, platoon clean-up, economy, stats,
     * the influence map every 30 ticks, and the AI brain's threads.
     */
    void OnTick() override;
    SSTIArmyConstantData* CopyArmyConstantData(SSTIArmyConstantData* outBuffer) override;
    SSTIArmyVariableData* CopyArmyVariableData(SSTIArmyVariableData* outBuffer) override;
    CArmyStats* GetArmyStats() override;
    float GetArmyUnitCostTotal() override;
    void* GetPathFinder() override;
    std::shared_ptr<void>* SetUnknownSharedRef(std::shared_ptr<void>* value) override;
    std::shared_ptr<void>* GetUnknownSharedRef(std::shared_ptr<void>* outValue) override;
    void SetPathPreview(const SArmyPathPreview& preview) override;
    void GetPlatoonsList(ArmyPool& outPool) override;
    CPlatoon* MakePlatoon(const char* platoonName, const char* aiPlan) override;
    CPlatoon* GetPlatoonByName(const char* platoonName) override;
    CPlatoon* GetPlatoonFor(Unit* unit, ESquadClass* outSquadClass) override;
    /**
     * Removes one uniquely-named platoon from this army and destroys it.
     */
    void DisbandPlatoonUniquelyNamed(const char* platoonName) override;

    /**
     * Removes one platoon from this army and destroys it.
     */
    void DisbandPlatoon(CPlatoon* platoon) override;
    /**
     * Moves the units out of their current platoons into the unassigned squad
     * of the named platoon.
     */
    void AssignUnitsToPlatoon(const EntitySetTemplate<Unit>* units, const char* platoonName) override;
    void RemoveFromPlatoon(Unit* unit) override;
    void RemoveUnitsFromPlatoons(const EntitySetTemplate<Unit>* units) override;
    int GetNumPlatoonsTemplateNamed(const char* templateName) override;
    int GetNumPlatoonWithPlan(const char* planName) override;
    int CountUnitsInBoundsXZ(
      const moho::math::Vector3f& minBounds,
      const moho::math::Vector3f& maxBounds,
      const EntitySetTemplate<Unit>& unitSet
    ) override;
    void UpdateAIDebugPlatoonStats(Unit* unit) override;
    void AddUnitToCategorySet(Unit* unit) override;
    bool ConsumeUnitFromCategorySet(Unit* unit) override;
    void* GetUnits(void* outUnits, void* filterBuckets) override;
    fa::vector<CArmyImpl*>* GetAlliedArmies(fa::vector<CArmyImpl*>* outArmyList) override;
    float GetUnitCap() override;
    void SetUnitCap(float unitCap) override;
    bool IgnoreUnitCap() override;
    void SetUseUnitCap(bool useUnitCap) override;
    void SetIgnorePlayableRect(bool ignorePlayableRect) override;
    bool UseWholeMap() override;
    void AddBuildRestriction(void* restriction) override;
    void RemoveBuildRestriction(void* restriction) override;
    void SetNoRushTimer(float seconds) override;
    void SetNoRushRadius(float radius) override;
    void SetNoRushOffset(float offsetX, float offsetY) override;
    std::int32_t GetPathcapLand() override;
    std::int32_t GetPathcapSea() override;
    std::int32_t GetPathcapBoth() override;

    /**
     * Loads the army's own fields and the objects it owns from a save.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the army's own fields and the objects it owns.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads the army's platoons from a save, up to the null that ends the list.
     */
    void DeserializePlatoons(scfa::ReadArchive* archive);

    /**
     * Saves the army's platoons, followed by a null that ends the list.
     */
    void SerializePlatoons(scfa::WriteArchive* archive) const;

  public:
    /**
     * The replicated IArmy payload (mConstDat / mVarDat, see IArmy.h) comes
     * first. This class's own state starts here.
     */
    Sim* Simulation;
    CAiBrain* AiBrain;
    CAiReconDBImpl* AiReconDb;
    CEconomy* EconomyInfo;
    CArmyStats* Stats;
    CInfluenceMap* InfluenceMap;
    PathQueue* PathFinder;
    ArmyPool PlatoonPool;
    /**
     * One cached unit set per category bit index.
     */
    fa::vector<EntitySetTemplate<Unit>> UnitCategorySets;
    std::uint32_t UnitCategoryBaseIndex;
    std::uint32_t UnitCategoryMaxIndex;
    float UnitCapacity;
    std::uint8_t IgnoreUnitCapFlag;
    std::int32_t PathCapacityLand;
    std::int32_t PathCapacitySea;
    std::int32_t PathCapacityBoth;
    fa::string ArmyPlans;
    std::shared_ptr<void> UnknownShared220;
    /**
     * Added in our engine implementation (player handicap): what the army's units' production is multiplied by. Not
     * saved: the session's launch says it, when the army is made and when it is loaded.
     */
    float ProductionScale = 1.0f;

  private:
    /**
     * Sets `ProductionScale` from the session's income bonus for this army's player.
     */
    void ReadProductionScale();
  };

  /**
   * Creates one army with the full CArmyImpl constructor.
   */
  [[nodiscard]] CArmyImpl* AllocateScenarioArmy(
    Sim* sim,
    std::int32_t armyIndex,
    const ArmyLaunchInfo& launchInfo,
    const LuaPlus::LuaObject& armySetup,
    const LuaPlus::LuaObject& scenarioInfoOptions,
    bool isFocusArmy
  );

} // namespace moho
