// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiReconDBImplTypeInfo.h"
#include "scfa/core/reflection/Reflection.h"

#include <cstdlib>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/ai/IAiReconDBTypeInfo.h"
#include "moho/sim/ReconBlip.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  void DeserializeReconBlipPointerVector(scfa::ReadArchive* archive, void* objectPtr, int, scfa::RRef* ownerRef);

  void SerializeReconBlipPointerVector(scfa::WriteArchive* archive, void* objectPtr, int, scfa::RRef* ownerRef);

  void DeserializeReconBlipMapStorage(scfa::ReadArchive* archive, void* objectPtr, int, scfa::RRef* ownerRef);

  void SerializeReconBlipMapStorage(scfa::WriteArchive* archive, void* objectPtr, int, scfa::RRef* ownerRef);

  class ReconBlipPointerVectorType final : public scfa::RType, public scfa::RIndexed
  {
  public:
    ~ReconBlipPointerVectorType() override = default;

    [[nodiscard]] const char* GetName() const override;

    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    void Init() override;

    scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    size_t GetCount(void* obj) const override;

    void SetCount(void* obj, int count) const override;
  };

  class ReconBlipMapType final : public scfa::RType
  {
  public:
    ~ReconBlipMapType() override = default;

    [[nodiscard]] const char* GetName() const override;

    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    void Init() override;
  };

  scfa::RType* gReconBlipType = nullptr;
  scfa::RType* gReconBlipPtrType = nullptr;
  scfa::RType* gSReconKeyType = nullptr;

  [[nodiscard]] CAiReconDBImplTypeInfo* AcquireCAiReconDBImplTypeInfo()
  {
    static CAiReconDBImplTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] ReconBlipPointerVectorType* AcquireReconBlipPtrVectorType()
  {
    static ReconBlipPointerVectorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] ReconBlipMapType* AcquireReconBlipMapType()
  {
    static ReconBlipMapType sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* CachedReconBlipType()
  {
    if (!gReconBlipType) {
      gReconBlipType = ReconBlip::sType ? ReconBlip::sType : scfa::LookupRType(typeid(ReconBlip));
      ReconBlip::sType = gReconBlipType;
    }
    return gReconBlipType;
  }

  [[nodiscard]] scfa::RType* CachedReconBlipPointerType()
  {
    if (!gReconBlipPtrType) {
      gReconBlipPtrType = scfa::LookupRType(typeid(ReconBlip*));
    }
    return gReconBlipPtrType;
  }

  [[nodiscard]] scfa::RType* CachedSReconKeyType()
  {
    if (!gSReconKeyType) {
      gSReconKeyType = SReconKey::sType ? SReconKey::sType : scfa::LookupRType(typeid(SReconKey));
      SReconKey::sType = gSReconKeyType;
    }
    return gSReconKeyType;
  }

  [[nodiscard]] scfa::RRef MakeReconBlipObjectRef(
    ReconBlip* object
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = CachedReconBlipType();
    if (!object) {
      return out;
    }

    scfa::RType* dynamicType = out.mType;
    try {
      dynamicType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      dynamicType = out.mType;
    }

    std::int32_t baseOffset = 0;
    const bool derived =
      dynamicType != nullptr && out.mType != nullptr && dynamicType->IsDerivedFrom(out.mType, &baseOffset);
    out.mObj = derived ? scfa::CompleteObject(object, baseOffset) : static_cast<void*>(object);
    out.mType = dynamicType ? dynamicType : out.mType;
    return out;
  }

  [[nodiscard]] scfa::RRef MakeReconBlipPointerSlotRef(
    ReconBlip** slot
  )
  {
    if (scfa::RType* const pointerType = CachedReconBlipPointerType(); pointerType != nullptr) {
      scfa::RRef out{};
      out.mObj = slot;
      out.mType = pointerType;
      return out;
    }

    return MakeReconBlipObjectRef(slot ? *slot : nullptr);
  }

  [[nodiscard]] ReconBlip* DecodeTrackedReconBlipPointer(
    const scfa::TrackedPointerInfo& tracked
  )
  {
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RType* const expected = CachedReconBlipType();
    if (!expected) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expected);
    return static_cast<ReconBlip*>(upcast.mObj);
  }

  /**
   * Destroys one `CAiReconDBImpl` and frees its memory.
   */
  void DeleteAiReconDbObject(
    void* const object
  )
  {
    delete static_cast<CAiReconDBImpl*>(object);
  }

  /**
   * Destroys one `CAiReconDBImpl` and leaves its memory to the owner.
   */
  void DestroyAiReconDbObject(
    void* const object
  )
  {
    static_cast<CAiReconDBImpl*>(object)->~CAiReconDBImpl();
  }

  /**
   * Allocates one `CAiReconDBImpl`, runs constructor defaults, and returns the
   * typed reflection reference payload used by `CAiReconDBImplTypeInfo::Init`.
   */
  [[nodiscard]] scfa::RRef CreateAiReconDbRefOwned()
  {
    return scfa::MakeTypedRef(new CAiReconDBImpl(nullptr, false), scfa::RTypeOf<CAiReconDBImpl>());
  }

  /**
   * Runs one in-place `CAiReconDBImpl` default construction lane and wraps the
   * resulting storage pointer as one reflected `RRef_CAiReconDBImpl` payload.
   */
  [[nodiscard]] scfa::RRef ConstructAiReconDbRefInPlace(
    void* objectStorage
  )
  {
    auto* const recon = static_cast<CAiReconDBImpl*>(objectStorage);
    CAiReconDBImpl* constructed = nullptr;
    if (recon != nullptr) {
      constructed = new (recon) CAiReconDBImpl();
    }

    scfa::RRef out{};
    out = scfa::MakeRRef<moho::CAiReconDBImpl>(constructed);
    return out;
  }

  /**
   * Lazily resolves `IAiReconDB::sType`, builds a zero-offset `scfa::RField`,
   * and registers `IAiReconDB` as a base of `typeInfo`.
   */
  void AddIAiReconDBBase(
    scfa::RType* typeInfo
  )
  {
    scfa::AddReflectedBase<IAiReconDB>(typeInfo);
  }

  const char* ReconBlipPointerVectorType::GetName() const
  {
    static const fa::string sName = scfa::STR_Printf("vector<%s>", ReconBlip::GetPointerType()->GetName());
    return sName.c_str();
  }

  fa::string ReconBlipPointerVectorType::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
  }

  const scfa::RIndexed* ReconBlipPointerVectorType::IsIndexed() const
  {
    return this;
  }

  void ReconBlipPointerVectorType::Init()
  {
    size_ = sizeof(fa::vector<ReconBlip*>);
    version_ = 1;
    serLoadFunc_ = &DeserializeReconBlipPointerVector;
    serSaveFunc_ = &SerializeReconBlipPointerVector;
  }

  scfa::RRef ReconBlipPointerVectorType::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const storage = static_cast<fa::vector<ReconBlip*>*>(obj);
    if (!storage || ind < 0 || static_cast<size_t>(ind) >= storage->size()) {
      return MakeReconBlipPointerSlotRef(nullptr);
    }

    return MakeReconBlipPointerSlotRef(storage->data() + ind);
  }

  size_t ReconBlipPointerVectorType::GetCount(
    void* const obj
  ) const
  {
    const auto* const storage = static_cast<const fa::vector<ReconBlip*>*>(obj);
    return storage ? storage->size() : 0u;
  }

  void ReconBlipPointerVectorType::SetCount(
    void* const obj,
    const int count
  ) const
  {
    auto* const storage = static_cast<fa::vector<ReconBlip*>*>(obj);
    SCFA_ASSERT(storage != nullptr);
    SCFA_ASSERT(count >= 0);
    if (!storage || count < 0) {
      return;
    }

    storage->resize(static_cast<size_t>(count), nullptr);
  }

  const char* ReconBlipMapType::GetName() const
  {
    static const fa::string sName =
      scfa::STR_Printf("multimap<%s,%s>", CachedSReconKeyType()->GetName(), ReconBlip::GetPointerType()->GetName());
    return sName.c_str();
  }

  fa::string ReconBlipMapType::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    const auto* const storage = static_cast<const ReconBlipMap*>(ref.mObj);
    const std::uint32_t count = storage ? static_cast<std::uint32_t>(storage->size()) : 0u;
    return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(count));
  }

  void ReconBlipMapType::Init()
  {
    size_ = sizeof(ReconBlipMap);
    version_ = 1;
    serLoadFunc_ = &DeserializeReconBlipMapStorage;
    serSaveFunc_ = &SerializeReconBlipMapStorage;
  }

  /**
   * Reads the archived element count, reserves exactly that many slots on a fresh local vector, decodes and appends
   * each tracked pointer in turn, then move-assigns the finished vector into the destination.
   */
  void DeserializeReconBlipPointerVector(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    auto* const storage = static_cast<fa::vector<ReconBlip*>*>(objectPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};

    fa::vector<ReconBlip*> newBlips;
    newBlips.reserve(static_cast<size_t>(count));
    for (unsigned int i = 0; i < count; ++i) {
      const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, owner);
      newBlips.push_back(DecodeTrackedReconBlipPointer(tracked));
    }

    *storage = std::move(newBlips);
  }

  void SerializeReconBlipPointerVector(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    const auto* const storage = static_cast<const fa::vector<ReconBlip*>*>(objectPtr);

    const unsigned int count = static_cast<unsigned int>(storage->size());
    archive->WriteUInt(count);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      const scfa::RRef objectRef = MakeReconBlipObjectRef((*storage)[i]);
      scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, owner);
    }
  }

  void DeserializeReconBlipMapStorage(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    auto* const storage = static_cast<ReconBlipMap*>(objectPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);
    storage->clear();

    scfa::RType* const keyType = CachedSReconKeyType();
    SCFA_ASSERT(keyType != nullptr);
    if (!keyType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      SReconKey key{};
      archive->Read(keyType, &key, owner);

      const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, owner);
      (void)storage->insert({key, DecodeTrackedReconBlipPointer(tracked)});

      key.sourceEntity.UnlinkFromOwnerChain();
    }
  }

  void SerializeReconBlipMapStorage(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    const auto* const storage = static_cast<const ReconBlipMap*>(objectPtr);

    const unsigned int count = storage ? static_cast<unsigned int>(storage->size()) : 0u;
    archive->WriteUInt(count);

    if (!storage || count == 0u) {
      return;
    }

    scfa::RType* const keyType = CachedSReconKeyType();
    SCFA_ASSERT(keyType != nullptr);
    if (!keyType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (const auto& entry : *storage) {
      archive->Write(keyType, &entry.first, owner);
      scfa::WriteRawPointer(archive, MakeReconBlipObjectRef(entry.second), scfa::TrackedPointerState::Unowned, owner);
    }
  }

  struct AiReconDBTypeInfoBootstrap
  {
    AiReconDBTypeInfoBootstrap()
    {
      moho::register_IAiReconDBTypeInfo();
      moho::register_CAiReconDBImplTypeInfo();
      (void)moho::register_RVectorType_ReconBlipPtr();
      (void)moho::register_RMultiMapType_SReconKey_ReconBlipPtr();
    }
  };

  [[maybe_unused]] AiReconDBTypeInfoBootstrap gAiReconDBTypeInfoBootstrap;
} // namespace

/**
 * Preregisters `CAiReconDBImpl` RTTI into the reflection lookup table.
 */
CAiReconDBImplTypeInfo::CAiReconDBImplTypeInfo()
{
  scfa::PreRegisterRType(typeid(CAiReconDBImpl), this);
}

CAiReconDBImplTypeInfo::~CAiReconDBImplTypeInfo() = default;

/**
 * Returns `"CAiReconDBImpl"` for reflection name lookup.
 */
const char* CAiReconDBImplTypeInfo::GetName() const
{
  return "CAiReconDBImpl";
}

/**
 * Registers CAiReconDBImpl reflection factory callbacks, initializes base
 * RType fields, then adds `IAiReconDB` base metadata before `Finish()`.
 */
void CAiReconDBImplTypeInfo::Init()
{
  size_ = sizeof(CAiReconDBImpl);
  BindFactoryCallbacks();
  scfa::RType::Init();
  AddIAiReconDBBase(this);
  Finish();
}

/**
 * Binds the reflection allocation/construction/destruction callback lanes for
 * `CAiReconDBImpl`.
 */
void CAiReconDBImplTypeInfo::BindFactoryCallbacks() noexcept
{
  newRefFunc_ = &CreateAiReconDbRefOwned;
  ctorRefFunc_ = &ConstructAiReconDbRefInPlace;
  deleteFunc_ = &DeleteAiReconDbObject;
  dtrFunc_ = &DestroyAiReconDbObject;
}

/**
 * Constructs the `CAiReconDBImplTypeInfo` helper.
 */
void moho::register_CAiReconDBImplTypeInfo()
{
  (void)AcquireCAiReconDBImplTypeInfo();
}

/**
 * Constructs/preregisters reflection metadata for
 * `fa::vector<ReconBlip*>`.
 */
scfa::RType* moho::preregister_RVectorType_ReconBlipPtr()
{
  auto* const type = AcquireReconBlipPtrVectorType();
  scfa::PreRegisterRType(typeid(fa::vector<ReconBlip*>), type);
  return type;
}

/**
 * Registers `vector<ReconBlip*>` reflection metadata.
 */
void moho::register_RVectorType_ReconBlipPtr()
{
  (void)preregister_RVectorType_ReconBlipPtr();
}

/**
 * Constructs/preregisters reflection metadata for recon-blip map storage.
 */
scfa::RType* moho::preregister_RMultiMapType_SReconKey_ReconBlipPtr()
{
  auto* const type = AcquireReconBlipMapType();
  scfa::PreRegisterRType(typeid(ReconBlipMap), type);
  return type;
}

/**
 * Registers recon-blip map reflection metadata.
 */
void moho::register_RMultiMapType_SReconKey_ReconBlipPtr()
{
  (void)preregister_RMultiMapType_SReconKey_ReconBlipPtr();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAiReconDBImplTypeInfo_049ac2,
  moho::register_CAiReconDBImplTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_RVectorType_ReconBlipPtr_049ac2,
  moho::preregister_RVectorType_ReconBlipPtr
)
SCFA_PREREGISTER_INIT(
  preregister_RMultiMapType_SReconKey_ReconBlipPtr_049ac2,
  moho::preregister_RMultiMapType_SReconKey_ReconBlipPtr
)
