// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/containers/FastVectorEntIdReflection.h"

#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "moho/command/SSTITarget.h"

namespace
{
  constexpr auto kInvalidEntId = static_cast<moho::EntId>(0xF0000000u);

  /**
   * Its serializer is bound to EntIdValue's RTTI key.
   */
  [[nodiscard]] scfa::RType* CachedEntIdType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::RTypeOf<moho::EntIdValue>();
    }

    return cached;
  }

  /**
   * Reads serialized lane count for one reflected `fastvector<moho::EntId>`, resizes storage with invalid-id sentinel
   * fill (`0xF0000000`), then deserializes each lane through `ReadArchive::Read`.
   */
  void LoadFastVectorEntId(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const storage = objectPtr;
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    scfa::RType* const entIdType = CachedEntIdType();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    // As its own type: `SimBlockLane` keeps an account of `unsigned int` storage, and this one never tells it when it
    // goes.
    auto& elements = *static_cast<scfa::core::FastVectorInline<moho::EntId>*>(storage);
    elements.resize(count, kInvalidEntId);
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(entIdType, elements.Data() + (i), owner);
    }
  }

  /**
   * Writes one reflected `fastvector<moho::EntId>` payload as archive count
   * plus per-lane reflected `EntId` serialization.
   */
  void SaveFastVectorEntId(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const storage = objectPtr;
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    const auto& elements = *static_cast<const scfa::core::FastVectorInline<moho::EntId>*>(storage);
    const unsigned int count = elements.Data() ? static_cast<unsigned int>(elements.Size()) : 0u;
    archive->WriteUInt(count);

    scfa::RType* const entIdType = CachedEntIdType();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(entIdType, elements.Data() + (i), owner);
    }
  }

  [[nodiscard]] scfa::RFastVectorType<moho::EntId>* AcquireFastVectorEntIdType()
  {
    static scfa::RFastVectorType<moho::EntId> sInstance;
    return &sInstance;
  }

  struct FastVectorEntIdReflectionBootstrap
  {
    FastVectorEntIdReflectionBootstrap()
    {
      scfa::register_RFastVectorType_EntId();
    }
  };

  [[maybe_unused]] FastVectorEntIdReflectionBootstrap gFastVectorEntIdReflectionBootstrap;
} // namespace

/**
 * Constructs the `fastvector<moho::EntId>` reflection descriptor.
 */
void scfa::register_RFastVectorType_EntId()
{
  (void)AcquireFastVectorEntIdType();
}

scfa::RFastVectorType<moho::EntId>::RFastVectorType()
  : scfa::RType()
  , scfa::RIndexed()
{
  scfa::PreRegisterRType(typeid(scfa::fastvector<moho::EntId>), this);
}

scfa::RFastVectorType<moho::EntId>::~RFastVectorType() = default;

/**
 * Builds `fastvector<EntId>` once and returns it.
 */
const char* scfa::RFastVectorType<moho::EntId>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("fastvector<%s>", CachedEntIdType()->GetName());
  return sName.c_str();
}

fa::string scfa::RFastVectorType<moho::EntId>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RFastVectorType<moho::EntId>::IsIndexed() const
{
  return this;
}

void scfa::RFastVectorType<moho::EntId>::Init()
{
  size_ = sizeof(scfa::core::FastVectorInline<moho::EntId>);
  version_ = 1;
  serLoadFunc_ = &LoadFastVectorEntId;
  serSaveFunc_ = &SaveFastVectorEntId;
}

/**
 * Builds one reflected element reference for `fastvector<moho::EntId>[ind]`.
 */
scfa::RRef scfa::RFastVectorType<moho::EntId>::SubscriptIndex(
  void* obj,
  const int ind
) const
{
  auto& elements = *static_cast<scfa::core::FastVectorInline<moho::EntId>*>(obj);
  scfa::RRef out{};
  out = scfa::MakeRRef<std::int32_t>(elements.Data() + static_cast<std::size_t>(ind));
  return out;
}

size_t scfa::RFastVectorType<moho::EntId>::GetCount(
  void* obj
) const
{
  const auto& elements = *static_cast<const scfa::core::FastVectorInline<moho::EntId>*>(obj);
  return elements.Size();
}

void scfa::RFastVectorType<moho::EntId>::SetCount(
  void* obj,
  const int count
) const
{
  auto& elements = *static_cast<scfa::core::FastVectorInline<moho::EntId>*>(obj);
  elements.resize(static_cast<std::size_t>(count), kInvalidEntId);
}
