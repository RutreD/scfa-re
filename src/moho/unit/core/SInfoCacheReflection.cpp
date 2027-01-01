// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/SInfoCacheReflection.h"

#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/Reflection.h"

namespace moho
{
  scfa::RType* SInfoCache::sType = nullptr;
} // namespace moho

namespace
{
  using TypeInfo = moho::SInfoCacheTypeInfo;

#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
  /**
   * In a keyframe, with the number of a unit's formation: that formation was freed, so the unit points to none.
   */
  constexpr std::uint64_t kFormationGone = std::uint64_t{1} << 63u;
#endif

  [[nodiscard]] TypeInfo& AcquireSInfoCacheTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RType* CachedRType(
    const std::type_info& typeInfo
  )
  {
    return scfa::LookupRType(typeInfo);
  }

  template <class TObject>
  [[nodiscard]] scfa::RType* CachedRType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = CachedRType(typeid(TObject));
    }
    return cached;
  }

  template <class TObject>
  [[nodiscard]] scfa::RRef MakeTrackedRef(
    const TObject* const object
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = CachedRType<TObject>();
    if (!object) {
      return out;
    }

    scfa::RType* runtimeType = out.mType;
    try {
      runtimeType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      runtimeType = out.mType;
    }

    if (!runtimeType || !out.mType) {
      out.mObj = const_cast<TObject*>(object);
      out.mType = runtimeType ? runtimeType : out.mType;
      return out;
    }

    std::int32_t baseOffset = 0;
    const bool derived = runtimeType->IsDerivedFrom(out.mType, &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = const_cast<TObject*>(object);
      out.mType = runtimeType;
      return out;
    }

    out.mObj = scfa::CompleteObject(object, baseOffset);
    out.mType = runtimeType;
    return out;
  }

  template <class TObject>
  [[nodiscard]] TObject* ReadTrackedPointer(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RType* const expectedType = CachedRType<TObject>();
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<TObject*>(upcast.mObj);
    }

    const char* const expected = expectedType ? expectedType->GetName() : "null";
    const char* const actual = tracked.type ? tracked.type->GetName() : "null";
    const fa::string message = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected,
      actual
    );
    throw scfa::SerializationError(message.c_str());
  }

  template <class TObject>
  void WriteTrackedPointer(
    scfa::WriteArchive* const archive,
    const TObject* const object,
    const scfa::TrackedPointerState state,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef objectRef = MakeTrackedRef(object);
    scfa::WriteRawPointer(archive, objectRef, state, ownerRef);
  }

  /**
   * Forces `SInfoCacheTypeInfo` construction.
   */
  void register_SInfoCacheTypeInfo_Impl()
  {
    (void)AcquireSInfoCacheTypeInfo();
  }

  struct SInfoCacheReflectionBootstrap
  {
    SInfoCacheReflectionBootstrap()
    {
      (void)register_SInfoCacheTypeInfo_Impl();
    }
  };

  SInfoCacheReflectionBootstrap gSInfoCacheReflectionBootstrap;
} // namespace

namespace moho
{
  SInfoCacheTypeInfo::SInfoCacheTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(moho::SInfoCache), this);
  }

  SInfoCacheTypeInfo::~SInfoCacheTypeInfo()
  {
    fields_ = fa::vector<scfa::RField>{};
    bases_ = fa::vector<scfa::RField>{};
  }

  const char* SInfoCacheTypeInfo::GetName() const
  {
    return "SInfoCache";
  }

  void SInfoCacheTypeInfo::Init()
  {
    size_ = sizeof(moho::SInfoCache);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Loads the raw formation pointer, reflected weak unit pointer, and trailing
   * scalar/vector lanes for `SInfoCache`.
   */
  void SInfoCache::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int,
    const scfa::RRef& ownerRef
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    // Added in our engine implementation (replay keyframes): see
    // MemberSerialize.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      std::uint64_t saved = 0;
      archive->ReadUInt64(&saved);
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      mFormationNumber = saved & ~kFormationGone;
      SimBlockLane::NoteUsed(mFormationNumber);
      saved = (saved & kFormationGone) != 0u ? 0u : saved;
#endif
      SIM_NoteKeyframeFormationPointer(reinterpret_cast<void**>(&mFormationLayer), saved);
    } else {
      mFormationLayer =
        static_cast<moho::CFormationInstance*>(ReadTrackedPointer<moho::IFormationInstance>(archive, ownerRef));
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      mFormationNumber = mFormationLayer != nullptr ? SimBlockLane::NumberOf(mFormationLayer) : SimBlockLane::kNone;
#endif
    }

    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::IUnit>>(), &mFormationLeadRef, ownerRef);
    archive->ReadInt(&mFormationPriorityOrder);
    archive->ReadBool(&mHasFormationSpeedData);
    archive->ReadFloat(&mFormationTopSpeed);
    archive->ReadFloat(&mFormationDistanceMetric);
    archive->Read(scfa::RTypeOf<moho::Vector3f>(), &mFormationHeadingHint, ownerRef);
  }

  /**
   * Saves the raw formation pointer, reflected weak unit pointer, and trailing
   * scalar/vector lanes for `SInfoCache`.
   */
  void SInfoCache::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int,
    const scfa::RRef& ownerRef
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    // Added in our engine implementation (replay keyframes): this cache can name a formation that was
    // freed, so there may be no formation to follow. Only its number counts (SimBlockLane; on x86 its address): a new
    // formation that got it compares equal.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      archive->WriteUInt64(mFormationNumber | (mFormationNumber == 0u || FormationIsAlive() ? 0u : kFormationGone));
#else
      archive->WriteUInt64(reinterpret_cast<std::uintptr_t>(mFormationLayer));
#endif
    } else {
      WriteTrackedPointer(
        archive,
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
        static_cast<const moho::IFormationInstance*>(FormationIsAlive() ? mFormationLayer : nullptr),
#else
        static_cast<const moho::IFormationInstance*>(mFormationLayer),
#endif
        scfa::TrackedPointerState::Unowned,
        ownerRef
      );
    }

    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::IUnit>>(), &mFormationLeadRef, ownerRef);
    archive->WriteInt(mFormationPriorityOrder);
    archive->WriteBool(mHasFormationSpeedData);
    archive->WriteFloat(mFormationTopSpeed);
    archive->WriteFloat(mFormationDistanceMetric);
    archive->Write(scfa::RTypeOf<moho::Vector3f>(), &mFormationHeadingHint, ownerRef);
  }
} // namespace moho

namespace moho
{
  struct SInfoCacheSerializer : scfa::SerSaveLoadHelper<SInfoCache>
  {};
} // namespace moho

namespace
{
  moho::SInfoCacheSerializer gSInfoCacheSerializer;
} // namespace
