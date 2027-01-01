// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/containers/Vector.h"
#include "platform/Interlocked.h"
#include "EntityDb.h"

#include <algorithm>
#include <cstdlib>
#include <list>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <stdexcept>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/RListType.h"
#include "scfa/core/reflection/Reflection.h"
#include "Entity.h"
#include "moho/entity/EntityId.h"
#include "moho/console/CConCommand.h"
#include "moho/containers/BVIntSet.h"
#include "moho/entity/Prop.h"
#include "moho/command/SSTITarget.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/IdPool.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  struct CEntityDbBoundedPropQueueNode
  {
    std::int32_t mPriority;    // SPropPriorityInfo::mPriority
    std::int32_t mBoundedTick; // SPropPriorityInfo::mBoundedTick
    moho::WeakPtr<Prop> mOwnerLink;
    std::int32_t mHandleId;

    CEntityDbBoundedPropQueueNode() noexcept = default;

    CEntityDbBoundedPropQueueNode(const CEntityDbBoundedPropQueueNode&) noexcept = default;

    ~CEntityDbBoundedPropQueueNode() noexcept = default;

    CEntityDbBoundedPropQueueNode& operator=(const CEntityDbBoundedPropQueueNode&) noexcept = default;

    /**
     * Builds one bounded-prop queue node value from its four logical fields.
     */
    CEntityDbBoundedPropQueueNode(
      const std::int32_t priority,
      const std::int32_t boundedTick,
      const moho::WeakPtr<Prop>& ownerLink,
      const std::int32_t handleId
    ) noexcept
      : mPriority(priority)
      , mBoundedTick(boundedTick)
      , mOwnerLink(ownerLink)
      , mHandleId(handleId)
    {}

    /**
     * Binary min-heap comparator: lexicographic on `(mPriority, mBoundedTick)`.
     */
    [[nodiscard]] static bool IsLowerPriority(
      const CEntityDbBoundedPropQueueNode& lhs,
      const CEntityDbBoundedPropQueueNode& rhs
    ) noexcept
    {
      if (lhs.mPriority != rhs.mPriority) {
        return lhs.mPriority < rhs.mPriority;
      }
      return lhs.mBoundedTick < rhs.mBoundedTick;
    }
  };
} // namespace moho

namespace
{
  /**
   * Packed EntId layout used by family/source allocation:
   * [31..28]=family, [27..20]=source index, [19..0]=serial.
   */
  constexpr moho::EEntityIdBitMask kEntityIdFamilySourceMask =
    moho::EEntityIdBitMask::Family | moho::EEntityIdBitMask::Source;
  constexpr std::uint32_t kEntityIdFamilySourceMaskRaw = moho::ToMask(kEntityIdFamilySourceMask);
  constexpr std::uint32_t kEntityIdSerialMask = moho::ToMask(moho::EEntityIdBitMask::Serial);
  constexpr std::uint32_t kAllUnitsUnitTypeBoundaryKey = moho::ToRaw(moho::EEntityIdSentinel::FirstNonUnitFamily);
  scfa::RType* gLegacyEntityDbIdPoolMapType = nullptr;
  scfa::RType* gLegacyEntityDbEntityListType = nullptr;

  /**
   * Resolves and caches RTTI for one `map<unsigned int, IdPool>` lane.
   */
  [[nodiscard]] scfa::RType* ResolveLegacyEntityDbIdPoolMapType()
  {
    scfa::RType* type = gLegacyEntityDbIdPoolMapType;
    if (!type) {
      type = scfa::LookupRType(typeid(std::map<unsigned int, moho::IdPool>));
      gLegacyEntityDbIdPoolMapType = type;
    }
    return type;
  }

  /**
   * Resolves and caches RTTI for one `list<Entity*>` lane.
   */
  [[nodiscard]] scfa::RType* ResolveLegacyEntityDbEntityListType()
  {
    scfa::RType* type = gLegacyEntityDbEntityListType;
    if (!type) {
      type = scfa::LookupRType(typeid(fa::list<moho::Entity*>));
      gLegacyEntityDbEntityListType = type;
    }
    return type;
  }

  constexpr std::uint32_t kEntityIdInvalidSentinel = moho::ToRaw(moho::EEntityIdSentinel::Invalid);
  constexpr std::size_t kBoundedPropQueueMaxSize = 1000u;
  moho::StatItem* sEngineStat_EntityCount = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Prop = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Unit = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Blip = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Other = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Projectile = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Shield = nullptr;
  moho::StatItem* sEngineStat_EntityCount_Unknown = nullptr;

  [[nodiscard]] moho::StatItem* EnsureEntityCountStatSlot(
    moho::StatItem*& slot,
    const char* const statPath
  )
  {
    if (slot) {
      return slot;
    }

    moho::EngineStats* const engineStats = moho::GetEngineStats();
    if (!engineStats) {
      return nullptr;
    }

    slot = engineStats->GetItem(statPath, true);
    if (slot) {
      (void)slot->Release(0);
    }
    return slot;
  }

  void AddEntityCountStat(
    moho::StatItem*& slot,
    const char* const statPath,
    const std::uint32_t delta
  ) noexcept
  {
    moho::StatItem* const statItem = EnsureEntityCountStatSlot(slot, statPath);
    if (!statItem) {
      return;
    }

    statItem->AddPrimaryBits(static_cast<std::int32_t>(delta));
  }

  /**
   * Updates engine entity-count stat lanes for one packed entity id family.
   */
  void UpdateEntityCountStats(
    const std::uint32_t entityId,
    const std::uint32_t delta
  )
  {
    AddEntityCountStat(sEngineStat_EntityCount, "EntityCount", delta);

    switch ((entityId >> moho::kEntityIdFamilyShift) & 0xFu) {
    case 0u:
      AddEntityCountStat(sEngineStat_EntityCount_Unit, "EntityCount_Unit", delta);
      break;
    case 1u:
      AddEntityCountStat(sEngineStat_EntityCount_Projectile, "EntityCount_Projectile", delta);
      break;
    case 2u:
      AddEntityCountStat(sEngineStat_EntityCount_Prop, "EntityCount_Prop", delta);
      break;
    case 3u:
      AddEntityCountStat(sEngineStat_EntityCount_Blip, "EntityCount_Blip", delta);
      break;
    case 4u:
      AddEntityCountStat(sEngineStat_EntityCount_Shield, "EntityCount_Shield", delta);
      break;
    case 5u:
      AddEntityCountStat(sEngineStat_EntityCount_Other, "EntityCount_Other", delta);
      break;
    default:
      AddEntityCountStat(sEngineStat_EntityCount_Unknown, "EntityCount_Unknown", delta);
      break;
    }
  }

  [[nodiscard]] scfa::RType* ResolveEntIdType()
  {
    static scfa::RType* sEntIdType = nullptr;
    if (!sEntIdType) {
      sEntIdType = scfa::RTypeOf<moho::EntIdValue>();
    }
    return sEntIdType;
  }

  [[nodiscard]] scfa::RRef NullOwnerRef() noexcept
  {
    return {};
  }

  [[nodiscard]] moho::Entity* ReadOwnedEntityPointer(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return nullptr;
    }

    moho::Entity* entity = nullptr;
    const scfa::RRef owner{};
    archive->ReadPointerOwned(&entity, &owner);
    return entity;
  }

  [[nodiscard]] moho::EntitySetBase* ReadEntitySetPointer(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return nullptr;
    }

    moho::EntitySetBase* entitySet = nullptr;
    const scfa::RRef owner{};
    archive->ReadPointer(&entitySet, &owner);
    return entitySet;
  }

  void PurgeRegisteredEntitySets(
    moho::EntityDB& entityDb
  )
  {
    auto& registry = entityDb.mRegisteredEntitySets;
    for (auto* node = registry.mNext; node != &registry; node = node->mNext) {
      auto& entities = static_cast<moho::EntitySetBase*>(node)->mVec;
      for (auto it = entities.begin(); it != entities.end();) {
        moho::Entity* const entity = *it;
        if (entity != nullptr && entity->mOnDestroyDispatched == 0u) {
          ++it;
          continue;
        }

        it = entities.erase(it, it + 1);
      }
    }
  }

  class EntityDbTypeInfo final : public scfa::RType
  {
  public:
    ~EntityDbTypeInfo() override;

    /**
     * Allocates and default-constructs one `EntityDB`, then wraps it in an
     * `EntityDB` reflection reference.
     */
    [[nodiscard]] static scfa::RRef NewRef();

    /**
     * Constructs one `EntityDB` in caller-provided storage and wraps it in an
     * `EntityDB` reflection reference.
     */
    [[nodiscard]] static scfa::RRef CtrRef(void* objectStorage);

    /**
     * Destroys and frees one heap `EntityDB`.
     */
    static void Delete(void* objectStorage);

    /**
     * Destroys one `EntityDB` in place without freeing its storage.
     */
    static void Destruct(void* objectStorage);

    [[nodiscard]] const char* GetName() const override
    {
      return "EntityDB";
    }

    /**
     * Sets `size_`, then `NewRef`, `CtrRef`, `Delete` and `Destruct`, then
     * `RType::Init` and `Finish`.
     */
    void Init() override
    {
      size_ = sizeof(moho::EntityDB);
      newRefFunc_ = &EntityDbTypeInfo::NewRef;
      ctorRefFunc_ = &EntityDbTypeInfo::CtrRef;
      deleteFunc_ = &EntityDbTypeInfo::Delete;
      dtrFunc_ = &EntityDbTypeInfo::Destruct;
      scfa::RType::Init();
      Finish();
    }
  };

  /**
   * Clears reflected base/field vector lanes for one `EntityDB` type-info
   * object while preserving outer ownership of the instance storage.
   */
  void DestroyEntityDbTypeInfoBody(
    EntityDbTypeInfo* const typeInfo
  ) noexcept
  {
    scfa::ClearTypeLists(typeInfo);
  }

  EntityDbTypeInfo::~EntityDbTypeInfo()
  {
    DestroyEntityDbTypeInfoBody(this);
  }

  /**
   * Allocates and default-constructs one `EntityDB`, then wraps it in an
   * `EntityDB` reflection reference.
   */
  scfa::RRef EntityDbTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::EntityDB>();
  }

  /**
   * Constructs one `EntityDB` in caller-provided storage and wraps it in an
   * `EntityDB` reflection reference.
   */
  scfa::RRef EntityDbTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    moho::EntityDB* entityDb = nullptr;
    if (objectStorage != nullptr) {
      entityDb = new (objectStorage) moho::EntityDB();
    }

    scfa::RRef out{};
    out = scfa::MakeRRef<moho::EntityDB>(entityDb);
    return out;
  }

  /**
   * `~EntityDB` then `operator delete`, skipped for null.
   */
  void EntityDbTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::EntityDB*>(objectStorage);
  }

  /**
   * Runs `~EntityDB` on caller-owned storage.
   */
  void EntityDbTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    static_cast<moho::EntityDB*>(objectStorage)->~EntityDB();
  }

  class EntityDbIdPoolMapTypeInfo final : public scfa::RType
  {
  public:
    ~EntityDbIdPoolMapTypeInfo() override;

    /**
     * Builds `map<unsigned int,IdPool>` once from the key/value RTTI names
     * and returns it.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName = scfa::STR_Printf(
        "map<%s,%s>", scfa::LookupRType(typeid(unsigned int))->GetName(), scfa::RTypeOf<moho::IdPool>()->GetName()
      );
      return sName.c_str();
    }

    /**
     * Formats inherited lexical text and appends current map element count.
     */
    [[nodiscard]] fa::string GetLexical(
      const scfa::RRef& ref
    ) const override
    {
      const fa::string base = scfa::RType::GetLexical(ref);
      const auto* const map = static_cast<const fa::map<std::uint32_t, moho::IdPool>*>(ref.mObj);
      const int size = map ? static_cast<int>(map->size()) : 0;
      return scfa::STR_Printf("%s, size=%d", base.c_str(), size);
    }

    /**
     * Sets the reflected object size to that of `fa::map<std::uint32_t, IdPool>`, not of a modern `std::map<>`.
     */
    void Init() override
    {
      size_ = sizeof(fa::map<std::uint32_t, moho::IdPool>);
      version_ = 1;
      serLoadFunc_ = &EntityDbIdPoolMapTypeInfo::SerLoad;
      serSaveFunc_ = &EntityDbIdPoolMapTypeInfo::SerSave;
    }

    /**
     * Clears the destination map, reads the element count, then reads and
     * inserts `count` `(key, IdPool)` pairs in archive order.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Writes the element count, then walks the map in ascending key order writing each `(key, IdPool)` pair. The walk
     * is `fa::map`'s `begin()`/`operator++` -- no separate iteration mechanic is introduced here.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);
  };

  /**
   * Clears reflected base/field vector lanes for one `map<uint, IdPool>`
   * type-info object while preserving outer storage ownership.
   */
  void DestroyEntityDbIdPoolMapTypeInfoBody(
    EntityDbIdPoolMapTypeInfo* const typeInfo
  ) noexcept
  {
    scfa::ClearTypeLists(typeInfo);
  }

  EntityDbIdPoolMapTypeInfo::~EntityDbIdPoolMapTypeInfo()
  {
    DestroyEntityDbIdPoolMapTypeInfoBody(this);
  }

  /**
   * Clears the destination map, reads the element count, then reads and
   * inserts that many `(key, IdPool)` pairs in archive order.
   */
  void EntityDbIdPoolMapTypeInfo::SerLoad(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    auto* const map = static_cast<fa::map<std::uint32_t, moho::IdPool>*>(objectPtr);
    if (archive == nullptr || map == nullptr) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);
    map->clear();

    scfa::RType* const idPoolType = scfa::RTypeOf<moho::IdPool>();
    scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};

    for (unsigned int i = 0; i < count; ++i) {
      std::uint32_t key = 0;
      archive->ReadUInt(&key);

      // Read in its place, as a copy would lose the room of its sets' words.
      archive->Read(idPoolType, &(*map)[key], owner);
    }
  }

  /**
   * Writes the element count, then walks the map in ascending key order
   * writing each `(key, IdPool)` pair.
   */
  void EntityDbIdPoolMapTypeInfo::SerSave(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    const auto* const map = static_cast<const fa::map<std::uint32_t, moho::IdPool>*>(objectPtr);
    if (archive == nullptr || map == nullptr) {
      return;
    }

    archive->WriteUInt(static_cast<unsigned int>(map->size()));

    scfa::RType* const idPoolType = scfa::RTypeOf<moho::IdPool>();
    scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};

    for (const auto& [key, pool] : *map) {
      archive->WriteUInt(key);
      archive->Write(idPoolType, &pool, owner);
    }
  }

  [[nodiscard]] EntityDbTypeInfo& AcquireEntityDbTypeInfo()
  {
    static EntityDbTypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] EntityDbIdPoolMapTypeInfo& AcquireEntityDbIdPoolMapTypeInfo()
  {
    static EntityDbIdPoolMapTypeInfo sInstance;
    return sInstance;
  }
} // namespace

namespace moho
{
  /**
   * `mIdPoolTree` gets its header from the default constructor of `fa::map<std::uint32_t, IdPool>`.
   */
  EntityDB::EntityDB()
  {
    // mBoundedProps starts empty via its own default member initialization --
    // see the constructor citation on `CEntityDbBoundedPropQueue` in
    // EntityDb.h.
  }

  /**
   * `mIdPoolTree`'s teardown -- recursive subtree destroy from the tree's root, then release the sentinel head -- is
   * now `fa::map<std::uint32_t, IdPool>`'s own destructor (see the `~rb_tree()` citation on that member).
   */
  EntityDB::~EntityDB()
  {
    // Every member tears itself down, last declared first: `mBoundedProps`,
    // then `mRegisteredEntitySets`, which unlinks itself and leaves the sets
    // still on it linked to each other.
  }

  /**
   * Removes destroy-dispatched entities from registered entity sets, destroys
   * every tracked entity, and advances the DB id-pool runtime lanes.
   */
  void EntityDB::Purge()
  {
    PurgeRegisteredEntitySets(*this);
#if SCFA_ARCH_64BIT // sim_IdleEntitySets
    if (sim_EntitySubsetsCheck) {
      for (auto* node = mIdleEntitySets.mNext; node != &mIdleEntitySets; node = node->mNext) {
        if (!static_cast<EntitySetBase*>(node)->Empty()) {
          scfa::Warnf("SUBSETS-CHECK: an entity set that counts as empty holds an entity");
        }
      }
    }
#endif

    // The value and the successor both come out of the node before it is freed,
    // and the entity is destroyed only after the walk has moved on: `~Entity`
    // releases the entity's id, which reaches back into this DB.
    for (auto it = mEntList.begin(); it != mEntList.end();) {
      Entity* const queuedEntity = *it;
      it = mEntList.erase(it);
      delete queuedEntity;
    }

    for (auto& [familySourceBits, pool] : mIdPoolTree) {
      (void)familySourceBits;
      pool.Update();
    }
  }

  /**
   * Initializes one all-armies unit iterator from one concrete army source by
   * setting `[source, source + 1)` bounds over the all-units tree.
   */
  CUnitIterAllArmies::CUnitIterAllArmies(
    CArmyImpl* const army
  )
    : mItr(nullptr)
    , mEnd(nullptr)
    , mCur(nullptr)
  {
    if (army == nullptr) {
      return;
    }

    Sim* const sim = army->GetSim();
    if (sim == nullptr || sim->mEntityDB == nullptr) {
      return;
    }

    EntityDB* const entityDb = sim->mEntityDB;
    const std::uint32_t sourceIndex = static_cast<std::uint32_t>(army->mConstDat.mArmyIndex);
    mItr = entityDb->AllUnitsEnd(sourceIndex);
    mEnd = entityDb->AllUnitsEnd(sourceIndex + 1u);
    if (mItr != mEnd) {
      mCur = EntityDB::UnitFromAllUnitsNode(mItr);
    }
  }

  /**
   * Initializes one all-armies unit iterator from `sim->mEntityDB` by capturing the leftmost all-units tree node,
   * iterator end sentinel, and current decoded unit payload.
   */
  CUnitIterAllArmies::CUnitIterAllArmies(
    Sim* const sim
  )
    : mItr(nullptr)
    , mEnd(nullptr)
    , mCur(nullptr)
  {
    if (sim == nullptr || sim->mEntityDB == nullptr) {
      return;
    }

    EntityDB* const entityDb = sim->mEntityDB;
    mItr = entityDb->mAllUnits.begin().node();
    mEnd = entityDb->AllUnitsEnd();
    if (mItr != mEnd) {
      mCur = EntityDB::UnitFromAllUnitsNode(mItr);
    }
  }

  /**
   * Advances to the next all-units node and refreshes `mCur` from the new
   * iterator payload lane.
   */
  void CUnitIterAllArmies::Next() noexcept
  {
    if (mItr == nullptr || mEnd == nullptr || mItr == mEnd) {
      mCur = nullptr;
      return;
    }

    mItr = EntityDB::NextAllUnitsNode(mItr);
    mCur = (mItr != nullptr && mItr != mEnd) ? EntityDB::UnitFromAllUnitsNode(mItr) : nullptr;
  }

  /**
   * Returns the first all-units tree node with key >= (`sourceIndex << 20`).
   */
  CEntityDbAllUnitsNode* EntityDB::AllUnitsEnd(
    const std::uint32_t sourceIndex
  ) const
  {
    return mAllUnits.lower_bound(sourceIndex << kEntityIdSourceShift).node();
  }

  /**
   * Returns the first all-units tree node at/after the first non-unit family boundary
   * (`EEntityIdSentinel::FirstNonUnitFamily`).
   */
  CEntityDbAllUnitsNode* EntityDB::AllUnitsEnd() const
  {
    return mAllUnits.lower_bound(kAllUnitsUnitTypeBoundaryKey).node();
  }

  /**
   * Returns the in-order successor for one all-units tree node.
   */
  CEntityDbAllUnitsNode* EntityDB::NextAllUnitsNode(
    CEntityDbAllUnitsNode* node
  ) noexcept
  {
    if (node == nullptr) {
      return nullptr;
    }
    return (++fa::map<std::uint32_t, Entity*>::const_iterator(node)).node();
  }

  Unit* EntityDB::UnitFromAllUnitsNode(
    const CEntityDbAllUnitsNode* const node
  ) noexcept
  {
    if (node == nullptr || node->value.second == nullptr) {
      return nullptr;
    }

    return static_cast<Unit*>(node->value.second);
  }

  /**
   * The entity stored under an id, or null. Added in our engine implementation (`sim_EntityFlatLists`): the id of a
   * unit or of a recon blip is searched in its flat list, which holds what the tree holds for that family.
   */
  Entity* EntityDB::FindEntityById(
    const std::uint32_t entityId
  ) const noexcept
  {
    if (sim_EntityFlatLists) {
      switch (entityId >> 28) {
      case 0x0u:
        return mFlatUnits.Find(entityId);
      case 0x3u:
        return mFlatBlips.Find(entityId);
      default:
        break;
      }
    }
    Entity* const* const entity = mAllUnits.try_get(entityId);
    return entity != nullptr ? *entity : nullptr;
  }

  /**
   * Reserves a new entity id in the requested packed-id family/source key.
   */
  std::uint32_t EntityDB::DoReserveId(
    const std::uint32_t requestedFamilySourceBits
  )
  {
    IdPool& pool = mIdPoolTree[requestedFamilySourceBits];

    std::uint32_t serial;
    if (pool.mReleasedLows.mWords.Empty()) {
      serial = static_cast<std::uint32_t>(pool.mNextLowId++);
    } else {
      serial = pool.mReleasedLows.GetNext(std::numeric_limits<unsigned int>::max());
      (void)pool.mReleasedLows.Remove(serial);
    }

    const std::uint32_t entityId = requestedFamilySourceBits | serial;
    UpdateEntityCountStats(entityId, 1u);
    (void)mAllUnits.insert(std::pair<const std::uint32_t, Entity*>(entityId, nullptr));
    if (CEntityFlatList* const flat = FlatListOf(entityId); flat != nullptr) {
      flat->Insert(entityId, nullptr);
    }
#if SCFA_ARCH_64BIT // sim_SubsetUnitCap
    mUnitCaps.Insert(entityId, nullptr);
#endif
    return entityId;
  }

  bool sim_EntityFlatLists = true;
  TConVar<bool> gTConVar_sim_EntityFlatLists(
    "sim_EntityFlatLists",
    "Walks over all units and recon blips, and the search for one of them by its id, read flat lists instead of the "
    "entity-id tree (same order, same answers).",
    &sim_EntityFlatLists
  );

  std::size_t CEntityFlatList::PlaceOf(
    const std::uint32_t id
  ) const
  {
    return static_cast<std::size_t>(std::ranges::lower_bound(mEntries, id, {}, &SEntry::mId) - mEntries.begin());
  }

  Entity* CEntityFlatList::Find(
    const std::uint32_t id
  ) const
  {
    const std::size_t place = PlaceOf(id);
    return place < mEntries.size() && mEntries[place].mId == id ? mEntries[place].mEntity : nullptr;
  }

  std::size_t CEntityFlatList::PlaceAfter(
    const std::uint32_t id
  ) const
  {
    return static_cast<std::size_t>(std::ranges::upper_bound(mEntries, id, {}, &SEntry::mId) - mEntries.begin());
  }

  void CEntityFlatList::Insert(
    const std::uint32_t id,
    Entity* const entity
  )
  {
    const std::size_t place = PlaceOf(id);
    if (place < mEntries.size() && mEntries[place].mId == id) {
      return; // the tree keeps its entry too
    }
    ++mVersion;
    mEntries.insert(mEntries.begin() + static_cast<std::ptrdiff_t>(place), SEntry{id, kOrdinalUnread, entity});
  }

  void CEntityFlatList::Assign(
    const std::uint32_t id,
    Entity* const entity
  )
  {
    if (const std::size_t place = PlaceOf(id); place < mEntries.size() && mEntries[place].mId == id) {
      mEntries[place].mEntity = entity;
      mEntries[place].mOrdinal = kOrdinalUnread;
    }
  }

  std::uint32_t CEntityFlatList::ReadOrdinal(
    const Entity* const entity
  ) noexcept
  {
    return entity != nullptr && entity->BluePrint != nullptr ? entity->BluePrint->mBlueprintOrdinal : kOrdinalUnread;
  }

  void CEntityFlatList::Erase(
    const std::uint32_t id
  )
  {
    if (const std::size_t place = PlaceOf(id); place < mEntries.size() && mEntries[place].mId == id) {
      ++mVersion;
      mEntries.erase(mEntries.begin() + static_cast<std::ptrdiff_t>(place));
    }
  }

#if SCFA_ARCH_64BIT // sim_SubsetUnitCap
  CUnitCapLists::SArmy* CUnitCapLists::ArmyOf(
    const std::uint32_t id
  ) noexcept
  {
    if ((id >> 28) != 0u) {
      return nullptr; // not a unit id
    }
    const std::size_t army = (id >> kEntityIdSourceShift) & 0xFFu;
    if (army >= mArmies.size()) {
      mArmies.resize(army + 1u);
    }
    return &mArmies[army];
  }

  std::size_t CUnitCapLists::PlaceOf(
    const SArmy& army,
    const std::uint32_t id
  ) noexcept
  {
    return static_cast<std::size_t>(
      std::lower_bound(
        army.mEntries.begin(),
        army.mEntries.end(),
        id,
        [](const SEntry& entry, const std::uint32_t key) {
      return entry.mId < key;
    }
      ) -
      army.mEntries.begin()
    );
  }

  void CUnitCapLists::Insert(
    const std::uint32_t id,
    Entity* const entity
  )
  {
    SArmy* const army = ArmyOf(id);
    if (army == nullptr) {
      return;
    }
    const std::size_t place = PlaceOf(*army, id);
    if (place < army->mEntries.size() && army->mEntries[place].mId == id) {
      army->mEntries[place] = SEntry{id, 0u, 0.0f, entity};
    } else {
      army->mEntries.insert(army->mEntries.begin() + static_cast<std::ptrdiff_t>(place), SEntry{id, 0u, 0.0f, entity});
    }
    army->mDirty = true;
  }

  void CUnitCapLists::Assign(
    const std::uint32_t id,
    Entity* const entity
  )
  {
    SArmy* const army = ArmyOf(id);
    if (army == nullptr) {
      return;
    }
    if (
      const std::size_t place = PlaceOf(*army, id); place < army->mEntries.size() && army->mEntries[place].mId == id
    ) {
      army->mEntries[place].mEntity = entity;
      army->mEntries[place].mState = 0u;
      army->mDirty = true;
    }
  }

  void CUnitCapLists::Erase(
    const std::uint32_t id
  )
  {
    SArmy* const army = ArmyOf(id);
    if (army == nullptr) {
      return;
    }
    if (
      const std::size_t place = PlaceOf(*army, id); place < army->mEntries.size() && army->mEntries[place].mId == id
    ) {
      army->mEntries.erase(army->mEntries.begin() + static_cast<std::ptrdiff_t>(place));
      army->mDirty = true;
    }
  }

  void CUnitCapLists::NoteCostState(
    const std::uint32_t id
  ) noexcept
  {
    if ((id >> 28) != 0u) {
      return;
    }
    const std::size_t armyIndex = (id >> kEntityIdSourceShift) & 0xFFu;
    if (armyIndex >= mArmies.size()) {
      return;
    }
    SArmy& army = mArmies[armyIndex];
    if (const std::size_t place = PlaceOf(army, id); place < army.mEntries.size() && army.mEntries[place].mId == id) {
      army.mEntries[place].mState = 0u;
      army.mDirty = true;
    }
  }
#endif

#if SCFA_ARCH_64BIT // sim_SubsetUnitCap
  void SIM_NoteUnitCostState(
    Entity* const unit
  ) noexcept
  {
    if (unit != nullptr && unit->SimulationRef != nullptr && unit->SimulationRef->mEntityDB != nullptr) {
      unit->SimulationRef->mEntityDB->mUnitCaps.NoteCostState(static_cast<std::uint32_t>(unit->id_));
    }
  }
#endif

  CEntityFlatList* EntityDB::FlatListOf(
    const std::uint32_t id
  ) noexcept
  {
    switch (id >> 28) {
    case 0x0u:
      return &mFlatUnits;
    case 0x3u:
      return &mFlatBlips;
    default:
      return nullptr;
    }
  }

  void EntityDB::StoreEntity(
    const std::uint32_t id,
    Entity* const entity
  )
  {
    mAllUnits.find(id)->second = entity;
    if (CEntityFlatList* const flat = FlatListOf(id); flat != nullptr) {
      flat->Assign(id, entity);
    }
#if SCFA_ARCH_64BIT // sim_SubsetUnitCap
    mUnitCaps.Assign(id, entity);
#endif
  }

  /**
   * Releases one packed entity id: updates entity-count stats, erases the id from `mAllUnits`, and queues the serial
   * for reuse in its family/source pool.
   */
  BVIntSetAddResult EntityDB::ReleaseId(
    const std::uint32_t releasedId
  )
  {
    UpdateEntityCountStats(releasedId, static_cast<std::uint32_t>(-1));

    (void)mAllUnits.erase(mAllUnits.find(releasedId));
    if (CEntityFlatList* const flat = FlatListOf(releasedId); flat != nullptr) {
      flat->Erase(releasedId);
    }
#if SCFA_ARCH_64BIT // sim_SubsetUnitCap
    mUnitCaps.Erase(releasedId);
#endif

    IdPool& pool = mIdPoolTree[releasedId & kEntityIdFamilySourceMaskRaw];
    return pool.QueueReleasedLowId(releasedId & kEntityIdSerialMask);
  }

  /**
   * Exchanges two heap slots and keeps everything that refers to them correct. Each slot is one
   * `CEntityDbBoundedPropQueueNode`.
   */
  void CEntityDbBoundedPropQueue::Swap(
    const std::int32_t lhs,
    const std::int32_t rhs
  ) noexcept
  {
    if (lhs == rhs) {
      return;
    }

    CEntityDbBoundedPropQueueNode* const nodes = heap.begin();
    std::swap(nodes[lhs], nodes[rhs]);

    std::int32_t* const positionMap = handleSlots.begin();
    positionMap[nodes[lhs].mHandleId] = lhs;
    positionMap[nodes[rhs].mHandleId] = rhs;
  }

  /**
   * Acquires one handle slot from the free-list lane (`lastHandle`) when available; otherwise appends one new handle
   * slot and returns its index. `.c`-confirmed two-way split matches this method exactly.
   */
  std::int32_t CEntityDbBoundedPropQueue::AcquireHandle(
    const std::int32_t payload
  ) noexcept
  {
    if (lastHandle == -1) {
      const std::int32_t index = static_cast<std::int32_t>(handleSlots.size());
      handleSlots.push_back(payload);
      return index;
    }

    std::int32_t* const slots = handleSlots.begin();
    const std::int32_t reusedIndex = lastHandle;
    lastHandle = slots[reusedIndex];
    slots[reusedIndex] = payload;
    return reusedIndex;
  }

  /**
   * Sifts one priority-queue entry up toward the root using `(priority, boundedTick)` ordering and returns the final
   * index. Takes the queue rather than a bare entry pointer because the exchange has to rewrite the position map too.
   */
  std::int32_t CEntityDbBoundedPropQueue::SiftUp(
    std::int32_t index
  ) noexcept
  {
    CEntityDbBoundedPropQueueNode* const nodes = heap.begin();
    while (index != 0) {
      const std::int32_t parentIndex = (index - 1) / 2;
      if (CEntityDbBoundedPropQueueNode::IsLowerPriority(nodes[parentIndex], nodes[index])) {
        break;
      }

      Swap(parentIndex, index);
      index = parentIndex;
    }
    return index;
  }

  /**
   * Sifts the node at `index` down toward the leaves using `(priority, boundedTick)` ordering -- at each level, swaps
   * with whichever child sorts lower -- until the heap invariant is restored or a leaf is reached.
   */
  void CEntityDbBoundedPropQueue::SiftDown(
    std::int32_t index,
    const std::int32_t count
  ) noexcept
  {
    CEntityDbBoundedPropQueueNode* const nodes = heap.begin();
    for (;;) {
      const std::int32_t leftChild = index * 2 + 1;
      if (leftChild >= count) {
        return;
      }

      std::int32_t best = index;
      if (CEntityDbBoundedPropQueueNode::IsLowerPriority(nodes[leftChild], nodes[best])) {
        best = leftChild;
      }

      const std::int32_t rightChild = leftChild + 1;
      if (rightChild < count && CEntityDbBoundedPropQueueNode::IsLowerPriority(nodes[rightChild], nodes[best])) {
        best = rightChild;
      }

      if (best == index) {
        return;
      }

      Swap(index, best);
      index = best;
    }
  }

  /**
   * Inserts one (priority, boundedTick, prop) entry into the bounded reclaim-priority queue: acquires a handle id,
   * links a temporary weak pointer to `prop` at the head of its owner observer chain.
   */
  std::int32_t CEntityDbBoundedPropQueue::Insert(
    const std::int32_t priority,
    const std::int32_t boundedTick,
    Prop* const prop
  ) noexcept
  {
    const std::int32_t index = static_cast<std::int32_t>(heap.size());
    const std::int32_t handleId = AcquireHandle(index);

    WeakPtr<Prop> link(prop);
    heap.push_back(CEntityDbBoundedPropQueueNode(priority, boundedTick, link, handleId));
    link.UnlinkFromOwnerChain();

    (void)SiftUp(index);
    return handleId;
  }

  /**
   * Removes the queue node at `index`: swaps it with the tail node (unless already the tail) and sifts the moved node
   * back down to restore the heap invariant.
   */
  void CEntityDbBoundedPropQueue::PopAt(
    const std::int32_t index
  ) noexcept
  {
    const std::int32_t lastIndex = static_cast<std::int32_t>(heap.size()) - 1;
    if (index != lastIndex) {
      Swap(index, lastIndex);
      SiftDown(index, lastIndex);
    }

    const std::int32_t releasedHandle = heap.back().mHandleId;
    handleSlots[releasedHandle] = lastHandle;
    lastHandle = releasedHandle;

    heap.pop_back();
  }

  /**
   * Evicts bounded reclaim-priority-queue head entries while occupancy is at
   * least 1000 (destroying each evicted prop), then inserts `prop`.
   */
  std::int32_t EntityDB::AddBoundedProp(
    Prop* const prop
  )
  {
    while (!mBoundedProps.heap.empty() && mBoundedProps.heap.size() >= kBoundedPropQueueMaxSize) {
      Prop* const evictedProp = mBoundedProps.heap.begin()[0].mOwnerLink.GetObjectPtr();
      mBoundedProps.PopAt(0);
      evictedProp->mHandleIndex = -1;
      evictedProp->Destroy();
    }

    return mBoundedProps.Insert(prop->mPriorityInfo.mPriority, prop->mPriorityInfo.mBoundedTick, prop);
  }

  /**
   * Resolves one bounded-prop queue handle to its current heap index through the handle map
   * (`mBoundedProps.handleSlots`).
   */
  void EntityDB::RemoveBoundedProp(
    const std::int32_t handle
  )
  {
    const std::int32_t heapIndex = mBoundedProps.handleSlots.begin()[handle];
    mBoundedProps.PopAt(heapIndex);
  }

  void EntityDB::RegisterEntitySet(
    EntitySetTemplate<Unit>& set
  ) noexcept
  {
    set.ListLinkBefore(&mRegisteredEntitySets);
  }

  void EntityDB::RegisterEntitySet(
    EntitySetBase& set
  ) noexcept
  {
    set.ListLinkBefore(&mRegisteredEntitySets);
  }

  bool sim_IdleEntitySets = true;
  TConVar<bool> gTConVar_sim_IdleEntitySets(
    "sim_IdleEntitySets",
    "64-bit: the entity set of a patrolling unit joins the sets that every tick clears of destroyed entities only when "
    "an entity goes into it (same sim; sim_EntitySubsetsCheck compares).",
    &sim_IdleEntitySets
  );

  void EntityDB::RegisterIdleEntitySet(
    EntitySetBase& set
  ) noexcept
  {
#if SCFA_ARCH_64BIT
    if (sim_IdleEntitySets) {
      set.ListLinkBefore(&mIdleEntitySets);
      return;
    }
#endif
    RegisterEntitySet(set);
  }

  void EntityDB::SerEntities(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    scfa::RType* const entIdType = ResolveEntIdType();
    if (!entIdType) {
      return;
    }

    // `(EntId, owned Entity*)` pairs up to the invalid-id terminator, each
    // inserted into `mAllUnits` (insert_unique).
    for (;;) {
      std::uint32_t entityId = kEntityIdInvalidSentinel;
      archive->Read(entIdType, &entityId, NullOwnerRef());
      if (entityId == kEntityIdInvalidSentinel) {
        break;
      }

      Entity* const entity = ReadOwnedEntityPointer(archive);
      (void)mAllUnits.insert({entityId, entity});
      if (CEntityFlatList* const flat = FlatListOf(entityId); flat != nullptr) {
        flat->Insert(entityId, entity);
      }
#if SCFA_ARCH_64BIT // sim_SubsetUnitCap
      mUnitCaps.Insert(entityId, entity);
#endif
    }
  }

  void EntityDB::SerEntities(
    scfa::WriteArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    scfa::RType* const entIdType = ResolveEntIdType();
    if (!entIdType) {
      return;
    }

    for (const auto& [entityId, entity] : mAllUnits) {
      archive->Write(entIdType, &entityId, NullOwnerRef());
      archive->WritePointer(entity, scfa::TrackedPointerState::Owned, NullOwnerRef());
    }

    const std::uint32_t sentinel = kEntityIdInvalidSentinel;
    archive->Write(entIdType, &sentinel, NullOwnerRef());
  }

  void EntityDB::SerSets(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    for (;;) {
      EntitySetBase* const set = ReadEntitySetPointer(archive);
      if (!set) {
        break;
      }

      set->ListLinkBefore(&mRegisteredEntitySets);
    }
  }

  void EntityDB::SerSets(
    scfa::WriteArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    for (auto* node = mRegisteredEntitySets.mNext; node != &mRegisteredEntitySets; node = node->mNext) {
      archive->WritePointer(static_cast<EntitySetBase*>(node), scfa::TrackedPointerState::Unowned, NullOwnerRef());
    }
#if SCFA_ARCH_64BIT // sim_IdleEntitySets: a loaded game has them all with the others
    for (auto* node = mIdleEntitySets.mNext; node != &mIdleEntitySets; node = node->mNext) {
      archive->WritePointer(static_cast<EntitySetBase*>(node), scfa::TrackedPointerState::Unowned, NullOwnerRef());
    }
#endif

    archive->WritePointer(static_cast<EntitySetBase*>(nullptr), scfa::TrackedPointerState::Unowned, NullOwnerRef());
  }

  void EntityDB::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    SerEntities(archive);

    if (scfa::RType* const idPoolMapType = ResolveLegacyEntityDbIdPoolMapType()) {
      archive->Read(idPoolMapType, &mIdPoolTree, NullOwnerRef());
    }

    SerSets(archive);

    if (scfa::RType* const entityListType = ResolveLegacyEntityDbEntityListType()) {
      archive->Read(entityListType, &mEntList, NullOwnerRef());
    }
  }

  void EntityDB::MemberSerialize(
    scfa::WriteArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    SerEntities(archive);

    if (scfa::RType* const idPoolMapType = ResolveLegacyEntityDbIdPoolMapType()) {
      archive->Write(idPoolMapType, &mIdPoolTree, NullOwnerRef());
    }

    SerSets(archive);

    // The pending-destroy list itself.
    if (scfa::RType* const entityListType = ResolveLegacyEntityDbEntityListType()) {
      archive->Write(entityListType, &mEntList, NullOwnerRef());
    }
  }

  /**
   * Constructs/preregisters RTTI metadata for `EntityDB`.
   */
  scfa::RType* preregister_EntityDbTypeInfo()
  {
    EntityDbTypeInfo& typeInfo = AcquireEntityDbTypeInfo();
    scfa::PreRegisterRType(typeid(EntityDB), &typeInfo);
    return &typeInfo;
  }

  /**
   * Preregisters `EntityDB` RTTI and installs process-exit cleanup.
   */
  void register_EntityDbTypeInfo()
  {
    (void)preregister_EntityDbTypeInfo();
  }

  /**
   * Constructs/preregisters RTTI metadata for
   * `std::map<unsigned int,moho::IdPool>`.
   */
  scfa::RType* preregister_EntityDbIdPoolMapTypeInfo()
  {
    EntityDbIdPoolMapTypeInfo& typeInfo = AcquireEntityDbIdPoolMapTypeInfo();
    scfa::PreRegisterRType(typeid(std::map<unsigned int, moho::IdPool>), &typeInfo);
    return &typeInfo;
  }

  /**
   * Preregisters `std::map<unsigned int,moho::IdPool>` RTTI and installs
   * process-exit cleanup.
   */
  void register_EntityDbIdPoolMapTypeInfo()
  {
    (void)preregister_EntityDbIdPoolMapTypeInfo();
  }

  /**
   * Constructs the `scfa::RListType<moho::Entity*>` static, which preregisters it for `typeid(fa::list<moho::Entity*>)`
   * (`EntityDB::mEntList`), and returns it. `RListType<Entity*>`:
   */
  scfa::RType* preregister_EntityDbEntityListTypeInfo()
  {
    static scfa::RListType<moho::Entity*> sInstance;
    return &sInstance;
  }

  /**
   * Preregisters `std::list<moho::Entity *>` RTTI and installs process-exit
   * cleanup.
   */
  void register_EntityDbEntityListTypeInfo()
  {
    (void)preregister_EntityDbEntityListTypeInfo();
  }
} // namespace moho

namespace
{
  struct EntityDbReflectionBootstrap
  {
    EntityDbReflectionBootstrap()
    {
      (void)moho::register_EntityDbTypeInfo();
      (void)moho::register_EntityDbIdPoolMapTypeInfo();
      (void)moho::register_EntityDbEntityListTypeInfo();
    }
  };

  EntityDbReflectionBootstrap gEntityDbReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_EntityDbTypeInfo_53cb23,
  moho::preregister_EntityDbTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_EntityDbIdPoolMapTypeInfo_53cb23,
  moho::preregister_EntityDbIdPoolMapTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_EntityDbEntityListTypeInfo_53cb23,
  moho::preregister_EntityDbEntityListTypeInfo
)

namespace moho
{
  struct EntityDBSerializer : scfa::SerSaveLoadHelper<EntityDB>
  {};
} // namespace moho

namespace
{
  moho::EntityDBSerializer gEntityDBSerializer;
} // namespace
