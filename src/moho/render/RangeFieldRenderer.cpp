// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see RangeFieldRenderer.h.

#include "moho/render/RangeFieldRenderer.h"

#include "moho/console/CConCommand.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/RangeFieldShader.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"

namespace moho
{
  int ren_RangeOnePass = -1;

  TConVar<int> gTConVar_ren_RangeOnePass(
    "ren_RangeOnePass",
    "Range rings of a world view found in one pass over the ground's depth instead of a stencil volume per ring: -1 "
    "(auto, the default) on Direct3D 12 with eight rings or more in view, where it is faster, 1 always where the "
    "renderer can (Direct3D 12, Vulkan), 0 never. The same rings and colours.",
    &ren_RangeOnePass
  );

  namespace
  {
    struct RangeFieldConstants
    {
      scfa::gal::Matrix inverseViewProjection;
      float viewRect[4];
      float eye[4];
      float heights[4];
      float grid[4];
      std::uint32_t gridSize[4];
    };
    static_assert(sizeof(RangeFieldConstants) == 144, "RangeFieldConstants");

    constexpr std::uint32_t kTile = 8u;
    /**
     * The pass reads every pixel's depth whatever the rings; fewer than this cost less as volumes.
     */
    constexpr std::size_t kLeastRings = 8u;
  } // namespace

  RangeFieldRenderer& RangeFieldRenderer::Get()
  {
    static RangeFieldRenderer sRenderer;
    return sRenderer;
  }

  bool RangeFieldRenderer::IsActive()
  {
    if (ren_RangeOnePass == 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      mDevice = device;
      mSupported = false;
      const scfa::gal::DeviceContext* const context = device->GetDeviceContext();
      mFasterHere = context != nullptr && context->mDeviceType == scfa::gal::DeviceApi::Direct3D12;
      mClear.reset();
      mFind.reset();
      mTiles.reset();
      mPixels.reset();
      mArgs.reset();
      mPixelCapacity = 0u;
      mCellStream.Reset();
      mRingStream.Reset();
      mColorStream.Reset();
      constexpr std::uint32_t kNeeded =
        scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute | scfa::gal::kGpuFeatureIndirectDraw;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc desc{};
        desc.name = "RangeFieldClear";
        desc.source = kRangeFieldShaderSource;
        desc.sourceBytes = sizeof(kRangeFieldShaderSource) - 1U;
        desc.computeEntry = "RangeClearCS";
        mClear = device->CreateGpuProgram(desc);
        desc.name = "RangeField";
        desc.computeEntry = "RangeFieldCS";
        mFind = device->CreateGpuProgram(desc);
        desc.name = "RangeFieldTiles";
        desc.computeEntry = nullptr;
        desc.vertexEntry = "RangeTileVS";
        desc.pixelEntry = "RangeTilePS";
        desc.blend = scfa::gal::GpuBlend::Opaque;
        desc.colorWriteMask = 0x0FU;
        mTiles = device->CreateGpuProgram(desc);

        scfa::gal::GpuBufferDesc args{};
        args.name = "RangeFieldDrawArgs";
        args.stride = 4U * sizeof(std::uint32_t);
        args.capacity = 1U;
        args.kind = scfa::gal::GpuBufferKind::IndirectArgs;
        args.shaderWrite = true;
        mArgs = device->CreateGpuBuffer(args);
        mSupported = mClear && mFind && mTiles && mArgs;
      }
    }
    return mSupported && (ren_RangeOnePass > 0 || mFasterHere);
  }

  bool RangeFieldRenderer::Worthwhile(
    const RangeFieldBounds& bounds
  )
  {
    if (ren_RangeOnePass > 0 || mField.RingsNear(bounds) >= kLeastRings) {
      return true;
    }
    mCollecting = false;
    return false;
  }

  bool RangeFieldRenderer::PrepareTargets(
    const std::uint32_t pixels,
    const std::uint32_t tiles
  )
  {
    if (mPixels == nullptr || mPixelCapacity < pixels + tiles) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "RangeFieldPixels";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = pixels + tiles;
      desc.shaderWrite = true;
      mPixels = mDevice->CreateGpuBuffer(desc);
      mPixelCapacity = mPixels != nullptr ? pixels + tiles : 0u;
    }
    return mPixels != nullptr;
  }

  void RangeFieldRenderer::Draw(
    const RangeFieldView& view,
    const RangeFieldBounds& bounds,
    const float lowest,
    const float highest
  )
  {
    mCollecting = false;
    if (view.camera == nullptr || view.width <= 0 || view.height <= 0) {
      return;
    }
    {
      const scfa::gal::CpuProfileScope profile("RangeFieldBuild");
      if (!mField.Build(bounds)) {
        return;
      }
    }
    const auto width = static_cast<std::uint32_t>(view.width);
    const auto height = static_cast<std::uint32_t>(view.height);
    const std::uint32_t tilesAcross = (width + kTile - 1u) / kTile;
    const std::uint32_t tilesDown = (height + kTile - 1u) / kTile;
    if (!PrepareTargets(width * height, tilesAcross * tilesDown)) {
      return;
    }
    mColors.clear();
    for (std::size_t group = 0; group < mField.GroupCount(); ++group) {
      const float* const color = mField.GroupColor(group);
      mColors.insert(mColors.end(), color, color + 4);
    }
    scfa::gal::GpuBuffer* const cells = mCellStream.Update(mField.Cells().data(), mField.Cells().size());
    scfa::gal::GpuBuffer* const rings = mRingStream.Update(mField.Rings().data(), mField.Rings().size());
    scfa::gal::GpuBuffer* const colors = mColorStream.Update(mColors.data(), mField.GroupCount());
    if (cells == nullptr || rings == nullptr || colors == nullptr) {
      return;
    }
    SCFA_PROFILE_COUNT("range.rings", static_cast<double>(mField.Rings().size()));
    SCFA_PROFILE_COUNT("range.groups", static_cast<double>(mField.GroupCount()));
    SCFA_PROFILE_COUNT(
      "range.entries",
      static_cast<double>(mField.Cells().size()) -
        static_cast<double>(static_cast<std::size_t>(mField.CellsAcross()) * mField.CellsDown() + 1u)
    );

    const GeomCamera3& camera = *view.camera;
    RangeFieldConstants constants{};
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewRect[0] = static_cast<float>(view.x);
    constants.viewRect[1] = static_cast<float>(view.y);
    constants.viewRect[2] = static_cast<float>(view.width);
    constants.viewRect[3] = static_cast<float>(view.height);
    constants.eye[0] = camera.inverseView.r[3].x;
    constants.eye[1] = camera.inverseView.r[3].y;
    constants.eye[2] = camera.inverseView.r[3].z;
    constants.heights[0] = lowest;
    constants.heights[1] = highest;
    constants.grid[0] = mField.Bounds().minX;
    constants.grid[1] = mField.Bounds().minZ;
    constants.grid[2] = 1.0f / mField.CellSize();
    constants.gridSize[0] = mField.CellsAcross();
    constants.gridSize[1] = mField.CellsDown();
    constants.gridSize[2] = width;
    constants.gridSize[3] = height;

    const scfa::gal::RenderProfileScope profile("RangeField"); // render profile: every ring of the view
    scfa::gal::GpuDispatch clear{};
    clear.program = mClear.get();
    clear.bindings.constants = &constants;
    clear.bindings.constantBytes = sizeof(constants);
    clear.bindings.writeBuffers[0] = mPixels.get();
    clear.bindings.writeBuffers[1] = mArgs.get();
    clear.groupsX = 1u;
    clear.groupsY = 1u;
    mDevice->DispatchGpuProgram(clear);

    scfa::gal::GpuDispatch find{};
    find.program = mFind.get();
    find.bindings.constants = &constants;
    find.bindings.constantBytes = sizeof(constants);
    find.bindings.readBuffers[0] = cells;
    find.bindings.readBuffers[1] = rings;
    find.bindings.writeBuffers[0] = mPixels.get();
    find.bindings.writeBuffers[1] = mArgs.get();
    find.bindings.readBoundDepth = true;
    find.groupsX = tilesAcross;
    find.groupsY = tilesDown;
    mDevice->DispatchGpuProgram(find);

    scfa::gal::GpuDrawCall draw{};
    draw.program = mTiles.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[2] = colors;
    draw.bindings.readBuffers[3] = mPixels.get();
    draw.indirectArgs = mArgs.get();
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
