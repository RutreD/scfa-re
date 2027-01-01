// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/Entity.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/BadRefCast.h"
#include "scfa/core/utils/Global.h"
#include "moho/entity/PositionHistory.h"
#include "moho/render/camera/VTransform.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTask.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

namespace moho
{
  class SEntAttachInfoTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters RTTI ownership for `SEntAttachInfo`.
     */
    SEntAttachInfoTypeInfo();

    /**
     * Releases reflected base/field vectors for `SEntAttachInfoTypeInfo`.
     */
    ~SEntAttachInfoTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  class PositionHistoryTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters RTTI ownership for `PositionHistory`.
     */
    PositionHistoryTypeInfo();

    /**
     * Releases reflected base/field vectors for `PositionHistoryTypeInfo`.
     */
    ~PositionHistoryTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  class EntityTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters RTTI ownership for `Entity`.
     */
    EntityTypeInfo();

    /**
     * Releases reflected base/field vectors for `EntityTypeInfo`.
     */
    ~EntityTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;

  private:
    static void AddBase_CScriptObjectVariant1(scfa::RType* typeInfo);
    static void AddBase_CTaskVariant1(scfa::RType* typeInfo);
  };

  struct EntitySaveConstruct : scfa::SerSaveConstructHelper<Entity>
  {};

  struct EntityConstruct : scfa::SerConstructHelper<Entity>
  {};
} // namespace moho

namespace
{

  moho::EntitySaveConstruct gEntitySaveConstruct;

  moho::EntityConstruct gEntityConstruct;

  scfa::RType* gCScriptObjectType = nullptr;
  scfa::RType* gCTaskType = nullptr;

  /**
   * Adds the reflected `VTransform` field named `PendingCoords` at offset `0x150`.
   */
  scfa::RField* AddPendingCoordsField(
    scfa::RType* const owner
  )
  {
    SCFA_ASSERT(owner != nullptr);
    if (owner == nullptr) {
      return nullptr;
    }

    SCFA_ASSERT(!owner->initFinished_);
    scfa::RField field{};
    field.mName = "PendingCoords";
    field.mType = scfa::RTypeOf<moho::VTransform>();
    field.mOffset = offsetof(moho::Entity, mPendingTransform);
    owner->fields_.push_back(field);
    return &owner->fields_.back();
  }

  [[nodiscard]] moho::SEntAttachInfoTypeInfo& AcquireSEntAttachInfoTypeInfo()
  {
    static moho::SEntAttachInfoTypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] moho::PositionHistoryTypeInfo& AcquirePositionHistoryTypeInfo()
  {
    static moho::PositionHistoryTypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] moho::EntityTypeInfo& AcquireEntityTypeInfo()
  {
    static moho::EntityTypeInfo sInstance;
    return sInstance;
  }

  /**
   * Preserves one legacy no-op callback lane installed by PositionHistory RTTI init.
   */
  void PositionHistoryTypeInfoNoOpCallback(
    void* /*self*/
  )
  {}

  /**
   * Default-constructs one `PositionHistory` in caller-owned storage and
   * returns typed reflection reference lanes for that storage.
   */
  [[nodiscard]] scfa::RRef ConstructPositionHistoryRefInPlace(
    void* const objectStorage
  )
  {
    auto* const history = objectStorage ? new (objectStorage) moho::PositionHistory : nullptr;

    scfa::RRef out{};
    out = scfa::MakeRRef<moho::PositionHistory>(history);
    return out;
  }

  /**
   * Dispatches to the reflection layer's own `PositionHistory` upcast rather
   * than repeating the lookup-and-throw.
   */
  [[nodiscard]] moho::PositionHistory* UpcastPositionHistoryOrThrow(
    const scfa::RRef& source
  )
  {
    return source.TryUpcastPositionHistory();
  }

  /**
   * Heap-allocates and default-constructs one `PositionHistory` (identity samples, cursor 0) and returns a typed
   * `scfa::RRef` payload. Installed as `newRefFunc_` on `PositionHistoryTypeInfo`.
   */
  [[nodiscard]] scfa::RRef NewPositionHistoryRef()
  {
    return scfa::NewObjectRef<moho::PositionHistory>();
  }

  /**
   * Heap-allocates one `PositionHistory`, copies each `VTransform` lane and the `mCurrent` cursor from the source-RRef
   * payload, and returns a typed reflection reference. Installed as `cpyRefFunc_` on `PositionHistoryTypeInfo`.
   */
  [[nodiscard]] scfa::RRef CopyPositionHistoryRef(
    scfa::RRef* const sourceRef
  )
  {
    SCFA_ASSERT(sourceRef != nullptr);
    if (sourceRef == nullptr) {
      scfa::RRef out{};
      out = scfa::MakeRRef<moho::PositionHistory>(nullptr);
      return out;
    }

    const moho::PositionHistory* const sourceHistory = UpcastPositionHistoryOrThrow(*sourceRef);
    // PositionHistory(const PositionHistory&) copy ctor invoked here and by
    // ConstructPositionHistoryRefFromSource below.
    return scfa::CopyObjectRef(*sourceHistory);
  }

  /**
   * Copy-constructs one `PositionHistory` over caller-provided storage from the upcast source payload and returns a
   * typed `scfa::RRef` to the storage. Installed as `movRefFunc_` on `PositionHistoryTypeInfo`.
   */
  [[nodiscard]] scfa::RRef ConstructPositionHistoryRefFromSource(
    void* const objectStorage,
    scfa::RRef* const sourceRef
  )
  {
    moho::PositionHistory* history = nullptr;
    if (objectStorage != nullptr) {
      history = new (objectStorage) moho::PositionHistory(*UpcastPositionHistoryOrThrow(*sourceRef));
    }

    scfa::RRef out{};
    out = scfa::MakeRRef<moho::PositionHistory>(history);
    return out;
  }

  void DeletePositionHistoryStorage(
    void* const objectStorage
  )
  {
    ::operator delete(objectStorage);
  }

} // namespace

namespace moho
{
  void SEntAttachInfo::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};

    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mAttachTargetWeak, nullOwner);
    archive->ReadInt(&mParentBoneIndex);
    archive->ReadInt(&mChildBoneIndex);

    // Binary stores this 0x1C region through `VTransform` RTTI lanes.
    archive->Read(scfa::RTypeOf<moho::VTransform>(), &mRelativeTransform, nullOwner);
  }

  void SEntAttachInfo::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};

    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mAttachTargetWeak, nullOwner);
    archive->WriteInt(mParentBoneIndex);
    archive->WriteInt(mChildBoneIndex);

    // Binary stores this 0x1C region through `VTransform` RTTI lanes.
    archive->Write(scfa::RTypeOf<moho::VTransform>(), &mRelativeTransform, nullOwner);
  }

  void PositionHistory::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    scfa::RType* const transformType = scfa::RTypeOf<moho::VTransform>();

    for (VTransform& sample : samples) {
      archive->Read(transformType, &sample, nullOwner);
    }
    archive->ReadInt(&cursor);
  }

  void PositionHistory::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    scfa::RType* const transformType = scfa::RTypeOf<moho::VTransform>();

    for (const VTransform& sample : samples) {
      archive->Write(transformType, &sample, nullOwner);
    }
    archive->WriteInt(cursor);
  }

  SEntAttachInfoTypeInfo::SEntAttachInfoTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SEntAttachInfo), this);
  }

  SEntAttachInfoTypeInfo::~SEntAttachInfoTypeInfo()
  {
    fields_ = {};
    bases_ = {};
  }

  const char* SEntAttachInfoTypeInfo::GetName() const
  {
    return "SEntAttachInfo";
  }

  void SEntAttachInfoTypeInfo::Init()
  {
    size_ = sizeof(SEntAttachInfo);
    scfa::RType::Init();
    Finish();
  }

  PositionHistoryTypeInfo::PositionHistoryTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(PositionHistory), this);
  }

  /**
   * Clears reflected field/base vector lanes and restores base `RObject`
   * teardown state for one `PositionHistoryTypeInfo` instance.
   */
  void DestroyPositionHistoryTypeInfoBody(
    PositionHistoryTypeInfo* const typeInfo
  ) noexcept
  {
    scfa::ClearTypeLists(typeInfo);
  }

  PositionHistoryTypeInfo::~PositionHistoryTypeInfo()
  {
    DestroyPositionHistoryTypeInfoBody(this);
  }

  const char* PositionHistoryTypeInfo::GetName() const
  {
    return "PositionHistory";
  }

  void PositionHistoryTypeInfo::Init()
  {
    size_ = sizeof(PositionHistory);
    scfa::RType::Init();
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &NewPositionHistoryRef,
      &ConstructPositionHistoryRefInPlace,
      &DeletePositionHistoryStorage,
      &PositionHistoryTypeInfoNoOpCallback
    );
    cpyRefFunc_ = &CopyPositionHistoryRef;
    movRefFunc_ = &ConstructPositionHistoryRefFromSource;
    Finish();
  }

  EntityTypeInfo::EntityTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(Entity), this);
  }

  EntityTypeInfo::~EntityTypeInfo()
  {
    fields_ = {};
    bases_ = {};
  }

  const char* EntityTypeInfo::GetName() const
  {
    return "Entity";
  }

  void EntityTypeInfo::AddBase_CScriptObjectVariant1(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = scfa::CachedLookup<CScriptObject>(gCScriptObjectType);
    SCFA_ASSERT(typeInfo != nullptr);
    SCFA_ASSERT(baseType != nullptr);
    if (!typeInfo || !baseType) {
      return;
    }

    typeInfo->AddBase(scfa::RField{baseType->GetName(), baseType, 0});
  }

  void EntityTypeInfo::AddBase_CTaskVariant1(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = scfa::CachedLookup<CTask>(gCTaskType);
    SCFA_ASSERT(typeInfo != nullptr);
    SCFA_ASSERT(baseType != nullptr);
    if (!typeInfo || !baseType) {
      return;
    }

    typeInfo->AddBase(scfa::RField{baseType->GetName(), baseType, scfa::BaseSubobjectOffset<Entity, CTask>()});
  }

  void EntityTypeInfo::Init()
  {
    size_ = sizeof(Entity);
    AddBase_CScriptObjectVariant1(this);
    scfa::RType::Init();
    AddBase_CTaskVariant1(this);
    (void)AddPendingCoordsField(this);
    Finish();
  }

  /**
   * Constructs global `SEntAttachInfoTypeInfo` and registers exit cleanup.
   */
  void register_SEntAttachInfoTypeInfo()
  {
    (void)AcquireSEntAttachInfoTypeInfo();
  }

  /**
   * Constructs global `PositionHistoryTypeInfo` and registers exit cleanup.
   */
  void register_PositionHistoryTypeInfo()
  {
    (void)AcquirePositionHistoryTypeInfo();
  }

  /**
   * Constructs global `EntityTypeInfo` and registers exit cleanup.
   */
  void register_EntityTypeInfo()
  {
    (void)AcquireEntityTypeInfo();
  }
} // namespace moho

namespace
{
  struct EntityAttachPositionReflectionBootstrap
  {
    EntityAttachPositionReflectionBootstrap()
    {
      (void)moho::register_SEntAttachInfoTypeInfo();
      (void)moho::register_PositionHistoryTypeInfo();
      (void)moho::register_EntityTypeInfo();
    }
  };

  [[maybe_unused]] EntityAttachPositionReflectionBootstrap gEntityAttachPositionReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SEntAttachInfoTypeInfo_b8ac72,
  moho::register_SEntAttachInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_PositionHistoryTypeInfo_b8ac72,
  moho::register_PositionHistoryTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_EntityTypeInfo_b8ac72,
  moho::register_EntityTypeInfo
)

namespace moho
{
  struct PositionHistorySerializer : scfa::SerSaveLoadHelper<PositionHistory>
  {};
} // namespace moho

namespace
{
  moho::PositionHistorySerializer gPositionHistorySerializer;
} // namespace

namespace moho
{
  struct SEntAttachInfoSerializer : scfa::SerSaveLoadHelper<SEntAttachInfo>
  {};
} // namespace moho

namespace
{
  moho::SEntAttachInfoSerializer gSEntAttachInfoSerializer;
} // namespace
