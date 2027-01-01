// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstddef>
#include "moho/ai/IAiTransport.h"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/CAiTransportImpl.h"
#include "moho/ai/CAiTransportImplTypeInfo.h"
#include "moho/ai/EAiTransportEventTypeInfo.h"
#include "moho/ai/IAiTransportTypeInfo.h"
#include "moho/ai/SAiReservedTransportBone.h"
#include "moho/ai/SAiReservedTransportBoneTypeInfo.h"
#include "moho/ai/SAttachPointTypeInfo.h"
#include "moho/ai/STransportPickUpInfoTypeInfo.h"
#include "moho/misc/Listener.h"

using namespace moho;

/**
 * Allocates one `CAiTransportImpl` bound to `unit` and returns it through the
 * `IAiTransport` interface lane.
 */
IAiTransport* moho::AI_CreateTransport(
  Unit* const unit
)
{
  auto* const impl = new CAiTransportImpl(unit);
  return static_cast<IAiTransport*>(impl);
}

namespace moho
{
  class RBroadcasterRType_EAiTransportEvent final : public scfa::RType
  {
  public:
    /**
     * Deserializes one intrusive `Broadcaster<EAiTransportEvent>` lane by reading listener pointers until a null
     * sentinel and relinking each listener node into the broadcaster ring.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Serializes one intrusive `Broadcaster<EAiTransportEvent>` lane by writing each linked listener pointer as
     * `UNOWNED` and terminating with one null pointer record.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Constructs and preregisters the broadcaster RTTI lane for
     * `Broadcaster<EAiTransportEvent>`.
     */
    RBroadcasterRType_EAiTransportEvent();

    [[nodiscard]] const char* GetName() const override;

    /**
     * Sizes the reflected broadcaster lane and installs its serializer pair.
     */
    void Init() override
    {
      size_ = sizeof(Broadcaster<EAiTransportEvent>);
      version_ = 1;
      serLoadFunc_ = &RBroadcasterRType_EAiTransportEvent::SerLoad;
      serSaveFunc_ = &RBroadcasterRType_EAiTransportEvent::SerSave;
      Finish();
    }
  };

  class RListenerRType_EAiTransportEvent final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters the listener RTTI lane for
     * `Listener<EAiTransportEvent>`.
     */
    RListenerRType_EAiTransportEvent();

    [[nodiscard]] const char* GetName() const override;

    /**
     * Sizes the reflected listener lane. Unlike the broadcaster side this type
     * carries no serializers and no version stamp.
     */
    void Init() override
    {
      size_ = sizeof(Listener<EAiTransportEvent>);
      Finish();
    }
  };
} // namespace moho

namespace scfa
{
  class RVectorType_int final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Constructs and preregisters reflection metadata for
     * `fa::vector<int>`.
     */
    RVectorType_int();

    ~RVectorType_int() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Appends `size=<count>` suffix to the base lexical representation for
     * one `vector<int>` payload.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    /**
     * Initializes vector<int> RTTI metadata lanes including ser callbacks.
     */
    void Init() override;

    /**
     * Deserializes one `fa::vector<int>` payload from archive lanes.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Serializes one `fa::vector<int>` payload into archive lanes.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    scfa::RRef SubscriptIndex(void* obj, int ind) const override;
    size_t GetCount(void* obj) const override;
    void SetCount(void* obj, int count) const override;
  };

  class RVectorType_SAiReservedTransportBone final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Constructs and preregisters reflection metadata for
     * `fa::vector<SAiReservedTransportBone>`.
     */
    RVectorType_SAiReservedTransportBone();

    ~RVectorType_SAiReservedTransportBone() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Appends `size=<count>` suffix to the base lexical representation for
     * one `vector<SAiReservedTransportBone>` payload.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    /**
     * Initializes `vector<SAiReservedTransportBone>` RTTI metadata lanes.
     */
    void Init() override;

    /**
     * Deserializes one `vector<SAiReservedTransportBone>` payload.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Serializes one `vector<SAiReservedTransportBone>` payload.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    scfa::RRef SubscriptIndex(void* obj, int ind) const override;
    size_t GetCount(void* obj) const override;
    void SetCount(void* obj, int count) const override;
  };

  class RVectorType_SAttachPoint final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Constructs and preregisters reflection metadata for
     * `fa::vector<SAttachPoint>`.
     */
    RVectorType_SAttachPoint();

    ~RVectorType_SAttachPoint() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Appends `size=<count>` suffix to the base lexical representation for
     * one `vector<SAttachPoint>` payload.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    /**
     * Initializes `vector<SAttachPoint>` RTTI metadata lanes.
     */
    void Init() override;

    /**
     * Deserializes one `vector<SAttachPoint>` payload.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Serializes one `vector<SAttachPoint>` payload.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    scfa::RRef SubscriptIndex(void* obj, int ind) const override;
    size_t GetCount(void* obj) const override;
    void SetCount(void* obj, int count) const override;
  };
} // namespace scfa

namespace
{
  using BroadcasterTransportType = moho::RBroadcasterRType_EAiTransportEvent;
  using ListenerTransportType = moho::RListenerRType_EAiTransportEvent;
  using IntVectorType = scfa::RVectorType_int;
  using ReservedTransportBoneVectorType = scfa::RVectorType_SAiReservedTransportBone;
  using AttachPointVectorType = scfa::RVectorType_SAttachPoint;

  using IntVector = fa::vector<int>;
  using ReservedTransportBoneVector = fa::vector<moho::SAiReservedTransportBone>;
  using AttachPointVector = fa::vector<moho::SAttachPoint>;

  [[nodiscard]] BroadcasterTransportType* AcquireBroadcasterTransportType()
  {
    static BroadcasterTransportType sInstance;
    return &sInstance;
  }

  [[nodiscard]] ListenerTransportType* AcquireListenerTransportType()
  {
    static ListenerTransportType sInstance;
    return &sInstance;
  }

  [[nodiscard]] IntVectorType* AcquireIntVectorType()
  {
    static IntVectorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] ReservedTransportBoneVectorType* AcquireReservedTransportBoneVectorType()
  {
    static ReservedTransportBoneVectorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] AttachPointVectorType* AcquireAttachPointVectorType()
  {
    static AttachPointVectorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* ResolveIntType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(int));
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("int");
      }
    }
    return cached;
  }

  [[nodiscard]] scfa::RType* ResolveEAiTransportEventType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::EAiTransportEvent));
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("EAiTransportEvent");
      }
    }
    return cached;
  }

  [[nodiscard]] scfa::RType* ResolveReservedTransportBoneType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::SAiReservedTransportBone));
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("SAiReservedTransportBone");
      }
    }
    return cached;
  }

  [[nodiscard]] scfa::RType* ResolveAttachPointType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::SAttachPoint));
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("SAttachPoint");
      }
    }
    return cached;
  }

  template <class TVector>
  [[nodiscard]] fa::string MakeVectorLexical(
    const scfa::RType* const ownerType,
    const scfa::RRef& ref,
    const TVector* vec
  )
  {
    const fa::string base = ownerType != nullptr ? ownerType->scfa::RType::GetLexical(ref) : fa::string("vector");
    const int size = vec ? static_cast<int>(vec->size()) : 0;
    return scfa::STR_Printf("%s, size=%d", base.c_str(), size);
  }
} // namespace

/**
 * Builds the runtime type name `Broadcaster<EAiTransportEvent>` once from the
 * registered enum type name and returns it.
 */
const char* moho::RBroadcasterRType_EAiTransportEvent::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("Broadcaster<%s>", ResolveEAiTransportEventType()->GetName());
  return sName.c_str();
}

/**
 * Reads listener pointers until a null sentinel and relinks each listener's
 * intrusive broadcaster node before the destination broadcaster sentinel.
 */
void moho::RBroadcasterRType_EAiTransportEvent::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  auto* const broadcaster = static_cast<moho::Broadcaster<moho::EAiTransportEvent>*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(broadcaster != nullptr);
  if (!archive || !broadcaster) {
    return;
  }

  moho::Listener<moho::EAiTransportEvent>* listener = nullptr;
  archive->ReadPointer(&listener, ownerRef);
  while (listener != nullptr) {
    broadcaster->AddListener(listener);
    archive->ReadPointer(&listener, ownerRef);
  }
}

/**
 * Serializes one intrusive broadcaster lane by writing each listener pointer
 * as `UNOWNED` and appending a null sentinel pointer.
 */
void moho::RBroadcasterRType_EAiTransportEvent::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  auto* const broadcaster = static_cast<moho::Broadcaster<moho::EAiTransportEvent>*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(broadcaster != nullptr);
  if (!archive || !broadcaster) {
    return;
  }

  const scfa::RRef nullOwner{};

  for (moho::Listener<moho::EAiTransportEvent>* const listener : broadcaster->mListeners.owners()) {
    archive->WritePointer<moho::Listener<moho::EAiTransportEvent>>(
      listener, scfa::TrackedPointerState::Unowned, nullOwner
    );
  }

  archive->WritePointer<moho::Listener<moho::EAiTransportEvent>>(
    nullptr, scfa::TrackedPointerState::Unowned, nullOwner
  );
}

/**
 * Builds the runtime type name `Listener<EAiTransportEvent>` once from the
 * registered enum type name and returns it.
 */
const char* moho::RListenerRType_EAiTransportEvent::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("Listener<%s>", ResolveEAiTransportEventType()->GetName());
  return sName.c_str();
}

/**
 * Constructs and preregisters the broadcaster RTTI lane for
 * `Broadcaster<EAiTransportEvent>`.
 */
moho::RBroadcasterRType_EAiTransportEvent::RBroadcasterRType_EAiTransportEvent()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(moho::Broadcaster<moho::EAiTransportEvent>), this);
}

/**
 * Constructs and preregisters the listener RTTI lane for
 * `Listener<EAiTransportEvent>`.
 */
moho::RListenerRType_EAiTransportEvent::RListenerRType_EAiTransportEvent()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(moho::Listener<moho::EAiTransportEvent>), this);
}

/**
 * Constructs and preregisters reflection metadata for
 * `fa::vector<int>`.
 */
scfa::RVectorType_int::RVectorType_int()
{
  scfa::PreRegisterRType(typeid(fa::vector<int>), this);
}

scfa::RVectorType_int::~RVectorType_int() = default;

/**
 * Builds the runtime type name `vector<int>` once from the registered `int`
 * reflection type and returns it.
 */
const char* scfa::RVectorType_int::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", ResolveIntType()->GetName());
  return sName.c_str();
}

/**
 * Appends `size=<count>` suffix to the base lexical representation for one
 * `vector<int>` payload.
 */
fa::string scfa::RVectorType_int::GetLexical(
  const scfa::RRef& ref
) const
{
  return MakeVectorLexical(this, ref, static_cast<const IntVector*>(ref.mObj));
}

const scfa::RIndexed* scfa::RVectorType_int::IsIndexed() const
{
  return this;
}

/**
 * Initializes vector<int> RTTI metadata lanes including ser callbacks.
 */
void scfa::RVectorType_int::Init()
{
  size_ = sizeof(IntVector);
  version_ = 1;
  serLoadFunc_ = &RVectorType_int::SerLoad;
  serSaveFunc_ = &RVectorType_int::SerSave;
}

/**
 * Deserializes one integer vector from archive lanes and replaces destination
 * storage in one assignment.
 */
void scfa::RVectorType_int::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  auto* const storage = static_cast<IntVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  unsigned int count = 0;
  archive->ReadCount(&count);

  IntVector loaded{};
  loaded.reserve(count);
  for (unsigned int i = 0; i < count; ++i) {
    int value = 0;
    archive->ReadInt(&value);
    loaded.push_back(value);
  }

  *storage = loaded;
}

/**
 * Serializes one integer vector payload element-by-element.
 */
void scfa::RVectorType_int::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  const auto* const storage = static_cast<const IntVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  const unsigned int count = static_cast<unsigned int>(storage->size());
  archive->WriteUInt(count);
  for (unsigned int i = 0; i < count; ++i) {
    archive->WriteInt((*storage)[static_cast<std::size_t>(i)]);
  }
}

scfa::RRef scfa::RVectorType_int::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<IntVector*>(obj);
  scfa::RRef out{};
  out.mObj = nullptr;
  out.mType = ResolveIntType();
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out.mObj = &(*storage)[static_cast<std::size_t>(ind)];
  return out;
}

size_t scfa::RVectorType_int::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const IntVector*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType_int::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<IntVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count), 0);
}

/**
 * Constructs and preregisters reflection metadata for
 * `fa::vector<SAiReservedTransportBone>`.
 */
scfa::RVectorType_SAiReservedTransportBone::RVectorType_SAiReservedTransportBone()
{
  scfa::PreRegisterRType(typeid(fa::vector<moho::SAiReservedTransportBone>), this);
}

scfa::RVectorType_SAiReservedTransportBone::~RVectorType_SAiReservedTransportBone() = default;

/**
 * Builds the runtime type name for `vector<SAiReservedTransportBone>` once
 * and returns it.
 */
const char* scfa::RVectorType_SAiReservedTransportBone::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", ResolveReservedTransportBoneType()->GetName());
  return sName.c_str();
}

/**
 * Appends `size=<count>` suffix to the base lexical representation for one
 * `vector<SAiReservedTransportBone>` payload.
 */
fa::string scfa::RVectorType_SAiReservedTransportBone::GetLexical(
  const scfa::RRef& ref
) const
{
  return MakeVectorLexical(this, ref, static_cast<const ReservedTransportBoneVector*>(ref.mObj));
}

const scfa::RIndexed* scfa::RVectorType_SAiReservedTransportBone::IsIndexed() const
{
  return this;
}

/**
 * Initializes reserved-bone vector RTTI metadata lanes including ser callbacks.
 */
void scfa::RVectorType_SAiReservedTransportBone::Init()
{
  size_ = sizeof(ReservedTransportBoneVector);
  version_ = 1;
  serLoadFunc_ = &RVectorType_SAiReservedTransportBone::SerLoad;
  serSaveFunc_ = &RVectorType_SAiReservedTransportBone::SerSave;
}

/**
 * Deserializes reserved-transport-bone vector payload and replaces destination
 * storage.
 */
void scfa::RVectorType_SAiReservedTransportBone::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  auto* const storage = static_cast<ReservedTransportBoneVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  unsigned int count = 0;
  archive->ReadCount(&count);

  ReservedTransportBoneVector loaded{};
  loaded.reserve(static_cast<std::size_t>(count));

  scfa::RType* const elementType = ResolveReservedTransportBoneType();
  SCFA_ASSERT(elementType != nullptr);
  if (!elementType) {
    return;
  }

  const scfa::RRef elementOwner{};
  for (unsigned int i = 0; i < count; ++i) {
    moho::SAiReservedTransportBone entry{};
    archive->Read(elementType, &entry, elementOwner);
    loaded.push_back(entry);
  }

  *storage = loaded;
}

/**
 * Serializes reserved-transport-bone vector payload element-by-element.
 */
void scfa::RVectorType_SAiReservedTransportBone::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  const auto* const storage = static_cast<const ReservedTransportBoneVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  const unsigned int count = static_cast<unsigned int>(storage->size());
  archive->WriteUInt(count);

  scfa::RType* const elementType = ResolveReservedTransportBoneType();
  SCFA_ASSERT(elementType != nullptr);
  if (!elementType) {
    return;
  }

  const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
  for (unsigned int i = 0; i < count; ++i) {
    archive->Write(elementType, &(*storage)[static_cast<std::size_t>(i)], owner);
  }
}

scfa::RRef scfa::RVectorType_SAiReservedTransportBone::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<ReservedTransportBoneVector*>(obj);
  scfa::RRef out{};
  out.mObj = nullptr;
  out.mType = ResolveReservedTransportBoneType();
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out.mObj = &(*storage)[static_cast<std::size_t>(ind)];
  return out;
}

size_t scfa::RVectorType_SAiReservedTransportBone::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const ReservedTransportBoneVector*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType_SAiReservedTransportBone::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<ReservedTransportBoneVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count));
}

/**
 * Constructs and preregisters reflection metadata for
 * `fa::vector<SAttachPoint>`.
 */
scfa::RVectorType_SAttachPoint::RVectorType_SAttachPoint()
{
  scfa::PreRegisterRType(typeid(fa::vector<moho::SAttachPoint>), this);
}

scfa::RVectorType_SAttachPoint::~RVectorType_SAttachPoint() = default;

/**
 * Builds the runtime type name for `vector<SAttachPoint>` once and returns it.
 */
const char* scfa::RVectorType_SAttachPoint::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", ResolveAttachPointType()->GetName());
  return sName.c_str();
}

/**
 * Appends `size=<count>` suffix to the base lexical representation for one
 * `vector<SAttachPoint>` payload.
 */
fa::string scfa::RVectorType_SAttachPoint::GetLexical(
  const scfa::RRef& ref
) const
{
  return MakeVectorLexical(this, ref, static_cast<const AttachPointVector*>(ref.mObj));
}

const scfa::RIndexed* scfa::RVectorType_SAttachPoint::IsIndexed() const
{
  return this;
}

/**
 * Initializes attach-point vector RTTI metadata lanes including ser callbacks.
 */
void scfa::RVectorType_SAttachPoint::Init()
{
  size_ = sizeof(AttachPointVector);
  version_ = 1;
  serLoadFunc_ = &RVectorType_SAttachPoint::SerLoad;
  serSaveFunc_ = &RVectorType_SAttachPoint::SerSave;
}

/**
 * Deserializes attach-point vector payload and replaces destination storage.
 */
void scfa::RVectorType_SAttachPoint::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  auto* const storage = static_cast<AttachPointVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  unsigned int count = 0;
  archive->ReadCount(&count);

  AttachPointVector loaded{};
  loaded.reserve(count);

  scfa::RType* const elementType = ResolveAttachPointType();
  SCFA_ASSERT(elementType != nullptr);
  if (!elementType) {
    return;
  }

  const scfa::RRef elementOwner{};
  for (unsigned int i = 0; i < count; ++i) {
    moho::SAttachPoint point{};
    archive->Read(elementType, &point, elementOwner);
    loaded.push_back(point);
  }

  *storage = loaded;
}

/**
 * Serializes attach-point vector payload element-by-element.
 */
void scfa::RVectorType_SAttachPoint::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  const auto* const storage = static_cast<const AttachPointVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  const unsigned int count = static_cast<unsigned int>(storage->size());
  archive->WriteUInt(count);

  scfa::RType* const elementType = ResolveAttachPointType();
  SCFA_ASSERT(elementType != nullptr);
  if (!elementType) {
    return;
  }

  const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
  for (unsigned int i = 0; i < count; ++i) {
    archive->Write(elementType, &(*storage)[static_cast<std::size_t>(i)], owner);
  }
}

scfa::RRef scfa::RVectorType_SAttachPoint::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<AttachPointVector*>(obj);
  scfa::RRef out{};
  out.mObj = nullptr;
  out.mType = ResolveAttachPointType();
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out.mObj = &(*storage)[static_cast<std::size_t>(ind)];
  return out;
}

size_t scfa::RVectorType_SAttachPoint::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const AttachPointVector*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType_SAttachPoint::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<AttachPointVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count), moho::SAttachPoint{});
}

scfa::RType* IAiTransport::sType = nullptr;

/**
 * Installs the interface vtable; the `Broadcaster` base self-links the
 * listener ring. The second address is an equivalent copy.
 */
IAiTransport::IAiTransport() = default;

/**
 * Nothing of its own: the `Broadcaster` base's destructor unlinks the
 * listener ring.
 */
IAiTransport::~IAiTransport() = default;

/**
 * Sync-facing alias for teleport-beacon lookup.
 */
Unit* IAiTransport::TransportGetTeleportBeaconForSync() const
{
  return TransportGetTeleportBeacon();
}

/**
 * Registers the broadcaster reflection lane for `EAiTransportEvent` and
 * installs process-exit cleanup.
 */
void moho::register_RBroadcasterRType_EAiTransportEvent()
{
  (void)AcquireBroadcasterTransportType();
}

/**
 * Registers the listener reflection lane for `EAiTransportEvent` and installs
 * process-exit cleanup.
 */
void moho::register_RListenerRType_EAiTransportEvent()
{
  (void)AcquireListenerTransportType();
}

/**
 * Constructs/preregisters the `fa::vector<int>` reflection type and
 * installs process-exit cleanup.
 */
void moho::register_RVectorType_int()
{
  (void)AcquireIntVectorType();
}

/**
 * Constructs/preregisters the `fa::vector<SAiReservedTransportBone>`
 * reflection type and installs process-exit cleanup.
 */
void moho::register_RVectorType_SAiReservedTransportBone()
{
  (void)AcquireReservedTransportBoneVectorType();
}

/**
 * Constructs/preregisters the `fa::vector<SAttachPoint>` reflection type
 * and installs process-exit cleanup.
 */
void moho::register_RVectorType_SAttachPoint()
{
  (void)AcquireAttachPointVectorType();
}

namespace
{
  struct IAiTransportReflectionBootstrap
  {
    IAiTransportReflectionBootstrap()
    {
      (void)moho::register_EAiTransportEventTypeInfo();
      (void)moho::register_SAiReservedTransportBoneTypeInfo();
      (void)moho::register_SAttachPointTypeInfo();
      (void)moho::register_STransportPickUpInfoTypeInfo();
      (void)moho::register_IAiTransportTypeInfo();
      (void)moho::register_CAiTransportImplTypeInfo();
      (void)moho::register_RBroadcasterRType_EAiTransportEvent();
      (void)moho::register_RListenerRType_EAiTransportEvent();
      (void)moho::register_RVectorType_int();
      (void)moho::register_RVectorType_SAiReservedTransportBone();
      (void)moho::register_RVectorType_SAttachPoint();
    }
  };

  [[maybe_unused]] IAiTransportReflectionBootstrap gIAiTransportReflectionBootstrap;
} // namespace
