// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstddef>
#include "moho/serialization/PrefetchHandleBase.h"

#include <cstdlib>
#include <map>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "legacy/containers/Vector.h"
#include "moho/resource/ResourceManager.h"
#include "moho/serialization/CPrefetchSet.h"
#include "moho/serialization/PrefetchHandleBaseTypeInfo.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

namespace
{
  using PrefetchTypeMap = std::map<std::string, scfa::RType*, std::less<>>;
  /**
   * Added in our engine implementation: keys registered by type_info at static init, resolved at first
   * RES_FindPrefetchType.
   */
  using PrefetchPendingMap = std::map<std::string, const std::type_info*, std::less<>>;
  [[nodiscard]] PrefetchPendingMap& GetPrefetchPendingMap()
  {
    static PrefetchPendingMap sPending;
    return sPending;
  }

  PrefetchTypeMap* gPrefetchTypeMap = nullptr;

  /**
   * Returns process-global map of textual prefetch-kind keys to reflected type
   * descriptors, constructing map storage on first use.
   */
  [[nodiscard]] PrefetchTypeMap* GetPrefetchTypeMap()
  {
    if (gPrefetchTypeMap == nullptr) {
      static PrefetchTypeMap sPrefetchTypeMap{};
      gPrefetchTypeMap = &sPrefetchTypeMap;
    }
    return gPrefetchTypeMap;
  }

  /**
   * Allocates one CPrefetchSet object and returns it wrapped in `scfa::RRef`.
   */
  [[nodiscard]] scfa::RRef NewPrefetchSetRef()
  {
    return scfa::NewObjectRef<moho::CPrefetchSet>();
  }

  /**
   * Constructs one CPrefetchSet in caller-provided storage and returns the
   * reflected object reference.
   */
  [[nodiscard]] scfa::RRef ConstructPrefetchSetRef(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CPrefetchSet*>(objectStorage);
    if (object != nullptr) {
      // Placement-new runs fa::vector's default constructor.
      new (object) moho::CPrefetchSet();
    }
    return scfa::RRef(object, scfa::RTypeOf<moho::CPrefetchSet>());
  }

  /**
   * Destroys all `PrefetchHandleBase` elements, frees backing storage, and deletes the owning CPrefetchSet object. The
   * empty-vector assignment is VC8 `_Tidy()`: one element sweep, one deallocate, empty triple.
   */
  void DeletePrefetchSet(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CPrefetchSet*>(objectStorage);
    if (object == nullptr) {
      return;
    }

    object->mHandles = fa::vector<moho::PrefetchHandleBase>{};

    ::operator delete(object);
  }

  /**
   * Destroys all `PrefetchHandleBase` elements and frees vector backing storage
   * without deleting the owning CPrefetchSet storage.
   */
  void DestructPrefetchSet(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CPrefetchSet*>(objectStorage);
    if (object == nullptr) {
      return;
    }

    object->mHandles = fa::vector<moho::PrefetchHandleBase>{};
  }

  /**
   * Assigns CPrefetchSet lifecycle callback lanes in one reflected type
   * descriptor.
   */
  scfa::RType* BindCPrefetchSetLifecycleCallbacks(
    scfa::RType* const typeInfo
  )
  {
    if (!typeInfo) {
      return nullptr;
    }

    typeInfo->newRefFunc_ = &NewPrefetchSetRef;
    typeInfo->ctorRefFunc_ = &ConstructPrefetchSetRef;
    typeInfo->deleteFunc_ = &DeletePrefetchSet;
    typeInfo->dtrFunc_ = &DestructPrefetchSet;
    return typeInfo;
  }

  class CPrefetchSetTypeInfo final : public scfa::RType
  {
  public:
    ~CPrefetchSetTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Initializes reflected CPrefetchSet runtime metadata and wires object
     * lifecycle callback lanes.
     */
    void Init() override
    {
      size_ = static_cast<int>(sizeof(moho::CPrefetchSet));
      scfa::RType::Init();
      (void)BindCPrefetchSetLifecycleCallbacks(this);
      Finish();
    }
  };

  CPrefetchSetTypeInfo::~CPrefetchSetTypeInfo()
  {
    bases_.clear();
    fields_.clear();
  }

  const char* CPrefetchSetTypeInfo::GetName() const
  {
    return "CPrefetchSet";
  }

  CPrefetchSetTypeInfo gPrefetchSetTypeInfo{};

  /**
   * Constructs and preregisters reflected type-info object for CPrefetchSet.
   */
  [[nodiscard]] scfa::RType* EnsurePrefetchSetTypeRegistered()
  {
    static const bool kRegistered = []() {
      scfa::PreRegisterRType(typeid(moho::CPrefetchSet), &gPrefetchSetTypeInfo);
      moho::CPrefetchSet::sType = &gPrefetchSetTypeInfo;
      return true;
    }();
    (void)kRegistered;
    return &gPrefetchSetTypeInfo;
  }

  struct PrefetchSetTypeRegistration
  {
    PrefetchSetTypeRegistration()
    {
      (void)EnsurePrefetchSetTypeRegistered();
    }
  };

  PrefetchSetTypeRegistration gPrefetchSetTypeRegistration{};

  [[nodiscard]] moho::PrefetchHandleBaseTypeInfo* AcquirePrefetchHandleBaseTypeInfo()
  {
    static moho::PrefetchHandleBaseTypeInfo sInstance;
    return &sInstance;
  }

  void EnsurePrefetchHandleBaseRegistered()
  {
    static const bool kRegistered = []() {
      moho::register_PrefetchHandleBaseTypeInfo();
      return true;
    }();

    (void)kRegistered;
  }
} // namespace

namespace moho
{
  void EnsurePrefetchSetTypeRegistration()
  {
    (void)EnsurePrefetchSetTypeRegistered();
  }

  /**
   * Materializes prefetch-handle type-info startup registration; the
   * `PrefetchHandleBaseTypeInfo` constructor performs the preregistration.
   */
  void register_PrefetchHandleBaseTypeInfo()
  {
    (void)AcquirePrefetchHandleBaseTypeInfo();
  }

  /**
   * `ResourceManager::PrefetchResource` on the singleton.
   */
  PrefetchHandleBase RES_PrefetchResource(
    const scfa::StrArg resourcePath,
    const scfa::RType* const type
  )
  {
    return RES_GetResourceManager()->PrefetchResource(resourcePath, type);
  }

  /**
   * Registers one textual prefetch kind key to the reflected type used for
   * prefetch payload creation.
   */
  void RES_RegisterPrefetchType(
    const scfa::StrArg key,
    scfa::RType* const type
  )
  {
    if (key == nullptr || key[0] == '\0' || type == nullptr) {
      return;
    }

    PrefetchTypeMap* const typeMap = GetPrefetchTypeMap();
    if (typeMap == nullptr) {
      return;
    }

    (*typeMap)[std::string(key)] = type;
  }

  void RES_RegisterPrefetchType(
    const scfa::StrArg key,
    const std::type_info& type
  )
  {
    if (key == nullptr || key[0] == '\0') {
      return;
    }
    GetPrefetchPendingMap()[std::string(key)] = &type;
  }

  scfa::RType* RES_FindPrefetchType(
    const scfa::StrArg key
  )
  {
    if (key == nullptr || key[0] == '\0') {
      return nullptr;
    }

    PrefetchTypeMap* const typeMap = GetPrefetchTypeMap();
    if (!typeMap) {
      return nullptr;
    }

    const auto it = typeMap->find(std::string(key));
    if (it == typeMap->end()) {
      PrefetchPendingMap& pending = GetPrefetchPendingMap();
      const auto wanted = pending.find(std::string(key));
      if (wanted == pending.end()) {
        return nullptr;
      }
      scfa::RType* const type = scfa::LookupRType(*wanted->second);
      (*typeMap)[std::string(key)] = type;
      pending.erase(wanted);
      return type;
    }

    return it->second;
  }

  scfa::RType* PrefetchHandleBase::sType = nullptr;

  scfa::RType* PrefetchHandleBase::StaticGetClass()
  {
    EnsurePrefetchHandleBaseRegistered();
    if (!sType) {
      sType = scfa::LookupRType(typeid(PrefetchHandleBase));
    }
    return sType;
  }

  void PrefetchHandleBase::MemberDeserialize(
    scfa::ReadArchive* archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    fa::string resourcePath{};
    archive->ReadString(&resourcePath);

    const scfa::TypeHandle typeHandle = archive->ReadTypeHandle();

    *this = RES_PrefetchResource(resourcePath.c_str(), typeHandle.type);
  }

  void PrefetchHandleBase::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->WriteString(&mPtr->mRecord->mId.name);
    archive->WriteRefCounts(mPtr->mRecord->mType);
  }

  const fa::string& PrefetchHandleBase::GetName() const
  {
    SCFA_ASSERT(mPtr.get() != nullptr && mPtr->mRecord != nullptr);
    return mPtr->mRecord->mId.name;
  }

} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_PrefetchHandleBaseTypeInfo_dee002,
  moho::register_PrefetchHandleBaseTypeInfo
)

SCFA_PREREGISTER_INIT(
  EnsurePrefetchSetTypeRegistered_dee002,
  EnsurePrefetchSetTypeRegistered
)

namespace moho
{
  struct PrefetchHandleBaseSerializer : scfa::SerSaveLoadHelper<PrefetchHandleBase>
  {};
} // namespace moho

namespace
{
  moho::PrefetchHandleBaseSerializer gPrefetchHandleBaseSerializer;
} // namespace
