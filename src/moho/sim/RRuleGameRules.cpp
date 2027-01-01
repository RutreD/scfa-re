// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "RRuleGameRules.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <new>
#include <thread>
#include <string>
#include <string_view>
#include <unordered_map>
#include <typeinfo>
#include <utility>

#include <cfloat>
#include <system_error>

#include "legacy/thread/Mutex.h"
#include "../resource/RResId.h"
#include "scfa/core/utils/Global.h"
#include "moho/lua/ScriptChunkCache.h"
#include "moho/misc/CZipFile.h"
#include "platform/SimulationThread.h"
#include "scfa/core/algorithms/MD5.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaError.h"
#include "lua/LuaObject.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_String.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/CDiskWatch.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/ScrDebugHooks.h"
#include "moho/misc/StatItem.h"
#include "moho/resource/blueprints/RBlueprint.h"
#include "moho/resource/blueprints/REffectBlueprint.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/resource/blueprints/RBeamBlueprint.h"
#include "moho/resource/blueprints/REmitterBlueprint.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/sim/Sim.h"
#include "moho/resource/blueprints/RPropBlueprint.h"
#include "moho/resource/blueprints/RTrailBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/BlueprintLoaderContext.h"
#include "moho/sim/CBackgroundTaskControl.h"
#include "moho/sim/SimWorkerPool.h"
#include "lua/LuaCrashDump.h"

namespace moho
{
  /**
   * Added in our engine implementation: switch for the blueprint lookup shortcuts in
   * `LookupBlueprintByResId` (search with the id's own string, skip the normalized retry when
   * normalizing cannot change the name). Live; the same blueprint is found either way.
   */
  bool sim_BlueprintLookupFast = true;
  TConVar<bool> gTConVar_sim_BlueprintLookupFast(
    "sim_BlueprintLookupFast",
    "Look blueprints up without copying the id, and skip the normalized retry when it cannot match (same results).",
    &sim_BlueprintLookupFast
  );

  /**
   * Added in our engine implementation: switch for the per-thread cache in front of the unit and
   * entity blueprint lookups by name. Live; the cache only keeps an answer the maps gave for exactly
   * that name, and `gBlueprintMapEpoch` drops every entry once any rules object is made, freed or
   * gains a blueprint.
   */
  bool sim_BlueprintLookupCache = true;
  TConVar<bool> gTConVar_sim_BlueprintLookupCache(
    "sim_BlueprintLookupCache",
    "Remember unit and entity blueprint lookups by name on each thread until a blueprint map changes (same results).",
    &sim_BlueprintLookupCache
  );

  std::atomic<std::uint32_t> gBlueprintMapEpoch{1u};

  bool gRuleKeepScriptBlueprints = false;

  /**
   * Added in our engine implementation: switch for `OnSimHasBlueprints`. Off on x86, where Lua frees
   * reach the allocator classes formations and projectiles reuse addresses from
   * (docs/development/RETAIL_REPLAY_PARITY.md).
   */
  bool rule_ReleaseScriptBlueprints = INTPTR_MAX != INT32_MAX;
  TConVar<bool> gTConVar_rule_ReleaseScriptBlueprints(
    "rule_ReleaseScriptBlueprints",
    "Free the rules' Lua copy of the blueprints once the session and the sim have their own (read at sim start).",
    &rule_ReleaseScriptBlueprints
  );

  /**
   * The rules whose Lua blueprints the session loader frees (RULE_DeferScriptBlueprintRelease).
   */
  std::atomic<const RRuleGameRules*> gLoaderReleasesBlueprints{nullptr};
  /**
   * For those rules: how many of the session and the sim still have to copy the blueprints (2, 1, 0).
   */
  std::atomic<int> gDeferredCopiesPending{0};

  /**
   * One blueprint file waiting to be reloaded, linked into
   * `RRuleGameRulesImpl::mPendingBlueprintReloads`. Retiring one is a plain
   * `delete` (then the unlink).
   */
  struct LuaReloadRequestNode : TDatListItem<LuaReloadRequestNode, void>
  {
    /**
     * Self-links the node, stores the reload deadline, copies the path and
     * zeroes `reserved28`. `UpdateLuaState` calls it on a fresh allocation.
     */
    LuaReloadRequestNode(float reloadAt, const fa::string& path);

    float reloadAtSeconds;
    fa::string sourcePath;
    std::uint32_t reserved28;
  };

  LuaReloadRequestNode::LuaReloadRequestNode(
    const float reloadAt,
    const fa::string& path
  )
    : reloadAtSeconds(reloadAt)
    , sourcePath(path)
    , reserved28(0u)
  {}

  // EntityCategoryLookupTable used to own a hand-rolled RB-tree reimplementation here
  // (a deleted overlay/ CategoryLookupMap, a per-TU duplicate of the exact same
  // hand-rolled-tree anti-pattern Sim.cpp's CategoryLookupMapView/
  // CategoryLookupNodeView had -- see commit 5bf090ef for that sibling fix). Migrated
  // to a real `fa::map<fa::string, CategoryLookupValue>`; the full type (shared with
  // Sim.cpp, which reaches into the same live object through
  // `RRuleGameRulesImpl::mEntityCategoryLookup`) now lives in RRuleGameRules.h instead
  // of being forward-declared there and redefined here, per the CLAUDE.md
  // duplicate-layout contract. The tree-walk helper functions that used to follow this
  // comment (AllocateCategoryLookupHeadNodeRuntime, LeftmostCategoryLookupDescendant,
  // RightmostCategoryLookupDescendant, RotateCategoryLookupNodeLeft/Right,
  // AdvanceCategoryLookupNodeSuccessor, EraseCategoryLookupNode,
  // DestroyCategoryLookupSubtree, EraseCategoryLookupNodeRange) are gone too, which
  // already implement this exact instantiation's shape with zero template changes (not
  // just re-cited from the Sim.cpp precedent).

  namespace
  {
    template <typename TValue>
    [[nodiscard]] TValue* StoreAdapterLane(
      TValue* const outValue,
      const TValue value
    ) noexcept
    {
      *outValue = value;
      return outValue;
    }

    /**
     * and its whole sibling family. All seven are the same body over a different map; shared search primitive (a plain
     * `std::string::operator<` tree search, no hidden normalization).
     */
    template <typename TBlueprint>
    [[nodiscard]] TBlueprint* LookupBlueprintByResId(
      const RRuleGameRulesBlueprintMap& map,
      const RResId& resId,
      bool* const outFoundByExactName = nullptr
    ) noexcept
    {
      if (outFoundByExactName != nullptr) {
        *outFoundByExactName = false;
      }
      if (resId.name.empty()) {
        return nullptr;
      }

      // Exact: `resId.name` already is the map's `key_type` (fa::string), so
      // finding with it runs the same `std::less<fa::string>` compares as the
      // former byte-identical temporary copy - without allocating one. Changed
      // in our engine implementation (sim_BlueprintLookupFast); off.
      const bool fastLookup = sim_BlueprintLookupFast;
      if (
        const auto found = fastLookup ? map.find(resId.name) : map.find(fa::string(resId.name.view()));
        found != map.end()
      ) {
        if (outFoundByExactName != nullptr) {
          *outFoundByExactName = true;
        }
        return static_cast<TBlueprint*>(found->second);
      }

      // Exact: STR_NormalizeFilenameLowerSlash is a per-byte map that only
      // rewrites 'A'..'Z' and '\\'. With neither present the normalized key
      // equals `resId.name`, whose search just missed, so the retry would miss
      // again - return the same nullptr without copying or searching.
      const std::string_view name = resId.name.view();
      const bool normalizationChangesName = std::ranges::any_of(name, [](const char ch) noexcept {
        return (ch >= 'A' && ch <= 'Z') || ch == '\\';
      });
      if (fastLookup && !normalizationChangesName) {
        return nullptr;
      }

      fa::string slashNormalized(name);
      scfa::STR_NormalizeFilenameLowerSlash(slashNormalized);

      const auto fallbackFound = map.find(slashNormalized);
      if (fallbackFound == map.end()) {
        return nullptr;
      }

      return static_cast<TBlueprint*>(fallbackFound->second);
    }

    /**
     * Added in our engine implementation (sim_BlueprintLookupCache): one thread's memory of
     * blueprint lookups by name. An entry holds only a blueprint the maps returned for exactly that
     * name (no normalized retry), copied name and all, so a hit is the answer the maps would give
     * again while the epoch stands: the maps only gain entries (`GetOrCreateRegisteredBlueprint`),
     * never lose or replace one, until their rules object is freed, and both bump the epoch.
     */
    enum class BlueprintCacheKind : std::uint8_t
    {
      Unit = 1,
      Entity = 2,
    };

    struct BlueprintCacheEntry
    {
      const RRuleGameRulesImpl* rules = nullptr;
      void* blueprint = nullptr;
      std::uint32_t epoch = 0u;
      BlueprintCacheKind kind{};
      std::uint8_t length = 0u;
      char name[46]{};
    };

    constexpr std::size_t kBlueprintCacheSlots = 256u;
    thread_local BlueprintCacheEntry tBlueprintCache[kBlueprintCacheSlots];

    [[nodiscard]] std::size_t BlueprintCacheSlot(
      const std::string_view name,
      const BlueprintCacheKind kind
    ) noexcept
    {
      std::uint32_t hash = 2166136261u ^ static_cast<std::uint32_t>(kind);
      for (const char ch : name) {
        hash = (hash ^ static_cast<std::uint8_t>(ch)) * 16777619u;
      }
      return (hash ^ (hash >> 16)) & (kBlueprintCacheSlots - 1u);
    }

    [[nodiscard]] void* FindCachedBlueprint(
      const RRuleGameRulesImpl* const rules,
      const BlueprintCacheKind kind,
      const std::string_view name
    ) noexcept
    {
      if (name.empty() || name.size() > sizeof(BlueprintCacheEntry::name)) {
        return nullptr;
      }
      const BlueprintCacheEntry& entry = tBlueprintCache[BlueprintCacheSlot(name, kind)];
      if (
        entry.rules != rules || entry.kind != kind || entry.length != name.size() ||
        entry.epoch != gBlueprintMapEpoch.load(std::memory_order_acquire) ||
        std::memcmp(entry.name, name.data(), name.size()) != 0
      ) {
        return nullptr;
      }
      return entry.blueprint;
    }

    void RememberBlueprint(
      const RRuleGameRulesImpl* const rules,
      const BlueprintCacheKind kind,
      const std::string_view name,
      void* const blueprint,
      const std::uint32_t epochBeforeLookup
    ) noexcept
    {
      if (blueprint == nullptr || name.empty() || name.size() > sizeof(BlueprintCacheEntry::name)) {
        return;
      }
      BlueprintCacheEntry& entry = tBlueprintCache[BlueprintCacheSlot(name, kind)];
      entry.rules = rules;
      entry.blueprint = blueprint;
      // The epoch read before the search: a map that changed during it leaves an entry no lookup accepts.
      entry.epoch = epochBeforeLookup;
      entry.kind = kind;
      entry.length = static_cast<std::uint8_t>(name.size());
      std::memcpy(entry.name, name.data(), name.size());
    }

    [[nodiscard]] LuaPlus::LuaState* ResolveRootState(
      LuaPlus::LuaState* state
    ) noexcept
    {
      if (!state) {
        return nullptr;
      }

      LuaPlus::LuaState* const root = state->GetRootState();
      return root ? root : state;
    }

    [[nodiscard]] bool IsLuaFunction(
      const LuaPlus::LuaObject& object
    ) noexcept
    {
      return object.m_state != nullptr && object.m_object.tt == LUA_TFUNCTION;
    }

    void SetGlobalCopy(
      LuaPlus::LuaState* const sourceState,
      LuaPlus::LuaState* const targetRootState,
      const char* const globalName
    )
    {
      if (!sourceState || !targetRootState || !globalName) {
        return;
      }

      // The rules keep their own Lua universe, so a value read out of it cannot
      // simply be pushed onto the session's stack - LuaObject::PushStack rejects
      // that outright, which is what aborted every skirmish load.
      LuaPlus::LuaObject sourceValue = sourceState->GetGlobal(globalName);
      LuaPlus::LuaObject copied = SCR_Copy(sourceValue, targetRootState);
      LuaPlus::LuaObject globals = targetRootState->GetGlobals();
      globals.SetObject(globalName, copied);
    }

    /**
     * Rebuilds the Lua `categories` table on `targetState` from the rules' category-lookup map, publishing one freshly
     * constructed `EntityCategory` userdata per entry.
     */
    void PublishCategoriesTable(
      RRuleGameRulesImpl& rules,
      LuaPlus::LuaState* const targetState
    )
    {
      if (!targetState) {
        return;
      }

      LuaPlus::LuaObject globals = targetState->GetGlobals();
      LuaPlus::LuaObject categoriesTable{};
      categoriesTable.AssignNewTable(targetState, 0, 0);
      globals.SetObject("categories", categoriesTable);

      const EntityCategoryLookupTable* const categoryLookup = rules.mEntityCategoryLookup;
      if (categoryLookup == nullptr) {
        return;
      }

      // `categoryMap.begin()`/`end()` is `rb_tree::leftmost()`/`header()` --
      // the same `head->left` / `head` walk this loop used to do by hand,
      // now through the real container's own iterator (RbTree.h `rb_iterator`).
      for (const auto& [categoryName, categoryValue] : categoryLookup->mCategoryMap) {
        EntityCategorySet categoryValueCopy = categoryValue;
        LuaPlus::LuaObject categoryLuaObject{};
        (void)func_NewEntityCategory(targetState, &categoryLuaObject, &categoryValueCopy);
        categoriesTable.SetObject(categoryName.c_str(), categoryLuaObject);
      }
    }

    [[nodiscard]] RRuleGameRulesLuaExportBinding* FindExportBinding(
      RRuleGameRulesImpl& rules,
      LuaPlus::LuaState* const rootState
    ) noexcept
    {
      if (!rootState) {
        return nullptr;
      }

      for (auto& binding : rules.mMaps) {
        if (binding.mRootState == rootState) {
          return &binding;
        }
      }
      return nullptr;
    }

    /**
     * found" path below now calls this method by name instead of hand- rolling the append (bump `mEnd`, write fields,
     * `.clear()` the already-live default-constructed set).
     */
    [[nodiscard]] RRuleGameRulesLuaExportBinding* AddOrGetExportBinding(
      RRuleGameRulesImpl& rules,
      LuaPlus::LuaState* const rootState
    )
    {
      if (!rootState) {
        return nullptr;
      }

      if (RRuleGameRulesLuaExportBinding* const existing = FindExportBinding(rules, rootState)) {
        return existing;
      }

      RRuleGameRulesLuaExportBinding freshBinding{};
      freshBinding.mRootState = rootState;
      // `mPendingBlueprintOrdinals` is already a freshly default-constructed
      // empty `fa::set<uint32_t>` via `RRuleGameRulesLuaExportBinding{}`'s
      // member init -- no separate `.clear()` needed.

      // `insert`'s own internal `cur+count <= capacity()` check subsumes the
      // old hand-rolled "count >= capacity, so reserve" guard; growth (when
      // needed) goes through `recommended_capacity()`'s real 1.5x policy
      // instead of the previous hand-rolled `capacity*2` guess.
      return rules.mMaps.insert(rules.mMaps.end(), 1, freshBinding);
    }

    void EraseExportBinding(
      RRuleGameRulesImpl& rules,
      RRuleGameRulesLuaExportBinding* const binding
    )
    {
      if (!binding) {
        return;
      }

      rules.mMaps.erase(binding);
    }

    void ProcessPendingReloadRequests(
      RRuleGameRulesImpl& rules
    )
    {
      auto& pending = rules.mPendingBlueprintReloads;
      const float nowSeconds = scfa::time::CyclesToSeconds(scfa::time::GetSystemTimer().ElapsedCycles());

      for (auto* link = pending.mNext; link != &pending;) {
        auto* const node = static_cast<LuaReloadRequestNode*>(link);
        link = link->mNext;
        if (node->reloadAtSeconds <= nowSeconds && rules.mLuaState) {
          scfa::Logf("Refreshing %s", node->sourcePath.c_str());
          LuaPlus::LuaObject reloadBlueprint = rules.mLuaState->GetGlobal("ReloadBlueprint");
          if (IsLuaFunction(reloadBlueprint)) {
            LuaPlus::LuaFunction<void> reloadFunction{reloadBlueprint};
            reloadFunction(node->sourcePath.c_str());
          }

          delete node;
        }
      }
    }

    /**
     * Schedules `sourcePath` for reload `reloadDelaySeconds` from now, as `UpdateLuaState` does for each changed file:
     * a request already pending for the same path only has its deadline pushed back (which also zeroes `reserved28`).
     */
    void EnqueueLuaReloadRequest(
      RRuleGameRulesImpl& rules,
      const fa::string& sourcePath,
      const float reloadDelaySeconds
    )
    {
      auto& pending = rules.mPendingBlueprintReloads;
      const float deadline =
        scfa::time::CyclesToSeconds(scfa::time::GetSystemTimer().ElapsedCycles()) + reloadDelaySeconds;

      for (auto* link = pending.mNext; link != &pending; link = link->mNext) {
        auto* const node = static_cast<LuaReloadRequestNode*>(link);
        if (node->sourcePath == sourcePath) {
          node->reserved28 = 0u;
          node->reloadAtSeconds = deadline;
          return;
        }
      }

      (new LuaReloadRequestNode(deadline, sourcePath))->ListLinkBefore(&pending);
    }

    /**
     * Translation-unit-local staging slot used to surface externally-requested
     * blueprint hot-reload paths (Lua bindings, console commands, future
     * file-watcher integration). `DrainFileWatcherIntoReloadQueue` consumes
     * the slot on each `UpdateLuaState` tick.
     */
    fa::string gPendingBlueprintReloadPath{};

    /**
     * Drains file-watcher notifications into the pending-reload ring. The drain checks the TU-local
     * `gPendingBlueprintReloadPath` slot — when the file-watcher integration stages a path here.
     */
    void DrainFileWatcherIntoReloadQueue(
      RRuleGameRulesImpl& rules
    )
    {
      fa::string& pendingPath = gPendingBlueprintReloadPath;
      if (pendingPath.empty()) {
        return;
      }

      EnqueueLuaReloadRequest(rules, pendingPath, rule_BlueprintReloadDelay);
      pendingPath.clear();
    }

    void SynchronizeBlueprintTable(
      RRuleGameRulesImpl& rules,
      LuaPlus::LuaState* const rootState
    )
    {
      if (!rootState || !rules.mLuaState) {
        return;
      }

      LuaPlus::LuaObject destinationBlueprints = rootState->GetGlobal("__blueprints");

      // What it must not do is what it did before: deep-copy every blueprint
      // through `SCR_Copy` on every single frame, for both the world session
      // and the sim. On a normal map that is thousands of table copies per
      // frame, and all of it is interning strings and allocating tables in two
      // `lua_State`s from two threads. Publish once, which is what the first
      // pass has to do anyway.
      const bool firstPublish = !destinationBlueprints.IsTable();
      if (firstPublish) {
        LuaPlus::LuaObject globals = rootState->GetGlobals();
        LuaPlus::LuaObject replacementTable{};
        replacementTable.AssignNewTable(rootState, 0, 0);
        globals.SetObject("__blueprints", replacementTable);
        destinationBlueprints = rootState->GetGlobal("__blueprints");
      } else {
        return;
      }

      LuaPlus::LuaObject sourceBlueprints = rules.mLuaState->GetGlobal("__blueprints");
      if (!sourceBlueprints.IsTable()) {
        return;
      }

      const std::size_t ordinalCount = rules.mBlueprintsByOrdinal.size();

      for (std::size_t ordinal = 0; ordinal < ordinalCount; ++ordinal) {
        LuaPlus::LuaObject sourceEntry = sourceBlueprints.GetByIndex(static_cast<int32_t>(ordinal));
        LuaPlus::LuaObject copiedEntry = SCR_Copy(sourceEntry, rootState);
        destinationBlueprints.SetObject(static_cast<int32_t>(ordinal), copiedEntry);

        RBlueprint* const blueprint = rules.mBlueprintsByOrdinal[ordinal];
        if (blueprint) {
          const char* const blueprintId = blueprint->mBlueprintId.c_str();
          if (blueprintId && *blueprintId) {
            destinationBlueprints.SetObject(blueprintId, copiedEntry);
          }
        }
      }
    }

    void DestroyBlueprintObjectsFromOrdinalArray(
      RRuleGameRulesImpl& rules
    ) noexcept
    {
      for (RBlueprint*& slot : rules.mBlueprintsByOrdinal) {
        if (slot != nullptr) {
          delete slot;
          slot = nullptr;
        }
      }

      // Drain it through a scoped swap so the vector's own deallocation lane
      // runs at that point, instead of a hand-rolled `operator delete` on the
      // begin lane.
      fa::vector<RBlueprint*> drained;
      drained.swap(rules.mBlueprintsByOrdinal);
    }

    void DestroyEffectBlueprintsInMap(
      RRuleGameRulesBlueprintMap& map
    ) noexcept
    {
      // The three maps this runs over -- beam, emitter and trail -- hold
      // REffectBlueprint-derived objects, not RBlueprint ones. Those two
      // share a vtable word and an id string and nothing else: REffectBlueprint
      // keeps its fidelity bytes and derived payload where RBlueprint has
      // mDescription and mSource. Casting to RBlueprint* therefore ran
      // ~RBlueprint over the wrong fields, and its first statement --
      // mSource.tidy -- handed fa::string a pointer assembled out of
      // whatever the derived type keeps there. That reached free() with an
      // address no page record owns, which is where quitting a game faulted.
      //
      // REffectBlueprint derives from scfa::RObject, whose destructor is
      // virtual; all three loops delete through that base, which is what makes
      // each object run its own destructor.
      for (auto& entry : map) {
        if (entry.second != nullptr) {
          delete static_cast<REffectBlueprint*>(entry.second);
          entry.second = nullptr;
        }
      }
    }

  } // namespace

  // The `owner` handle written below (mCategoryFallback's universe lane and mRules) is the table's only back-reference
  // to the rules that own it: `ParseEntityCategory` seeds every clause accumulator from it.
  EntityCategoryLookupTable::EntityCategoryLookupTable(
    const RRuleGameRulesImpl* const owner
  ) noexcept
  {
    mCategoryMap.clear();

    mRules = const_cast<RRuleGameRulesImpl*>(owner);
    mCategoryFallback.ResetToEmpty(EntityCategoryHelper{mRules});
    NoteEntityCategoryTableBuilt(); // Added in our engine implementation: sim_CategoryLookupCache
  }

  const EntityCategorySet* EntityCategoryLookupTable::TryFind(
    const fa::string& categoryName
  ) const
  {
    const CategoryLookupMap::const_iterator found = mCategoryMap.find(categoryName);
    return found == mCategoryMap.end() ? nullptr : &found->second;
  }

  const EntityCategorySet* EntityCategoryLookupTable::FindOrFallback(
    const fa::string& categoryName
  ) const
  {
    const EntityCategorySet* const found = TryFind(categoryName);
    return found != nullptr ? found : &mCategoryFallback;
  }

  // No explicit destructor: `mCategoryMap`
  // (`fa::map<fa::string, CategoryLookupValue>`) and `mCategoryFallback`
  // (`EntityCategorySet`) are both real typed members, so implicit member
  // destruction already runs their own real destructors in reverse declaration
  // order - not hand-written source of this class at all (MSVC emits it").

  /**
   * Initializes rule Lua/runtime storage, runs core Lua init forms, publishes
   * `__active_mods`, executes `/lua/RuleInit.lua`, and rebuilds category caches.
   */
  namespace
  {
    /**
     * Added in our engine implementation: changes whenever a rules object is built or destroyed (see
     * BlueprintNameCache).
     */
    std::atomic<std::uint64_t> gRulesGeneration{0u};

    /**
     * Added in our engine implementation (RULE_SetKeepBetweenSessions): the rules kept from the last
     * session, and the ones lent to the session being loaded or played, each with the mods they were
     * built from. The loader thread lends, the main thread keeps, hence the lock.
     */
    struct KeptRules
    {
      std::mutex lock;
      /**
       * Also read without the lock, by the Lua-blueprint release checks.
       */
      std::atomic<bool> enabled{false};
      RRuleGameRules* kept = nullptr;
      fa::string keptMods;
      const RRuleGameRules* lent = nullptr;
      fa::string lentMods;
      /**
       * RULE_PrepareKept: a thread building rules ahead of the first session; `ready` when it ends.
       */
      bool preparing = false;
      std::condition_variable ready;
      std::thread prepareThread;
    };

    KeptRules& Kept()
    {
      // Never destroyed: a joinable thread in a static would end the process at exit.
      static KeptRules* const kept = new KeptRules();
      return *kept;
    }

    /**
     * Waits for a RULE_PrepareKept thread, if one runs, and joins it.
     */
    void FinishPreparing()
    {
      KeptRules& state = Kept();
      std::thread finished;
      {
        std::unique_lock<std::mutex> guard(state.lock);
        state.ready.wait(guard, [&] {
          return !state.preparing;
        });
        finished = std::move(state.prepareThread);
      }
      if (finished.joinable()) {
        finished.join();
      }
    }

    /**
     * The rules' Lua copy of the blueprints stays: the replay viewer starts more sims from one set of rules, and the
     * editor's kept rules export it to every later session and sim.
     */
    [[nodiscard]] bool KeepsScriptBlueprints() noexcept
    {
      return gRuleKeepScriptBlueprints || Kept().enabled.load(std::memory_order_relaxed);
    }

    /**
     * Rules being destroyed are no longer lent (a cancelled load deletes them without a session).
     */
    void RULE_ForgetLent(
      const RRuleGameRules* const rules
    )
    {
      KeptRules& state = Kept();
      const std::lock_guard<std::mutex> guard(state.lock);
      if (state.lent == rules) {
        state.lent = nullptr;
      }
    }
  } // namespace

  RRuleGameRulesImpl::RRuleGameRulesImpl(
    const fa::string& activeMods,
    CBackgroundTaskControl* const initHandler
  )
    : mDiskWatchListener("*.bp")
    , mLock()
    , mLuaState(nullptr)
    , mMaps{}
    , mFootprints{}
    , mUnitBlueprints{}
    , mProjectileBlueprints{}
    , mPropBlueprints{}
    , mMeshBlueprints{}
    , mEmitterBlueprints{}
    , mBeamBlueprints{}
    , mTrailBlueprints{}
    , mBlueprintsByOrdinal()
    , mEntityCategoryLookup(nullptr)
  {
    gBlueprintMapEpoch.fetch_add(1u, std::memory_order_acq_rel); // sim_BlueprintLookupCache
    mLuaState = new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE);
    lua::NameLuaVm(mLuaState->m_state, "GameRules"); // diagnostics label only

    // `mMaps{}` in the member-init list above already default-constructs a
    // real, empty `fa::vector<RRuleGameRulesLuaExportBinding>` (null
    // proxy/first_/last_/end_) -- no separate field-by-field reset needed
    // now that it is a real vector rather than a hand-rolled pointer quad.

    // Each map builds its own sentinel head in its constructor, once per table,
    // through a per-table head allocator.

    // fresh EntityCategoryLookupTable, swaps it into mEntityCategoryLookup, and
    // destroys whatever was there before (always null on first construction).
    EntityCategoryLookupTable* const newCategoryLookup = new EntityCategoryLookupTable(this);
    EntityCategoryLookupTable* const oldCategoryLookup = mEntityCategoryLookup;
    mEntityCategoryLookup = newCategoryLookup;
    delete oldCategoryLookup;

    if (CScrLuaInitFormSet* const coreInitSet = SCR_FindLuaInitFormSet("Core"); coreInitSet != nullptr) {
      coreInitSet->RunInits(mLuaState);
    }

    if (SCR_IsDebugWindowActive()) {
      SCR_HookState(mLuaState);
    }

    LuaPlus::LuaObject activeModsValue{};
    if (!activeMods.empty()) {
      LuaPlus::LuaObject deserializedMods{};
      (void)SCR_FromString(&deserializedMods, activeMods, mLuaState);
      activeModsValue = deserializedMods;
    } else {
      activeModsValue.AssignNewTable(mLuaState, 0, 0);
    }

    LuaPlus::LuaObject globals = mLuaState->GetGlobals();
    globals.SetObject("__active_mods", activeModsValue);

    scfa::LogScopeEntry ruleMemoryScope(fa::string("MEM: %i bytes used"));
    {
      // Everything /lua/RuleInit.lua registers lands on this rules object, and
      // its progress callbacks report to the load control that asked for it.
      const BlueprintLoaderContextScope loaderContext(this, initHandler);
      (void)SCR_LuaDoScript(mLuaState, "/lua/RuleInit.lua", nullptr);
    }

    ruleMemoryScope.Emit();
    SetupCategories();
  }

  /**
   * Returns `/lua/ui/lobby/lobbyComm.lua:GetDefaultPlayerOptions()`. A script
   * error (lua_RuntimeError) is logged and the result stays nil.
   */
  LuaPlus::LuaObject RULE_GetDefaultPlayerOptions(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject defaultOptions{};
    try {
      const LuaPlus::LuaObject lobbyComm = SCR_Import(state, "/lua/ui/lobby/lobbyComm.lua");
      const LuaPlus::LuaFunction<LuaPlus::LuaObject> getDefaultPlayerOptions(lobbyComm["GetDefaultPlayerOptions"]);
      defaultOptions = getDefaultPlayerOptions();
    } catch (const lua_RuntimeError& error) {
      scfa::Warnf("Fault running GetDefaultPlayerOptions in LobbyComm.lua: %s", error.what());
    }
    return defaultOptions;
  }

  /**
   * Allocates one `RRuleGameRulesImpl` object and runs the concrete
   * constructor with active-mod payload + optional init wait-set pointer.
   */
  RRuleGameRules* RRuleGameRules::Create(
    const fa::string& activeMods,
    CBackgroundTaskControl* const initHandler
  )
  {
    // Added in our engine implementation: the simulation reads them, so a script here may not go on without memory.
    const scfa::RefusalEndsGame refusals;
    auto* const storage = static_cast<RRuleGameRulesImpl*>(::operator new(sizeof(RRuleGameRulesImpl)));

    return new (storage) RRuleGameRulesImpl(activeMods, initHandler);
  }

  /**
   * Adapter overload for callsites that still pass normalized id strings.
   */
  RPropBlueprint* RRuleGameRules::GetPropBlueprint(
    const fa::string& blueprintId
  )
  {
    RResId lookup{};
    lookup.name = fa::string(blueprintId.data(), blueprintId.size());
    return GetPropBlueprint(lookup);
  }

  /**
   * Releases runtime blueprint/category/Lua storage owned by this concrete rule object; the `RRuleGameRules` base's
   * `InstanceCounter` then takes the instance count back.
   */
  RRuleGameRulesImpl::~RRuleGameRulesImpl()
  {
    gBlueprintMapEpoch.fetch_add(1u, std::memory_order_acq_rel); // sim_BlueprintLookupCache
    // Added in our engine implementation: a sim Lua state prepared for these rules that no sim
    // took holds an export binding into them; it goes first.
    SIM_DiscardPreparedLuaState(this);
    RULE_ForgetLent(this); // Added in our engine implementation: a later rules object may get this address
    const RRuleGameRules* expected =
      this; // Added in our engine implementation (wld_StartSimEarly): a later rules object may get this address
    (void)gLoaderReleasesBlueprints.compare_exchange_strong(expected, nullptr);
    gRulesGeneration.fetch_add(
      1u, std::memory_order_relaxed
    ); // Added in our engine implementation, see BlueprintNameCache
    DestroyBlueprintObjectsFromOrdinalArray(*this);

    DestroyEffectBlueprintsInMap(mBeamBlueprints);
    DestroyEffectBlueprintsInMap(mEmitterBlueprints);
    DestroyEffectBlueprintsInMap(mTrailBlueprints);

    // No manual teardown here: `mMaps` (now a real
    // `fa::vector< RRuleGameRulesLuaExportBinding>`) is destroyed by ordinary
    // implicit member destruction after this body returns, which is precisely
    // what `fa::vector<T>::~vector()` (`destroy_range` + `operator delete`,
    // `legacy/containers/Vector.h`) already does. Same pattern already used
    // just below for the seven blueprint maps.

    // (EntityCategoryLookupTable's real destructor, see above)
    // directly, then `operator delete`s the block - exactly what a plain
    // typed `delete` compiles to.
    delete mEntityCategoryLookup;
    mEntityCategoryLookup = nullptr;

    // Each map's destructor frees its own nodes and sentinel head, in reverse
    // declaration order, which is what member destruction does anyway.

    delete mLuaState;
    mLuaState = nullptr;
  }

  /**
   * Rebuilds the global Lua `categories` table from runtime category-lookup
   * map entries, then refreshes each unit blueprint's economy restrictions.
   */
  void RRuleGameRulesImpl::SetupCategories()
  {
    PublishCategoriesTable(*this, mLuaState);

    for (const auto& entry : mUnitBlueprints) {
      auto* const unitBlueprint = static_cast<RUnitBlueprint*>(entry.second);
      if (unitBlueprint != nullptr) {
        unitBlueprint->AddEconomyRestrictions(this);
      }
    }
  }

  /**
   * Exports active-mod and blueprint globals to the target root Lua state and
   * tracks the state in the runtime export-binding list.
   */
  void RRuleGameRulesImpl::ExportToLuaState(
    LuaPlus::LuaState* luaState
  )
  {
    if (!luaState || !mLuaState) {
      return;
    }

    const fa::mutex::scoped_lock exportLock(mLock);

    LuaPlus::LuaState* const rootState = ResolveRootState(luaState);
    if (!rootState) {
      return;
    }

    SetGlobalCopy(mLuaState, rootState, "__active_mods");
    SetGlobalCopy(mLuaState, rootState, "__blueprints");

    // `categories` is rebuilt rather than copied: every entry becomes a new
    // EntityCategory userdata owned by the target state, exactly as the rules'
    // own state got its table from SetupCategories.
    PublishCategoriesTable(*this, rootState);

    (void)AddOrGetExportBinding(*this, rootState);
  }

  /**
   * Processes pending blueprint reload requests and syncs exported blueprint globals for the target root Lua state.
   * Drains the file-watcher set (`sPFWaitHandleSet`) of changed-file notifications.
   */
  void RRuleGameRulesImpl::ReleaseScriptBlueprints()
  {
    if (mLuaState == nullptr) {
      return;
    }
    const fa::mutex::scoped_lock releaseLock(mLock);
    LuaPlus::LuaObject globals = mLuaState->GetGlobals();
    globals.SetNil("__blueprints");
    lua_setgcthreshold(mLuaState->m_state, 0);
  }

  namespace
  {
    /**
     * The session or the sim has its copy of deferred rules' blueprints; the second of the two frees the rules' own.
     */
    void DeferredCopyDone(
      RRuleGameRulesImpl& rules
    )
    {
      if (gDeferredCopiesPending.fetch_sub(1, std::memory_order_acq_rel) != 1) {
        return;
      }
      const RRuleGameRules* expected = &rules;
      if (
        gLoaderReleasesBlueprints.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel) &&
        rule_ReleaseScriptBlueprints && !KeepsScriptBlueprints()
      ) {
        rules.ReleaseScriptBlueprints();
      }
    }
  } // namespace

  void RRuleGameRulesImpl::OnSimHasBlueprints()
  {
    if (gLoaderReleasesBlueprints.load(std::memory_order_acquire) == this) {
      DeferredCopyDone(*this);
    } else if (rule_ReleaseScriptBlueprints && !KeepsScriptBlueprints()) {
      ReleaseScriptBlueprints();
    }
  }

  void RULE_DeferScriptBlueprintRelease(
    RRuleGameRules* const rules
  ) noexcept
  {
    gDeferredCopiesPending.store(2, std::memory_order_relaxed);
    gLoaderReleasesBlueprints.store(rules, std::memory_order_release);
  }

  void RULE_ReleaseDeferredScriptBlueprints(
    RRuleGameRules* const rules
  )
  {
    if (rules != nullptr && gLoaderReleasesBlueprints.load(std::memory_order_acquire) == rules) {
      DeferredCopyDone(*static_cast<RRuleGameRulesImpl*>(rules));
    }
  }

  void RULE_SetKeepBetweenSessions(
    const bool keep
  )
  {
    KeptRules& state = Kept();
    {
      const std::lock_guard<std::mutex> guard(state.lock);
      state.enabled = keep; // also keeps the rules' Lua copy of the blueprints (KeepsScriptBlueprints)
    }
    if (!keep) {
      FinishPreparing(); // a thread still building drops its rules, as keeping is off
      RULE_DeleteKept();
    }
  }

  void RULE_PrepareKept(
    const fa::string& gameMods
  )
  {
    KeptRules& state = Kept();
    FinishPreparing(); // an earlier one, if any
    const std::lock_guard<std::mutex> guard(state.lock);
    if (!state.enabled || state.preparing || state.kept != nullptr || state.lent != nullptr) {
      return;
    }
    state.preparing = true;
    try {
      CheckWorkerStartLimit(0u);
      state.prepareThread = std::thread([gameMods] {
        scfa::SetThreadName(0xFFFFFFFFu, "Rules ahead");
        platform::SetUpSimulationThread(); // as the loader thread that builds them otherwise
        const auto start = std::chrono::steady_clock::now();
        RRuleGameRules* built = nullptr;
        try {
          const ScriptChunkCacheBatch scriptChunks;
          const CZipFileReadScope archives;
          built = RRuleGameRules::Create(gameMods, nullptr);
        } catch (const std::exception& error) {
          scfa::Warnf("RULE: building the rules ahead failed: %s", error.what());
        }
        KeptRules& kept = Kept();
        RRuleGameRules* dropped = nullptr;
        {
          const std::lock_guard<std::mutex> done(kept.lock);
          if (built != nullptr && kept.enabled && kept.kept == nullptr) {
            kept.kept = built;
            kept.keptMods = gameMods;
          } else {
            dropped = built;
          }
          kept.preparing = false;
        }
        kept.ready.notify_all();
        scfa::Logf(
          "RULE: rules built ahead in %.2f s%s",
          std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
          dropped != nullptr ? " (not kept)" : ""
        );
        delete dropped;
      });
    } catch (const std::system_error& error) { // the load builds them itself
      state.preparing = false;
      scfa::Warnf("RULE: no thread to build the rules ahead: %s", error.what());
    }
  }

  void RULE_FinishPreparingKept()
  {
    FinishPreparing();
  }

  RRuleGameRules* RULE_TakeOrCreate(
    const fa::string& gameMods,
    CBackgroundTaskControl* const loadControl
  )
  {
    KeptRules& state = Kept();
    FinishPreparing(); // rules being built ahead are taken when done, not built twice
    RRuleGameRules* reused = nullptr;
    RRuleGameRules* stale = nullptr;
    bool enabled = false;
    {
      const std::lock_guard<std::mutex> guard(state.lock);
      enabled = state.enabled;
      if (state.kept != nullptr) {
        (state.keptMods == gameMods ? reused : stale) = state.kept;
        state.kept = nullptr;
      }
    }
    if (stale != nullptr) {
      scfa::Logf("RULE: the kept rules were built for other mods; building them again");
    }
    delete stale; // other mods: their blueprints differ
    RRuleGameRules* const rules = reused != nullptr ? reused : RRuleGameRules::Create(gameMods, loadControl);
    if (reused != nullptr) {
      scfa::Logf("RULE: rules built earlier are used again");
    }
    if (enabled) {
      const std::lock_guard<std::mutex> guard(state.lock);
      state.lent = rules;
      state.lentMods = gameMods;
    }
    return rules;
  }

  bool RULE_KeepAfterSession(
    RRuleGameRules* const rules,
    LuaPlus::LuaState* const sessionState
  )
  {
    KeptRules& state = Kept();
    RRuleGameRules* replaced = nullptr;
    {
      const std::lock_guard<std::mutex> guard(state.lock);
      if (!state.enabled || rules == nullptr || rules != state.lent) {
        return false;
      }
      if (sessionState != nullptr) {
        rules->CancelExport(sessionState); // the session's state is deleted right after
      }
      if (state.kept != rules) {
        replaced = state.kept;
      }
      state.kept = rules;
      state.keptMods = state.lentMods;
      state.lent = nullptr;
    }
    SIM_DiscardPreparedLuaState(rules); // a sim state prepared for the session but never taken
    delete replaced;
    return true;
  }

  RRuleGameRules* RULE_PeekKept()
  {
    KeptRules& state = Kept();
    const std::lock_guard<std::mutex> guard(state.lock);
    return state.preparing ? nullptr : state.kept;
  }

  RRuleGameRules* RULE_PeekLent()
  {
    KeptRules& state = Kept();
    const std::lock_guard<std::mutex> guard(state.lock);
    // Held const while lent; the same object is the kept (non-const) rules after the session. Readers only read it.
    return state.enabled ? const_cast<RRuleGameRules*>(state.lent) : nullptr;
  }

  void RULE_DeleteKept()
  {
    KeptRules& state = Kept();
    RRuleGameRules* kept = nullptr;
    {
      const std::lock_guard<std::mutex> guard(state.lock);
      kept = state.kept;
      state.kept = nullptr;
    }
    delete kept;
  }

  void RRuleGameRulesImpl::UpdateLuaState(
    LuaPlus::LuaState* luaState
  )
  {
    if (!luaState) {
      return;
    }

    // The whole body runs under the rules' own mutex.
    //
    // This is not incidental. One `RRuleGameRulesImpl` is shared by the world
    // session and the Sim - `WLD_DoLoading` publishes `wldSession->mRules`
    // into the launch info and `Sim::Sim` adopts it as `mRules` - and both
    // `CWldSession::SessionFrame` (main thread) and `Sim::AdvanceBeat` (sim
    // thread) call this every frame/beat. Both then read and push on the
    // rules' own `lua_State` inside `SynchronizeBlueprintTable`. Without the
    // lock the two threads interleave inside one 5000-entry `SCR_Copy` loop
    // over a single `lua_State`, which corrupts it and faults in `luaV_index`.
    fa::mutex::scoped_lock rulesLock(mLock);
    UpdateLuaStateLocked(luaState);
  }

  bool RRuleGameRulesImpl::TryUpdateLuaState(
    LuaPlus::LuaState* luaState
  )
  {
    if (!luaState) {
      return true;
    }
    fa::mutex::scoped_lock rulesLock(mLock, std::try_to_lock);
    if (!rulesLock.owns_lock()) {
      return false;
    }
    UpdateLuaStateLocked(luaState);
    return true;
  }

  void RRuleGameRulesImpl::UpdateLuaStateLocked(
    LuaPlus::LuaState* luaState
  )
  {
    // Drain pending file-watcher notifications. Each new path that isn't
    // already enqueued for reload becomes a fresh `LuaReloadRequestNode`
    // through the typed ctor binding.
    DrainFileWatcherIntoReloadQueue(*this);

    ProcessPendingReloadRequests(*this);

    LuaPlus::LuaState* const rootState = ResolveRootState(luaState);
    if (!rootState) {
      return;
    }

    RRuleGameRulesLuaExportBinding* const binding = FindExportBinding(*this, rootState);
    if (!binding) {
      return;
    }

    SynchronizeBlueprintTable(*this, rootState);
    binding->mPendingBlueprintOrdinals.clear();
  }

  /**
   * Removes one root Lua-state export binding and clears its `__blueprints`
   * global slot.
   */
  void RRuleGameRulesImpl::CancelExport(
    LuaPlus::LuaState* luaState
  )
  {
    if (!luaState) {
      return;
    }

    LuaPlus::LuaState* const rootState = ResolveRootState(luaState);
    if (!rootState) {
      return;
    }

    RRuleGameRulesLuaExportBinding* const binding = FindExportBinding(*this, rootState);
    if (binding) {
      EraseExportBinding(*this, binding);
    }

    LuaPlus::LuaObject nilValue{};
    nilValue.AssignNil(rootState);
    LuaPlus::LuaObject globals = rootState->GetGlobals();
    globals.SetObject("__blueprints", nilValue);
  }

  /**
   * Returns the current blueprint ordinal count (number of entries in ordinal table).
   */
  int RRuleGameRulesImpl::AssignNextOrdinal()
  {
    return static_cast<int>(mBlueprintsByOrdinal.size());
  }

  /**
   * Returns blueprint pointer by ordinal index from the flat ordinal table.
   */
  RBlueprint* RRuleGameRulesImpl::GetBlueprintFromOrdinal(
    const int ordinal
  ) const
  {
    if (ordinal < 0 || static_cast<std::size_t>(ordinal) >= mBlueprintsByOrdinal.size()) {
      return nullptr;
    }

    return mBlueprintsByOrdinal[static_cast<std::size_t>(ordinal)];
  }

  /**
   * Returns pointer to embedded rule-footprint blueprint storage.
   */
  const SRuleFootprintsBlueprint* RRuleGameRulesImpl::GetFootprints() const
  {
    return &mFootprints;
  }

  /**
   * Finds the closest named footprint with matching occupancy caps by minimizing
   * `max(|sizeX-dx|, |sizeZ-dz|)` over the runtime footprint list.
   */
  const SNamedFootprint* RRuleGameRulesImpl::FindFootprint(
    const SFootprint& footprint,
    const char* name
  ) const
  {
    (void)name;
    const std::uint8_t targetOccupancy = std::to_underlying(footprint.mOccupancyCaps);
    int bestDistance = std::numeric_limits<std::int16_t>::max();
    const SNamedFootprint* bestFootprint = nullptr;

    // The walk reads `mFootprints`' head straight off `this`.
    for (const SNamedFootprint& candidate : mFootprints.mFootprints) {
      const std::uint8_t candidateOccupancy = std::to_underlying(candidate.mOccupancyCaps);
      if (candidateOccupancy != targetOccupancy) {
        continue;
      }

      const int dx = std::abs(static_cast<int>(candidate.mSizeX) - static_cast<int>(footprint.mSizeX));
      const int dz = std::abs(static_cast<int>(candidate.mSizeZ) - static_cast<int>(footprint.mSizeZ));
      const int distance = std::max(dx, dz);
      if (distance < bestDistance) {
        bestDistance = distance;
        bestFootprint = &candidate;
      }
    }

    return bestFootprint;
  }

  const RRuleGameRulesBlueprintMap& RRuleGameRulesImpl::GetUnitBlueprints()
  {
    return mUnitBlueprints;
  }

  const RRuleGameRulesBlueprintMap& RRuleGameRulesImpl::GetPropBlueprints()
  {
    return mPropBlueprints;
  }

  const RRuleGameRulesBlueprintMap& RRuleGameRulesImpl::GetProjectileBlueprints()
  {
    return mProjectileBlueprints;
  }

  const RRuleGameRulesBlueprintMap& RRuleGameRulesImpl::GetMeshBlueprints()
  {
    return mMeshBlueprints;
  }

  /**
   * Entity-blueprint union lookup: unit -> projectile -> prop.
   */
  REntityBlueprint* RRuleGameRulesImpl::GetEntityBlueprint(
    const RResId& resId
  )
  {
    // Added in our engine implementation (sim_BlueprintLookupCache): the same three searches,
    // remembered by name.
    const bool useCache = sim_BlueprintLookupCache;
    const std::string_view name = resId.name.view();
    if (useCache) {
      if (void* const cached = FindCachedBlueprint(this, BlueprintCacheKind::Entity, name)) {
        return static_cast<REntityBlueprint*>(cached);
      }
    }
    const std::uint32_t epoch = gBlueprintMapEpoch.load(std::memory_order_acquire);

    bool exact = false;
    REntityBlueprint* found = nullptr;
    if (RUnitBlueprint* const unit = LookupBlueprintByResId<RUnitBlueprint>(mUnitBlueprints, resId, &exact)) {
      found = static_cast<REntityBlueprint*>(unit);
    } else if (
      RProjectileBlueprint* const projectile =
        LookupBlueprintByResId<RProjectileBlueprint>(mProjectileBlueprints, resId, &exact)
    ) {
      found = static_cast<REntityBlueprint*>(projectile);
    } else {
      found = static_cast<REntityBlueprint*>(LookupBlueprintByResId<RPropBlueprint>(mPropBlueprints, resId, &exact));
    }

    if (useCache && exact) {
      RememberBlueprint(this, BlueprintCacheKind::Entity, name, found, epoch);
    }
    return found;
  }

  RUnitBlueprint* RRuleGameRulesImpl::GetUnitBlueprint(
    const RResId& resId
  )
  {
    // Added in our engine implementation (sim_BlueprintLookupCache), see
    // GetEntityBlueprint.
    const bool useCache = sim_BlueprintLookupCache;
    const std::string_view name = resId.name.view();
    if (useCache) {
      if (void* const cached = FindCachedBlueprint(this, BlueprintCacheKind::Unit, name)) {
        return static_cast<RUnitBlueprint*>(cached);
      }
    }
    const std::uint32_t epoch = gBlueprintMapEpoch.load(std::memory_order_acquire);

    bool exact = false;
    RUnitBlueprint* const found = LookupBlueprintByResId<RUnitBlueprint>(mUnitBlueprints, resId, &exact);
    if (useCache && exact) {
      RememberBlueprint(this, BlueprintCacheKind::Unit, name, found, epoch);
    }
    return found;
  }

  RPropBlueprint* RRuleGameRulesImpl::GetPropBlueprint(
    const RResId& resId
  )
  {
    return LookupBlueprintByResId<RPropBlueprint>(mPropBlueprints, resId);
  }

  RMeshBlueprint* RRuleGameRulesImpl::GetMeshBlueprint(
    const RResId& resId
  )
  {
    return LookupBlueprintByResId<RMeshBlueprint>(mMeshBlueprints, resId);
  }

  RProjectileBlueprint* RRuleGameRulesImpl::GetProjectileBlueprint(
    const RResId& resId
  )
  {
    return LookupBlueprintByResId<RProjectileBlueprint>(mProjectileBlueprints, resId);
  }

  REmitterBlueprint* RRuleGameRulesImpl::GetEmitterBlueprint(
    const RResId& resId
  )
  {
    return LookupBlueprintByResId<REmitterBlueprint>(mEmitterBlueprints, resId);
  }

  RBeamBlueprint* RRuleGameRulesImpl::GetBeamBlueprint(
    const RResId& resId
  )
  {
    return LookupBlueprintByResId<RBeamBlueprint>(mBeamBlueprints, resId);
  }

  RTrailBlueprint* RRuleGameRulesImpl::GetTrailBlueprint(
    const RResId& resId
  )
  {
    return LookupBlueprintByResId<RTrailBlueprint>(mTrailBlueprints, resId);
  }

  /**
   * Effect-blueprint union lookup: emitter -> beam -> trail.
   */
  REffectBlueprint* RRuleGameRulesImpl::GetEffectBlueprint(
    const RResId& resId
  )
  {
    if (REmitterBlueprint* const emitter = GetEmitterBlueprint(resId)) {
      return static_cast<REffectBlueprint*>(emitter);
    }

    if (RBeamBlueprint* const beam = GetBeamBlueprint(resId)) {
      return static_cast<REffectBlueprint*>(beam);
    }

    return static_cast<REffectBlueprint*>(GetTrailBlueprint(resId));
  }

  unsigned int RRuleGameRulesImpl::GetUnitCount() const
  {
    return mUnitBlueprints.size();
  }

  // `RRuleGameRulesImpl::GetEntityCategory` lives in
  // moho/entity/EntityCategoryLookupResolver.cpp with its lookup cache.

  /**
   * VTable slot: 23 Thin virtual wrapper.
   */
  EntityCategorySet RRuleGameRulesImpl::ParseEntityCategory(
    const char* categoryExpression
  ) const
  {
    EntityCategorySet out;
    (void)moho::ParseEntityCategory(mEntityCategoryLookup, &out, categoryExpression);
    return out;
  }

  /**
   * Seeds the session checksum with the rules: the named-footprint table, then every blueprint in ordinal order (its
   * id, then its whole reflected value through `REF_UpdateMD5`), then the unit/projectile/prop/mesh table sizes.
   */
  void RRuleGameRulesImpl::UpdateChecksum(
    void* md5Context,
    void* fileHandle
  )
  {
    auto& context = *static_cast<scfa::MD5Context*>(md5Context);
    auto* const file = static_cast<std::FILE*>(fileHandle);

    if (file) {
      std::fprintf(file, "Known footprints:\n");
    }

    scfa::RRef footprintsRef{};
    footprintsRef = scfa::MakeRRef<moho::SRuleFootprintsBlueprint>(&mFootprints);
    REF_UpdateMD5(context, footprintsRef, file, 1);

    const auto blueprintCount = static_cast<std::uint32_t>(mBlueprintsByOrdinal.size());
    context.Update(&blueprintCount, sizeof(blueprintCount));

    for (RBlueprint* const blueprint : mBlueprintsByOrdinal) {
      const char* const id = blueprint->mBlueprintId.c_str();
      if (file) {
        std::fprintf(file, "%s:\n", id);
      }

      // The fallback feeds the six characters without a terminator.
      if (id != nullptr) {
        context.Update(id, std::strlen(id) + 1u);
      } else {
        context.Update("<NULL>", 6u);
      }

      scfa::RRef blueprintRef{};
      blueprintRef = scfa::MakeRRef<moho::RBlueprint>(blueprint);
      REF_UpdateMD5(context, blueprintRef, file, 1);
    }

    const std::uint32_t unitCount = mUnitBlueprints.size();
    const std::uint32_t projectileCount = mProjectileBlueprints.size();
    const std::uint32_t propCount = mPropBlueprints.size();
    const std::uint32_t meshCount = mMeshBlueprints.size();
    context.Update(&unitCount, sizeof(unitCount));
    context.Update(&projectileCount, sizeof(projectileCount));
    context.Update(&propCount, sizeof(propCount));
    context.Update(&meshCount, sizeof(meshCount));
  }

} // namespace moho

namespace moho
{
  bool sim_BlueprintNameCache = true;
  TConVar<bool> gTConVar_sim_BlueprintNameCache(
    "sim_BlueprintNameCache",
    "Remember which emitter, trail and projectile blueprint each script name resolves to (same blueprints).",
    &sim_BlueprintNameCache
  );

  namespace
  {
    struct BlueprintNameHash
    {
      using is_transparent = void;
      [[nodiscard]] static std::size_t operator()(
        const std::string_view name
      ) noexcept
      {
        return std::hash<std::string_view>{}(name);
      }
    };

    /**
     * Added in our engine implementation (`sim_BlueprintNameCache`): name -> blueprint for one
     * rules object, per thread and per kind. A rules object never removes or replaces a
     * blueprint before it is destroyed (reloads update blueprints in place), and destruction
     * moves `gRulesGeneration`.
     */
    struct BlueprintNameCache
    {
      const RRuleGameRules* mRules = nullptr;
      std::uint64_t mGeneration = ~0ull;
      std::unordered_map<std::string, void*, BlueprintNameHash, std::equal_to<>> mFound;

      template <class TBlueprint, class Lookup>
      [[nodiscard]] TBlueprint* Find(
        RRuleGameRules* const rules,
        const char* const name,
        Lookup&& lookup
      )
      {
        if (!sim_BlueprintNameCache || rules == nullptr || name == nullptr) {
          return lookup();
        }
        const std::uint64_t generation = gRulesGeneration.load(std::memory_order_relaxed);
        if (rules != mRules || generation != mGeneration) {
          mFound.clear();
          mRules = rules;
          mGeneration = generation;
        }
        const std::string_view key(name);
        if (const auto it = mFound.find(key); it != mFound.end()) {
          return static_cast<TBlueprint*>(it->second);
        }
        TBlueprint* const blueprint = lookup();
        if (blueprint != nullptr) {
          mFound.emplace(std::string(key), blueprint);
        }
        return blueprint;
      }
    };

    template <class TBlueprint, class Get>
    [[nodiscard]] TBlueprint* LookupByName(
      RRuleGameRules* const rules,
      const char* const name,
      Get get
    )
    {
      if (rules == nullptr) {
        return nullptr;
      }
      RResId id{};
      scfa::STR_InitFilename(&id.name, name);
      return (rules->*get)(id);
    }
  } // namespace

  REmitterBlueprint* RULE_FindEmitterBlueprintByName(
    RRuleGameRules* const rules,
    const char* const name
  )
  {
    // In the function: outside of one it is made at every thread's start, and its table asks for memory.
    thread_local BlueprintNameCache tNames;
    return tNames.Find<REmitterBlueprint>(rules, name, [&] {
      return LookupByName<REmitterBlueprint>(rules, name, &RRuleGameRules::GetEmitterBlueprint);
    });
  }

  RTrailBlueprint* RULE_FindTrailBlueprintByName(
    RRuleGameRules* const rules,
    const char* const name
  )
  {
    thread_local BlueprintNameCache tNames;
    return tNames.Find<RTrailBlueprint>(rules, name, [&] {
      return LookupByName<RTrailBlueprint>(rules, name, &RRuleGameRules::GetTrailBlueprint);
    });
  }

  RProjectileBlueprint* RULE_FindProjectileBlueprintByName(
    RRuleGameRules* const rules,
    const char* const name
  )
  {
    thread_local BlueprintNameCache tNames;
    return tNames.Find<RProjectileBlueprint>(rules, name, [&] {
      return LookupByName<RProjectileBlueprint>(rules, name, &RRuleGameRules::GetProjectileBlueprint);
    });
  }
} // namespace moho
