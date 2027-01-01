// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/HPathCellVectorReflection.h"

#include <cstdlib>
#include <new>
#include <typeinfo>
#include <utility>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using HPathCellVector = fa::vector<moho::HPathCell>;
  using HPathCellVectorType = scfa::RVectorType<moho::HPathCell>;

  /**
   * Owns the startup reflection descriptor, constructed on the registrar's
   * first call.
   */
  [[nodiscard]] HPathCellVectorType* AcquireHPathCellVectorType()
  {
    static HPathCellVectorType sInstance;
    return &sInstance;
  }

  /**
   * Reads the element count, then reads that many `moho::HPathCell` values (each via `ReadArchive::Read` with an empty
   * owner reference) into a fresh temporary vector and moves it into the destination `vector<HPathCell>`.
   */
  void LoadHPathCellVector(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef*
  )
  {
    auto* const storage = static_cast<HPathCellVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    HPathCellVector loaded{};
    loaded.reserve(static_cast<std::size_t>(count));

    scfa::RType* const elementType = scfa::RTypeOf<moho::HPathCell>();
    const scfa::RRef emptyOwner{};
    for (unsigned int i = 0; i < count; ++i) {
      moho::HPathCell element{};
      archive->Read(elementType, &element, emptyOwner);
      loaded.push_back(element);
    }

    *storage = std::move(loaded);
  }

  /**
   * Writes the element count, then writes each `moho::HPathCell` value in place (via `WriteArchive::Write`, forwarding
   * the caller's owner reference). Bound as `serSaveFunc_`.
   */
  void SaveHPathCellVector(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const storage = static_cast<const HPathCellVector*>(objectPtr);
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(storage != nullptr);
    if (!archive || !storage) {
      return;
    }

    const unsigned int count = static_cast<unsigned int>(storage->size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = scfa::RTypeOf<moho::HPathCell>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, &(*storage)[static_cast<std::size_t>(i)], owner);
    }
  }

  struct HPathCellVectorReflectionBootstrap
  {
    HPathCellVectorReflectionBootstrap()
    {
      moho::register_HPathCellVectorType();
    }
  };

  HPathCellVectorReflectionBootstrap gHPathCellVectorReflectionBootstrap;
} // namespace

namespace moho
{
  scfa::RType* HPathCell::sType = nullptr;
} // namespace moho

/**
 * Builds `"vector<HPathCell>"` once from the element type name and returns it.
 */
const char* scfa::RVectorType<moho::HPathCell>::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("vector<%s>", scfa::RTypeOf<moho::HPathCell>()->GetName());
  return sName.c_str();
}

/**
 * Renders `"<base RType lexical>, size=<count>"`.
 */
fa::string scfa::RVectorType<moho::HPathCell>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

/**
 * Returns the `RIndexed` subobject, or null for a null `this`. A vector is
 * indexed but not a pointer, so only slot 6 is overridden.
 */
const scfa::RIndexed* scfa::RVectorType<moho::HPathCell>::IsIndexed() const
{
  return this;
}

/**
 * Records the container byte-size (0x10 = `sizeof(fa::vector<HPathCell>)`),
 * version 1, and installs the element (de)serialize callbacks.
 */
void scfa::RVectorType<moho::HPathCell>::Init()
{
  size_ = sizeof(fa::vector<moho::HPathCell>);
  version_ = 1;
  serLoadFunc_ = &LoadHPathCellVector;
  serSaveFunc_ = &SaveHPathCellVector;
}

/**
 * Wraps `&vec[ind]` (a `moho::HPathCell*` slot inside the vector storage) as one
 * `scfa::RRef_HPathCell` reference.
 */
scfa::RRef scfa::RVectorType<moho::HPathCell>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<HPathCellVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);

  scfa::RRef out{};
  out = scfa::MakeRRef<moho::HPathCell>(nullptr);
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out = scfa::MakeRRef<moho::HPathCell>(&(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

/**
 * Returns the element count (`(_Mylast - _Myfirst) / 4`), or 0 when unallocated.
 */
size_t scfa::RVectorType<moho::HPathCell>::GetCount(
  void* const obj
) const
{
  if (!obj) {
    return 0u;
  }

  return static_cast<const HPathCellVector*>(obj)->size();
}

/**
 * Resizes the underlying `vector<HPathCell>` storage to `count`, zero-filling
 * any growth.
 */
void scfa::RVectorType<moho::HPathCell>::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<HPathCellVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (!storage || count < 0) {
    return;
  }

  const moho::HPathCell zeroFill{};
  storage->resize(static_cast<std::size_t>(count), zeroFill);
}

/**
 * Constructs (base `scfa::RType` ctor + specialization vtable install, produced here by the descriptor's construction)
 * and preregisters the startup-owned `std::vector<moho::HPathCell>` reflection descriptor.
 */
scfa::RType* moho::register_HPathCellVectorType_00()
{
  HPathCellVectorType* const type = AcquireHPathCellVectorType();
  scfa::PreRegisterRType(typeid(fa::vector<moho::HPathCell>), type);
  return type;
}

/**
 * Registers `vector<HPathCell>` reflection.
 */
void moho::register_HPathCellVectorType()
{
  (void)register_HPathCellVectorType_00();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_HPathCellVectorType_00_63aed0,
  moho::register_HPathCellVectorType_00
)
