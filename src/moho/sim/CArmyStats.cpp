// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// `CArmyStats::DumpStats` asks for its output directory through a `wxDirDialog`
// on the first call; the dialog is the client's
// (moho/app/SnapshotDirectoryDialog.cpp, through sSnapshotDirectoryPrompt), so
// this sim translation unit needs no wx.
#include "platform/X87Precision.h"
#include "platform/Interlocked.h"
#include <bit>

#include "CArmyStats.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <float.h>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "legacy/containers/Vector.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/FileStream.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiBrain.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SConditionTriggerTypes.h"
#include "moho/sim/Sim.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/Reflection.h"

#include "legacy/algorithms/Sort.h"
#include "legacy/thread/Mutex.h"
#include "platform/NanSign.h"
#include "platform/NumberText.h"

namespace
{
  constexpr const char* kOnStatsTriggerScriptName = "OnStatsTrigger";

  [[nodiscard]] float ResolveConditionValue(
    const moho::SCondition& condition
  )
  {
    moho::CArmyStatItem* const item = condition.mItem;
    if (item == nullptr) {
      return 0.0f;
    }

    // A condition counts by category whenever its set is bound to a rules
    // universe, whether or not any category bit is set.
    if (condition.mCat.mUniverse.mRules != nullptr) {
      return item->SumCategory(&condition.mCat);
    }

    switch (item->mType) {
    case moho::EStatType::kFloat:
      return item->GetFloat(false);
    case moho::EStatType::kInt:
      return static_cast<float>(item->GetInt(false));
    case moho::EStatType::kString:
    default: {
      fa::string value;
      item->SetValueCopy(&value);
      return platform::ReadFloat(value.c_str());
    }
    }
  }

  [[nodiscard]] bool EvaluateCondition(
    const moho::SCondition& condition,
    const float value,
    const bool previous
  )
  {
    switch (condition.mOp) {
    case moho::TRIGGER_GreaterThan:
      return value > condition.mVal;
    case moho::TRIGGER_GreaterThanOrEqual:
      return value >= condition.mVal;
    case moho::TRIGGER_LessThan:
      return value < condition.mVal;
    case moho::TRIGGER_LessThanOrEqual:
      return value <= condition.mVal;
    default:
      return previous;
    }
  }

  [[nodiscard]] float IntBitsToFloat(
    const std::int32_t bits
  ) noexcept
  {
    return std::bit_cast<float>(bits);
  }

  [[nodiscard]] std::int32_t FloatToIntBits(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::int32_t>(value);
  }

  [[nodiscard]] moho::CArmyStatItem* FindArmyChildByName(
    moho::CArmyStatItem* parent,
    const fa::string& token
  )
  {
    if (parent == nullptr) {
      return nullptr;
    }

    return static_cast<moho::CArmyStatItem*>(parent->FindDirectChildByName(token));
  }

  void AppendMsvcString(
    std::string& out,
    const fa::string& text
  )
  {
    out.append(text.c_str(), text.size());
  }

  [[nodiscard]] const moho::EntityCategorySet* ResolveStatsCategory(
    const moho::RRuleGameRules* const rules,
    const char* const categoryName
  )
  {
    return rules->GetEntityCategory(categoryName);
  }

  [[nodiscard]] float SumStatCategory(
    const moho::CArmyStatItem* const item,
    const moho::EntityCategorySet* const category
  )
  {
    return item->SumCategory(category);
  }

  [[nodiscard]] int SumStatCategoryInt(
    const moho::CArmyStatItem* const item,
    const moho::EntityCategorySet* const category
  )
  {
    return static_cast<int>(SumStatCategory(item, category));
  }

  /**
   * Added in our engine implementation: the map is keyed on blueprint pointers, so it walks in heap-address order,
   * which is not the same on Linux and Windows (or between allocators).
   *
   * GUARDED(sim-parity): a map with pointers as keys is walked in an order that no address decides.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/order/containers-and-sorting.md#pointers-as-keys-of-a-map
   * - **Differs:** each system's memory gives other addresses.
   * - **Right:** the order of the blueprints' numbers.
   * - **Use:** a copy sorted by the number, as here.
   * - **Never:** a walk over a std::map or fa::set of pointers whose order can be seen.
   * - **Test:** ArmyStats.ASumDoesNotDependOnAddresses
   */
  [[nodiscard]] fa::vector<std::pair<const moho::RUnitBlueprint*, float>> BlueprintStatsInOrdinalOrder(
    const moho::ArmyBlueprintStatTree& tree
  )
  {
    fa::vector<std::pair<const moho::RUnitBlueprint*, float>> entries;
    entries.reserve(tree.size());
    for (const auto& entry : tree) {
      if (entry.first != nullptr) {
        entries.push_back(std::pair<const moho::RUnitBlueprint*, float>(entry.first, entry.second));
      }
    }
    fa::sort(entries.data(), entries.data() + entries.size(), [](const auto& lhs, const auto& rhs) {
      return lhs.first->mBlueprintOrdinal < rhs.first->mBlueprintOrdinal;
    });
    return entries;
  }

  void CollectBlueprintStatKeys(
    std::map<std::int32_t, const moho::RUnitBlueprint*>& outKeys,
    const moho::CArmyStatItem* const item
  )
  {
    for (const auto& entry : item->mBlueprintStats) {
      if (entry.first != nullptr) {
        outKeys.emplace(entry.first->mBlueprintOrdinal, entry.first);
      }
    }
  }

  void AppendCategoryStatsXml(
    std::string& outXml,
    const char* const indent,
    const moho::RRuleGameRules* const rules,
    const char* const categoryName,
    const moho::CArmyStatItem* const unitsActive,
    const moho::CArmyStatItem* const enemiesKilled
  )
  {
    const moho::EntityCategorySet* const category = ResolveStatsCategory(rules, categoryName);
    AppendMsvcString(
      outXml,
      scfa::STR_Printf(
        "%s      <Category type=\"%s\" built=\"%d\" killed=\"%d\"/>\n",
        indent,
        categoryName,
        SumStatCategoryInt(unitsActive, category),
        SumStatCategoryInt(enemiesKilled, category)
      )
    );
  }

  [[nodiscard]] float ReadRequiredFloatStat(
    moho::CArmyStats& stats,
    const char* const statPath
  )
  {
    return stats.GetStat(statPath)->GetFloat(false);
  }

  /**
   * Scoped owner for one stack-local blueprint-stat map.
   */
  class ScopedBlueprintStatTree
  {
  public:
    ScopedBlueprintStatTree() = default;
    ScopedBlueprintStatTree(const ScopedBlueprintStatTree&) = delete;
    ScopedBlueprintStatTree& operator=(const ScopedBlueprintStatTree&) = delete;

    ~ScopedBlueprintStatTree() = default;

    [[nodiscard]] moho::ArmyBlueprintStatTree* Lane() noexcept
    {
      return &mTree;
    }

  private:
    moho::ArmyBlueprintStatTree mTree{};
  };

  /**
   * Directory the snapshot files are written to (`desktop_path`) and
   * the per-process snapshot counter.
   */
  fa::string gSnapshotDirectory;
  std::int32_t gSnapshotIndex = 0;

  /**
   * Walks one blueprint-stat map in key order and emits `id(description): value` to the engine log and
   * `id(description), value` to the snapshot file.
   */
  void DumpBlueprintStatLanes(
    scfa::TextWriter& writer,
    const moho::ArmyBlueprintStatTree& tree,
    const char* const logFormat
  )
  {
    for (const auto& entry : tree) {
      const moho::RUnitBlueprint* const blueprint = entry.first;
      const int value = static_cast<int>(entry.second);
      scfa::Logf(logFormat, blueprint->mBlueprintId.c_str(), blueprint->mDescription.c_str(), value);
      writer.Printf("%s(%s), %d\n", blueprint->mBlueprintId.c_str(), blueprint->mDescription.c_str(), value);
    }
  }

  /**
   * Resolves each name in the NUL-terminated `categoryNames` table to its entity-category set through
   * `RRuleGameRules::GetEntityCategory` (vtable slot 22) and logs the sum of `item`'s blueprint lanes.
   */
  void DumpCategorySums(
    scfa::TextWriter& writer,
    const moho::RRuleGameRules* const rules,
    const moho::CArmyStatItem* const item,
    const char* const* const categoryNames,
    const char* const logFormat
  )
  {
    for (const char* const* cursor = categoryNames; *cursor != nullptr; ++cursor) {
      const char* const categoryName = *cursor;
      const moho::EntityCategorySet* const category = ResolveStatsCategory(rules, categoryName);
      const int sum = SumStatCategoryInt(item, category);
      scfa::Logf(logFormat, categoryName, sum);
      writer.Printf("%s, %d\n", categoryName, sum);
    }
  }

  scfa::RType* gArmyStatsBaseType = nullptr;
  scfa::RType* gArmyNameIndexType = nullptr;
  scfa::RType* gArmyTriggerListType = nullptr;
} // namespace

namespace moho
{
  scfa::RType* Stats<CArmyStatItem>::sType = nullptr;
  scfa::RType* CArmyStatItem::sType = nullptr;
  scfa::RType* CArmyStatItem::sPointerType = nullptr;
  scfa::RType* CArmyStats::sType = nullptr;

  scfa::RType* CArmyStatItem::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CArmyStatItem));
    }
    return sType;
  }

  scfa::RType* CArmyStats::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CArmyStats));
    }
    return sType;
  }

  namespace
  {
    /**
     * Constructs the `RPointerType<CArmyStatItem>` descriptor once and
     * preregisters it under the `CArmyStatItem*` type-info key.
     */
    scfa::RType* PreregisterCArmyStatItemPointerType()
    {
      static scfa::RPointerType<moho::CArmyStatItem> sDescriptor;
      scfa::PreRegisterRType(typeid(moho::CArmyStatItem*), &sDescriptor);
      return &sDescriptor;
    }
  } // namespace

  /**
   * On first call, constructs and pre-registers the static `RPointerType<CArmyStatItem>` descriptor. After that, lazily
   * caches the `LookupRType(typeid(CArmyStatItem*))` result in `sPointerType` and returns it.
   */
  scfa::RType* CArmyStatItem::GetPointerType()
  {
    static const bool sOnceInit = (PreregisterCArmyStatItemPointerType(), true);
    (void)sOnceInit;

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::LookupRType(typeid(CArmyStatItem*));
      sPointerType = cached;
    }

    return cached;
  }

  CArmyStatItem::CArmyStatItem(
    const char* name
  )
    : StatItem(name)
    , mBlueprintStats{}
  {
    // `fa::map`'s own constructor builds the head sentinel and zeroes the size.
  }

  CArmyStatItem::~CArmyStatItem()
  {
    DestroyBlueprintTree();
  }

  void CArmyStatItem::DestroyBlueprintTree()
  {
    mBlueprintStats.clear();
  }

  void CArmyStatItem::ToLua(
    LuaPlus::LuaState* state,
    LuaPlus::LuaObject* outObject
  )
  {
    StatItem::ToLua(state, outObject);
    if (mBlueprintStats.empty()) {
      return;
    }

    LuaPlus::LuaObject blueprints;
    blueprints.AssignNewTable(state, 0, 0);

    // Added in our engine implementation: in ordinal order, not address order
    // (BlueprintStatsInOrdinalOrder): the insertion order decides where colliding keys land,
    // and so the table's pairs() order.
    for (const auto& entry : BlueprintStatsInOrdinalOrder(mBlueprintStats)) {
      const RUnitBlueprint* const blueprint = entry.first;
      const std::string value = platform::NumberText("%.2f", entry.second);
      blueprints.SetString(blueprint->mBlueprintId.c_str(), value.c_str());
    }

    outObject->SetObject("Blueprints", &blueprints);
  }

  float CArmyStatItem::SumCategory(
    const EntityCategorySet* const categorySet
  ) const
  {
    if (categorySet == nullptr || categorySet->mUniverse.mRules == nullptr) {
      return 0.0f;
    }

    // Added in our engine implementation: summed in ordinal order, not address order
    // (BlueprintStatsInOrdinalOrder): the damage lanes have fractions, so the order changes the
    // rounding of the float sum.
    float total = 0.0f;
    for (const auto& entry : BlueprintStatsInOrdinalOrder(mBlueprintStats)) {
      const RUnitBlueprint* const blueprint = entry.first;
      if (categorySet->mBits.Contains(static_cast<unsigned int>(blueprint->mBlueprintOrdinal))) {
        total += entry.second;
      }
    }

    return total;
  }

  /**
   * Resolves one per-blueprint float lane in `mBlueprintStats`, inserting a zero-initialized node when missing, and
   * returns a writable pointer to that lane.
   */
  float* CArmyStatItem::FindOrCreateBlueprintStatValue(
    const RUnitBlueprint* const blueprint
  )
  {
    return &mBlueprintStats[blueprint];
  }

  /**
   * Copy-constructs `mBlueprintStats` into `destination` and returns it, giving the caller a private
   * snapshot of this item's per-blueprint float lanes.
   */
  ArmyBlueprintStatTree* CArmyStatItem::CopyBlueprintStatsInto(
    ArmyBlueprintStatTree* const destination
  ) const
  {
    *destination = mBlueprintStats;
    return destination;
  }

  Stats<CArmyStatItem>::Stats()
    : mItem(new CArmyStatItem("Root"))
  {}

  Stats<CArmyStatItem>::~Stats() = default;

  CArmyStatItem* Stats<CArmyStatItem>::WalkTokenPath(
    CArmyStatItem* root,
    const fa::vector<fa::string>& tokens,
    const bool allowCreate,
    bool* const didCreate
  )
  {
    if (didCreate != nullptr) {
      *didCreate = false;
    }
    if (root == nullptr) {
      return nullptr;
    }

    const std::size_t tokenCount = tokens.size();
    if (tokenCount == 0u) {
      return root;
    }

    CArmyStatItem* current = root;
    std::size_t index = 0u;
    for (; index < tokenCount; ++index) {
      CArmyStatItem* const found = FindArmyChildByName(current, tokens[index]);
      if (found == nullptr) {
        break;
      }
      current = found;
    }

    if (index == tokenCount) {
      return current;
    }
    if (!allowCreate) {
      return nullptr;
    }

    if (didCreate != nullptr) {
      *didCreate = true;
    }

    CArmyStatItem* parent = current;
    CArmyStatItem* lastCreated = nullptr;
    for (; index < tokenCount; ++index) {
      auto* const child = new CArmyStatItem(tokens[index].c_str());
      parent->AttachChild(child);
      parent = child;
      lastCreated = child;
    }
    return lastCreated;
  }

  CArmyStatItem* Stats<CArmyStatItem>::TraverseTables(
    const scfa::StrArg statPath,
    const bool allowCreate
  )
  {
    fa::mutex::scoped_lock lock(mLock);

    fa::vector<fa::string> tokens;
    scfa::STR_GetTokens(statPath, "_", tokens);

    bool didCreate = false;
    CArmyStatItem* const item = WalkTokenPath(mItem.get(), tokens, allowCreate, &didCreate);
    if (didCreate && item != nullptr) {
      item->SynchronizeAsInt();
    }
    return item;
  }

  /**
   * Create-enabled wrapper lane over token traversal used by legacy
   * CArmyStats helper callsites.
   */
  CArmyStatItem* Stats<CArmyStatItem>::TraverseTablesCreate(
    const scfa::StrArg statPath
  )
  {
    return TraverseTables(statPath, true);
  }

  CArmyStatItem* Stats<CArmyStatItem>::GetStringItem(
    const scfa::StrArg statPath
  )
  {
    fa::mutex::scoped_lock lock(mLock);

    fa::vector<fa::string> tokens;
    scfa::STR_GetTokens(statPath, "_", tokens);

    bool didCreate = false;
    CArmyStatItem* const item = WalkTokenPath(mItem.get(), tokens, true, &didCreate);
    if (didCreate && item != nullptr) {
      fa::mutex::scoped_lock itemLock(item->mLock);
      item->mType = EStatType::kString;
    }
    return item;
  }

  void Stats<CArmyStatItem>::Delete(
    const char* statPath
  )
  {
    fa::mutex::scoped_lock lock(mLock);
    CArmyStatItem* const item = TraverseTables(statPath, false);
    if (item == mItem.get()) {
      throw std::runtime_error("Do not be doing that, boss.");
    }
    if (item != nullptr) {
      delete item;
    }
  }

  CArmyStats::CArmyStats(
    CAiBrain* ownerArmy
  )
    : mOwnerArmy(ownerArmy)
    , mNameIndex{}
    , mTriggers{}
  {
    // Both members build their own header sentinel and zero their own size.
  }

  /**
   * Explicitly tears down the trigger list, then returns.
   */
  CArmyStats::~CArmyStats()
  {
    // Added in our engine implementation: the economy's stat cache
    // (`sim_FastEconStats`) must not outlive the items it points into.
    ForgetCachedEconomyStats(*this);
    // `~list` and `~rb_tree` run on the two members.
  }

  void CArmyStats::Delete(
    const char* statPath
  )
  {
    for (auto it = mNameIndex.begin(); it != mNameIndex.end();) {
      if (std::strstr(it->first.c_str(), statPath) != nullptr) {
        it = mNameIndex.erase(it);
      } else {
        ++it;
      }
    }

    Stats<CArmyStatItem>::Delete(statPath);
  }

  /**
   * Loads base stats storage, by-name item index and the trigger list
   * from archive using cached reflection RTTI.
   */
  void CArmyStats::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Read(
      scfa::CachedLookup<Stats<CArmyStatItem>>(gArmyStatsBaseType), static_cast<Stats<CArmyStatItem>*>(this), owner
    );
    archive->Read(scfa::CachedLookup<ArmyNameIndexTree>(gArmyNameIndexType), &mNameIndex, owner);
    archive->Read(scfa::CachedLookup<ArmyTriggerList>(gArmyTriggerListType), &mTriggers, owner);
  }

  /**
   * Writes base stats storage, by-name item index and the trigger list
   * to archive using cached reflection RTTI.
   */
  void CArmyStats::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Write(
      scfa::CachedLookup<Stats<CArmyStatItem>>(gArmyStatsBaseType),
      static_cast<const Stats<CArmyStatItem>*>(this),
      owner
    );
    archive->Write(scfa::CachedLookup<ArmyNameIndexTree>(gArmyNameIndexType), &mNameIndex, owner);
    archive->Write(scfa::CachedLookup<ArmyTriggerList>(gArmyTriggerListType), &mTriggers, owner);
  }

  CArmyStatItem* CArmyStats::GetStat(
    const char* statPath
  )
  {
    const fa::string key(statPath);
    if (const auto found = mNameIndex.find(key); found != mNameIndex.end()) {
      return found->second;
    }

    CArmyStatItem* const item = TraverseTables(statPath, false);
    if (item == nullptr) {
      return nullptr;
    }

    (void)item->Release(0);
    mNameIndex[key] = item;
    return item;
  }

  CArmyStatItem* CArmyStats::GetItem(
    const char* const statPath
  )
  {
    const fa::string key(statPath);
    if (const auto found = mNameIndex.find(key); found != mNameIndex.end()) {
      return found->second;
    }

    CArmyStatItem* const item = TraverseTables(statPath, true);
    (void)item->Release(0);
    mNameIndex[key] = item;
    return item;
  }

  fa::string CArmyStats::ArmyXmlStatsNode(
    const fa::string& indent
  )
  {
    CAiBrain* const brain = mOwnerArmy;
    CArmyImpl* const army = brain->mArmy;
    RRuleGameRules* const rules = brain->mSim->mRules;

    const char* const indentText = indent.c_str();
    std::string xml;
    AppendMsvcString(
      xml,
      scfa::STR_Printf(
        "%s<Army index=\"%d\" name=\"%s\">\n",
        indentText,
        army->mConstDat.mArmyIndex,
        army->mConstDat.mPlayerName.c_str()
      )
    );

    CArmyStatItem* const unitsActive = GetItem("Units_Active");
    CArmyStatItem* const unitsLost = GetItem("Units_Killed");
    CArmyStatItem* const enemiesKilled = GetItem("Enemies_Killed");
    CArmyStatItem* const damageDealt = GetItem("Units_TotalDamageDealt");
    CArmyStatItem* const damageReceived = GetItem("Units_TotalDamageReceive");

    std::map<std::int32_t, const RUnitBlueprint*> blueprintKeys; // by their numbers, see BlueprintStatsInOrdinalOrder
    CollectBlueprintStatKeys(blueprintKeys, unitsActive);
    CollectBlueprintStatKeys(blueprintKeys, enemiesKilled);

    AppendMsvcString(xml, scfa::STR_Printf("%s    <UnitStats>\n", indentText));
    for (const RUnitBlueprint* const blueprint : std::views::values(blueprintKeys)) {
      const RUnitBlueprint* const unitBlueprint = blueprint;
      const EntityCategorySet* const unitCategory = ResolveStatsCategory(rules, blueprint->mBlueprintId.c_str());

      AppendMsvcString(
        xml,
        scfa::STR_Printf(
          "%s      <Unit id=\"%s\" type=\"%s\" built=\"%d\" lost=\"%d\" killed=\"%d\" damagedealt=\"%.2f\" "
          "damagereceived=\"%.2f\" masscost=\"%.2f\" energycost=\"%.2f\" buildtime=\"%.2f\"/>\n",
          indentText,
          blueprint->mBlueprintId.c_str(),
          blueprint->mDescription.c_str(),
          SumStatCategoryInt(unitsActive, unitCategory),
          SumStatCategoryInt(unitsLost, unitCategory),
          SumStatCategoryInt(enemiesKilled, unitCategory),
          SumStatCategory(damageDealt, unitCategory),
          SumStatCategory(damageReceived, unitCategory),
          unitBlueprint->Economy.BuildCostMass,
          unitBlueprint->Economy.BuildCostEnergy,
          unitBlueprint->Economy.BuildTime
        )
      );
    }
    AppendMsvcString(xml, scfa::STR_Printf("%s    </UnitStats>\n", indentText));

    AppendMsvcString(xml, scfa::STR_Printf("%s    <SummaryStats>\n", indentText));
    constexpr const char* kSummaryCategories[] = {
      "AIR",
      "LAND",
      "NAVAL",
      "ENGINEER",
      "ARTILLERY",
      "ANTIAIR",
      "TRANSPORTATION",
      "STRUCTURE",
      "FACTORY",
      "ENERGYPRODUCTION",
      "MASSPRODUCTION",
      "DEFENSE",
      "TECH1",
      "TECH2",
      "TECH3",
    };
    for (const char* const categoryName : kSummaryCategories) {
      AppendCategoryStatsXml(xml, indentText, rules, categoryName, unitsActive, enemiesKilled);
    }
    AppendMsvcString(xml, scfa::STR_Printf("%s    </SummaryStats>\n", indentText));

    AppendMsvcString(xml, scfa::STR_Printf("%s    <EconomyStats>\n", indentText));
    AppendMsvcString(
      xml,
      scfa::STR_Printf(
        "%s      <Energy produced=\"%.2f\" consumed=\"%.2f\" storage=\"%.2f\"/>\n",
        indentText,
        ReadRequiredFloatStat(*this, "Economy_TotalProduced_Energy"),
        ReadRequiredFloatStat(*this, "Economy_TotalConsumed_Energy"),
        ReadRequiredFloatStat(*this, "Economy_MaxStorage_Energy")
      )
    );
    AppendMsvcString(
      xml,
      scfa::STR_Printf(
        "%s      <Mass produced=\"%.2f\" consumed=\"%.2f\" storage=\"%.2f\"/>\n",
        indentText,
        ReadRequiredFloatStat(*this, "Economy_TotalProduced_Mass"),
        ReadRequiredFloatStat(*this, "Economy_TotalConsumed_Mass"),
        ReadRequiredFloatStat(*this, "Economy_MaxStorage_Mass")
      )
    );
    AppendMsvcString(xml, scfa::STR_Printf("%s    </EconomyStats>\n", indentText));
    AppendMsvcString(xml, scfa::STR_Printf("%s</Army>\n", indentText));

    fa::string result;
    result.assign_owned(std::string_view(xml.data(), xml.size()));
    return result;
  }

  /**
   * Resolves one army-stat item by path from the name-index cache and creates
   * and caches the lane when missing.
   */
  CArmyStatItem* ResolveArmyStatItemCachedCreate(
    CArmyStats* const armyStats,
    const char* const statPath
  )
  {
    const fa::string key(statPath);
    if (const auto found = armyStats->mNameIndex.find(key); found != armyStats->mNameIndex.end()) {
      return found->second;
    }

    CArmyStatItem* const item = armyStats->TraverseTablesCreate(statPath);
    (void)item->Release(0);
    armyStats->mNameIndex[key] = item;
    return item;
  }

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4), declared
   * in CArmyStats.h.
   */
  SnapshotDirectoryPrompt sSnapshotDirectoryPrompt = nullptr;

  /**
   * Writes one army snapshot to `<snapshotDir>/SnapShot<N>.txt` and mirrors it to the engine log.
   */
  void CArmyStats::DumpStats()
  {
    // Both tables are materialized on the frame per call and are NUL-terminated
    // - the terminator is what ends each loop.
    const char* const categoryNames[] = {
      "AIR",
      "LAND",
      "NAVAL",
      "ENGINEER",
      "ARTILLERY",
      "ANTIAIR",
      "RADARSHIELDTRANSPORTATION",
      "STRUCTURE",
      "FACTORY",
      "AIRSTAGINGPLATFORM",
      "NUKE",
      "ANTIMISSILEENERGYPRODUCTION",
      "MASSPRODUCTION",
      "DEFENSE",
      "TECH1",
      "TECH2",
      "TECH3",
      nullptr,
    };
    const char* const economyStatPaths[] = {
      "Economy_TotalProduced_Energy",
      "Economy_TotalConsumed_Energy",
      "Economy_Income_Energy",
      "Economy_Output_Energy",
      "Economy_Stored_Energy",
      "Economy_Reclaimed_Energy",
      "Economy_MaxStorage_Energy",
      "Economy_PeakStorage_Energy",
      "Economy_TotalProduced_Mass",
      "Economy_TotalConsumed_Mass",
      "Economy_Income_Mass",
      "Economy_Output_Mass",
      "Economy_Stored_Mass",
      "Economy_Reclaimed_Mass",
      "Economy_MaxStorage_Mass",
      "Economy_PeakStorage_Mass",
      nullptr,
    };

    bool writeFile = true;
    if (gSnapshotDirectory.size() == 0u) {
      gSnapshotDirectory.assign(scfa::STR_Printf("%s/Desktop", std::getenv("USERPROFILE")), 0, fa::string::npos);

      // Added in our engine implementation (dedicated-server plan WPL.4): the
      // wxDirDialog is the client's (moho/app/SnapshotDirectoryDialog.cpp); a
      // headless build keeps the default.
      writeFile = sSnapshotDirectoryPrompt == nullptr || sSnapshotDirectoryPrompt(gSnapshotDirectory);

      platform::SetX87PrecisionControl(_PC_24);
      if (!writeFile) {
        // Asked again next time. The dump below still runs (its stat reads create the items it
        // names, in every player's sim alike); only the file is left out.
        gSnapshotDirectory.clear();
        scfa::Logf("Army snapshot file not written: no folder chosen.");
      }
    }

    CAiBrain* const brain = mOwnerArmy;
    CArmyImpl* const army = brain->mArmy;
    RRuleGameRules* const rules = brain->mSim->mRules;

    // A cancelled folder prompt sends the text to a buffer that is dropped.
    std::optional<scfa::FileStream> snapshotFile;
    scfa::MemBufferStream droppedText(4096u);
    scfa::Stream* snapshotStream = &droppedText;
    if (writeFile) {
      const std::int32_t snapshotIndex = gSnapshotIndex++;
      const fa::string snapshotPath = scfa::STR_Printf("%s/SnapShot%d.txt", gSnapshotDirectory.c_str(), snapshotIndex);
      snapshotStream = &snapshotFile.emplace(snapshotPath.c_str(), scfa::Stream::ModeSend, 0u, 4096);
    }
    scfa::TextWriter writer(snapshotStream, 2);

    scfa::Logf("********** WRITING ARMY BUILD SUMMARY FOR ARMY (%d) **********", army->mConstDat.mArmyIndex);

    CArmyStatItem* const unitsActive = GetItem("Units_Active");
    CArmyStatItem* const unitsProduced = GetItem("Units_History");
    CArmyStatItem* const unitsKilled = GetItem("Units_Killed");

    scfa::Logf(
      " Units Built/Active/Destroyed: %i/%i/%i",
      unitsProduced->GetInt(false),
      unitsActive->GetInt(false),
      unitsKilled->GetInt(false)
    );
    writer.Printf("Units Active, %d\n", unitsActive->GetInt(false));
    writer.Printf("Units Produced, %d\n", unitsProduced->GetInt(false));
    writer.Printf("Units Killed, %d\n\n", unitsKilled->GetInt(false));

    // Declared after the stream so the frame unwinds tree-then-stream.
    ScopedBlueprintStatTree blueprintSnapshot;
    (void)unitsProduced->CopyBlueprintStatsInto(blueprintSnapshot.Lane());

    DumpBlueprintStatLanes(writer, *blueprintSnapshot.Lane(), "%s(%s): %d");
    writer.WriteNewline();
    DumpCategorySums(writer, rules, unitsProduced, categoryNames, "%s: %d");
    writer.WriteNewline();

    scfa::Logf("********** WRITING ECONOMY STATS FOR ARMY (%d) **********", army->mConstDat.mArmyIndex);
    for (const char* const* cursor = economyStatPaths; *cursor != nullptr; ++cursor) {
      const char* const statPath = *cursor;
      const float value = ReadRequiredFloatStat(*this, statPath);
      scfa::Logf("%s: %.2f", statPath, value);
      writer.Printf("%s, %.2f\n", statPath, value);
    }
    writer.WriteNewline();

    scfa::Logf("********** WRITING ENEMY KILLED SUMMARY FOR ARMY (%d) **********", army->mConstDat.mArmyIndex);
    CArmyStatItem* const enemiesKilled = GetItem("Enemies_Killed");
    scfa::Logf(" Enemies Downed: %i", enemiesKilled->GetInt(false));
    writer.Printf("Enemies Killed, %d\n\n", enemiesKilled->GetInt(false));

    {
      ScopedBlueprintStatTree enemyKilledSnapshot;
      (void)enemiesKilled->CopyBlueprintStatsInto(enemyKilledSnapshot.Lane());
      *blueprintSnapshot.Lane() = *enemyKilledSnapshot.Lane();
    }

    DumpBlueprintStatLanes(writer, *blueprintSnapshot.Lane(), " %s(%s): %d");
    writer.WriteNewline();
    DumpCategorySums(writer, rules, enemiesKilled, categoryNames, "%s : %d");

    scfa::Logf("***************************************************************");
    snapshotStream->VirtClose(scfa::Stream::ModeBoth);
  }

  /**
   * Resolves one army-stat item by path, resolves one per-blueprint float lane
   * in that item, applies `delta`, and returns the updated lane pointer.
   */
  float* CArmyStats::AddBlueprintStatDelta(
    const char* const statPath,
    const RUnitBlueprint* const blueprint,
    const float delta
  )
  {
    CArmyStatItem* const statItem = ResolveArmyStatItemCachedCreate(this, statPath);
    float* const lane = statItem->FindOrCreateBlueprintStatValue(blueprint);
    *lane += delta;
    return lane;
  }

  std::int32_t CArmyStats::UpdateUnitStat(
    const char* const statPath,
    const std::int32_t* const delta
  )
  {
    CArmyStatItem* const item = GetItem(statPath);
    item->SynchronizeAsInt();
    return platform::AtomicAdd(&item->mPrimaryValueBits, *delta);
  }

  /**
   * Sets one float stat counter to `max(current, *candidate)` using an
   * atomic compare-exchange loop over the bitwise float lane.
   */
  void CArmyStats::SetUnitStatGreaterFloat(
    const char* const statPath,
    const float* const candidate
  )
  {
    if (candidate == nullptr) {
      return;
    }
    CArmyStatItem* const item = ResolveArmyStatItemCachedCreate(this, statPath);
    SetUnitStatGreaterFloat(item, *candidate);
  }

  void CArmyStats::SetUnitStatGreaterFloat(
    CArmyStatItem* const item,
    const float candidateValue
  )
  {
    if (item == nullptr) {
      return;
    }
    volatile std::int32_t* const counter = &item->mPrimaryValueBits;

    const std::int32_t currentBits = platform::AtomicLoad(counter);
    const float currentValue = IntBitsToFloat(currentBits);
    const float targetValue = (currentValue > candidateValue) ? currentValue : candidateValue;
    if (targetValue == currentValue) {
      return;
    }

    item->SynchronizeAsFloat();
    const std::int32_t targetBits = FloatToIntBits(targetValue);
    for (;;) {
      const std::int32_t observed = platform::AtomicLoad(counter);
      const std::int32_t previous = platform::AtomicCompareExchange(counter, targetBits, observed);
      if (previous == observed) {
        return;
      }
    }
  }

  std::shared_ptr<STrigger>* CArmyStats::GetTrigger(
    std::shared_ptr<STrigger>* outTrigger,
    const char* triggerName
  )
  {
    for (const std::shared_ptr<STrigger>& trigger : mTriggers) {
      if (_stricmp(trigger->mName.c_str(), triggerName) == 0) {
        *outTrigger = trigger;
        return outTrigger;
      }
    }

    outTrigger->reset();
    return outTrigger;
  }

  void CArmyStats::SetArmyStatsTrigger(
    const EntityCategorySet* const categorySet,
    CArmyStats* const armyStats,
    const char* const triggerName,
    const char* const statPath,
    const ETriggerOperator triggerOperator,
    const float triggerValue
  )
  {
    std::shared_ptr<STrigger> trigger;
    armyStats->GetTrigger(&trigger, triggerName);
    if (!trigger) {
      scfa::Warnf("Trigger %s is not defined.", triggerName);
      return;
    }

    CArmyStatItem* const statItem = armyStats->GetStat(statPath);
    if (statItem == nullptr) {
      scfa::Warnf("ArmyStatItem %s is not defined.", statPath);
      return;
    }

    SCondition condition{};
    condition.mItem = statItem;
    condition.mCat = *categorySet;
    condition.mVal = triggerValue;
    condition.mOp = triggerOperator;

    // `fastvector<SCondition>::push_back` and its grow arm `insert_range`.
    trigger->mConditions.push_back(condition);
  }

  void CArmyStats::EnsureTriggerExists(
    const char* const triggerName
  )
  {
    std::shared_ptr<STrigger> trigger;
    GetTrigger(&trigger, triggerName);
    if (trigger) {
      return;
    }

    std::shared_ptr<STrigger> created;
    created.reset(new STrigger());
    created->mName = triggerName ? triggerName : "";

    mTriggers.push_back(created);
  }

  void CArmyStats::RemoveArmyStatsTrigger(
    const char* const triggerName
  )
  {
    for (ArmyTriggerList::iterator it = mTriggers.begin(); it != mTriggers.end(); ++it) {
      if (*it && _stricmp((*it)->mName.c_str(), triggerName) == 0) {
        (void)mTriggers.erase(it);
        return;
      }
    }
  }

  /**
   * Evaluates every trigger's conditions. A trigger whose conditions all pass is moved out of `mTriggers` into a local
   * fired list (it fires once).
   */
  void CArmyStats::Update()
  {
    ArmyTriggerList fired;
    for (ArmyTriggerList::iterator it = mTriggers.begin(); it != mTriggers.end();) {
      const std::shared_ptr<STrigger> trigger = *it;
      const auto& conditions = trigger->mConditions;
      if (conditions.Empty()) {
        ++it;
        continue;
      }

      bool passed = false;
      for (const SCondition& condition : conditions) {
        passed = EvaluateCondition(condition, ResolveConditionValue(condition), passed);
        if (!passed) {
          break;
        }
      }

      if (passed) {
        fired.push_back(trigger);
        it = mTriggers.erase(it);
      } else {
        ++it;
      }
    }

    for (const std::shared_ptr<STrigger>& trigger : fired) {
      (void)mOwnerArmy->RunScript(kOnStatsTriggerScriptName, trigger->mName.c_str());
    }
  }

  CArmyStatItem* CArmyStats::GetStringItemCached(
    const scfa::StrArg statPath
  )
  {
    const fa::string key(statPath ? statPath : "");
    if (const auto found = mNameIndex.find(key); found != mNameIndex.end()) {
      return found->second;
    }

    CArmyStatItem* const item = GetStringItem(key.c_str());
    if (item != nullptr) {
      (void)item->Release(0);
    }
    mNameIndex[key] = item;
    return item;
  }

  void CArmyStats::SetStringValueByPath(
    const scfa::StrArg statPath,
    const fa::string& value
  )
  {
    CArmyStatItem* const item = GetStringItemCached(statPath);
    if (item == nullptr) {
      return;
    }

    {
      fa::mutex::scoped_lock itemLock(item->mLock);
      item->mType = EStatType::kString;
    }
    item->SetValue(value);
  }

  /*
   * Per-T canonical-template-helper binding for the engine-instantiated
   * `boost::shared_ptr<moho::STrigger>` raw-pointer constructor. Internally
   * `out.reset(raw)` constructs a fresh `shared_ptr<STrigger>` from the raw
   * pointer (allocating the `sp_counted_impl_p<STrigger>` reference-count block
   * with use_count=1 / weak_count=1, setting the vtable, and binding the owned
   * pointer) then swaps it into `out`.
   *
   * The caller calls `created.reset(new STrigger())`.
   */
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  PreregisterCArmyStatItemPointerType_5a41c5,
  moho::PreregisterCArmyStatItemPointerType
)

namespace moho
{
  void CArmyStats::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    CAiBrain* brain = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&brain, &owner);
    result.SetUnowned(scfa::MakeRRef(new CArmyStats(brain)), 0u);
  }

  void CArmyStats::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    archive.WritePointer(mOwnerArmy, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    result.SetUnowned(0u);
  }

  struct CArmyStatsConstruct : scfa::SerConstructHelper<CArmyStats>
  {};

  struct CArmyStatsSaveConstruct : scfa::SerSaveConstructHelper<CArmyStats>
  {};
} // namespace moho

namespace
{
  moho::CArmyStatsConstruct gCArmyStatsConstruct;

  moho::CArmyStatsSaveConstruct gCArmyStatsSaveConstruct;
} // namespace

namespace moho
{
  struct CArmyStatsSerializer : scfa::SerSaveLoadHelper<CArmyStats>
  {};
} // namespace moho

namespace
{
  moho::CArmyStatsSerializer gCArmyStatsSerializer;
} // namespace
