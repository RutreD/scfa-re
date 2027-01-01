// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/containers/FastVectorIFormationInstanceReflection.h"

#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/IFormationInstanceCountedPtrReflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  /**
   * Reads the serialized lane count for one reflected `fastvector<moho::IFormationInstance*>`, resizes storage with a
   * null-pointer fill.
   */
  void LoadFastVectorIFormationInstance(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(objectPtr != 0);
    if (!archive || objectPtr == 0) {
      return;
    }

    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::IFormationInstance*>*>(objectPtr);

    unsigned int count = 0;
    archive->ReadCount(&count);

    vec.resize(count);

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->ReadPointer(&vec[i], &owner);
    }
  }

  /**
   * Writes one reflected `fastvector<moho::IFormationInstance*>` payload as an archive count followed by per-lane
   * `unowned` tracked-pointer writes built from `scfa::RRef_IFormationInstance`.
   */
  void SaveFastVectorIFormationInstance(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef*
  )
  {
    SCFA_ASSERT(archive != nullptr);
    SCFA_ASSERT(objectPtr != 0);
    if (!archive || objectPtr == 0) {
      return;
    }

    const auto& vec = *static_cast<const scfa::fastvector<moho::IFormationInstance*>*>(objectPtr);

    const unsigned int count = static_cast<unsigned int>(vec.size());
    archive->WriteUInt(count);

    for (unsigned int i = 0; i < count; ++i) {
      scfa::RRef ref{};
      scfa::RRef_IFormationInstance(&ref, vec[i]);
      scfa::WriteRawPointer(archive, ref, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    }
  }

  [[nodiscard]] scfa::RFastVectorType<moho::IFormationInstance*>* AcquireFastVectorIFormationInstancePtrType()
  {
    static scfa::RFastVectorType<moho::IFormationInstance*> sInstance;
    return &sInstance;
  }

  struct FastVectorIFormationInstanceReflectionBootstrap
  {
    FastVectorIFormationInstanceReflectionBootstrap()
    {
      scfa::register_RFastVectorType_IFormationInstance();
    }
  };

  [[maybe_unused]] FastVectorIFormationInstanceReflectionBootstrap gFastVectorIFormationInstanceReflectionBootstrap;
} // namespace

/**
 * Constructs the `fastvector<moho::IFormationInstance*>` reflection descriptor.
 */
void scfa::register_RFastVectorType_IFormationInstance()
{
  (void)AcquireFastVectorIFormationInstancePtrType();
}

scfa::RFastVectorType<moho::IFormationInstance*>::RFastVectorType()
  : scfa::RType()
  , scfa::RIndexed()
{
  scfa::PreRegisterRType(typeid(scfa::fastvector<moho::IFormationInstance*>), this);
}

/**
 * Standard MSVC scalar-deleting-destructor glue: frees `fields_`/`bases_` heap storage, resets the vtable lane to
 * `RObject`, and conditionally frees `this`.
 */
scfa::RFastVectorType<moho::IFormationInstance*>::~RFastVectorType() = default;

/**
 * Builds `fastvector<IFormationInstance*>` once from the pointer-element
 * type's own reflected name and returns it.
 */
const char* scfa::RFastVectorType<moho::IFormationInstance*>::GetName() const
{
  static const fa::string sName =
    scfa::STR_Printf("fastvector<%s>", moho::IFormationInstance::GetPointerType()->GetName());
  return sName.c_str();
}

fa::string scfa::RFastVectorType<moho::IFormationInstance*>::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* scfa::RFastVectorType<moho::IFormationInstance*>::IsIndexed() const
{
  return this;
}

void scfa::RFastVectorType<moho::IFormationInstance*>::Init()
{
  size_ = sizeof(scfa::core::FastVectorInline<moho::IFormationInstance*>);
  version_ = 1;
  serLoadFunc_ = &LoadFastVectorIFormationInstance;
  serSaveFunc_ = &SaveFastVectorIFormationInstance;
}

/**
 * Builds one reflected element reference for
 * `fastvector<moho::IFormationInstance*>[ind]`.
 */
scfa::RRef scfa::RFastVectorType<moho::IFormationInstance*>::SubscriptIndex(
  void* obj,
  const int ind
) const
{
  auto& vec = *static_cast<scfa::core::FastVectorInline<moho::IFormationInstance*>*>(obj);
  scfa::RRef out{};
  out = scfa::MakeRRef<moho::IFormationInstance*>(&vec[static_cast<std::size_t>(ind)]);
  return out;
}

size_t scfa::RFastVectorType<moho::IFormationInstance*>::GetCount(
  void* obj
) const
{
  const auto& vec = *static_cast<const scfa::fastvector<moho::IFormationInstance*>*>(obj);
  return vec.size();
}

/**
 * Resizes storage to `count` elements, null-filling any grown slots. Forwards
 * directly to `fastvector::Resize`.
 */
void scfa::RFastVectorType<moho::IFormationInstance*>::SetCount(
  void* obj,
  const int count
) const
{
  auto& vec = *static_cast<scfa::core::FastVectorInline<moho::IFormationInstance*>*>(obj);
  vec.resize(static_cast<std::size_t>(count));
}

/**
 * Phase-1 pre-registration: run this descriptor registration ahead of every
 * consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_RFastVectorType_IFormationInstance_59ded0,
  scfa::register_RFastVectorType_IFormationInstance
)
