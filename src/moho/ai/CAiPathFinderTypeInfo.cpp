// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/containers/Vector.h"
#include "moho/ai/CAiPathFinderTypeInfo.h"

#include <cstdint>
#include <cstdlib>
#include <list>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/RListType.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/misc/Stats.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CAiPathFinderTypeInfo* AcquireCAiPathFinderTypeInfo()
  {
    static CAiPathFinderTypeInfo sInstance;
    return &sInstance;
  }

  void AddBaseByTypeInfo(
    scfa::RType* typeInfo,
    const std::type_info& baseTypeInfo,
    const std::int32_t baseOffset
  )
  {
    scfa::RType* baseType = nullptr;
    try {
      baseType = scfa::LookupRType(baseTypeInfo);
    } catch (...) {
      baseType = nullptr;
    }

    if (!baseType) {
      return;
    }

    scfa::AddReflectedBaseType(typeInfo, baseType, baseOffset);
  }

  /**
   * Binds allocation/construction/destruction callback lanes for one
   * `CAiPathFinderTypeInfo` descriptor.
   */
  [[nodiscard]] CAiPathFinderTypeInfo* BindCAiPathFinderTypeInfoCallbacks(
    CAiPathFinderTypeInfo* const typeInfo
  ) noexcept
  {
    if (!typeInfo) {
      return nullptr;
    }

    typeInfo->newRefFunc_ = &CAiPathFinderTypeInfo::NewRef;
    typeInfo->ctorRefFunc_ = &CAiPathFinderTypeInfo::CtrRef;
    typeInfo->deleteFunc_ = &CAiPathFinderTypeInfo::Delete;
    typeInfo->dtrFunc_ = &CAiPathFinderTypeInfo::Destruct;
    return typeInfo;
  }

  /**
   * Constructs and preregisters startup RTTI descriptor for `CAiPathFinder`.
   */
  [[nodiscard]] scfa::RType* preregister_CAiPathFinderTypeInfo()
  {
    CAiPathFinderTypeInfo* const typeInfo = AcquireCAiPathFinderTypeInfo();
    scfa::PreRegisterRType(typeid(CAiPathFinder), typeInfo);
    return typeInfo;
  }

  /**
   * Constructs the `scfa::RListType<scfa::Rect2i>` static, which preregisters
   * it for `typeid(fa::list<scfa::Rect2i>)`, and returns it.
   */
  [[nodiscard]] scfa::RType* preregister_Rect2iListTypeInfo()
  {
    static scfa::RListType<scfa::Rect2i> sInstance;
    return &sInstance;
  }

} // namespace

CAiPathFinderTypeInfo::~CAiPathFinderTypeInfo() = default;

/**
 * Returns the reflected `CAiPathFinder` type name.
 */
const char* CAiPathFinderTypeInfo::GetName() const
{
  return "CAiPathFinder";
}

/**
 * Allocates and constructs one `CAiPathFinder` object for reflection use,
 * then returns its typed reflection reference.
 */
scfa::RRef CAiPathFinderTypeInfo::NewRef()
{
  return scfa::NewObjectRef<CAiPathFinder>();
}

/**
 * Deletes one heap-owned `CAiPathFinder` object.
 */
void CAiPathFinderTypeInfo::Delete(
  void* const objectStorage
)
{
  SCFA_NONVIRTUAL_DESTROY(delete static_cast<CAiPathFinder*>(objectStorage));
}

/**
 * Placement-constructs one `CAiPathFinder` object in caller-provided storage,
 * then returns its typed reflection reference.
 */
scfa::RRef CAiPathFinderTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const pathFinder = scfa::ConstructInStorage<CAiPathFinder>(objectStorage);

  scfa::RRef out{};
  out = scfa::MakeRRef<moho::CAiPathFinder>(pathFinder);
  return out;
}

/**
 * Runs in-place destructor for one `CAiPathFinder` object without freeing
 * storage.
 */
void CAiPathFinderTypeInfo::Destruct(
  void* const objectStorage
)
{
  scfa::DestructInStorage<CAiPathFinder>(objectStorage);
}

/**
 * Registers `IPathTraveler` as a reflected base at offset 0.
 */
void CAiPathFinderTypeInfo::AddBase_IPathTraveler(
  scfa::RType* const typeInfo
)
{
  AddBaseByTypeInfo(typeInfo, typeid(IPathTraveler), 0x00);
}

/**
 * Registers the NavPath broadcaster as a reflected base - the
 * path finder's second base, after IPathTraveler at 0.
 */
void CAiPathFinderTypeInfo::Addbase_Broadcaster_NavPath(
  scfa::RType* const typeInfo
)
{
  AddBaseByTypeInfo(
    typeInfo,
    typeid(Broadcaster<const SNavPath&>),
    scfa::BaseSubobjectOffset<CAiPathFinder, Broadcaster<const SNavPath&>>()
  );
}

void CAiPathFinderTypeInfo::Init()
{
  size_ = sizeof(CAiPathFinder);
  (void)BindCAiPathFinderTypeInfoCallbacks(this);

  scfa::RType::Init();

  AddBase_IPathTraveler(this);
  Addbase_Broadcaster_NavPath(this);

  Finish();
}

/**
 * Constructs/preregisters startup RTTI descriptor for `CAiPathFinder`.
 */
void moho::register_CAiPathFinderTypeInfo()
{
  (void)preregister_CAiPathFinderTypeInfo();
}

/**
 * Constructs/preregisters reflected `std::list<scfa::Rect2<int>>` type-info.
 */
void moho::register_Rect2iListTypeInfo()
{
  (void)preregister_Rect2iListTypeInfo();
}

namespace
{
  struct CAiPathFinderTypeInfoBootstrap
  {
    CAiPathFinderTypeInfoBootstrap()
    {
      moho::register_CAiPathFinderTypeInfo();
      moho::register_Rect2iListTypeInfo();
    }
  };

  [[maybe_unused]] CAiPathFinderTypeInfoBootstrap gCAiPathFinderTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAiPathFinderTypeInfo_ef9477,
  moho::register_CAiPathFinderTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_Rect2iListTypeInfo_ef9477,
  moho::register_Rect2iListTypeInfo
)

SCFA_PREREGISTER_INIT(
  AcquireCAiPathFinderTypeInfo_ef9477,
  AcquireCAiPathFinderTypeInfo
)
