// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/utils/NonCopyable.h"
#include <memory>
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/resource/RScmResource.h"

namespace moho
{
  /**
   * The type-erased face of a resource loader. `ResourceManager` keeps its
   * factories keyed on `mResourceType` and drives them through the four slots
   * below; the typed templates underneath forward each one into a typed
   * `*Impl` that a concrete factory fills in.
   */
  class ResourceFactoryBase : private scfa::NonCopyable
  {
  public:
    /**
     * Resolves `mResourceType` / `mPrefetchType`. `ResourceManager:: ActivatePendingFactories` calls it before
     * registering the factory under `mResourceType`.
     */
    virtual void Init() = 0;

    /**
     * `ResourceManager::LoadRequest` calls it with the request's type
     * when nothing was prefetched.
     */
    virtual std::shared_ptr<void> Load(scfa::StrArg path, const scfa::RType* type) = 0;

    /**
     * The prefetch thread calls it with `mPrefetchType`.
     */
    virtual std::shared_ptr<void> Preload(scfa::StrArg path, const scfa::RType* type) = 0;

    /**
     * `ResourceManager::LoadRequest` calls it when the prefetch thread
     * already produced `prefetchData`.
     */
    virtual std::shared_ptr<void> LoadFrom(
      scfa::StrArg path,
      const scfa::RType* type,
      std::shared_ptr<void> prefetchData,
      const scfa::RType* prefetchType
    ) = 0;

    /**
     * What `Load` produces; the manager's registration key.
     */
    const scfa::RType* mResourceType = nullptr;
    /**
     * What `Preload` produces and `LoadFrom` consumes.
     */
    const scfa::RType* mPrefetchType = nullptr;

  protected:
    /**
     * Attaches this factory to the resource manager.
     */
    ResourceFactoryBase();

    /**
     * Detaches this factory from the resource manager.
     */
    ~ResourceFactoryBase();
  };

  /**
   * A factory whose prefetch step produces the resource itself: `Preload`
   * defaults to `LoadImpl` and `LoadFrom` hands the prefetched object straight
   * back, so a concrete factory only supplies `LoadImpl`.
   */
  template <class T>
  class ResourceFactory : public ResourceFactoryBase
  {
  public:
    /**
     * Runs the attaching base constructor.
     */
    ResourceFactory() = default;

    /**
     * Both type slots are `T`: the prefetch step produces the resource itself.
     */
    void Init() override
    {
      mPrefetchType = scfa::RTypeOf<T>();
      mResourceType = scfa::RTypeOf<T>();
    }

    std::shared_ptr<void> Load(
      const scfa::StrArg path,
      const scfa::RType*
    ) override
    {
      return LoadImpl(path);
    }

    std::shared_ptr<void> Preload(
      const scfa::StrArg path,
      const scfa::RType*
    ) override
    {
      return PreloadImpl(path);
    }

    std::shared_ptr<void> LoadFrom(
      const scfa::StrArg path,
      const scfa::RType*,
      const std::shared_ptr<void> prefetchData,
      const scfa::RType*
    ) override
    {
      return LoadFromImpl(path, std::static_pointer_cast<T>(prefetchData));
    }

    /**
     * Slot 4, pure here; the concrete factory's loader.
     */
    virtual std::shared_ptr<T> LoadImpl(scfa::StrArg path) = 0;

    virtual std::shared_ptr<T> PreloadImpl(
      const scfa::StrArg path
    )
    {
      return LoadImpl(path);
    }

    virtual std::shared_ptr<T> LoadFromImpl(
      scfa::StrArg,
      const std::shared_ptr<T> prefetchData
    )
    {
      return prefetchData;
    }
  };

  /**
   * A factory whose prefetch step produces a different object `P` (raw file
   * bytes, say) that `LoadFromImpl` turns into the resource. All three `*Impl`
   * slots are pure.
   */
  template <class T, class P>
  class ResourceFactoryPreload : public ResourceFactoryBase
  {
  public:
    ResourceFactoryPreload() = default;

    void Init() override
    {
      mPrefetchType = scfa::RTypeOf<P>();
      mResourceType = scfa::RTypeOf<T>();
    }

    std::shared_ptr<void> Load(
      const scfa::StrArg path,
      const scfa::RType*
    ) override
    {
      return LoadImpl(path);
    }

    std::shared_ptr<void> Preload(
      const scfa::StrArg path,
      const scfa::RType*
    ) override
    {
      return PreloadImpl(path);
    }

    std::shared_ptr<void> LoadFrom(
      const scfa::StrArg path,
      const scfa::RType*,
      const std::shared_ptr<void> prefetchData,
      const scfa::RType*
    ) override
    {
      return LoadFromImpl(path, std::static_pointer_cast<P>(prefetchData));
    }

    virtual std::shared_ptr<T> LoadImpl(scfa::StrArg path) = 0;
    virtual std::shared_ptr<P> PreloadImpl(scfa::StrArg path) = 0;
    virtual std::shared_ptr<T> LoadFromImpl(scfa::StrArg path, std::shared_ptr<P> prefetchData) = 0;
  };

  class CScmResourceFactory final : public ResourceFactory<RScmResource>
  {
  public:
    CScmResourceFactory() = default;

    ~CScmResourceFactory() = default;

    /**
     * Reads one SCM file and wraps it in an `RScmResource`; a file shorter than
     * its header says loads as nothing.
     */
    std::shared_ptr<RScmResource> LoadImpl(scfa::StrArg path) override;
  };
} // namespace moho
