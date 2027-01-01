// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include <memory>
#include <typeinfo>
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"

namespace scfa
{
  class ReadArchive;
}

namespace moho
{
  class CPrefetchSet;
  class PrefetchHandleBase;
  struct ResourceRecord;

  /**
   * What a prefetch handle shares: the record it prefetches, what the prefetch
   * thread produced for it, and, once something loaded it, the resource itself,
   * held strongly so the resource outlives every other user while the handle
   * does. `ResourceRecord::mPrefetch` refers back to it weakly.
   */
  class PrefetchData
  {
  public:
    explicit PrefetchData(
      ResourceRecord* const record
    ) noexcept
      : mRecord(record)
    {}

    ResourceRecord* mRecord;
    std::shared_ptr<void> mPrefetchData; // `ResourceFactoryBase::Preload`'s result
    std::shared_ptr<void> mResource;
  };

  /**
   * `ResourceManager::PrefetchResource` on the singleton.
   */
  [[nodiscard]] PrefetchHandleBase RES_PrefetchResource(scfa::StrArg resourcePath, const scfa::RType* type);

  /**
   * Registers one textual prefetch key to resolved reflected type metadata.
   */
  void RES_RegisterPrefetchType(scfa::StrArg key, scfa::RType* type);

  /**
   * Added in our engine implementation: the same key, for a registration that runs at static init, where the type's
   * RType may not be registered yet (the linker decides the order; ThinLTO changes it).
   */
  void RES_RegisterPrefetchType(scfa::StrArg key, const std::type_info& type);

  /**
   * Resolves one prefetch kind key to the registered reflected payload type.
   */
  [[nodiscard]] scfa::RType* RES_FindPrefetchType(scfa::StrArg key);

  /**
   * Ensures `CPrefetchSet` reflection descriptor preregistration is materialized.
   */
  void EnsurePrefetchSetTypeRegistration();

  /**
   * Materializes prefetch-handle type-info startup registration.
   */
  void register_PrefetchHandleBaseTypeInfo();

  class PrefetchHandleBase
  {
  public:
    static scfa::RType* sType;

    PrefetchHandleBase() = default;

    /**
     * Adopts `data`, taken by value: the member is copied from the parameter, which is then released.
     */
    explicit PrefetchHandleBase(
      const std::shared_ptr<PrefetchData> data
    )
      : mPtr(data)
    {}

    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Reads path/type handle and resolves prefetch payload shared pointer.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the resource path and type of the prefetched record. Inlined into
     * `SerSaveLoadHelper<PrefetchHandleBase>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Returns the prefetch payload path lane for this handle.
     */
    [[nodiscard]] const fa::string& GetName() const;

  public:
    std::shared_ptr<PrefetchData> mPtr;
  };
} // namespace moho
