// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/resource/ResourceDepositVectorReflection.h"

#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/resource/CSimResources.h"
#include "moho/resource/ResourceDeposit.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using ResourceDepositVector = fa::vector<moho::ResourceDeposit>;

  [[nodiscard]] scfa::RVectorType_ResourceDeposit& AcquireResourceDepositVectorType()
  {
    static scfa::RVectorType_ResourceDeposit sInstance;
    return sInstance;
  }

  struct ResourceDepositVectorReflectionBootstrap
  {
    ResourceDepositVectorReflectionBootstrap()
    {
      (void)moho::register_VectorResourceDepositType();
    }
  };

  ResourceDepositVectorReflectionBootstrap gResourceDepositVectorReflectionBootstrap;
} // namespace

scfa::RVectorType_ResourceDeposit::~RVectorType_ResourceDeposit() = default;

/**
 * Builds and caches lexical reflection name `vector<element>` for
 * `fa::vector<moho::ResourceDeposit>`.
 */
const char* scfa::RVectorType_ResourceDeposit::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", scfa::RTypeOf<moho::ResourceDeposit>()->GetName());
  return sName.c_str();
}

/**
 * Returns base lexical text plus reflected vector size for one
 * `fa::vector<moho::ResourceDeposit>` instance.
 */
fa::string scfa::RVectorType_ResourceDeposit::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType_ResourceDeposit::IsIndexed() const
{
  return this;
}

/**
 * Sets vector metadata and installs reflected archive callbacks.
 */
void scfa::RVectorType_ResourceDeposit::Init()
{
  size_ = sizeof(ResourceDepositVector);
  version_ = 1;
  serLoadFunc_ = &RVectorType_ResourceDeposit::SerLoad;
  serSaveFunc_ = &RVectorType_ResourceDeposit::SerSave;
}

/**
 * Reads element count, deserializes each `ResourceDeposit`, and replaces
 * destination storage in one assignment.
 */
void scfa::RVectorType_ResourceDeposit::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  if (!archive || objectPtr == 0) {
    return;
  }

  auto* const storage = static_cast<ResourceDepositVector*>(objectPtr);
  unsigned int count = 0u;
  archive->ReadCount(&count);

  ResourceDepositVector loaded{};
  loaded.reserve(static_cast<std::size_t>(count));

  scfa::RType* const elementType = scfa::RTypeOf<moho::ResourceDeposit>();
  if (!elementType) {
    *storage = loaded;
    return;
  }

  for (unsigned int i = 0u; i < count; ++i) {
    moho::ResourceDeposit element{};
    scfa::RRef owner{};
    archive->Read(elementType, &element, owner);
    loaded.push_back(element);
  }

  *storage = loaded;
}

/**
 * Writes vector element count and serializes each `ResourceDeposit` payload
 * lane with reflected `WriteArchive::Write`.
 */
void scfa::RVectorType_ResourceDeposit::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  if (!archive) {
    return;
  }

  const auto* const storage = static_cast<const ResourceDepositVector*>(objectPtr);
  const unsigned int count = storage ? static_cast<unsigned int>(storage->size()) : 0u;
  archive->WriteUInt(count);

  if (!storage || count == 0u) {
    return;
  }

  scfa::RType* const elementType = scfa::RTypeOf<moho::ResourceDeposit>();
  if (!elementType) {
    return;
  }

  const scfa::RRef emptyOwner{};
  const scfa::RRef& effectiveOwner = ownerRef ? *ownerRef : emptyOwner;
  for (const moho::ResourceDeposit& element : *storage) {
    archive->Write(elementType, &element, effectiveOwner);
  }
}

scfa::RRef scfa::RVectorType_ResourceDeposit::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  scfa::RRef out{};
  out.mType = scfa::RTypeOf<moho::ResourceDeposit>();
  out.mObj = nullptr;

  auto* const storage = static_cast<ResourceDepositVector*>(obj);
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out = scfa::MakeRRef<moho::ResourceDeposit>(&(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

size_t scfa::RVectorType_ResourceDeposit::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const ResourceDepositVector*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType_ResourceDeposit::SetCount(
  void* const obj,
  const int count
) const
{
  if (!obj || count < 0) {
    return;
  }

  auto* const storage = static_cast<ResourceDepositVector*>(obj);
  storage->resize(static_cast<std::size_t>(count));
}

/**
 * Constructs/preregisters RTTI metadata for
 * `fa::vector<moho::ResourceDeposit>`.
 */
scfa::RType* moho::preregister_VectorResourceDepositType()
{
  auto* const typeInfo = &AcquireResourceDepositVectorType();
  scfa::PreRegisterRType(typeid(ResourceDepositVector), typeInfo);
  return typeInfo;
}

void moho::register_VectorResourceDepositType()
{
  (void)preregister_VectorResourceDepositType();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_VectorResourceDepositType_c50930,
  moho::preregister_VectorResourceDepositType
)
SCFA_PREREGISTER_INIT(
  register_VectorResourceDepositType_c50930,
  moho::register_VectorResourceDepositType
)
