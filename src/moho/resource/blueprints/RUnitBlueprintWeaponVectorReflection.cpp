// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/resource/blueprints/RUnitBlueprintWeaponVectorReflection.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using WeaponVector = fa::vector<moho::RUnitBlueprintWeapon>;

  /**
   * Per-T canonical-template-helper binding for the engine-instantiated
   * `fa::vector<RUnitBlueprintWeapon>::push_back(const&)` fast/slow-path body (388-byte element stride:.
   */
  void PushBackRUnitBlueprintWeaponVector(
    WeaponVector& destination,
    const moho::RUnitBlueprintWeapon& value
  )
  {
    destination.push_back(value);
  }

  [[nodiscard]] scfa::RVectorType_RUnitBlueprintWeapon& AcquireRUnitBlueprintWeaponVectorType()
  {
    static scfa::RVectorType_RUnitBlueprintWeapon sInstance;
    return sInstance;
  }

  struct RUnitBlueprintWeaponVectorReflectionBootstrap
  {
    RUnitBlueprintWeaponVectorReflectionBootstrap()
    {
      (void)moho::register_VectorRUnitBlueprintWeaponType();
    }
  };

  RUnitBlueprintWeaponVectorReflectionBootstrap gRUnitBlueprintWeaponVectorReflectionBootstrap;

  /**
   * Ensures one `vector<RUnitBlueprintWeapon>` has capacity for `count`
   * elements before deserialization fills it.
   */
  void EnsureWeaponVectorCapacity(
    WeaponVector& storage,
    const std::size_t count
  )
  {
    if (count <= storage.capacity()) {
      return;
    }

    storage.reserve(count);
  }

  /**
   * Destroys one contiguous half-open range `[first,last)` of
   * `RUnitBlueprintWeapon` elements.
   */
  void DestroyUnitBlueprintWeaponRange(
    moho::RUnitBlueprintWeapon* const first,
    moho::RUnitBlueprintWeapon* const last
  )
  {
    for (moho::RUnitBlueprintWeapon* cursor = first; cursor != last; ++cursor) {
      cursor->~RUnitBlueprintWeapon();
    }
  }

  /**
   * Destroys one half-open tail range in `vector<RUnitBlueprintWeapon>`,
   * updates the runtime `end` lane, and returns the erased begin iterator.
   */
  [[nodiscard]] moho::RUnitBlueprintWeapon** DestroyUnitBlueprintWeaponTailAndReturnIterator(
    WeaponVector& storage,
    moho::RUnitBlueprintWeapon** const outIterator,
    moho::RUnitBlueprintWeapon* const eraseBegin,
    moho::RUnitBlueprintWeapon* const eraseEnd
  )
  {
    if (eraseBegin != eraseEnd) {
      // Destroy the tail window, then rebase mLast -- erase(first, last).
      DestroyUnitBlueprintWeaponRange(eraseBegin, eraseEnd);
      (void)storage.erase(eraseBegin, eraseEnd);
    }

    if (outIterator) {
      *outIterator = eraseBegin;
    }
    return outIterator;
  }

  /**
   * Engine-instantiated body of `fa::vector<RUnitBlueprintWeapon>::_Insert_n` (insert N default-constructed elements at
   * `insertAt`). - Default-constructs one `RUnitBlueprintWeapon` template value on the stack.
   */
  void InsertDefaultRUnitBlueprintWeapons(
    WeaponVector& storage,
    moho::RUnitBlueprintWeapon* const insertAt,
    const std::size_t count
  )
  {
    if (count == 0u) {
      return;
    }

    // That is what insert(pos, count, value) does, and the slow path was
    // already calling it.
    const moho::RUnitBlueprintWeapon temp{};
    (void)storage.insert(insertAt, count, temp);
  }

  /**
   * Adjusts one `vector<RUnitBlueprintWeapon>` length to `requestedCount`.
   */
  [[nodiscard]] std::size_t ResizeUnitBlueprintWeaponVectorWithFill(
    WeaponVector& storage,
    const std::size_t requestedCount,
    [[maybe_unused]] const moho::RUnitBlueprintWeapon& fillValue
  )
  {
    const std::size_t currentCount = storage.size();
    if (currentCount < requestedCount) {
      InsertDefaultRUnitBlueprintWeapons(storage, storage.end(), requestedCount - currentCount);
      return requestedCount;
    }

    if (requestedCount < currentCount) {
      if (!storage.empty()) {
        moho::RUnitBlueprintWeapon* const eraseBegin = storage.begin() + requestedCount;
        moho::RUnitBlueprintWeapon* outIterator = nullptr;
        (void)DestroyUnitBlueprintWeaponTailAndReturnIterator(storage, &outIterator, eraseBegin, storage.end());
      }
    }

    return requestedCount;
  }

} // namespace

scfa::RVectorType_RUnitBlueprintWeapon::~RVectorType_RUnitBlueprintWeapon() = default;

/**
 * Builds and caches lexical reflection name `vector<element>` for
 * `fa::vector<moho::RUnitBlueprintWeapon>`.
 */
const char* scfa::RVectorType_RUnitBlueprintWeapon::GetName() const
{
  static const fa::string sName =
    scfa::STR_Printf("vector<%s>", scfa::RTypeOf<moho::RUnitBlueprintWeapon>()->GetName());
  return sName.c_str();
}

/**
 * Returns base lexical text plus reflected vector size for one
 * `fa::vector<moho::RUnitBlueprintWeapon>` instance.
 */
fa::string scfa::RVectorType_RUnitBlueprintWeapon::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType_RUnitBlueprintWeapon::IsIndexed() const
{
  return this;
}

/**
 * Sets vector metadata and installs reflected archive callbacks.
 */
void scfa::RVectorType_RUnitBlueprintWeapon::Init()
{
  size_ = sizeof(WeaponVector);
  version_ = 1;
  serLoadFunc_ = &RVectorType_RUnitBlueprintWeapon::SerLoad;
  serSaveFunc_ = &RVectorType_RUnitBlueprintWeapon::SerSave;
}

/**
 * Reads element count, deserializes each `RUnitBlueprintWeapon`, and replaces
 * destination storage with the loaded sequence.
 */
void scfa::RVectorType_RUnitBlueprintWeapon::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  if (!archive || objectPtr == 0) {
    return;
  }

  auto* const storage = static_cast<WeaponVector*>(objectPtr);
  unsigned int count = 0u;
  archive->ReadCount(&count);

  WeaponVector loaded{};
  EnsureWeaponVectorCapacity(loaded, static_cast<std::size_t>(count));

  scfa::RType* const elementType = scfa::RTypeOf<moho::RUnitBlueprintWeapon>();
  if (!elementType) {
    *storage = loaded;
    return;
  }

  for (unsigned int i = 0u; i < count; ++i) {
    moho::RUnitBlueprintWeapon element{};
    scfa::RRef owner{};
    archive->Read(elementType, &element, owner);
    PushBackRUnitBlueprintWeaponVector(loaded, element);
  }

  *storage = loaded;
}

/**
 * Writes vector element count and serializes each
 * `RUnitBlueprintWeapon` payload lane with reflected write callbacks.
 */
void scfa::RVectorType_RUnitBlueprintWeapon::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  if (!archive) {
    return;
  }

  const auto* const storage = static_cast<const WeaponVector*>(objectPtr);
  const unsigned int count = storage ? static_cast<unsigned int>(storage->size()) : 0u;
  archive->WriteUInt(count);

  if (!storage || count == 0u) {
    return;
  }

  scfa::RType* const elementType = scfa::RTypeOf<moho::RUnitBlueprintWeapon>();
  if (!elementType) {
    return;
  }

  const scfa::RRef emptyOwner{};
  const scfa::RRef& effectiveOwner = ownerRef ? *ownerRef : emptyOwner;
  for (const moho::RUnitBlueprintWeapon& element : *storage) {
    archive->Write(elementType, &element, effectiveOwner);
  }
}

scfa::RRef scfa::RVectorType_RUnitBlueprintWeapon::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  scfa::RRef out{};
  out.mType = scfa::RTypeOf<moho::RUnitBlueprintWeapon>();
  out.mObj = nullptr;

  auto* const storage = static_cast<WeaponVector*>(obj);
  if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  out = scfa::MakeRRef<moho::RUnitBlueprintWeapon>(&(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

size_t scfa::RVectorType_RUnitBlueprintWeapon::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const WeaponVector*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType_RUnitBlueprintWeapon::SetCount(
  void* const obj,
  const int count
) const
{
  if (!obj || count < 0) {
    return;
  }

  auto* const storage = static_cast<WeaponVector*>(obj);
  const moho::RUnitBlueprintWeapon fillValue{};
  (void)ResizeUnitBlueprintWeaponVectorWithFill(*storage, static_cast<std::size_t>(count), fillValue);
}

scfa::RType* moho::preregister_VectorRUnitBlueprintWeaponType()
{
  auto* const typeInfo = &AcquireRUnitBlueprintWeaponVectorType();
  scfa::PreRegisterRType(typeid(WeaponVector), typeInfo);
  return typeInfo;
}

/**
 * Startup lane that preregisters `vector<RUnitBlueprintWeapon>` reflection
 * metadata and installs teardown callback.
 */
void moho::register_VectorRUnitBlueprintWeaponType()
{
  (void)preregister_VectorRUnitBlueprintWeaponType();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_VectorRUnitBlueprintWeaponType_8f3a7d,
  moho::preregister_VectorRUnitBlueprintWeaponType
)
SCFA_PREREGISTER_INIT(
  register_VectorRUnitBlueprintWeaponType_8f3a7d,
  moho::register_VectorRUnitBlueprintWeaponType
)
