// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/utils/NonCopyable.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "../misc/StatItem.h"
#include "../misc/Stats.h"
#include "legacy/containers/Map.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CArmyStatItem;
  class CAiBrain;
  struct RUnitBlueprint;
  struct STrigger;
  enum ETriggerOperator : std::int32_t;

  /**
   * The per-blueprint stat table. The consumers read the key's `mBlueprintId`,
   * `mDescription` and `mBlueprintOrdinal`; callers pass unit blueprints.
   */
  using ArmyBlueprintStatTree = fa::map<const RUnitBlueprint*, float>;

  /**
   * The by-name item index.
   */
  using ArmyNameIndexTree = fa::map<fa::string, CArmyStatItem*>;

  /**
   * The army's triggers, an `fa::list` of `shared_ptr<STrigger>`.
   */
  using ArmyTriggerList = fa::list<std::shared_ptr<STrigger>>;

  class CArmyStatItem : public StatItem
  {
  public:
    SCFA_TYPE_POOLED(
      CArmyStatItem
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    static scfa::RType* sType;
    static scfa::RType* sPointerType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Lazily resolves and caches reflected RTTI for `CArmyStatItem*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    explicit CArmyStatItem(const char* name);

    ~CArmyStatItem() override;

    void ToLua(LuaPlus::LuaState* state, LuaPlus::LuaObject* outObject) override;

    /**
     * Sums blueprint-lane values whose blueprint ordinal is present in the
     * provided category bitset.
     */
    [[nodiscard]] float SumCategory(const EntityCategorySet* categorySet) const;

    /**
     * Resolves one per-blueprint float lane in `mBlueprintStats`, inserting a zero-initialized node when the key is
     * missing, and returns a writable pointer to that lane.
     */
    [[nodiscard]] float* FindOrCreateBlueprintStatValue(const RUnitBlueprint* blueprint);

    /**
     * Copy-constructs this item's per-blueprint stat map (`mBlueprintStats`) into the caller-supplied,
     * still-uninitialized `destination` lane and returns that lane.
     */
    ArmyBlueprintStatTree* CopyBlueprintStatsInto(ArmyBlueprintStatTree* destination) const;

  private:
    void DestroyBlueprintTree();

  public:
    ArmyBlueprintStatTree mBlueprintStats;
  };

  class CArmyStats : public Stats<CArmyStatItem>
  {
  public:
    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    explicit CArmyStats(CAiBrain* ownerArmy);

    ~CArmyStats();

    void Delete(const char* statPath) override;

    /**
     * Reads the owning `CAiBrain` and builds a new `CArmyStats` for an archive load and hands it back unowned;
     * its members are loaded over it afterwards. Inlined into `SerConstructHelper<CArmyStats>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Saves `mOwnerArmy` unowned for `MemberConstruct` to read back. Inlined
     * into `SerSaveConstructHelper<CArmyStats>::SaveConstructArgs`.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Loads base stats storage, name-index map runtime lane, and trigger-list
     * runtime lane from archive using cached reflection RTTI.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes base stats storage, name-index map runtime lane, and trigger-list
     * runtime lane to archive using cached reflection RTTI.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Resolves one army-stat item by path through cached map lanes and falls
     * back to stat-tree lookup without creating missing paths.
     */
    [[nodiscard]] CArmyStatItem* GetStat(const char* statPath);

    /**
     * Resolves one army-stat item by path from the name-index cache and
     * creates/caches missing items through token-table traversal.
     */
    [[nodiscard]] CArmyStatItem* GetItem(const char* statPath);

    /**
     * Builds one indented `<Army>` XML subtree containing per-blueprint unit,
     * category summary, and economy summary stats for sync submission.
     */
    [[nodiscard]] fa::string ArmyXmlStatsNode(const fa::string& indent);

    /**
     * Writes one human-readable army snapshot to `<dumpDir>/SnapShot<N>.txt` and mirrors it to the engine log.
     */
    void DumpStats();

    /**
     * Resolves one army-stat item by path, resolves one per-blueprint float
     * lane in that item, applies `delta`, and returns the updated lane pointer.
     */
    [[nodiscard]] float* AddBlueprintStatDelta(const char* statPath, const RUnitBlueprint* blueprint, float delta);

    /**
     * Resolves one stat item by path, coerces it to integer type, and applies
     * one atomic add to the integer counter lane.
     */
    [[nodiscard]] std::int32_t UpdateUnitStat(const char* statPath, const std::int32_t* delta);

    /**
     * Sets one float stat counter to `max(current, *candidate)` using an
     * atomic compare-exchange loop over the bitwise float lane.
     */
    void SetUnitStatGreaterFloat(const char* statPath, const float* candidate);
    void SetUnitStatGreaterFloat(CArmyStatItem* item, float candidate);

    /**
     * Finds one trigger by case-insensitive name from trigger-list lanes and
     * returns one retained shared pointer in `outTrigger`.
     */
    std::shared_ptr<STrigger>* GetTrigger(std::shared_ptr<STrigger>* outTrigger, const char* triggerName);

    /**
     * Resolves trigger/stat lanes, builds one `SCondition` record, and appends
     * it to the target trigger condition vector.
     */
    static void SetArmyStatsTrigger(
      const EntityCategorySet* categorySet,
      CArmyStats* armyStats,
      const char* triggerName,
      const char* statPath,
      ETriggerOperator triggerOperator,
      float triggerValue
    );

    /**
     * Ensures one named trigger exists in the trigger-list lane, creating and
     * appending it when missing.
     */
    void EnsureTriggerExists(const char* triggerName);

    /**
     * Finds one trigger by case-insensitive name and removes the first match
     * from the trigger list.
     */
    void RemoveArmyStatsTrigger(const char* triggerName);

    /**
     * Evaluates all trigger conditions and dispatches `OnStatsTrigger` for
     * each trigger whose conditions all pass in this update.
     */
    void Update();

    /**
     * Resolves one string-stat path through the CArmyStats name-index cache and
     * creates/caches missing entries on demand.
     */
    [[nodiscard]] CArmyStatItem* GetStringItemCached(scfa::StrArg statPath);

    /**
     * Resolves one string-stat path through the cached lookup and writes one
     * string value to that stat item.
     */
    void SetStringValueByPath(scfa::StrArg statPath, const fa::string& value);

  private:

  public:
    ArmyNameIndexTree mNameIndex;
    ArmyTriggerList mTriggers;
    CAiBrain* mOwnerArmy;
  };

  /**
   * Resolves one army-stat item by path from the name-index cache and creates
   * and caches the lane when missing.
   */
  [[nodiscard]] CArmyStatItem* ResolveArmyStatItemCachedCreate(CArmyStats* armyStats, const char* statPath);

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): the
   * folder prompt CArmyStats::DumpStats shows on its first call, given the
   * default directory and replacing it with the path the user accepts. False
   * when the user cancelled: nothing is written then (issue #411). The client
   * sets it during static initialisation
   * (moho/app/SnapshotDirectoryDialog.cpp); a headless build leaves it null and
   * keeps the default.
   */
  using SnapshotDirectoryPrompt = bool (*)(fa::string& directory);
  extern SnapshotDirectoryPrompt sSnapshotDirectoryPrompt;
} // namespace moho

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CArmyStatItem*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CArmyStatItem(scfa::RRef* outRef, moho::CArmyStatItem* value);
} // namespace scfa
