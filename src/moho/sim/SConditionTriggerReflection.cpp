// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/algorithms/Sort.h"
#include "legacy/containers/Vector.h"
#include "moho/sim/SConditionTriggerTypes.h"

#include <cstdlib>
#include <cstdint>
#include <list>
#include <map>
#include <new>
#include <string>
#include <typeinfo>
#include <utility>

#include <memory>
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/RListType.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/misc/Stats.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyStats.h"
#include "scfa/core/reflection/RSharedPointerType.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "legacy/thread/Mutex.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  class ETriggerOperatorTypeInfo final : public scfa::REnumType
  {
  public:
    ETriggerOperatorTypeInfo()
      : scfa::REnumType()
    {
      scfa::PreRegisterRType(typeid(moho::ETriggerOperator), this);
    }

    ~ETriggerOperatorTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override
    {
      return "ETriggerOperator";
    }

    void Init() override
    {
      size_ = sizeof(moho::ETriggerOperator);
      scfa::RType::Init();
      AddEnums();
      Finish();
    }

    void AddEnums()
    {
      mPrefix = "TRIGGER_";
      AddEnum(StripPrefix("TRIGGER_GreaterThan"), moho::TRIGGER_GreaterThan);
      AddEnum(StripPrefix("TRIGGER_GreaterThanOrEqual"), moho::TRIGGER_GreaterThanOrEqual);
      AddEnum(StripPrefix("TRIGGER_LessThan"), moho::TRIGGER_LessThan);
      AddEnum(StripPrefix("TRIGGER_LessThanOrEqual"), moho::TRIGGER_LessThanOrEqual);
    }
  };

  class SConditionTypeInfo final : public scfa::RType
  {
  public:
    SConditionTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(moho::SCondition), this);
    }

    ~SConditionTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override
    {
      return "SCondition";
    }

    void Init() override
    {
      size_ = sizeof(moho::SCondition);
      scfa::RType::Init();
      Finish();
    }
  };

  [[nodiscard]] scfa::RRef MakeSTriggerRef(
    moho::STrigger* const trigger
  )
  {
    scfa::RRef out{};
    out.mObj = trigger;
    out.mType = moho::STrigger::StaticGetClass();
    return out;
  }

  class STriggerTypeInfo final : public scfa::RType
  {
  public:
    STriggerTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(moho::STrigger), this);
    }

    ~STriggerTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override
    {
      return "STrigger";
    }

    static scfa::RRef NewRef()
    {
      return scfa::NewObjectRef<moho::STrigger>();
    }

    static scfa::RRef CtrRef(
      void* const objectPtr
    )
    {
      auto* const object = static_cast<moho::STrigger*>(objectPtr);
      if (object) {
        new (object) moho::STrigger();
      }
      return MakeSTriggerRef(object);
    }

    static void Delete(
      void* const objectPtr
    )
    {
      auto* const object = static_cast<moho::STrigger*>(objectPtr);
      delete object;
    }

    static void Destruct(
      void* const objectPtr
    )
    {
      auto* const object = static_cast<moho::STrigger*>(objectPtr);
      if (object) {
        object->~STrigger();
      }
    }

    /**
     * Installs `STrigger` allocation/construct/delete/destruct callback slots
     * on one reflected type descriptor.
     */
    static scfa::RType* AssignSTriggerLifecycleCallbacks(
      scfa::RType* const typeInfo
    )
    {
      typeInfo->newRefFunc_ = &STriggerTypeInfo::NewRef;
      typeInfo->ctorRefFunc_ = &STriggerTypeInfo::CtrRef;
      typeInfo->deleteFunc_ = &STriggerTypeInfo::Delete;
      typeInfo->dtrFunc_ = &STriggerTypeInfo::Destruct;
      return typeInfo;
    }

    void Init() override
    {
      size_ = sizeof(moho::STrigger);
      (void)AssignSTriggerLifecycleCallbacks(this);
      scfa::RType::Init();
      Finish();
    }
  };

  class RFastVectorSConditionTypeInfo final : public scfa::RType, public scfa::RIndexed
  {
  public:
    RFastVectorSConditionTypeInfo()
      : scfa::RType()
      , scfa::RIndexed()
    {
      scfa::PreRegisterRType(typeid(scfa::fastvector<moho::SCondition>), this);
    }

    ~RFastVectorSConditionTypeInfo() override = default;

    /**
     * Builds `fastvector<SCondition>` once and returns it.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName = scfa::STR_Printf("fastvector<%s>", scfa::RTypeOf<moho::SCondition>()->GetName());
      return sName.c_str();
    }

    /**
     * Formats inherited lexical text and appends current fastvector size.
     */
    [[nodiscard]] fa::string GetLexical(
      const scfa::RRef& ref
    ) const override
    {
      const fa::string base = scfa::RType::GetLexical(ref);
      return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
    }

    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override
    {
      return this;
    }

    /**
     * Inverse of `Serialize`: reads the element count through `ReadArchive::ReadUInt`, sizes the
     * `fastvector<SCondition>` lane to it with a default-constructed fill element.
     */
    static void Deserialize(
      scfa::ReadArchive* archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      auto& vec = *static_cast<scfa::fastvector_n<moho::SCondition, 2>*>(objectPtr);
      unsigned int count = 0;
      archive->ReadCount(&count);

      const moho::SCondition fill{};
      vec.Resize(static_cast<std::size_t>(count), fill);

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (unsigned int i = 0; i < count; ++i) {
        archive->Read(moho::SCondition::StaticGetClass(), &vec[i], owner);
      }
    }

    /**
     * Serializes one `fastvector<SCondition>` lane by writing element count and
     * then each `SCondition` payload through reflected write callbacks.
     */
    static void Serialize(
      scfa::WriteArchive* archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      auto& vec = *static_cast<scfa::fastvector_n<moho::SCondition, 2>*>(objectPtr);
      const unsigned int count = static_cast<unsigned int>(vec.size());
      archive->WriteUInt(count);

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (unsigned int i = 0; i < count; ++i) {
        archive->Write(moho::SCondition::StaticGetClass(), &vec[i], owner);
      }
    }

    void Init() override
    {
      size_ = sizeof(scfa::core::FastVectorInline<moho::SCondition>);
      version_ = 1;
      serLoadFunc_ = &RFastVectorSConditionTypeInfo::Deserialize;
      serSaveFunc_ = &RFastVectorSConditionTypeInfo::Serialize;
    }

    scfa::RRef SubscriptIndex(
      void* const obj,
      const int ind
    ) const override
    {
      scfa::RRef out{};
      out.mType = moho::SCondition::StaticGetClass();

      if (!obj || ind < 0) {
        return out;
      }

      auto& vec = *static_cast<scfa::fastvector_n<moho::SCondition, 2>*>(obj);
      if (vec.Data() == nullptr || static_cast<std::size_t>(ind) >= vec.size()) {
        return out;
      }

      out.mObj = &vec[static_cast<std::size_t>(ind)];
      return out;
    }

    size_t GetCount(
      void* const obj
    ) const override
    {
      if (!obj) {
        return 0u;
      }

      auto& vec = *static_cast<scfa::fastvector_n<moho::SCondition, 2>*>(obj);
      return vec.size();
    }

    /**
     * Resizes one reflected `fastvector<SCondition>` lane and value-initializes
     * appended elements.
     */
    void SetCount(
      void* const obj,
      const int count
    ) const override
    {
      if (!obj || count < 0) {
        return;
      }

      auto& vec = *static_cast<scfa::fastvector_n<moho::SCondition, 2>*>(obj);
      const moho::SCondition fill{};
      vec.Resize(static_cast<unsigned int>(count), fill);
    }
  };

  using UnitBlueprintWeightMap = moho::ArmyBlueprintStatTree;
  using StringToArmyStatItemMap = decltype(moho::CArmyStats::mNameIndex);

  /**
   * Clears destination storage, then reads `count` serialized
   * `RUnitBlueprint* -> float` lanes from the archive.
   */
  void DeserializeUnitBlueprintWeightMap(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (archive == nullptr || objectPtr == 0) {
      return;
    }

    auto* const destination = static_cast<UnitBlueprintWeightMap*>(objectPtr);
    unsigned int count = 0u;
    archive->ReadCount(&count);
    destination->clear();

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int index = 0u; index < count; ++index) {
      moho::RUnitBlueprint* blueprint = nullptr;
      float value = 0.0f;
      archive->ReadPointer(&blueprint, &owner);
      archive->ReadFloat(&value);
      destination->insert(std::make_pair(blueprint, value));
    }
  }

  /**
   * Writes map size followed by each `RUnitBlueprint* -> float` pair in
   * map-order.
   */
  void SerializeUnitBlueprintWeightMap(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (archive == nullptr) {
      return;
    }

    const auto* const source = static_cast<const UnitBlueprintWeightMap*>(objectPtr);
    const unsigned int count = source != nullptr ? static_cast<unsigned int>(source->size()) : 0u;
    archive->WriteUInt(count);
    if (source == nullptr) {
      return;
    }

    // By the blueprints' numbers, not by their addresses: the same state gives the same bytes on every computer.
    fa::vector<std::pair<UnitBlueprintWeightMap::key_type, float>> entries;
    entries.reserve(source->size());
    for (const auto& entry : *source) {
      entries.push_back(std::pair<UnitBlueprintWeightMap::key_type, float>(entry.first, entry.second));
    }
    fa::sort(entries.data(), entries.data() + entries.size(), [](const auto& lhs, const auto& rhs) {
      return rhs.first != nullptr &&
        (lhs.first == nullptr || lhs.first->mBlueprintOrdinal < rhs.first->mBlueprintOrdinal);
    });

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (const auto& entry : entries) {
      archive->WritePointer(entry.first, scfa::TrackedPointerState::Unowned, owner);
      archive->WriteFloat(entry.second);
    }
  }

  /**
   * Clears destination storage, then reads `count` serialized `string -> CArmyStatItem*` lanes from the archive. Paired
   * with the save lane below, which the same `Init` installs as `serSaveFunc_`.
   */
  void DeserializeStringArmyStatItemMap(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (archive == nullptr || objectPtr == 0) {
      return;
    }

    auto* const destination = static_cast<StringToArmyStatItemMap*>(objectPtr);
    unsigned int count = 0u;
    archive->ReadCount(&count);
    destination->clear();

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int index = 0u; index < count; ++index) {
      fa::string key{};
      moho::CArmyStatItem* value = nullptr;
      archive->ReadString(&key);
      archive->ReadPointer(&value, &owner);
      destination->insert(std::make_pair(key, value));
    }
  }

  /**
   * Writes map size followed by each `string -> CArmyStatItem*` pair in
   * map-order.
   */
  void SerializeStringArmyStatItemMap(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (archive == nullptr) {
      return;
    }

    const auto* const source = static_cast<const StringToArmyStatItemMap*>(objectPtr);
    const unsigned int count = source != nullptr ? static_cast<unsigned int>(source->size()) : 0u;
    archive->WriteUInt(count);
    if (source == nullptr) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (const auto& entry : *source) {
      archive->WriteString(const_cast<fa::string*>(&entry.first));

      scfa::RRef pointerRef{};
      scfa::RRef_CArmyStatItem(&pointerRef, entry.second);
      scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, owner);
    }
  }

  /**
   * Locks one `Stats<CArmyStatItem>` lane, reads an owned root pointer from
   * archive, swaps it into `mItem`, and deletes the previous root.
   */
  void DeserializeStatsCArmyStatItemOwnedRootLane(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    int,
    scfa::RRef*
  )
  {
    auto* const stats = static_cast<moho::Stats<moho::CArmyStatItem>*>(objectPtr);
    if (archive == nullptr || stats == nullptr) {
      return;
    }

    fa::mutex::scoped_lock lock(stats->mLock);
    moho::CArmyStatItem* loadedRoot = nullptr;
    const scfa::RRef owner{};
    archive->ReadPointerOwned(&loadedRoot, &owner);

    stats->mItem.reset(loadedRoot);
  }

  /**
   * Writes the root stat item as an owned pointer with no owner, under the stats lock: `RRef_CArmyStatItem`, then
   * `WriteRawPointer` with state 2. The load half above takes the same lock.
   */
  void SerializeStatsCArmyStatItemOwnedRoot(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const stats = static_cast<moho::Stats<moho::CArmyStatItem>*>(objectPtr);
    fa::mutex::scoped_lock lock(stats->mLock);
    archive->WritePointer(stats->mItem.get(), scfa::TrackedPointerState::Owned, scfa::RRef{});
  }

  /**
   * Allocates one `Stats<CArmyStatItem>`, wraps it in typed `RRef`, and
   * publishes it as an unowned serializer construct result.
   */
  void ConstructStatsCArmyStatItemForSerializer(
    scfa::ReadArchive* const,
    const int,
    scfa::RRef* const,
    scfa::SerConstructResult* const constructResult
  )
  {
    auto* const stats = new moho::Stats<moho::CArmyStatItem>();
    if (constructResult == nullptr) {
      SCFA_NONVIRTUAL_DESTROY(delete stats);
      return;
    }

    scfa::RRef statsRef{};
    statsRef = scfa::MakeRRef<moho::Stats<moho::CArmyStatItem>>(stats);
    constructResult->SetUnowned(statsRef, 0u);
  }

  /**
   * Destroys one `Stats<CArmyStatItem>` object and releases its storage when
   * the pointer is non-null.
   */
  void DeleteStatsCArmyStatItemOwnedObject(
    void* const object
  )
  {
    SCFA_NONVIRTUAL_DESTROY(delete static_cast<moho::Stats<moho::CArmyStatItem>*>(object));
  }

  class RMapUnitBlueprintFloatTypeInfo final : public scfa::RType
  {
  public:
    RMapUnitBlueprintFloatTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(UnitBlueprintWeightMap), this);
    }

    ~RMapUnitBlueprintFloatTypeInfo() override = default;

    /**
     * Builds `map<RUnitBlueprint*,float>` once from the key/value RTTI names
     * and returns it. The key is `RUnitBlueprint::GetPointerType()`.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName = scfa::STR_Printf(
        "map<%s,%s>", moho::RUnitBlueprint::GetPointerType()->GetName(), scfa::LookupRType(typeid(float))->GetName()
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
      const auto* const map = static_cast<const UnitBlueprintWeightMap*>(ref.mObj);
      const int size = map ? static_cast<int>(map->size()) : 0;
      return scfa::STR_Printf("%s, size=%d", base.c_str(), size);
    }

    /**
     * Sets reflected map storage size/version lanes.
     */
    void Init() override
    {
      size_ = sizeof(UnitBlueprintWeightMap);
      version_ = 1;
      serLoadFunc_ = &DeserializeUnitBlueprintWeightMap;
      serSaveFunc_ = &SerializeUnitBlueprintWeightMap;
    }
  };

  class StatsCArmyStatItemTypeInfo final : public scfa::RType
  {
  public:
    StatsCArmyStatItemTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(moho::Stats<moho::CArmyStatItem>), this);
    }

    ~StatsCArmyStatItemTypeInfo() override = default;

    /**
     * Builds `Stats<CArmyStatItem>` once and returns it.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName = scfa::STR_Printf("Stats<%s>", moho::CArmyStatItem::StaticGetClass()->GetName());
      return sName.c_str();
    }

    void Init() override
    {
      size_ = sizeof(moho::Stats<moho::CArmyStatItem>);
      version_ = 1;
      serLoadFunc_ = &DeserializeStatsCArmyStatItemOwnedRootLane;
      serSaveFunc_ = &SerializeStatsCArmyStatItemOwnedRoot;
      serConstructFunc_ = &ConstructStatsCArmyStatItemForSerializer;
      deleteFunc_ = &DeleteStatsCArmyStatItemOwnedObject;
    }
  };

  class RMapStringArmyStatItemPtrTypeInfo final : public scfa::RType
  {
  public:
    RMapStringArmyStatItemPtrTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(StringToArmyStatItemMap), this);
    }

    ~RMapStringArmyStatItemPtrTypeInfo() override = default;

    /**
     * Builds `map<std::string,CArmyStatItem*>` once from the key/value RTTI names and returns it. The key is the engine
     * ABI string type (see RMapStringFloatTypeInfo.cpp); the value is `CArmyStatItem::GetPointerType()`.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName = scfa::STR_Printf(
        "map<%s,%s>", scfa::LookupRType(typeid(fa::string))->GetName(), moho::CArmyStatItem::GetPointerType()->GetName()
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
      const auto* const map = static_cast<const StringToArmyStatItemMap*>(ref.mObj);
      const int size = map ? static_cast<int>(map->size()) : 0;
      return scfa::STR_Printf("%s, size=%d", base.c_str(), size);
    }

    /**
     * Sets reflected map storage size/version lanes.
     */
    void Init() override
    {
      size_ = sizeof(StringToArmyStatItemMap);
      version_ = 1;
      serLoadFunc_ = &DeserializeStringArmyStatItemMap;
      serSaveFunc_ = &SerializeStringArmyStatItemMap;
    }
  };

  ETriggerOperatorTypeInfo gETriggerOperatorTypeInfo;

  /**
   * The self-registering `PrimitiveSerHelper<ETriggerOperator,int>` instantiation: it default-constructs
   * `scfa::SerHelperBase` and installs its vtable, and the template's own destructor covers the `atexit` unlink.
   * Its vtable slot 0 is shared with a dead `SerSaveLoadHelper<ETriggerOperator>` sibling vtable, the same
   * shared-body pattern documented on `PrimitiveSerHelper` for ESquadClass/EThreatType/EScrollType.
   */
  scfa::PrimitiveSerHelper<moho::ETriggerOperator, int> gETriggerOperatorPrimitiveSerializer;

  SConditionTypeInfo gSConditionTypeInfo;
  STriggerTypeInfo gSTriggerTypeInfo;

  RFastVectorSConditionTypeInfo gFastVectorSConditionTypeInfo;
  scfa::RSharedPointerType<moho::STrigger> gSharedPointerSTriggerTypeInfo;
  /**
   * `scfa::RListType<boost::shared_ptr<moho::STrigger>>` (the trigger lists):
   */
  scfa::RListType<std::shared_ptr<moho::STrigger>> gListSharedPtrSTriggerTypeInfo;
  RMapUnitBlueprintFloatTypeInfo gMapUnitBlueprintFloatTypeInfo;
  StatsCArmyStatItemTypeInfo gStatsCArmyStatItemTypeInfo;
  RMapStringArmyStatItemPtrTypeInfo gMapStringArmyStatItemPtrTypeInfo;

  std::string gDesktopPath;

  [[nodiscard]] scfa::RType* GetFastVectorSConditionTypeInfo()
  {
    return &gFastVectorSConditionTypeInfo;
  }

  [[nodiscard]] scfa::RType* GetSharedPtrSTriggerTypeInfo()
  {
    return &gSharedPointerSTriggerTypeInfo;
  }

  [[nodiscard]] scfa::RType* GetMapUnitBlueprintFloatTypeInfo()
  {
    return &gMapUnitBlueprintFloatTypeInfo;
  }

  [[nodiscard]] scfa::RType* GetStatsCArmyStatItemTypeInfo()
  {
    return &gStatsCArmyStatItemTypeInfo;
  }

  [[nodiscard]] scfa::RType* GetMapStringArmyStatItemPtrTypeInfo()
  {
    return &gMapStringArmyStatItemPtrTypeInfo;
  }

} // namespace

namespace moho
{
  void register_ETriggerOperatorTypeInfo()
  {
    (void)gETriggerOperatorTypeInfo;
  }

  /**
   * Forces the self-registering `scfa::PrimitiveSerHelper<ETriggerOperator, int>` global to link in.
   */
  void register_ETriggerOperatorPrimitiveSerializer()
  {
    (void)gETriggerOperatorPrimitiveSerializer;
  }

  void register_SConditionTypeInfo()
  {
    (void)gSConditionTypeInfo;
  }

  void register_STriggerTypeInfo()
  {
    (void)gSTriggerTypeInfo;
  }

  void register_desktop_path_string()
  {
    gDesktopPath.clear();
  }

  void register_fastvector_SCondition_type()
  {
    (void)GetFastVectorSConditionTypeInfo();
  }

  void register_shared_ptr_STrigger_type()
  {
    (void)GetSharedPtrSTriggerTypeInfo();
  }

  void register_map_RUnitBlueprintFloat_type()
  {
    (void)GetMapUnitBlueprintFloatTypeInfo();
  }

  void register_stats_CArmyStatItem_type()
  {
    (void)GetStatsCArmyStatItemTypeInfo();
  }

  void register_map_StringCArmyStatItemPtr_type()
  {
    (void)GetMapStringArmyStatItemPtrTypeInfo();
  }
} // namespace moho

namespace
{
  struct SConditionTriggerBootstrap
  {
    SConditionTriggerBootstrap()
    {
      moho::register_ETriggerOperatorTypeInfo();
      moho::register_ETriggerOperatorPrimitiveSerializer();
      moho::register_SConditionTypeInfo();
      moho::register_STriggerTypeInfo();
      moho::register_desktop_path_string();
      moho::register_fastvector_SCondition_type();
      moho::register_shared_ptr_STrigger_type();
      moho::register_map_RUnitBlueprintFloat_type();
      moho::register_stats_CArmyStatItem_type();
      moho::register_map_StringCArmyStatItemPtr_type();
    }
  };

  SConditionTriggerBootstrap gSConditionTriggerBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_ETriggerOperatorTypeInfo_61eef0,
  moho::register_ETriggerOperatorTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_SConditionTypeInfo_61eef0,
  moho::register_SConditionTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_STriggerTypeInfo_61eef0,
  moho::register_STriggerTypeInfo
)
