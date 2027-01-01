// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/SPointVector.h"

#include <cstdlib>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{
  using SPointVectorVector = fa::vector<moho::SPointVector>;
  using SPointVectorVectorType = scfa::RVectorType<moho::SPointVector>;

  [[nodiscard]] SPointVectorTypeInfo& AcquireSPointVectorTypeInfo()
  {
    static SPointVectorTypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] SPointVectorVectorType& AcquireSPointVectorVectorType()
  {
    static SPointVectorVectorType sInstance;
    return sInstance;
  }

  template <typename TSerializer>
  [[nodiscard]] scfa::SerHelperBase* SerializerSelfNode(
    TSerializer& serializer
  ) noexcept
  {
    return static_cast<scfa::SerHelperBase*>(&serializer.mHelperNext);
  }

  template <typename TSerializer>
  void InitializeSerializerNode(
    TSerializer& serializer
  ) noexcept
  {
    scfa::SerHelperBase* const self = SerializerSelfNode(serializer);
    serializer.mHelperNext = self;
    serializer.mHelperPrev = self;
  }

  template <typename TSerializer>
  [[nodiscard]] scfa::SerHelperBase* UnlinkSerializerNode(
    TSerializer& serializer
  ) noexcept
  {
    if (serializer.mHelperNext != nullptr && serializer.mHelperPrev != nullptr) {
      serializer.mHelperNext->mPrev = serializer.mHelperPrev;
      serializer.mHelperPrev->mNext = serializer.mHelperNext;
    }

    scfa::SerHelperBase* const self = SerializerSelfNode(serializer);
    serializer.mHelperPrev = self;
    serializer.mHelperNext = self;
    return self;
  }

  [[nodiscard]] moho::SPointVector ZeroSPointVector() noexcept
  {
    const moho::math::Vector3f zero = moho::math::Vector3f::Zero();
    return moho::SPointVector{zero, zero};
  }
} // namespace

scfa::RType* moho::SPointVector::sType = nullptr;

/**
 * Preregisters the `SPointVector` RTTI descriptor during startup.
 */
SPointVectorTypeInfo::SPointVectorTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(SPointVector), this);
}

/**
 * Releases the `SPointVector` reflection descriptor lanes.
 */
SPointVectorTypeInfo::~SPointVectorTypeInfo() = default;

/**
 * Returns the reflected type label for `SPointVector`.
 */
const char* SPointVectorTypeInfo::GetName() const
{
  return "SPointVector";
}

/**
 * Sets reflected width and finalizes the `SPointVector` type metadata.
 */
void SPointVectorTypeInfo::Init()
{
  size_ = sizeof(SPointVector);
  scfa::RType::Init();
  Finish();
}

/**
 * Reads both `Vector3<float>` lanes for `SPointVector` from the archive.
 */
void SPointVector::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  const scfa::RRef ownerRef{};

  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  SCFA_ASSERT(vectorType != nullptr);
  archive->Read(vectorType, &point, ownerRef);

  archive->Read(vectorType, &vector, ownerRef);
}

/**
 * Writes both `Vector3<float>` lanes for `SPointVector` into the archive.
 */
void SPointVector::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  const scfa::RRef ownerRef{};

  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  SCFA_ASSERT(vectorType != nullptr);
  archive->Write(vectorType, &point, ownerRef);

  archive->Write(vectorType, &vector, ownerRef);
}

/**
 * Builds the reflected type label `vector<SPointVector>` once and returns it.
 */
const char* scfa::RVectorType<moho::SPointVector>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", scfa::RTypeOf<SPointVector>()->GetName());
  return sName.c_str();
}

/**
 * Returns one base lexical string plus `size=<count>` for reflected
 * `vector<SPointVector>` payloads.
 */
fa::string scfa::RVectorType<moho::SPointVector>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

/**
 * Exposes the `RIndexed` subobject for `vector<SPointVector>`.
 */
const scfa::RIndexed* scfa::RVectorType<moho::SPointVector>::IsIndexed() const
{
  return this;
}

/**
 * Initializes reflected size/version lanes and vector serializer callbacks.
 */
void scfa::RVectorType<moho::SPointVector>::Init()
{
  size_ = sizeof(SPointVectorVector);
  version_ = 1;
  serLoadFunc_ = &scfa::RVectorType<moho::SPointVector>::SerLoad;
  serSaveFunc_ = &scfa::RVectorType<moho::SPointVector>::SerSave;
}

/**
 * Loads one `vector<SPointVector>` payload from archive and replaces
 * destination storage in one assignment.
 */
void scfa::RVectorType<moho::SPointVector>::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  auto* const storage = static_cast<SPointVectorVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  unsigned int count = 0;
  archive->ReadCount(&count);

  SPointVectorVector loaded{};
  loaded.reserve(static_cast<std::size_t>(count));

  scfa::RType* const elementType = scfa::RTypeOf<SPointVector>();
  const scfa::RRef ownerRef{};
  for (unsigned int i = 0; i < count; ++i) {
    moho::SPointVector value = ZeroSPointVector();
    if (elementType) {
      archive->Read(elementType, &value, ownerRef);
    } else {
      value.MemberDeserialize(archive);
    }
    loaded.push_back(value);
  }

  *storage = loaded;
}

/**
 * Saves one `vector<SPointVector>` payload to archive element-by-element.
 */
void scfa::RVectorType<moho::SPointVector>::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  const auto* const storage = static_cast<const SPointVectorVector*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(storage != nullptr);
  if (!archive || !storage) {
    return;
  }

  const unsigned int count = static_cast<unsigned int>(storage->size());
  archive->WriteUInt(count);
  if (count == 0u) {
    return;
  }

  scfa::RType* const elementType = scfa::RTypeOf<SPointVector>();
  const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
  for (unsigned int i = 0; i < count; ++i) {
    const moho::SPointVector& value = (*storage)[static_cast<std::size_t>(i)];
    if (elementType) {
      archive->Write(elementType, &value, owner);
    } else {
      value.MemberSerialize(archive);
    }
  }
}

/**
 * Builds one reflected element reference at index `ind`.
 */
scfa::RRef scfa::RVectorType<moho::SPointVector>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  scfa::RRef out{};
  out = scfa::MakeRRef<moho::SPointVector>(nullptr);

  auto* const storage = static_cast<SPointVectorVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(storage != nullptr && static_cast<std::size_t>(ind) < storage->size());
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out = scfa::MakeRRef<moho::SPointVector>(&(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

/**
 * Returns element count for one reflected `vector<SPointVector>` payload.
 */
size_t scfa::RVectorType<moho::SPointVector>::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const SPointVectorVector*>(obj);
  return storage ? storage->size() : 0u;
}

/**
 * Resizes one reflected `vector<SPointVector>` payload using zero
 * `SPointVector` fill on growth lanes.
 */
void scfa::RVectorType<moho::SPointVector>::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<SPointVectorVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count), ZeroSPointVector());
}

/**
 * Constructs the startup-owned `SPointVectorTypeInfo` descriptor.
 */
void moho::register_SPointVectorTypeInfo()
{
  (void)AcquireSPointVectorTypeInfo();
}

/**
 * Constructs/preregisters RTTI for `fa::vector<moho::SPointVector>`.
 */
scfa::RType* moho::register_SPointVectorVectorType()
{
  auto* const type = &AcquireSPointVectorVectorType();
  scfa::PreRegisterRType(typeid(fa::vector<moho::SPointVector>), type);
  return type;
}

/**
 * Registers `vector<SPointVector>` reflection.
 */
void moho::register_SPointVectorVectorTypeStartup()
{
  (void)register_SPointVectorVectorType();
}

namespace
{
  /**
   * `SPointVectorSerializer` is now a genuine namespace-scope global
   * (declared above), so its constructor already runs unconditionally at
   * static-init time; this bootstrap no longer needs to force it.
   */
  struct SPointVectorTypeInfoBootstrap
  {
    SPointVectorTypeInfoBootstrap()
    {
      (void)moho::register_SPointVectorTypeInfo();
    }
  };

  struct SPointVectorVectorTypeBootstrap
  {
    SPointVectorVectorTypeBootstrap()
    {
      moho::register_SPointVectorVectorTypeStartup();
    }
  };

  [[maybe_unused]] SPointVectorTypeInfoBootstrap gSPointVectorTypeInfoBootstrap;
  [[maybe_unused]] SPointVectorVectorTypeBootstrap gSPointVectorVectorTypeBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SPointVectorTypeInfo_169786,
  moho::register_SPointVectorTypeInfo
)

SCFA_PREREGISTER_INIT(
  register_SPointVectorVectorType_169786,
  moho::register_SPointVectorVectorType
)

namespace moho
{
  struct SPointVectorSerializer : scfa::SerSaveLoadHelper<SPointVector>
  {};
} // namespace moho

namespace
{
  moho::SPointVectorSerializer gSPointVectorSerializer;
} // namespace
