// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/FitPass.h"

#include "scfa/gal/Device.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/view/ScreenSpaces.h"

namespace scfa::gal
{
  namespace
  {
    /**
     * The b0 block of both programs.
     */
    struct FitConstants
    {
      float area[4];    ///< the window's pixels that show the picture: x, y, width, height
      float picture[4]; ///< the picture's width and height, and one divided by each
    };

    /**
     * Pixel places come from SV_Position floored, as Vulkan draws through a viewport that is shifted by half a pixel.
     */
    constexpr char kFitSource[] = R"hlsl(
cbuffer FitConstants : register(b0)
{
    float4 uArea;    // the window's pixels: x, y, width, height
    float4 uPicture; // width, height, 1 / width, 1 / height
};
Texture2D<float4> scfa_picture : register(t4);
SamplerState scfa_linear : register(s0);

struct FitVertex { float4 position : SV_Position; };
FitVertex FitVS(uint id : SV_VertexID)
{
    FitVertex o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.position = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

// The middle of the window's pixel in the picture's: pixel i has its middle at i + 0.5.
float2 PlaceInPicture(float4 position)
{
    return (floor(position.xy) + 0.5 - uArea.xy) * uPicture.xy / uArea.zw;
}

// Catmull-Rom over 4x4 pixels, without the four in the corners: their weights are 0.006 at most. The four around the
// place come whole, as they bound the result: the filter goes past the brighter and the darker side of an edge, which
// shows as a halo. Seven reads.
float4 LargerPS(FitVertex v) : SV_Target0
{
    float2 place = PlaceInPicture(v.position);
    float2 middle = floor(place - 0.5) + 0.5;
    float2 f = place - middle;
    float2 before = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 first = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 second = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 after = f * f * (-0.5 + 0.5 * f);

    // A gather gives the lower left, lower right, upper right and upper left one.
    float2 around = (middle + 0.5) * uPicture.zw;
    float4 red = scfa_picture.GatherRed(scfa_linear, around);
    float4 green = scfa_picture.GatherGreen(scfa_linear, around);
    float4 blue = scfa_picture.GatherBlue(scfa_linear, around);
    float4 weights = float4(first.x, second.x, second.x, first.x) * float4(second.y, second.y, first.y, first.y);
    float3 sum = float3(dot(red, weights), dot(green, weights), dot(blue, weights));

    // The two pixels on each side of the four in one linear read.
    float2 inner = first + second;
    float2 between = middle + second / inner;
    sum += scfa_picture.SampleLevel(scfa_linear, float2(middle.x - 1.0, between.y) * uPicture.zw, 0).rgb * (before.x * inner.y);
    sum += scfa_picture.SampleLevel(scfa_linear, float2(middle.x + 2.0, between.y) * uPicture.zw, 0).rgb * (after.x * inner.y);
    sum += scfa_picture.SampleLevel(scfa_linear, float2(between.x, middle.y - 1.0) * uPicture.zw, 0).rgb * (before.y * inner.x);
    sum += scfa_picture.SampleLevel(scfa_linear, float2(between.x, middle.y + 2.0) * uPicture.zw, 0).rgb * (after.y * inner.x);
    sum /= 1.0 - (before.x + after.x) * (before.y + after.y);

    float2 r = float2(min(red.x, red.y), max(red.x, red.y));
    float2 g = float2(min(green.x, green.y), max(green.x, green.y));
    float2 b = float2(min(blue.x, blue.y), max(blue.x, blue.y));
    float3 low = float3(min(r.x, min(red.z, red.w)), min(g.x, min(green.z, green.w)), min(b.x, min(blue.z, blue.w)));
    float3 high = float3(max(r.y, max(red.z, red.w)), max(g.y, max(green.z, green.w)), max(b.y, max(blue.z, blue.w)));
    return float4(clamp(sum, low, high), 1.0);
}

// The mean of the picture under the window's pixel, each of its pixels by the part that lies there.
float4 SmallerPS(FitVertex v) : SV_Target0
{
    float2 size = max(uPicture.xy / uArea.zw, 1.0);
    float2 from = PlaceInPicture(v.position) - 0.5 * size;
    float2 to = from + size;
    int2 last = int2(uPicture.xy) - 1;
    float3 sum = 0.0;
    [loop] for (float y = floor(from.y); y < to.y; y += 1.0)
    {
        float high = min(y + 1.0, to.y) - max(y, from.y);
        [loop] for (float x = floor(from.x); x < to.x; x += 1.0)
        {
            float wide = min(x + 1.0, to.x) - max(x, from.x);
            sum += scfa_picture.Load(int3(clamp(int2(x, y), int2(0, 0), last), 0)).rgb * (wide * high);
        }
    }
    return float4(sum / (size.x * size.y), 1.0);
}
)hlsl";

    [[nodiscard]] view::Extent ExtentOf(
      RenderTarget& target
    )
    {
      const RenderTargetContext* const context = target.GetContext();
      return {static_cast<int>(context->width_), static_cast<int>(context->height_)};
    }

    void SetViewport(
      Device& device,
      const view::Area& area
    )
    {
      D3DVIEWPORT9 viewport{};
      viewport.X = static_cast<DWORD>(area.x);
      viewport.Y = static_cast<DWORD>(area.y);
      viewport.Width = static_cast<DWORD>(area.width);
      viewport.Height = static_cast<DWORD>(area.height);
      viewport.MaxZ = 1.0f;
      device.SetViewport(&viewport);
    }
  } // namespace

  bool FitPass::Supported(
    const Device& device
  )
  {
    return (device.GetGpuDrivenFeatures() & kGpuFeatureVertexPulling) != 0U;
  }

  void FitPass::Prepare(
    Device& device
  )
  {
    const auto make = [&device](const char* const name, const char* const pixelEntry) {
      GpuProgramDesc desc;
      desc.name = name;
      desc.source = kFitSource;
      desc.sourceBytes = sizeof(kFitSource) - 1U;
      desc.vertexEntry = "FitVS";
      desc.pixelEntry = pixelEntry;
      desc.sampler = GpuSampler::LinearClamp;
      std::shared_ptr<GpuProgram> program = device.CreateGpuProgram(desc);
      if (program == nullptr) {
        throw Error("FitPass.cpp", __LINE__, "the program that fits the picture into the window can't be made");
      }
      return program;
    };
    if (mLarger == nullptr) {
      mLarger = make("FitLarger", "LargerPS");
    }
    if (mSmaller == nullptr) {
      mSmaller = make("FitSmaller", "SmallerPS");
    }
  }

  void FitPass::Draw(
    Device& device,
    RenderTarget& picture,
    const std::shared_ptr<RenderTarget>& window
  ) const
  {
    const RenderProfileScope profile("Fit");
    const view::ScreenSpaces spaces(ExtentOf(*window), ExtentOf(picture));
    const view::Extent size = spaces.Picture();
    const view::Area area = spaces.PictureArea();

    OutputContext bound;
    device.GetContext(&bound);
    D3DVIEWPORT9 boundViewport{};
    device.GetViewport(&boundViewport);

    const OutputContext target(window, nullptr);
    device.ClearTarget(&target);
    if (const view::Area whole{0, 0, spaces.Window().width, spaces.Window().height}; area != whole) {
      SetViewport(device, whole);
      device.Clear(true, false, false, 0xFF000000U, 1.0f, 0);
    }
    SetViewport(device, area);
    const auto wide = static_cast<float>(size.width);
    const auto high = static_cast<float>(size.height);
    const FitConstants constants{
      {static_cast<float>(area.x),
       static_cast<float>(area.y),
       static_cast<float>(area.width),
       static_cast<float>(area.height)},
      {wide, high, 1.0f / wide, 1.0f / high}
    };
    GpuDrawCall call;
    call.program = area.width < size.width || area.height < size.height ? mSmaller.get() : mLarger.get();
    call.bindings.constants = &constants;
    call.bindings.constantBytes = sizeof(constants);
    call.bindings.targets[0] = &picture;
    call.vertexCountPerInstance = 3U;
    call.instanceCount = 1U;
    device.DrawGpuProgram(call);

    device.ClearTarget(&bound);
    device.SetViewport(&boundViewport);
  }

  void FitPass::DrawEarly(
    Device& device,
    const std::size_t head,
    RenderTarget& picture,
    const std::shared_ptr<RenderTarget>& window
  )
  {
    Draw(device, picture, window);
    mDrawnEarly |= 1U << head;
  }

  void FitPass::DrawLast(
    Device& device,
    const std::size_t head,
    RenderTarget& picture,
    const std::shared_ptr<RenderTarget>& window
  )
  {
    if ((mDrawnEarly & (1U << head)) == 0U) {
      Draw(device, picture, window);
    }
    mDrawnEarly &= ~(1U << head);
  }

  void FitPass::Release() noexcept
  {
    mDrawnEarly = 0U;
    mLarger.reset();
    mSmaller.reset();
  }
} // namespace scfa::gal
