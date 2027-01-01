// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/serialization/SSavedGameArmyInfoVectorReflection.h"

#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  [[nodiscard]] const scfa::RRef& NullOwnerRef()
  {
    static const scfa::RRef kNullOwner{nullptr, nullptr};
    return kNullOwner;
  }

  /**
   * Forward decls so the append grow-path can route through the
   * resize-with-fill helper below.
   */
  void ResizeSavedGameArmyInfoVectorWithFill(
    fa::vector<moho::SSavedGameArmyInfo>& storage,
    std::size_t newSize,
    const moho::SSavedGameArmyInfo& fillValue
  );

  /**
   * Appends one deserialized `SSavedGameArmyInfo` row to the destination vector, growing backing storage when needed.
   * When the active run still has headroom the append reuses the existing backing buffer.
   */
  void AppendSavedGameArmyInfo(
    fa::vector<moho::SSavedGameArmyInfo>& destination,
    const moho::SSavedGameArmyInfo& value
  )
  {
    if (destination.size() < destination.capacity()) {
      destination.push_back(value);
      return;
    }

    ResizeSavedGameArmyInfoVectorWithFill(destination, destination.size() + 1u, value);
  }

  /**
   * Reads vector count, deserializes each SSavedGameArmyInfo element, and
   * replaces the destination vector.
   */
  void LoadSavedGameArmyInfoVector(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef*
  )
  {
    auto* const storage = static_cast<fa::vector<moho::SSavedGameArmyInfo>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    fa::vector<moho::SSavedGameArmyInfo> loaded{};
    loaded.reserve(static_cast<std::size_t>(count));

    scfa::RType* const elementType = moho::SSavedGameArmyInfo::StaticGetClass();
    for (unsigned int i = 0; i < count; ++i) {
      moho::SSavedGameArmyInfo loadedItem{};
      archive->Read(elementType, &loadedItem, NullOwnerRef());
      AppendSavedGameArmyInfo(loaded, loadedItem);
    }

    *storage = std::move(loaded);
  }

  /**
   * Resizes the destination vector to `newSize`. The per-element fill lane it
   * used is `fa::vector<T>::uninit_fill_n` and is cited there.
   */
  void ResizeSavedGameArmyInfoVectorWithFill(
    fa::vector<moho::SSavedGameArmyInfo>& storage,
    const std::size_t newSize,
    const moho::SSavedGameArmyInfo& fillValue
  )
  {
    if (newSize > storage.size()) {
      storage.reserve(newSize);
    }

    storage.resize(newSize, fillValue);
  }

  /**
   * Writes vector count and serializes each SSavedGameArmyInfo element.
   */
  void SaveSavedGameArmyInfoVector(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const storage = static_cast<fa::vector<moho::SSavedGameArmyInfo>*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    const unsigned int count = static_cast<unsigned int>(storage->size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = moho::SSavedGameArmyInfo::StaticGetClass();
    const scfa::RRef owner = ownerRef ? *ownerRef : NullOwnerRef();
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, &(*storage)[static_cast<std::size_t>(i)], owner);
    }
  }

  /**
   * Builds one `scfa::RRef` payload for one `SSavedGameArmyInfo` lane and
   * writes the object/type pair to caller-provided output storage.
   */
  [[nodiscard]] scfa::RRef* BuildSavedGameArmyInfoRefLane(
    moho::SSavedGameArmyInfo* const value,
    scfa::RRef* const outRef
  )
  {
    scfa::RRef temp{};
    scfa::RRef_SSavedGameArmyInfo(&temp, value);
    outRef->mObj = temp.mObj;
    outRef->mType = temp.mType;
    return outRef;
  }

  scfa::RVectorType_SSavedGameArmyInfo gSavedGameArmyInfoVectorType;

  void EnsureSavedGameArmyInfoVectorRegistered()
  {
    static const bool kRegistered = []() {
      (void)scfa::preregister_SSavedGameArmyInfoVectorTypeStartup();
      return true;
    }();

    (void)kRegistered;
  }
} // namespace

/**
 * Constructs/preregisters RTTI metadata for
 * `fa::vector<moho::SSavedGameArmyInfo>`.
 */
scfa::RType* scfa::preregister_SSavedGameArmyInfoVectorTypeStartup()
{
  scfa::PreRegisterRType(typeid(fa::vector<moho::SSavedGameArmyInfo>), &gSavedGameArmyInfoVectorType);
  return &gSavedGameArmyInfoVectorType;
}

scfa::RType* scfa::ResolveSavedGameArmyInfoVectorType()
{
  EnsureSavedGameArmyInfoVectorRegistered();
  return scfa::LookupRType(typeid(fa::vector<moho::SSavedGameArmyInfo>));
}

scfa::RVectorType_SSavedGameArmyInfo::~RVectorType_SSavedGameArmyInfo() = default;

const char* scfa::RVectorType_SSavedGameArmyInfo::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", moho::SSavedGameArmyInfo::StaticGetClass()->GetName());
  return sName.c_str();
}

fa::string scfa::RVectorType_SSavedGameArmyInfo::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType_SSavedGameArmyInfo::IsIndexed() const
{
  return this;
}

void scfa::RVectorType_SSavedGameArmyInfo::Init()
{
  size_ = sizeof(fa::vector<moho::SSavedGameArmyInfo>);
  version_ = 1;
  serLoadFunc_ = &LoadSavedGameArmyInfoVector;
  serSaveFunc_ = &SaveSavedGameArmyInfoVector;
}

scfa::RRef scfa::RVectorType_SSavedGameArmyInfo::SubscriptIndex(
  void* obj,
  const int ind
) const
{
  auto* const storage = static_cast<fa::vector<moho::SSavedGameArmyInfo>*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(static_cast<std::size_t>(ind) < storage->size());

  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = moho::SSavedGameArmyInfo::StaticGetClass();
    return out;
  }

  scfa::RRef out{};
  (void)BuildSavedGameArmyInfoRefLane(&(*storage)[static_cast<std::size_t>(ind)], &out);
  return out;
}

size_t scfa::RVectorType_SSavedGameArmyInfo::GetCount(
  void* obj
) const
{
  auto* const storage = static_cast<fa::vector<moho::SSavedGameArmyInfo>*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType_SSavedGameArmyInfo::SetCount(
  void* obj,
  const int count
) const
{
  auto* const storage = static_cast<fa::vector<moho::SSavedGameArmyInfo>*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count));
}

scfa::RRef* scfa::RRef_SSavedGameArmyInfo(
  scfa::RRef* outRef,
  moho::SSavedGameArmyInfo* value
)
{
  if (!outRef) {
    return nullptr;
  }

  outRef->mObj = value;
  outRef->mType = moho::SSavedGameArmyInfo::StaticGetClass();
  return outRef;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_SSavedGameArmyInfoVectorTypeStartup_7c867d,
  scfa::preregister_SSavedGameArmyInfoVectorTypeStartup
)
