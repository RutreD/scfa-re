// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/serialization/SBlackListInfoVectorReflection.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using SBlackListInfoVectorType = scfa::RVectorType<moho::SBlackListInfo>;

  [[nodiscard]] SBlackListInfoVectorType* AcquireSBlackListInfoVectorType()
  {
    static SBlackListInfoVectorType sInstance;
    return &sInstance;
  }

  /**
   * `vector<SBlackListInfo>`'s load callback.
   */
  void LoadSBlackListInfoVector(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    int,
    scfa::RRef*
  )
  {
    auto& storage = *static_cast<fa::vector<moho::SBlackListInfo>*>(objectPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);

    fa::vector<moho::SBlackListInfo> loaded;
    loaded.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
      moho::SBlackListInfo element;
      archive->Read(scfa::RTypeOf<moho::SBlackListInfo>(), &element, scfa::RRef{});
      loaded.push_back(element);
    }

    storage.swap(loaded);
  }

  /**
   * `vector<SBlackListInfo>`'s save callback: the count, then each element through the reflected `SBlackListInfo` type
   * with the caller's owner. Nothing is null-tested.
   */
  void SaveSBlackListInfoVector(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    int,
    scfa::RRef* const ownerRef
  )
  {
    const auto& storage = *static_cast<const fa::vector<moho::SBlackListInfo>*>(objectPtr);
    const unsigned int count = static_cast<unsigned int>(storage.size());
    archive->WriteUInt(count);
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(scfa::RTypeOf<moho::SBlackListInfo>(), &storage[i], *ownerRef);
    }
  }

  struct SBlackListInfoVectorReflectionBootstrap
  {
    SBlackListInfoVectorReflectionBootstrap()
    {
      moho::register_SBlackListInfoVectorType();
    }
  };

  SBlackListInfoVectorReflectionBootstrap gSBlackListInfoVectorReflectionBootstrap;
} // namespace

namespace moho
{
  scfa::RType* SBlackListInfo::sType = nullptr;

  scfa::RType* SBlackListInfo::StaticGetClass()
  {
    return scfa::RTypeOf<moho::SBlackListInfo>();
  }
} // namespace moho

scfa::RRef* scfa::RRef_SBlackListInfo(
  scfa::RRef* const outRef,
  moho::SBlackListInfo* const value
)
{
  if (!outRef) {
    return nullptr;
  }

  outRef->mObj = value;
  outRef->mType = scfa::RTypeOf<moho::SBlackListInfo>();
  return outRef;
}

scfa::RVectorType<moho::SBlackListInfo>::~RVectorType() = default;

/**
 * Builds `vector<SBlackListInfo>` once and returns it.
 */
const char* scfa::RVectorType<moho::SBlackListInfo>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", scfa::RTypeOf<moho::SBlackListInfo>()->GetName());
  return sName.c_str();
}

fa::string scfa::RVectorType<moho::SBlackListInfo>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType<moho::SBlackListInfo>::IsIndexed() const
{
  return this;
}

void scfa::RVectorType<moho::SBlackListInfo>::Init()
{
  size_ = sizeof(fa::vector<moho::SBlackListInfo>);
  version_ = 1;
  serLoadFunc_ = &LoadSBlackListInfoVector;
  serSaveFunc_ = &SaveSBlackListInfoVector;
}

scfa::RRef scfa::RVectorType<moho::SBlackListInfo>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<fa::vector<moho::SBlackListInfo>*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(storage != nullptr && static_cast<std::size_t>(ind) < storage->size());

  scfa::RRef out{};
  scfa::RRef_SBlackListInfo(&out, nullptr);
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  scfa::RRef_SBlackListInfo(&out, &(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

size_t scfa::RVectorType<moho::SBlackListInfo>::GetCount(
  void* const obj
) const
{
  if (!obj) {
    return 0u;
  }

  return static_cast<const fa::vector<moho::SBlackListInfo>*>(obj)->size();
}

/**
 * `resize(count, SBlackListInfo())`, the default entry built on the stack as
 * the by-value fill argument. Nothing is null-tested.
 */
void scfa::RVectorType<moho::SBlackListInfo>::SetCount(
  void* const obj,
  const int count
) const
{
  static_cast<fa::vector<moho::SBlackListInfo>*>(obj)->resize(static_cast<std::size_t>(count), moho::SBlackListInfo());
}

/**
 * Constructs/preregisters RTTI for `vector<SBlackListInfo>`.
 */
scfa::RType* moho::register_SBlackListInfoVectorType_00()
{
  SBlackListInfoVectorType* const type = AcquireSBlackListInfoVectorType();
  scfa::PreRegisterRType(typeid(fa::vector<moho::SBlackListInfo>), type);
  return type;
}

/**
 * Registers `vector<SBlackListInfo>` reflection.
 */
void moho::register_SBlackListInfoVectorType()
{
  (void)register_SBlackListInfoVectorType_00();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SBlackListInfoVectorType_00_ca9d53,
  moho::register_SBlackListInfoVectorType_00
)
