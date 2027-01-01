// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>

#include <memory>
#include <mutex>
#include "scfa/core/containers/String.h"
#include "legacy/containers/String.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/AxisAlignedBounds.h"

namespace scfa
{
  class RType;
}

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct SScmFile;
  class CAniSkel;

  class RScmResource : public std::enable_shared_from_this<RScmResource>
  {
  public:
    /**
     * Reads the model path and hands back the shared model for it (`GetModel`).
     * Inlined into `SerConstructHelper<RScmResource>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Saves the model's name as a mounted path.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    static scfa::RType* sType;

    /**
     * Binds one SCM data-owner lane + resource path and computes cached
     * bounds/size from embedded bone-bounds samples.
     */
    RScmResource(scfa::StrArg resourcePath, const std::shared_ptr<const SScmFile>& scmFile);

    /**
     * Releases owned skeleton payload and tears down shared resource lanes.
     */
    ~RScmResource();

    [[nodiscard]] std::shared_ptr<const CAniSkel> GetSkeleton();

    /**
     * Added in our engine implementation (plan WPR.35): whether models keep their vertices and indices after they load.
     * A program that draws nothing turns this off before it loads anything: the sim reads only the mesh's bounds.
     */
    static void SetKeepGeometry(bool keep) noexcept;
    [[nodiscard]] static bool KeepGeometry() noexcept;
    /**
     * Added in our engine implementation: builds the skeleton (its bone bounds need the vertices), then keeps only the
     * file's start, with the header, the bone names and the bones. Called while no one else holds the skeleton yet.
     */
    void DropGeometry();

  public:
    fa::string mName;
    std::shared_ptr<const SScmFile> mFile;
    /**
     * Added in our engine implementation: null until `GetSkeleton` first builds
     * it; read without the lock once it is set.
     */
    std::atomic<CAniSkel*> mSkeleton;
    moho::math::AxisAlignedBox3f mBounds;
    float mSize;
    /**
     * Added in our engine implementation: held while one thread builds `mSkeleton`.
     */
    std::mutex mSkeletonBuildMutex;
  };

  class CResourceWatcher;

  /**
   * Lazily resolves the `RScmResource` reflection descriptor, dispatches one model path through `RES_GetResource`, and
   * returns the resolved SCM model as a live owning handle.
   */
  [[nodiscard]] std::shared_ptr<RScmResource> GetModel(scfa::StrArg path, CResourceWatcher* resourceWatcher);

  /**
   * Resolves `RScmResource` RTTI and registers the `"models"` prefetch lane.
   */
  void register_RScmResourceModelPrefetchType();

  /*
   * Constructs one `shared_ptr<RScmResource>` from one raw resource lane,
   * including `enable_shared_from_this` ownership binding.
   *
   * `CScmResourceFactory::LoadImpl` (ResourceFactory.cpp) constructs the shared_ptr itself.
   */
} // namespace moho
