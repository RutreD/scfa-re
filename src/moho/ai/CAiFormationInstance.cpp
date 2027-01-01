// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiFormationInstance.h"
#include "legacy/math/X87Math.h"

#include <utility>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <new>
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "legacy/algorithms/Sort.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/EFormationdStatusTypeInfo.h"
#include "moho/ai/FormationSlotSearch.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/command/SSTICommandVariableData.h"
#include "moho/command/SSTITarget.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/Listener.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/ai/NavRangeStop.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/unit/SurfaceMotionMath.h"
#include "moho/console/CConCommand.h"
#include "moho/unit/UnitTickStamps.h"
#include "scfa/core/utils/Logging.h"
#include "platform/NanSign.h"

namespace moho
{
  bool COORDS_CanMoveAt(SOCellPos* pos, COGrid* grid, Unit* moveUnit, bool disallowAttached, Unit* ignoreUnit);
}

namespace
{
  using UnitOffsetMap = fa::map<moho::EntId, moho::SUnitOffsetInfo>;
  using CoordMap = fa::map<moho::EntId, moho::SCoordsVec2>;

  [[nodiscard]] scfa::RType* CachedEntIdType();
  [[nodiscard]] scfa::RType* CachedSUnitOffsetInfoType();

  /**
   * Reads listener pointers until a null sentinel and relinks each `Listener<EFormationdStatus>` node before the
   * destination broadcaster sentinel.
   */
  void LoadBroadcasterEFormationdStatusListeners(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    auto* const broadcaster = static_cast<moho::Broadcaster<moho::EFormationdStatus>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(broadcaster != nullptr);
    if (archive == nullptr || broadcaster == nullptr) {
      return;
    }

    moho::Listener<moho::EFormationdStatus>* listener = nullptr;
    archive->ReadPointer(&listener, ownerRef);
    while (listener != nullptr) {
      broadcaster->AddListener(listener);
      archive->ReadPointer(&listener, ownerRef);
    }
  }

  /**
   * Save mirror of `LoadBroadcasterEFormationdStatusListeners`: walks the broadcaster ring writing each listener as an
   * unowned tracked pointer, then writes a null pointer as the terminator the loader reads for.
   */
  void SaveBroadcasterEFormationdStatusListeners(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const broadcaster = static_cast<moho::Broadcaster<moho::EFormationdStatus>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(broadcaster != nullptr);
    if (archive == nullptr || broadcaster == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    for (moho::Listener<moho::EFormationdStatus>* const listener : broadcaster->mListeners.owners()) {
      archive->WritePointer<moho::Listener<moho::EFormationdStatus>>(
        listener, scfa::TrackedPointerState::Unowned, nullOwner
      );
    }

    archive->WritePointer<moho::Listener<moho::EFormationdStatus>>(
      nullptr, scfa::TrackedPointerState::Unowned, nullOwner
    );
  }

  /**
   * Registers `Broadcaster<EFormationdStatus>` as one reflected base of
   * `IFormationInstance`.
   */
  void AddBroadcasterEFormationdStatusBaseToIFormationInstanceType(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Broadcaster<moho::EFormationdStatus>>(
      typeInfo, scfa::BaseSubobjectOffset<moho::IFormationInstance, moho::Broadcaster<moho::EFormationdStatus>>()
    );
  }

  class SUnitOffsetInfoTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SUnitOffsetInfo";
    }

    void Init() override
    {
      size_ = sizeof(moho::SUnitOffsetInfo);
      scfa::RType::Init();
      Finish();
    }
  };

  /**
   * Preregisters `SAssignedLocInfo` RTTI so lookup resolves to this type
   * helper. `GetName`/`Init` follow the same shape as every other scalar
   * `RType` leaf in this file (`SUnitOffsetInfoTypeInfo` above,
   * `IFormationInstanceTypeInfo` below).
   */
  class SAssignedLocInfoTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SAssignedLocInfo";
    }

    void Init() override
    {
      size_ = sizeof(moho::SAssignedLocInfo);
      scfa::RType::Init();
      Finish();
    }
  };

  class IFormationInstanceTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "IFormationInstance";
    }

    void Init() override
    {
      size_ = sizeof(moho::IFormationInstance);
      scfa::RType::Init();
      AddBroadcasterEFormationdStatusBaseToIFormationInstanceType(this);
      Finish();
    }
  };

  // Each targets a different reflected type, so each needs its own `Init()`
  // override.

  struct SUnitOffsetInfoSerializerHelperNode : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the pending
     * `sNewHelpers` list), binds the load/save callbacks and installs this helper's vtable.
     */
    SUnitOffsetInfoSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the
     * `TDatListItem` base destructor).
     */
    ~SUnitOffsetInfoSerializerHelperNode() = default;

    /**
     * Binds this helper's already-cited load/save callbacks (`DeserializeSUnitOffsetInfoSerializerCallback` /
     * `SerializeSUnitOffsetInfoSerializerCallback`) onto `SUnitOffsetInfo`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = CachedSUnitOffsetInfoType();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mSerLoadFunc;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSerSaveFunc;
    }

    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  struct SOffsetInfoSerializerHelperNode : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the pending
     * `sNewHelpers` list), binds the load/save callbacks and installs this helper's vtable.
     */
    SOffsetInfoSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the
     * `TDatListItem` base destructor).
     */
    ~SOffsetInfoSerializerHelperNode() = default;

    /**
     * Binds this helper's already-cited load/save callbacks (bound directly from
     * `moho::SOffsetInfoSerializer::Deserialize`/`::Serialize`) onto `SOffsetInfo`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = scfa::RTypeOf<moho::SOffsetInfo>();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mSerLoadFunc;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSerSaveFunc;
    }

    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  struct IFormationInstanceSerializerHelperNode : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the pending
     * `sNewHelpers` list), binds the load/save callbacks and installs this helper's vtable.
     */
    IFormationInstanceSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the
     * `TDatListItem` base destructor).
     */
    ~IFormationInstanceSerializerHelperNode() = default;

    /**
     * Binds this helper's already-cited load/save callbacks (`DeserializeIFormationInstanceSerializerCallback` /
     * `SerializeIFormationInstanceSerializerCallback`) onto `IFormationInstance`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = scfa::RTypeOf<moho::IFormationInstance>();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mSerLoadFunc;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSerSaveFunc;
    }

    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  struct SAssignedLocInfoSerializerHelperNode : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the pending
     * `sNewHelpers` list), binds the load/save callbacks and installs this helper's vtable.
     */
    SAssignedLocInfoSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the
     * `TDatListItem` base destructor).
     */
    ~SAssignedLocInfoSerializerHelperNode() = default;

    /**
     * Binds this helper's already-cited load/save callbacks (`DeserializeSAssignedLocInfoSerializerCallback` /
     * `SerializeSAssignedLocInfoSerializerCallback`) onto `SAssignedLocInfo`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = scfa::RTypeOf<moho::SAssignedLocInfo>();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mSerLoadFunc;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSerSaveFunc;
    }

    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  SUnitOffsetInfoSerializerHelperNode gSUnitOffsetInfoSerializer;
  SOffsetInfoSerializerHelperNode gSOffsetInfoSerializer;
  IFormationInstanceSerializerHelperNode gIFormationInstanceSerializer;
  SAssignedLocInfoSerializerHelperNode gSAssignedLocInfoSerializer;

  /**
   * Reflection load-callback facade for SUnitOffsetInfo. Forwards the reflected object pointer to
   * SUnitOffsetInfo::MemberDeserialize; version and the owner-ref are unused by the member.
   */
  void DeserializeSUnitOffsetInfoSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const info = static_cast<moho::SUnitOffsetInfo*>(objectPtr);
    if (info == nullptr) {
      return;
    }
    info->MemberDeserialize(archive);
  }

  /**
   * Reflection save-callback facade for SUnitOffsetInfo. Forwards the reflected object pointer to
   * SUnitOffsetInfo::MemberSerialize; version and the owner-ref are unused by the member.
   */
  void SerializeSUnitOffsetInfoSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const info = static_cast<moho::SUnitOffsetInfo*>(objectPtr);
    if (info == nullptr) {
      return;
    }
    info->MemberSerialize(archive);
  }

  /**
   * Binds this helper's load/save callbacks.
   */
  SUnitOffsetInfoSerializerHelperNode::SUnitOffsetInfoSerializerHelperNode()
    : mSerLoadFunc(&DeserializeSUnitOffsetInfoSerializerCallback)
    , mSerSaveFunc(&SerializeSUnitOffsetInfoSerializerCallback)
  {}

  /**
   * Binds this helper's load/save callbacks.
   */
  SOffsetInfoSerializerHelperNode::SOffsetInfoSerializerHelperNode()
    : mSerLoadFunc(&moho::SOffsetInfoSerializer::Deserialize)
    , mSerSaveFunc(&moho::SOffsetInfoSerializer::Serialize)
  {}

  /**
   * Reflection load-callback facade for IFormationInstance. Forwards the reflected object pointer to
   * IFormationInstance::MemberDeserialize; version and the owner-ref are unused by the member.
   */
  void DeserializeIFormationInstanceSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const instance = static_cast<moho::IFormationInstance*>(objectPtr);
    if (instance == nullptr) {
      return;
    }
    moho::IFormationInstance::MemberDeserialize(instance, archive);
  }

  /**
   * Reflection save-callback facade for IFormationInstance. Forwards the reflected object pointer to
   * IFormationInstance::MemberSerialize; version and the owner-ref are unused by the member.
   */
  void SerializeIFormationInstanceSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const instance = static_cast<moho::IFormationInstance*>(objectPtr);
    if (instance == nullptr) {
      return;
    }
    moho::IFormationInstance::MemberSerialize(instance, archive);
  }

  /**
   * Binds this helper's load/save callbacks.
   */
  IFormationInstanceSerializerHelperNode::IFormationInstanceSerializerHelperNode()
    : mSerLoadFunc(&DeserializeIFormationInstanceSerializerCallback)
    , mSerSaveFunc(&SerializeIFormationInstanceSerializerCallback)
  {}

  /**
   * Reflection load-callback facade for SAssignedLocInfo. Forwards the reflected object pointer to
   * SAssignedLocInfo::MemberDeserialize; version and the owner-ref are unused by the member.
   */
  void DeserializeSAssignedLocInfoSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const slot = static_cast<moho::SAssignedLocInfo*>(objectPtr);
    if (slot == nullptr) {
      return;
    }
    moho::SAssignedLocInfo::MemberDeserialize(slot, archive);
  }

  /**
   * Reflection save-callback facade for SAssignedLocInfo. Forwards the reflected object pointer to
   * SAssignedLocInfo::MemberSerialize; version and the owner-ref are unused by the member.
   */
  void SerializeSAssignedLocInfoSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    const auto* const slot = static_cast<const moho::SAssignedLocInfo*>(objectPtr);
    if (slot == nullptr) {
      return;
    }
    moho::SAssignedLocInfo::MemberSerialize(slot, archive);
  }

  /**
   * Binds this helper's load/save callbacks.
   */
  SAssignedLocInfoSerializerHelperNode::SAssignedLocInfoSerializerHelperNode()
    : mSerLoadFunc(&DeserializeSAssignedLocInfoSerializerCallback)
    , mSerSaveFunc(&SerializeSAssignedLocInfoSerializerCallback)
  {}

  class RMapType_EntId_SUnitOffsetInfo final : public scfa::RType
  {
  public:
    ~RMapType_EntId_SUnitOffsetInfo() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Appends `", size=<n>"` to the base `RType::GetLexical` text, taking the
     * element count straight off the reflected map's node-count word.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    /**
     * Serializes one `std::map<EntId,SUnitOffsetInfo>` by writing the element count, then every key/value pair through
     * the reflected `EntId` and `SUnitOffsetInfo` descriptors in tree order.
     */
    static void SerSave(
      scfa::WriteArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      const auto* const mapObject = static_cast<const UnitOffsetMap*>(objectPtr);
      if (!archive || !mapObject) {
        return;
      }

      archive->WriteUInt(static_cast<unsigned int>(mapObject->size()));

      scfa::RType* const keyType = CachedEntIdType();
      scfa::RType* const valueType = CachedSUnitOffsetInfoType();
      SCFA_ASSERT(keyType != nullptr);
      SCFA_ASSERT(valueType != nullptr);
      if (!keyType || !valueType) {
        return;
      }

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (const auto& [key, value] : *mapObject) {
        archive->Write(keyType, &key, owner);
        archive->Write(valueType, &value, owner);
      }
    }

    /**
     * Read mirror of `SerSave`: empties the map, reads the element count and, for each element, reads one `EntId` key
     * and one reflected `SUnitOffsetInfo` value into a scratch pair, then inserts the pair (`_Tree::insert`).
     */
    static void SerLoad(
      scfa::ReadArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      auto* const mapObject = static_cast<UnitOffsetMap*>(objectPtr);
      if (!archive) {
        return;
      }

      unsigned int count = 0u;
      archive->ReadCount(&count);

      if (mapObject) {
        mapObject->clear();
      }
      if (!mapObject || count == 0u) {
        return;
      }

      scfa::RType* const keyType = CachedEntIdType();
      scfa::RType* const valueType = CachedSUnitOffsetInfoType();
      SCFA_ASSERT(keyType != nullptr);
      SCFA_ASSERT(valueType != nullptr);
      if (!keyType || !valueType) {
        return;
      }

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (unsigned int i = 0; i < count; ++i) {
        moho::EntId key{};
        archive->Read(keyType, &key, owner);

        moho::SUnitOffsetInfo value{};
        archive->Read(valueType, &value, owner);

        (void)mapObject->insert(UnitOffsetMap::value_type(key, value));
      }
    }

    void Init() override
    {
      size_ = sizeof(UnitOffsetMap);
      version_ = 1;
      serSaveFunc_ = &RMapType_EntId_SUnitOffsetInfo::SerSave;
      serLoadFunc_ = &RMapType_EntId_SUnitOffsetInfo::SerLoad;
      scfa::RType::Init();
      Finish();
    }
  };

  class RBroadcasterRType_EFormationdStatus final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override;

    void Init() override
    {
      size_ = sizeof(moho::Broadcaster<moho::EFormationdStatus>);
      version_ = 1;
      serLoadFunc_ = &LoadBroadcasterEFormationdStatusListeners;
      serSaveFunc_ = &SaveBroadcasterEFormationdStatusListeners;
      scfa::RType::Init();
      Finish();
    }
  };

  class RListenerRType_EFormationdStatus final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override;

    void Init() override
    {
      size_ = sizeof(moho::Listener<moho::EFormationdStatus>);
      scfa::RType::Init();
      Finish();
    }
  };

  class RMapType_EntId_SCoordsVec2 final : public scfa::RType
  {
  public:
    ~RMapType_EntId_SCoordsVec2() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Appends `", size=<n>"` to the base `RType::GetLexical` text, taking the
     * element count straight off the reflected map's node-count word.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    /**
     * Serializes one `std::map<EntId,SCoordsVec2>` payload by writing key/value
     * pairs with the reflected EntId and SCoordsVec2 descriptors.
     */
    static void SerSave(
      scfa::WriteArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      const auto* const mapObject = static_cast<const CoordMap*>(objectPtr);
      if (!archive || !mapObject) {
        return;
      }

      archive->WriteUInt(static_cast<unsigned int>(mapObject->size()));

      scfa::RType* const keyType = CachedEntIdType();
      scfa::RType* const valueType = scfa::RTypeOf<moho::SCoordsVec2>();
      SCFA_ASSERT(keyType != nullptr);
      SCFA_ASSERT(valueType != nullptr);
      if (!keyType || !valueType) {
        return;
      }

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (const auto& [key, value] : *mapObject) {
        archive->Write(keyType, &key, owner);
        archive->Write(valueType, &value, owner);
      }
    }

    /**
     * Deserializes one `std::map<EntId,SCoordsVec2>` payload: clears the destination map, reads an element count, then
     * reads that many reflected EntId/SCoordsVec2 pairs, inserting each by key.
     */
    static void SerLoad(
      scfa::ReadArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const ownerRef
    )
    {
      auto* const mapObject = static_cast<CoordMap*>(objectPtr);
      if (!archive) {
        return;
      }

      unsigned int count = 0u;
      archive->ReadCount(&count);

      if (mapObject) {
        mapObject->clear();
      }
      if (!mapObject || count == 0u) {
        return;
      }

      scfa::RType* const keyType = CachedEntIdType();
      scfa::RType* const valueType = scfa::RTypeOf<moho::SCoordsVec2>();
      SCFA_ASSERT(keyType != nullptr);
      SCFA_ASSERT(valueType != nullptr);
      if (!keyType || !valueType) {
        return;
      }

      const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
      for (unsigned int i = 0; i < count; ++i) {
        moho::EntId key{};
        archive->Read(keyType, &key, owner);

        moho::SCoordsVec2 value{};
        archive->Read(valueType, &value, owner);

        (*mapObject)[key] = value;
      }
    }

    void Init() override
    {
      size_ = sizeof(CoordMap);
      version_ = 1;
      serSaveFunc_ = &RMapType_EntId_SCoordsVec2::SerSave;
      serLoadFunc_ = &RMapType_EntId_SCoordsVec2::SerLoad;
      scfa::RType::Init();
      Finish();
    }
  };

  /**
   * Builds one reflected map type label once from the `EntId` and
   * `SUnitOffsetInfo` RTTI names (value looked up first) and returns it.
   */
  const char* RMapType_EntId_SUnitOffsetInfo::GetName() const
  {
    static const fa::string sName =
      scfa::STR_Printf("map<%s,%s>", CachedEntIdType()->GetName(), CachedSUnitOffsetInfoType()->GetName());
    return sName.c_str();
  }

  /**
   * Renders the reflected map as `"<base RType lexical>, size=<count>"`.
   */
  fa::string RMapType_EntId_SUnitOffsetInfo::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    const auto* const mapObject = static_cast<const UnitOffsetMap*>(ref.mObj);
    const int count = mapObject ? static_cast<int>(mapObject->size()) : 0;
    return scfa::STR_Printf("%s, size=%d", base.c_str(), count);
  }

  /**
   * Builds one reflected `Broadcaster<...>` type name once from the
   * `EFormationdStatus` RTTI name and returns it.
   */
  const char* RBroadcasterRType_EFormationdStatus::GetName() const
  {
    static const fa::string sName =
      scfa::STR_Printf("Broadcaster<%s>", scfa::RTypeOf<moho::EFormationdStatus>()->GetName());
    return sName.c_str();
  }

  /**
   * Builds one reflected `Listener<...>` type name once from the
   * `EFormationdStatus` RTTI name and returns it.
   */
  const char* RListenerRType_EFormationdStatus::GetName() const
  {
    static const fa::string sName =
      scfa::STR_Printf("Listener<%s>", scfa::RTypeOf<moho::EFormationdStatus>()->GetName());
    return sName.c_str();
  }

  /**
   * Builds one reflected map type label once from the `EntId` and
   * `SCoordsVec2` RTTI names (value looked up first) and returns it.
   */
  const char* RMapType_EntId_SCoordsVec2::GetName() const
  {
    static const fa::string sName =
      scfa::STR_Printf("map<%s,%s>", CachedEntIdType()->GetName(), scfa::RTypeOf<moho::SCoordsVec2>()->GetName());
    return sName.c_str();
  }

  /**
   * Renders the reflected map as `"<base RType lexical>, size=<count>"`.
   */
  fa::string RMapType_EntId_SCoordsVec2::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    const auto* const mapObject = static_cast<const CoordMap*>(ref.mObj);
    const int count = mapObject ? static_cast<int>(mapObject->size()) : 0;
    return scfa::STR_Printf("%s, size=%d", base.c_str(), count);
  }

  [[nodiscard]] scfa::RType* CachedEntIdType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::RTypeOf<moho::EntIdValue>();
    }
    return type;
  }

  [[nodiscard]] scfa::RType* CachedSUnitOffsetInfoType()
  {
    scfa::RType* type = moho::SUnitOffsetInfo::sType;
    if (!type) {
      type = scfa::LookupRType(typeid(moho::SUnitOffsetInfo));
      if (!type) {
        type = moho::preregister_SUnitOffsetInfoTypeInfo();
      }
      moho::SUnitOffsetInfo::sType = type;
    }
    return type;
  }

  // Reflected-type caches for the fields CFormationInstance serializes. The
  // binary keeps one global per type in a single .data cluster; these mirror
  // them, following the gXxxType convention in Reflection.cpp. They are not
  // function-local statics on purpose - see the descriptor-cache defects fixed
  // in 39bd696 / 322b105 / b20cc03.

  /**
   * One reflected field, skipped when its descriptor has not resolved.
   */
  void WriteFormationField(
    scfa::WriteArchive* const archive,
    scfa::RType* const type,
    const void* const field,
    const scfa::RRef& ownerRef
  )
  {
    SCFA_ASSERT(type != nullptr);
    if (type != nullptr) {
      archive->Write(type, field, ownerRef);
    }
  }

  void ReadFormationField(
    scfa::ReadArchive* const archive,
    scfa::RType* const type,
    void* const field,
    const scfa::RRef& ownerRef
  )
  {
    SCFA_ASSERT(type != nullptr);
    if (type != nullptr) {
      archive->Read(type, field, ownerRef);
    }
  }

  // The three fastvector descriptors are registered under the base
  // `scfa::fastvector<T>` type ids (IUnitWeakPtrReflection.cpp:599,
  // FastVectorUIntReflection.cpp:2081/2212) -- the inline capacity is not part
  // of the reflected type.

  /**
   * Reflection cache for `map<EntId,SUnitOffsetInfo>`.
   */

  [[nodiscard]] scfa::RRef MakeSimRef(
    moho::Sim* sim
  )
  {
    scfa::RRef out{};
    scfa::RType* const staticType = scfa::RTypeOf<moho::Sim>();
    out.mObj = nullptr;
    out.mType = staticType;
    if (!sim || !staticType) {
      out.mObj = sim;
      return out;
    }

    scfa::RType* dynamicType = staticType;
    try {
      dynamicType = scfa::LookupRType(typeid(*sim));
    } catch (...) {
      dynamicType = staticType;
    }

    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType != nullptr && dynamicType->IsDerivedFrom(staticType, &baseOffset);
    if (!isDerived) {
      out.mObj = sim;
      out.mType = dynamicType ? dynamicType : staticType;
      return out;
    }

    out.mObj = scfa::CompleteObject(sim, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  [[nodiscard]] moho::Sim* ReadPointerSim(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    if (!archive) {
      return nullptr;
    }

    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RType* const expectedType = scfa::RTypeOf<moho::Sim>();
    if (!expectedType || !tracked.type) {
      return static_cast<moho::Sim*>(tracked.object);
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<moho::Sim*>(upcast.mObj);
    }

    const char* const expected = expectedType->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string message = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "Sim",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(message.c_str());
  }

  void WritePointerSim(
    scfa::WriteArchive* const archive,
    moho::Sim* const sim,
    const scfa::RRef& ownerRef
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef objectRef = MakeSimRef(sim);
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  constexpr moho::math::Quaternionf kZeroQuaternion{0.0f, 0.0f, 0.0f, 0.0f};

  /**
   * Formation layer indices into `CFormationInstance::mOffsetInfo`. `GetLayer`
   * returns exactly one of these, and `UpdateFormation` drives its rebuild
   * loop over `[0, kFormationLayerCount)`.
   */
  constexpr std::int32_t kGroundFormationLayer = 0;
  constexpr std::int32_t kAirFormationLayer = 1;
  constexpr std::int32_t kFormationLayerCount = 2;

  constexpr float kPi = 3.1415927f;
  constexpr float kTwoPi = 6.2831855f;

  /**
   * Wraps a heading difference into `(-pi, pi]`, the way every orientation
   * compare in this file does it.
   */
  [[nodiscard]] float WrapAngle(
    const float angle
  ) noexcept
  {
    if (angle > kPi) {
      return angle - kTwoPi;
    }
    if (angle < -kPi) {
      return angle + kTwoPi;
    }
    return angle;
  }

  /**
   * Yaw of `q` (`atan2(2(xz + wy), 1 - 2(x^2 + y^2))`) minus the heading of
   * the direction `(dirX, dirZ)`.
   */
  [[nodiscard]] float HeadingDifference(
    const moho::math::Quaternionf& q,
    const float dirX,
    const float dirZ
  ) noexcept
  {
    return fa::Atan2Difference((q.z * q.x + q.y * q.w) * 2.0f, 1.0f - (q.y * q.y + q.x * q.x) * 2.0f, dirX, dirZ);
  }

  /**
   * Rotation about the Y axis by `angle`, stored scalar-first: the shape `UpdateFormation` writes into
   * `mOrientationChange` and `Update` builds for each unit's heading correction.
   */
  [[nodiscard]] moho::math::Quaternionf YawQuaternion(
    const float angle
  ) noexcept
  {
    const float halfAngle = angle * 0.5f;
    const float sinHalf = fa::sin(halfAngle);
    return moho::math::Quaternionf{fa::cos(halfAngle), sinHalf * 0.0f, sinHalf, sinHalf * 0.0f};
  }

  /**
   * Flat (XZ) distance between two positions, `sqrtf(dz*dz + dx*dx)`.
   */
  [[nodiscard]] float FlatDistance(
    const moho::math::Vector3f& a,
    const moho::math::Vector3f& b
  ) noexcept
  {
    const float dx = a.x - b.x;
    const float dz = a.z - b.z;
    return std::sqrt(dz * dz + dx * dx);
  }

  [[nodiscard]] moho::Unit* AsUnit(
    const moho::WeakPtr<moho::IUnit>& link
  ) noexcept
  {
    moho::IUnit* const unit = link.GetObjectPtr();
    return unit != nullptr ? unit->IsUnit() : nullptr;
  }

  /**
   * For every non-guard formation, pairs each ground group against every air group and, where their overlap boxes
   * intersect, gives both the ground group's centre.
   */
  void MergeOverlappingOffsetInfos(
    moho::CFormationInstance& formation
  )
  {
    if (formation.mCommandType == moho::EUnitCommandType::UNITCOMMAND_Guard) {
      return;
    }

    constexpr float kMinMergedExtent = 10.0f;
    for (moho::SOffsetInfo& ground : formation.mOffsetInfo[kGroundFormationLayer]) {
      for (moho::SOffsetInfo& other : formation.mOffsetInfo[kAirFormationLayer]) {
        if (!other.Overlaps(ground)) {
          continue;
        }

        float extentZ = std::max(ground.mExtent.z, other.mExtent.z);
        if (extentZ < kMinMergedExtent) {
          extentZ = kMinMergedExtent;
        }
        float extentX = std::max(ground.mExtent.x, other.mExtent.x);
        if (extentX < kMinMergedExtent) {
          extentX = kMinMergedExtent;
        }
        const float speed = std::min(ground.mSpeed, other.mSpeed);

        other.mCenter = ground.mCenter;
        other.mExtent = moho::SCoordsVec2{extentX, extentZ};
        other.mSpeed = speed;
        ground.mExtent = moho::SCoordsVec2{extentX, extentZ};
        ground.mSpeed = speed;
      }
    }
  }

  /**
   * The leader lookup `CAiFormationInstance::GetLeader` and `GetOffsetInfoLeader` below share: the group's own leader,
   * except that an air group (layer 1) follows the leader of the first ground group whose overlap box it intersects.
   */
  [[nodiscard]] moho::Unit* ResolveGroupLeader(
    moho::CFormationInstance& formation,
    const std::int32_t layer,
    moho::SOffsetInfo& info
  )
  {
    moho::Unit* const own = info.GetLeader(); // asked in any case: it elects the group's leader
    moho::SOffsetInfo& followed = formation.GetFollowedGroup(layer, info);
    return &followed == &info ? own : followed.GetLeader();
  }

  /**
   * The leader `Update` drives one group by: `ResolveGroupLeader`, then for
   * guard formations the unit that leader is guarding instead.
   */
  [[nodiscard]] moho::Unit* GetOffsetInfoLeader(
    const std::int32_t layer,
    moho::CAiFormationInstance& formation,
    moho::SOffsetInfo& info
  )
  {
    moho::Unit* const leader = ResolveGroupLeader(formation, layer, info);
    if (formation.mCommandType != moho::EUnitCommandType::UNITCOMMAND_Guard || leader == nullptr) {
      return leader;
    }
    return leader->IsUnit()->GuardedUnitRef.GetObjectPtr();
  }

  /**
   * When `mPlanUpdate` is set it clears the flag, drops dead units, tears the current plan down and rebuilds it:
   * `RemoveDeadUnits` -> `CleanupFormation` -> `UpdateFormation`, in that order.
   */
  void RefreshFormationPlanIfRequested(
    moho::CFormationInstance& formation
  )
  {
    if (formation.mPlanUpdate == 0u) {
      return;
    }

    formation.mPlanUpdate = 0u;
    (void)formation.RemoveDeadUnits(nullptr);
    formation.CleanupFormation();
    formation.UpdateFormation();
  }

  /**
   * Converts one world-space slot position to footprint-anchored grid cell
   * coordinates and asks `COORDS_CanMoveAt` whether the unit can occupy it.
   */
  [[nodiscard]] bool UnitCanMoveAt(
    moho::Unit* const unit,
    const moho::SCoordsVec2& position,
    moho::COGrid* const grid
  )
  {
    const moho::SFootprint& footprint = unit->GetFootprint();
    moho::SOCellPos cell = footprint.ToCellPos(moho::math::Vector3f{position.x, 0.0f, position.z});
    return moho::COORDS_CanMoveAt(&cell, grid, unit, false, nullptr);
  }

  /**
   * What `CAiFormationInstance::FindSlotFor` asks of a position the unit's footprint fits on: the unit may move there,
   * it lies in the unit's area, and no other unit of the formation has it.
   */
  [[nodiscard]] bool FormationSlotIsFree(
    const moho::CAiFormationInstance& formation,
    const moho::SCoordsVec2& position,
    const std::int32_t maxSize,
    const bool useWholeMap,
    const std::int32_t layer,
    moho::Unit* const unit
  )
  {
    if (!UnitCanMoveAt(unit, position, formation.mSim->mOGrid)) {
      return false;
    }
    if (!formation.mSim->mMapData->IsWithin(
          moho::math::Vector3f{position.x, 0.0f, position.z}, static_cast<float>(maxSize), useWholeMap
        )) {
      return false;
    }
    return formation.PosIsFree(position, maxSize, layer);
  }

  /**
   * One unit's position relative to the formation's mean, built during
   * `RunScript` phase 4.
   */
  struct SFormationRunScriptUnitDesc
  {
    moho::IUnit* unit;
    moho::math::Vector3f relative;
    moho::math::Vector3f relativeRotated;
    float weight;
  };

  /**
   * One formation-slot candidate scored for greedy unit assignment.
   */
  struct SFormationRunScriptCandidate
  {
    SFormationRunScriptCandidate() = default;

    SFormationRunScriptCandidate(const SFormationRunScriptCandidate&) = default;

    SFormationRunScriptCandidate& operator=(const SFormationRunScriptCandidate&) = default;

    moho::math::Vector3f position;
    moho::math::Vector3f anchorDelta;
    float distanceSq; // sort key
    float weight;
    moho::EntityCategorySet category;
  };

  /**
   * Comparator for the `fa::sort(candidates.begin(), candidates.end(), ...)` call in `RunScript` phase 6 below:
   * candidates are ordered by *decreasing* squared distance, the far slots first.
   */
  [[nodiscard]] bool CompareRunScriptCandidateByDistanceSq(
    const SFormationRunScriptCandidate& lhs,
    const SFormationRunScriptCandidate& rhs
  ) noexcept
  {
    return lhs.distanceSq > rhs.distanceSq;
  }
} // namespace

namespace moho
{
  /**
   * Default state for a fresh group. The body re-clears the (already empty) unit map and re-drops the (already null)
   * leader -- around the scalar defaults.
   */
  SOffsetInfo::SOffsetInfo()
  {
    mUnitOffsets.clear();
    mPos = moho::math::Vector3f::ZERO;
    mSlotCenter = SCoordsVec2{0.0f, 0.0f};
    mCenter = SCoordsVec2{0.0f, 0.0f};
    mDynamicOffset = SCoordsVec2{0.0f, 0.0f};
    mExtent = SCoordsVec2{2.0f, 2.0f};
    mUseDynamicOffset = false;
    mInFormation = false;
    mSpeed = scfa::pInf;
    mAvgDistToTarget = 0.0f;
    mLeader.Set(nullptr);
  }

  /**
   * Axis-aligned overlap test of the two groups' `mCenter +/- mExtent`
   * boxes, X first, then Z.
   */
  bool SOffsetInfo::Overlaps(
    const SOffsetInfo& other
  ) const noexcept
  {
    // Each test only rejects on an ordered `lo > hi`, so a NaN bound counts as
    // overlap.
    if ((mCenter.x - mExtent.x) > (other.mExtent.x + other.mCenter.x)) {
      return false;
    }
    if ((other.mCenter.x - other.mExtent.x) > (mExtent.x + mCenter.x)) {
      return false;
    }
    if ((mCenter.z - mExtent.z) > (other.mExtent.z + other.mCenter.z)) {
      return false;
    }
    if ((other.mCenter.z - other.mExtent.z) > (mExtent.z + mCenter.z)) {
      return false;
    }
    return true;
  }

  /**
   * Returns the cached leader. When `mLeader` is empty, walks the unit map in key order for the live unit with the
   * highest `mLeaderPriority` (strictly above zero) and rebinds `mLeader` to it.
   */
  Unit* SOffsetInfo::GetLeader()
  {
    if (!mLeader.HasValue()) {
      Unit* best = nullptr;
      std::int32_t bestPriority = 0;
      for (auto& [entityId, info] : mUnitOffsets) {
        Unit* const unit = AsUnit(info.mUnit);
        if (unit != nullptr && info.mLeaderPriority > bestPriority) {
          bestPriority = info.mLeaderPriority;
          best = unit;
        }
      }
      mLeader.Set(best);
    }

    return AsUnit(mLeader);
  }

  /**
   * `RIndexed::SetCount` slot of the `fastvector<SOffsetInfo>` reflection descriptor: resizes the reflected group
   * vector, copy-constructing any appended groups from one default-constructed prototype.
   */
  void SetFastVectorSOffsetInfoCount(
    void* const vector,
    const int count
  )
  {
    auto& groups = *static_cast<scfa::fastvector_n<SOffsetInfo, 2>*>(vector);
    groups.Resize(static_cast<std::size_t>(count), SOffsetInfo());
  }

  /**
   * Reads the serialized group count, grows the reflected `fastvector<SOffsetInfo>` to that count -- copy-filling
   * appended groups from a freshly default-constructed prototype.
   */
  void LoadFastVectorSOffsetInfo(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const groups = static_cast<scfa::fastvector_n<SOffsetInfo, 2>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(groups != nullptr);
    if (!archive || !groups) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);
    groups->Resize(count, SOffsetInfo());

    scfa::RType* const elementType = scfa::RTypeOf<moho::SOffsetInfo>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(elementType, &(*groups)[i], owner);
    }
  }

  /**
   * Writes one reflected `fastvector<SOffsetInfo>` payload as archive count
   * plus per-group reflected serialization, mirroring `LoadFastVectorSOffsetInfo`.
   */
  void SaveFastVectorSOffsetInfo(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const groups = static_cast<scfa::fastvector_n<SOffsetInfo, 2>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(groups != nullptr);
    if (!archive || !groups) {
      return;
    }

    const unsigned int count = static_cast<unsigned int>(groups->size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = scfa::RTypeOf<moho::SOffsetInfo>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, &(*groups)[i], owner);
    }
  }

  /**
   * `RIndexed::SetCount` slot of the `fastvector<SAssignedLocInfo>` descriptor. Resizes the reflected slot vector,
   * filling appended entries from a zeroed prototype.
   */
  void SetFastVectorSAssignedLocInfoCount(
    void* const vector,
    const int count
  )
  {
    auto& slots = *static_cast<scfa::fastvector_n<SAssignedLocInfo, 16>*>(vector);
    slots.Resize(static_cast<std::size_t>(count), SAssignedLocInfo{});
  }

  /**
   * Reads the serialized slot count, resizes the reflected `fastvector<SAssignedLocInfo>` filling appended entries from
   * a zeroed prototype, then deserializes each 0x10 entry through `ReadArchive::Read`.
   */
  void LoadFastVectorSAssignedLocInfo(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const slots = static_cast<scfa::fastvector_n<SAssignedLocInfo, 16>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(slots != nullptr);
    if (!archive || !slots) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);
    slots->Resize(count, SAssignedLocInfo{});

    scfa::RType* const elementType = scfa::RTypeOf<moho::SAssignedLocInfo>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(elementType, &(*slots)[i], owner);
    }
  }

  /**
   * Writes one reflected `fastvector<SAssignedLocInfo>` payload as archive count plus per-entry reflected
   * serialization, mirroring `LoadFastVectorSAssignedLocInfo`.
   */
  void SaveFastVectorSAssignedLocInfo(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const slots = static_cast<scfa::fastvector_n<SAssignedLocInfo, 16>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(slots != nullptr);
    if (!archive || !slots) {
      return;
    }

    const unsigned int count = static_cast<unsigned int>(slots->size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = scfa::RTypeOf<moho::SAssignedLocInfo>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, &(*slots)[i], owner);
    }
  }

  /**
   * Initializes one assigned slot from `(position, size, layer)`.
   */
  SAssignedLocInfo::SAssignedLocInfo(
    const SCoordsVec2& position,
    const std::int32_t size,
    const std::int32_t layer
  ) noexcept
    : mPos(position)
    , mSize(size)
    , mLayer(layer)
  {}

  /**
   * Loads one assigned slot: position, footprint size and layer.
   */
  void SAssignedLocInfo::MemberDeserialize(
    SAssignedLocInfo* const slot,
    scfa::ReadArchive* const archive
  )
  {
    if (!archive || !slot) {
      return;
    }

    const scfa::RRef ownerRef{};
    scfa::RType* const coordsType = scfa::RTypeOf<moho::SCoordsVec2>();
    SCFA_ASSERT(coordsType != nullptr);
    if (coordsType) {
      archive->Read(coordsType, &slot->mPos, ownerRef);
    }

    archive->ReadInt(&slot->mSize);
    archive->ReadInt(&slot->mLayer);
  }

  /**
   * Stores one assigned slot: position, footprint size and layer.
   */
  void SAssignedLocInfo::MemberSerialize(
    const SAssignedLocInfo* const slot,
    scfa::WriteArchive* const archive
  )
  {
    if (!archive || !slot) {
      return;
    }

    const scfa::RRef ownerRef{};
    scfa::RType* const coordsType = scfa::RTypeOf<moho::SCoordsVec2>();
    SCFA_ASSERT(coordsType != nullptr);
    if (coordsType) {
      archive->Write(coordsType, &slot->mPos, ownerRef);
    }

    archive->WriteInt(slot->mSize);
    archive->WriteInt(slot->mLayer);
  }

  /**
   * Loads one unit slot: weak-unit link, leader priority, 2D offset, 3D
   * target position, heading angle, both distances and the weight.
   */
  void SUnitOffsetInfo::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    scfa::RType* const weakPtrType = scfa::RTypeOf<moho::WeakPtr<moho::IUnit>>();
    SCFA_ASSERT(weakPtrType != nullptr);
    if (weakPtrType) {
      archive->Read(weakPtrType, &mUnit, ownerRef);
    }

    archive->ReadInt(&mLeaderPriority);

    scfa::RType* const coordsType = scfa::RTypeOf<moho::SCoordsVec2>();
    SCFA_ASSERT(coordsType != nullptr);
    if (coordsType) {
      archive->Read(coordsType, &mOffset, ownerRef);
    }

    scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
    SCFA_ASSERT(vectorType != nullptr);
    if (vectorType) {
      archive->Read(vectorType, &mTargetPos, ownerRef);
    }

    archive->ReadFloat(&mHeadingAngle);
    archive->ReadFloat(&mDistToTarget);
    archive->ReadFloat(&mDistFromLeader);
    archive->ReadFloat(&mWeight);
  }

  /**
   * Stores one unit slot: weak-unit link, leader priority, 2D offset, 3D
   * target position, heading angle, both distances and the weight.
   */
  void SUnitOffsetInfo::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    scfa::RType* const weakPtrType = scfa::RTypeOf<moho::WeakPtr<moho::IUnit>>();
    SCFA_ASSERT(weakPtrType != nullptr);
    if (weakPtrType) {
      archive->Write(weakPtrType, &mUnit, ownerRef);
    }

    archive->WriteInt(mLeaderPriority);

    scfa::RType* const coordsType = scfa::RTypeOf<moho::SCoordsVec2>();
    SCFA_ASSERT(coordsType != nullptr);
    if (coordsType) {
      archive->Write(coordsType, &mOffset, ownerRef);
    }

    scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
    SCFA_ASSERT(vectorType != nullptr);
    if (vectorType) {
      archive->Write(vectorType, &mTargetPos, ownerRef);
    }

    archive->WriteFloat(mHeadingAngle);
    archive->WriteFloat(mDistToTarget);
    archive->WriteFloat(mDistFromLeader);
    archive->WriteFloat(mWeight);
  }

  /**
   * Writes one group: the whole unit map, position, the four coordinate pairs, both flags, both scalars and the leader
   * weak-link, each through its reflected RTTI serializer.
   */
  void SOffsetInfo::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    scfa::RType* const mapType = scfa::RTypeOf<UnitOffsetMap>();
    SCFA_ASSERT(mapType != nullptr);
    if (mapType) {
      archive->Write(mapType, &mUnitOffsets, ownerRef);
    }

    scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
    SCFA_ASSERT(vectorType != nullptr);
    if (vectorType) {
      archive->Write(vectorType, &mPos, ownerRef);
    }

    scfa::RType* const coordsType = scfa::RTypeOf<moho::SCoordsVec2>();
    SCFA_ASSERT(coordsType != nullptr);
    if (coordsType) {
      archive->Write(coordsType, &mSlotCenter, ownerRef);
      archive->Write(coordsType, &mCenter, ownerRef);
      archive->Write(coordsType, &mDynamicOffset, ownerRef);
      archive->Write(coordsType, &mExtent, ownerRef);
    }

    archive->WriteBool(mUseDynamicOffset);
    archive->WriteBool(mInFormation);
    archive->WriteFloat(mSpeed);
    archive->WriteFloat(mAvgDistToTarget);

    scfa::RType* const weakPtrType = scfa::RTypeOf<moho::WeakPtr<moho::IUnit>>();
    SCFA_ASSERT(weakPtrType != nullptr);
    if (weakPtrType) {
      archive->Write(weakPtrType, &mLeader, ownerRef);
    }
  }

  /**
   * Reflection save-callback facade: forwards one `SOffsetInfo` payload to `SOffsetInfo::MemberSerialize`; `version`
   * and the owner-ref are unused by the member.
   */
  void SOffsetInfoSerializer::Serialize(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const offsetInfo = static_cast<SOffsetInfo*>(objectPtr);
    if (offsetInfo != nullptr) {
      offsetInfo->MemberSerialize(archive);
    }
  }

  /**
   * Read mirror of `MemberSerialize`: reads the unit map, position, four coordinate pairs, two flags, two scalars and
   * the leader weak-link, each through its reflected RTTI serializer.
   */
  void SOffsetInfo::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    scfa::RType* const mapType = scfa::RTypeOf<UnitOffsetMap>();
    SCFA_ASSERT(mapType != nullptr);
    if (mapType) {
      archive->Read(mapType, &mUnitOffsets, ownerRef);
    }

    scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
    SCFA_ASSERT(vectorType != nullptr);
    if (vectorType) {
      archive->Read(vectorType, &mPos, ownerRef);
    }

    scfa::RType* const coordsType = scfa::RTypeOf<moho::SCoordsVec2>();
    SCFA_ASSERT(coordsType != nullptr);
    if (coordsType) {
      archive->Read(coordsType, &mSlotCenter, ownerRef);
      archive->Read(coordsType, &mCenter, ownerRef);
      archive->Read(coordsType, &mDynamicOffset, ownerRef);
      archive->Read(coordsType, &mExtent, ownerRef);
    }

    archive->ReadBool(&mUseDynamicOffset);
    archive->ReadBool(&mInFormation);
    archive->ReadFloat(&mSpeed);
    archive->ReadFloat(&mAvgDistToTarget);

    scfa::RType* const weakPtrType = scfa::RTypeOf<moho::WeakPtr<moho::IUnit>>();
    SCFA_ASSERT(weakPtrType != nullptr);
    if (weakPtrType) {
      archive->Read(weakPtrType, &mLeader, ownerRef);
    }
  }

  /**
   * Reflection load-callback facade: forwards one `SOffsetInfo` payload to `SOffsetInfo::MemberDeserialize`; `version`
   * and the owner-ref are unused by the member.
   */
  void SOffsetInfoSerializer::Deserialize(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const offsetInfo = static_cast<SOffsetInfo*>(objectPtr);
    if (offsetInfo != nullptr) {
      offsetInfo->MemberDeserialize(archive);
    }
  }

  /**
   * Writes the reflected base payload, then the owning Lua-state and game-rules references as unowned tracked pointers,
   * then every formation field in a fixed order.
   */
  void CFormationInstance::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (archive == nullptr) {
      return;
    }

    auto* const self = const_cast<CFormationInstance*>(this);
    const scfa::RRef ownerRef{};

    // Writing this object's own type here re-entered this function until the
    // stack ran out.
    archive->Write(scfa::RTypeOf<moho::IFormationInstance>(), self, ownerRef);

    scfa::RRef pointerRef{};
    pointerRef = scfa::MakeRRef<LuaPlus::LuaState>(mState);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);
    pointerRef = scfa::MakeRRef<moho::RRuleGameRules>(mGamerules);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    WriteFormationField(archive, scfa::RTypeOf<moho::EUnitCommandType>(), &self->mCommandType, ownerRef);
    WriteFormationField(
      archive, scfa::RTypeOf<scfa::fastvector<moho::WeakPtr<moho::IUnit>>>(), &self->mUnits, ownerRef
    );
    WriteFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::SOffsetInfo>>(), &self->mOffsetInfo[0], ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::SOffsetInfo>>(), &self->mOffsetInfo[1], ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::SAssignedLocInfo>>(), &self->mSlots, ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<CoordMap>(), &self->mFormationPosCache, ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<CoordMap>(), &self->mOffsetPosCache, ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<moho::math::Vector3<float>>(), &self->mForwardVector, ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<moho::math::Quaternionf>(), &self->mOrientation, ownerRef);
    WriteFormationField(archive, scfa::RTypeOf<moho::math::Quaternionf>(), &self->mOrientationChange, ownerRef);

    archive->WriteString(&self->mScriptName);
    WriteFormationField(archive, scfa::RTypeOf<moho::SCoordsVec2>(), &self->mCoords, ownerRef);
    archive->WriteFloat(mScale);
    archive->WriteBool(mPlanUpdate != 0u);
    archive->WriteInt(mMaxSize);
  }

  /**
   * Reads the eighteen fields back in the order `MemberSerialize` wrote them. The two owning references come back
   * through typed pointer readers, which is what re-establishes tracking for the Lua state and the game rules.
   */
  void CFormationInstance::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->Read(scfa::RTypeOf<moho::IFormationInstance>(), this, ownerRef);

    (void)archive->ReadPointer(&mState, &ownerRef);
    (void)archive->ReadPointer(&mGamerules, &ownerRef);

    ReadFormationField(archive, scfa::RTypeOf<moho::EUnitCommandType>(), &mCommandType, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::WeakPtr<moho::IUnit>>>(), &mUnits, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::SOffsetInfo>>(), &mOffsetInfo[0], ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::SOffsetInfo>>(), &mOffsetInfo[1], ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<scfa::fastvector<moho::SAssignedLocInfo>>(), &mSlots, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<CoordMap>(), &mFormationPosCache, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<CoordMap>(), &mOffsetPosCache, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<moho::math::Vector3<float>>(), &mForwardVector, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<moho::math::Quaternionf>(), &mOrientation, ownerRef);
    ReadFormationField(archive, scfa::RTypeOf<moho::math::Quaternionf>(), &mOrientationChange, ownerRef);

    archive->ReadString(&mScriptName);
    ReadFormationField(archive, scfa::RTypeOf<moho::SCoordsVec2>(), &mCoords, ownerRef);
    archive->ReadFloat(&mScale);

    bool planUpdate = false;
    archive->ReadBool(&planUpdate);
    mPlanUpdate = planUpdate ? 1u : 0u;

    archive->ReadInt(&mMaxSize);
#if SCFA_ARCH_64BIT // sim_FormationIndex
    InvalidateMemberIndex();
    InvalidateLinkIndex();
#endif
  }

  /**
   * Constructs/preregisters RTTI metadata for `SUnitOffsetInfo`.
   */
  scfa::RType* preregister_SUnitOffsetInfoTypeInfo()
  {
    static SUnitOffsetInfoTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SUnitOffsetInfo), &typeInfo);
    SUnitOffsetInfo::sType = &typeInfo;
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `SAssignedLocInfo`.
   */
  scfa::RType* preregister_SAssignedLocInfoTypeInfo()
  {
    static SAssignedLocInfoTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SAssignedLocInfo), &typeInfo);
    SAssignedLocInfo::sType = &typeInfo;
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `IFormationInstance`.
   */
  scfa::RType* preregister_IFormationInstanceTypeInfo()
  {
    static IFormationInstanceTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(IFormationInstance), &typeInfo);
    IFormationInstance::sType = &typeInfo;
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for
   * `std::map<EntId,SUnitOffsetInfo>`.
   */
  scfa::RType* preregister_RMapType_EntId_SUnitOffsetInfo()
  {
    static RMapType_EntId_SUnitOffsetInfo typeInfo;
    scfa::PreRegisterRType(typeid(UnitOffsetMap), &typeInfo);
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for
   * `Broadcaster<EFormationdStatus>`.
   */
  scfa::RType* preregister_RBroadcasterRType_EFormationdStatus()
  {
    static RBroadcasterRType_EFormationdStatus typeInfo;
    scfa::PreRegisterRType(typeid(Broadcaster<EFormationdStatus>), &typeInfo);
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `Listener<EFormationdStatus>`.
   */
  scfa::RType* preregister_RListenerRType_EFormationdStatus()
  {
    static RListenerRType_EFormationdStatus typeInfo;
    scfa::PreRegisterRType(typeid(Listener<EFormationdStatus>), &typeInfo);
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `std::map<EntId,SCoordsVec2>`.
   */
  scfa::RType* preregister_RMapType_EntId_SCoordsVec2()
  {
    static RMapType_EntId_SCoordsVec2 typeInfo;
    scfa::PreRegisterRType(typeid(CoordMap), &typeInfo);
    return &typeInfo;
  }

  /**
   * Base implementation: no leader distance, always zero.
   */
  float CFormationInstance::GetDistFromLeader(
    IUnit* const,
    SOffsetInfo* const
  )
  {
    return 0.0f;
  }

  /**
   * Base implementation: every unit has priority 1.
   */
  std::int32_t CFormationInstance::GetPriority(
    IUnit* const,
    SOffsetInfo* const
  )
  {
    return 1;
  }

  /**
   * Base implementation: zero formation speed; `CAiFormationInstance`
   * overrides it with the group-relative speed computation.
   */
  float CFormationInstance::CalcFormationSpeed(
    IUnit* const,
    float* const,
    SOffsetInfo* const
  )
  {
    return 0.0f;
  }

  /**
   * Base implementation: no leader, always null.
   */
  Unit* CFormationInstance::GetLeader(
    IUnit* const,
    SOffsetInfo* const
  )
  {
    return nullptr;
  }

  SOffsetInfo& CFormationInstance::GetFollowedGroup(
    const std::int32_t layer,
    SOffsetInfo& info
  )
  {
    if (layer == kAirFormationLayer) {
      for (SOffsetInfo& ground : mOffsetInfo[kGroundFormationLayer]) {
        if (ground.Overlaps(info)) {
          return ground;
        }
      }
    }
    return info;
  }

  /**
   * Base implementation: hands `pos` straight back through `dest` without
   * consulting the assigned-slot table.
   */
  SCoordsVec2* CFormationInstance::FindSlotFor(
    SCoordsVec2* const dest,
    const SCoordsVec2* const pos,
    IUnit* const
  )
  {
    *dest = *pos;
    return dest;
  }

  /**
   * Reference count zero, listener ring self-linked (the `Broadcaster` member's own constructor), no Lua state, rules
   * or command, every container on its inline storage with both cache heads standing (the members' own constructors).
   */
  CFormationInstance::CFormationInstance()
    : mState(nullptr)
    , mGamerules(nullptr)
    , mCommandType(EUnitCommandType::UNITCOMMAND_None)
  {
    const float quietNan = scfa::NaN;
    mCoords.x = quietNan;
    mCoords.z = quietNan;
    mPlanUpdate = 0u;
    mMaxSize = 0;
    mScale = 0.0f;
  }

#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
  namespace
  {
    /**
     * Memory of freed formations, for the next ones only: a unit can still point to one (`SInfoCache`) and then reads
     * its number, which is 0 once it is freed.
     */
    struct SFormationMemory
    {
      std::mutex mLock;
      std::vector<void*> mFree;
    } sFormationMemory;
  } // namespace
#endif

  void* CAiFormationInstance::operator new(
    const std::size_t size
  )
  {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    void* block = nullptr;
    {
      const std::scoped_lock lock(sFormationMemory.mLock);
      if (!sFormationMemory.mFree.empty()) {
        block = sFormationMemory.mFree.back();
        sFormationMemory.mFree.pop_back();
      }
    }
    if (block == nullptr) {
      block = SimBlockLane::AllocateObject(size);
    }
    SimBlockLane::SetNumber(block, SimBlockLane::Take());
    return block;
#else
    return ::operator new(size);
#endif
  }

  void CAiFormationInstance::operator delete(
    void* const block,
    const std::size_t
  ) noexcept
  {
    if (block == nullptr) {
      return;
    }
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    SimBlockLane::Return(SimBlockLane::NumberOf(block));
    SimBlockLane::SetNumber(block, SimBlockLane::kNone);
    const std::scoped_lock lock(sFormationMemory.mLock);
    sFormationMemory.mFree.push_back(block);
#else
    ::operator delete(block);
#endif
  }

  /**
   * A standalone out-of-line body for this constructor exists - every construction site found
   * (`moho::CAiFormationInstance::operator new`) inlines this exact sequence instead of calling out to it.
   */
  CAiFormationInstance::CAiFormationInstance()
    : CFormationInstance()
    , mSim(nullptr)
  {}

  /**
   * Inlined into `CAiFormationDBImpl::NewFormation`: `::operator new`, the base constructor with the sim's rules
   * and Lua state, the `CAiFormationInstance` vtable, then `mSim`.
   */
  CAiFormationInstance::CAiFormationInstance(
    Sim* const sim,
    RRuleGameRules* const rules,
    const EUnitCommandType commandType,
    LuaPlus::LuaState* const state,
    const scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
    const char* const name,
    const SCoordsVec2& coords,
    const moho::math::Quaternionf& orientation
  )
    : CFormationInstance(rules, commandType, state, units, name, coords, orientation)
    , mSim(sim)
  {}

  /**
   * Resets the transient plan, unregisters this instance from the owning
   * formation DB, then lets `~CFormationInstance` tear the members down.
   */
  CAiFormationInstance::~CAiFormationInstance()
  {
    CleanupFormation();
    mSim->mFormationDB->RemoveFormation(this);
  }

  /**
   * referenced by nothing Reads the serialized base-formation payload, then restores `mSim` as an unowned tracked
   * pointer.
   */
  void CAiFormationInstance::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    scfa::RType* const baseType = scfa::RTypeOf<moho::CFormationInstance>();
    SCFA_ASSERT(baseType != nullptr);
    if (baseType) {
      archive->Read(baseType, this, owner);
    }

    mSim = ReadPointerSim(archive, owner);

    // Added in our engine implementation (replay keyframes): see
    // SIM_NoteKeyframeBlock.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      std::uint64_t saved = 0;
      archive->ReadUInt64(&saved);
      SIM_NoteKeyframeBlock(saved, this);
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      SimBlockLane::SetNumber(this, saved);
      SimBlockLane::NoteUsed(saved);
#endif
    }
  }

  /**
   * referenced by nothing Writes the serialized base-formation payload, then saves `mSim` as an unowned tracked
   * pointer.
   */
  void CAiFormationInstance::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    scfa::RType* const baseType = scfa::RTypeOf<moho::CFormationInstance>();
    SCFA_ASSERT(baseType != nullptr);
    if (baseType) {
      archive->Write(baseType, this, owner);
    }

    WritePointerSim(archive, mSim, owner);

    // Added in our engine implementation (replay keyframes): see
    // SIM_NoteKeyframeBlock.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      archive->WriteUInt64(SimBlockLane::NumberOf(this));
#else
      archive->WriteUInt64(reinterpret_cast<std::uintptr_t>(this));
#endif
    }
  }

  /**
   * Copies the formation centre into `outCoords`.
   */
  SCoordsVec2* CFormationInstance::GetCoords(
    SCoordsVec2* const outCoords
  ) const
  {
    outCoords->x = mCoords.x;
    outCoords->z = mCoords.z;
    return outCoords;
  }

  /**
   * Moves the formation centre when the new one differs (i.e. plain `!=`) and
   * is not NaN itself, dropping every assigned slot and both caches.
   */
  void CFormationInstance::SetCoords(
    const SCoordsVec2& coords
  )
  {
    if (mCoords.x != coords.x || mCoords.z != coords.z) {
      if (!std::isnan(coords.x) && !std::isnan(coords.z)) {
        mCoords = coords;
        ClearSlotCaches();
      }
    }
  }

  /**
   * Self-links the listener ring, stamps the Lua state/game-rules/command-type fields, and copies the caller's initial
   * unit set into `mUnits`.
   */
  CFormationInstance::CFormationInstance(
    RRuleGameRules* const rules,
    const EUnitCommandType commandType,
    LuaPlus::LuaState* const state,
    const scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
    const char* const name,
    const SCoordsVec2& coords,
    const moho::math::Quaternionf& orientation
  )
    : mState(state)
    , mGamerules(rules)
    , mCommandType(commandType)
    , mUnits(units)
    , mForwardVector(moho::math::Vector3f::ZERO)
    , mOrientation(orientation)
    , mOrientationChange(kZeroQuaternion)
    , mScriptName(name)
    , mCoords(coords)
    , mScale(1.0f)
    , mPlanUpdate(0)
    , mMaxSize(0)
  {
    const moho::math::Vector3f groundPoint{mCoords.x, 0.0f, mCoords.z};
    if (!IsValidVector3f(groundPoint)) {
      return;
    }

    if (mOrientation != kZeroQuaternion) {
      mForwardVector = moho::QuatForwardAxis(mOrientation);
    }

    ClearSlotCaches();
    UpdateFormation();
  }

  CFormationInstance* CFormationInstance::Create(
    RRuleGameRules* const rules,
    LuaPlus::LuaState* const state,
    const scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
    const char* const name,
    const SCoordsVec2& coords,
    const moho::math::Quaternionf& orientation
  )
  {
    void* const storage = ::operator new(sizeof(CFormationInstance));
    return new (storage)
      CFormationInstance(rules, EUnitCommandType::UNITCOMMAND_None, state, units, name, coords, orientation);
  }

  /**
   * Resets the transient formation plan.
   */
  CFormationInstance::~CFormationInstance()
  {
    CleanupFormation();
  }

  /**
   * The three-step slot reset inlined (`SetCoords`).
   */
  void CFormationInstance::ClearSlotCaches()
  {
    UNIT_NoteInputObject(this);
    mSlots.ResetStorageToInline();
    mFormationPosCache.clear();
    mOffsetPosCache.clear();
  }

  /**
   * Resets transient formation-plan state so a fresh plan can be recomputed: clears the assigned slots and both caches,
   * zeroes the orientation change.
   */
  void CFormationInstance::CleanupFormation()
  {
    ClearSlotCaches();
    mOrientationChange = kZeroQuaternion;

    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      mOffsetInfo[layer].ResetStorageToInline();
    }
#if SCFA_ARCH_64BIT // sim_FormationIndex
    InvalidateMemberIndex();
#endif
  }

  /**
   * When a plan update is pending, clears the pending flag and runs one cleanup+rebuild pass: drops dead unit links,
   * resets transient formation state, and rebuilds the formation plan.
   */
  void CFormationInstance::Update()
  {
    RefreshFormationPlanIfRequested(*this);
  }

  /**
   * Returns number of unit links currently held by this formation.
   */
  int CFormationInstance::UnitCount() const
  {
    return static_cast<int>(mUnits.size());
  }

  /**
   * Classifies the unit into its formation layer: air-motion blueprints get
   * layer 1, everything else layer 0. The value indexes `mOffsetInfo`.
   */
  std::int32_t CFormationInstance::GetLayer(
    IUnit* const unit
  ) const
  {
    const bool isAirLayer = unit->GetBlueprint()->Physics.MotionType == RULEUMT_Air;
    return isAirLayer ? kAirFormationLayer : kGroundFormationLayer;
  }

  /**
   * `info`'s slot for `id` (sim_FormationIndex: from the formation's member index when it has one).
   */
  [[nodiscard]] static SUnitOffsetInfo* UnitSlotIn(
    const CFormationInstance& formation,
    SOffsetInfo* const info,
    const EntId id
  )
  {
#if SCFA_ARCH_64BIT // sim_FormationIndex
    return formation.FindUnitInfo(info, id);
#else
    (void)formation;
    return info->mUnitOffsets.try_get(id);
#endif
  }

#if SCFA_ARCH_64BIT
  bool sim_FormationIndex = true;
  TConVar<bool> gTConVar_sim_FormationIndex(
    "sim_FormationIndex",
    "64-bit: a formation of sim_FormationIndexMin or more units answers which of its groups holds a unit, that group's "
    "slot for it, "
    "and whether it links the unit from two hash indexes instead of walking its groups' maps and its unit list; "
    "formation updates work out the leader's heading error and off-slot test once per group (same sim).",
    &sim_FormationIndex
  );
  bool sim_FormationIndexCheck = false;
  TConVar<bool> gTConVar_sim_FormationIndexCheck(
    "sim_FormationIndexCheck",
    "With sim_FormationIndex: also walk the groups and the unit list for every indexed answer and log "
    "FORMATIONINDEX mismatch lines when the two differ.",
    &sim_FormationIndexCheck
  );
  int sim_FormationIndexMin = 2;
  TConVar<int> gTConVar_sim_FormationIndexMin(
    "sim_FormationIndexMin",
    "With sim_FormationIndex: the smallest number of units a formation needs to answer from its indexes; a smaller "
    "one walks its groups' maps and its unit list (same sim).",
    &sim_FormationIndexMin
  );

  bool sim_FormationAhead = true;
  TConVar<bool> gTConVar_sim_FormationAhead(
    "sim_FormationAhead",
    "64-bit: while a formation update walks a group's units, it asks for the units eight places ahead, the line "
    "holding their navigator pointer four ahead and their navigator two ahead, so the loads overlap (loads only; "
    "same sim).",
    &sim_FormationAhead
  );

  /**
   * Added in our engine implementation (sim_FormationAhead): the units a few places ahead of a walk over a
   * group's slot map, asked for early. It only loads: every value it reads decides nothing but which address
   * to ask for next.
   */
  class CFormationWalkAhead
  {
  public:
    using Map = fa::map<EntId, SUnitOffsetInfo>;

    explicit CFormationWalkAhead(
      Map& map
    ) noexcept
      : mEnd(map.end())
      , mFar(map.end())
      , mMid(map.end())
      , mNear(map.end())
    {
      if (!sim_FormationAhead) {
        return;
      }
      mFar = mMid = mNear = map.begin();
      for (int i = 0; i < 8 && mFar != mEnd; ++i) {
        if (i < 4) {
          ++mMid;
        }
        if (i < 2) {
          ++mNear;
        }
        ++mFar;
      }
    }

    void Step() noexcept
    {
      if (mFar != mEnd) {
        if (const IUnit* const unit = mFar->second.mUnit.GetObjectPtr()) {
          __builtin_prefetch(unit);
        }
        ++mFar;
      }
      if (mMid != mEnd) {
        if (IUnit* const unit = mMid->second.mUnit.GetObjectPtr()) {
          if (const Unit* const runtime = unit->IsUnit()) {
            __builtin_prefetch(&runtime->AiNavigator);
          }
        }
        ++mMid;
      }
      if (mNear != mEnd) {
        if (IUnit* const unit = mNear->second.mUnit.GetObjectPtr()) {
          if (const Unit* const runtime = unit->IsUnit(); runtime != nullptr && runtime->AiNavigator != nullptr) {
            const char* const navigator = reinterpret_cast<const char*>(runtime->AiNavigator);
            __builtin_prefetch(navigator);
            __builtin_prefetch(navigator + 64);
            __builtin_prefetch(navigator + 128);
          }
        }
        ++mNear;
      }
    }

  private:
    Map::iterator mEnd;
    Map::iterator mFar;
    Map::iterator mMid;
    Map::iterator mNear;
  };

  namespace
  {
    /**
     * Whether a formation of `units` answers from its indexes; a smaller one keeps the walks.
     */
    [[nodiscard]] bool WantsFormationIndex(
      const std::size_t units
    ) noexcept
    {
      return units >= static_cast<std::size_t>(std::max(sim_FormationIndexMin, 1));
    }

    /**
     * Check mode: one progress line per 2^16 indexed answers compared, so a run shows the index was used.
     */
    void CountFormationIndexCheck()
    {
      static constinit std::atomic<std::uint64_t> sChecked{0u}; // workers ask too, while they prepare the units' ticks
      const std::uint64_t checked = sChecked.fetch_add(1u, std::memory_order_relaxed) + 1u;
      if ((checked & 0xFFFFu) == 0u) {
        scfa::Logf("FORMATIONINDEX checked %llu indexed answers", static_cast<unsigned long long>(checked));
      }
    }

    void ReportFormationIndexMismatch(
      const char* const what,
      const EntId id,
      const void* const indexed,
      const void* const walked
    )
    {
      static std::uint32_t sMismatches = 0u;
      if (++sMismatches <= 50u) {
        scfa::Warnf(
          "FORMATIONINDEX mismatch: %s of entity 0x%08x: index %p, walk %p",
          what,
          static_cast<unsigned>(id),
          indexed,
          walked
        );
      }
    }
  } // namespace

  void CFormationInstance::RebuildMemberIndex() const
  {
    std::size_t total = 0u;
    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      for (const SOffsetInfo& group : mOffsetInfo[layer]) {
        total += group.mUnitOffsets.size();
      }
    }
    if (!WantsFormationIndex(total)) {
      mMemberIndex.Release();
      mMemberIndexState = 2u;
      return;
    }

    mMemberIndex.Reset(total);
    auto* const self = const_cast<CFormationInstance*>(this);
    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      for (SOffsetInfo& group : self->mOffsetInfo[layer]) {
        for (auto& [entityId, unitInfo] : group.mUnitOffsets) {
          bool inserted = false;
          SMemberSlot& slot = mMemberIndex.Insert(entityId, inserted);
          if (slot.mGroup[layer] == nullptr) { // the first group of the layer holding it, as the walks find it
            slot.mGroup[layer] = &group;
            slot.mInfo[layer] = &unitInfo;
          }
        }
      }
    }
    mMemberIndexState = 1u;
  }

  const CFormationInstance::SMemberSlot* CFormationInstance::FindMemberSlot(
    const EntId id
  ) const
  {
    if (!sim_FormationIndex) {
      return nullptr;
    }
    if (mMemberIndexState == 0u) {
      RebuildMemberIndex();
    }
    if (mMemberIndexState != 1u) {
      return nullptr;
    }
    static const SMemberSlot kAbsent{};
    const SMemberSlot* const slot = mMemberIndex.Find(id);
    return slot != nullptr ? slot : &kAbsent;
  }

  SUnitOffsetInfo* CFormationInstance::FindUnitInfo(
    SOffsetInfo* const info,
    const EntId id
  ) const
  {
    SUnitOffsetInfo* found = nullptr;
    bool indexed = false;
    if (const SMemberSlot* const slot = FindMemberSlot(id)) {
      for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
        if (slot->mGroup[layer] == info && info != nullptr) {
          found = slot->mInfo[layer]; // that group's own node for `id`
          indexed = true;
          break;
        }
      }
    }
    if (!indexed) {
      return info->mUnitOffsets.try_get(id);
    }
    if (sim_FormationIndexCheck) {
      CountFormationIndexCheck();
      SUnitOffsetInfo* const walked = info->mUnitOffsets.try_get(id);
      if (walked != found) {
        ReportFormationIndexMismatch("slot", id, found, walked);
      }
    }
    return found;
  }

  void CFormationInstance::ForgetMember(
    const EntId id,
    const std::int32_t layer
  )
  {
    if (mMemberIndexState != 1u) {
      return;
    }
    SMemberSlot* const slot = mMemberIndex.Find(id);
    if (slot == nullptr) {
      return;
    }
    slot->mGroup[layer] = nullptr;
    slot->mInfo[layer] = nullptr;
    for (SOffsetInfo& group : mOffsetInfo[layer]) {
      if (SUnitOffsetInfo* const info = group.mUnitOffsets.try_get(id)) {
        slot->mGroup[layer] = &group;
        slot->mInfo[layer] = info;
        break;
      }
    }
  }

  void CFormationInstance::RebuildLinkIndex() const
  {
    if (!WantsFormationIndex(mUnits.size())) {
      mLinkIndex.Release();
      mLinkIndexState = 2u;
      return;
    }
    mLinkIndex.Reset(mUnits.size());
    std::uint32_t position = 0u;
    for (const WeakPtr<IUnit>& link : mUnits) {
      if (const IUnit* const unit = link.GetObjectPtr()) {
        bool inserted = false;
        std::uint32_t& first = mLinkIndex.Insert(unit, inserted);
        if (inserted) {
          first = position;
        }
      }
      ++position;
    }
    mLinkIndexState = 1u;
  }

  void CFormationInstance::BuildIndexes() const
  {
    if (mMemberIndexState == 0u) {
      RebuildMemberIndex();
    }
    if (mLinkIndexState == 0u) {
      RebuildLinkIndex();
    }
  }

  int CFormationInstance::FindLink(
    const IUnit* const unit
  ) const
  {
    if (!sim_FormationIndex) {
      return -1;
    }
    if (mLinkIndexState == 0u) {
      RebuildLinkIndex();
    }
    if (mLinkIndexState != 1u) {
      return -1;
    }
    // Every live unit `mUnits` links was linked when the index was built or appended since (`AddUnit` adds it): a
    // link only ever drops to null. A hit is checked against its link, since a unit can take a dead one's address.
    int answer = 0;
    if (const std::uint32_t* const position = mLinkIndex.Find(unit)) {
      if (*position < mUnits.size() && mUnits[*position].GetObjectPtr() == unit) {
        answer = 1;
      } else {
        answer = -1; // stale: the scan decides
        InvalidateLinkIndex();
      }
    }
    if (sim_FormationIndexCheck && answer >= 0) {
      CountFormationIndexCheck();
      bool walked = false;
      for (const WeakPtr<IUnit>& link : mUnits) {
        if (link.GetObjectPtr() == unit) {
          walked = true;
          break;
        }
      }
      if (walked != (answer == 1)) {
        ReportFormationIndexMismatch(
          "link",
          unit->GetEntityId(),
          reinterpret_cast<const void*>(static_cast<std::uintptr_t>(answer)),
          reinterpret_cast<const void*>(static_cast<std::uintptr_t>(walked ? 1 : 0))
        );
      }
    }
    return answer;
  }
#endif

  /**
   * Returns the first group of the unit's layer whose unit map holds the unit's
   * entity id (`std::map::find`), warning and returning null when none does.
   */
  SOffsetInfo* CFormationInstance::GetOffsetInfo(
    IUnit* const unit
  )
  {
#if SCFA_ARCH_64BIT
    const std::int32_t layer = GetLayer(unit);
    if (const SMemberSlot* const slot = FindMemberSlot(unit->GetEntityId())) {
      SOffsetInfo* const indexed = slot->mGroup[layer];
      if (sim_FormationIndexCheck) {
        CountFormationIndexCheck();
        SOffsetInfo* walked = nullptr;
        for (SOffsetInfo& info : mOffsetInfo[layer]) {
          if (info.mUnitOffsets.contains(unit->GetEntityId())) {
            walked = &info;
            break;
          }
        }
        if (walked != indexed) {
          ReportFormationIndexMismatch("group", unit->GetEntityId(), indexed, walked);
        }
      }
      if (indexed != nullptr) {
        return indexed;
      }
      scfa::Warnf("unit %s not in this formation.", unit->GetBlueprint()->mBlueprintId.c_str());
      return nullptr;
    }
    for (SOffsetInfo& info : mOffsetInfo[layer]) {
#else
    for (SOffsetInfo& info : mOffsetInfo[GetLayer(unit)]) {
#endif
      if (info.mUnitOffsets.contains(unit->GetEntityId())) {
        return &info;
      }
    }

    scfa::Warnf("unit %s not in this formation.", unit->GetBlueprint()->mBlueprintId.c_str());
    return nullptr;
  }

  /**
   * Scales one script-local formation offset by `mScale`, rotates it by the
   * formation orientation when that is non-zero, then multiplies by the
   * slot-span scale `mMaxSize + 2`.
   */
  SCoordsVec2* CFormationInstance::ComputeRunScriptOffset(
    const SCoordsVec2* const sourceOffset,
    SCoordsVec2* const dest
  ) const
  {
    const moho::math::Vector3f scaled{sourceOffset->x * mScale, mScale * 0.0f, sourceOffset->z * mScale};

    float rotatedX = scaled.x;
    float rotatedZ = scaled.z;
    if (mOrientation != kZeroQuaternion) {
      moho::math::Vector3f rotated{};
      (void)MultQuadVec(&rotated, &scaled, &mOrientation);
      rotatedX = rotated.x;
      rotatedZ = rotated.z;
    }

    const float slotSpanScale = static_cast<float>(mMaxSize + 2);
    dest->x = slotSpanScale * rotatedX;
    dest->z = rotatedZ * slotSpanScale;
    return dest;
  }

  /**
   * Empties `layerUnitsOut`, then walks `candidateUnits`: every live unit whose
   * layer matches `layerIndex` is copied into `layerUnitsOut` and erased from
   * the shared list (the relinking shift, plus the tail unlink); units of a
   * different layer are left in place.
   */
  void CFormationInstance::PreRunScript(
    scfa::fastvector_n<WeakPtr<IUnit>, 4>& layerUnitsOut,
    scfa::fastvector_n<WeakPtr<IUnit>, 4>& candidateUnits,
    const std::int32_t layerIndex
  )
  {
    layerUnitsOut.ResetStorageToInline();

    for (auto it = candidateUnits.begin(); it != candidateUnits.end();) {
      IUnit* const unit = it->GetObjectPtr();
      if (unit != nullptr && GetLayer(unit) == layerIndex) {
        layerUnitsOut.push_back(WeakPtr<IUnit>(unit));
        it = candidateUnits.erase(it);
        continue;
      }
      ++it;
    }
  }

  /**
   * Claims this layer's units out of the shared candidate list via
   * `PreRunScript`, runs the formation script over them via `RunScript` when
   * any were claimed, then releases the per-layer scratch list.
   */
  void CFormationInstance::Setup(
    scfa::fastvector_n<WeakPtr<IUnit>, 4>& candidateUnits,
    const std::int32_t layerIndex
  )
  {
    scfa::fastvector_n<WeakPtr<IUnit>, 4> layerUnits{};
    PreRunScript(layerUnits, candidateUnits, layerIndex);

    if (!layerUnits.empty()) {
      RunScript(layerUnits, layerIndex);
    }
  }

  /**
   * 1010 instructions.
   *
   * What it does (seven phases):
   *  1. Builds a Lua table of unit LuaObjects from `units`.
   * 2. Calls `moho::FORMATION_RunScript`; early-exits if it produced no slots.
   *  3. Computes the mean unit XZ position.
   *  4. Builds one `SFormationRunScriptUnitDesc` per unit: position
   *     relative to the mean, optionally rotated by `mOrientationChange`
   *     when the script succeeded and the change is non-zero. Folds the
   *     group's speed (min over units of
   *     `CanFly ? MaxAirspeed*0.85f/CalcTransportLoadFactor() : MaxSpeed*0.85f`).
   *  5. Computes slot-table span/mean statistics feeding
   *     `mExtent = max(2.0f, span)`, `mCenter = mean unit XZ` and
   *     `mSlotCenter = mean slot offset`.
   *  6. Builds one `SFormationRunScriptCandidate` per script slot (rotated
   *     offset, category, weight) and sorts them by decreasing squared
   *     distance of the raw slot offset from an anchor the larger group
   *     extent beyond the first slot.
   * 7. Greedily assigns each sorted candidate's nearest (world-XZ distance)
   *    still-free category-matching unit, storing one `SUnitOffsetInfo` per
   *    assignment in the new group's `mUnitOffsets` (`operator[]`; leader
   *    priority counting from 1), warns on duplicate assignment, calls
   *    `RemoveUnit` for anything left unassigned, and appends the finished
   *    group to `mOffsetInfo[layerIndex]` (`push_back`).
   */
  void CFormationInstance::RunScript(
    scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
    const std::int32_t layerIndex
  )
  {
    // Phase 1.
    LuaPlus::LuaObject unitTable;
    unitTable.AssignNewTable(mState, 0, 0);
    std::int32_t unitLuaIndex = 0;
    for (WeakPtr<IUnit>& link : units) {
      IUnit* const unit = link.GetObjectPtr();
      LuaPlus::LuaObject luaUnit = unit->GetLuaObject();
      unitTable.Insert(unitLuaIndex, luaUnit);
      ++unitLuaIndex;
    }

    // Phase 2.
    SFormationScriptResult scriptResult =
      FORMATION_RunScript(mState, mGamerules, scfa::StrArg(mScriptName.c_str()), unitTable);
    if (scriptResult.mObjs.empty()) {
      return;
    }

    // Phase 3: mean unit XZ.
    float meanX = 0.0f;
    float meanZ = 0.0f;
    if (!units.empty()) {
      for (const WeakPtr<IUnit>& link : units) {
        const moho::math::Vector3f& pos = link.GetObjectPtr()->GetPosition();
        meanX += pos.x;
        meanZ += pos.z;
      }
      const float invCount = 1.0f / static_cast<float>(units.size());
      meanX *= invCount;
      meanZ *= invCount;
    } else {
      meanX = std::numeric_limits<float>::max();
      meanZ = std::numeric_limits<float>::max();
    }

    // Phase 4: per-unit relative descriptors + group speed.
    // `scfa::fastvector_n<Desc32,16>` is the local's real binary shape, per the
    // escalation doc's funclet table (D=0x154).
    scfa::fastvector_n<SFormationRunScriptUnitDesc, 16> unitDescs;
    // The minimum lives in the stack group's `mSpeed`, which the SOffsetInfo
    // constructor starts at +inf; a speed is taken whenever it is not greater,
    // so +inf and NaN propagate.
    float groupSpeed = scfa::pInf;
    for (WeakPtr<IUnit>& link : units) {
      IUnit* const unit = link.GetObjectPtr();
      const moho::math::Vector3f& pos = unit->GetPosition();

      SFormationRunScriptUnitDesc desc{};
      desc.unit = unit;
      desc.relative = moho::math::Vector3f{pos.x - meanX, 0.0f, pos.z - meanZ};
      desc.relativeRotated = desc.relative;
      if (scriptResult.mSuccess && mOrientationChange != kZeroQuaternion) {
        moho::math::Vector3f rotated{};
        (void)MultQuadVec(&rotated, &desc.relative, &mOrientationChange);
        desc.relativeRotated = rotated;
      }
      desc.weight = 1.0f;
      unitDescs.push_back(desc);

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      const float unitSpeed = (blueprint->Air.CanFly != 0u)
        ? (blueprint->Air.MaxAirspeed * 0.85f) / unit->CalcTransportLoadFactor()
        : blueprint->Physics.MaxSpeed * 0.85f;
      if (!(unitSpeed > groupSpeed)) {
        groupSpeed = unitSpeed;
      }
    }

    // Phase 5: slot-table span/mean statistics.
    float slotMinX = scfa::pInf;
    float slotMaxX = scfa::nInf;
    float slotMinZ = scfa::pInf;
    float slotMaxZ = scfa::nInf;
    float slotSumX = 0.0f;
    float slotSumZ = 0.0f;
    for (const SFormationScriptSlot& slot : scriptResult.mObjs) {
      SCoordsVec2 rotatedOffset{};
      ComputeRunScriptOffset(&slot.mOffset, &rotatedOffset);
      slotSumX += rotatedOffset.x;
      slotSumZ += rotatedOffset.z;
      slotMinX = std::min(slotMinX, rotatedOffset.x);
      slotMaxX = std::max(slotMaxX, rotatedOffset.x);
      slotMinZ = std::min(slotMinZ, rotatedOffset.z);
      slotMaxZ = std::max(slotMaxZ, rotatedOffset.z);
    }
    const float invSlotCount = 1.0f / static_cast<float>(scriptResult.mObjs.size());

    SOffsetInfo group;
    group.mExtent = SCoordsVec2{std::max(2.0f, slotMaxX - slotMinX), std::max(2.0f, slotMaxZ - slotMinZ)};
    group.mCenter = SCoordsVec2{meanX, meanZ};
    group.mSlotCenter = SCoordsVec2{slotSumX * invSlotCount, slotSumZ * invSlotCount};
    group.mSpeed = groupSpeed;

    // Phase 6: one candidate per script slot, sorted by decreasing squared
    // distance from an anchor that sits the larger group extent beyond the
    // first slot along z: `anchorDelta` is the slot's raw (unrotated) offset
    // relative to `(slot0.x, slot0.z + maxExtent)`, so the far slots are
    // claimed first. `scfa::fastvector_n<Cand72,16>` is the local's real binary
    // shape, per the escalation doc's funclet table (D=0x364).
    const SCoordsVec2& firstSlotOffset = scriptResult.mObjs.front().mOffset;
    const float maxExtent = (group.mExtent.z > group.mExtent.x) ? group.mExtent.z : group.mExtent.x;
    scfa::fastvector_n<SFormationRunScriptCandidate, 16> candidates;
    for (const SFormationScriptSlot& slot : scriptResult.mObjs) {
      SCoordsVec2 rotatedOffset{};
      ComputeRunScriptOffset(&slot.mOffset, &rotatedOffset);

      SFormationRunScriptCandidate candidate{};
      candidate.position = moho::math::Vector3f{rotatedOffset.x, 0.0f, rotatedOffset.z};
      const float anchorDx = slot.mOffset.x - firstSlotOffset.x;
      const float anchorDz = slot.mOffset.z - (maxExtent + firstSlotOffset.z);
      candidate.anchorDelta = moho::math::Vector3f{anchorDx, 0.0f, anchorDz};
      candidate.distanceSq = anchorDx * anchorDx + anchorDz * anchorDz;
      candidate.weight = slot.mWeight;
      candidate.category = slot.mCategory;
      candidates.push_back(candidate);
    }
    fa::sort(candidates.begin(), candidates.end(), CompareRunScriptCandidateByDistanceSq);

    // Phase 7: greedy nearest-unit assignment. Distances are measured in world
    // XZ: the slot at `mean + rotatedOffset - slotCenter`, the unit at
    // `mean + relativeRotated`.
    std::int32_t leaderPriority = 0;
    for (const SFormationRunScriptCandidate& candidate : candidates) {
      const float slotX = (meanX + candidate.position.x) - group.mSlotCenter.x;
      const float slotZ = (meanZ + candidate.position.z) - group.mSlotCenter.z;

      auto bestIt = unitDescs.end();
      float bestDist = scfa::pInf;
      for (auto it = unitDescs.begin(); it != unitDescs.end(); ++it) {
        if (it->unit == nullptr) {
          continue;
        }
        if (!EntityCategory::HasBlueprint(it->unit->GetBlueprint(), &candidate.category)) {
          continue;
        }

        const float dx = slotX - (meanX + it->relativeRotated.x);
        const float dz = slotZ - (it->relativeRotated.z + meanZ);
        const float dist = std::sqrt(dz * dz + dx * dx);
        if (dist < bestDist) {
          bestDist = dist;
          bestIt = it;
        }
      }

      if (bestIt == unitDescs.end()) {
        continue;
      }

      IUnit* const bestUnit = bestIt->unit;
      const EntId entityId = bestUnit->GetEntityId();
      if (group.mUnitOffsets.contains(entityId)) {
        scfa::Warnf(
          "HASH duplicated on %p in formation %p", static_cast<const void*>(bestUnit), static_cast<const void*>(this)
        );
      }

      ++leaderPriority;
      SUnitOffsetInfo info{};
      info.mUnit.Set(bestUnit);
      info.mLeaderPriority = leaderPriority;
      info.mOffset = SCoordsVec2{candidate.position.x, candidate.position.z};
      info.mTargetPos = moho::math::Vector3f::ZERO;
      info.mHeadingAngle = scfa::pInf;
      info.mDistToTarget = 0.0f;
      info.mDistFromLeader = 0.0f;
      info.mWeight = candidate.weight;
      group.mUnitOffsets[entityId] = info;

      // Consumed: skip this unit in subsequent candidates' nearest search.
      bestIt->unit = nullptr;
    }

    for (const SFormationRunScriptUnitDesc& desc : unitDescs) {
      if (desc.unit == nullptr) {
        continue;
      }

      scfa::Warnf(
        "Slot assignment failed for unit %s in formation %s - (units=%d, formation slots=%d)",
        desc.unit->GetBlueprint()->mBlueprintId.c_str(),
        mScriptName.c_str(),
        static_cast<int>(units.size()),
        static_cast<int>(scriptResult.mObjs.size())
      );
      RemoveUnit(desc.unit);
    }

    mOffsetInfo[layerIndex].push_back(group);
#if SCFA_ARCH_64BIT // sim_FormationIndex
    InvalidateMemberIndex();
#endif
  }

  /**
   * Snapshots every live, mobile, built, non-destroy-queued unit with a valid
   * position into a scratch unit set, accumulating the units' mean forward
   * vector and the largest footprint size. Refreshes `mOrientationChange` from
   * the difference between the formation heading and the mean unit heading when
   * the two differ by less than 108 degrees. Rebuilds each layer in turn --
   * destroys its previous groups and calls `Setup` to claim and script the
   * layer's units -- then merges overlapping groups for `Form*` commands and
   * broadcasts `FORMATIONSTATUS_FormationUpdated`.
   */
  void CFormationInstance::UpdateFormation()
  {
    UNIT_NoteInputObject(this);
    // Added in our engine implementation: air and other units each keep the spacing of their own largest unit, worked
    // out anew each time, so one large aircraft doesn't spread out the tanks ordered with it.
    const bool sizePerLayer = SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes);
    std::array<std::int32_t, kFormationLayerCount> layerMaxSize{};

    scfa::fastvector_n<WeakPtr<IUnit>, 4> units{};
    float forwardXSum = 0.0f;
    float forwardZSum = 0.0f;

    for (WeakPtr<IUnit>& link : mUnits) {
      IUnit* const unit = link.GetObjectPtr();
      if (unit == nullptr || !unit->IsMobile() || unit->IsDead() || unit->IsBeingBuilt() || unit->DestroyQueued()) {
        continue;
      }

      if (!IsValidVector3f(unit->GetPosition())) {
        continue;
      }

      units.push_back(WeakPtr<IUnit>(unit));

      const moho::math::Vector3f forward = moho::QuatForwardAxis(unit->GetTransform().orient_);
      forwardXSum += forward.x;
      forwardZSum += forward.z;

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      std::int32_t footprintSize;
      if (blueprint->Physics.MotionType == RULEUMT_Air) {
        footprintSize = (static_cast<std::int32_t>(blueprint->mFootprint.mSizeX) +
                         static_cast<std::int32_t>(blueprint->mFootprint.mSizeZ)) /
          2;
      } else {
        // The ground path reads the blueprint footprint bytes
        // off the IUnit::GetBlueprint result and keeps the larger one. It never
        // calls the sim-side Unit::GetMaxFootprintSize - the participants here
        // are IUnit bridges that, on the user side of the formation preview,
        // are UserUnits with no Entity blueprint, and that call threw "Attempt
        // to get footprint on nameless entity" out of every right-click order.
        const auto sizeX = static_cast<std::int32_t>(blueprint->mFootprint.mSizeX);
        const auto sizeZ = static_cast<std::int32_t>(blueprint->mFootprint.mSizeZ);
        footprintSize = (sizeX > sizeZ) ? sizeX : sizeZ;
      }
      mMaxSize = std::max(mMaxSize, footprintSize);
      if (sizePerLayer) {
        std::int32_t& layerSize = layerMaxSize[static_cast<std::size_t>(GetLayer(unit))];
        layerSize = std::max(layerSize, footprintSize);
      }
    }

    if (units.empty()) {
      return;
    }

    const float unitCount = static_cast<float>(units.size());
    const float meanForwardX = (1.0f / unitCount) * forwardXSum;
    const float meanForwardZ = forwardZSum * (1.0f / unitCount);

    if (mOrientation != kZeroQuaternion) {
      const float delta = WrapAngle(HeadingDifference(mOrientation, meanForwardX, meanForwardZ));
      if (platform::Abs(delta) < 1.8849558f) {
        mOrientationChange = YawQuaternion(delta);
      }
    }

    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      mOffsetInfo[layer].ResetStorageToInline();
#if SCFA_ARCH_64BIT // sim_FormationIndex
      InvalidateMemberIndex();
#endif
      if (sizePerLayer) {
        mMaxSize = layerMaxSize[static_cast<std::size_t>(layer)];
      }
      Setup(units, layer);
    }
    if (sizePerLayer) {
      mMaxSize = *std::ranges::max_element(layerMaxSize);
    }

    if (CommandIsForm()) {
      MergeOverlappingOffsetInfos(*this);
    }

    BroadcastEvent(FORMATIONSTATUS_FormationUpdated);
  }

  /**
   * Refreshes a pending plan, then answers with the unit's own position for a
   * dead unit, the cached slot for a unit already resolved this plan
   * (`mFormationPosCache`), or otherwise the unit's slot (`mCoords + mOffset`,
   * plus the dynamic offset when enabled) passed through `FindSlotFor` and
   * cached (the map's `operator[]`). Units in no group resolve to their own
   * position.
   */
  SCoordsVec2* CFormationInstance::GetFormationPosition(
    SCoordsVec2* const dest,
    IUnit* const unit,
    SOffsetInfo* info
  )
  {
    RefreshFormationPlanIfRequested(*this);

    const moho::math::Vector3f& unitPos = unit->GetPosition();
    SCoordsVec2 position{unitPos.x, unitPos.z};
    if (unit->IsDead()) {
      *dest = position;
      return dest;
    }

    const EntId entityId = unit->GetEntityId();
    if (const SCoordsVec2* const cached = mFormationPosCache.try_get(entityId)) {
      *dest = *cached;
      return dest;
    }

    if (info == nullptr) {
      if (!Contains(unit, false)) {
        *dest = position;
        return dest;
      }
      info = GetOffsetInfo(unit);
    }

    if (info != nullptr) {
      if (const SUnitOffsetInfo* const unitInfo = UnitSlotIn(*this, info, entityId)) {
        SCoordsVec2 offset = unitInfo->mOffset;
        if (info->mUseDynamicOffset) {
          offset.x += info->mDynamicOffset.x;
          offset.z += info->mDynamicOffset.z;
        }

        const SCoordsVec2 requested{mCoords.x + offset.x, mCoords.z + offset.z};
        SCoordsVec2 slot{};
        FindSlotFor(&slot, &requested, unit);
        position = slot;
      }
    }

    mFormationPosCache[entityId] = position;
    *dest = position;
    return dest;
  }

  /**
   * Converts the unit's formation position to its footprint-origin cell
   * (`fistp`, round to nearest); a null or dead unit yields cell (0, 0).
   */
  SOCellPos* CFormationInstance::GetAdjustedFormationPosition(
    SOCellPos* const dest,
    IUnit* const unit,
    SOffsetInfo* info
  )
  {
    dest->x = 0;
    dest->z = 0;
    if (unit != nullptr && !unit->IsDead()) {
      SCoordsVec2 position{};
      GetFormationPosition(&position, unit, info);

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      SOCellPos cell{};
      cell.x =
        static_cast<std::int16_t>(std::lrintf(position.x - static_cast<float>(blueprint->mFootprint.mSizeX) * 0.5f));
      cell.z =
        static_cast<std::int16_t>(std::lrintf(position.z - static_cast<float>(blueprint->mFootprint.mSizeZ) * 0.5f));
      *dest = cell;
    }
    return dest;
  }

  /**
   * Refreshes a pending plan, then answers with the unit's own position for a
   * dead unit or a unit in no group, the cached value for a unit already
   * resolved this plan (`mOffsetPosCache`), or otherwise the raw slot
   * `mCoords + mOffset` (plus the dynamic offset when enabled) for a mobile
   * unit and its own position for an immobile one, cached through the map's
   * `operator[]`.
   */
  SCoordsVec2* CFormationInstance::GetOffsetPosition(
    SCoordsVec2* const dest,
    IUnit* const unit,
    SOffsetInfo* info
  )
  {
    RefreshFormationPlanIfRequested(*this);

    const moho::math::Vector3f& unitPos = unit->GetPosition();
    SCoordsVec2 position{unitPos.x, unitPos.z};
    if (unit->IsDead()) {
      *dest = position;
      return dest;
    }

    const EntId entityId = unit->GetEntityId();
    if (const SCoordsVec2* const cached = mOffsetPosCache.try_get(entityId)) {
      *dest = *cached;
      return dest;
    }

    if (info == nullptr) {
      *dest = position;
      return dest;
    }

    if (!unit->IsMobile()) {
      position = SCoordsVec2{unitPos.x, unitPos.z};
    } else if (const SUnitOffsetInfo* const unitInfo = UnitSlotIn(*this, info, entityId)) {
      SCoordsVec2 offset = unitInfo->mOffset;
      if (info->mUseDynamicOffset) {
        offset.x += info->mDynamicOffset.x;
        offset.z += info->mDynamicOffset.z;
      }
      position = SCoordsVec2{mCoords.x + offset.x, mCoords.z + offset.z};
    }

    mOffsetPosCache[entityId] = position;
    *dest = position;
    return dest;
  }

  /**
   * Zero for a null or dead unit; otherwise the unit's smoothed
   * `SUnitOffsetInfo::mTargetPos`, falling back to the unit's own position
   * while that is still zero or the unit has no slot in `info`.
   */
  moho::math::Vector3f* CFormationInstance::GetTargetPosition(
    moho::math::Vector3f* const out,
    IUnit* const unit,
    SOffsetInfo* info
  )
  {
    if (unit == nullptr || unit->IsDead()) {
      *out = moho::math::Vector3f::ZERO;
      return out;
    }

    const SUnitOffsetInfo* const unitInfo = info != nullptr ? UnitSlotIn(*this, info, unit->GetEntityId()) : nullptr;
    if (unitInfo == nullptr || unitInfo->mTargetPos == moho::math::Vector3f::ZERO) {
      *out = unit->GetPosition();
    } else {
      *out = unitInfo->mTargetPos;
    }
    return out;
  }

  /**
   * For a live unit: prunes dead links (`RemoveDeadUnits`, which also reports
   * whether the unit is already listed) and either warns about the duplicate or
   * appends a fresh link and flags the plan for a rebuild.
   */
  void CFormationInstance::AddUnit(
    IUnit* const unit
  )
  {
    if (unit == nullptr || unit->IsDead()) {
      return;
    }

    if (RemoveDeadUnits(unit)) {
      scfa::Warnf(
        "Attempted to re-add existing unit (%p - %s) to formation (%p)",
        static_cast<const void*>(unit),
        unit->GetBlueprint()->mBlueprintId.c_str(),
        static_cast<const void*>(this)
      );
      return;
    }

    mUnits.push_back(WeakPtr<IUnit>(unit));
    UNIT_NoteInputObject(this);
#if SCFA_ARCH_64BIT // sim_FormationIndex
    if (mLinkIndexState == 1u) {
      bool inserted = false;
      std::uint32_t& position = mLinkIndex.Insert(unit, inserted);
      if (inserted) {
        position = static_cast<std::uint32_t>(mUnits.size() - 1u);
      } else {
        InvalidateLinkIndex(); // an older entry for this address: rebuild
      }
    }
#endif
    mPlanUpdate = 1u;
  }

  void CFormationInstance::RemoveUnit(
    IUnit* const unit
  )
  {
    if (unit == nullptr) {
      return;
    }

    UNIT_NoteInputObject(this);
    for (SOffsetInfo& info : mOffsetInfo[GetLayer(unit)]) {
      const auto it = info.mUnitOffsets.find(unit->GetEntityId());
      if (it == info.mUnitOffsets.end()) {
        continue;
      }

      (void)info.mUnitOffsets.erase(it);
#if SCFA_ARCH_64BIT // sim_FormationIndex
      ForgetMember(unit->GetEntityId(), GetLayer(unit));
#endif
      if (info.mLeader.GetObjectPtr() == unit) {
        info.mLeader.UnlinkFromOwnerChain();
      }
      break;
    }

    for (auto it = mUnits.begin(); it != mUnits.end(); ++it) {
      if (it->GetObjectPtr() == unit) {
        (void)mUnits.erase(it);
#if SCFA_ARCH_64BIT // sim_FormationIndex
        InvalidateLinkIndex();
#endif
        return;
      }
    }
  }

  /**
   * True when a group of the unit's layer holds its entity id, or -- with
   * `checkAll` -- when `mUnits` links it.
   */
  bool CFormationInstance::Contains(
    IUnit* const unit,
    const bool checkAll
  ) const
  {
    if (unit == nullptr) {
      return false;
    }

#if SCFA_ARCH_64BIT
    const std::int32_t layer = GetLayer(unit);
    if (const SMemberSlot* const slot = FindMemberSlot(unit->GetEntityId())) {
      const bool member = slot->mGroup[layer] != nullptr;
      if (sim_FormationIndexCheck) {
        CountFormationIndexCheck();
        bool walked = false;
        for (const SOffsetInfo& info : mOffsetInfo[layer]) {
          if (info.mUnitOffsets.contains(unit->GetEntityId())) {
            walked = true;
            break;
          }
        }
        if (walked != member) {
          ReportFormationIndexMismatch("member", unit->GetEntityId(), slot->mGroup[layer], nullptr);
        }
      }
      if (member) {
        return true;
      }
    } else {
      for (const SOffsetInfo& info : mOffsetInfo[layer]) {
        if (info.mUnitOffsets.contains(unit->GetEntityId())) {
          return true;
        }
      }
    }

    if (!checkAll) {
      return false;
    }

    if (const int linked = FindLink(unit); linked >= 0) {
      return linked == 1;
    }
#else
    for (const SOffsetInfo& info : mOffsetInfo[GetLayer(unit)]) {
      if (info.mUnitOffsets.contains(unit->GetEntityId())) {
        return true;
      }
    }

    if (!checkAll) {
      return false;
    }
#endif

    for (const WeakPtr<IUnit>& link : mUnits) {
      if (link.GetObjectPtr() == unit) {
        return true;
      }
    }

    return false;
  }

  /**
   * Walks `mUnits`, erasing every null, dead or destroy-queued link in place
   * and noting whether `checkForUnit` was met among the survivors.
   */
  bool CFormationInstance::RemoveDeadUnits(
    IUnit* const checkForUnit
  )
  {
    bool found = false;
    for (auto it = mUnits.begin(); it != mUnits.end();) {
      IUnit* const unit = it->GetObjectPtr();
      if (unit == nullptr || unit->IsDead() || unit->DestroyQueued()) {
        it = mUnits.erase(it);
        UNIT_NoteInputObject(this);
#if SCFA_ARCH_64BIT // sim_FormationIndex
        InvalidateLinkIndex();
#endif
        continue;
      }

      if (checkForUnit != nullptr && checkForUnit == unit) {
        found = true;
      }
      ++it;
    }
    return found;
  }

  /**
   * The formation forward vector for a placed unit, zero otherwise.
   */
  moho::math::Vector3f* CFormationInstance::GetForwardVector(
    moho::math::Vector3f* const out,
    IUnit* const unit
  ) const
  {
    if (Contains(unit, false)) {
      *out = mForwardVector;
    } else {
      *out = moho::math::Vector3f::ZERO;
    }
    return out;
  }

  /**
   * For a live, placed unit: its group's `mInFormation` flag (true when the
   * group lookup fails). Otherwise: whether every group of both layers is
   * in formation.
   */
  bool CFormationInstance::IsInFormation(
    IUnit* const unit
  ) const
  {
    if (unit != nullptr && !unit->IsDead() && Contains(unit, false)) {
      if (SOffsetInfo* const info = const_cast<CFormationInstance*>(this)->GetOffsetInfo(unit)) {
        return info->mInFormation;
      }
      return true;
    }

    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      for (const SOffsetInfo& info : mOffsetInfo[layer]) {
        if (!info.mInFormation) {
          return false;
        }
      }
    }
    return true;
  }

  /**
   * Returns true when current command type is one of the formation commands.
   */
  bool CFormationInstance::CommandIsForm() const
  {
    switch (mCommandType) {
    case EUnitCommandType::UNITCOMMAND_FormMove:
    case EUnitCommandType::UNITCOMMAND_FormAggressiveMove:
    case EUnitCommandType::UNITCOMMAND_FormPatrol:
    case EUnitCommandType::UNITCOMMAND_FormAttack:
    case EUnitCommandType::UNITCOMMAND_Guard:
      return true;
    default:
      return false;
    }
  }

  /**
   * Stores a changed scale and requests a plan rebuild.
   */
  void CFormationInstance::SetScale(
    const float scale
  )
  {
    if (mScale != scale) {
      mScale = scale;
      mPlanUpdate = 1u;
    }
  }

  /**
   * Stores a changed orientation, derives the forward vector from it (zero
   * for a zero orientation or a plain `Move` command) and requests a plan
   * rebuild.
   */
  void CFormationInstance::SetOrientation(
    const moho::math::Quaternionf& orientation
  )
  {
    if (orientation == mOrientation) {
      return;
    }

    mOrientation = orientation;
    UNIT_NoteInputObject(this);
    if (mOrientation == kZeroQuaternion || mCommandType == EUnitCommandType::UNITCOMMAND_Move) {
      mForwardVector = moho::math::Vector3f::ZERO;
    } else {
      mForwardVector = moho::QuatForwardAxis(mOrientation);
    }
    mPlanUpdate = 1u;
  }

  /**
   * Copies the current orientation into `outOrientation`.
   */
  moho::math::Quaternionf* CFormationInstance::GetOrientation(
    moho::math::Quaternionf* const outOrientation
  ) const
  {
    *outOrientation = mOrientation;
    return outOrientation;
  }

  /**
   * Returns the active command type for this formation.
   */
  EUnitCommandType CFormationInstance::GetCommandType() const
  {
    return mCommandType;
  }

  /**
   * The unit's `SUnitOffsetInfo::mDistFromLeader`, zero when
   * `info` is null or has no slot for the unit.
   */
  float CAiFormationInstance::GetDistFromLeader(
    IUnit* const unit,
    SOffsetInfo* const info
  )
  {
    if (info == nullptr) {
      return 0.0f;
    }

    const SUnitOffsetInfo* const unitInfo = UnitSlotIn(*this, info, unit->GetEntityId());
    return unitInfo != nullptr ? unitInfo->mDistFromLeader : 0.0f;
  }

  /**
   * Priority 1 for a unit that is guarding something, has no group or no
   * slot, or a non-positive weight; otherwise `10 * (int)mWeight`, floored
   * at 1.
   */
  std::int32_t CAiFormationInstance::GetPriority(
    IUnit* const unit,
    SOffsetInfo* info
  )
  {
    Unit* const runtimeUnit = unit->IsUnit();
    if (runtimeUnit == nullptr) {
      return 1;
    }
    if (runtimeUnit->GuardedUnitRef.HasValue()) {
      return 1;
    }

    if (info == nullptr) {
      info = GetOffsetInfo(unit);
      if (info == nullptr) {
        return 1;
      }
    }

    const SUnitOffsetInfo* const unitInfo = UnitSlotIn(*this, info, unit->GetEntityId());
    return unitInfo != nullptr ? surface_motion::FormationPriority(unitInfo->mWeight) : 1;
  }

  /**
   * For `Form*` commands only: zero when the unit's leader is neither placed
   * nor mobile, when the unit's navigator ignores the formation, or when no
   * group is given. Otherwise the group's `mSpeed`, with `*speedScaleOut`
   * at 0.85 -- or, for a unit that follows its leader (or is the leader)
   * once the group has a positive `mAvgDistToTarget`, a scale derived from
   * how far the unit's `mDistToTarget` sits from that average (x4 on the
   * ground, x1.5 in the air, clamped to [-5, 20], then `0.1 * delta + 1`).
   */
  float CAiFormationInstance::CalcFormationSpeed(
    IUnit* const unit,
    float* const speedScaleOut,
    SOffsetInfo* const info
  )
  {
    if (!CommandIsForm()) {
      return 0.0f;
    }

    Unit* const leader = GetLeader(unit, info);
    if (leader != nullptr) {
      if (!Contains(leader, false) && !leader->IsMobile()) {
        return 0.0f;
      }
    }

    Unit* const runtimeUnit = unit->IsUnit();
    if (runtimeUnit == nullptr || runtimeUnit->AiNavigator->IsIgnoringFormation() || info == nullptr) {
      return 0.0f;
    }

    *speedScaleOut = 0.85f;
    const bool followsLeader = runtimeUnit->AiNavigator->FollowingLeader() || leader == runtimeUnit;
    if (info->mAvgDistToTarget > 0.0f && followsLeader) {
      if (const SUnitOffsetInfo* const unitInfo = UnitSlotIn(*this, info, unit->GetEntityId())) {
        *speedScaleOut = surface_motion::FormationSpeedScale(
          unit->GetBlueprint()->Air.CanFly != 0u, unitInfo->mDistToTarget, info->mAvgDistToTarget
        );
      }
    }

    return info->mSpeed;
  }

  /**
   * For guard commands, the unit the queried unit is guarding. Otherwise
   * null without a group or for a dead unit, else the group's leader --
   * with an air group following the first overlapping ground group's
   * leader instead (`ResolveGroupLeader`).
   */
  Unit* CAiFormationInstance::GetLeader(
    IUnit* const unit,
    SOffsetInfo* const info
  )
  {
    if (mCommandType == EUnitCommandType::UNITCOMMAND_Guard && unit->IsUnit() != nullptr) {
      return unit->IsUnit()->GuardedUnitRef.GetObjectPtr();
    }

    if (info == nullptr || unit->IsDead()) {
      return nullptr;
    }

    return ResolveGroupLeader(*this, GetLayer(unit), *info);
  }

  /**
   * Refreshes a pending plan, then for `Form*`/guard formations with units
   * drives every group of both layers:
   *  - resolves the group's driving leader (`GetOffsetInfoLeader`) and the
   *    leader's goal: its own position (guard), the world position of its
   *    formation cell (air), or its navigator's current target while it is
   *    steering (ground) -- yielding a look-ahead vector from the leader
   *    towards that goal, clamped to 20;
   *  - measures how far the leader sits from its own formation cell, the
   *    mean formation cell of the group's units and the largest leader-to-
   *    unit distance;
   *  - for every unit: a unit whose navigator ignores the formation only
   *    gets its distance measured; a unit whose leader is within five cells
   *    of its own slot (and not guarding) steers straight for the world
   *    position of its formation cell; otherwise the slot offset is rotated
   *    by a heading correction blended from the leader's heading error, and
   *    the target is the leader's position plus that offset plus the
   *    look-ahead, smoothed 1:9 into `mTargetPos`. Every unit's
   *    `mDistToTarget` and `mDistFromLeader` are refreshed;
   *  - stores the midpoint of the extreme unit distances as
   *    `mAvgDistToTarget`;
   *  - finally checks the group's arrival: a refueling unit vetoes it, each
   *    unit that must be checked (every ground unit of a non-top-speed
   *    group, else the leader alone) has to sit within the group's
   *    threshold of its formation position and either have a busy follow-up
   *    command queued or face along the formation forward vector; when the
   *    check passes, `mInFormation` is raised and
   *    `FORMATIONSTATUS_FormationAtGoal` broadcast.
   */
  void CAiFormationInstance::Update()
  {
    RefreshPlanForUpdate();
    UpdateGroups(nullptr);
  }

  void CAiFormationInstance::RefreshPlanForUpdate()
  {
    RefreshFormationPlanIfRequested(*this);
  }

  void CAiFormationInstance::BroadcastHeldAtGoal(
    const std::uint32_t count
  )
  {
    for (std::uint32_t event = 0; event < count; ++event) {
      BroadcastEvent(FORMATIONSTATUS_FormationAtGoal);
    }
  }

  void CAiFormationInstance::CollectLeaderGoals(
    std::vector<moho::math::Vector3f>& goals
  )
  {
    goals.clear();
    if (!CommandIsForm() || UnitCount() == 0) {
      return;
    }
    // The walk and the tests UpdateGroups makes before it asks; none of them reads what an update writes.
    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      for (SOffsetInfo& group : mOffsetInfo[layer]) {
        moho::math::Vector3f goal = moho::math::Vector3f::ZERO;
        Unit* const leader = GetOffsetInfoLeader(layer, *this, group);
        if (
          leader != nullptr && !group.mUnitOffsets.empty() && mCommandType != EUnitCommandType::UNITCOMMAND_Guard &&
          !leader->GetBlueprint()->Air.CanFly && leader->IsUnit()->AiNavigator->GetStatus() == AINAVSTATUS_Steering
        ) {
          goal = leader->IsUnit()->AiNavigator->GetCurrentTargetPos();
        }
        goals.push_back(goal);
      }
    }
  }

  void CAiFormationInstance::UpdateGroups(
    std::uint32_t* const heldAtGoal,
    const moho::math::Vector3f* const leaderGoals
  )
  {
    UNIT_NoteInputObject(static_cast<const CFormationInstance*>(this));
    if (!CommandIsForm() || UnitCount() == 0) {
      return;
    }

    const STIMap* const mapData = mSim->mMapData;
    std::size_t nextGroup = 0u; // sim_ParallelFormations: the group's entry in leaderGoals
    for (std::int32_t layer = 0; layer < kFormationLayerCount; ++layer) {
      for (SOffsetInfo& group : mOffsetInfo[layer]) {
        const std::size_t groupIndex = nextGroup++;
        Unit* const leader = GetOffsetInfoLeader(layer, *this, group);
        if (leader == nullptr) {
          continue;
        }

        const std::size_t unitCount = group.mUnitOffsets.size();
        group.mAvgDistToTarget = 0.0f;
        if (unitCount == 0u) {
          continue;
        }

        float minDistToTarget = mCommandType == EUnitCommandType::UNITCOMMAND_Guard ? 0.0f : scfa::pInf;
        float maxDistToTarget = 0.0f;

        // The leader's goal.
        const RUnitBlueprint* const leaderBlueprint = leader->GetBlueprint();
        moho::math::Vector3f leaderGoal = leader->GetPosition();
        if (mCommandType == EUnitCommandType::UNITCOMMAND_Guard) {
          leaderGoal = leader->GetPosition();
        } else if (leaderBlueprint->Air.CanFly) {
          SOCellPos leaderCell{};
          GetAdjustedFormationPosition(&leaderCell, leader, &group);
          leaderGoal = COORDS_ToWorldPos(
            mapData,
            leaderCell,
            static_cast<ELayer>(leaderBlueprint->mFootprint.mOccupancyCaps),
            leaderBlueprint->mFootprint.mSizeX,
            leaderBlueprint->mFootprint.mSizeZ
          );
        } else if (leader->IsUnit()->AiNavigator->GetStatus() == AINAVSTATUS_Steering) {
          // sim_ParallelFormations: the path navigator's answer feeds the sim checksum, so the sim thread asked first.
          leaderGoal =
            leaderGoals != nullptr ? leaderGoals[groupIndex] : leader->IsUnit()->AiNavigator->GetCurrentTargetPos();
        }

        // Look-ahead from the leader towards its goal, at most 20 long.
        const moho::math::Vector3f& leaderPos = leader->GetPosition();
        moho::math::Vector3f lookAhead{leaderGoal.x - leaderPos.x, 0.0f, leaderGoal.z - leaderPos.z};
        const float goalDistance = std::sqrt(lookAhead.z * lookAhead.z + lookAhead.x * lookAhead.x);
        if (goalDistance > 0.0f) {
          const float clamped = goalDistance < 20.0f ? goalDistance : 20.0f;
          const float invDistance = 1.0f / goalDistance;
          lookAhead = moho::math::Vector3f{
            clamped * (lookAhead.x * invDistance), (invDistance * 0.0f) * clamped, (lookAhead.z * invDistance) * clamped
          };
        }

        // How far the leader stands from its own formation cell, in cells.
        const std::int16_t leaderOriginX = static_cast<std::int16_t>(
          std::lrintf(leaderPos.x - static_cast<float>(leaderBlueprint->mFootprint.mSizeX) * 0.5f)
        );
        const std::int16_t leaderOriginZ = static_cast<std::int16_t>(
          std::lrintf(leaderPos.z - static_cast<float>(leaderBlueprint->mFootprint.mSizeZ) * 0.5f)
        );
        SOCellPos leaderFormationCell{};
        GetAdjustedFormationPosition(&leaderFormationCell, leader, &group);
        const std::int16_t leaderCellDx = static_cast<std::int16_t>(leaderFormationCell.x - leaderOriginX);
        const std::int16_t leaderCellDz = static_cast<std::int16_t>(leaderFormationCell.z - leaderOriginZ);

        // Mean formation cell and the largest leader-to-unit distance.
        float maxLeaderDistance = 0.001f;
        SCoordsVec2 cellSum{0.0f, 0.0f};
#if SCFA_ARCH_64BIT // sim_FormationAhead
        CFormationWalkAhead aheadCells(group.mUnitOffsets);
#endif
        for (auto& [entityId, unitInfo] : group.mUnitOffsets) {
#if SCFA_ARCH_64BIT // sim_FormationAhead
          aheadCells.Step();
#endif
          Unit* const unit = AsUnit(unitInfo.mUnit);
          if (unit == nullptr) {
            continue;
          }

          const float leaderDistance = FlatDistance(unit->GetPosition(), leader->GetPosition());
          if (leaderDistance > maxLeaderDistance) {
            maxLeaderDistance = leaderDistance;
          }

          SOCellPos cell{};
          GetAdjustedFormationPosition(&cell, unit, &group);
          cellSum.x += static_cast<float>(cell.x);
          cellSum.z += static_cast<float>(cell.z);
        }
        const float invUnitCount = 1.0f / static_cast<float>(static_cast<int>(unitCount));
        cellSum.x = invUnitCount * cellSum.x;
        cellSum.z = invUnitCount * cellSum.z;

        SCoordsVec2 groupCenter = cellSum;
        if (mCommandType != EUnitCommandType::UNITCOMMAND_Guard) {
          GetOffsetPosition(&groupCenter, leader, &group);
        }

#if SCFA_ARCH_64BIT
        // sim_FormationIndex: the off-slot test and the leader's heading error read only the leader's cell offset,
        // its orientation and the forward vector, which the loop below does not write: worked out once per group
        // (the heading error at its first use) they give each unit the value it computed itself.
        const bool hoistGroupTerms = sim_FormationIndex;
        const bool groupLeaderOffSlot = std::sqrt(
                                          static_cast<double>(leaderCellDx) * static_cast<double>(leaderCellDx) +
                                          static_cast<double>(leaderCellDz) * static_cast<double>(leaderCellDz)
                                        ) >= 5.0;
        bool groupHeadingErrorKnown = false;
        float groupHeadingError = 0.0f;
#endif

        // Per-unit targets and distances.
#if SCFA_ARCH_64BIT // sim_FormationAhead
        CFormationWalkAhead aheadTargets(group.mUnitOffsets);
#endif
        for (auto& [entityId, unitInfo] : group.mUnitOffsets) {
#if SCFA_ARCH_64BIT // sim_FormationAhead
          aheadTargets.Step();
#endif
          Unit* const unit = AsUnit(unitInfo.mUnit);
          if (unit == nullptr) {
            continue;
          }

          const RUnitBlueprint* const blueprint = unit->GetBlueprint();
          SCoordsVec2 target{};
          if (unit->IsUnit()->AiNavigator->IsIgnoringFormation()) {
            SCoordsVec2 formationPos{};
            GetFormationPosition(&formationPos, unit, &group);
            target = formationPos;
          } else {
            const float distToLeader = FlatDistance(unit->GetPosition(), leader->GetPosition());
#if SCFA_ARCH_64BIT // sim_FormationIndex
            const bool leaderOffSlot = hoistGroupTerms
              ? groupLeaderOffSlot
              : std::sqrt(
                  static_cast<double>(leaderCellDx) * static_cast<double>(leaderCellDx) +
                  static_cast<double>(leaderCellDz) * static_cast<double>(leaderCellDz)
                ) >= 5.0;
#else
            const bool leaderOffSlot = std::sqrt(
                                         static_cast<double>(leaderCellDx) * static_cast<double>(leaderCellDx) +
                                         static_cast<double>(leaderCellDz) * static_cast<double>(leaderCellDz)
                                       ) >= 5.0;
#endif
            if (leaderOffSlot || mCommandType == EUnitCommandType::UNITCOMMAND_Guard) {
              SCoordsVec2 offsetPos{};
              GetOffsetPosition(&offsetPos, unit, &group);
              moho::math::Vector3f relative{offsetPos.x - groupCenter.x, 0.0f, offsetPos.z - groupCenter.z};

              float heading = 0.0f;
              if (unitInfo.mHeadingAngle != scfa::pInf) {
#if SCFA_ARCH_64BIT // sim_FormationIndex
                if (!hoistGroupTerms || !groupHeadingErrorKnown) {
                  groupHeadingError =
                    WrapAngle(HeadingDifference(leader->GetTransform().orient_, mForwardVector.x, mForwardVector.z));
                  groupHeadingErrorKnown = hoistGroupTerms;
                }
                const float headingError = groupHeadingError;
#else
                const float headingError =
                  WrapAngle(HeadingDifference(leader->GetTransform().orient_, mForwardVector.x, mForwardVector.z));
#endif
                const float blend = (distToLeader / maxLeaderDistance) * 0.050000001f + 0.94f;
                heading = (1.0f - blend) * headingError + unitInfo.mHeadingAngle * blend;
              }

              const moho::math::Quaternionf correction = YawQuaternion(heading);
              moho::math::Vector3f rotated{};
              (void)MultQuadVec(&rotated, &relative, &correction);
              relative = moho::math::Vector3f{rotated.x, 0.0f, rotated.z};

              const moho::math::Vector3f& lp = leader->GetPosition();
              const moho::math::Vector3f goal{
                (lp.x + relative.x) + lookAhead.x, lp.y + lookAhead.y, (lp.z + relative.z) + lookAhead.z
              };
              target = SCoordsVec2{goal.x, goal.z};

              if (unitInfo.mTargetPos != moho::math::Vector3f::ZERO) {
                unitInfo.mTargetPos = moho::math::Vector3f{
                  goal.x * 0.1f + unitInfo.mTargetPos.x * 0.89999998f,
                  goal.y * 0.1f + unitInfo.mTargetPos.y * 0.89999998f,
                  goal.z * 0.1f + unitInfo.mTargetPos.z * 0.89999998f,
                };
              } else {
                unitInfo.mTargetPos = goal;
              }
              unitInfo.mHeadingAngle = heading;
            } else {
              SOCellPos cell{};
              GetAdjustedFormationPosition(&cell, unit, &group);
              const moho::math::Vector3f world = COORDS_ToWorldPos(
                mapData,
                cell,
                static_cast<ELayer>(blueprint->mFootprint.mOccupancyCaps),
                blueprint->mFootprint.mSizeX,
                blueprint->mFootprint.mSizeZ
              );
              unitInfo.mTargetPos = world;
              target = SCoordsVec2{world.x, world.z};
              unitInfo.mHeadingAngle = scfa::pInf;
            }
          }

          const moho::math::Vector3f& unitPos = unit->GetPosition();
          const float distToTarget = std::sqrt(
            (unitPos.x - target.x) * (unitPos.x - target.x) + (unitPos.z - target.z) * (unitPos.z - target.z)
          );
          unitInfo.mDistToTarget = distToTarget;
          if (distToTarget <= minDistToTarget) {
            minDistToTarget = distToTarget;
          }
          if (distToTarget > maxDistToTarget) {
            maxDistToTarget = distToTarget;
          }

          SCoordsVec2 offsetPos{};
          GetOffsetPosition(&offsetPos, unit, &group);
          // X87 under 24-bit precision control, so every step rounds like float
          // arithmetic.
          const float dx = groupCenter.x - offsetPos.x;
          const float dz = groupCenter.z - offsetPos.z;
          unitInfo.mDistFromLeader = std::sqrt(dx * dx + dz * dz);
        }

        group.mAvgDistToTarget = (maxDistToTarget + minDistToTarget) * 0.5f;

        // Arrival check.
        Unit* const groupLeader = group.GetLeader();
        const bool alwaysTopSpeed = groupLeader->IsUnit()->UnitMotion->mAlwaysUseTopSpeed;
        float arrivalThreshold = static_cast<float>(mMaxSize) * 2.0f;
        const float speedThreshold = group.mSpeed * (alwaysTopSpeed ? 0.67000002f : 0.25f);
        if (speedThreshold > arrivalThreshold) {
          arrivalThreshold = speedThreshold;
        }

        bool inFormation = true;
#if SCFA_ARCH_64BIT // sim_FormationAhead
        CFormationWalkAhead aheadArrival(group.mUnitOffsets);
#endif
        for (auto& [entityId, unitInfo] : group.mUnitOffsets) {
#if SCFA_ARCH_64BIT // sim_FormationAhead
          aheadArrival.Step();
#endif
          Unit* const unit = AsUnit(unitInfo.mUnit);
          if (unit == nullptr) {
            continue;
          }

          if (unit->IsUnitState(UNITSTATE_Refueling)) {
            inFormation = false;
            break;
          }

          if (!alwaysTopSpeed && (!CommandIsForm() || !unit->IsUnit()->mIsAir)) {
            if (unit->IsUnit()->AiNavigator->IsIgnoringFormation()) {
              continue;
            }
          } else if (groupLeader != unit) {
            continue;
          }

          (void)unit->GetBlueprint();
          SCoordsVec2 formationPos{};
          GetFormationPosition(&formationPos, unit, &group);
          const moho::math::Vector3f& unitPos = unit->GetPosition();
          const float distance = std::sqrt(
            (unitPos.z - formationPos.z) * (unitPos.z - formationPos.z) +
            (unitPos.x - formationPos.x) * (unitPos.x - formationPos.x)
          );
          if (distance > arrivalThreshold) {
            inFormation = false;
            break;
          }

          const CUnitCommandQueue* const queue = unit->IsUnit()->CommandQueue;
          const CUnitCommand* const nextCommand =
            queue->mCommandVec.size() >= 2u ? queue->mCommandVec[1].GetObjectPtr() : nullptr;
          if (nextCommand != nullptr && IsSpeedThroughBusyCommandType(nextCommand->mVarDat.mCmdType)) {
            continue;
          }

          if (mForwardVector != moho::math::Vector3f::ZERO) {
            const moho::math::Quaternionf& q = unit->GetTransform().orient_;
            const float facing = mForwardVector.z * (1.0f - (q.y * q.y + q.x * q.x) * 2.0f) +
              mForwardVector.y * ((q.z * q.y - q.w * q.x) * 2.0f) + ((q.w * q.y + q.z * q.x) * 2.0f) * mForwardVector.x;
            if (facing < 0.94999999f) {
              inFormation = false;
              break;
            }
          }
        }

        // Added in our engine implementation, flow-field pathing (NavRangeStop.h): a formation whose units mostly
        // reached their slots for a few seconds counts as arrived, so a crowd stops instead of circling slots it
        // cannot all take.
        if (!inFormation && SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing)) {
          int checked = 0;
          int nearCount = 0;
          bool refueling = false;
          for (auto& [entityId, unitInfo] : group.mUnitOffsets) {
            Unit* const unit = AsUnit(unitInfo.mUnit);
            if (unit == nullptr) {
              continue;
            }
            if (unit->IsUnitState(UNITSTATE_Refueling)) {
              refueling = true;
              break;
            }
            if (!alwaysTopSpeed && (!CommandIsForm() || !unit->IsUnit()->mIsAir)) {
              if (unit->IsUnit()->AiNavigator->IsIgnoringFormation()) {
                continue;
              }
            } else if (groupLeader != unit) {
              continue;
            }
            SCoordsVec2 formationPos{};
            GetFormationPosition(&formationPos, unit, &group);
            const moho::math::Vector3f& unitPos = unit->GetPosition();
            const float dx = unitPos.x - formationPos.x;
            const float dz = unitPos.z - formationPos.z;
            const float reach = arrivalThreshold * 2.0f;
            ++checked;
            if ((dx * dx) + (dz * dz) <= reach * reach) {
              ++nearCount;
            }
          }
          const std::uint32_t tick = groupLeader->SimulationRef != nullptr ? groupLeader->SimulationRef->mCurTick : 0u;
          if (
            !refueling &&
            NAV_FormationSettled(static_cast<std::uint32_t>(groupLeader->GetEntityId()), tick, nearCount, checked)
          ) {
            inFormation = true;
          }
        }

        if (inFormation) {
          group.mInFormation = true;
          if (heldAtGoal != nullptr) {
            ++*heldAtGoal; // sim_ParallelFormations: broadcast by the caller, in formation order
          } else {
            BroadcastEvent(FORMATIONSTATUS_FormationAtGoal);
          }
        }
      }
    }
  }

  bool sim_FormationSlotTable = true;
  TConVar<bool> gTConVar_sim_FormationSlotTable(
    "sim_FormationSlotTable",
    "A unit that looks for a free place in its formation reads where its footprint fits from a table that all units of "
    "that shape share, instead of testing the ground of up to 2,000 places itself (same places).",
    &sim_FormationSlotTable
  );
  bool sim_FormationSlotTableCheck = false;
  TConVar<bool> gTConVar_sim_FormationSlotTableCheck(
    "sim_FormationSlotTableCheck",
    "With sim_FormationSlotTable: every place found is compared with the one a search without the table finds "
    "(FORMATIONSLOT mismatch lines; counts every 1024 searches).",
    &sim_FormationSlotTableCheck
  );

  namespace
  {
    /**
     * Added in our engine implementation (sim_FormationSlotTableCheck): the search again, every place tested.
     */
    template <class IsFree>
    void CheckSlotSearch(
      const COGrid& grid,
      const SFootprint& footprint,
      const SCoordsVec2& from,
      const IsFree& isFree,
      const bool found,
      const SCoordsVec2& slot
    )
    {
      static std::uint64_t searches = 0u;
      static std::uint64_t mismatches = 0u;
      SCoordsVec2 tested = from;
      const bool testedFound = (std::to_underlying(footprint.FitsAt(from, grid)) != 0u && isFree(from)) ||
        FORMATION_FindSlotAround(grid, nullptr, footprint, from, isFree, tested);
      if (found != testedFound || (found && (slot.x != tested.x || slot.z != tested.z))) {
        ++mismatches;
        scfa::Warnf(
          "FORMATIONSLOT mismatch around %g,%g: %d %g,%g, tested %d %g,%g",
          from.x,
          from.z,
          found ? 1 : 0,
          slot.x,
          slot.z,
          testedFound ? 1 : 0,
          tested.x,
          tested.z
        );
      }
      if (++searches % 1024u == 0u) {
        scfa::Logf(
          "FORMATIONSLOT %llu searches compared, %llu mismatches, %llu tiles",
          static_cast<unsigned long long>(searches),
          static_cast<unsigned long long>(mismatches),
          static_cast<unsigned long long>(grid.mFootprintFits.Filled())
        );
      }
    }
  } // namespace

  /**
   * Hands `pos` straight back for units that cannot take a grid slot (no
   * runtime unit, dead, no command queue, guard formations, a scale below
   * one, or the air layer). Otherwise reserves `pos` itself when the footprint
   * fits there and it is free (`FormationSlotIsFree`), else the first such
   * place of the square rings around it (`FORMATION_FindSlotAround`). When that
   * finds nothing, a busy follow-up command keeps `pos` (without reserving
   * it), and anything else falls back to the unit's own position.
   */
  SCoordsVec2* CAiFormationInstance::FindSlotFor(
    SCoordsVec2* const dest,
    const SCoordsVec2* const pos,
    IUnit* const unit
  )
  {
    Unit* const runtimeUnit = unit->IsUnit();
    std::int32_t layer = 0;
    if (
      runtimeUnit == nullptr || runtimeUnit->IsDead() || runtimeUnit->CommandQueue == nullptr ||
      mCommandType == EUnitCommandType::UNITCOMMAND_Guard || mScale < 1.0f ||
      (layer = GetLayer(unit)) == kAirFormationLayer
    ) {
      *dest = *pos;
      return dest;
    }

    const SFootprint footprint = unit->GetBlueprint()->mFootprint;
    const std::int32_t maxSize = std::max<std::int32_t>(footprint.mSizeX, footprint.mSizeZ);
    const bool useWholeMap = runtimeUnit->ArmyRef->UseWholeMap();

    COGrid& grid = *mSim->mOGrid;
    const auto isFree = [&](const SCoordsVec2& place) {
      return FormationSlotIsFree(*this, place, maxSize, useWholeMap, layer, runtimeUnit);
    };
    // Added in our engine implementation (sim_FormationSlotTable): the table belongs to the sim thread.
    CFootprintFits* const table = sim_FormationSlotTable && !IsSimWorkerThread() ? &grid.mFootprintFits : nullptr;
    SCoordsVec2 slot = *pos;
    const bool found = (std::to_underlying(footprint.FitsAt(slot, grid)) != 0u && isFree(slot)) ||
      FORMATION_FindSlotAround(grid, table, footprint, *pos, isFree, slot);
    if (table != nullptr && sim_FormationSlotTableCheck) {
      CheckSlotSearch(grid, footprint, *pos, isFree, found, slot);
    }
    if (found) {
      mSlots.push_back(SAssignedLocInfo(slot, maxSize, layer));
      *dest = slot;
      return dest;
    }

    if (
      const CUnitCommand* const nextCommand = runtimeUnit->CommandQueue->GetNextCommand();
      nextCommand != nullptr && IsSpeedThroughBusyCommandType(nextCommand->mVarDat.mCmdType)
    ) {
      *dest = *pos;
      return dest;
    }

    const moho::math::Vector3f& unitPos = unit->GetPosition();
    dest->x = unitPos.x;
    dest->z = unitPos.z;
    return dest;
  }

  /**
   * True when no assigned slot of `layer` lies within `max(slot size, size)`
   * of `position` on both axes.
   */
  bool CAiFormationInstance::PosIsFree(
    const SCoordsVec2& position,
    const std::int32_t size,
    const std::int32_t layer
  ) const
  {
    for (const SAssignedLocInfo& slot : mSlots) {
      if (layer != slot.mLayer) {
        continue;
      }

      const float dx = platform::Abs(position.x - slot.mPos.x);
      const std::int32_t spacing = slot.mSize < size ? size : slot.mSize;
      if (static_cast<float>(spacing) > dx) {
        const float dz = platform::Abs(position.z - slot.mPos.z);
        if (static_cast<float>(spacing) > dz) {
          return false;
        }
      }
    }

    return true;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_SUnitOffsetInfoTypeInfo_12dfcf,
  moho::preregister_SUnitOffsetInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_SAssignedLocInfoTypeInfo_12dfcf,
  moho::preregister_SAssignedLocInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_IFormationInstanceTypeInfo_12dfcf,
  moho::preregister_IFormationInstanceTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_RMapType_EntId_SUnitOffsetInfo_12dfcf,
  moho::preregister_RMapType_EntId_SUnitOffsetInfo
)
SCFA_PREREGISTER_INIT(
  preregister_RBroadcasterRType_EFormationdStatus_12dfcf,
  moho::preregister_RBroadcasterRType_EFormationdStatus
)
SCFA_PREREGISTER_INIT(
  preregister_RListenerRType_EFormationdStatus_12dfcf,
  moho::preregister_RListenerRType_EFormationdStatus
)
SCFA_PREREGISTER_INIT(
  preregister_RMapType_EntId_SCoordsVec2_12dfcf,
  moho::preregister_RMapType_EntId_SCoordsVec2
)

namespace moho
{
  struct CAiFormationInstanceSerializer : scfa::SerSaveLoadHelper<CAiFormationInstance>
  {};
} // namespace moho

namespace
{
  moho::CAiFormationInstanceSerializer gCAiFormationInstanceSerializer;
} // namespace

namespace moho
{
  struct CFormationInstanceSerializer : scfa::SerSaveLoadHelper<CFormationInstance>
  {};
} // namespace moho

namespace
{
  moho::CFormationInstanceSerializer gCFormationInstanceSerializer;
} // namespace
