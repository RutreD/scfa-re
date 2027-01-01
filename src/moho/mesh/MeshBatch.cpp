// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MeshBatch.h"
#include "MeshDrawLimits.h"

#include <algorithm>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/GeometryDebug.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/SScmFile.h"

#include <cstring>

namespace
{
  /**
   * Scans one C-string pointer range and stores the first cursor whose text
   * exactly matches the probe string; otherwise stores `end`.
   */
  const char*** MeshBatchFindMatchingNameCursor(
    const fa::string* const probeName,
    const char*** const outCursor,
    const char** begin,
    const char** const end
  ) noexcept
  {
    if (probeName == nullptr || outCursor == nullptr) {
      return nullptr;
    }

    const char** cursor = begin;
    while (cursor != end) {
      const char* const candidateText = *cursor;
      const std::size_t candidateLength = (candidateText != nullptr) ? std::strlen(candidateText) : 0u;

      const int compareResult =
        probeName->compare(0u, probeName->size(), candidateText != nullptr ? candidateText : "", candidateLength);
      if (compareResult == 0) {
        break;
      }

      ++cursor;
    }

    *outCursor = cursor;
    return outCursor;
  }
} // namespace

namespace moho
{
  /**
   * Initializes base batch state, counters, remap storage and resource handles.
   */
  MeshBatch::MeshBatch()
    : mUseBoneRemap(1)
    , mCurrentResource()
    , mVertexCount(0)
    , mIndexCount(0)
    , mTriangleCount(0)
    , mBoneCount(0)
    , mAttachCount(0)
    , mMaxInstancesPerDraw(0)
    , mActiveInstanceBudget(0)
    , mBoneRemapIndices()
    , mUseSecondaryData(0)
    , mParameterAnnotation(0)
    , mVertexFormat()
    , mIndexBuffer()
  {}

  /**
   * Releases batch handles/remap buffers and base resource ownership.
   */
  MeshBatch::~MeshBatch() = default;

  /**
   * Seeds every per-batch counter from the current mesh resource's SCM file, sizes the bone-remap table, derives the
   * instance budget, and resolves the LOD material's `parameter` integer annotation off the "mesh" effect.
   */
  void MeshBatch::Initialize(
    const MeshLOD* const lod,
    const bool remapToReferenceResource,
    const std::shared_ptr<RScmResource> referenceResource,
    const std::shared_ptr<RScmResource> currentResource
  )
  {
    mUseBoneRemap = static_cast<std::uint8_t>(remapToReferenceResource ? 1u : 0u);
    mCurrentResource = currentResource;

    auto* const device = scfa::gal::Device::GetInstance();
    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();
    const scfa::gal::DeviceContext* const deviceContext = device->GetDeviceContext();

    const SScmFile& mesh = *currentResource->mFile;

    // The triangle count is the index count divided by three, and the attach
    // count is the bone-table remainder past the skinned bones.
    mVertexCount = static_cast<std::int32_t>(mesh.mVertexCount);
    mIndexCount = static_cast<std::int32_t>(mesh.mIndexCount);
    mTriangleCount = mIndexCount / 3;
    mBoneCount = static_cast<std::int32_t>(mesh.mSkinBoneCount);
    mAttachCount = static_cast<std::int32_t>(mesh.mBoneTotalCount) - mBoneCount;

    mBoneRemapIndices.resize(static_cast<std::size_t>(mBoneCount));

    const auto primitiveLimit = deviceContext->mMaxPrimitiveCount;
    const auto budget = mVertexCount > 0 ? meshdraw::InstanceBudget(primitiveLimit, mTriangleCount) : 0;
    if (mUseBoneRemap != 0u) {
      // Remapped batches share one 80-slot skinning palette between instances,
      // so the draw must fit both the skeletons and the triangles.
      //
      // A skinned mesh with no bones faults on the divide, and one with more
      // bones than the palette holds gets a budget of zero - which
      // `HardwareMeshBatch::FillBatch` cannot make progress on, so
      // `MeshBatch::Render` spins forever, after FillBatch's identity seed has
      // already written past the palette's storage. Shipped meshes top out at
      // 58 bones; mod meshes need not. Such a batch keeps a zero budget and
      // draws nothing (see FillBatch) - unless the mesh effect reads its bones
      // from the bone palette texture, which has no such limit
      // (HardwareMeshBatch::InstanceCap).
      constexpr auto kPaletteSlots = static_cast<std::int32_t>(MeshShaderPaletteBuffer::kPaletteCapacity);
      const auto paletteBudget = (mBoneCount > 0) ? kPaletteSlots / mBoneCount : 0;
      mMaxInstancesPerDraw = std::min(paletteBudget, budget);
      if (paletteBudget == 0 && !HardwareMeshBatch::UsesBoneTexture()) {
        scfa::Warnf(
          "Mesh \"%s\" has %d skinned bones but the GPU skinning palette holds %d; it will not be drawn.",
          currentResource->mName.c_str(),
          mBoneCount,
          kPaletteSlots
        );
      }

      const RScmResource* const reference = referenceResource.get();
      if (reference == nullptr || reference == currentResource.get()) {
        for (std::int32_t boneIndex = 0; boneIndex < mBoneCount; ++boneIndex) {
          mBoneRemapIndices.begin()[static_cast<std::size_t>(boneIndex)] = boneIndex;
        }
      } else {
        fa::vector<const char*> meshBoneNames;
        fa::vector<const char*> referenceBoneNames;
        scm_file::FillBoneNamePointers(mesh, meshBoneNames);
        scm_file::FillBoneNamePointers(*reference->mFile, referenceBoneNames);

        const char** const referenceBegin = referenceBoneNames.begin();
        const char** const referenceEnd = referenceBoneNames.end();

        for (std::int32_t boneIndex = 0; boneIndex < mBoneCount; ++boneIndex) {
          const char* const boneName = meshBoneNames.begin()[static_cast<std::size_t>(boneIndex)];
          const fa::string probeName(boneName, std::strlen(boneName));

          const char** match = referenceEnd;
          MeshBatchFindMatchingNameCursor(&probeName, &match, referenceBegin, referenceEnd);

          // A bone with no counterpart in the reference skeleton maps to slot 0.
          mBoneRemapIndices.begin()[static_cast<std::size_t>(boneIndex)] =
            (match == referenceEnd) ? 0 : static_cast<std::int32_t>(match - referenceBegin);
        }
      }
    } else {
      // Hardware instances share one vertex stream and one index buffer.
      mMaxInstancesPerDraw = budget;
    }

    mUseSecondaryData = lod->scrolling;

    // Look up the "mesh" effect and read the LOD material technique's
    // "parameter" integer annotation. The default is 0 - the same value the
    // sibling "renderStage" lookup in Mesh.cpp passes.
    CD3DEffect* const meshEffect = resources->FindEffect("mesh");
    mParameterAnnotation = meshEffect->GetIntegerAnnotation(lod->mat.mShaderAnnotation, fa::string("parameter"), 0);
  }

  std::int32_t MeshBatch::GetBoneCount() const
  {
    return mBoneCount;
  }

  std::int32_t MeshBatch::GetAttachCount() const
  {
    return mAttachCount;
  }

  /**
   * Dispatches instance rendering in derived-defined batch slices.
   */
  void MeshBatch::Render(
    const fa::vector<MeshInstance*>& meshInstances,
    const bool reflectedOnly
  )
  {
    MeshInstance** const begin = meshInstances.begin();
    MeshInstance** const end = meshInstances.end();
    const std::int32_t instanceCount = begin ? static_cast<std::int32_t>(end - begin) : 0;

    PrepareBatch(instanceCount);
    BindBuffers();

    MeshInstance** current = begin;
    while (current != end) {
      std::int32_t packedCount = 0;
      {
        const scfa::gal::CpuProfileScope profileFill("MeshFill");
        packedCount = FillBatch(current, end, reflectedOnly);
      }
      const scfa::gal::CpuProfileScope profileDraw("MeshDraw");
      DrawBatch(packedCount);
      SCFA_PROFILE_COUNT("mesh.draws", packedCount != 0 ? 1 : 0);
      SCFA_PROFILE_COUNT("mesh.instances", packedCount);
      const std::int32_t drawnTriangles = DrawnTriangles();
      SCFA_PROFILE_COUNT("mesh.triangles", static_cast<std::int64_t>(packedCount) * drawnTriangles);
      geomdebug::NoteMeshDraw(packedCount, drawnTriangles, mTriangleCount, mDrawLevel);
    }

    EndBatch();
    SelectAutoLevel(0U);
  }

  void MeshBatch::SelectAutoLevel(
    const std::uint8_t level
  ) noexcept
  {
    if (level != 0U && level <= mAutoLevelRanges.size()) {
      mDrawRange = mAutoLevelRanges[level - 1U];
      mDrawLevel = level;
    } else {
      mDrawRange = IndexRange{};
      mDrawLevel = 0U;
    }
  }
} // namespace moho
