// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/ArmyUnitSetVectorReflection.h"
#include "scfa/core/reflection/Reflection.h"

#include <cstdlib>
#include <new>
#include <typeinfo>
#include <utility>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/entity/Entity.h"
#include "moho/unit/core/Unit.h"

namespace
{
  using EntitySetVector = fa::vector<moho::EntitySetTemplate<moho::Unit>>;
  using EntitySetVectorType = scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>;

  [[nodiscard]] EntitySetVectorType* AcquireEntitySetVectorType()
  {
    static EntitySetVectorType sInstance;
    return &sInstance;
  }

  [[nodiscard, maybe_unused]] scfa::RType* ResolveEntitySetTemplateUnitType()
  {
    // UnitSetTypeInfo pre-registers this descriptor under
    // typeid(EntitySetTemplate<Unit>).
    return scfa::LookupRType(typeid(moho::EntitySetTemplate<moho::Unit>));
  }

  struct EntitySetTemplateUnitVectorTypeBootstrap
  {
    EntitySetTemplateUnitVectorTypeBootstrap()
    {
      (void)moho::register_EntitySetTemplateUnitVectorTypeStartup();
    }
  };

  EntitySetTemplateUnitVectorTypeBootstrap gEntitySetTemplateUnitVectorTypeBootstrap;
} // namespace

/**
 * Builds one reflected reference for `EntitySetTemplate<Unit>`.
 */
scfa::RRef* scfa::MakeUnitSetDerivedRef(
  scfa::RRef* const outRef,
  moho::EntitySetTemplate<moho::Unit>* const value
)
{
  if (outRef == nullptr) {
    return nullptr;
  }

  *outRef = scfa::MakeDerivedRef(value, scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>());
  return outRef;
}

scfa::RType* scfa::ResolveEntitySetTemplateUnitVectorType()
{
  return moho::register_EntitySetTemplateUnitVectorType();
}

/**
 * Tears down one `RVectorType<EntitySetTemplate<Unit>>` descriptor and
 * releases inherited `scfa::RType` reflection storage lanes.
 */
scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::~RVectorType() = default;

/**
 * Builds `vector<EntitySetTemplate<Unit>>` once, through the shared
 * `EntitySetTemplate<Unit>::sType` cache, and returns it.
 */
const char* scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::GetName() const
{
  static const fa::string sName =
    scfa::STR_Printf("vector<%s>", scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>()->GetName());
  return sName.c_str();
}

/**
 * Appends the element count to the base `RType::GetLexical` text.
 */
fa::string scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::IsIndexed() const
{
  return this;
}

void scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::Init()
{
  size_ = sizeof(EntitySetVector);
  version_ = 1;
  serLoadFunc_ = &SerLoad;
  serSaveFunc_ = &SerSave;
}

void scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::SerLoad(
  ReadArchive* const archive,
  void* const objectPtr,
  const int,
  RRef* const
)
{
  auto* const storage = static_cast<EntitySetVector*>(objectPtr);
  unsigned int count = 0;
  archive->ReadCount(&count);

  EntitySetVector loaded;
  loaded.reserve(count);
  const RRef owner{};
  for (unsigned int index = 0; index < count; ++index) {
    moho::EntitySetTemplate<moho::Unit> element;
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &element, owner);
    loaded.push_back(element);
  }
  storage->swap(loaded);
}

void scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::SerSave(
  WriteArchive* const archive,
  void* const objectPtr,
  const int,
  RRef* const ownerRef
)
{
  const auto* const storage = static_cast<const EntitySetVector*>(objectPtr);
  archive->WriteUInt(static_cast<unsigned int>(storage->size()));
  for (const auto& element : *storage) {
    archive->Write(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &element, *ownerRef);
  }
}

scfa::RRef scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::SubscriptIndex(
  void* const obj,
  const int ind
) const
{
  auto* const storage = static_cast<EntitySetVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(ind >= 0);
  SCFA_ASSERT(static_cast<std::size_t>(ind) < storage->size());

  scfa::RRef out{};
  scfa::MakeUnitSetDerivedRef(&out, nullptr);
  if (storage == nullptr || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
    return out;
  }

  scfa::MakeUnitSetDerivedRef(&out, &(*storage)[static_cast<std::size_t>(ind)]);
  return out;
}

size_t scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::GetCount(
  void* const obj
) const
{
  const auto* const storage = static_cast<const EntitySetVector*>(obj);
  return storage ? storage->size() : 0u;
}

void scfa::RVectorType<moho::EntitySetTemplate<moho::Unit>>::SetCount(
  void* const obj,
  const int count
) const
{
  auto* const storage = static_cast<EntitySetVector*>(obj);
  SCFA_ASSERT(storage != nullptr);
  SCFA_ASSERT(count >= 0);
  if (storage == nullptr || count < 0) {
    return;
  }

  storage->resize(static_cast<std::size_t>(count));
}

/**
 * Constructs/preregisters RTTI for `vector<EntitySetTemplate<Unit>>`.
 */
scfa::RType* moho::register_EntitySetTemplateUnitVectorType()
{
  EntitySetVectorType* const type = AcquireEntitySetVectorType();
  scfa::PreRegisterRType(typeid(fa::vector<moho::EntitySetTemplate<moho::Unit>>), type);
  return type;
}

/**
 * Registers `vector<EntitySetTemplate<Unit>>` reflection.
 */
void moho::register_EntitySetTemplateUnitVectorTypeStartup()
{
  (void)register_EntitySetTemplateUnitVectorType();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_EntitySetTemplateUnitVectorType_50022b,
  moho::register_EntitySetTemplateUnitVectorType
)
