// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/HiddenUnits.h"

#include <algorithm>
#include <cmath>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/math/IVector2.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/GroundHeights.h"
#include "moho/render/HiddenUnitsShader.h"
#include "moho/render/RenderFeatures.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDepthStencil.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  /**
   * Added in our engine implementation: see HiddenUnits.h.
   */
  int ren_HiddenUnits = kHiddenUnitsDefaultLevel;
  static float ren_HiddenUnitsBias = 1.0f;

  namespace
  {
    TConVar<int> gTConVar_ren_HiddenUnits(
      "ren_HiddenUnits",
      "Units standing behind a hill or a cliff show through the ground: 0 off, 1 an outline, 2 an outline over a "
      "darkened shape (default). Direct3D 11, 12 and Vulkan; Options, Video has the same setting. Render only.",
      &ren_HiddenUnits
    );

    TConVar<float> gTConVar_ren_HiddenUnitsBias(
      "ren_HiddenUnitsBias",
      "How far behind the ground, in world units along the view, a unit must be before ren_HiddenUnits draws it "
      "(1 by default). Higher keeps foundations and units on a slope out; lower shows units just behind a crest.",
      &ren_HiddenUnitsBias
    );

    /**
     * The Options > Video entry (render features registry). Live: the renderer reads the console variable each frame.
     */
    const bool gRegisteredFeature = [] {
      using render::Api;
      render::Feature feature;
      feature.key = "hidden_units";
      feature.after = "fps_limit";
      feature.title = "Units Behind Terrain";
      feature.tip = "Shows units that stand behind a hill or a cliff through the ground. Outline draws their contour, "
                    "Silhouette also darkens their shape. Only units you can already see are drawn, so it gives no "
                    "information the strategic icons don't. Render only, never affects the game. Takes effect at once.";
      feature.console = "ren_HiddenUnits";
      feature.states = {{"Off", "off"}, {"Outline", "outline"}, {"Silhouette", "silhouette"}};
      feature.defaultLevel = kHiddenUnitsDefaultLevel;
      feature.apis[static_cast<int>(Api::D3D9)].reason = "the pass is one of the engine's own GPU programs";
      feature.apis[static_cast<int>(Api::D3D10)].reason = "the Direct3D 10 renderer does not start";
      feature.apis[static_cast<int>(Api::D3D11)].supported = true;
      feature.apis[static_cast<int>(Api::D3D12)].supported = true;
      feature.apis[static_cast<int>(Api::Vulkan)].supported = true;
      feature.apply = [](const int level) {
        ren_HiddenUnits = level;
      };
      render::RegisterFeature(feature);
      return true;
    }();

    constexpr int kUnitDepthFormat = 9; // half float: the clip-space z of a unit runs up to the far plane
    constexpr int kDepthFormat = 3;     // the head's own depth and stencil format

    /**
     * The map's ground for IsBehindGround: the height field and its tiers of lowest and highest heights.
     */
    class GroundBounds
    {
    public:
      /**
       * `stride`: the world units between the samples of the copy the shader reads (GroundHeights).
       */
      GroundBounds(
        const CHeightField& field,
        const std::int32_t stride
      ) noexcept
        : mField(field)
        , mAround(stride > 1 ? static_cast<float>(stride) : 0.0f)
        , mTop(Bounds(0.0f, 0.0f, static_cast<float>(field.Width()), static_cast<float>(field.Height())).max)
      {}

      [[nodiscard]] float Lowest(
        const float x0,
        const float z0,
        const float x1,
        const float z1
      ) const noexcept
      {
        // In a coarse copy the height of a place comes from samples up to a stride away.
        return Bounds(x0 - mAround, z0 - mAround, x1 + mAround, z1 + mAround).min;
      }

      [[nodiscard]] float Highest(
        const float x0,
        const float z0,
        const float x1,
        const float z1
      ) const noexcept
      {
        return Bounds(x0, z0, x1, z1).max;
      }

      [[nodiscard]] float Height(
        const float x,
        const float z
      ) const noexcept
      {
        const float left = std::floor(x);
        const float top = std::floor(z);
        const auto sample = [&](const float across, const float down) {
          return static_cast<float>(
                   mField.GetHeightAt(static_cast<std::int32_t>(across), static_cast<std::int32_t>(down))
                 ) *
            kWorldPerWord;
        };
        return std::lerp(
          std::lerp(sample(left, top), sample(left + 1.0f, top), x - left),
          std::lerp(sample(left, top + 1.0f), sample(left + 1.0f, top + 1.0f), x - left),
          z - top
        );
      }

      [[nodiscard]] float Top() const noexcept
      {
        return mTop;
      }

    private:
      static constexpr float kWorldPerWord = 1.0f / 128.0f;

      [[nodiscard]] SMinMax<float> Bounds(
        const float x0,
        const float z0,
        const float x1,
        const float z1
      ) const noexcept
      {
        const auto cell = [](const float at, const std::int32_t size) {
          // Written so that a value that is no number gives 0 too.
          return at > 0.0f ? static_cast<std::int32_t>(std::min(at, static_cast<float>(size - 1))) : 0;
        };
        const std::int32_t left = cell(x0, mField.Width());
        const std::int32_t right = cell(x1, mField.Width());
        const std::int32_t top = cell(z0, mField.Height());
        const std::int32_t bottom = cell(z1, mField.Height());
        // The finest tier that covers the rectangle with at most 3 by 3 of its cells.
        std::int32_t tier = 0;
        while (((right >> tier) - (left >> tier)) > 2 || ((bottom >> tier) - (top >> tier)) > 2) {
          ++tier;
        }
        std::uint16_t lowest = 0xFFFFU;
        std::uint16_t highest = 0U;
        for (std::int32_t z = top >> tier; z <= bottom >> tier; ++z) {
          for (std::int32_t x = left >> tier; x <= right >> tier; ++x) {
            const SMinMax<std::uint16_t> bounds = mField.GetTierBoundsUWord(tier, x, z);
            lowest = std::min(lowest, bounds.min);
            highest = std::max(highest, bounds.max);
          }
        }
        return {static_cast<float>(lowest) * kWorldPerWord, static_cast<float>(highest) * kWorldPerWord};
      }

      const CHeightField& mField;
      float mAround;
      float mTop;
    };
  } // namespace

  HiddenUnits& HiddenUnits::Get()
  {
    static HiddenUnits sHiddenUnits;
    return sHiddenUnits;
  }

  bool HiddenUnits::IsActive()
  {
    if (ren_HiddenUnits <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = HiddenUnits();
      mDevice = device;
      const scfa::gal::DeviceContext* const context = device->GetDeviceContext();
      const bool modern = context != nullptr &&
        (context->mDeviceType == scfa::gal::DeviceApi::Direct3D11 ||
         context->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
         context->mDeviceType == scfa::gal::DeviceApi::Vulkan);
      if (modern && (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        scfa::gal::GpuProgramDesc desc{};
        desc.name = "HiddenUnits";
        desc.source = kHiddenUnitsShaderSource;
        desc.sourceBytes = sizeof(kHiddenUnitsShaderSource) - 1U;
        desc.vertexEntry = "HiddenVS";
        desc.pixelEntry = "HiddenPS";
        desc.blend = scfa::gal::GpuBlend::AlphaBlend;
        desc.colorWriteMask = 0x07U; // alpha is the glow amount the bloom pass reads
        desc.depthTest = true;
        desc.depthWrite = false;
        desc.depthFunc = scfa::gal::GpuCompare::Greater; // behind what the head's depth holds: the ground
        desc.cullBackFaces = false;
        mProgram = device->CreateGpuProgram(desc);
      }
      mSupported = mProgram != nullptr;
      if (!mSupported) {
        scfa::Warnf("Units behind terrain (ren_HiddenUnits): not available on this renderer");
      }
    }
    return mSupported;
  }

  void HiddenUnits::ReleaseTargets()
  {
    mUnitDepth.reset();
    mDepth.reset();
    mWidth = 0;
    mHeight = 0;
  }

  bool HiddenUnits::EnsureTargets(
    const int width,
    const int height
  )
  {
    // Grown, never shrunk before the device's targets go: the views of a split screen ask for different sizes.
    if (mUnitDepth != nullptr && mDepth != nullptr && width <= mWidth && height <= mHeight) {
      return true;
    }
    ReleaseTargets();
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
    if (resources == nullptr) {
      return false;
    }
    resources->CreateRenderTarget(mUnitDepth, width, height, kUnitDepthFormat);
    resources->CreateDepthStencil(mDepth, width, height, kDepthFormat);
    if (mUnitDepth == nullptr || mDepth == nullptr) {
      scfa::Warnf("Units behind terrain (ren_HiddenUnits): no %dx%d targets; nothing is drawn", width, height);
      ReleaseTargets();
      return false;
    }
    mWidth = width;
    mHeight = height;
    return true;
  }

  HiddenUnitsRound& HiddenUnits::RoundOf(
    const int head,
    const int x,
    const int y
  )
  {
    for (ViewRound& view : mRounds) {
      if (view.head == head && view.x == x && view.y == y) {
        return view.round;
      }
    }
    return mRounds.emplace_back(ViewRound{head, x, y, {}}).round;
  }

  void HiddenUnits::Render(
    const GeomCamera3& camera,
    CHeightField& field,
    const int head,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    // An orthographic view has no eye to move a depth towards.
    if (
      !mSupported || width < 8 || height < 8 || camera.projection.r[2].w == 0.0f || camera.projection.r[2].z == 0.0f
    ) {
      return;
    }
    MeshRenderer* const meshes = MeshRenderer::GetInstance();
    CD3DDevice* const device = D3D_GetDevice();
    if (meshes == nullptr || device == nullptr) {
      return;
    }
    // Most views have no unit behind a hill: then nothing is drawn.
    const GroundBounds ground(field, GroundHeights::StrideFor(field));
    const auto& eye = camera.inverseView.r[3];
    HiddenUnitsRound& round = RoundOf(head, x, y);
    std::size_t units = 0U;
    bool anyHidden = false;
    meshes->ForEachUnit([&](const MeshInstance& unit) {
      if (!round.Asks(units++) || anyHidden) {
        return;
      }
      const math::AxisAlignedBox3f box = unit.GetSweptAndDrawnBox();
      anyHidden = IsBehindGround(
        {box.Min.x, box.Min.y, box.Min.z, box.Max.x, box.Max.y, box.Max.z},
        eye.x,
        eye.y,
        eye.z,
        ren_HiddenUnitsBias,
        ground
      );
    });
    if (!round.EndFrame(units, anyHidden) || !EnsureTargets(x + width, y + height)) {
      return;
    }
    GroundHeights& heights = GroundHeights::Get();
    if (!heights.Upload(*mDevice, field)) {
      return;
    }
    ID3DRenderTarget::SurfaceHandle unitDepth{};
    (void)mUnitDepth->GetSurface(unitDepth);
    if (!unitDepth) {
      return;
    }

    math::Vector2i position(x, y);
    math::Vector2i size(width, height);
    device->SetRenderTarget1(mUnitDepth.get(), mDepth.get(), true, 0, 1.0f, 0);
    device->SetViewport(&position, &size, 0.0f, 1.0f);
    // Colour without alpha, the state the terrain pass leaves for the passes that follow: the depth goes to red.
    device->SetColorWriteState(true, false);
    meshes->RenderUnitDepth(camera);

    device->SetRenderTarget2(head, false, 0, 1.0f, 0);
    device->SetViewport(&position, &size, 0.0f, 1.0f);
    HiddenUnitsConstants constants = MakeHiddenUnitsConstants(
      camera.projection.r[2].z,
      camera.projection.r[3].z,
      camera.projection.r[2].w,
      camera.projection.r[3].w,
      std::min(ren_HiddenUnits, 2),
      ren_HiddenUnitsBias,
      x,
      y,
      width,
      height
    );
    const scfa::gal::Matrix toWorld = EyeRelativeInverseViewProjection(camera);
    static_assert(sizeof(toWorld) == sizeof(constants.inverseViewProjection));
    SetHiddenUnitsGround(
      constants, &toWorld.r[0].x, &camera.inverseView.r[3].x, heights.Across(), heights.Down(), heights.Stride()
    );
    scfa::gal::GpuDrawCall draw{};
    draw.program = mProgram.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[1] = heights.Buffer();
    draw.bindings.targets[0] = unitDepth.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
