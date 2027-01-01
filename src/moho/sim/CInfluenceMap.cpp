// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/algorithms/Sort.h"
#include "CInfluenceMap.h"

#include <utility>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <stdexcept>
#include <typeinfo>
#include <vector>

#include "scfa/core/algorithms/MD5.h"
#include "moho/console/CConCommand.h"
#include "scfa/core/containers/String.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/command/SSTITarget.h"
#include "moho/console/CConAlias.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/entity/EntityDb.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/GridTraversalLine.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/Reflection.h"

namespace scfa
{
  class RMapType_uint_int final : public scfa::RType
  {
  public:
    ~RMapType_uint_int() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Formats inherited map lexical text with current element count.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    /**
     * Initializes map reflection metadata and binds typed archive callbacks.
     */
    void Init() override;
  };

  class RMapType_uint_InfluenceMapEntry final : public scfa::RType
  {
  public:
    ~RMapType_uint_InfluenceMapEntry() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Formats inherited map lexical text with current element count.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    /**
     * Initializes map reflection metadata and binds typed archive callbacks.
     */
    void Init() override;
  };

  class RVectorType_InfluenceGrid final : public scfa::RType, public scfa::RIndexed
  {
  public:
    ~RVectorType_InfluenceGrid() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Formats inherited vector lexical text with current `InfluenceGrid` count.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    /**
     * Returns the `scfa::RIndexed` subobject, or null for a null object.
     */
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    void Init() override;

    /**
     * Wraps `&vec[ind]` (stride 0x8C) as one `scfa::RRef_InfluenceGrid` reference.
     */
    [[nodiscard]] scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    /**
     * Returns `(last - first) / sizeof(InfluenceGrid)`, or 0 for an empty lane.
     */
    [[nodiscard]] std::size_t GetCount(void* obj) const override;

    /**
     * Resizes the reflected `vector<InfluenceGrid>` to `count`, filling any
     * appended cells with a default-constructed `InfluenceGrid`.
     */
    void SetCount(void* obj, int count) const override;
  };

  class RVectorType_SThreat final : public scfa::RType, public scfa::RIndexed
  {
  public:
    ~RVectorType_SThreat() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Formats inherited vector lexical text with current `SThreat` count.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    /**
     * Returns the `scfa::RIndexed` subobject, or null for a null object.
     */
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    void Init() override;

    /**
     * Wraps `&vec[ind]` (stride 0x38) as one `scfa::RRef_SThreat` reference.
     */
    [[nodiscard]] scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    /**
     * Returns `(last - first) / sizeof(SThreat)`, or 0 for an empty lane.
     */
    [[nodiscard]] std::size_t GetCount(void* obj) const override;

    /**
     * Resizes the reflected `vector<SThreat>` to `count`, filling any appended
     * cells with a zeroed `SThreat`.
     */
    void SetCount(void* obj, int count) const override;
  };
} // namespace scfa

namespace
{
  using UIntIntMap = fa::map<std::uint32_t, int>;
  using UIntInfluenceMapEntryMap = fa::map<std::uint32_t, moho::InfluenceMapEntry>;
  using InfluenceGridVector = fa::vector<moho::InfluenceGrid>;
  using SThreatVector = fa::vector<moho::SThreat>;
  using InfluenceEntryIterator = decltype(moho::InfluenceGrid::entries)::iterator;

  template <class TMap>
  [[nodiscard]] std::size_t CountLegacyMapElements(
    const void* const object
  ) noexcept
  {
    if (object == nullptr) {
      return 0u;
    }

    return static_cast<const TMap*>(object)->size();
  }

  template <class TValue>
  [[nodiscard]] std::size_t CountLegacyVectorElements(
    const void* const object
  ) noexcept
  {
    if (object == nullptr) {
      return 0u;
    }

    const auto* const vector = static_cast<const fa::vector<TValue>*>(object);
    return vector->size();
  }

  [[nodiscard]] float DecayThreatLane(
    const float value,
    const float decay
  ) noexcept
  {
    if (value <= 0.0f) {
      return value;
    }

    float candidate = value + decay;
    if (candidate > 0.0f) {
      candidate = 0.0f;
    }

    const float reduced = value - decay;
    if (reduced > candidate) {
      candidate = reduced;
    }

    return candidate;
  }

  [[nodiscard]] bool IsAlliedOrSameArmy(
    const moho::CArmyImpl* const owner,
    const moho::CArmyImpl* const source
  ) noexcept
  {
    if (!owner || !source) {
      return false;
    }

    if (owner == source) {
      return true;
    }

    if (source->mConstDat.mArmyIndex < 0) {
      return false;
    }

    return owner->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(source->mConstDat.mArmyIndex));
  }

  [[nodiscard]] scfa::RType* CachedUIntType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(unsigned int));
      if (!type) {
        type = scfa::REF_FindTypeNamed("unsigned int");
      }
      if (!type) {
        type = scfa::REF_FindTypeNamed("uint");
      }
    }
    return type;
  }

  [[nodiscard]] scfa::RType* CachedIntType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(int));
      if (!type) {
        type = scfa::REF_FindTypeNamed("int");
      }
    }
    return type;
  }

  /**
   * Loads one `map<unsigned int,int>` payload from archive lanes.
   */
  void LoadUIntIntMap(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    auto* const mapObject = static_cast<UIntIntMap*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(mapObject != nullptr);
    if (!archive || !mapObject) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    mapObject->clear();
    for (unsigned int i = 0; i < count; ++i) {
      unsigned int key = 0;
      int value = 0;
      archive->ReadUInt(&key);
      archive->ReadInt(&value);
      mapObject->insert(std::make_pair(key, value));
    }
  }

  /**
   * Saves one `map<unsigned int,int>` payload into archive lanes.
   */
  void SaveUIntIntMap(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    const auto* const mapObject = static_cast<const UIntIntMap*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(mapObject != nullptr);
    if (!archive || !mapObject) {
      return;
    }

    archive->WriteUInt(static_cast<unsigned int>(mapObject->size()));
    for (auto it = mapObject->begin(); it != mapObject->end(); ++it) {
      archive->WriteUInt(it->first);
      archive->WriteInt(it->second);
    }
  }

  /**
   * Loads one `map<unsigned int,InfluenceMapEntry>` payload from archive lanes.
   */
  void LoadUIntInfluenceMapEntryMap(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    auto* const mapObject = static_cast<UIntInfluenceMapEntryMap*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(mapObject != nullptr);
    if (!archive || !mapObject) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    mapObject->clear();
    scfa::RType* const valueType = scfa::CachedLookup<moho::InfluenceMapEntry>(moho::InfluenceMapEntry::sType);
    SCFA_ASSERT(valueType != nullptr);
    if (!valueType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      unsigned int key = 0;
      moho::InfluenceMapEntry value{};
      archive->ReadUInt(&key);
      archive->Read(valueType, &value, owner);
      mapObject->insert(std::make_pair(key, value));
    }
  }

  /**
   * Saves one `map<unsigned int,InfluenceMapEntry>` payload into archive lanes.
   */
  void SaveUIntInfluenceMapEntryMap(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    const auto* const mapObject = static_cast<const UIntInfluenceMapEntryMap*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(mapObject != nullptr);
    if (!archive || !mapObject) {
      return;
    }

    archive->WriteUInt(static_cast<unsigned int>(mapObject->size()));

    scfa::RType* const valueType = scfa::CachedLookup<moho::InfluenceMapEntry>(moho::InfluenceMapEntry::sType);
    SCFA_ASSERT(valueType != nullptr);
    if (!valueType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (auto it = mapObject->begin(); it != mapObject->end(); ++it) {
      archive->WriteUInt(it->first);
      archive->Write(valueType, &(it->second), owner);
    }
  }

  // AdvanceInfluenceEntryIterator above is the real body, used directly by
  // EraseInfluenceEntryAndAdvance and DestroyInfluenceEntryRange below (both
  // confirmed real via multiple binary callers).

  // AdvanceBlipCellIterator above is the real body, used directly by
  // EraseBlipCellRange below (confirmed real via multiple binary callers).

  /**
   * Loads one reflected `vector<InfluenceGrid>` payload from archive lanes. The destination's previous buffer is
   * destroyed and freed afterwards, by the scratch vector's scope-exit teardown.
   */
  void LoadInfluenceGridVectorArchive(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    auto* const vectorObject = static_cast<InfluenceGridVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(vectorObject != nullptr);
    if (!archive || !vectorObject) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    // Instantiates `fa::vector<InfluenceGrid>::reserve`.
    InfluenceGridVector loaded;
    loaded.reserve(count);

    for (unsigned int i = 0; i < count; ++i) {
      moho::InfluenceGrid element;

      scfa::RType* const valueType = scfa::CachedLookup<moho::InfluenceGrid>(moho::InfluenceGrid::sType);
      SCFA_ASSERT(valueType != nullptr);

      const scfa::RRef elementOwner{};
      archive->Read(valueType, &element, elementOwner);

      loaded.push_back(element);
    }

    vectorObject->swap(loaded);
  }

  /**
   * Serializes one reflected `vector<InfluenceGrid>` payload by writing count
   * and then each `InfluenceGrid` element lane.
   */
  void SaveInfluenceGridVectorArchive(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    const auto* const vectorObject = static_cast<const InfluenceGridVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const unsigned int count = vectorObject != nullptr ? static_cast<unsigned int>(vectorObject->size()) : 0u;
    archive->WriteUInt(count);
    if (count == 0u || vectorObject == nullptr) {
      return;
    }

    scfa::RType* const valueType = scfa::CachedLookup<moho::InfluenceGrid>(moho::InfluenceGrid::sType);
    SCFA_ASSERT(valueType != nullptr);
    if (!valueType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(valueType, const_cast<moho::InfluenceGrid*>(&(*vectorObject)[static_cast<std::size_t>(i)]), owner);
    }
  }

  /**
   * Load mirror of `SaveSThreatVectorArchive`: reads the element count, reserves, then reads that many reflected
   * `SThreat` values and replaces the destination vector's contents.
   */
  void LoadSThreatVectorArchive(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const vectorObject = static_cast<SThreatVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(vectorObject != nullptr);
    if (!archive || !vectorObject) {
      return;
    }

    unsigned int count = 0u;
    archive->ReadCount(&count);

    SThreatVector loaded{};
    loaded.reserve(static_cast<std::size_t>(count));

    scfa::RType* const valueType = scfa::CachedLookup<moho::SThreat>(moho::SThreat::sType);
    SCFA_ASSERT(valueType != nullptr);
    if (!valueType) {
      return;
    }

    for (unsigned int i = 0u; i < count; ++i) {
      moho::SThreat value{};
      const scfa::RRef elementOwner{};
      archive->Read(valueType, &value, elementOwner);
      loaded.push_back(value);
    }

    *vectorObject = loaded;
  }

  /**
   * Serializes one reflected `vector<SThreat>` payload by writing count and
   * then each threat-element lane.
   */
  void SaveSThreatVectorArchive(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    const auto* const vectorObject = static_cast<const SThreatVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const unsigned int count = vectorObject != nullptr ? static_cast<unsigned int>(vectorObject->size()) : 0u;
    archive->WriteUInt(count);
    if (count == 0u || vectorObject == nullptr) {
      return;
    }

    scfa::RType* const valueType = scfa::CachedLookup<moho::SThreat>(moho::SThreat::sType);
    SCFA_ASSERT(valueType != nullptr);
    if (!valueType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(valueType, const_cast<moho::SThreat*>(&(*vectorObject)[static_cast<std::size_t>(i)]), owner);
    }
  }

  /**
   * Returns one lower-bound iterator in `grid.entries` for `entityId`.
   */
  [[nodiscard]] InfluenceEntryIterator FindInfluenceEntryLowerBoundByEntityId(
    moho::InfluenceGrid& grid,
    const std::uint32_t entityId
  )
  {
    return grid.entries.lower_bound(entityId);
  }

  /**
   * Finds the exact `InfluenceMapEntry` for one entity id using the ordered
   * map lookup lane.
   */
  template <class TEntries>
  [[nodiscard]] auto FindInfluenceMapEntry(
    TEntries& entries,
    const std::uint32_t entityId
  )
  {
    auto it = entries.lower_bound(entityId);
    if (it == entries.end() || it->first != entityId) {
      return entries.end();
    }

    return it;
  }

} // namespace

/**
 * Builds `map<unsigned int,int>` once and returns it.
 */
const char* scfa::RMapType_uint_int::GetName() const
{
  static const fa::string sName =
    scfa::STR_Printf("map<%s,%s>", CachedUIntType()->GetName(), CachedIntType()->GetName());
  return sName.c_str();
}

/**
 * Formats inherited map lexical text with current element count.
 */
fa::string scfa::RMapType_uint_int::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf(
    "%s, size=%d", base.c_str(), static_cast<int>(CountLegacyMapElements<fa::map<unsigned int, int>>(ref.mObj))
  );
}

/**
 * Initializes map reflection metadata and binds typed archive callbacks.
 */
void scfa::RMapType_uint_int::Init()
{
  size_ = sizeof(fa::map<unsigned int, int>);
  version_ = 1;
  serLoadFunc_ = &LoadUIntIntMap;
  serSaveFunc_ = &SaveUIntIntMap;
}

/**
 * Builds `map<unsigned int,InfluenceMapEntry>` once and returns it.
 */
const char* scfa::RMapType_uint_InfluenceMapEntry::GetName() const
{
  static const fa::string sName = scfa::STR_Printf(
    "map<%s,%s>",
    CachedUIntType()->GetName(),
    scfa::CachedLookup<moho::InfluenceMapEntry>(moho::InfluenceMapEntry::sType)->GetName()
  );
  return sName.c_str();
}

/**
 * Formats inherited map lexical text with current element count.
 */
fa::string scfa::RMapType_uint_InfluenceMapEntry::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf(
    "%s, size=%d",
    base.c_str(),
    static_cast<int>(CountLegacyMapElements<fa::map<unsigned int, moho::InfluenceMapEntry>>(ref.mObj))
  );
}

/**
 * Initializes map reflection metadata and binds typed archive callbacks.
 */
void scfa::RMapType_uint_InfluenceMapEntry::Init()
{
  size_ = sizeof(fa::map<unsigned int, moho::InfluenceMapEntry>);
  version_ = 1;
  serLoadFunc_ = &LoadUIntInfluenceMapEntryMap;
  serSaveFunc_ = &SaveUIntInfluenceMapEntryMap;
}

/**
 * Constructs/preregisters RTTI metadata for `std::map<std::uint32_t,int>`.
 */
[[nodiscard]] scfa::RType* preregister_RMapType_uint_int()
{
  static scfa::RMapType_uint_int typeInfo;
  scfa::PreRegisterRType(typeid(UIntIntMap), &typeInfo);
  return &typeInfo;
}

/**
 * Constructs/preregisters RTTI metadata for
 * `std::map<std::uint32_t,moho::InfluenceMapEntry>`.
 */
[[nodiscard]] scfa::RType* preregister_RMapType_uint_InfluenceMapEntry()
{
  static scfa::RMapType_uint_InfluenceMapEntry typeInfo;
  scfa::PreRegisterRType(typeid(UIntInfluenceMapEntryMap), &typeInfo);
  return &typeInfo;
}

/**
 * Constructs/preregisters RTTI metadata for `std::vector<moho::InfluenceGrid>`.
 */
[[nodiscard]] scfa::RType* preregister_RVectorType_InfluenceGrid()
{
  static scfa::RVectorType_InfluenceGrid typeInfo;
  scfa::PreRegisterRType(typeid(InfluenceGridVector), &typeInfo);
  return &typeInfo;
}

/**
 * Constructs/preregisters RTTI metadata for `std::vector<moho::SThreat>`.
 */
[[nodiscard]] scfa::RType* preregister_RVectorType_SThreat()
{
  static scfa::RVectorType_SThreat typeInfo;
  scfa::PreRegisterRType(typeid(SThreatVector), &typeInfo);
  return &typeInfo;
}

/**
 * Builds `vector<InfluenceGrid>` once and returns it.
 */
const char* scfa::RVectorType_InfluenceGrid::GetName() const
{
  static const fa::string sName =
    scfa::STR_Printf("vector<%s>", scfa::CachedLookup<moho::InfluenceGrid>(moho::InfluenceGrid::sType)->GetName());
  return sName.c_str();
}

/**
 * Formats inherited vector lexical text with current `InfluenceGrid` count.
 */
fa::string scfa::RVectorType_InfluenceGrid::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf(
    "%s, size=%d", base.c_str(), static_cast<int>(CountLegacyVectorElements<moho::InfluenceGrid>(ref.mObj))
  );
}

/**
 * Registers `sizeof(vector<InfluenceGrid>)`, version 1, and the archive
 * load/save callbacks.
 */
void scfa::RVectorType_InfluenceGrid::Init()
{
  size_ = sizeof(fa::vector<moho::InfluenceGrid>);
  version_ = 1;
  serLoadFunc_ = &LoadInfluenceGridVectorArchive;
  serSaveFunc_ = &SaveInfluenceGridVectorArchive;
}

/**
 * Returns the `scfa::RIndexed` subobject.
 */
const scfa::RIndexed* scfa::RVectorType_InfluenceGrid::IsIndexed() const
{
  return this;
}

/**
 * Forms `&vec[ind]` as `first + ind * 0x8C` and wraps it as one
 * `scfa::RRef_InfluenceGrid` reference, returned by value.
 */
scfa::RRef scfa::RVectorType_InfluenceGrid::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<InfluenceGridVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(storage != nullptr && static_cast<std::size_t>(ind) < storage->size());

  scfa::RRef out{};
  if (!storage || ind < 0) {
    out = scfa::MakeRRef<moho::InfluenceGrid>(nullptr);
    return out;
  }

  out = scfa::MakeRRef<moho::InfluenceGrid>(&(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

/**
 * Returns `(last - first) / 0x8C`, short-circuiting to 0 when the lane has no
 * storage.
 */
std::size_t scfa::RVectorType_InfluenceGrid::GetCount(
  void* const obj
) const
{
  if (!obj) {
    return 0u;
  }

  return static_cast<const InfluenceGridVector*>(obj)->size();
}

/**
 * Default-constructs one `moho::InfluenceGrid` in the caller frame and resizes the reflected `vector<InfluenceGrid>` to
 * `count` with that grid as the fill value, passing it by value to the resize lane.
 */
void scfa::RVectorType_InfluenceGrid::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<InfluenceGridVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count), moho::InfluenceGrid{});
}

/**
 * Builds `vector<SThreat>` once and returns it.
 */
const char* scfa::RVectorType_SThreat::GetName() const
{
  static const fa::string sName =
    scfa::STR_Printf("vector<%s>", scfa::CachedLookup<moho::SThreat>(moho::SThreat::sType)->GetName());
  return sName.c_str();
}

/**
 * Formats inherited vector lexical text with current `SThreat` count.
 */
fa::string scfa::RVectorType_SThreat::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf(
    "%s, size=%d", base.c_str(), static_cast<int>(CountLegacyVectorElements<moho::SThreat>(ref.mObj))
  );
}

void scfa::RVectorType_SThreat::Init()
{
  size_ = sizeof(SThreatVector);
  version_ = 1;
  serLoadFunc_ = &LoadSThreatVectorArchive;
  serSaveFunc_ = &SaveSThreatVectorArchive;
}

/**
 * Returns the `scfa::RIndexed` subobject.
 */
const scfa::RIndexed* scfa::RVectorType_SThreat::IsIndexed() const
{
  return this;
}

/**
 * Forms `&vec[ind]` as `first + ind * 0x38` and wraps it as one
 * `scfa::RRef_SThreat` reference, returned by value.
 */
scfa::RRef scfa::RVectorType_SThreat::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<SThreatVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(storage != nullptr && static_cast<std::size_t>(ind) < storage->size());

  scfa::RRef out{};
  if (!storage || ind < 0) {
    out = scfa::MakeRRef<moho::SThreat>(nullptr);
    return out;
  }

  out = scfa::MakeRRef<moho::SThreat>(&(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

/**
 * Returns `(last - first) / 0x38`, short-circuiting to 0 when the lane has no
 * storage.
 */
std::size_t scfa::RVectorType_SThreat::GetCount(
  void* const obj
) const
{
  if (!obj) {
    return 0u;
  }

  return static_cast<const SThreatVector*>(obj)->size();
}

void scfa::RVectorType_SThreat::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<SThreatVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count), moho::SThreat{});
}

namespace moho
{
  scfa::RType* SThreat::sType = nullptr;
  scfa::RType* InfluenceMapEntry::sType = nullptr;
  scfa::RType* InfluenceGrid::sType = nullptr;
  scfa::RType* CInfluenceMap::sType = nullptr;

  scfa::RType* SThreat::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(SThreat));
    }
    return sType;
  }

  scfa::RType* InfluenceMapEntry::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(InfluenceMapEntry));
    }
    return sType;
  }

  scfa::RType* InfluenceGrid::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(InfluenceGrid));
    }
    return sType;
  }

  scfa::RType* CInfluenceMap::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CInfluenceMap));
    }
    return sType;
  }

  moho::CConAlias gConAlias_imap_debug("imap_debug", "Toggle influence map debug info.", "DoSimCommand imap_debug");

  TSimConVar<bool> gSimConVar_imap_debug(false, "imap_debug", false);

  moho::CConAlias gConAlias_imap_debug_grid(
    "imap_debug_grid",
    "Toggle influence map debug grid info.",
    "DoSimCommand imap_debug_grid"
  );

  TSimConVar<bool> gSimConVar_imap_debug_grid(false, "imap_debug_grid", false);

  moho::CConAlias gConAlias_imap_debug_path_graph(
    "imap_debug_path_graph",
    "Toggle map hints path graph.",
    "DoSimCommand imap_debug_path_graph"
  );

  TSimConVar<bool> gSimConVar_imap_debug_path_graph(false, "imap_debug_path_graph", false);

  moho::CConAlias gConAlias_imap_debug_grid_type(
    "imap_debug_grid_type",
    "Set influence map debug grid threat type.",
    "DoSimCommand imap_debug_grid_type"
  );

  TSimConVar<int> gSimConVar_imap_debug_grid_type(false, "imap_debug_grid_type", 0);

  moho::CConAlias gConAlias_imap_debug_grid_army(
    "imap_debug_grid_army",
    "Set influence map debug grid for which army threat type.",
    "DoSimCommand imap_debug_grid_army"
  );

  TSimConVar<int> gSimConVar_imap_debug_grid_army(false, "imap_debug_grid_army", -1);

  bool sim_ThreatBlipIndex = true;
  TConVar<bool> gTConVar_sim_ThreatBlipIndex(
    "sim_ThreatBlipIndex",
    "64-bit: a threat map finds a blip's cell and entry in a flat table instead of two tree searches (same sim).",
    &sim_ThreatBlipIndex
  );
  bool sim_ThreatZeroCells = true;
  TConVar<bool> gTConVar_sim_ThreatZeroCells(
    "sim_ThreatZeroCells",
    "64-bit: a threat map update leaves alone the per-army threat rows of a cell that its last update left all zero "
    "(same sim).",
    &sim_ThreatZeroCells
  );

  void SThreat::Clear() noexcept
  {
    overallInfluence = 0.0f;
    influenceStructures = 0.0f;
    influenceStructuresNotMex = 0.0f;
    navalInfluence = 0.0f;
    landInfluence = 0.0f;
    airInfluence = 0.0f;
    experimentalInfluence = 0.0f;
    commanderInfluence = 0.0f;
    artilleryInfluence = 0.0f;
    antiAirInfluence = 0.0f;
    antiSurfaceInfluence = 0.0f;
    antiSubInfluence = 0.0f;
    economyInfluence = 0.0f;
    unknownInfluence = 0.0f;
  }

  void SThreat::RecomputeOverall() noexcept
  {
    // Summed left to right in exactly this order.
    overallInfluence = antiSurfaceInfluence + experimentalInfluence + influenceStructuresNotMex + antiSubInfluence +
      commanderInfluence + navalInfluence + economyInfluence + artilleryInfluence + landInfluence + unknownInfluence +
      antiAirInfluence + airInfluence + influenceStructures;
  }

  void SThreat::DecayBy(
    const SThreat& decayRate
  ) noexcept
  {
    influenceStructures = DecayThreatLane(influenceStructures, decayRate.influenceStructures);
    influenceStructuresNotMex = DecayThreatLane(influenceStructuresNotMex, decayRate.influenceStructuresNotMex);
    navalInfluence = DecayThreatLane(navalInfluence, decayRate.navalInfluence);
    landInfluence = DecayThreatLane(landInfluence, decayRate.landInfluence);
    airInfluence = DecayThreatLane(airInfluence, decayRate.airInfluence);
    experimentalInfluence = DecayThreatLane(experimentalInfluence, decayRate.experimentalInfluence);
    commanderInfluence = DecayThreatLane(commanderInfluence, decayRate.commanderInfluence);
    artilleryInfluence = DecayThreatLane(artilleryInfluence, decayRate.artilleryInfluence);
    antiAirInfluence = DecayThreatLane(antiAirInfluence, decayRate.antiAirInfluence);
    antiSurfaceInfluence = DecayThreatLane(antiSurfaceInfluence, decayRate.antiSurfaceInfluence);
    antiSubInfluence = DecayThreatLane(antiSubInfluence, decayRate.antiSubInfluence);
    economyInfluence = DecayThreatLane(economyInfluence, decayRate.economyInfluence);
    unknownInfluence = DecayThreatLane(unknownInfluence, decayRate.unknownInfluence);
    RecomputeOverall();
  }

  [[nodiscard]] float SThreat::ValueByType(
    const EThreatType threatType
  ) const noexcept
  {
    // GetThreat's jump table: type N >= 2 reads lane +(N-1)*4.
    switch (threatType) {
    case THREATTYPE_Overall:
    case THREATTYPE_OverallNotAssigned:
      return overallInfluence;
    case THREATTYPE_StructuresNotMex:
      return influenceStructuresNotMex;
    case THREATTYPE_Structures:
      return influenceStructures;
    case THREATTYPE_Naval:
      return navalInfluence;
    case THREATTYPE_Air:
      return airInfluence;
    case THREATTYPE_Land:
      return landInfluence;
    case THREATTYPE_Experimental:
      return experimentalInfluence;
    case THREATTYPE_Commander:
      return commanderInfluence;
    case THREATTYPE_Artillery:
      return artilleryInfluence;
    case THREATTYPE_AntiAir:
      return antiAirInfluence;
    case THREATTYPE_AntiSurface:
      return antiSurfaceInfluence;
    case THREATTYPE_AntiSub:
      return antiSubInfluence;
    case THREATTYPE_Economy:
      return economyInfluence;
    case THREATTYPE_Unknown:
    default:
      return unknownInfluence;
    }
  }

  InfluenceGrid::InfluenceGrid()
    : entries()
    , threats()
    , threat{}
    , decay{}
  {
    threat.Clear();
    decay.Clear();
  }

  /**
   * Copy-constructs one grid from `other`: 2) `threats(other.threats)` is the `vector_SThreat::Cpy` call (allocate
   * matching storage, copy the live range).
   */
  InfluenceGrid::InfluenceGrid(
    const InfluenceGrid& other
  )
    : entries(other.entries)
    , threats(other.threats)
    , threat(other.threat)
    , decay(other.decay)
  {}

  InfluenceGrid::~InfluenceGrid()
  {
    threats.clear();
    entries.clear();
  }

  float InfluenceGrid::GetThreat(
    const EThreatType threatType,
    const int army
  ) const
  {
    if (static_cast<std::uint32_t>(threatType) > static_cast<std::uint32_t>(THREATTYPE_Unknown)) {
      return 0.0f;
    }

    // OverallNotAssigned leaves the cell's own threat out, and for one army
    // returns that army's lane as is, so a -0 stays -0.
    if (threatType == THREATTYPE_OverallNotAssigned && army >= 0) {
      const std::size_t armyIndex = static_cast<std::size_t>(army);
      return armyIndex < threats.size() ? threats[armyIndex].overallInfluence : 0.0f;
    }

    float result = (threatType == THREATTYPE_OverallNotAssigned) ? 0.0f : threat.ValueByType(threatType);

    if (army >= 0) {
      const std::size_t armyIndex = static_cast<std::size_t>(army);
      if (armyIndex < threats.size()) {
        result += threats[armyIndex].ValueByType(threatType);
      }
      return result;
    }

    for (const SThreat* it = threats.begin(); it != threats.end(); ++it) {
      result += it->ValueByType(threatType);
    }
    return result;
  }

  void InfluenceGrid::DecayInfluence()
  {
    threat.DecayBy(decay);
  }

  void InfluenceGrid::EnsureThreatSlots(
    const std::size_t armyCount
  )
  {
    threats.resize(armyCount, moho::SThreat{});
  }

  void InfluenceGrid::ClearPerArmyThreats()
  {
    for (SThreat* it = threats.begin(); it != threats.end(); ++it) {
      it->Clear();
    }
  }

  InfluenceMapEntry* InfluenceGrid::FindEntry(
    const std::uint32_t entityId
  )
  {
    const auto it = FindInfluenceEntryLowerBoundByEntityId(*this, entityId);
    if (it == entries.end()) {
      return nullptr;
    }
    if (it->first != entityId) {
      return nullptr;
    }

    return &it->second;
  }

  const InfluenceMapEntry* InfluenceGrid::FindEntry(
    const std::uint32_t entityId
  ) const
  {
    const auto it = FindInfluenceMapEntry(entries, entityId);
    if (it == entries.end()) {
      return nullptr;
    }

    return &it->second;
  }

  bool InfluenceGrid::RemoveEntry(
    const std::uint32_t entityId
  )
  {
    const auto it = FindInfluenceEntryLowerBoundByEntityId(*this, entityId);
    if (it == entries.end()) {
      return false;
    }
    if (it->first != entityId) {
      return false;
    }

    entries.erase(it);
    return true;
  }

  CInfluenceMap::CInfluenceMap()
    : mArmy(nullptr)
    , mTotal(0)
    , mWidth(0)
    , mHeight(0)
    , mGridSize(0)
    , mBlipCells()
    , mMapEntries()
  {
    mBlipCells.clear();
    mMapEntries.clear();
  }

  CInfluenceMap::CInfluenceMap(
    const std::int32_t gridSize,
    Sim* const sim,
    CArmyImpl* const army
  )
    : mArmy(army)
    , mTotal(0)
    , mWidth(0)
    , mHeight(0)
    , mGridSize(gridSize)
    , mBlipCells()
    , mMapEntries()
  {
    mMapEntries.clear();
    mBlipCells.clear();

    const STIMap* const mapData = sim ? sim->mMapData : nullptr;
    const CHeightField* const heightField = mapData ? mapData->mHeightField.get() : nullptr;
    if (!heightField || mGridSize <= 0) {
      return;
    }

    mWidth = (heightField->width - 1) / mGridSize;
    mHeight = (heightField->height - 1) / mGridSize;
    mTotal = mWidth * mHeight;

    if (mTotal <= 0) {
      return;
    }

    mMapEntries.resize(static_cast<std::size_t>(mTotal));
    const std::size_t armyCount = sim ? static_cast<std::size_t>(sim->ArmyCount()) : 0u;
    for (InfluenceGrid* cell = mMapEntries.begin(); cell != mMapEntries.end(); ++cell) {
      cell->EnsureThreatSlots(armyCount);
    }
  }

  CInfluenceMap::~CInfluenceMap()
  {
#if SCFA_ARCH_64BIT // sim_ThreatBlipIndex
    mBlipIndexValid = false;
#endif
    mMapEntries.clear();
    mBlipCells.clear();
  }

  std::int32_t CInfluenceMap::VectorToCoords(
    const moho::math::Vector3f& pos
  ) const
  {
    if (mGridSize <= 0 || mWidth <= 0 || mHeight <= 0) {
      return 0;
    }

    std::int32_t x = static_cast<std::int32_t>(pos.x) / mGridSize;
    if (x >= (mWidth - 1)) {
      x = mWidth - 1;
    }
    if (x < 0) {
      x = 0;
    }

    std::int32_t z = static_cast<std::int32_t>(pos.z) / mGridSize;
    if (z >= (mHeight - 1)) {
      z = mHeight - 1;
    }
    if (z < 0) {
      z = 0;
    }

    return x + z * mWidth;
  }

  void CInfluenceMap::UpdateBlipPosition(
    const std::uint32_t blipId,
    const moho::math::Vector3f& position,
    const RUnitBlueprint* const sourceBlueprint
  )
  {
#if SCFA_ARCH_64BIT
    if (sim_ThreatBlipIndex) {
      // The same steps as below, with both tree searches answered by the index.
      const SBlipIndexValue* const known = LookupBlipIndex(blipId);
      if (!known) {
        return;
      }
      const std::int32_t newCell = VectorToCoords(position);
      if (known->mCell == newCell && newCell >= 0 && newCell < mTotal) {
        if (InfluenceMapEntry* const entry = mMapEntries[static_cast<std::size_t>(newCell)].FindEntry(blipId)) {
          entry->threatStrength = 1.0f;
          entry->decayTicks = 10;
          entry->lastPosition = position;
        }
        return;
      }
      RemoveEntry(blipId);
      InsertEntry(blipId, position, sourceBlueprint);
      return;
    }
#endif
    // A blip with no cell record is left alone -- the update never inserts.
    // Only `InsertEntry` (from `GenerateNewBlips`) adds one, so an entry that
    // `Update` decayed away stays gone.
    const std::int32_t* const knownCell = FindBlipCell(blipId);
    if (!knownCell) {
      return;
    }

    const std::int32_t newCellIndex = VectorToCoords(position);

    const std::int32_t oldCellIndex = *knownCell;
    if (oldCellIndex == newCellIndex && oldCellIndex >= 0 && oldCellIndex < mTotal) {
      InfluenceGrid& cell = mMapEntries[static_cast<std::size_t>(oldCellIndex)];
      if (InfluenceMapEntry* const entry = cell.FindEntry(blipId)) {
        entry->threatStrength = 1.0f;
        entry->decayTicks = 10;
        entry->lastPosition = position;
      }
      return;
    }

    RemoveEntry(blipId);
    InsertEntry(blipId, position, sourceBlueprint);
  }

#if SCFA_ARCH_64BIT // sim_ReconTickAhead
  void CInfluenceMap::UpdateBlipPositions(
    const std::span<const SBlipPlace> places
  )
  {
    const auto update = [this](const SBlipPlace& place) {
      UpdateBlipPosition(
        place.mBlipId, place.mPosition, static_cast<const RUnitBlueprint*>(place.mBlip->GetBlueprint())
      );
    };
    if (!sim_ThreatBlipIndex) {
      std::ranges::for_each(places, update);
      return;
    }
    if (places.empty()) {
      return;
    }
    (void)LookupBlipIndex(places.front().mBlipId); // makes the index when it is not there

    // Three loads that wait for each other: the blip's place in the index, its cell, its entry.
    constexpr std::size_t kIndexAhead = 12u;
    constexpr std::size_t kCellAhead = 8u;
    constexpr std::size_t kEntryAhead = 4u;
    const auto cellOf = [&](const std::size_t i, SBlipIndexValue*& known) -> decltype(InfluenceGrid::entries)* {
      known = i < places.size() ? mBlipIndex.Find(places[i].mBlipId) : nullptr;
      return known != nullptr && known->mCell >= 0 && known->mCell < mTotal
        ? &mMapEntries[static_cast<std::size_t>(known->mCell)].entries
        : nullptr;
    };
    for (std::size_t i = 0u; i < places.size(); ++i) {
      if (i + kIndexAhead < places.size()) {
        mBlipIndex.Prefetch(places[i + kIndexAhead].mBlipId);
      }
      SBlipIndexValue* known = nullptr;
      if (const auto* const entries = cellOf(i + kCellAhead, known)) {
        __builtin_prefetch(entries);
      }
      if (const auto* const entries = cellOf(i + kEntryAhead, known); entries && known->mPlace < entries->size()) {
        __builtin_prefetch(&entries->begin()[known->mPlace]);
      }

      const SBlipPlace& place = places[i];
      auto* const entries = cellOf(i, known);
      if (known == nullptr) {
        continue;
      }
      if (entries == nullptr || known->mCell != VectorToCoords(place.mPosition)) {
        update(place);
        continue;
      }
      if (known->mPlace >= entries->size() || entries->begin()[known->mPlace].first != place.mBlipId) {
        const auto found = entries->find(place.mBlipId);
        if (found == entries->end()) {
          continue;
        }
        known->mPlace = static_cast<std::uint32_t>(found - entries->begin());
      }
      InfluenceMapEntry& entry = entries->begin()[known->mPlace].second;
      entry.threatStrength = 1.0f;
      entry.decayTicks = 10;
      entry.lastPosition = place.mPosition;
    }
  }
#endif

  float CInfluenceMap::GetThreatRect(
    const int x,
    const int z,
    const int radius,
    const bool onMap,
    const EThreatType threatType,
    const int army
  ) const
  {
    if (mWidth <= 0 || mHeight <= 0 || mMapEntries.empty()) {
      return 0.0f;
    }

    int mapX0 = 0;
    int mapX1 = mWidth - 1;
    int mapZ0 = 0;
    int mapZ1 = mHeight - 1;

    if (onMap && mArmy) {
      const Sim* const sim = mArmy->GetSim();
      const STIMap* const mapData = sim ? sim->mMapData : nullptr;
      if (mapData && mGridSize > 0) {
        mapX0 = mapData->mPlayableRect.x0 / mGridSize;
        mapX1 = mapData->mPlayableRect.x1 / mGridSize;
        mapZ0 = mapData->mPlayableRect.z0 / mGridSize;
        mapZ1 = mapData->mPlayableRect.z1 / mGridSize;
      }
    }

    float totalThreat = 0.0f;
    // Only the ring's cells on the map: a script's huge radius would walk billions of cells outside it.
    const int zStart = std::max(z - radius, 0);
    const int zEnd = std::min(z + radius, mHeight - 1);
    const int xStart = std::max(x - radius, 0);
    const int xEnd = std::min(x + radius, mWidth - 1);

    for (int curZ = zStart; curZ <= zEnd; ++curZ) {
      if (onMap && (curZ < mapZ0 || curZ > mapZ1)) {
        continue;
      }

      for (int curX = xStart; curX <= xEnd; ++curX) {
        if (onMap && (curX < mapX0 || curX > mapX1)) {
          continue;
        }

        const std::int32_t index = curX + curZ * mWidth;
        totalThreat += mMapEntries[static_cast<std::size_t>(index)].GetThreat(threatType, army);
      }
    }

    return totalThreat;
  }

  float CInfluenceMap::GetThreatBetweenPositions(
    const moho::math::Vector3f& pos1,
    const moho::math::Vector3f& pos2,
    const bool ring,
    const EThreatType threatType,
    const int armyIndex
  ) const
  {
    if (mWidth <= 0 || mHeight <= 0) {
      return 0.0f;
    }

    // Both endpoints are snapped to their clamped cells (VectorToCoords' math,
    // inlined), then offset to the cell centre.
    const std::int32_t index0 = VectorToCoords(pos1);
    const std::int32_t index1 = VectorToCoords(pos2);
    constexpr float kCellCentre = 0.5f;
    const float startX = static_cast<float>(index0 % mWidth) + kCellCentre;
    const float startZ = static_cast<float>(index0 / mWidth) + kCellCentre;
    const float endX = static_cast<float>(index1 % mWidth) + kCellCentre;
    const float endZ = static_cast<float>(index1 / mWidth) + kCellCentre;

    // A unit-step `struct_Line` walk between the two centres; the loop is a
    // do-while that samples the current cell, steps one axis (4-connected, not
    // Bresenham), and stops once either edge passes its end.
    GridTraversalLine line{};
    InitGridTraversalLine(line, 1, endX, startX, startZ, endZ);

    float totalThreat = 0.0f;
    do {
      std::int32_t cellX = 0;
      std::int32_t cellZ = 0;
      GetGridTraversalCell(line, cellX, cellZ);
      totalThreat += GetThreatRect(cellX, cellZ, 0, ring, threatType, armyIndex);
      AdvanceGridTraversalEdge(line);
    } while (!IsGridTraversalBeyondEnd(line));

    return totalThreat;
  }

  /**
   * Orders collected samples strongest-threat-first.
   */
  struct ThreatDescending
  {
    [[nodiscard]] static bool operator()(
      const SPositionThreat& lhs,
      const SPositionThreat& rhs
    ) noexcept
    {
      return rhs.threat < lhs.threat;
    }
  };

  /**
   * Iterates the grid cells within `ring` of the cell containing `pos`,
   * optionally clamped to the sim playable rect. For every cell with strictly
   * positive per-type threat it appends one `{worldX, 0.0f, worldZ, threat}`
   * record to `out` and folds `threat` (4 bytes) then `{worldX, 0, worldZ}` (12
   * bytes) into the sim MD5 checksum context. Logs the final digest.
   */
  fa::vector<SPositionThreat>* CInfluenceMap::GetThreatsAroundPosition(
    fa::vector<SPositionThreat>& out,
    const moho::math::Vector3f& pos,
    const int ring,
    const bool restrictToPlayable,
    const EThreatType threatType,
    const int armyIndex
  ) const
  {
    const std::int32_t centerIndex = VectorToCoords(pos);
    const int centerX = centerIndex % mWidth;
    const int centerZ = centerIndex / mWidth;

    int mapX0 = 0;
    int mapX1 = mWidth - 1;
    int mapZ0 = 0;
    int mapZ1 = mHeight - 1;

    Sim* const sim = mArmy ? mArmy->GetSim() : nullptr;
    if (restrictToPlayable && sim && sim->mMapData && mGridSize > 0) {
      mapX0 = sim->mMapData->mPlayableRect.x0 / mGridSize;
      mapX1 = sim->mMapData->mPlayableRect.x1 / mGridSize;
      mapZ0 = sim->mMapData->mPlayableRect.z0 / mGridSize;
      mapZ1 = sim->mMapData->mPlayableRect.z1 / mGridSize;
    }

    // Only the ring's cells on the map: a script's huge ring would walk billions of cells outside it.
    const int zEnd = std::min(centerZ + ring, mHeight - 1);
    const int xStart = std::max(centerX - ring, 0);
    const int xEnd = std::min(centerX + ring, mWidth - 1);
    for (int z = std::max(centerZ - ring, 0); z <= zEnd; ++z) {
      if (restrictToPlayable && (z < mapZ0 || z > mapZ1)) {
        continue;
      }

      for (int x = xStart; x <= xEnd; ++x) {
        if (restrictToPlayable && (x < mapX0 || x > mapX1)) {
          continue;
        }

        const std::int32_t cellIndex = x + z * mWidth;
        const float threat = mMapEntries[static_cast<std::size_t>(cellIndex)].GetThreat(threatType, armyIndex);
        if (!(threat > 0.0f)) {
          continue;
        }

        const float worldX = static_cast<float>((mGridSize / 2) + (x * mGridSize));
        const float worldZ = static_cast<float>((mGridSize / 2) + (z * mGridSize));

        const SPositionThreat sample{worldX, 0.0f, worldZ, threat};
        // push_back's capacity-full path is
        // `fa::vector<SPositionThreat>::insert`.
        out.push_back(sample);

        if (sim) {
          // Reuses the just-pushed record: Update(&threat, 4) then
          // Update(&{x,y,z}, 12).
          sim->mContext.UpdateFloats(sample.threat);
          sim->mContext.UpdateFloats(std::array{sample.x, sample.y, sample.z});
        }
      }
    }

    if (sim && sim->IsSyncLogOn()) {
      const scfa::MD5Digest digest = sim->mContext.Digest();
      const fa::string checksum = digest.ToString();
      sim->Logf("after GetThreatsAroundPosition checksum=%s\n", checksum.c_str());
    }

    fa::sort(out.begin(), out.end(), ThreatDescending{});

    return &out;
  }

#if SCFA_ARCH_64BIT
  extern bool sim_DirtyWalkPrefetch;

  namespace
  {
    /**
     * Added in our engine implementation (sim_DirtyWalkPrefetch): finds the entities of the next cells' blips a few
     * cells at a time, so that their lines load together. A threat map update neither makes nor destroys entities.
     */
    class CBlipScout
    {
    public:
      CBlipScout(
        const CArmyImpl* const viewer,
        const EntityDB* const entities
      ) noexcept
        : mViewer(viewer)
        , mEntities(entities)
      {}

      /**
       * Before the walk of `cell`: finds the entities of it and of the cells behind it when they are not found yet.
       */
      void Reach(
        const InfluenceGrid* const cell,
        const InfluenceGrid* const end
      )
      {
        if (cell < mNextCell) {
          return;
        }
        mFound.clear();
        mTaken = 0u;
        const InfluenceGrid* it = cell;
        for (; it != end && mFound.size() < kBatch; ++it) {
          for (const auto& [blipId, entry] : it->entries) {
            Entity* const entity =
              IsAlliedOrSameArmy(mViewer, entry.sourceArmy) ? nullptr : mEntities->FindEntityById(entry.entityId);
            if (entity != nullptr) {
              __builtin_prefetch(static_cast<const void*>(entity));
              __builtin_prefetch(&entity->mVarDat.mLayerMask);
            }
            mFound.push_back(entity);
          }
        }
        mNextCell = it;
        for (Entity* const entity : mFound) {
          if (const ReconBlip* const blip = entity != nullptr ? entity->IsReconBlip() : nullptr) {
            __builtin_prefetch(blip->GetPerArmyReconInfo(mViewer->mConstDat.mArmyIndex));
          }
        }
      }

      /**
       * The entity of the next blip of the walk; null for one of an ally.
       */
      [[nodiscard]] Entity* Take() noexcept
      {
        return mFound[mTaken++];
      }

    private:
      static constexpr std::size_t kBatch = 48u;
      const CArmyImpl* mViewer;
      const EntityDB* mEntities;
      const InfluenceGrid* mNextCell = nullptr;
      std::vector<Entity*> mFound;
      std::size_t mTaken = 0u;
    };
  } // namespace
#endif

  void CInfluenceMap::Update()
  {
    Sim* const sim = mArmy ? mArmy->GetSim() : nullptr;
    const EntityCategorySet* commandCategory = nullptr;
    const EntityCategorySet* experimentalCategory = nullptr;
    const EntityCategorySet* artilleryCategory = nullptr;
    const EntityCategorySet* massExtractorCategory = nullptr;
    if (sim && sim->mRules) {
      commandCategory = sim->mRules->GetEntityCategory("COMMAND");
      experimentalCategory = sim->mRules->GetEntityCategory("EXPERIMENTAL");
      artilleryCategory = sim->mRules->GetEntityCategory("ARTILLERY, STRATEGIC");
      massExtractorCategory = sim->mRules->GetEntityCategory("MASSEXTRACTION");
    }

#if SCFA_ARCH_64BIT
    const bool zeroCells = sim_ThreatZeroCells;
    if (zeroCells && mCellThreatsZero.size() != mMapEntries.size()) {
      mCellThreatsZero.assign(mMapEntries.size(), 0u);
    }
    std::optional<CBlipScout> scout;
    if (sim_DirtyWalkPrefetch && mArmy != nullptr && sim != nullptr && sim->mEntityDB != nullptr) {
      scout.emplace(mArmy, sim->mEntityDB);
    }
#endif
    for (InfluenceGrid* cell = mMapEntries.begin(); cell != mMapEntries.end(); ++cell) {
      cell->DecayInfluence();
#if SCFA_ARCH_64BIT
      // sim_ThreatZeroCells: rows the last update left zero are still zero (nothing else writes them).
      std::uint8_t* const rowsZero =
        zeroCells ? &mCellThreatsZero[static_cast<std::size_t>(cell - mMapEntries.begin())] : nullptr;
      if (rowsZero == nullptr || *rowsZero == 0u) {
        cell->ClearPerArmyThreats();
      }
      if (rowsZero != nullptr) {
        *rowsZero = 1u;
      }
#else
      cell->ClearPerArmyThreats();
#endif

#if SCFA_ARCH_64BIT // sim_DirtyWalkPrefetch
      if (scout.has_value()) {
        scout->Reach(cell, mMapEntries.end());
      }
#endif
      for (auto it = cell->entries.begin(); it != cell->entries.end();) {
        InfluenceMapEntry& entry = it->second;
#if SCFA_ARCH_64BIT // sim_DirtyWalkPrefetch
        Entity* const scouted = scout.has_value() ? scout->Take() : nullptr;
#endif

        // `ticks = max(ticks - 1, 0)` (cmovg).
        entry.decayTicks = std::max(entry.decayTicks - 1, 0);
        if (entry.decayTicks == 0) {
          entry.threatStrength = DecayThreatLane(entry.threatStrength, entry.threatDecay);
        }

        if (entry.threatStrength <= 0.0f) {
          const float threatStrengthChecksum = entry.threatStrength;
          RemoveBlipCell(entry.entityId);
          it = cell->entries.erase(it);
          if (sim) {
            sim->mContext.UpdateFloats(threatStrengthChecksum);
          }
          continue;
        }

        // `GetAllianceWith == 1` (same army or ally) skips the whole threat
        // contribution; only the checksum below runs.
        if (IsAlliedOrSameArmy(mArmy, entry.sourceArmy)) {
          if (sim) {
            sim->mContext.UpdateFloats(entry.threatStrength);
          }
          ++it;
          continue;
        }

        ReconBlip* blip = nullptr;
        if (sim && sim->mEntityDB) {
          // The layer is copied from any entity found under the id, blip or
          // not.
#if SCFA_ARCH_64BIT // sim_DirtyWalkPrefetch
          Entity* const entity =
            scout.has_value() ? scouted : sim->mEntityDB->FindEntityById(static_cast<std::uint32_t>(entry.entityId));
#else
          Entity* const entity = sim->mEntityDB->FindEntityById(static_cast<std::uint32_t>(entry.entityId));
#endif
          if (entity) {
            blip = entity->IsReconBlip();
            entry.sourceLayer = std::to_underlying(entity->mVarDat.mLayerMask);
          }
        }

        const std::int32_t sourceArmyIndex = entry.sourceArmy ? entry.sourceArmy->mConstDat.mArmyIndex : -1;
        if (sourceArmyIndex >= 0 && blip != nullptr && mArmy != nullptr) {
          // The blip's recon record is read for the VIEWING army (this map's
          // owner), not for the blip's source army.
          const SPerArmyReconInfo* const viewerRecon = blip->GetPerArmyReconInfo(mArmy->mConstDat.mArmyIndex);
          if (viewerRecon) {
            const std::uint32_t flags = viewerRecon->mReconFlags;
            if ((flags & RECON_KnownFake) != 0u) {
              entry.threatStrength = 0.0f;
            } else if ((flags & RECON_Omni) != 0u || (flags & RECON_LOSEver) != 0u) {
              entry.isDetailed = 1u;
            }
          }
        }

        if (
          sourceArmyIndex >= 0 && static_cast<std::size_t>(sourceArmyIndex) < cell->threats.size() &&
          entry.sourceBlueprint != nullptr
        ) {
          SThreat& armyThreat = cell->threats[static_cast<std::size_t>(sourceArmyIndex)];
#if SCFA_ARCH_64BIT // sim_ThreatZeroCells
          if (rowsZero != nullptr) {
            *rowsZero = 0u; // this row gets a value
          }
#endif
          const float strength = entry.threatStrength;

          const float antiAir = entry.sourceBlueprint->Defense.AirThreatLevel * strength;
          const float antiSurface = entry.sourceBlueprint->Defense.SurfaceThreatLevel * strength;
          const float antiSub = entry.sourceBlueprint->Defense.SubThreatLevel * strength;
          const float economy = entry.sourceBlueprint->Defense.EconomyThreatLevel * strength;
          // Summed economy first, then sub, surface, air.
          const float total = ((economy + antiSub) + antiSurface) + antiAir;
          armyThreat.overallInfluence += total;

          if (!entry.sourceBlueprint->IsMobile()) {
            // A non-mex structure adds to `influenceStructuresNotMex` first, then `influenceStructures`.
            if (IsInCategory(massExtractorCategory, entry.sourceBlueprint->mBlueprintOrdinal)) {
              armyThreat.influenceStructures += total;
            } else {
              armyThreat.influenceStructuresNotMex += total;
              armyThreat.influenceStructures += total;
            }
          } else {
            // A flier lands in the air lane and a land-layer unit in the land lane.
            if (entry.sourceBlueprint->Air.CanFly != 0u) {
              armyThreat.airInfluence += total;
            } else if (entry.sourceLayer == LAYER_Land) {
              armyThreat.landInfluence += total;
            } else if (
              entry.sourceLayer == LAYER_Water || entry.sourceLayer == LAYER_Seabed || entry.sourceLayer == LAYER_Sub
            ) {
              armyThreat.navalInfluence += total;
            }
          }

          if (entry.isDetailed != 0u) {
            if (IsInCategory(experimentalCategory, entry.sourceBlueprint->mBlueprintOrdinal)) {
              armyThreat.experimentalInfluence += total;
            }
            if (IsInCategory(commandCategory, entry.sourceBlueprint->mBlueprintOrdinal)) {
              armyThreat.commanderInfluence += total;
            }
            if (IsInCategory(artilleryCategory, entry.sourceBlueprint->mBlueprintOrdinal)) {
              armyThreat.artilleryInfluence += total;
            }

            armyThreat.antiAirInfluence += antiAir;
            armyThreat.antiSurfaceInfluence += antiSurface;
            armyThreat.antiSubInfluence += antiSub;
            armyThreat.economyInfluence += economy;
          } else {
            armyThreat.unknownInfluence += total;
          }
        }

        if (sim) {
          sim->mContext.UpdateFloats(entry.threatStrength);
        }
        ++it;
      }
    }

#if SCFA_ARCH_64BIT // sim_ThreatZeroCells
    if (!zeroCells) {
      mCellThreatsZero.clear(); // rows were written untracked
    }
#endif

    if (sim && sim->IsSyncLogOn()) {
      const scfa::MD5Digest digest = sim->mContext.Digest();
      const fa::string checksum = digest.ToString();
      sim->Logf("after inf checksum=%s\n", checksum.c_str());
    }
  }

  CArmyImpl* CInfluenceMap::ResolveSourceArmy(
    const std::uint32_t blipId
  ) const
  {
    if (!mArmy) {
      return nullptr;
    }

    Sim* const sim = mArmy->GetSim();
    if (!sim) {
      return nullptr;
    }

    const std::uint32_t armyIndex = (blipId >> 20u) & 0xFFu;
    if (armyIndex == 0xFFu || armyIndex >= sim->mArmiesList.size()) {
      return nullptr;
    }

    return sim->mArmiesList[armyIndex];
  }

  const std::int32_t* CInfluenceMap::FindBlipCell(
    const std::uint32_t blipId
  ) const
  {
    const auto it = mBlipCells.find(blipId);
    if (it == mBlipCells.end()) {
      return nullptr;
    }

    return &it->second;
  }

  /**
   * Covered by typed source construct: fa::map<uint32_t,int32_t>::operator[].
   */
  void CInfluenceMap::UpsertBlipCell(
    const std::uint32_t blipId,
    const std::int32_t cellIndex
  )
  {
    mBlipCells[blipId] = cellIndex;
  }

#if SCFA_ARCH_64BIT // sim_ThreatBlipIndex
  const CInfluenceMap::SBlipIndexValue* CInfluenceMap::LookupBlipIndex(
    const std::uint32_t blipId
  )
  {
    if (!mBlipIndexValid) {
      mBlipIndex.Clear();
      for (const auto& [blip, cell] : mBlipCells) {
        (void)mBlipIndex.Insert(blip, SBlipIndexValue{cell});
      }
      mBlipIndexValid = true;
    }
    return mBlipIndex.Find(blipId);
  }

  void CInfluenceMap::IndexBlip(
    const std::uint32_t blipId,
    const std::int32_t cellIndex
  )
  {
    if (!mBlipIndexValid) {
      return; // built from mBlipCells on its next use
    }
    if (SBlipIndexValue* const known = mBlipIndex.Find(blipId)) {
      *known = SBlipIndexValue{cellIndex};
    } else {
      (void)mBlipIndex.Insert(blipId, SBlipIndexValue{cellIndex});
    }
  }
#endif

  void CInfluenceMap::RemoveBlipCell(
    const std::uint32_t blipId
  )
  {
    const auto it = mBlipCells.find(blipId);
    if (it != mBlipCells.end()) {
      mBlipCells.erase(it);
    }
#if SCFA_ARCH_64BIT // sim_ThreatBlipIndex
    if (mBlipIndexValid) {
      mBlipIndex.Erase(blipId);
    }
#endif
  }

  /**
   * Builds one per-blip influence entry at `position`, inserts/updates it in
   * the owning cell lane, and stores the blip-to-cell lookup mapping.
   */
  void CInfluenceMap::InsertEntry(
    const std::uint32_t blipId,
    const moho::math::Vector3f& position,
    const RUnitBlueprint* const sourceBlueprint
  )
  {
    const std::int32_t cellIndex = VectorToCoords(position);
    if (cellIndex < 0 || cellIndex >= mTotal) {
      return;
    }

    InfluenceMapEntry entry{};
    entry.entityId = blipId;
    entry.sourceArmy = ResolveSourceArmy(blipId);
    entry.lastPosition = position;
    entry.sourceBlueprint = sourceBlueprint;
    entry.sourceLayer = LAYER_None;
    entry.isDetailed = 0u;
    entry.threatStrength = 1.0f;
    entry.threatDecay = (sourceBlueprint && sourceBlueprint->IsMobile()) ? 0.02f : 0.0f;
    entry.decayTicks = 10;

    InfluenceGrid& cell = mMapEntries[static_cast<std::size_t>(cellIndex)];
    InfluenceMapEntry& stored = cell.entries[blipId];
    stored = entry;

    UpsertBlipCell(blipId, cellIndex);
#if SCFA_ARCH_64BIT // sim_ThreatBlipIndex
    IndexBlip(blipId, cellIndex);
#endif
  }

  /**
   * Removes one blip entry from the owning influence cell and drops the
   * corresponding blip-to-cell index lane.
   */
  void CInfluenceMap::RemoveEntry(
    const std::uint32_t blipId
  )
  {
    const std::int32_t* const blipCell = FindBlipCell(blipId);
    if (!blipCell) {
      return;
    }

    const std::int32_t cellIndex = *blipCell;
    if (cellIndex >= 0 && cellIndex < mTotal) {
      // InfluenceGrid::RemoveEntry reports whether an entry was actually erased,
      // so the discard is deliberate.
      (void)mMapEntries[static_cast<std::size_t>(cellIndex)].RemoveEntry(blipId);
    }

    RemoveBlipCell(blipId);
  }

  bool CInfluenceMap::IsInCategory(
    const EntityCategorySet* const category,
    const std::uint32_t categoryBitIndex
  )
  {
    return category && category->ContainsBit(categoryBitIndex);
  }

  /**
   * Adds `assignedThreat` to the per-type threat lane of the cell containing `position`, then re-derives the matching
   * decay lane as `(updated threat) * assignedDecay`. Negative `assignedDecay` substitutes a default `0.01` rate.
   */
  void CInfluenceMap::AssignThreatAtPosition(
    const moho::math::Vector3f& position,
    const EThreatType threatType,
    const float assignedThreat,
    float assignedDecay
  )
  {
    const std::int32_t cellIndex = VectorToCoords(position);
    if (cellIndex < 0 || cellIndex >= static_cast<std::int32_t>(mMapEntries.size())) {
      return;
    }

    if (assignedDecay < 0.0f) {
      assignedDecay = 0.01f;
    }

    InfluenceGrid& cell = mMapEntries[static_cast<std::size_t>(cellIndex)];

    auto applyThreat = [&assignedThreat, &assignedDecay](float& threatLane, float& decayLane) {
      threatLane += assignedThreat;
      decayLane = threatLane * assignedDecay;
    };

    switch (threatType) {
    case THREATTYPE_Overall:
    case THREATTYPE_Unknown:
      applyThreat(cell.threat.unknownInfluence, cell.decay.unknownInfluence);
      break;
    case THREATTYPE_StructuresNotMex:
      applyThreat(cell.threat.influenceStructuresNotMex, cell.decay.influenceStructuresNotMex);
      break;
    case THREATTYPE_Structures:
      applyThreat(cell.threat.influenceStructures, cell.decay.influenceStructures);
      break;
    case THREATTYPE_Naval:
      applyThreat(cell.threat.navalInfluence, cell.decay.navalInfluence);
      break;
    case THREATTYPE_Air:
      applyThreat(cell.threat.airInfluence, cell.decay.airInfluence);
      break;
    case THREATTYPE_Land:
      applyThreat(cell.threat.landInfluence, cell.decay.landInfluence);
      break;
    case THREATTYPE_Experimental:
      applyThreat(cell.threat.experimentalInfluence, cell.decay.experimentalInfluence);
      break;
    case THREATTYPE_Commander:
      applyThreat(cell.threat.commanderInfluence, cell.decay.commanderInfluence);
      break;
    case THREATTYPE_Artillery:
      applyThreat(cell.threat.artilleryInfluence, cell.decay.artilleryInfluence);
      break;
    case THREATTYPE_AntiAir:
      applyThreat(cell.threat.antiAirInfluence, cell.decay.antiAirInfluence);
      break;
    case THREATTYPE_AntiSurface:
      applyThreat(cell.threat.antiSurfaceInfluence, cell.decay.antiSurfaceInfluence);
      break;
    case THREATTYPE_AntiSub:
      applyThreat(cell.threat.antiSubInfluence, cell.decay.antiSubInfluence);
      break;
    case THREATTYPE_Economy:
      applyThreat(cell.threat.economyInfluence, cell.decay.economyInfluence);
      break;
    default:
      break;
    }
  }

  /**
   * Walks every cell of the influence grid, computes that cell's threat value (rectangle aggregate when `radius > 0`,
   * otherwise the cell's own per-type sample), and tracks the cell with the highest value.
   */
  moho::math::Vector3f* CInfluenceMap::GetHighestThreatPosition(
    moho::math::Vector3f* const outPosition,
    float* const outThreat,
    const int radius,
    const bool onMap,
    const EThreatType threatType,
    const int armyIndex
  )
  {
    constexpr float kInitialThreat = -std::numeric_limits<float>::infinity();

    moho::math::Vector2f armyStart{};
    mArmy->GetArmyStartPos(armyStart);
    const float startX = armyStart.x;
    const float startZ = armyStart.y;

    float bestThreat = kInitialThreat;
    float bestDistanceSq = kInitialThreat;
    std::int32_t bestCellIndex = 0;

    const std::int32_t cellCount = static_cast<std::int32_t>(mMapEntries.size());
    for (std::int32_t cellIndex = 0; cellIndex < cellCount; ++cellIndex) {
      InfluenceGrid& cell = mMapEntries[static_cast<std::size_t>(cellIndex)];
      const std::int32_t cellX = cellIndex % mWidth;
      const std::int32_t cellZ = cellIndex / mWidth;

      const float currentThreat = (radius != 0) ? GetThreatRect(cellX, cellZ, radius, onMap, threatType, armyIndex)
                                                : cell.GetThreat(threatType, armyIndex);

      const std::int32_t halfStep = mGridSize / 2;
      const float cellCenterX = static_cast<float>(halfStep + cellX * mGridSize);
      const float cellCenterZ = static_cast<float>(halfStep + cellZ * mGridSize);
      const float deltaX = startX - cellCenterX;
      const float deltaZ = startZ - cellCenterZ;
      const float distanceSq = deltaX * deltaX + deltaZ * deltaZ;

      if (currentThreat > bestThreat) {
        bestThreat = currentThreat;
        bestCellIndex = cellIndex;
        bestDistanceSq = distanceSq;
      } else if (currentThreat == bestThreat && distanceSq < bestDistanceSq) {
        bestThreat = currentThreat;
        bestCellIndex = cellIndex;
        bestDistanceSq = distanceSq;
      }
    }

    *outThreat = bestThreat;

    const std::int32_t halfStep = mGridSize / 2;
    const std::int32_t bestX = bestCellIndex % mWidth;
    const std::int32_t bestZ = bestCellIndex / mWidth;
    outPosition->x = static_cast<float>(halfStep + bestX * mGridSize);
    outPosition->y = 0.0f;
    outPosition->z = static_cast<float>(halfStep + bestZ * mGridSize);
    return outPosition;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_RMapType_uint_int_9e247f,
  preregister_RMapType_uint_int
)
SCFA_PREREGISTER_INIT(
  preregister_RMapType_uint_InfluenceMapEntry_9e247f,
  preregister_RMapType_uint_InfluenceMapEntry
)
SCFA_PREREGISTER_INIT(
  preregister_RVectorType_InfluenceGrid_9e247f,
  preregister_RVectorType_InfluenceGrid
)
SCFA_PREREGISTER_INIT(
  preregister_RVectorType_SThreat_9e247f,
  preregister_RVectorType_SThreat
)

namespace moho
{
  void CInfluenceMap::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CInfluenceMap()), 0u);
  }

  struct CInfluenceMapConstruct : scfa::SerConstructHelper<CInfluenceMap>
  {};
} // namespace moho

namespace
{
  moho::CInfluenceMapConstruct gCInfluenceMapConstruct;
} // namespace

namespace moho
{
  /**
   * Deserializes one `InfluenceGrid` payload in archive field order:
   * `entries`, `threats`, aggregate threat, and decay lanes.
   */
  void InfluenceGrid::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int,
    const scfa::RRef&
  )
  {
    if (archive == nullptr || static_cast<const void*>(this) == nullptr) {
      return;
    }

    const scfa::RRef owner{};

    scfa::RType* const entryMapType = scfa::RTypeOf<UIntInfluenceMapEntryMap>();
    SCFA_ASSERT(entryMapType != nullptr);
    if (!entryMapType) {
      return;
    }
    // GUARDED(sim-parity): equal results, shown by SortedVectorMap.HoldsThePairsOfTheTreeInItsOrder.
#if SCFA_ARCH_64BIT
    {
      // The stream holds the tree form; the cell keeps the same pairs, in the same key order, in its array.
      UIntInfluenceMapEntryMap loaded;
      archive->Read(entryMapType, &loaded, owner);
      entries.clear();
      entries.reserve(loaded.size());
      for (const auto& [blipId, entry] : loaded) {
        entries.push_back_sorted(blipId, entry);
      }
    }
#else
    archive->Read(entryMapType, &entries, owner);
#endif

    scfa::RType* const threatVectorType = scfa::RTypeOf<fa::vector<moho::SThreat>>();
    SCFA_ASSERT(threatVectorType != nullptr);
    if (!threatVectorType) {
      return;
    }
    archive->Read(threatVectorType, &threats, owner);

    scfa::RType* const threatType = scfa::CachedLookup<moho::SThreat>(moho::SThreat::sType);
    SCFA_ASSERT(threatType != nullptr);
    if (!threatType) {
      return;
    }
    archive->Read(threatType, &threat, owner);
    archive->Read(threatType, &decay, owner);
  }

  /**
   * Serializes one `InfluenceGrid` payload in archive field order:
   * `entries`, `threats`, aggregate threat, and decay lanes.
   */
  void InfluenceGrid::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int,
    const scfa::RRef&
  ) const
  {
    if (archive == nullptr || static_cast<const void*>(this) == nullptr) {
      return;
    }

    const scfa::RRef owner{};

    scfa::RType* const entryMapType = scfa::RTypeOf<UIntInfluenceMapEntryMap>();
    SCFA_ASSERT(entryMapType != nullptr);
    if (!entryMapType) {
      return;
    }
    // GUARDED(sim-parity): equal results, shown by SortedVectorMap.HoldsThePairsOfTheTreeInItsOrder.
#if SCFA_ARCH_64BIT
    {
      // Written in the tree form, so the stream is the one the tree wrote.
      UIntInfluenceMapEntryMap saved;
      for (const auto& [blipId, entry] : entries) {
        saved[blipId] = entry;
      }
      archive->Write(entryMapType, &saved, owner);
    }
#else
    archive->Write(entryMapType, &entries, owner);
#endif

    scfa::RType* const threatVectorType = scfa::RTypeOf<fa::vector<moho::SThreat>>();
    SCFA_ASSERT(threatVectorType != nullptr);
    if (!threatVectorType) {
      return;
    }
    archive->Write(threatVectorType, &threats, owner);

    scfa::RType* const threatType = scfa::CachedLookup<moho::SThreat>(moho::SThreat::sType);
    SCFA_ASSERT(threatType != nullptr);
    if (!threatType) {
      return;
    }
    archive->Write(threatType, &threat, owner);
    archive->Write(threatType, &decay, owner);
  }

  /**
   * Deserializes one `InfluenceMapEntry` payload in archive field order: `EntId`, `SimArmy*`, `Vector3f` position,
   * `RUnitBlueprint*`, `ELayer`, detail flag, threat magnitude/decay, and decay tick count.
   */
  void InfluenceMapEntry::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int,
    const scfa::RRef&
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};

    static scfa::RType* entIdType = nullptr;
    if (entIdType == nullptr) {
      entIdType = scfa::RTypeOf<moho::EntIdValue>(); // `moho::EntId`, not `int`
    }
    archive->Read(entIdType, &entityId, ownerRef);

    moho::SimArmy* loadedArmy = nullptr;
    archive->ReadPointer(&loadedArmy, &ownerRef);
    sourceArmy = static_cast<moho::CArmyImpl*>(loadedArmy);

    static scfa::RType* vector3fType = nullptr;
    if (vector3fType == nullptr) {
      vector3fType = scfa::LookupRType(typeid(moho::math::Vector3f));
    }
    archive->Read(vector3fType, &lastPosition, ownerRef);

    moho::RUnitBlueprint* loadedBlueprint = nullptr;
    archive->ReadPointer(&loadedBlueprint, &ownerRef);
    sourceBlueprint = loadedBlueprint;

    static scfa::RType* layerType = nullptr;
    if (layerType == nullptr) {
      layerType = scfa::LookupRType(typeid(moho::ELayer));
    }
    archive->Read(layerType, &sourceLayer, ownerRef);

    bool loadedDetailed = false;
    archive->ReadBool(&loadedDetailed);
    isDetailed = loadedDetailed ? 1u : 0u;

    archive->ReadFloat(&threatStrength);
    archive->ReadFloat(&threatDecay);
    archive->ReadInt(&decayTicks);
  }

  /**
   * Serializes one `InfluenceMapEntry` payload in archive field order using
   * unowned pointer lanes for `SimArmy*` and `RUnitBlueprint*`.
   */
  void InfluenceMapEntry::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int,
    const scfa::RRef&
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};

    static scfa::RType* entIdType = nullptr;
    if (entIdType == nullptr) {
      entIdType = scfa::RTypeOf<moho::EntIdValue>(); // `moho::EntId`, not `int`
    }
    archive->Write(entIdType, &entityId, ownerRef);

    archive->WritePointer<moho::SimArmy>(
      static_cast<moho::SimArmy*>(sourceArmy), scfa::TrackedPointerState::Unowned, ownerRef
    );

    static scfa::RType* vector3fType = nullptr;
    if (vector3fType == nullptr) {
      vector3fType = scfa::LookupRType(typeid(moho::math::Vector3f));
    }
    archive->Write(vector3fType, &lastPosition, ownerRef);

    archive->WritePointer<moho::RUnitBlueprint>(
      const_cast<moho::RUnitBlueprint*>(sourceBlueprint), scfa::TrackedPointerState::Unowned, ownerRef
    );

    static scfa::RType* layerType = nullptr;
    if (layerType == nullptr) {
      layerType = scfa::LookupRType(typeid(moho::ELayer));
    }
    archive->Write(layerType, &sourceLayer, ownerRef);

    archive->WriteBool(isDetailed != 0u);
    archive->WriteFloat(threatStrength);
    archive->WriteFloat(threatDecay);
    archive->WriteInt(decayTicks);
  }
} // namespace moho

namespace moho
{
  struct InfluenceGridSerializer : scfa::SerSaveLoadHelper<InfluenceGrid>
  {};
} // namespace moho

namespace
{
  moho::InfluenceGridSerializer gInfluenceGridSerializer;
} // namespace

namespace moho
{
  struct InfluenceMapEntrySerializer : scfa::SerSaveLoadHelper<InfluenceMapEntry>
  {};
} // namespace moho

namespace
{
  moho::InfluenceMapEntrySerializer gInfluenceMapEntrySerializer;
} // namespace
