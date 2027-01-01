// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "legacy/thread/Mutex.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/containers/TDatList.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/misc/CDiskWatch.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/sim/SRuleFootprintsBlueprint.h"

namespace LuaPlus
{
  class LuaState;
  class LuaObject;
} // namespace LuaPlus

namespace scfa
{
  class RType;
}

namespace moho
{
  struct CBackgroundTaskControl;

  struct RResId;

  struct RBlueprint;
  struct REntityBlueprint;
  struct RUnitBlueprint;
  struct RPropBlueprint;
  struct RMeshBlueprint;
  struct RProjectileBlueprint;
  struct REmitterBlueprint;
  struct RBeamBlueprint;
  struct RTrailBlueprint;
  struct REffectBlueprint;

  /**
   * Forward declaration needed here (rather than only at its full definition
   * further below) because `EntityCategoryLookupTable`'s
   * constructor takes a `const RRuleGameRulesImpl*` parameter -- a pointer
   * to an incomplete type is a legal declaration.
   */
  class RRuleGameRules;
  class RRuleGameRulesImpl;

  /**
   * Added in our engine implementation (replay timeline): the viewer starts more sims from one set
   * of rules, and each copies the rules' Lua blueprints, so `rule_ReleaseScriptBlueprints` has to
   * leave them in place.
   */
  extern bool gRuleKeepScriptBlueprints;

  /**
   * Added in our engine implementation (sim_BlueprintLookupCache): bumped whenever a rules object
   * is made or freed or a blueprint map gains an entry; cached lookups from an older epoch are not
   * used.
   */
  extern std::atomic<std::uint32_t> gBlueprintMapEpoch;
  struct LuaReloadRequestNode;

  /**
   * The category-lookup map's value type is 8-aligned, and the alignment
   * belongs to `EntityCategorySet` itself: it lives on `moho::BVSet` (BVSet.h),
   * which is what `EntityCategorySet` is, not on the `BVIntSet` it embeds.
   * A tree node (`rb_node<V>`) takes the alignment of its value.
   *
   * `CategoryLookupValue` is a plain alias; `Sim.cpp` still spells it.
   */
  using CategoryLookupValue = EntityCategorySet;

  /**
   * The category-name -> category-word-range map embedded in
   * `RRuleGameRulesImpl::mEntityCategoryLookup` (see
   * `RRuleGameRulesImpl::GetEntityCategory`).
   *
   * `GetEntityCategory` (EntityCategoryLookupResolver.cpp) reads the same tree
   * through this type -- corroborating evidence from three independently call
   * sites for the same binary object.
   */
  using CategoryLookupMap = fa::map<fa::string, CategoryLookupValue>;

  /**
   * The object at `RRuleGameRulesImpl::mEntityCategoryLookup`. Its ctor lives in
   * RRuleGameRules.cpp; the layout is complete here (rather than
   * forward-declared) so `Sim.cpp`'s `RegisterBlueprintCategoryMembership` /
   * `AddCategoryMemberBit` can operate on the same object through this typed
   * pointer.
   */
  struct EntityCategoryLookupTable
  {
    CategoryLookupMap mCategoryMap;
    /**
     * An alignment hole sits ahead of the 8-aligned fallback set; it is not a field.
     */
    EntityCategorySet mCategoryFallback;
    RRuleGameRules* mRules;

    /**
     * The word range recorded for `categoryName`, or null when the name is
     * not in the table.
     */
    [[nodiscard]] const EntityCategorySet* TryFind(const fa::string& categoryName) const;

    /**
     * The word range recorded for `categoryName`, or the table's fallback range when the name is not in the table. This
     * is the whole body of `RRuleGameRulesImpl::GetEntityCategory`.
     */
    [[nodiscard]] const EntityCategorySet* FindOrFallback(const fa::string& categoryName) const;

    /**
     * In-place constructs the (empty, sentinel-headed) category-name map and the fallback `EntityCategorySet`.
     */
    explicit EntityCategoryLookupTable(const RRuleGameRulesImpl* owner) noexcept;

    /**
     * No explicit destructor: `mCategoryMap` (`fa::map<fa::string, CategoryLookupValue>`) and `mCategoryFallback`
     * (`EntityCategorySet`) are both real typed members now.
     */
    EntityCategoryLookupTable(const EntityCategoryLookupTable&) = delete;
    EntityCategoryLookupTable& operator=(const EntityCategoryLookupTable&) = delete;
  };

  /**
   * Each blueprint table is `std::map<std::string, TBlueprint*>`. The mapped
   * lane is stored untyped and cast at each use -- one node shape serves all
   * seven tables -- so a `void*` mapped type is the faithful model.
   *
   * The key order
   * is the default `std::less`, which is `char_traits::compare` over the common
   * prefix then length, and `fa::string::operator<` is
   * `compare(rhs.view()) < 0`.
   */
  using RRuleGameRulesBlueprintMap = fa::map<fa::string, void*>;

  /**
   * One export binding per target Lua state in `RRuleGameRulesImpl::mMaps`: the root state and the blueprint
   * ordinals still to be exported to it.
   */
  struct RRuleGameRulesLuaExportBinding
  {
    LuaPlus::LuaState* mRootState;
    fa::set<std::uint32_t> mPendingBlueprintOrdinals;
  };

  class RRuleGameRules : public InstanceCounter<RRuleGameRules>
  {
  public:
    static scfa::RType* sType;
    static scfa::RType* sType2;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * `InstanceCounter<RRuleGameRules>`'s +1 (an integer `lock xadd` into the
     * stat), then the vtable store.
     */
    RRuleGameRules() = default;

    virtual ~RRuleGameRules() = default;

    /**
     * Allocates one `RRuleGameRulesImpl` object and runs the concrete constructor with active-mod payload plus the
     * background-task control that blueprint loading reports progress to (null when nothing is watching).
     */
    [[nodiscard]] static RRuleGameRules* Create(const fa::string& activeMods, CBackgroundTaskControl* initHandler);

    virtual void ExportToLuaState(LuaPlus::LuaState*) = 0;

    virtual void UpdateLuaState(LuaPlus::LuaState*) = 0;

    virtual void CancelExport(LuaPlus::LuaState*) = 0;

    virtual int AssignNextOrdinal() = 0;

    virtual RBlueprint* GetBlueprintFromOrdinal(int ordinal) const = 0;

    virtual const SRuleFootprintsBlueprint* GetFootprints() const = 0;

    virtual const SNamedFootprint* FindFootprint(const SFootprint& footprint, const char* name) const = 0;

    virtual const RRuleGameRulesBlueprintMap& GetUnitBlueprints() = 0;

    virtual const RRuleGameRulesBlueprintMap& GetPropBlueprints() = 0;

    virtual const RRuleGameRulesBlueprintMap& GetProjectileBlueprints() = 0;

    virtual const RRuleGameRulesBlueprintMap& GetMeshBlueprints() = 0;

    virtual REntityBlueprint* GetEntityBlueprint(const RResId&) = 0;

    virtual RUnitBlueprint* GetUnitBlueprint(const RResId&) = 0;

    virtual RPropBlueprint* GetPropBlueprint(const RResId&) = 0;

    virtual RMeshBlueprint* GetMeshBlueprint(const RResId&) = 0;

    virtual RProjectileBlueprint* GetProjectileBlueprint(const RResId&) = 0;

    virtual REmitterBlueprint* GetEmitterBlueprint(const RResId&) = 0;

    virtual RBeamBlueprint* GetBeamBlueprint(const RResId&) = 0;

    virtual RTrailBlueprint* GetTrailBlueprint(const RResId&) = 0;

    virtual REffectBlueprint* GetEffectBlueprint(const RResId&) = 0;

    virtual unsigned int GetUnitCount() const = 0;

    virtual const EntityCategorySet* GetEntityCategory(const char*) const = 0;

    virtual EntityCategorySet ParseEntityCategory(const char*) const = 0;

    virtual void UpdateChecksum(void* md5Context, void* fileHandle) = 0;

    /**
     * Adapter overload for callsites that still pass a normalized string id.
     */
    RPropBlueprint* GetPropBlueprint(const fa::string& blueprintId);
  };

  /**
   * concrete runtime rules object used by session/sim pointers.
   */
  class RRuleGameRulesImpl : public RRuleGameRules
  {
  public:
    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Initializes rule Lua/runtime storage, runs core Lua init forms, loads
     * `/lua/RuleInit.lua`, and rebuilds category caches.
     */
    RRuleGameRulesImpl(const fa::string& activeMods, CBackgroundTaskControl* initHandler);

    /**
     * Releases runtime blueprint/category/Lua storage owned by this concrete rule object; the `RRuleGameRules` base's
     * `InstanceCounter` then takes the instance count back.
     */
    ~RRuleGameRulesImpl() override;

    void ExportToLuaState(LuaPlus::LuaState* luaState) override;

    /**
     * Added in our engine implementation (plan WPR.35): lets go of the rules' `__blueprints` table once the sim has its
     * copy. For a program that reloads no blueprints and exports to no other state.
     */
    void ReleaseScriptBlueprints();

    /**
     * Added in our engine implementation: the sim has exported, after the session did when it wants a copy, and only
     * those two states ever export. `rule_ReleaseScriptBlueprints` frees the rules' copy here.
     */
    void OnSimHasBlueprints();

    void UpdateLuaState(LuaPlus::LuaState* luaState) override;

    /**
     * Added in our engine implementation: `UpdateLuaState` unless another thread holds the rules' lock (the sim
     * exporting the blueprints to a new state), then nothing; false when it skipped.
     */
    [[nodiscard]] bool TryUpdateLuaState(LuaPlus::LuaState* luaState);

    /**
     * The body of `UpdateLuaState`, with the rules' lock held. Added in our engine implementation.
     */
    void UpdateLuaStateLocked(LuaPlus::LuaState* luaState);

    void CancelExport(LuaPlus::LuaState* luaState) override;

    int AssignNextOrdinal() override;

    RBlueprint* GetBlueprintFromOrdinal(int ordinal) const override;

    const SRuleFootprintsBlueprint* GetFootprints() const override;

    const SNamedFootprint* FindFootprint(const SFootprint& footprint, const char* name) const override;

    const RRuleGameRulesBlueprintMap& GetUnitBlueprints() override;

    const RRuleGameRulesBlueprintMap& GetPropBlueprints() override;

    const RRuleGameRulesBlueprintMap& GetProjectileBlueprints() override;

    const RRuleGameRulesBlueprintMap& GetMeshBlueprints() override;

    REntityBlueprint* GetEntityBlueprint(const RResId& resId) override;

    RUnitBlueprint* GetUnitBlueprint(const RResId& resId) override;

    RPropBlueprint* GetPropBlueprint(const RResId& resId) override;

    RMeshBlueprint* GetMeshBlueprint(const RResId& resId) override;

    RProjectileBlueprint* GetProjectileBlueprint(const RResId& resId) override;

    REmitterBlueprint* GetEmitterBlueprint(const RResId& resId) override;

    RBeamBlueprint* GetBeamBlueprint(const RResId& resId) override;

    RTrailBlueprint* GetTrailBlueprint(const RResId& resId) override;

    REffectBlueprint* GetEffectBlueprint(const RResId& resId) override;

    unsigned int GetUnitCount() const override;

    const EntityCategorySet* GetEntityCategory(const char* categoryName) const override;

    EntityCategorySet ParseEntityCategory(const char* categoryExpression) const override;

    void UpdateChecksum(void* md5Context, void* fileHandle) override;

    /**
     * Rebuilds global Lua `categories` userdata table from runtime category
     * lookup storage and refreshes per-unit economy restriction caches.
     */
    void SetupCategories();

  public:
    LuaPlus::LuaState* mLuaState;
    fa::vector<RRuleGameRulesLuaExportBinding> mMaps;
    RRuleGameRulesBlueprintMap mUnitBlueprints;
    RRuleGameRulesBlueprintMap mProjectileBlueprints;
    RRuleGameRulesBlueprintMap mPropBlueprints;
    RRuleGameRulesBlueprintMap mMeshBlueprints;
    RRuleGameRulesBlueprintMap mBeamBlueprints;
    fa::vector<RBlueprint*> mBlueprintsByOrdinal;
    EntityCategoryLookupTable* mEntityCategoryLookup;
    CDiskWatchListener mDiskWatchListener; // watches "*.bp"
    fa::mutex mLock;                       // 8 bytes on x86, larger on x64
    /**
     * Vector of per-target-LuaState export bindings. Previously modeled under
     * the name `mLuaExports`.
     *
     * Real `fa::vector<RRuleGameRulesLuaExportBinding>`, not a
     * hand-rolled pointer-triplet struct (see the removed
     * `RRuleGameRulesLuaExportBindingArray` note above). Migrating this
     * field surfaced a genuine behavioral divergence in the growth path
     * that was hand-rolled around it (`ReserveExportBindingCapacity`,
     * RRuleGameRules.cpp, now fixed to call `reserve()`):
     *   - The old code allocated with `new RRuleGameRulesLuaExportBinding[
     *     requestedCapacity]{}`, which default-*constructs* every slot up
     *     to the full new capacity (not just the live prefix), then
     *     *assigned* (`newBegin[i] = oldBegin[i]`) the live elements into
     *     those already-live slots, and freed the old buffer with
     *     `delete[]`.
     * - The real binary never does this. `[size(), capacity())` is genuinely
     *   raw memory in the real object, never a run of live default-
     *   constructed elements. The hand-rolled growth policy
     *   (`capacity>0 ? capacity*2 : 4`, in the removed
     *   `AddOrGetExportBinding`) was also wrong on its own terms --
     *   `fa::vector<T>::recommended_capacity()` grows 1.5x (`cur + cur/2`),
     *   not 2x. Both divergences are fixed by routing growth through the real
     *   `reserve()`/`insert()` API instead of hand-rolling it.
     */
    SRuleFootprintsBlueprint mFootprints;
    RRuleGameRulesBlueprintMap mEmitterBlueprints;
    RRuleGameRulesBlueprintMap mTrailBlueprints;
    /**
     * Blueprint files that changed on disk, each reloaded once its deadline
     * passes (`UpdateLuaState`).
     */
    TDatList<LuaReloadRequestNode, void> mPendingBlueprintReloads;
  };

  /**
   * Imports `/lua/ui/lobby/lobbyComm.lua` and returns `GetDefaultPlayerOptions()` result.
   */
  [[nodiscard]] LuaPlus::LuaObject RULE_GetDefaultPlayerOptions(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation (`sim_BlueprintNameCache`): the blueprint a script names, as every caller looks
   * it up (`STR_InitFilename` of the name, then `GetXBlueprint`).
   */
  [[nodiscard]] REmitterBlueprint* RULE_FindEmitterBlueprintByName(RRuleGameRules* rules, const char* name);
  [[nodiscard]] RTrailBlueprint* RULE_FindTrailBlueprintByName(RRuleGameRules* rules, const char* name);
  [[nodiscard]] RProjectileBlueprint* RULE_FindProjectileBlueprintByName(RRuleGameRules* rules, const char* name);

  /**
   * Added in our engine implementation (`wld_StartSimEarly`): the rules' Lua copy of the blueprints is freed once both
   * the session (`RULE_ReleaseDeferredScriptBlueprints`, after its export) and the sim (`OnSimHasBlueprints`) have.
   */
  void RULE_DeferScriptBlueprintRelease(RRuleGameRules* rules) noexcept;
  void RULE_ReleaseDeferredScriptBlueprints(RRuleGameRules* rules);

  /**
   * Added in our engine implementation (the map editor, src/editor): the rules a session ends with are kept for the
   * next session with the same mods instead of being deleted.
   */
  void RULE_SetKeepBetweenSessions(bool keep);

  /**
   * The session loader's rules for `gameMods`: the kept ones when their mods match (taken out of the
   * keep), else newly built. Either way they are marked as lent to the session being loaded.
   */
  [[nodiscard]] RRuleGameRules* RULE_TakeOrCreate(const fa::string& gameMods, CBackgroundTaskControl* loadControl);

  /**
   * `~CWldSession`: keeps the session's rules when keeping is on and they are the ones lent to it, after
   * dropping the session state's export binding (the state is deleted next). False: the caller deletes them.
   */
  [[nodiscard]] bool RULE_KeepAfterSession(RRuleGameRules* rules, LuaPlus::LuaState* sessionState);

  /**
   * The kept rules, left kept, or null while none are (or they are still being built). For reading blueprints between
   * sessions on the main thread (the editor's opened map): a session load takes them with `RULE_TakeOrCreate`.
   */
  [[nodiscard]] RRuleGameRules* RULE_PeekKept();

  /**
   * Added in our engine implementation: the rules lent to the running session that will be kept after it
   * (`RULE_TakeOrCreate` with keeping on), or null.
   */
  [[nodiscard]] RRuleGameRules* RULE_PeekLent();

  /**
   * Deletes the kept rules, if any (the editor, before the engine shuts down).
   */
  void RULE_DeleteKept();

  /**
   * Builds the rules for `gameMods` on a thread of its own and keeps them, so that even the first session takes them
   * (the editor, at startup, with the mods its plays use).
   */
  void RULE_PrepareKept(const fa::string& gameMods);

  /**
   * Waits for a RULE_PrepareKept thread, if one runs (it reads the file system's mounts).
   */
  void RULE_FinishPreparingKept();
} // namespace moho
