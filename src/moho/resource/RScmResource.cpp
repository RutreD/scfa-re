// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/resource/RScmResource.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/animation/CAniSkel.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/resource/CAniResourceSkel.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/ResourceManager.h"
#include "moho/resource/SScmFile.h"
#include "moho/serialization/PrefetchHandleBase.h"
#include "moho/resource/ResourceManager.h"

namespace moho
{
} // namespace moho

namespace
{

  struct RScmResourcePrefetchBootstrap
  {
    RScmResourcePrefetchBootstrap()
    {
      moho::register_RScmResourceModelPrefetchType();
    }
  };

  RScmResourcePrefetchBootstrap gRScmResourcePrefetchBootstrap;
} // namespace

namespace moho
{
  scfa::RType* RScmResource::sType = nullptr;

  /**
   * Binds the SCM file and resource path, then caches the mesh's bounding
   * box (over every vertex position) and its size.
   */
  RScmResource::RScmResource(
    const scfa::StrArg resourcePath,
    const std::shared_ptr<const SScmFile>& scmFile
  )
    : mName(resourcePath)
    , mFile(scmFile)
    , mSkeleton(nullptr)
    , mBounds(Empty<moho::math::AxisAlignedBox3f>())
    , mSize(0.0f)
  {
    const std::int32_t vertexCount = static_cast<std::int32_t>(mFile->mVertexCount);
    const SScmVertex* const vertices = scm_file::GetVertices(*mFile);

    for (std::int32_t vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex) {
      const SScmVertex& vertex = vertices[vertexIndex];

      if (vertex.mLocalPositionX < mBounds.Min.x) {
        mBounds.Min.x = vertex.mLocalPositionX;
      }
      if (vertex.mLocalPositionY < mBounds.Min.y) {
        mBounds.Min.y = vertex.mLocalPositionY;
      }
      if (vertex.mLocalPositionZ < mBounds.Min.z) {
        mBounds.Min.z = vertex.mLocalPositionZ;
      }

      if (vertex.mLocalPositionX > mBounds.Max.x) {
        mBounds.Max.x = vertex.mLocalPositionX;
      }
      if (vertex.mLocalPositionY > mBounds.Max.y) {
        mBounds.Max.y = vertex.mLocalPositionY;
      }
      if (vertex.mLocalPositionZ > mBounds.Max.z) {
        mBounds.Max.z = vertex.mLocalPositionZ;
      }
    }

    moho::math::Vector3f axisExtents{};
    axisExtents.x = mBounds.Max.x - mBounds.Min.x;
    axisExtents.y = mBounds.Max.y - mBounds.Min.y;
    axisExtents.z = mBounds.Max.z - mBounds.Min.z;

    const int dominantAxis = VEC_LargestAxis(axisExtents);
    const float* const extentLanes = &axisExtents.x;
    mSize = extentLanes[dominantAxis] * 1.2f;
  }

  namespace
  {
    bool gKeepGeometry = true;

    void DeleteTrimmedScmFile(
      const SScmFile* const file
    ) noexcept
    {
      delete[] reinterpret_cast<const char*>(file);
    }
  } // namespace

  void RScmResource::SetKeepGeometry(
    const bool keep
  ) noexcept
  {
    gKeepGeometry = keep;
  }

  bool RScmResource::KeepGeometry() noexcept
  {
    return gKeepGeometry;
  }

  void RScmResource::DropGeometry()
  {
    const SScmFile& file = *mFile;
    const std::size_t keptBytes =
      file.mBoneTableOffset + std::size_t{file.mBoneTotalCount} * scm_file::kBoneRecordBytes;
    if (file.mVertexOffset < keptBytes || file.mIndexDataOffset < keptBytes) {
      return;
    }
    (void)GetSkeleton();
    CAniSkel* const skeleton = mSkeleton.load(std::memory_order_acquire);
    const char* const base = reinterpret_cast<const char*>(&file);
    for (const SAniSkelBone& bone : skeleton->mBones) {
      if (bone.mBoneName != nullptr && bone.mBoneName + std::strlen(bone.mBoneName) >= base + keptBytes) {
        return; // bone names after the bones
      }
    }

    auto* const bytes = new char[keptBytes];
    std::copy_n(base, keptBytes, bytes);
    auto* const trimmed = reinterpret_cast<SScmFile*>(bytes);
    trimmed->mVertexCount = 0u;
    trimmed->mIndexCount = 0u;
    const std::shared_ptr<const SScmFile> trimmedFile(trimmed, &DeleteTrimmedScmFile);
    skeleton->RebindFile(trimmedFile);
    mFile = trimmedFile;
  }

  /**
   * Releases owned skeleton payload and tears down shared resource lanes.
   */
  RScmResource::~RScmResource()
  {
    // No other thread can reach a resource that is being destroyed.
    delete mSkeleton.load(std::memory_order_relaxed);
  }

  /**
   * Lazily constructs the owned skeleton on first request by parsing this resource's SCM file into a
   * `CAniResourceSkel`, then returns one shared handle that keeps this resource, and so the skeleton.
   */
  std::shared_ptr<const CAniSkel> RScmResource::GetSkeleton()
  {
    CAniSkel* skeleton = mSkeleton.load(std::memory_order_acquire);
    if (skeleton == nullptr) {
      // The sim thread and the effect workers can ask for one model's skeleton
      // first at the same time: the lock lets one parse it while the others wait.
      const std::scoped_lock buildLock(mSkeletonBuildMutex);
      skeleton = mSkeleton.load(std::memory_order_relaxed);
      if (skeleton == nullptr) {
        // If the parse throws, nothing is stored and the lock is released, so
        // the next call parses again.
        auto* const parsed = new CAniResourceSkel(mName, mFile);
        mSkeleton.store(parsed, std::memory_order_release);
        skeleton = parsed;
      }
    }

    struct KeepOwnerAlive
    {
      std::shared_ptr<RScmResource> owner;
      void operator()(
        const CAniSkel*
      ) const
      {}
    };

    KeepOwnerAlive keepOwner{shared_from_this()};
    return std::shared_ptr<const CAniSkel>(skeleton, keepOwner);
  }

  /**
   * Resolves `RScmResource` RTTI and registers the `"models"` prefetch lane.
   */
  void register_RScmResourceModelPrefetchType()
  {
    // Changed in our engine implementation: by type_info, resolved at first use (static-init order, see
    // RES_RegisterPrefetchType).
    if (RScmResource::sType != nullptr) {
      RES_RegisterPrefetchType("models", RScmResource::sType);
    } else {
      RES_RegisterPrefetchType("models", typeid(RScmResource));
    }
  }
} // namespace moho

namespace moho
{
  void RScmResource::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    fa::string path;
    archive.ReadString(&path);
    result.SetShared(GetModel(path.c_str(), nullptr), 1u);
  }

  void RScmResource::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    fa::string mountedPath;
    (void)FILE_ToMountedPath(&mountedPath, mName.c_str());
    archive.WriteString(&mountedPath);
    result.SetShared(1u);
  }

  struct RScmResourceSaveConstruct : scfa::SerSaveConstructHelper<RScmResource>
  {};

  struct RScmResourceConstruct : scfa::SerConstructHelper<RScmResource>
  {};
} // namespace moho

namespace
{
  moho::RScmResourceSaveConstruct gRScmResourceSaveConstruct;

  moho::RScmResourceConstruct gRScmResourceConstruct;
} // namespace

namespace moho
{
  /**
   * Lazily resolves the `RScmResource` reflection descriptor, dispatches one model path through `RES_GetResource`, and
   * retains the resolved object into the caller's handle before releasing the manager's temporary.
   */
  std::shared_ptr<RScmResource> GetModel(
    const scfa::StrArg path,
    CResourceWatcher* const resourceWatcher
  )
  {
    scfa::RType* resourceType = RScmResource::sType;
    if (resourceType == nullptr) {
      resourceType = scfa::LookupRType(typeid(RScmResource));
      RScmResource::sType = resourceType;
    }

    return std::static_pointer_cast<RScmResource>(RES_GetResource(path, resourceWatcher, resourceType));
  }
} // namespace moho
