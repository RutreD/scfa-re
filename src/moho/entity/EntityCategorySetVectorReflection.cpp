// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/EntityCategorySetVectorReflection.h"

#include <typeinfo>
#include <utility>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using EntityCategorySetVector = fa::vector<moho::EntityCategorySet>;
  using EntityCategorySetVectorType = scfa::RVectorType<moho::EntityCategorySet>;

  [[nodiscard]] EntityCategorySetVectorType* AcquireEntityCategorySetVectorType()
  {
    static EntityCategorySetVectorType sInstance;
    return &sInstance;
  }

  /**
   * Loads a `vector<EntityCategorySet>` payload and replaces destination storage.
   */
  void LoadEntityCategorySetVector(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const storage = static_cast<EntityCategorySetVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    EntityCategorySetVector loaded{};
    const std::size_t targetCount = static_cast<std::size_t>(count);
    if (targetCount > 0u) {
      // Pre-grow the destination so each slot exists as a constructed
      // EntityCategorySet before archive deserialization writes into it.
      // reserve() has already sized capacity to exactly targetCount, so the
      // resize takes _Insert_n's in-place branch and does not reallocate.
      loaded.reserve(targetCount);
      loaded.resize(targetCount, moho::EntityCategorySet{});
    }

    scfa::RType* const elementType = scfa::RTypeOf<moho::EntityCategorySet>();
    if (!elementType) {
      *storage = std::move(loaded);
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(elementType, &loaded[static_cast<std::size_t>(i)], owner);
    }

    *storage = std::move(loaded);
  }

  /**
   * Writes a `vector<EntityCategorySet>` payload element-by-element.
   */
  void SaveEntityCategorySetVector(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const storage = static_cast<const EntityCategorySetVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    scfa::RType* const elementType = scfa::RTypeOf<moho::EntityCategorySet>();
    if (!elementType) {
      return;
    }

    const unsigned int count = static_cast<unsigned int>(storage->size());
    archive->WriteUInt(count);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, &(*storage)[static_cast<std::size_t>(i)], owner);
    }
  }

  struct EntityCategorySetVectorReflectionBootstrap
  {
    EntityCategorySetVectorReflectionBootstrap()
    {
      (void)moho::register_EntityCategorySetVectorTypeStartup();
    }
  };

  EntityCategorySetVectorReflectionBootstrap gEntityCategorySetVectorReflectionBootstrap;
} // namespace

scfa::RVectorType<moho::EntityCategorySet>::~RVectorType() = default;

/**
 * Builds `vector<EntityCategorySet>` once and returns it.
 */
const char* scfa::RVectorType<moho::EntityCategorySet>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", scfa::RTypeOf<moho::EntityCategorySet>()->GetName());
  return sName.c_str();
}

fa::string scfa::RVectorType<moho::EntityCategorySet>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType<moho::EntityCategorySet>::IsIndexed() const
{
  return this;
}

void scfa::RVectorType<moho::EntityCategorySet>::Init()
{
  size_ = sizeof(fa::vector<moho::EntityCategorySet>);
  version_ = 1;
  serLoadFunc_ = &LoadEntityCategorySetVector;
  serSaveFunc_ = &SaveEntityCategorySetVector;
}

scfa::RRef scfa::RVectorType<moho::EntityCategorySet>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<EntityCategorySetVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(storage != nullptr && static_cast<std::size_t>(ind) < GetCount(obj));

  scfa::RRef out{};
  out.mType = scfa::RTypeOf<moho::EntityCategorySet>();
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= GetCount(obj)) {
    return out;
  }

  out.mObj = &(*storage)[static_cast<std::size_t>(ind)];
  return out;
}

size_t scfa::RVectorType<moho::EntityCategorySet>::GetCount(
  void* const obj
) const
{
  if (!obj) {
    return 0u;
  }

  return static_cast<const EntityCategorySetVector*>(obj)->size();
}

void scfa::RVectorType<moho::EntityCategorySet>::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<EntityCategorySetVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  const moho::EntityCategorySet zeroFill{};
  // resize's growth path is `fa::vector<EntityCategorySet>::insert`.
  storage->resize(static_cast<std::size_t>(count), zeroFill);
}

/**
 * Constructs and preregisters RTTI for `vector<EntityCategorySet>`.
 */
scfa::RType* moho::register_EntityCategorySetVectorType()
{
  EntityCategorySetVectorType* const type = AcquireEntityCategorySetVectorType();
  scfa::PreRegisterRType(typeid(fa::vector<moho::EntityCategorySet>), type);
  return type;
}

/**
 * Registers `vector<EntityCategorySet>` reflection.
 */
void moho::register_EntityCategorySetVectorTypeStartup()
{
  (void)register_EntityCategorySetVectorType();
}

namespace
{
} // namespace

/**
 * Per-T canonical-template-helper binding for the engine-instantiated
 * `fa::vector<EntityCategorySet>::push_back(const&)` fast/slow-path body (40-byte element stride).
 */
void moho::PushBackEntityCategorySetVector(
  fa::vector<moho::EntityCategorySet>& destination,
  const moho::EntityCategorySet& value
)
{
  // push_back's capacity-full path is the single-value insert lane, which
  // tail-calls `fa::vector<EntityCategorySet>::_Insert_n`.
  destination.push_back(value);
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_EntityCategorySetVectorType_0692e8,
  moho::register_EntityCategorySetVectorType
)
