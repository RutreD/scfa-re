// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CTaskEvent.h"

#include <cstddef>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "CTaskThread.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

scfa::RType* CTaskEvent::sType = nullptr;

namespace
{

  [[nodiscard]] scfa::RType* InitializeSTaskEventLinkageTypeInfoStorage()
  {
    static moho::STaskEventLinkageTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* InitializeCTaskEventTypeInfoStorage()
  {
    static moho::CTaskEventTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Upcasts a reflected object lane to `STaskEventLinkage` when compatible.
   */
  [[nodiscard]] STaskEventLinkage* UpcastSTaskEventLinkage(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<STaskEventLinkage>());
    return static_cast<STaskEventLinkage*>(upcast.mObj);
  }

  /**
   * Builds reflected object reference for `STaskEventLinkage` and preserves
   * most-derived complete-object pointer semantics.
   */
  scfa::RRef MakeSTaskEventLinkageRef(
    STaskEventLinkage* linkage
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::RTypeOf<STaskEventLinkage>();
    if (!linkage) {
      return out;
    }

    scfa::RType* dynamicType = scfa::RTypeOf<STaskEventLinkage>();
    try {
      dynamicType = scfa::LookupRType(typeid(*linkage));
    } catch (...) {
      dynamicType = scfa::RTypeOf<STaskEventLinkage>();
    }

    std::int32_t baseOffset = 0;
    const bool derived = dynamicType->IsDerivedFrom(scfa::RTypeOf<STaskEventLinkage>(), &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = linkage;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(linkage, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  /**
   * Reads one tracked pointer lane and upcasts it to `STaskEventLinkage`
   * without changing ownership state.
   */
  [[nodiscard]] STaskEventLinkage* ReadPointerSTaskEventLinkage(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    if (STaskEventLinkage* const linkage = UpcastSTaskEventLinkage(source)) {
      return linkage;
    }

    const char* const expected = scfa::RTypeOf<STaskEventLinkage>()->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "STaskEventLinkage",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(msg.c_str());
  }

  /**
   * Reads one pointer lane, enforces owned-pointer transition
   * (`Unowned -> Owned`), and upcasts to `STaskEventLinkage`.
   */
  STaskEventLinkage* ReadOwnedSTaskEventLinkagePointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    if (tracked.state != scfa::TrackedPointerState::Unowned) {
      throw scfa::SerializationError("Ownership clash while loading an archive");
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    if (STaskEventLinkage* const linkage = UpcastSTaskEventLinkage(source)) {
      tracked.state = scfa::TrackedPointerState::Owned;
      return linkage;
    }

    const char* const expected = scfa::RTypeOf<STaskEventLinkage>()->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "STaskEventLinkage",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(msg.c_str());
  }

  /**
   * Loads one weak pointer lane targeting `STaskEventLinkage` and binds this
   * weak-link node to the decoded owner object.
   */
  void LoadWeakPtrSTaskEventLinkage(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int /*version*/,
    scfa::RRef* ownerRef
  )
  {
    auto* const weak = static_cast<WeakPtr<STaskEventLinkage>*>(objectPtr);
    SCFA_ASSERT(weak != nullptr);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    weak->ResetFromObject(ReadPointerSTaskEventLinkage(archive, owner));
  }

  /**
   * Saves one weak pointer lane targeting `STaskEventLinkage` as an unowned
   * tracked pointer entry.
   */
  void SaveWeakPtrSTaskEventLinkage(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int /*version*/,
    scfa::RRef* ownerRef
  )
  {
    auto* const weak = static_cast<WeakPtr<STaskEventLinkage>*>(objectPtr);
    SCFA_ASSERT(weak != nullptr);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    const scfa::RRef objectRef = MakeSTaskEventLinkageRef(weak ? weak->GetObjectPtr() : nullptr);
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, owner);
  }

  RWeakPtrType<STaskEventLinkage> gRWeakPtrTypeSTaskEventLinkage{};

  /**
   * Materializes the global weak-pointer reflection type for
   * `WeakPtr<STaskEventLinkage>`.
   */
  void RegisterWeakTaskEventLinkagePointerTypeBootstrap()
  {
    (void)gRWeakPtrTypeSTaskEventLinkage;
  }

} // namespace

scfa::RType* WeakPtr_STaskEventLinkage::sType = nullptr;

STaskEventLinkageTypeInfo::STaskEventLinkageTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(STaskEventLinkage), this);
}

STaskEventLinkageTypeInfo::~STaskEventLinkageTypeInfo() = default;

const char* STaskEventLinkageTypeInfo::GetName() const
{
  return "STaskEventLinkage";
}

void STaskEventLinkageTypeInfo::Init()
{
  size_ = sizeof(STaskEventLinkage);
  newRefFunc_ = &STaskEventLinkageTypeInfo::NewRef;
  ctorRefFunc_ = &STaskEventLinkageTypeInfo::CtrRef;
  deleteFunc_ = &STaskEventLinkageTypeInfo::Delete;
  dtrFunc_ = &STaskEventLinkageTypeInfo::Destruct;
  scfa::RType::Init();
  Finish();
}

scfa::RRef STaskEventLinkageTypeInfo::NewRef()
{
  return scfa::NewObjectRef<STaskEventLinkage>();
}

scfa::RRef STaskEventLinkageTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const linkage = static_cast<STaskEventLinkage*>(objectStorage);
  if (linkage) {
    new (linkage) STaskEventLinkage();
  }
  return MakeSTaskEventLinkageRef(linkage);
}

void STaskEventLinkageTypeInfo::Delete(
  void* const objectStorage
)
{
  auto* const linkage = static_cast<STaskEventLinkage*>(objectStorage);
  if (!linkage) {
    return;
  }

  linkage->~STaskEventLinkage();
  ::operator delete(linkage);
}

void STaskEventLinkageTypeInfo::Destruct(
  void* const objectStorage
)
{
  auto* const linkage = static_cast<STaskEventLinkage*>(objectStorage);
  if (!linkage) {
    return;
  }

  linkage->~STaskEventLinkage();
}

/**
 * Runs the `scfa::RType` base construction, then pre-registers itself as the
 * reflected type for `WeakPtr<STaskEventLinkage>`.
 */
RWeakPtrType<STaskEventLinkage>::RWeakPtrType()
  : scfa::RType()
  , scfa::RIndexed()
{
  // `WeakPtr_STaskEventLinkage` is only the holder of its statics, so registering that left
  // the weak pointer without a type and failed every save of a task waiting on an event.
  scfa::PreRegisterRType(typeid(WeakPtr<STaskEventLinkage>), this);
}

RWeakPtrType<STaskEventLinkage>::~RWeakPtrType() = default;

const char* RWeakPtrType<STaskEventLinkage>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("WeakPtr<%s>", scfa::RTypeOf<STaskEventLinkage>()->GetName());
  return sName.c_str();
}

fa::string RWeakPtrType<STaskEventLinkage>::GetLexical(
  const scfa::RRef& ref
) const
{
  auto* const weak = static_cast<const WeakPtr<STaskEventLinkage>*>(ref.mObj);
  if (!weak || !weak->HasValue()) {
    return fa::string("NULL");
  }

  const scfa::RRef linkageRef = MakeSTaskEventLinkageRef(weak->GetObjectPtr());
  if (!linkageRef.mObj) {
    return fa::string("NULL");
  }

  const fa::string inner = linkageRef.GetLexical();
  return scfa::STR_Printf("[%s]", inner.c_str());
}

const scfa::RIndexed* RWeakPtrType<STaskEventLinkage>::IsIndexed() const
{
  return this;
}

const scfa::RIndexed* RWeakPtrType<STaskEventLinkage>::IsPointer() const
{
  return this;
}

void RWeakPtrType<STaskEventLinkage>::Init()
{
  size_ = sizeof(moho::WeakPtr<moho::STaskEventLinkage>);
  version_ = 1;
  serLoadFunc_ = &LoadWeakPtrSTaskEventLinkage;
  serSaveFunc_ = &SaveWeakPtrSTaskEventLinkage;
}

scfa::RRef RWeakPtrType<STaskEventLinkage>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  SCFA_ASSERT(ind == 0);
  if (ind != 0) {
    return MakeSTaskEventLinkageRef(nullptr);
  }

  auto* const weak = static_cast<WeakPtr<STaskEventLinkage>*>(obj);
  if (!weak) {
    return MakeSTaskEventLinkageRef(nullptr);
  }

  return MakeSTaskEventLinkageRef(weak->GetObjectPtr());
}

size_t RWeakPtrType<STaskEventLinkage>::GetCount(
  void* const obj
) const
{
  auto* const weak = static_cast<WeakPtr<STaskEventLinkage>*>(obj);
  if (!weak) {
    return 0u;
  }
  return weak->HasValue() ? 1u : 0u;
}

CTaskEvent::CTaskEvent()
  : mTriggered(false)
  , mWaitLinks()
{}

/**
 * Unbinds weak references from both directions and unlinks this node from the
 * parent event wait-list.
 */
STaskEventLinkage::~STaskEventLinkage()
{
  mThreadRef.ResetFromObject(nullptr);
  // The `WeakObject` base then drops the weak references, and the
  // `TDatListItem` base unlinks from the wait list.
}

/**
 * Resolves/caches reflected RTTI metadata for `WeakPtr<STaskEventLinkage>`.
 */
scfa::RType* WeakPtr_STaskEventLinkage::ResolveType()
{
  scfa::RType* type = sType;
  if (!type) {
    type = scfa::LookupRType(typeid(WeakPtr<STaskEventLinkage>));
    sType = type;
  }

  return type;
}

/**
 * Loads one `WeakPtr<STaskEventLinkage>` lane through reflected type metadata.
 */
void WeakPtr_STaskEventLinkage::Read(
  scfa::ReadArchive* const archive,
  void* const object,
  const scfa::RRef& ownerRef
)
{
  archive->Read(ResolveType(), object, ownerRef);
}

/**
 * Saves one `WeakPtr<STaskEventLinkage>` lane through reflected type metadata.
 */
void WeakPtr_STaskEventLinkage::Write(
  scfa::WriteArchive* const archive,
  const void* const object,
  const scfa::RRef& ownerRef
)
{
  archive->Write(ResolveType(), object, ownerRef);
}

/**
 * Atomically rebinds an intrusive `WeakPtr<STaskEventLinkage>` slot to a new linkage. Walks the prior owner's weak
 * chain to remove `slot`, then inserts at the new owner's chain head.
 */
WeakPtr<STaskEventLinkage>* WeakPtr_STaskEventLinkage::SetObject(
  WeakPtr<STaskEventLinkage>* const slot,
  STaskEventLinkage* const linkage
) noexcept
{
  if (slot != nullptr) {
    slot->ResetFromObject(linkage);
  }
  return slot;
}

/**
 * Destroys all wait-link nodes, destroys their waiting threads when still
 * valid, then unlinks this event from its owner list.
 */
CTaskEvent::~CTaskEvent()
{
  while (mWaitLinks.mNext != &mWaitLinks) {
    auto* const link = static_cast<STaskEventLinkage*>(mWaitLinks.mNext);
    CTaskThread* const waitingThread = link->mThreadRef.GetObjectPtr();
    delete link;
    if (waitingThread != nullptr) {
      waitingThread->Destroy();
    }
  }
}

#if SCFA_ARCH_64BIT // sim_PoseSleep
void (*moho::gTaskEventWaitAdded)(moho::CTaskEvent* event) = nullptr;
#endif

/**
 * Stages the provided thread when needed, allocates a new wait-link node,
 * binds its thread weak-link, then appends it to this event wait-list.
 */
STaskEventLinkage* CTaskEvent::EventWait(
  CTaskThread* const thread
)
{
  if (mTriggered) {
    return nullptr;
  }

  if (!thread->mStaged) {
    thread->Stage();
  }

  auto* const linkage = new STaskEventLinkage();
  linkage->mThreadRef.ResetFromObject(thread);
  linkage->ListLinkBefore(&mWaitLinks);
#if SCFA_ARCH_64BIT
  if (gTaskEventWaitAdded != nullptr) {
    gTaskEventWaitAdded(
      this
    ); // Added in our engine implementation (sim_PoseSleep): a manipulator's steady test reads its waiters
  }
#endif
  return linkage;
}

/**
 * Applies signaled state; when set to true, drains all wait links, clears
 * pending-frame throttles, and unstages waiting threads.
 */
void CTaskEvent::EventSetSignaled(
  const bool signaled
)
{
  if (signaled) {
    while (mWaitLinks.mNext != &mWaitLinks) {
      auto* const linkage = static_cast<STaskEventLinkage*>(mWaitLinks.mNext);
      CTaskThread* const thread = linkage->mThreadRef.GetObjectPtr();

      delete linkage;

      if (thread) {
        thread->SetPendingFrames(0);
        if (thread->mStaged) {
          thread->Unstage();
        }
      }
    }
  }

  mTriggered = signaled;
}

void CTaskEvent::DeserializeWaitLinks(
  scfa::ReadArchive* const archive
)
{
  const scfa::RRef owner{};
  while (true) {
    STaskEventLinkage* const linkage = ReadOwnedSTaskEventLinkagePointer(archive, owner);
    if (!linkage) {
      return;
    }
    linkage->ListLinkBefore(&mWaitLinks);
  }
}

void CTaskEvent::SerializeWaitLinks(
  scfa::WriteArchive* const archive
) const
{
  const scfa::RRef owner{};
  for (STaskEventLinkage* const node : mWaitLinks.owners()) {
    const scfa::RRef objectRef = MakeSTaskEventLinkageRef(node);
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Owned, owner);
  }

  const scfa::RRef nullRef = MakeSTaskEventLinkageRef(nullptr);
  scfa::WriteRawPointer(archive, nullRef, scfa::TrackedPointerState::Unowned, owner);
}

CTaskEventTypeInfo::CTaskEventTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CTaskEvent), this);
}

CTaskEventTypeInfo::~CTaskEventTypeInfo() = default;

const char* CTaskEventTypeInfo::GetName() const
{
  return "CTaskEvent";
}

void CTaskEventTypeInfo::Init()
{
  size_ = sizeof(CTaskEvent);
  scfa::RType::Init();
  Finish();
}

namespace moho
{
  /**
   * Materializes the startup `STaskEventLinkageTypeInfo` object.
   */
  void register_STaskEventLinkageTypeInfo()
  {
    (void)InitializeSTaskEventLinkageTypeInfoStorage();
  }

  /**
   * Materializes the startup `CTaskEventTypeInfo` object.
   */
  void register_CTaskEventTypeInfo()
  {
    (void)InitializeCTaskEventTypeInfoStorage();
  }
} // namespace moho

namespace
{
  struct CTaskEventReflectionBootstrap
  {
    CTaskEventReflectionBootstrap()
    {
      moho::register_STaskEventLinkageTypeInfo();
      moho::register_CTaskEventTypeInfo();
      RegisterWeakTaskEventLinkagePointerTypeBootstrap();
    }
  };

  [[maybe_unused]] CTaskEventReflectionBootstrap gCTaskEventReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_STaskEventLinkageTypeInfo_7aa7c0,
  moho::register_STaskEventLinkageTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_CTaskEventTypeInfo_7aa7c0,
  moho::register_CTaskEventTypeInfo
)

namespace moho
{
  /**
   * Inlined into `scfa::SerSaveLoadHelper<CTaskEvent>::Deserialize`.
   */
  void CTaskEvent::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    archive->ReadBool(&mTriggered);
    DeserializeWaitLinks(archive);
  }

  /**
   * Inlined into `scfa::SerSaveLoadHelper<CTaskEvent>::Serialize`.
   */
  void CTaskEvent::MemberSerialize(
    scfa::WriteArchive* const archive
  )
  {
    archive->WriteBool(mTriggered);
    SerializeWaitLinks(archive);
  }
} // namespace moho

namespace moho
{
  struct CTaskEventSerializer : scfa::SerSaveLoadHelper<CTaskEvent>
  {};
} // namespace moho

namespace
{
  moho::CTaskEventSerializer gCTaskEventSerializer;
} // namespace

namespace moho
{
  /**
   * Loads the weak thread reference. Inlined into
   * `scfa::SerSaveLoadHelper<STaskEventLinkage>::Deserialize`.
   */
  void STaskEventLinkage::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    archive->Read(scfa::RTypeOf<WeakPtr<CTaskThread>>(), &mThreadRef, scfa::RRef{});
  }

  /**
   * Saves the weak thread reference. Inlined into
   * `scfa::SerSaveLoadHelper<STaskEventLinkage>::Serialize`.
   */
  void STaskEventLinkage::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->Write(scfa::RTypeOf<WeakPtr<CTaskThread>>(), &mThreadRef, scfa::RRef{});
  }
} // namespace moho

namespace moho
{
  struct STaskEventLinkageSerializer : scfa::SerSaveLoadHelper<STaskEventLinkage>
  {};
} // namespace moho

namespace
{
  moho::STaskEventLinkageSerializer gSTaskEventLinkageSerializer;
} // namespace
