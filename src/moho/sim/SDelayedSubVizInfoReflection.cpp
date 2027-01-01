// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SDelayedSubVizInfoReflection.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using DelayedSubVizVector = fa::vector<moho::SDelayedSubVizInfo>;
  using DelayedSubVizVectorType = scfa::RVectorType<moho::SDelayedSubVizInfo>;

  // -- MSVC's own compiler-generated dynamic initializer for this global; see
  // scfa::SerSaveLoadHelper<T>'s class-level comment in Reflection.h (same
  // shape already established for scfa::PrimitiveSerHelper<T,IntType>).
  moho::SDelayedSubVizInfoSerializer gSDelayedSubVizInfoSerializer;

  [[nodiscard]] DelayedSubVizVectorType* AcquireDelayedSubVizVectorType()
  {
    static DelayedSubVizVectorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* ConstructAndRegisterDelayedSubVizVectorType()
  {
    DelayedSubVizVectorType* const type = AcquireDelayedSubVizVectorType();
    scfa::PreRegisterRType(typeid(fa::vector<moho::SDelayedSubVizInfo>), type);
    return type;
  }

  scfa::ReadArchive* ReadDelayedSubVizInfoViaRTypeVariant1(
    scfa::ReadArchive* const archive,
    void* const object,
    const scfa::RRef* const ownerRef
  )
  {
    scfa::RType* const elementType = scfa::CachedLookup<moho::SDelayedSubVizInfo>(moho::SDelayedSubVizInfo::sType);
    if (archive && object && elementType) {
      archive->Read(elementType, object, ownerRef ? *ownerRef : scfa::RRef{});
    }
    return archive;
  }

  scfa::WriteArchive* WriteDelayedSubVizInfoViaRTypeVariant1(
    scfa::WriteArchive* const archive,
    const void* const object,
    const scfa::RRef* const ownerRef
  )
  {
    scfa::RType* const elementType = scfa::CachedLookup<moho::SDelayedSubVizInfo>(moho::SDelayedSubVizInfo::sType);
    if (archive && object && elementType) {
      archive->Write(elementType, object, ownerRef ? *ownerRef : scfa::RRef{});
    }
    return archive;
  }

  /**
   * Loads delayed-sub-viz vector elements from archive and replaces destination
   * storage.
   */
  void LoadSDelayedSubVizInfoVector(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const out = static_cast<DelayedSubVizVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(out != nullptr);
    if (!archive || !out) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    DelayedSubVizVector loaded{};
    loaded.reserve(static_cast<std::size_t>(count));
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    scfa::RType* const elementType = scfa::CachedLookup<moho::SDelayedSubVizInfo>(moho::SDelayedSubVizInfo::sType);

    for (unsigned int i = 0; i < count; ++i) {
      moho::SDelayedSubVizInfo element{};
      if (elementType) {
        (void)ReadDelayedSubVizInfoViaRTypeVariant1(archive, &element, &owner);
      } else {
        element.MemberDeserialize(archive);
      }
      loaded.push_back(element);
    }

    *out = loaded;
  }

  /**
   * Saves delayed-sub-viz vector payload to archive element-by-element.
   */
  void SaveSDelayedSubVizInfoVector(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const source = static_cast<const DelayedSubVizVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(source != nullptr);
    if (!archive || !source) {
      return;
    }

    const unsigned int count = static_cast<unsigned int>(source->size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = scfa::CachedLookup<moho::SDelayedSubVizInfo>(moho::SDelayedSubVizInfo::sType);
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};

    for (unsigned int i = 0; i < count; ++i) {
      const moho::SDelayedSubVizInfo& element = (*source)[static_cast<std::size_t>(i)];
      if (elementType) {
        (void)WriteDelayedSubVizInfoViaRTypeVariant1(archive, &element, &owner);
      } else {
        element.MemberSerialize(archive);
      }
    }
  }

  struct SDelayedSubVizInfoReflectionBootstrap
  {
    SDelayedSubVizInfoReflectionBootstrap()
    {
      (void)moho::preregister_SDelayedSubVizInfoTypeInfo();
      moho::register_SDelayedSubVizInfoSerializer();
      (void)moho::register_SDelayedSubVizInfoVectorTypeStartup();
    }
  };

  SDelayedSubVizInfoReflectionBootstrap gSDelayedSubVizInfoReflectionBootstrap;
} // namespace

namespace moho
{
  class SDelayedSubVizInfoTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SDelayedSubVizInfo";
    }

    void Init() override
    {
      size_ = sizeof(SDelayedSubVizInfo);
      scfa::RType::Init();
      Finish();
    }
  };

  /**
   * Constructs/preregisters reflection metadata for `SDelayedSubVizInfo`.
   */
  scfa::RType* preregister_SDelayedSubVizInfoTypeInfo()
  {
    static SDelayedSubVizInfoTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SDelayedSubVizInfo), &typeInfo);
    return &typeInfo;
  }

  scfa::RType* SDelayedSubVizInfo::sType = nullptr;

  scfa::RType* SDelayedSubVizInfo::StaticGetClass()
  {
    return scfa::CachedLookup<moho::SDelayedSubVizInfo>(moho::SDelayedSubVizInfo::sType);
  }

  void SDelayedSubVizInfo::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3<float>>();
    scfa::RRef ownerRef{};
    archive->Read(vector3Type, &mLastPos, ownerRef);
    archive->ReadFloat(&mRadius);
    archive->ReadInt(&mTicksTilUpdate);
  }

  void SDelayedSubVizInfo::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3<float>>();
    scfa::RRef ownerRef{};
    archive->Write(vector3Type, &mLastPos, ownerRef);
    archive->WriteFloat(mRadius);
    archive->WriteInt(mTicksTilUpdate);
  }

  /**
   * Forces this translation unit's global `SDelayedSubVizInfoSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_SDelayedSubVizInfoSerializer()
  {
    (void)gSDelayedSubVizInfoSerializer;
  }

  scfa::RType* register_SDelayedSubVizInfoVectorType()
  {
    return ConstructAndRegisterDelayedSubVizVectorType();
  }

  void register_SDelayedSubVizInfoVectorTypeStartup()
  {
    (void)register_SDelayedSubVizInfoVectorType();
  }
} // namespace moho

scfa::RRef* scfa::RRef_SDelayedSubVizInfo(
  scfa::RRef* const outRef,
  moho::SDelayedSubVizInfo* const value
)
{
  if (!outRef) {
    return nullptr;
  }

  outRef->mObj = value;
  outRef->mType = moho::SDelayedSubVizInfo::StaticGetClass();
  return outRef;
}

/**
 * Builds `vector<SDelayedSubVizInfo>` once and returns it.
 */
const char* scfa::RVectorType<moho::SDelayedSubVizInfo>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", moho::SDelayedSubVizInfo::StaticGetClass()->GetName());
  return sName.c_str();
}

fa::string scfa::RVectorType<moho::SDelayedSubVizInfo>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType<moho::SDelayedSubVizInfo>::IsIndexed() const
{
  return this;
}

void scfa::RVectorType<moho::SDelayedSubVizInfo>::Init()
{
  size_ = sizeof(fa::vector<moho::SDelayedSubVizInfo>);
  version_ = 1;
  serLoadFunc_ = &LoadSDelayedSubVizInfoVector;
  serSaveFunc_ = &SaveSDelayedSubVizInfoVector;
}

scfa::RRef scfa::RVectorType<moho::SDelayedSubVizInfo>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<DelayedSubVizVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(storage != nullptr && static_cast<std::size_t>(ind) < storage->size());

  scfa::RRef out{};
  scfa::RRef_SDelayedSubVizInfo(&out, nullptr);
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  scfa::RRef_SDelayedSubVizInfo(&out, &(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

size_t scfa::RVectorType<moho::SDelayedSubVizInfo>::GetCount(
  void* const obj
) const
{
  if (!obj) {
    return 0u;
  }

  return (*static_cast<const DelayedSubVizVector*>(obj)).size();
}

void scfa::RVectorType<moho::SDelayedSubVizInfo>::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<DelayedSubVizVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  const moho::SDelayedSubVizInfo zeroFill{};
  storage->resize(static_cast<std::size_t>(count), zeroFill);
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_SDelayedSubVizInfoTypeInfo_b03a7d,
  moho::preregister_SDelayedSubVizInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_SDelayedSubVizInfoVectorType_b03a7d,
  moho::register_SDelayedSubVizInfoVectorType
)

SCFA_PREREGISTER_INIT(
  ConstructAndRegisterDelayedSubVizVectorType_b03a7d,
  ConstructAndRegisterDelayedSubVizVectorType
)
