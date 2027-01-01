// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/EntityCategoryTypeInfo.h"

#include <new>
#include <typeinfo>

#include "scfa/core/reflection/BadRefCast.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  /**
   * Completes startup preregistration for `EntityCategoryTypeInfo` by
   * publishing RTTI for `EntityCategory`.
   */
  void preregister_EntityCategoryTypeInfoCtorLane(
    scfa::RType* const typeInfo
  )
  {
    // Register under the type category sets actually are. `EntityCategory` is
    // a holder for static helpers - Add/Sub/Mul/SerLoad/SerSave - and nothing
    // is ever an instance of it, so claiming that typeid left every
    // LookupRType(typeid(EntityCategorySet)) to find a type with no
    // reference-lifecycle callbacks on it.
    scfa::PreRegisterRType(typeid(moho::EntityCategorySet), typeInfo);
  }

  [[nodiscard]] moho::EntityCategorySet* TryUpcastEntityCategoryOrThrow(
    const scfa::RRef& sourceRef
  )
  {
    scfa::RType* const entityCategoryType = scfa::RTypeOf<moho::EntityCategorySet>();
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, entityCategoryType);
    auto* const categorySet = static_cast<moho::EntityCategorySet*>(upcast.mObj);
    if (!categorySet) {
      const char* const sourceName = sourceRef.mType ? sourceRef.mType->GetName() : "null";
      const char* const targetName = entityCategoryType->GetName();
      throw scfa::BadRefCast(nullptr, sourceName, targetName);
    }

    return categorySet;
  }

  [[nodiscard]] scfa::RRef MakeEntityCategoryRef(
    moho::EntityCategorySet* const categorySet
  )
  {
    scfa::RRef out{};
    out = scfa::MakeRRef<moho::EntityCategorySet>(categorySet);
    return out;
  }

  /**
   * Installs the primary reference-lifecycle callbacks for
   * `EntityCategoryTypeInfo` (`NewRef`, `CtrRef`, `Delete`, `Destruct`).
   */
  [[nodiscard]] EntityCategoryTypeInfo* ConfigureEntityCategoryTypeRefCallbacksPrimary(
    EntityCategoryTypeInfo* const typeInfo
  ) noexcept
  {
    typeInfo->newRefFunc_ = &EntityCategoryTypeInfo::NewRef;
    typeInfo->ctorRefFunc_ = &EntityCategoryTypeInfo::CtrRef;
    typeInfo->deleteFunc_ = &EntityCategoryTypeInfo::Delete;
    typeInfo->dtrFunc_ = &EntityCategoryTypeInfo::Destruct;
    return typeInfo;
  }

  /**
   * Installs the copy/move reference-lifecycle callbacks for
   * `EntityCategoryTypeInfo` (`CpyRef`, `MovRef`, `Delete`, `Destruct`).
   */
  [[nodiscard]] EntityCategoryTypeInfo* ConfigureEntityCategoryTypeRefCallbacksSecondary(
    EntityCategoryTypeInfo* const typeInfo
  ) noexcept
  {
    typeInfo->cpyRefFunc_ = &EntityCategoryTypeInfo::CpyRef;
    typeInfo->movRefFunc_ = &EntityCategoryTypeInfo::MovRef;
    typeInfo->deleteFunc_ = &EntityCategoryTypeInfo::Delete;
    typeInfo->dtrFunc_ = &EntityCategoryTypeInfo::Destruct;
    return typeInfo;
  }

  /**
   * Configures `EntityCategoryTypeInfo` callback lanes, element size/version,
   * and serializer entrypoints for `EntityCategorySet`.
   */
  [[nodiscard]] EntityCategoryTypeInfo* ConfigureEntityCategoryTypeInitLanes(
    EntityCategoryTypeInfo* const typeInfo
  ) noexcept
  {
    (void)ConfigureEntityCategoryTypeRefCallbacksPrimary(typeInfo);
    (void)ConfigureEntityCategoryTypeRefCallbacksSecondary(typeInfo);
    typeInfo->size_ = sizeof(EntityCategorySet);
    typeInfo->Version(1);
    typeInfo->serLoadFunc_ = &EntityCategory::SerLoad;
    typeInfo->serSaveFunc_ = &EntityCategory::SerSave;
    return typeInfo;
  }

  [[nodiscard]] EntityCategoryTypeInfo& Acquire()
  {
    static EntityCategoryTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      moho::register_EntityCategoryTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

/**
 * Preregisters `EntityCategory` (BVSet<RBlueprint const*, EntityCategoryHelper>)
 * RTTI into the reflection lookup table.
 */
EntityCategoryTypeInfo::EntityCategoryTypeInfo()
  : BVSetRType<const RBlueprint*, EntityCategoryHelper>()
{
  preregister_EntityCategoryTypeInfoCtorLane(this);
}

EntityCategoryTypeInfo::~EntityCategoryTypeInfo() = default;

const char* EntityCategoryTypeInfo::GetName() const
{
  return "EntityCategory";
}

/**
 * Sets size = 0x28, version = 1, installs ref-management and serialization
 * function pointers, then finalizes.
 */
void EntityCategoryTypeInfo::Init()
{
  (void)ConfigureEntityCategoryTypeInitLanes(this);
  Finish();
}

/**
 * Allocates and default-initializes one `EntityCategorySet`, then returns the
 * typed reflection reference.
 */
scfa::RRef EntityCategoryTypeInfo::NewRef()
{
  return MakeEntityCategoryRef(new EntityCategorySet());
}

/**
 * Allocates one destination `EntityCategorySet`, copies source universe/start
 * lanes and packed word storage, then returns a typed reflection reference.
 */
scfa::RRef EntityCategoryTypeInfo::CpyRef(
  scfa::RRef* const sourceRef
)
{
  const EntityCategorySet* const source = TryUpcastEntityCategoryOrThrow(*sourceRef);
  auto categorySet = std::make_unique<EntityCategorySet>();
  categorySet->mUniverse = source->mUniverse;
  categorySet->mBits.mFirstWordIndex = source->mBits.mFirstWordIndex;
  (void)scfa::FastVectorN2RebindAndCopy<unsigned int>(&categorySet->mBits.mWords, &source->mBits.mWords);
  return MakeEntityCategoryRef(categorySet.release());
}

/**
 * Deletes one heap-owned `EntityCategorySet` through the normal delete path.
 */
void EntityCategoryTypeInfo::Delete(
  void* const objectStorage
)
{
  delete static_cast<EntityCategorySet*>(objectStorage);
}

/**
 * Placement-constructs one `EntityCategorySet` in caller-provided storage and
 * returns its typed reflection reference.
 */
scfa::RRef EntityCategoryTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const categorySet = scfa::ConstructInStorage<EntityCategorySet>(objectStorage);
  return MakeEntityCategoryRef(categorySet);
}

/**
 * Copies one source `EntityCategorySet` payload into caller-provided storage
 * and returns the typed reflection reference to destination storage.
 */
scfa::RRef EntityCategoryTypeInfo::MovRef(
  void* const objectStorage,
  scfa::RRef* const sourceRef
)
{
  auto* const categorySet = static_cast<EntityCategorySet*>(objectStorage);
  if (categorySet != nullptr) {
    const EntityCategorySet* const source = TryUpcastEntityCategoryOrThrow(*sourceRef);
    categorySet->mUniverse = source->mUniverse;
    categorySet->mBits.mFirstWordIndex = source->mBits.mFirstWordIndex;
    (void)scfa::FastVectorN2RebindAndCopy<unsigned int>(&categorySet->mBits.mWords, &source->mBits.mWords);
  }

  return MakeEntityCategoryRef(categorySet);
}

/**
 * Runs one in-place `EntityCategorySet` destructor without freeing backing
 * object storage.
 */
void EntityCategoryTypeInfo::Destruct(
  void* const objectStorage
)
{
  if (!objectStorage) {
    return;
  }

  static_cast<EntityCategorySet*>(objectStorage)->~EntityCategorySet();
}

void moho::register_EntityCategoryTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_EntityCategoryTypeInfoStartup_e127e8,
  moho::register_EntityCategoryTypeInfoStartup
)
