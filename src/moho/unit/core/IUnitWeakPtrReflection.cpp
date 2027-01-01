// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/IUnitWeakPtrReflection.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  class IUnitTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "IUnit";
    }

    void Init() override
    {
      size_ = sizeof(moho::IUnit);
      scfa::RType::Init();
      Finish();
    }
  };

  using WeakPtrIUnitType = moho::RWeakPtrType<moho::IUnit>;
  using FastVectorWeakPtrIUnitType = scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>;

  constexpr const char kReflectWeakPtrHeaderPath[] = __FILE__;

  [[nodiscard]] scfa::RType* CachedIUnitType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::IUnit));
      if (!cached) {
        cached = moho::preregister_IUnitTypeInfoStartup();
      }
    }
    return cached;
  }

  [[nodiscard]] scfa::RType* CachedWeakPtrIUnitType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::WeakPtr<moho::IUnit>));
      if (!cached) {
        cached = moho::preregister_WeakPtrIUnitTypeStartup();
      }
    }
    return cached;
  }

  [[nodiscard]] FastVectorWeakPtrIUnitType* AcquireFastVectorWeakPtrIUnitType()
  {
    static FastVectorWeakPtrIUnitType sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RRef MakeIUnitRefFromRawObject(
    void* rawObject
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = CachedIUnitType();

    if (!rawObject) {
      return out;
    }

    auto* const iunit = static_cast<moho::IUnit*>(rawObject);
    scfa::RType* dynamicType = CachedIUnitType();
    try {
      dynamicType = scfa::LookupRType(typeid(*iunit));
    } catch (...) {
      dynamicType = CachedIUnitType();
    }

    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType->IsDerivedFrom(CachedIUnitType(), &baseOffset);
    SCFA_ASSERT(isDerived);
    if (!isDerived) {
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(rawObject, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  [[nodiscard]] scfa::RRef MakeIUnitRefFromWeakPtr(
    const moho::WeakPtr<moho::IUnit>& weak
  )
  {
    return MakeIUnitRefFromRawObject(weak.GetObjectPtr());
  }

  struct BoundThiscallInvoker
  {
    using InvokeFn = int(__thiscall*)(void* boundObject);

    InvokeFn invoke;
    void* boundObject;
  };

  /**
   * Loads tracked pointer payload and assigns the weak pointer from the upcast IUnit object.
   */
  void LoadWeakPtrIUnit(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const weak = static_cast<moho::WeakPtr<moho::IUnit>*>(objectPtr);
    SCFA_ASSERT(weak != nullptr);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, owner);
    if (!tracked.object) {
      weak->ResetFromObject(nullptr);
      return;
    }

    scfa::RRef trackedRef{};
    trackedRef.mObj = tracked.object;
    trackedRef.mType = tracked.type;

    const scfa::RRef upcast = scfa::REF_UpcastPtr(trackedRef, CachedIUnitType());
    if (!upcast.mObj) {
      const char* const expected = CachedIUnitType()->GetName();
      const char* const actual = trackedRef.GetTypeName();
      const fa::string msg = scfa::STR_Printf(
        "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
        "instead",
        expected ? expected : "IUnit",
        actual ? actual : "unknown"
      );
      throw std::runtime_error(msg.c_str());
    }

    weak->ResetFromObject(static_cast<moho::IUnit*>(upcast.mObj));
  }

  /**
   * Converts the weak pointer payload into `RRef` and writes it as an unowned raw pointer.
   */
  void SaveWeakPtrIUnit(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const weak = static_cast<moho::WeakPtr<moho::IUnit>*>(objectPtr);
    SCFA_ASSERT(weak != nullptr);

    const scfa::RRef objectRef = MakeIUnitRefFromWeakPtr(*weak);
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, owner);
  }

  /**
   * Reads the element count, resizes the `fastvector<WeakPtr<IUnit>>` to it with empty weak pointers (`resize`), then
   * reads every element through the archive as a `WeakPtr<IUnit>` owned by `ownerRef` (`ReadArchive::Read`).
   */
  void LoadFastVectorWeakPtrIUnit(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto& weakUnits = *static_cast<scfa::core::FastVectorInline<moho::WeakPtr<moho::IUnit>>*>(objectPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);
    weakUnits.resize(count, moho::WeakPtr<moho::IUnit>{});
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(CachedWeakPtrIUnitType(), &weakUnits[i], *ownerRef);
    }
  }

  /**
   * Writes the element count, then every element through the archive
   * (`WriteArchive::Write`) owned by `ownerRef`.
   */
  void SaveFastVectorWeakPtrIUnit(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    const auto& weakUnits =
      *reinterpret_cast<const scfa::core::FastVectorInline<moho::WeakPtr<moho::IUnit>>*>(objectPtr);

    const unsigned int count = static_cast<unsigned int>(weakUnits.Size());
    archive->WriteUInt(count);
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(CachedWeakPtrIUnitType(), &weakUnits[i], *ownerRef);
    }
  }

} // namespace

/**
 * Builds lexical type name `"WeakPtr<%s>"` once from the reflected IUnit
 * pointee type and returns it.
 */
const char* moho::RWeakPtrType<moho::IUnit>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("WeakPtr<%s>", CachedIUnitType()->GetName());
  return sName.c_str();
}

/**
 * Returns `"NULL"` for empty weak pointers, otherwise wraps pointee lexical
 * text inside square brackets.
 */
fa::string moho::RWeakPtrType<moho::IUnit>::GetLexical(
  const scfa::RRef& ref
) const
{
  auto* const weak = static_cast<const moho::WeakPtr<moho::IUnit>*>(ref.mObj);
  if (!weak || !weak->HasValue()) {
    return fa::string("NULL");
  }

  const scfa::RRef pointee = MakeIUnitRefFromWeakPtr(*weak);
  if (!pointee.mObj) {
    return fa::string("NULL");
  }

  const fa::string inner = pointee.GetLexical();
  return scfa::STR_Printf("[%s]", inner.c_str());
}

const scfa::RIndexed* moho::RWeakPtrType<moho::IUnit>::IsIndexed() const
{
  return this;
}

const scfa::RIndexed* moho::RWeakPtrType<moho::IUnit>::IsPointer() const
{
  return this;
}

void moho::RWeakPtrType<moho::IUnit>::Init()
{
  size_ = sizeof(moho::WeakPtr<moho::IUnit>);
  version_ = 1;
  serLoadFunc_ = &LoadWeakPtrIUnit;
  serSaveFunc_ = &SaveWeakPtrIUnit;
}

/**
 * Asserts `index == 0` and returns the pointed `IUnit` as a reflected `RRef`.
 */
scfa::RRef moho::RWeakPtrType<moho::IUnit>::SubscriptIndex(
  void* obj,
  const int ind
) const
{
  if (ind != 0) {
    scfa::HandleAssertFailure("invariant broken: index == 0", 64, kReflectWeakPtrHeaderPath);
  }

  auto* const weak = static_cast<moho::WeakPtr<moho::IUnit>*>(obj);
  return MakeIUnitRefFromWeakPtr(*weak);
}

size_t moho::RWeakPtrType<moho::IUnit>::GetCount(
  void* obj
) const
{
  auto* const weak = static_cast<moho::WeakPtr<moho::IUnit>*>(obj);
  if (!weak) {
    return 0;
  }
  return weak->HasValue() ? 1u : 0u;
}

scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::~RFastVectorType() = default;

/**
 * Builds lexical type name `"fastvector<%s>"` once from the reflected
 * `WeakPtr<IUnit>` element type and returns it.
 */
const char* scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("fastvector<%s>", CachedWeakPtrIUnitType()->GetName());
  return sName.c_str();
}

/**
 * Formats vector lexical text and appends the runtime weak-pointer element count.
 */
fa::string scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  const int count = static_cast<int>(GetCount(ref.mObj));
  return scfa::STR_Printf("%s, size=%d", base.c_str(), count);
}

const scfa::RIndexed* scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::IsIndexed() const
{
  return this;
}

void scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::Init()
{
  size_ = sizeof(scfa::core::FastVectorInline<moho::WeakPtr<moho::IUnit>>);
  version_ = 1;
  serLoadFunc_ = &LoadFastVectorWeakPtrIUnit;
  serSaveFunc_ = &SaveFastVectorWeakPtrIUnit;
}

scfa::RRef scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::SubscriptIndex(
  void* obj,
  const int ind
) const
{
  auto* const weakUnits = static_cast<scfa::core::FastVectorInline<moho::WeakPtr<moho::IUnit>>*>(obj);
  SCFA_ASSERT(weakUnits != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(static_cast<std::size_t>(ind) < GetCount(obj));

  if (!weakUnits || ind < 0 || static_cast<std::size_t>(ind) >= GetCount(obj)) {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = CachedIUnitType();
    return out;
  }

  return MakeIUnitRefFromWeakPtr((*weakUnits)[ind]);
}

size_t scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::GetCount(
  void* obj
) const
{
  if (!obj) {
    return 0u;
  }
  return static_cast<const scfa::core::FastVectorInline<moho::WeakPtr<moho::IUnit>>*>(obj)->Size();
}

/**
 * Resizes the reflected `fastvector<WeakPtr<IUnit>>` to `count`, filling with
 * an empty `WeakPtr<IUnit>` built on the stack and released after the `resize`.
 */
void scfa::RFastVectorType<moho::WeakPtr<moho::IUnit>>::SetCount(
  void* obj,
  const int count
) const
{
  static_cast<scfa::core::FastVectorInline<moho::WeakPtr<moho::IUnit>>*>(obj)->resize(
    static_cast<std::size_t>(count), moho::WeakPtr<moho::IUnit>{}
  );
}

/**
 * Constructs/preregisters RTTI metadata for `IUnit`.
 */
scfa::RType* moho::preregister_IUnitTypeInfoStartup()
{
  static IUnitTypeInfo sInstance;
  scfa::PreRegisterRType(typeid(moho::IUnit), &sInstance);
  return &sInstance;
}

/**
 * Constructs/preregisters RTTI metadata for `WeakPtr<IUnit>`.
 */
scfa::RType* moho::preregister_WeakPtrIUnitTypeStartup()
{
  static WeakPtrIUnitType sInstance;
  scfa::PreRegisterRType(typeid(moho::WeakPtr<moho::IUnit>), &sInstance);
  return &sInstance;
}

/**
 * Constructs/preregisters RTTI metadata for
 * `scfa::fastvector<moho::WeakPtr<moho::IUnit>>`.
 */
scfa::RType* scfa::preregister_FastVectorWeakPtrIUnitTypeStartup()
{
  auto* const typeInfo = AcquireFastVectorWeakPtrIUnitType();
  scfa::PreRegisterRType(typeid(scfa::fastvector<moho::WeakPtr<moho::IUnit>>), typeInfo);
  return typeInfo;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_IUnitTypeInfoStartup_b5549d,
  moho::preregister_IUnitTypeInfoStartup
)
SCFA_PREREGISTER_INIT(
  preregister_WeakPtrIUnitTypeStartup_b5549d,
  moho::preregister_WeakPtrIUnitTypeStartup
)
SCFA_PREREGISTER_INIT(
  preregister_FastVectorWeakPtrIUnitTypeStartup_b5549d,
  scfa::preregister_FastVectorWeakPtrIUnitTypeStartup
)
