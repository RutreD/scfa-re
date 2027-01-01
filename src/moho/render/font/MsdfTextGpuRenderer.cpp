// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see MsdfTextGpuRenderer.h).

#include "moho/render/font/MsdfTextGpuRenderer.h"

#include "moho/render/font/MsdfGlyphGeometry.h"

#include "moho/render/d3d/PrimClip.h"
#include "scfa/gal/RenderProfiler.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DrawStatistics.h"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/Texture.hpp"
#include "moho/console/CConCommand.h"
#include "moho/render/font/AppendCapped.h"
#include "moho/render/GpuPathSettings.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/HeadDraws.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/ui/UiPlacement.h"
#include "moho/ui/UiVecLuaPictures.h"
#include "moho/ui/UiVecPack.h"

namespace moho
{
  int ren_GpuText = -1;
  bool ren_GpuUiQuads = true;
  bool ren_UiRasterCache = true;
  bool ren_UiStreamBuffers = true;
  bool ren_UiSlimShader = true;
  bool ren_GpuUiRgbaQuads = true;
  bool ren_UiSvgPictures = true;
  bool ren_UiShapeInterior = true;
  int ren_UiCacheTrace = 0;
  bool ren_UiRasterCacheRestPlaces = true;
  bool ren_UiRasterCacheForgetQuiet = true;
  bool ren_UiRasterCacheMoved = true;
  bool ren_UiShapeStripCache = true;
  bool ren_UiRasterCacheGrow = true;
  bool ren_UiShapeMergeMiddles = true;
  bool ren_UiShapeRowCache = true;
  bool ren_UiShapeStacks = true;
  bool gMsdfTextPending = false;

  TConVar<bool> gTConVar_ren_UiShapeRowCache(
    "ren_UiShapeRowCache",
    "A filled vector box's middle worked out each frame, which changes only from row to row (a gradient, scan lines), "
    "is kept in the interface's raster cache as one texel per row and stretched across the box (1, the default); 0 "
    "works it out for every pixel.",
    &ren_UiShapeRowCache
  );

  TConVar<bool> gTConVar_ren_UiShapeMergeMiddles(
    "ren_UiShapeMergeMiddles",
    "Two filled vector boxes of one control too large for the raster cache, such as a lobby window's glass and its "
    "dark tint, with only hollow layers between them, work out and blend their shared middle once (1, the default); "
    "0 draws each box's middle on its own.",
    &ren_UiShapeMergeMiddles
  );

  TConVar<bool> gTConVar_ren_UiRasterCacheGrow(
    "ren_UiRasterCacheGrow",
    "When the shapes and pictures the interface keeps in its raster cache don't fit its 2048x2048 texture, it grows "
    "once to 4096x4096 (1, the default; 64 MB instead of 16); 0 keeps the smaller one and draws what doesn't fit "
    "directly.",
    &ren_UiRasterCacheGrow
  );

  TConVar<bool> gTConVar_ren_UiRasterCacheForgetQuiet(
    "ren_UiRasterCacheForgetQuiet",
    "The interface's raster cache forgets a shape or picture nothing has shown for a while. 1 (the default): that "
    "ends only what still pointed at the forgotten piece. 0: every kept block, kept layer and replayed control is "
    "made anew each time a piece is forgotten, as before.",
    &ren_UiRasterCacheForgetQuiet
  );

  TConVar<bool> gTConVar_ren_UiShapeStripCache(
    "ren_UiShapeStripCache",
    "A filled vector box too large for the interface's raster cache keeps its border strips there, each drawn once, "
    "and works out only its middle each frame (1, the default); 0 works the strips out every frame too.",
    &ren_UiShapeStripCache
  );

  TConVar<bool> gTConVar_ren_UiRasterCacheRestPlaces(
    "ren_UiRasterCacheRestPlaces",
    "After the interface's raster cache filled up twice in a short while it stops starting over for a while; new "
    "shapes and pictures are still placed where it has room (1, the default); 0 places none until that time ends.",
    &ren_UiRasterCacheRestPlaces
  );

  TConVar<int> gTConVar_ren_UiCacheTrace(
    "ren_UiCacheTrace",
    "Logs this many of the next vector shapes the interface works out directly, with why the raster cache had none "
    "(0, the default, none); -1 adds how full the cache is to the SCFA_GPU_PROFILE reports instead.",
    &ren_UiCacheTrace
  );

  TConVar<bool> gTConVar_ren_UiShapeInterior(
    "ren_UiShapeInterior",
    "A filled vector box worked out each frame draws its middle, where no band, halo or shadow edge reaches, with the "
    "shader's short path for the fill alone (1, the default), the same pixels; 0 works the whole box out everywhere.",
    &ren_UiShapeInterior
  );

  TConVar<bool> gTConVar_ren_UiSvgPictures(
    "ren_UiSvgPictures",
    "A bitmap showing a picture drawn from one of the design's SVG files draws that file from the vector pack on the "
    "GPU (1, the default) instead of the texture the CPU drew; 0 shows the texture.",
    &ren_UiSvgPictures
  );

  TConVar<bool> gTConVar_ren_GpuUiRgbaQuads(
    "ren_GpuUiRgbaQuads",
    "With ren_GpuUiQuads, quads of the uncompressed pictures' atlas join the interface's instanced draw too (1, the "
    "default), so they no longer break it into prim batcher draws; 0 draws them through the prim batcher.",
    &ren_GpuUiRgbaQuads
  );

  TConVar<bool> gTConVar_ren_UiStreamBuffers(
    "ren_UiStreamBuffers",
    "The interface's quads and shapes are written where the GPU reads them (1, the default; Direct3D 12 and Vulkan), "
    "with no copy and wait before each of its draws; 0 copies each draw's into GPU memory first. Read when the "
    "renderer starts.",
    &ren_UiStreamBuffers
  );
  TConVar<bool> gTConVar_ren_UiShapeStacks(
    "ren_UiShapeStacks",
    "Interface: 1 (default) keeps a bitmap's vector layers that each fit the raster cache whole (a window's shadow, "
    "glass, tint and border) as one piece, its layers drawn over each other once, and reads it in one quad; 0 reads "
    "each layer's own piece, so every pixel is blended once per layer.",
    &ren_UiShapeStacks
  );

  TConVar<bool> gTConVar_ren_UiSlimShader(
    "ren_UiSlimShader",
    "Interface draws with no shape or picture worked out directly use a shader without that code (1, the default), "
    "which runs more pixels at once; 0 uses the full one for every draw.",
    &ren_UiSlimShader
  );

  TConVar<bool> gTConVar_ren_UiRasterCacheMoved(
    "ren_UiRasterCacheMoved",
    "A part of the interface that the player gave a place and a size of its own reads its shapes and pictures from the "
    "raster cache, drawn once at that size (1, the default); 0 works them out in every frame, as while they move.",
    &ren_UiRasterCacheMoved
  );
  TConVar<bool> gTConVar_ren_UiRasterCache(
    "ren_UiRasterCache",
    "Vector shapes and pictures of the interface that look the same frame to frame are drawn once into a texture by "
    "the GPU and read from it after (1, the default); 0 works each one out again every frame.",
    &ren_UiRasterCache
  );

  TConVar<int> gTConVar_ren_GpuText(
    "ren_GpuText",
    "Draw MSDF text with instanced draws from a GPU buffer instead of the prim batcher. -1 (auto, the default) "
    "turns it on where the backend has verified this path, 1 wherever it can, 0 never.",
    &ren_GpuText
  );
  TConVar<bool> gTConVar_ren_GpuUiQuads(
    "ren_GpuUiQuads",
    "With ren_GpuText, the interface's image quads join the text's instanced draw (1, the default), so a pass of the "
    "interface is one draw; 0 sends them through the prim batcher, and each change between text and images is a draw.",
    &ren_GpuUiQuads
  );

  namespace
  {
    constexpr std::uint32_t kVerticesPerQuad = 6u;
    /**
     * A ring of quads: each upload goes after the last one, so a range the GPU may still read isn't
     * overwritten until the ring comes around. 6 MB; a screen of interface is a few thousand quads.
     */
    constexpr std::uint32_t kBufferQuads = 65536u;
    constexpr std::size_t kMaxPendingQuads = 16384u;
    /**
     * Shapes ride a ring of their own.
     */
    constexpr std::uint32_t kBufferShapes = 16384u; // 160 bytes each: 2.5 MB
    constexpr std::size_t kMaxPendingShapes = 4096u;
    constexpr const char* kUiTechnique = "TAlphaBlendLinearSampleNoDepth";

    /**
     * TAlphaBlendLinearSampleNoDepth's pass: src-alpha/inv-src-alpha into RGB, no depth, no culling and
     * D3D9's alpha test.
     * Follows UiShape.h's kUiShapeHlsl, which declares UiShape and UiShapeShade.
     */
    constexpr char kMsdfTextShaderSource[] = R"hlsl(
cbuffer MsdfTextConstants : register(b0)
{
    row_major float4x4 Composite; // CD3DPrimBatcher's view * projection
    float AlphaMultiplier;        // the batcher's alpha multiplier
    uint FirstInstance;           // where this draw's quads start: SV_InstanceID doesn't count a start offset
    uint FirstShape;              // where this draw's shapes start in the shape buffer
    uint CacheMode;               // 1: drawing pieces into the raster cache, as they are, nothing tinted or dropped;
                                  // 2: a stack's layers; 3: a screen draw into a layer (ui_DrawLayers)
};

#ifdef __spirv__
[[vk::binding(11, 0)]]
#endif
Texture2D RasterCache : register(t7); // pieces drawn once (UiRasterCache.h)

#ifdef __spirv__
[[vk::binding(12, 0)]]
#endif
Texture2D RgbaAtlas : register(t8); // the prim batcher's atlas of uncompressed pictures

struct QuadInstance
{
    float x[4];
    float y[4];
    float u[4];
    float v[4];
    uint color[4]; // ARGB
    float z;
    float pixelRange; // screen pixels covered by the distance range; 0 for an image quad
    uint kind;        // 0 image or glyph, 1 vector shape, 2 vector picture, 3 a shape and 4 a picture from the cache,
                      // 5 an image from the uncompressed atlas, 7 a box's middle
    uint shape;       // the shape's place among this draw's shapes
};

StructuredBuffer<QuadInstance> Instances : register(t0);
StructuredBuffer<UiShape> Shapes : register(t1);
Texture2D MsdfPage : register(t4);
Texture2D ImageAtlas : register(t5);
SamplerState LinearSampler : register(s0);

struct QuadVertex
{
    float4 position : SV_Position;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float pixelRange : TEXCOORD1;
    nointerpolation uint kind : TEXCOORD2;
    nointerpolation uint shape : TEXCOORD3;
};

QuadVertex MsdfTextVS(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    // DrawQuad's two triangles: corners 0,1,2 and 2,3,0.
    static const uint kCornerOfVertex[6] = { 0, 1, 2, 2, 3, 0 };

    QuadInstance quad = Instances[instanceId + FirstInstance];
    uint corner = kCornerOfVertex[vertexId];
    uint color = quad.color[corner];

    QuadVertex output;
    output.position = mul(float4(quad.x[corner], quad.y[corner], quad.z, 1.0), Composite);
    output.color = float4((color >> 16) & 255, (color >> 8) & 255, color & 255, color >> 24) / 255.0;
    output.uv = float2(quad.u[corner], quad.v[corner]);
    output.pixelRange = quad.pixelRange;
    output.kind = quad.kind;
    output.shape = quad.shape;
    return output;
}

float4 MsdfTextPS(QuadVertex input) : SV_Target
{
    // A shape's uv is its local pixels; outside the branch, as derivatives need every pixel of the quad.
    float2 footprint = fwidth(input.uv);
    float4 color = input.color;
    if (input.kind == 10u)
    {
        return float4(0.0, 0.0, 0.0, 0.0); // a stack's slot in the cache, emptied before its layers are drawn
    }
#ifndef SCFA_UI_SLIM
    if (input.kind == 1u)
    {
        float aa = max(length(footprint) * 0.70710678, 0.0001);
        float4 shade = UiShapeShade(Shapes[input.shape + FirstShape], input.uv, aa);
        if (CacheMode == 2u)
        {
            return float4(shade.rgb * shade.a, shade.a); // one layer of a stack, drawn over those under it
        }
        if (CacheMode == 1u)
        {
            return shade;
        }
        color *= shade;
    }
    else if (input.kind == 7u)
    {
        // a box's middle, past every band: the fill, the scan lines and the shadow under it (UiShapeInteriorShade)
        color *= UiShapeInteriorShade(Shapes[input.shape + FirstShape], input.uv);
    }
    else if (input.kind == 8u)
    {
        // two boxes' middles at once: the lower one, then this one over it, blended here as two draws would blend
        float4 upper = UiShapeInteriorShade(Shapes[input.shape + FirstShape], input.uv);
        float4 lower = UiShapeInteriorShade(Shapes[input.shape + FirstShape + 1u], input.uv);
        float upperA = color.a * upper.a;
        float lowerA = color.a * lower.a;
        float a = upperA + lowerA * (1.0 - upperA);
        float3 rgb = color.rgb * (upper.rgb * upperA + lower.rgb * lowerA * (1.0 - upperA));
        color = float4(a > 0.0 ? rgb / a : float3(0.0, 0.0, 0.0), a);
    }
    else
#ifndef SCFA_UI_NO_PICTURES
    if (input.kind == 2u)
    {
        // a picture's uv is in its own units, so the footprint is how many of them one pixel spans
        float aa = max(length(footprint) * 0.70710678, 0.00001);
        // a picture's pixelRange carries its stroke scale (Bitmap:SetPicture)
        float4 picture = UiVecShade(input.shape, input.uv, aa, input.color, input.pixelRange > 0.0 ? input.pixelRange : 1.0);
        if (CacheMode == 1u || CacheMode == 2u)
        {
            return picture;
        }
        color = float4(picture.rgb, picture.a * input.color.a);
    }
    else
#endif
#endif
    if (input.kind == 5u)
    {
        // one level, sampled the same way across the quad (kind is constant over it)
        color *= RgbaAtlas.SampleLevel(LinearSampler, input.uv, 0.0);
    }
    else if (input.kind == 3u)
    {
        // a shape as the cache holds it: its pixel centres fall on the texels' (UiRasterCache.h)
        color *= RasterCache.SampleLevel(LinearSampler, input.uv, 0.0);
    }
    else if (input.kind == 9u)
    {
        // a stack of layers as the cache holds it, premultiplied: back to the colour the blend takes
        float4 stack = RasterCache.SampleLevel(LinearSampler, input.uv, 0.0);
        color *= float4(stack.a > 0.0 ? stack.rgb / stack.a : float3(0.0, 0.0, 0.0), stack.a);
    }
    else if (input.kind == 4u)
    {
        float4 cached = RasterCache.SampleLevel(LinearSampler, input.uv, 0.0);
        color = float4(cached.rgb, cached.a * input.color.a);
    }
    // Both atlases have one level and the sampler is linear without anisotropy, so SampleLevel reads what Sample
    // would; read only by the quads that use them (a glyph's or an image's), not by every pixel.
    else if (input.pixelRange > 0.0)
    {
        float3 field = MsdfPage.SampleLevel(LinearSampler, input.uv, 0.0).rgb;
        float median = max(min(field.r, field.g), min(max(field.r, field.g), field.b));
        color.a *= saturate(input.pixelRange * (median - 0.5) + 0.5);
    }
    else
    {
        color *= ImageAtlas.SampleLevel(LinearSampler, input.uv, 0.0);
    }
    color.a *= AlphaMultiplier;
    // D3D9 alpha test, AlphaFunc Greater, AlphaRef 0, on the 8-bit alpha.
    if ((uint)round(saturate(color.a) * 255.0) <= 0u)
    {
        discard;
    }
    if (CacheMode == 3u)
    {
        // a draw into a layer (ui_DrawLayers): premultiplied, laid over the layer as the screen's blend would
        float4 c = saturate(color);
        return float4(c.rgb * c.a, c.a);
    }
    return color;
}
)hlsl";

    struct DrawConstants
    {
      VMatrix4 composite;
      float alphaMultiplier;
      std::uint32_t firstInstance;
      std::uint32_t firstShape;
      std::uint32_t cacheMode;
    };
    static_assert(sizeof(DrawConstants) % 16 == 0, "constant blocks are whole float4s");

    scfa::gal::Device* sDeviceOfResources = nullptr;

    /**
     * B8G8R8A8_UNORM (scfa/gal/backends/dxgi/DxgiFormats.cpp): the raster cache's texture.
     */
    constexpr int kCacheFormat = 2;

    /**
     * ui_DrawLayers: the layer laid over the screen on its tiles (64 pixels, x | y << 16), premultiplied.
     */
    constexpr char kLayerCompositeSource[] = R"hlsl(
cbuffer LayerConstants : register(b0)
{
    float4 View; // the viewport: left, top, width, height
};
StructuredBuffer<uint> Tiles : register(t0);
Texture2D<float4> Layer : register(t4);

float4 LayerVS(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID) : SV_Position
{
    static const float2 kCorner[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(1, 1), float2(0, 1), float2(0, 0) };
    const uint tile = Tiles[instanceId];
    const float2 origin = float2(tile & 0xFFFFu, tile >> 16) * 64.0;
    const float2 p = (origin + kCorner[vertexId] * 64.0 - View.xy) / View.zw;
    return float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
}

float4 LayerPS(float4 position : SV_Position) : SV_Target
{
    return Layer.Load(int3(position.xy, 0));
}
)hlsl";
    constexpr std::uint32_t kLayerMinQuads = 256u; // smaller draws are drawn directly
    constexpr std::uint32_t kLayerMaxTiles = 4096u;

    /**
     * The quads that cover a shape: one, one turned along a line, or four strips around a hollow frame's middle.
     */
    int ShapeQuads(
      const UiShapeQuad& shape,
      float (&xs)[4][4],
      float (&ys)[4][4]
    )
    {
      int count = 0;
      const auto AddRect = [&](const float l, const float t, const float r, const float b) {
        if (r > l && b > t) {
          const float x[4] = {l, r, r, l};
          const float y[4] = {t, t, b, b};
          std::copy(std::begin(x), std::end(x), xs[count]);
          std::copy(std::begin(y), std::end(y), ys[count]);
          ++count;
        }
      };
      if (shape.mOriented) {
        for (int corner = 0; corner < 4; ++corner) {
          xs[0][corner] = shape.mCorners[corner * 2];
          ys[0][corner] = shape.mCorners[corner * 2 + 1];
        }
        count = 1;
      } else if (shape.mHasHole) {
        // sharing edges, so no pixel is drawn twice or skipped
        const float* hole = shape.mHole;
        AddRect(shape.mLeft, shape.mTop, shape.mRight, hole[1]);
        AddRect(shape.mLeft, hole[3], shape.mRight, shape.mBottom);
        AddRect(shape.mLeft, hole[1], hole[0], hole[3]);
        AddRect(hole[2], hole[1], shape.mRight, hole[3]);
      } else {
        AddRect(shape.mLeft, shape.mTop, shape.mRight, shape.mBottom);
      }
      return count;
    }

    void AppendBytes(
      std::string& key,
      const void* data,
      const std::size_t bytes
    )
    {
      key.append(static_cast<const char*>(data), bytes);
    }

    void AppendFloat(
      std::string& key,
      const float value
    )
    {
      AppendBytes(key, &value, sizeof(value));
    }

    /**
     * Texels to the cache texture's clip space with the interface's own half-pixel offset (CD3DPrimBatcher::
     * SetToViewport): pixel centres fall the same way on the coordinates in both, so a piece's pixels map to texels.
     */
    VMatrix4 CacheComposite(
      const int side
    )
    {
      const float size = static_cast<float>(side);
      VMatrix4 m{};
      m.r[0].x = 2.0f / size;
      m.r[1].y = -2.0f / size;
      m.r[2].z = 1.0f;
      m.r[3].x = -1.0f - 1.0f / size;
      m.r[3].y = 1.0f + 1.0f / size;
      m.r[3].w = 1.0f;
      return m;
    }

    /**
     * Under `view` a piece has another size; where it falls on the pixels its key says already.
     */
    void AppendView(
      std::string& key,
      const UiRestingView& view
    )
    {
      if (view.scale != 1.0f) {
        AppendFloat(key, view.scale);
      }
    }
  } // namespace

  // The cache holds pieces at their screen size: not for one a transition is scaling or moving (the batcher's view
  // matrix, UiEffectBatch), which is worked out directly.
  std::optional<UiRestingView> MsdfTextGpuRenderer::CacheView(
    const CD3DPrimBatcher& batcher
  ) const
  {
    VMatrix4 expected = VMatrix4::Identity();
    if (std::memcmp(&batcher.mViewMatrix, &expected, sizeof(expected)) == 0) {
      return UiRestingView{};
    }
    const UiRestingView view{batcher.mViewMatrix.r[0].x, batcher.mViewMatrix.r[3].x, batcher.mViewMatrix.r[3].y};
    expected.r[0].x = view.scale;
    expected.r[1].y = view.scale;
    expected.r[3].x = view.x;
    expected.r[3].y = view.y;
    // the interface's own size (UI_PixelsPerUnit) moves nothing
    const bool rests = mViewRests || (view.scale == UI_PixelsPerUnit() && view.x == 0.0f && view.y == 0.0f);
    if (
      !rests || !ren_UiRasterCacheMoved || !(view.scale > 0.0f) ||
      std::memcmp(&batcher.mViewMatrix, &expected, sizeof(expected)) != 0
    ) {
      return std::nullopt;
    }
    return view;
  }

  void MsdfTextGpuRenderer::SetViewRests(
    const bool rests
  ) noexcept
  {
    mViewRests = rests;
  }

  /**
   * Added in our engine implementation: says what changed in a layered draw, to find what keeps a layer from standing.
   */
  int ui_LayerWhy = 0;

  TConVar<int> gTConVar_ui_LayerWhy(
    "ui_LayerWhy",
    "Interface check: logs the next N times a large interface draw differs from the last frame's (ui_DrawLayers): "
    "which part changed and the first quad that differs. It follows the first 8 large draws of a frame by their order, "
    "on one window. 0 (default) off.",
    &ui_LayerWhy
  );

  namespace
  {
    /**
     * ui_LayerWhy: one layered draw's inputs as they were the frame before.
     */
    struct LayerWas
    {
      std::vector<MsdfUiQuad> quads;
      std::vector<unsigned char> shapes;
      VMatrix4 composite{};
      float alpha = 0.0f;
      std::uint64_t generations[3] = {};
    };
    LayerWas sLayerWas[8];
  } // namespace

  bool ui_DrawLayers = true;

  TConVar<bool> gTConVar_ui_DrawLayers(
    "ui_DrawLayers",
    "Interface: 1 draws a large interface draw that is the same as the last frame's once into a layer and then lays "
    "that layer over the screen on the tiles it covers (the default); 0 draws every quad each frame.",
    &ui_DrawLayers
  );

  /**
   * Added in our engine implementation: a retained string's or picture's quads appended in one copy.
   */
  bool ui_BulkReplay = true;

  TConVar<bool> gTConVar_ui_BulkReplay(
    "ui_BulkReplay",
    "Interface: 1 appends a retained string's or picture's quads to the frame's list in one copy (the default); 0 "
    "one quad at a time. The same quads in the same order.",
    &ui_BulkReplay
  );

  bool ui_RetainedDraw = true;

  TConVar<bool> gTConVar_ui_RetainedDraw(
    "ui_RetainedDraw",
    "Interface: 1 (default) queues a control's vector pieces read from the raster cache again as they were while "
    "nothing they are made from changed; 0 works them out and looks them up every frame.",
    &ui_RetainedDraw
  );

  void MsdfTextGpuRenderer::BeginRetain(
    MsdfRetained& into,
    const CD3DPrimBatcher& batcher,
    const bool fromCache
  )
  {
    into.quads.clear();
    into.tickets.clear();
    into.valid = false;
    into.clipped = batcher.HasClipRect();
    into.clip = into.clipped ? batcher.GetClipRect() : scfa::Rect2f{};
    mRetaining = &into;
    const std::optional<UiRestingView> view = CacheView(batcher);
    into.view = view.value_or(UiRestingView{});
    // glyphs read the atlas page, not the raster cache
    mRetainCached = !fromCache || (ren_UiRasterCache && !mCacheFailed && view);
  }

  void MsdfTextGpuRenderer::EndRetain(
    const bool drawn
  )
  {
    if (mRetaining != nullptr) {
      mRetaining->valid = drawn && mRetainCached;
      if (mPiece.active) {
        mPiece.kept = mPiece.kept && mRetaining->valid;
        mPiece.tickets.insert(mPiece.tickets.end(), mRetaining->tickets.begin(), mRetaining->tickets.end());
      }
    }
    mRetaining = nullptr;
  }

  bool MsdfTextGpuRenderer::Replay(
    CD3DPrimBatcher& batcher,
    MsdfRetained& retained
  )
  {
    if (!retained.valid || !IsActive() || !TechniqueAllowsQuads() || !ren_UiRasterCache || mCacheFailed) {
      return false;
    }
    if (
      CacheView(batcher) != retained.view || batcher.HasClipRect() != retained.clipped ||
      (retained.clipped && std::memcmp(&batcher.GetClipRect(), &retained.clip, sizeof(retained.clip)) != 0)
    ) {
      return false;
    }
    for (const UiRasterCache::Ticket& ticket : retained.tickets) {
      if (!mCache.Touch(ticket)) {
        retained.valid = false;
        return false;
      }
    }
    if (mPiece.active) {
      mPiece.tickets.insert(mPiece.tickets.end(), retained.tickets.begin(), retained.tickets.end());
    }
    if (retained.quads.empty()) {
      return true; // clipped or culled away when recorded, and the clip is the same
    }
    // as QueueShape and QueuePicture: what the batcher holds came first, and one record lands in one flush
    if (!batcher.mVertices.empty()) {
      batcher.Flush();
    }
    if (mPending.size() + retained.quads.size() > kMaxPendingQuads) {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    }
    PrepareFor(batcher);
    PushRange(retained.quads);
    SCFA_PROFILE_COUNT("ui.retained.quads", static_cast<double>(retained.quads.size()));
    return true;
  }

  bool MsdfTextGpuRenderer::ReplayText(
    CD3DPrimBatcher& batcher,
    const std::shared_ptr<CD3DDynamicTextureSheet>& page,
    MsdfRetained& retained
  )
  {
    if (!retained.valid || !page || !IsActive()) {
      return false;
    }
    if (
      batcher.HasClipRect() != retained.clipped ||
      (retained.clipped && std::memcmp(&batcher.GetClipRect(), &retained.clip, sizeof(retained.clip)) != 0)
    ) {
      return false;
    }
    // as RenderMsdfText: the page bound, what the batcher holds drawn first, the batcher's matrices taken
    if (!BeginString(batcher, page)) {
      return false;
    }
    PushRange(retained.quads);
    PieceReads(page);
    SCFA_PROFILE_COUNT("ui.retained.strips", static_cast<double>(retained.quads.size()));
    return true;
  }

  void MsdfTextGpuRenderer::BeginPiece()
  {
    mPiece.active = true;
    mPiece.kept = true;
    mPiece.any = false;
    mPiece.first = 0u;
    mPiece.tickets.clear();
    mPiece.page.reset();
  }

  void MsdfTextGpuRenderer::EndPiece()
  {
    mPiece.active = false;
  }

  bool MsdfTextGpuRenderer::PieceKept() const
  {
    // a draw made since its first quad took the quads along
    return mPiece.kept && (!mPiece.any || mPiece.draw == mDrawNumber);
  }

  bool MsdfTextGpuRenderer::AppendPiece(
    MsdfKeptQuads& into
  ) const
  {
    if (mPiece.any && !into.quads.empty() && into.draw != mPiece.draw) {
      return false;
    }
    if (mPiece.page) {
      if (into.page && into.page != mPiece.page) {
        return false;
      }
      if (!into.page) {
        CD3DDynamicTextureSheet::TextureHandle texture;
        (void)mPiece.page->GetTexture(texture);
        into.page = mPiece.page;
        into.pageTexture = texture.get();
      }
    }
    if (mPiece.any) {
      into.draw = mPiece.draw;
      into.quads.insert(into.quads.end(), mPending.begin() + static_cast<std::ptrdiff_t>(mPiece.first), mPending.end());
    }
    into.tickets.insert(into.tickets.end(), mPiece.tickets.begin(), mPiece.tickets.end());
    return true;
  }

  bool MsdfTextGpuRenderer::PieceMatches(
    const MsdfKeptQuads& kept,
    std::size_t& at
  ) const
  {
    const std::size_t count = mPiece.any ? mPending.size() - mPiece.first : 0u;
    if (at + count > kept.quads.size()) {
      return false;
    }
    if (count != 0u && std::memcmp(&kept.quads[at], &mPending[mPiece.first], count * sizeof(MsdfUiQuad)) != 0) {
      return false;
    }
    at += count;
    return true;
  }

  void MsdfTextGpuRenderer::PieceNotKept()
  {
    mPiece.kept = false;
  }

  void MsdfTextGpuRenderer::PieceReads(
    const std::shared_ptr<CD3DDynamicTextureSheet>& page
  )
  {
    if (!mPiece.active || !page) {
      return;
    }
    mPiece.kept = mPiece.kept && (!mPiece.page || mPiece.page == page);
    mPiece.page = page;
  }

  bool MsdfTextGpuRenderer::KeptUsable(
    CD3DPrimBatcher& batcher,
    const MsdfKeptQuads& kept
  )
  {
    // TechniqueAllowsQuads: the interface's technique, the one the text's own check asks for too
    // blocks are noted under the interface's own view alone (CMauiFrame.cpp), and DrawSwitches says its size
    if (
      !IsActive() || !TechniqueAllowsQuads() || !ren_UiRasterCache || mCacheFailed ||
      CacheView(batcher) != UiRestingView{UI_PixelsPerUnit(), 0.0f, 0.0f}
    ) {
      return false;
    }
    if (kept.page) {
      CD3DDynamicTextureSheet::TextureHandle texture;
      (void)kept.page->GetTexture(texture);
      if (texture.get() == nullptr || texture.get() != kept.pageTexture) {
        return false; // a new device made the page anew
      }
    }
    for (const UiRasterCache::Ticket& ticket : kept.tickets) {
      if (!mCache.Touch(ticket)) {
        return false;
      }
    }
    return true;
  }

  void MsdfTextGpuRenderer::QueueKept(
    CD3DPrimBatcher& batcher,
    const MsdfKeptQuads& kept
  )
  {
    if (kept.quads.empty()) {
      return;
    }
    if (!batcher.mVertices.empty()) {
      batcher.Flush(); // it holds what was drawn before
    }
    if (kept.page && mPage.get() != kept.pageTexture) {
      SCFA_PROFILE_COUNT("msdf.flush.switch", 1);
      Flush();
      CD3DDynamicTextureSheet::TextureHandle texture;
      (void)kept.page->GetTexture(texture);
      mPage = texture;
    }
    if (mPending.size() + kept.quads.size() > kMaxPendingQuads) {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    }
    PrepareFor(batcher);
    PushRange(kept.quads);
  }

  std::uint64_t MsdfTextGpuRenderer::KeptSwitches()
  {
    std::uint64_t hash = 1469598103934665603ULL;
    const auto mix = [&hash](const std::uint64_t value) {
      hash = (hash ^ value) * 1099511628211ULL;
    };
    for (const bool value : {
           ren_UiShapeRowCache,
           ren_UiShapeMergeMiddles,
           ren_UiShapeStripCache,
           ren_UiShapeInterior,
           ren_UiSvgPictures,
           ren_GpuUiQuads,
           ren_GpuUiRgbaQuads,
           ren_UiShapeStacks,
           ren_UiRasterCache,
           ren_UiRgbaAtlas,
           ui_RetainedDraw,
         }) {
      mix(value ? 1u : 0u);
    }
    mix(static_cast<std::uint32_t>(ren_GpuText));
    mix(CD3DFont::DrawSwitches());
    mix(UI_VecPackGeneration());
    mix(std::bit_cast<std::uint32_t>(UiShapeGlobalScale()));
    return hash;
  }

  namespace
  {
    int gUiDrawIndex = 0; // render profile: the interface draws made this frame (main thread)

    /**
     * Added in our engine implementation (ren_HdrBeginUi): says where the head is drawn into while it lives.
     */
    class PlacedDraws
    {
    public:
      PlacedDraws(
        const VMatrix4& composite,
        const std::vector<MsdfUiQuad>& quads,
        const std::uint32_t cacheMode
      )
        // The draws into a layer are part of the one laid over the head.
        : mNotes(ren_HdrBeginUi != 0 && cacheMode != 3u && HeadDraws::Get().Watching())
      {
        if (!mNotes) {
          return;
        }
        mBefore = scfa::gal::PendingDrawStatistics().drawCalls;
        if (cacheMode != 0u) {
          return; // into the raster cache: no pixel of the head
        }
        moho::math::Vector2i position{};
        moho::math::Vector2i size{};
        float nearest = 0.0f;
        float farthest = 1.0f;
        D3D_GetDevice()->GetView(&position, &size, &nearest, &farthest);
        const ScreenRect view{position.x, position.y, position.x + size.x, position.y + size.y};
        mRect = QuadsCover(&composite.r[0].x, quads.data(), quads.size(), view);
      }

      ~PlacedDraws()
      {
        if (mNotes) {
          HeadDraws::Get().Note(scfa::gal::PendingDrawStatistics().drawCalls - mBefore, mRect);
        }
      }

      PlacedDraws(const PlacedDraws&) = delete;
      PlacedDraws& operator=(const PlacedDraws&) = delete;

    private:
      bool mNotes = false;
      std::uint32_t mBefore = 0U;
      ScreenRect mRect{};
    };
  } // namespace

  MsdfTextGpuRenderer& MsdfTextGpuRenderer::Get()
  {
    static MsdfTextGpuRenderer sRenderer;
    return sRenderer;
  }

  bool MsdfTextGpuRenderer::IsActive()
  {
    if (!GpuPathEnabled(ren_GpuText, scfa::gal::kGpuPathMsdfText, scfa::gal::kGpuFeatureVertexPulling)) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (mInitialized && device != sDeviceOfResources) {
      // A new device: everything built on the old one is gone, and so is what was pending.
      *this = MsdfTextGpuRenderer();
      gMsdfTextPending = false;
    }
    if (!mInitialized) {
      mInitialized = true;
      sDeviceOfResources = device;
      if ((device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0u) {
        static const std::string source = std::string(kUiShapeHlsl) + kUiVecHlsl + kMsdfTextShaderSource;
        scfa::gal::GpuProgramDesc desc{};
        desc.name = "MsdfText";
        desc.source = source.c_str();
        desc.sourceBytes = source.size();
        desc.vertexEntry = "MsdfTextVS";
        desc.pixelEntry = "MsdfTextPS";
        desc.blend = scfa::gal::GpuBlend::AlphaBlend;
        desc.colorWriteMask = 0x07u;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullBackFaces = false;
        desc.sampler = scfa::gal::GpuSampler::LinearClamp;
        mProgram = device->CreateGpuProgram(desc);
        // without the shapes' and pictures' own shading, for draws that have none worked out directly (text,
        // images and the raster cache): far fewer registers per pixel
        static const std::string slim = std::string("#define SCFA_UI_SLIM 1\n") + source;
        desc.name = "MsdfTextSlim";
        desc.source = slim.c_str();
        desc.sourceBytes = slim.size();
        mSlimProgram = device->CreateGpuProgram(desc);
        // without the pictures' shading, for draws that work shapes out but no picture: the pictures' code needs the
        // most registers, and shapes drawn with it ran fewer pixels at once
        static const std::string shapes = std::string("#define SCFA_UI_NO_PICTURES 1\n") + source;
        desc.name = "MsdfTextShapes";
        desc.source = shapes.c_str();
        desc.sourceBytes = shapes.size();
        mShapesProgram = device->CreateGpuProgram(desc);
        // the raster cache's: the shaders' CacheMode output written as it is, alpha too
        desc.name = "MsdfTextCache";
        desc.source = source.c_str();
        desc.sourceBytes = source.size();
        desc.blend = scfa::gal::GpuBlend::Opaque;
        desc.colorWriteMask = 0x0Fu;
        mCacheProgram = device->CreateGpuProgram(desc);
        // a stack's layers over each other in the cache, their colour premultiplied (CacheMode 2)
        desc.name = "MsdfTextCacheStack";
        desc.blend = scfa::gal::GpuBlend::PremultipliedOver;
        mCacheStackProgram = device->CreateGpuProgram(desc);
        // ui_DrawLayers: the screen's programs drawing premultiplied into a layer (CacheMode 3), alpha too
        desc.name = "MsdfTextLayer";
        mLayerProgram = device->CreateGpuProgram(desc);
        desc.name = "MsdfTextLayerSlim";
        desc.source = slim.c_str();
        desc.sourceBytes = slim.size();
        mLayerSlimProgram = device->CreateGpuProgram(desc);
        desc.name = "MsdfTextLayerShapes";
        desc.source = shapes.c_str();
        desc.sourceBytes = shapes.size();
        mLayerShapesProgram = device->CreateGpuProgram(desc);
        // a layer laid over the screen, tile by tile
        desc.name = "UiLayerComposite";
        desc.source = kLayerCompositeSource;
        desc.sourceBytes = sizeof(kLayerCompositeSource) - 1u;
        desc.vertexEntry = "LayerVS";
        desc.pixelEntry = "LayerPS";
        desc.colorWriteMask = 0x07u;
        desc.sampler = scfa::gal::GpuSampler::PointClamp;
        mLayerCompositeProgram = device->CreateGpuProgram(desc);

        scfa::gal::GpuBufferDesc bufferDesc{};
        bufferDesc.name = "MsdfUiQuads";
        bufferDesc.stride = sizeof(MsdfUiQuad);
        bufferDesc.capacity = kBufferQuads;
        // written each flush into the ring's next range, read in place: no copy and wait before every draw
        bufferDesc.cpuStreamed = ren_UiStreamBuffers;
        mBuffer = device->CreateGpuBuffer(bufferDesc);

        scfa::gal::GpuBufferDesc shapeDesc{};
        shapeDesc.name = "UiShapes";
        shapeDesc.stride = sizeof(UiShapeGpu);
        shapeDesc.capacity = kBufferShapes;
        shapeDesc.cpuStreamed = ren_UiStreamBuffers;
        mStreamed = ren_UiStreamBuffers;
        mShapeBuffer = device->CreateGpuBuffer(shapeDesc);

        scfa::gal::GpuBufferDesc standInDesc{};
        standInDesc.name = "UiVecStandIn";
        standInDesc.stride = sizeof(std::uint32_t);
        standInDesc.capacity = 8u;
        mVecStandIn = device->CreateGpuBuffer(standInDesc);
        if (mVecStandIn != nullptr) {
          const std::uint32_t empty[8] = {};
          device->UpdateGpuBuffer(*mVecStandIn, 0u, 8u, empty);
        }
      }
      mSupported = mProgram != nullptr && mBuffer != nullptr && mShapeBuffer != nullptr && mVecStandIn != nullptr;
      if (mSupported) {
        scfa::Logf("MSDF text: GPU-instanced path (ren_GpuText)");
      }
    }
    return mSupported;
  }

  void MsdfTextGpuRenderer::PrepareFor(
    CD3DPrimBatcher& batcher
  )
  {
    if (!mPending.empty() && (mBatcher != &batcher || mAlphaMultiplier != batcher.mAlphaMultiplier)) {
      SCFA_PROFILE_COUNT("msdf.flush.switch", 1);
      Flush();
    }
    if (mPending.empty()) {
      // The batcher's matrix setters flush what's pending, so these hold for everything added until then.
      mBatcher = &batcher;
      mComposite = VMatrix4::Multiply(batcher.mViewMatrix, batcher.mProjectionMatrix);
      mAlphaMultiplier = batcher.mAlphaMultiplier;
    }
  }

  void MsdfTextGpuRenderer::Push(
    const MsdfUiQuad& quad
  )
  {
    if (mPending.size() >= kMaxPendingQuads) {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    }
    if (mPiece.active && !mPiece.any) {
      mPiece.any = true;
      mPiece.first = mPending.size();
      mPiece.draw = mDrawNumber;
    }
    mPending.push_back(quad);
    if (mRetaining != nullptr) {
      mRetaining->quads.push_back(quad);
    }
    gMsdfTextPending = true;
  }

  void MsdfTextGpuRenderer::PushRange(
    const std::vector<MsdfUiQuad>& quads
  )
  {
    // Added in our engine implementation (ui_BulkReplay): a retained string's or picture's quads in one copy, the cap
    // checked once; the same quads in the same order, flushed at the same quad as quad by quad.
    if (!ui_BulkReplay || quads.size() > kMaxPendingQuads) {
      for (const MsdfUiQuad& quad : quads) {
        Push(quad);
      }
      return;
    }
    if (quads.empty()) {
      return;
    }
    if (mPiece.active && !mPiece.any) {
      mPiece.any = true;
      mPiece.first = mPending.size();
      mPiece.draw = mDrawNumber;
    }
    AppendCapped(mPending, std::span<const MsdfUiQuad>(quads), kMaxPendingQuads, [this] {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    });
    if (mRetaining != nullptr) {
      mRetaining->quads.insert(mRetaining->quads.end(), quads.begin(), quads.end());
    }
    gMsdfTextPending = true;
  }

  bool MsdfTextGpuRenderer::BeginString(
    CD3DPrimBatcher& batcher,
    const std::shared_ptr<CD3DDynamicTextureSheet>& page
  )
  {
    ID3DTextureSheet::TextureHandle texture;
    (void)page->GetTexture(texture);
    if (texture.get() == nullptr) {
      return false;
    }

    // Quads in the batcher came after the pending ones, and its Flush draws those first. With no quads
    // the pending ones stay, so neighbouring strings merge.
    if (!batcher.mVertices.empty()) {
      batcher.Flush();
    }
    if (mPage.get() != texture.get()) {
      SCFA_PROFILE_COUNT("msdf.flush.switch", 1);
      Flush(); // a device reset made a new page
      mPage = texture;
    }
    PrepareFor(batcher);
    return true;
  }

  void MsdfTextGpuRenderer::QueueGlyphStrip(
    const SMsdfGlyphGeometry& geometry,
    const SMsdfGlyphStrip& strip,
    const std::uint32_t color,
    const float depth,
    const float pixelRange
  )
  {
    const MsdfUiQuad quad{
      {geometry.mLeft, geometry.mRight, geometry.mRight, geometry.mLeft},
      {strip.mTop, strip.mTop, strip.mBottom, strip.mBottom},
      {geometry.mU0, geometry.mU1, geometry.mU1, geometry.mU0},
      {strip.mV0, strip.mV0, strip.mV1, strip.mV1},
      {color, color, color, color},
      depth,
      pixelRange,
    };
    Push(quad);
  }

  bool MsdfTextGpuRenderer::QueueImageQuad(
    CD3DPrimBatcher& batcher,
    const CD3DPrimBatcher::Vertex& topLeft,
    const CD3DPrimBatcher::Vertex& topRight,
    const CD3DPrimBatcher::Vertex& bottomRight,
    const CD3DPrimBatcher::Vertex& bottomLeft
  )
  {
    if (!ren_GpuUiQuads) {
      return false;
    }
    // The record holds one Z: a world quad lying on the ground (a build footprint) would flatten to nothing.
    if (topLeft.mZ != topRight.mZ || topLeft.mZ != bottomRight.mZ || topLeft.mZ != bottomLeft.mZ) {
      return false;
    }
    if (!TechniqueAllowsQuads()) {
      return false;
    }

    // Changed in our engine implementation: the BC3 atlas (no sheet bound) or the uncompressed pictures' atlas.
    const bool rgba = batcher.mDynamicTexSheet != nullptr;
    if (
      rgba &&
      (!ren_GpuUiRgbaQuads || !batcher.mRgbaAtlas || batcher.mDynamicTexSheet != batcher.mRgbaAtlas->mDynTexSheet)
    ) {
      return false;
    }

    PrepareFor(batcher);
    MsdfUiQuad quad;
    quad.mKind = rgba ? 5u : 0u;
    const CD3DPrimBatcher::Vertex* const corners[4] = {&topLeft, &topRight, &bottomRight, &bottomLeft};
    for (int corner = 0; corner < 4; ++corner) {
      const CD3DPrimBatcher::Vertex& vertex = *corners[corner];
      quad.mX[corner] = vertex.mX;
      quad.mY[corner] = vertex.mY;
      quad.mU[corner] = batcher.mP2x + batcher.mP1x * vertex.mU;
      quad.mV[corner] = batcher.mP2y + batcher.mP1y * vertex.mV;
      quad.mColor[corner] = vertex.mColor;
    }
    quad.mZ = topLeft.mZ;
    Push(quad);
    return true;
  }

  bool MsdfTextGpuRenderer::TechniqueAllowsQuads()
  {
    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const effect = device != nullptr ? device->GetCurEffect() : nullptr;
    if (effect == nullptr) {
      return false;
    }
    if (mCheckedTechnique.get() != effect->mCurrentTechnique.get()) {
      mCheckedTechnique = effect->mCurrentTechnique;
      mCheckedTechniqueAllowsQuads = mCheckedTechnique && IsActive() &&
        std::strcmp(effect->mName.c_str(), "primbatcher") == 0 &&
        std::strcmp(mCheckedTechnique->GetName()->c_str(), kUiTechnique) == 0;
    }
    return mCheckedTechniqueAllowsQuads;
  }

  bool MsdfTextGpuRenderer::QueueShapeStack(
    CD3DPrimBatcher& batcher,
    const UiShapeQuad* const layers,
    const std::size_t count,
    const std::uint32_t color
  )
  {
    const std::optional<UiRestingView> resting = CacheView(batcher);
    if (
      !ren_UiShapeStacks || count < 2u || !IsActive() || !TechniqueAllowsQuads() || !ren_UiRasterCache ||
      mCacheFailed || mCacheStackProgram == nullptr || !resting
    ) {
      return false;
    }
    const UiRestingView& view = *resting;
    // every layer's quads and their bounds, all together
    float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
    bool any = false;
    for (std::size_t i = 0; i < count; ++i) {
      if (layers[i].mOriented) {
        return false;
      }
      float xs[4][4];
      float ys[4][4];
      const int quads = ShapeQuads(layers[i], xs, ys);
      for (int q = 0; q < quads; ++q) {
        for (int corner = 0; corner < 4; ++corner) {
          minX = any ? std::min(minX, xs[q][corner]) : xs[q][corner];
          maxX = any ? std::max(maxX, xs[q][corner]) : xs[q][corner];
          minY = any ? std::min(minY, ys[q][corner]) : ys[q][corner];
          maxY = any ? std::max(maxY, ys[q][corner]) : ys[q][corner];
          any = true;
        }
      }
    }
    if (!any) {
      return false;
    }
    const float originX = std::floor(view.X(minX));
    const float originY = std::floor(view.Y(minY));
    const float right = std::ceil(view.X(maxX));
    const float bottom = std::ceil(view.Y(maxY));
    const int w = static_cast<int>(right - originX);
    const int h = static_cast<int>(bottom - originY);
    if (!mCache.Fits(w, h)) {
      return false;
    }
    // named by every layer as the shader reads it and where it falls against whole pixels
    mPieceKey.assign(1, 'k');
    for (std::size_t i = 0; i < count; ++i) {
      AppendBytes(mPieceKey, &layers[i].mShape, sizeof(layers[i].mShape));
      AppendFloat(mPieceKey, view.X(layers[i].mLeft) - originX);
      AppendFloat(mPieceKey, view.Y(layers[i].mTop) - originY);
      AppendFloat(mPieceKey, view.X(layers[i].mRight) - originX);
      AppendFloat(mPieceKey, view.Y(layers[i].mBottom) - originY);
    }
    AppendView(mPieceKey, view);
    UiRasterCache::Slot slot;
    UiRasterCache::Ticket ticket;
    bool queue = false;
    const bool cached = mCache.Find(mPieceKey, w, h, slot, queue, mRetaining != nullptr ? &ticket : nullptr);
    if (!cached) {
      if (queue) {
        CacheJob job;
        job.stack = true;
        job.stackFirst = static_cast<std::uint32_t>(mStackLayers.size());
        job.stackCount = static_cast<std::uint32_t>(count);
        job.originX = originX;
        job.originY = originY;
        job.view = view;
        mStackLayers.insert(mStackLayers.end(), layers, layers + count);
        mCache.QueueDraw(mPieceKey, static_cast<std::uint32_t>(mCacheJobs.size()));
        mCacheJobs.push_back(job);
      }
      return false; // this time layer by layer, as they come
    }
    if (mRetaining != nullptr) {
      mRetaining->tickets.push_back(ticket);
    }
    if (!batcher.mVertices.empty()) {
      batcher.Flush();
    }
    if (mPending.size() + 1u > kMaxPendingQuads) {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    }
    PrepareFor(batcher);
    const float texel = 1.0f / static_cast<float>(mCache.Side());
    const float xs[4] = {originX, right, right, originX};
    const float ys[4] = {originY, originY, bottom, bottom};
    MsdfUiQuad quad;
    for (int corner = 0; corner < 4; ++corner) {
      // whole pixels of the screen, from where the view brings them there
      quad.mX[corner] = (xs[corner] - view.x) / view.scale;
      quad.mY[corner] = (ys[corner] - view.y) / view.scale;
      quad.mU[corner] = (xs[corner] - originX + static_cast<float>(slot.x)) * texel;
      quad.mV[corner] = (ys[corner] - originY + static_cast<float>(slot.y)) * texel;
      quad.mColor[corner] = color;
    }
    quad.mKind = 9u;
    quad.mShape = 0u;
    if (!batcher.HasClipRect() || ClipMsdfQuad(quad, batcher.GetClipRect())) {
      Push(quad);
    }
    SCFA_PROFILE_COUNT("ui.cache.stacks", 1);
    SCFA_PROFILE_COUNT("ui.cache.stacklayers", count);
    return true;
  }

  bool MsdfTextGpuRenderer::QueueShape(
    CD3DPrimBatcher& batcher,
    const UiShapeQuad& shape,
    const std::uint32_t color,
    const float* middle,
    const UiShapeQuad* const under
  )
  {
    if (!IsActive() || !TechniqueAllowsQuads()) {
      return false;
    }
    float xs[4][4];
    float ys[4][4];
    int quads = ShapeQuads(shape, xs, ys);
    // culled by the batcher's clip rectangle: done, so DrawShapeLayers doesn't fall back to pictures
    bool shown = quads != 0 && !batcher.HasClipRect();
    for (int q = 0; q < quads && !shown; ++q) {
      MsdfUiQuad probe;
      for (int corner = 0; corner < 4; ++corner) {
        probe.mX[corner] = xs[q][corner];
        probe.mY[corner] = ys[q][corner];
      }
      shown = ClipMsdfQuad(probe, batcher.GetClipRect());
    }
    if (!shown) {
      return true;
    }
    // Quads in the batcher came first, and its Flush draws the pending list before them.
    if (!batcher.mVertices.empty()) {
      batcher.Flush();
    }
    // up to five quads for one shape (a box's middle and four strips): all in the same flush as the shapes they read
    if (mPending.size() + 5u > kMaxPendingQuads || mPendingShapes.size() + 2u > kMaxPendingShapes) {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    }
    PrepareFor(batcher);
    float minX = xs[0][0], minY = ys[0][0], maxX = minX, maxY = minY;
    float area = 0.0f; // the screen area the pixel shader runs over
    for (int q = 0; q < quads; ++q) {
      for (int corner = 0; corner < 4; ++corner) {
        minX = std::min(minX, xs[q][corner]);
        maxX = std::max(maxX, xs[q][corner]);
        minY = std::min(minY, ys[q][corner]);
        maxY = std::max(maxY, ys[q][corner]);
      }
      // half the cross product of the diagonals: any quad's area, turned or not
      area +=
        0.5f * std::fabs((xs[q][2] - xs[q][0]) * (ys[q][3] - ys[q][1]) - (xs[q][3] - xs[q][1]) * (ys[q][2] - ys[q][0]));
    }
    const std::optional<UiRestingView> resting = CacheView(batcher);
    const UiRestingView view = resting.value_or(UiRestingView{});
    const float originX = std::floor(view.X(minX));
    const float originY = std::floor(view.Y(minY));

    // The raster cache: the shape as the shader reads it and where its quads fall against whole pixels name it.
    UiRasterCache::Slot slot;
    UiRasterCache::Ticket ticket;
    bool queue = false;
    bool cached = false;
    const int w = static_cast<int>(std::ceil(view.X(maxX)) - originX);
    const int h = static_cast<int>(std::ceil(view.Y(maxY)) - originY);
    const bool cacheable = ren_UiRasterCache && !mCacheFailed && resting;
    if (cacheable) {
      mCacheKey.assign(1, 's');
      AppendBytes(mCacheKey, &shape.mShape, sizeof(shape.mShape));
      AppendFloat(mCacheKey, view.X(shape.mLeft) - originX);
      AppendFloat(mCacheKey, view.Y(shape.mTop) - originY);
      for (int q = 0; q < quads; ++q) {
        for (int corner = 0; corner < 4; ++corner) {
          AppendFloat(mCacheKey, view.X(xs[q][corner]) - originX);
          AppendFloat(mCacheKey, view.Y(ys[q][corner]) - originY);
        }
      }
      AppendView(mCacheKey, view);
      cached = mCache.Find(mCacheKey, w, h, slot, queue, mRetaining != nullptr ? &ticket : nullptr);
    }
    if (mRetaining != nullptr) {
      if (cached) {
        mRetaining->tickets.push_back(ticket);
      } else {
        mRetainCached = false;
      }
    }

    const auto shapeIndex = static_cast<std::uint32_t>(mPendingShapes.size());
    const float texel = 1.0f / static_cast<float>(mCache.Side());
    // Worked out here, a filled box's middle is shaded by the shader's short interior path and its border strips by
    // the whole one (UiShapeQuad::mInterior), the same pixels both ways.
    // a middle given by the caller is shared with another box (UiShapeMergeMiddle): never one kept whole
    if (middle != nullptr) {
      cached = false;
    }
    const bool interior = middle != nullptr ||
      (!cached && ren_UiShapeInterior && shape.mHasInterior && !shape.mOriented && !shape.mHasHole);
    bool middleCached = false; // the middle read from the cache's rows: no shape record needed for it
    bool middleDirect = false; // the middle worked out here
    if (interior) {
      const bool drawMiddle = middle == nullptr || under != nullptr; // else the box above draws it
      if (middle == nullptr) {
        middle = shape.mInterior;
      }
      int strips = 0;
      const auto AddStrip = [&](const float l, const float t, const float r, const float b) {
        if (r > l && b > t) {
          const float x[4] = {l, r, r, l};
          const float y[4] = {t, t, b, b};
          std::copy(std::begin(x), std::end(x), xs[strips]);
          std::copy(std::begin(y), std::end(y), ys[strips]);
          ++strips;
        }
      };
      // sharing edges, so no pixel is drawn twice or skipped
      AddStrip(shape.mLeft, shape.mTop, shape.mRight, middle[1]);
      AddStrip(shape.mLeft, middle[3], shape.mRight, shape.mBottom);
      AddStrip(shape.mLeft, middle[1], middle[0], middle[3]);
      AddStrip(middle[2], middle[1], shape.mRight, middle[3]);
      quads = strips;
      MsdfUiQuad inner;
      const float x[4] = {middle[0], middle[2], middle[2], middle[0]};
      const float y[4] = {middle[1], middle[1], middle[3], middle[3]};
      for (int corner = 0; corner < 4; ++corner) {
        inner.mX[corner] = x[corner];
        inner.mY[corner] = y[corner];
        inner.mU[corner] = x[corner] - shape.mLeft;
        inner.mV[corner] = y[corner] - shape.mTop;
        inner.mColor[corner] = color;
      }
      inner.mKind = under != nullptr ? 8u : 7u;
      inner.mShape = shapeIndex;
      // The middle changes only down the box (UiShapeInteriorShade reads the row alone): one texel per row in the
      // raster cache, stretched across. Two boxes' middles only at full opacity, as the control's alpha enters their
      // blend.
      if (drawMiddle && ren_UiShapeRowCache && cacheable && (under == nullptr || (color >> 24) == 0xFFu)) {
        const float rowTop = std::floor(view.Y(middle[1]));
        const int rowLen = static_cast<int>(std::ceil(view.Y(middle[3])) - rowTop);
        mPieceKey.assign(1, 'r');
        AppendBytes(mPieceKey, &shape.mShape, sizeof(shape.mShape));
        AppendFloat(mPieceKey, view.Y(shape.mTop) - rowTop);
        if (under != nullptr) {
          AppendBytes(mPieceKey, &under->mShape, sizeof(under->mShape));
          AppendFloat(mPieceKey, view.Y(under->mTop) - rowTop);
        }
        AppendFloat(mPieceKey, view.Y(middle[1]) - rowTop);
        AppendFloat(mPieceKey, view.Y(middle[3]) - rowTop);
        AppendView(mPieceKey, view);
        UiRasterCache::Slot rowSlot;
        bool rowQueue = false;
        if (mCache.Find(mPieceKey, rowLen, 1, rowSlot, rowQueue)) {
          // a pixel's row centre falls on its texel's centre; every column reads the same texel row
          for (int corner = 0; corner < 4; ++corner) {
            inner.mU[corner] = (view.Y(y[corner]) - rowTop + static_cast<float>(rowSlot.x)) * texel;
            inner.mV[corner] = (static_cast<float>(rowSlot.y) + 0.5f) * texel;
          }
          inner.mKind = 3u;
          middleCached = true;
          SCFA_PROFILE_COUNT("ui.cache.rows", 1);
        } else if (rowQueue) {
          CacheJob job;
          job.shape = shape;
          job.row = true;
          job.hasUnder = under != nullptr;
          if (under != nullptr) {
            job.under = *under;
          }
          job.view = view;
          job.rowTop = rowTop;
          job.rowU = 0.5f * (middle[0] + middle[2]) - shape.mLeft;
          job.rowLen = rowLen;
          mCache.QueueDraw(mPieceKey, static_cast<std::uint32_t>(mCacheJobs.size()));
          mCacheJobs.push_back(job);
        }
      }
      if (drawMiddle && (!batcher.HasClipRect() || ClipMsdfQuad(inner, batcher.GetClipRect()))) {
        Push(inner);
      }
      if (drawMiddle && !middleCached) {
        middleDirect = true;
        SCFA_PROFILE_COUNT("ui.shapes.interiorpixels", (middle[2] - middle[0]) * (middle[3] - middle[1]));
      }
      if (under != nullptr) {
        SCFA_PROFILE_COUNT("ui.shapes.mergedpixels", (middle[2] - middle[0]) * (middle[3] - middle[1]));
      }
    }
    // A box too large to keep whole keeps its border strips, each a piece of its own named like a whole shape: a
    // filled box's around its middle, a hollow one's around its hole.
    bool fromCache[4] = {cached, cached, cached, cached};
    UiRasterCache::Slot slots[4] = {slot, slot, slot, slot};
    float pieceX[4] = {originX, originX, originX, originX};
    float pieceY[4] = {originY, originY, originY, originY};
    const bool inStrips = interior || (shape.mHasHole && !shape.mOriented && !cached);
    if (inStrips && ren_UiShapeStripCache && cacheable && !mCache.Fits(w, h)) {
      for (int q = 0; q < quads; ++q) {
        // the strips are axis-aligned rectangles: corner 0 the top left, corner 2 the bottom right
        pieceX[q] = std::floor(view.X(xs[q][0]));
        pieceY[q] = std::floor(view.Y(ys[q][0]));
        mPieceKey.assign(1, 'b');
        AppendBytes(mPieceKey, &shape.mShape, sizeof(shape.mShape));
        AppendFloat(mPieceKey, view.X(shape.mLeft) - pieceX[q]);
        AppendFloat(mPieceKey, view.Y(shape.mTop) - pieceY[q]);
        for (int corner = 0; corner < 4; ++corner) {
          AppendFloat(mPieceKey, view.X(xs[q][corner]) - pieceX[q]);
          AppendFloat(mPieceKey, view.Y(ys[q][corner]) - pieceY[q]);
        }
        AppendView(mPieceKey, view);
        const int sw = static_cast<int>(std::ceil(view.X(xs[q][2])) - pieceX[q]);
        const int sh = static_cast<int>(std::ceil(view.Y(ys[q][2])) - pieceY[q]);
        bool stripQueue = false;
        fromCache[q] = mCache.Find(mPieceKey, sw, sh, slots[q], stripQueue);
        if (fromCache[q]) {
          SCFA_PROFILE_COUNT("ui.cache.strips", 1);
          SCFA_PROFILE_COUNT("ui.cache.strippixels", (xs[q][2] - xs[q][0]) * (ys[q][2] - ys[q][0]));
        } else if (stripQueue) {
          CacheJob job;
          job.shape = shape;
          job.color = color;
          job.originX = pieceX[q];
          job.originY = pieceY[q];
          job.view = view;
          job.strip = true;
          job.rect[0] = xs[q][0];
          job.rect[1] = ys[q][0];
          job.rect[2] = xs[q][2];
          job.rect[3] = ys[q][2];
          mCache.QueueDraw(mPieceKey, static_cast<std::uint32_t>(mCacheJobs.size()));
          mCacheJobs.push_back(job);
        }
      }
    }
    for (int q = 0; q < quads; ++q) {
      MsdfUiQuad quad;
      for (int corner = 0; corner < 4; ++corner) {
        quad.mX[corner] = xs[q][corner];
        quad.mY[corner] = ys[q][corner];
        if (fromCache[q]) {
          // the same pixel of the piece in the cache, whole texels away: both passes put a pixel's centre half way
          // across a coordinate (CacheComposite), as a texel's is
          quad.mU[corner] = (view.X(xs[q][corner]) - pieceX[q] + static_cast<float>(slots[q].x)) * texel;
          quad.mV[corner] = (view.Y(ys[q][corner]) - pieceY[q] + static_cast<float>(slots[q].y)) * texel;
        } else {
          quad.mU[corner] = xs[q][corner] - shape.mLeft;
          quad.mV[corner] = ys[q][corner] - shape.mTop;
        }
        quad.mColor[corner] = color;
      }
      quad.mKind = fromCache[q] ? 3u : 1u;
      quad.mShape = shapeIndex;
      // cut to the clip rectangle, its uv with it (both the shape's and the cache's are linear in the position)
      if (!batcher.HasClipRect() || ClipMsdfQuad(quad, batcher.GetClipRect())) {
        Push(quad);
      }
    }
    if (cached) {
      SCFA_PROFILE_COUNT("ui.cache.hits", 1);
      return true;
    }
    // every quad read from the cache (strips and the middle's rows): no shape record, and the draw needs no shape code
    bool anyDirect = middleDirect;
    for (int q = 0; q < quads; ++q) {
      anyDirect = anyDirect || !fromCache[q];
    }
    if (!anyDirect) {
      SCFA_PROFILE_COUNT("ui.cache.wholeboxes", 1);
      return true;
    }
    mPendingShapes.push_back(shape.mShape);
    if (under != nullptr && middleDirect) {
      // the box under it, read in this box's local pixels: its origin moved by the difference of their corners
      UiShapeGpu lower = under->mShape;
      lower.mOriginX += under->mLeft - shape.mLeft;
      lower.mOriginY += under->mTop - shape.mTop;
      mPendingShapes.push_back(lower);
    }
    mPendingDirect = true;
    // SCFA_GPU_PROFILE: the area worked out directly (overdraw included), lines apart
    SCFA_PROFILE_COUNT("ui.shapes.pixels", area);
    if ((shape.mShape.mKind & 255u) == static_cast<std::uint32_t>(UiShapeKind::Line)) {
      SCFA_PROFILE_COUNT("ui.shapes.linepixels", area);
    }
    if (ren_UiCacheTrace > 0) {
      --ren_UiCacheTrace;
      const UiShapeGpu& s = shape.mShape;
      scfa::Logf(
        "UIR cachemiss frame=%u queue=%d rest=%d view=%d px=%.0f at=%.2f,%.2f box=%.2f,%.2f size=%.2fx%.2f kind=%u "
        "fill=%08x core=%08x glow=%.3f halo=%.2f shadow=%.3f color=%08x",
        mCache.Frame(),
        queue ? 1 : 0,
        mCache.Resting() ? 1 : 0,
        resting ? 1 : 0,
        area,
        shape.mLeft,
        shape.mTop,
        s.mOriginX,
        s.mOriginY,
        s.mSizeX,
        s.mSizeY,
        s.mKind,
        s.mFillTop,
        s.mCoreColor,
        s.mGlow,
        s.mHaloWidth,
        s.mShadowAlpha,
        color
      );
    }
    if (queue) {
      CacheJob job;
      job.shape = shape;
      job.color = color;
      job.originX = originX;
      job.originY = originY;
      job.view = view;
      mCache.QueueDraw(mCacheKey, static_cast<std::uint32_t>(mCacheJobs.size()));
      mCacheJobs.push_back(job);
    }
    return true;
  }

  bool MsdfTextGpuRenderer::UploadVecPacks(
    const UiVecPack& pack
  )
  {
    // one buffer: the file pack as it is, its header's spare word naming where the Lua-made pictures' pack starts
    // after it; that second pack is rewritten in place when it changes, the buffer made again when it outgrows it
    const std::uint32_t luaGeneration = UI_LuaVecGeneration();
    const bool fileChanged = mVecGeneration != UI_VecPackGeneration() || !mVecBuffer;
    if (!fileChanged && luaGeneration == mLuaGeneration) {
      return true;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const std::span<const std::uint8_t> bytes = pack.Bytes();
    const auto fileWords = static_cast<std::uint32_t>(bytes.size() / sizeof(std::uint32_t));
    std::shared_ptr<const UiVecPack> lua = UI_LuaVecPack();
    const auto luaWords = lua ? static_cast<std::uint32_t>(lua->Bytes().size() / sizeof(std::uint32_t)) : 0u;
    Flush(); // pending pictures read the old packs
    if (fileChanged || fileWords + luaWords > mVecCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "UiVecPack";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = fileWords + std::max<std::uint32_t>(luaWords * 2u, 16384u);
      mVecBuffer = device->CreateGpuBuffer(desc);
      if (!mVecBuffer) {
        mVecCapacity = 0u;
        return false;
      }
      mVecCapacity = desc.capacity;
      // one upload of the whole region (overlapping updates of one buffer needn't land in the order they're made)
      std::vector<std::uint32_t> words(fileWords);
      std::memcpy(words.data(), bytes.data(), static_cast<std::size_t>(fileWords) * sizeof(std::uint32_t));
      words[7] = fileWords;
      device->UpdateGpuBuffer(*mVecBuffer, 0u, fileWords, words.data());
      mVecGeneration = UI_VecPackGeneration();
      SCFA_PROFILE_COUNT("ui.vecpack.uploads", 1);
    }
    if (luaWords > 0u) {
      device->UpdateGpuBuffer(*mVecBuffer, fileWords, luaWords, lua->Bytes().data());
      SCFA_PROFILE_COUNT("ui.vecpack.lua.uploads", 1);
    }
    mLuaPack = std::move(lua);
    mLuaGeneration = luaGeneration;
    return true;
  }

  namespace
  {
    /**
     * A picture quad's corners (top left, top right, bottom right, bottom left) in picture units: the part `uv` of
     * its view box. Added in our engine implementation.
     */
    void PictureCorners(
      const float box[4],
      const float uv[4],
      float us[4],
      float vs[4]
    )
    {
      const float u0 = box[0] + box[2] * uv[0];
      const float u1 = box[0] + box[2] * uv[2];
      const float v0 = box[1] + box[3] * uv[1];
      const float v1 = box[1] + box[3] * uv[3];
      us[0] = u0;
      us[1] = u1;
      us[2] = u1;
      us[3] = u0;
      vs[0] = v0;
      vs[1] = v0;
      vs[2] = v1;
      vs[3] = v1;
    }
  } // namespace

  bool MsdfTextGpuRenderer::QueuePicture(
    CD3DPrimBatcher& batcher,
    const std::uint32_t picture,
    const float left,
    const float top,
    const float right,
    const float bottom,
    const std::uint32_t color,
    const float strokeScale,
    const std::uint32_t luaSerial,
    const float* const uv
  )
  {
    static constexpr float kWhole[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    const float* const part = uv != nullptr ? uv : kWhole;
    if (!IsActive() || !TechniqueAllowsQuads() || !(right > left) || !(bottom > top)) {
      return false;
    }
    const std::shared_ptr<const UiVecPack> pack = UI_GetVecPack();
    if (!pack || (luaSerial == 0u && picture >= pack->Pictures().size()) || !UploadVecPacks(*pack)) {
      return false;
    }
    // a Lua-made picture: its index in their pack as it is on the GPU now; cached under its serial, never reused
    const UiVecPicture* record = nullptr;
    std::uint32_t shaderPicture = picture;
    std::uint32_t cacheId = picture;
    if (luaSerial != 0u) {
      const int index = mLuaPack ? UI_LuaVecIndex(luaSerial) : -1;
      if (index < 0 || static_cast<std::size_t>(index) >= mLuaPack->Pictures().size()) {
        return false;
      }
      record = &mLuaPack->Pictures()[static_cast<std::size_t>(index)];
      shaderPicture = kUiVecLuaBit | static_cast<std::uint32_t>(index);
      cacheId = kUiVecLuaBit | luaSerial;
    } else {
      record = &pack->Pictures()[picture];
    }
    if (!batcher.mVertices.empty()) {
      batcher.Flush();
    }
    if (mPending.size() >= kMaxPendingQuads) {
      SCFA_PROFILE_COUNT("msdf.flush.cap", 1);
      Flush();
    }
    PrepareFor(batcher);

    const std::optional<UiRestingView> resting = CacheView(batcher);
    const UiRestingView view = resting.value_or(UiRestingView{});
    const float originX = std::floor(view.X(left));
    const float originY = std::floor(view.Y(top));
    UiRasterCache::Slot slot;
    UiRasterCache::Ticket ticket;
    bool queue = false;
    bool cached = false;
    if (ren_UiRasterCache && !mCacheFailed && resting) {
      // the picture, its colour (not its alpha, which is applied when it is read) and where it falls on the pixels
      mCacheKey.assign(1, 'p');
      const std::uint32_t rgb = color & 0x00FFFFFFu;
      AppendBytes(mCacheKey, &cacheId, sizeof(cacheId));
      // a new pack gives its pictures other indices; a Lua-made picture's serial stays
      const std::uint32_t generation = luaSerial != 0u ? 0u : UI_VecPackGeneration();
      AppendBytes(mCacheKey, &generation, sizeof(generation));
      AppendBytes(mCacheKey, &rgb, sizeof(rgb));
      AppendFloat(mCacheKey, strokeScale);
      AppendFloat(mCacheKey, view.X(left) - originX);
      AppendFloat(mCacheKey, view.Y(top) - originY);
      AppendFloat(mCacheKey, view.X(right) - originX);
      AppendFloat(mCacheKey, view.Y(bottom) - originY);
      for (int k = 0; k < 4; ++k) {
        AppendFloat(mCacheKey, part[k]);
      }
      AppendView(mCacheKey, view);
      const int w = static_cast<int>(std::ceil(view.X(right)) - originX);
      const int h = static_cast<int>(std::ceil(view.Y(bottom)) - originY);
      cached = mCache.Find(mCacheKey, w, h, slot, queue, mRetaining != nullptr ? &ticket : nullptr);
    }
    if (mRetaining != nullptr) {
      if (cached) {
        mRetaining->tickets.push_back(ticket);
      } else {
        mRetainCached = false;
      }
    }

    MsdfUiQuad quad;
    const float xs[4] = {left, right, right, left};
    const float ys[4] = {top, top, bottom, bottom};
    float us[4];
    float vs[4];
    PictureCorners(record->mViewBox, part, us, vs);
    const float texel = 1.0f / static_cast<float>(mCache.Side());
    for (int corner = 0; corner < 4; ++corner) {
      quad.mX[corner] = xs[corner];
      quad.mY[corner] = ys[corner];
      quad.mU[corner] = cached ? (view.X(xs[corner]) - originX + static_cast<float>(slot.x)) * texel : us[corner];
      quad.mV[corner] = cached ? (view.Y(ys[corner]) - originY + static_cast<float>(slot.y)) * texel : vs[corner];
      quad.mColor[corner] = color;
    }
    quad.mKind = cached ? 4u : 2u;
    quad.mShape = shaderPicture;
    quad.mPixelRange = strokeScale;
    if (batcher.HasClipRect() && !ClipMsdfQuad(quad, batcher.GetClipRect())) {
      return true; // clipped away, but drawn as far as the caller is concerned
    }
    mPendingDirect = mPendingDirect || !cached;
    mPendingPictures = mPendingPictures || !cached;
    if (cached) {
      SCFA_PROFILE_COUNT("ui.cache.pictures", 1);
    } else {
      SCFA_PROFILE_COUNT("ui.pictures", 1);
    }
    Push(quad);
    if (queue) {
      CacheJob job;
      job.picture = true;
      job.pictureIndex = shaderPicture;
      job.luaSerial = luaSerial;
      job.strokeScale = strokeScale;
      job.color = color | 0xFF000000u; // drawn opaque into the cache: the alpha is the bitmap's, applied on reading
      job.rect[0] = left;
      job.rect[1] = top;
      job.rect[2] = right;
      job.rect[3] = bottom;
      std::copy_n(part, 4, job.uv);
      job.originX = originX;
      job.originY = originY;
      job.view = view;
      mCache.QueueDraw(mCacheKey, static_cast<std::uint32_t>(mCacheJobs.size()));
      mCacheJobs.push_back(job);
    }
    return true;
  }

  void MsdfTextGpuRenderer::Flush()
  {
    gMsdfTextPending = false;
    if (mPending.empty()) {
      return;
    }
    ++mDrawNumber;
    // the slim shader when nothing pending works a shape or picture out, the one without pictures when only shapes are
    // (a failed build of either: the full one)
    scfa::gal::GpuProgram* program = mProgram.get();
    if (ren_UiSlimShader && !mPendingDirect && mSlimProgram != nullptr) {
      program = mSlimProgram.get();
      SCFA_PROFILE_COUNT("msdf.flush.slim", 1);
    } else if (ren_UiSlimShader && !mPendingPictures && mShapesProgram != nullptr) {
      program = mShapesProgram.get();
      SCFA_PROFILE_COUNT("msdf.flush.shapes", 1);
    }
    DrawPending(program, mComposite, mAlphaMultiplier, 0u);
  }

  void MsdfTextGpuRenderer::DrawPending(
    scfa::gal::GpuProgram* const program,
    const VMatrix4& composite,
    const float alpha,
    const std::uint32_t cacheMode
  )
  {
    const auto count = static_cast<std::uint32_t>(mPending.size());
    const auto shapeCount = static_cast<std::uint32_t>(mPendingShapes.size());
    // SCFA_GPU_PROFILE: one instanced draw and its quads.
    scfa::gal::CpuProfileScope profileFlush("MsdfFlush");
    // render profile: the interface's own draws, and the draws that fill the raster cache
    const scfa::gal::RenderProfileScope profileGpu(
      cacheMode == 0u ? "UiDraws" : (cacheMode == 3u ? "UiLayerBuild" : "UiCacheFill")
    );
    // render profile: each of the frame's interface draws on its own, with its quads and shapes
    static constexpr const char* kDrawNames[] = {
      "UiDraw1", "UiDraw2", "UiDraw3", "UiDraw4", "UiDraw5", "UiDraw6", "UiDraw7", "UiDraw8"
    };
    static constexpr const char* kQuadNames[] = {
      "ui.draw1.quads",
      "ui.draw2.quads",
      "ui.draw3.quads",
      "ui.draw4.quads",
      "ui.draw5.quads",
      "ui.draw6.quads",
      "ui.draw7.quads",
      "ui.draw8.quads"
    };
    static constexpr const char* kShapeNames[] = {
      "ui.draw1.shapes",
      "ui.draw2.shapes",
      "ui.draw3.shapes",
      "ui.draw4.shapes",
      "ui.draw5.shapes",
      "ui.draw6.shapes",
      "ui.draw7.shapes",
      "ui.draw8.shapes"
    };
    const int drawIndex = cacheMode == 0u ? std::min(gUiDrawIndex++, 7) : -1;
    const scfa::gal::RenderProfileScope profileDraw(drawIndex >= 0 ? kDrawNames[drawIndex] : "UiCacheFillDraw");
    if (drawIndex >= 0 && scfa::gal::RenderProfiler::Enabled()) {
      scfa::gal::RenderProfiler& profiler = scfa::gal::RenderProfiler::Get();
      profiler.AddCount(profiler.Counter(kQuadNames[drawIndex]), count);
      profiler.AddCount(profiler.Counter(kShapeNames[drawIndex]), shapeCount);
    }
    const PlacedDraws placed(composite, mPending, cacheMode);
    if (cacheMode == 0u && ui_DrawLayers && count >= kLayerMinQuads && DrawThroughLayer(program, composite, alpha)) {
      mPending.clear();
      mPendingShapes.clear();
      mPendingDirect = false;
      mPendingPictures = false;
      return;
    }
    SCFA_PROFILE_COUNT("msdf.quads", count);
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    // Streamed rings are written in place, so a write must not reach what this frame or one still in flight
    // reads: what those frames used (with a tail skipped at a wrap) plus this write has to fit in the ring.
    // Otherwise this draw goes through rings copied into GPU memory, which the GPU orders itself.
    const std::uint32_t skipQuads = mNextQuad + count > kBufferQuads ? kBufferQuads - mNextQuad : 0u;
    const std::uint32_t skipShapes = mNextShape + shapeCount > kBufferShapes ? kBufferShapes - mNextShape : 0u;
    std::uint64_t usedQuads = static_cast<std::uint64_t>(count) + skipQuads;
    std::uint64_t usedShapes = static_cast<std::uint64_t>(shapeCount) + skipShapes;
    for (int frame = 0; frame < kStreamFrames; ++frame) {
      usedQuads += mFrameQuads[frame];
      usedShapes += mFrameShapes[frame];
    }
    const bool stream = !mStreamed || (usedQuads <= kBufferQuads && usedShapes <= kBufferShapes);
    if (!stream && !mCopiedBuffer) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "MsdfUiQuadsCopied";
      desc.stride = sizeof(MsdfUiQuad);
      desc.capacity = kBufferQuads;
      mCopiedBuffer = device->CreateGpuBuffer(desc);
      desc.name = "UiShapesCopied";
      desc.stride = sizeof(UiShapeGpu);
      desc.capacity = kBufferShapes;
      mCopiedShapeBuffer = device->CreateGpuBuffer(desc);
    }
    const bool copied = !stream && mCopiedBuffer && mCopiedShapeBuffer;
    if (!stream) {
      SCFA_PROFILE_COUNT("msdf.stream.full", 1);
    }
    scfa::gal::GpuBuffer& quadBuffer = copied ? *mCopiedBuffer : *mBuffer;
    scfa::gal::GpuBuffer& shapeBuffer = copied ? *mCopiedShapeBuffer : *mShapeBuffer;
    std::uint32_t& nextQuad = copied ? mCopiedNextQuad : mNextQuad;
    std::uint32_t& nextShape = copied ? mCopiedNextShape : mNextShape;
    if (!copied && mStreamed) {
      mFrameQuads[mFrameSlot] += count + skipQuads;
      mFrameShapes[mFrameSlot] += shapeCount + skipShapes;
    }
    if (nextQuad + count > kBufferQuads) {
      nextQuad = 0u;
    }
    device->UpdateGpuBuffer(quadBuffer, nextQuad, count, mPending.data());
    if (shapeCount != 0u) {
      SCFA_PROFILE_COUNT("ui.shapes", shapeCount);
      if (nextShape + shapeCount > kBufferShapes) {
        nextShape = 0u;
      }
      device->UpdateGpuBuffer(shapeBuffer, nextShape, shapeCount, mPendingShapes.data());
    }

    // The prim batcher's atlases, with what was added to them since their last upload; the cache's pieces read none.
    ID3DTextureSheet::TextureHandle imageAtlas;
    ID3DTextureSheet::TextureHandle rgbaAtlas;
    if ((cacheMode == 0u || cacheMode == 3u) && mBatcher != nullptr && mBatcher->mTextureBatcher != nullptr) {
      const std::shared_ptr<ID3DTextureSheet> sheet = mBatcher->mTextureBatcher->GetCompositeTexture();
      if (sheet) {
        (void)sheet->GetTexture(imageAtlas);
      }
      if (mBatcher->mRgbaAtlas && mBatcher->mRgbaAtlas->mDynTexSheet) {
        if (const std::shared_ptr<ID3DTextureSheet> rgbaSheet = mBatcher->mRgbaAtlas->GetCompositeTexture()) {
          (void)rgbaSheet->GetTexture(rgbaAtlas);
        }
      }
    }

    DrawConstants constants{};
    constants.composite = composite;
    constants.alphaMultiplier = alpha;
    constants.firstInstance = nextQuad;
    constants.firstShape = nextShape;
    constants.cacheMode = cacheMode;

    scfa::gal::GpuDrawCall call{};
    call.program = program;
    call.bindings.constants = &constants;
    call.bindings.constantBytes = sizeof(constants);
    call.bindings.readBuffers[0] = &quadBuffer;
    call.bindings.readBuffers[1] = &shapeBuffer;
    call.bindings.readBuffers[2] = mVecBuffer ? mVecBuffer.get() : mVecStandIn.get();
    // Both slots hold something: a frame can have no text yet, or no image yet.
    call.bindings.textures[0] = mPage ? mPage.get() : imageAtlas.get();
    call.bindings.textures[1] = imageAtlas ? imageAtlas.get() : mPage.get();
    // the cache is read by the interface's draws, never by the one drawing into it
    call.bindings.extraTarget = (cacheMode == 0u || cacheMode == 3u) ? mCacheSurface.get() : nullptr;
    call.bindings.extraTexture = rgbaAtlas.get();
    call.vertexCountPerInstance = kVerticesPerQuad;
    call.instanceCount = count;
    device->DrawGpuProgram(call);

    nextQuad += count;
    nextShape += shapeCount;
    mPending.clear();
    mPendingShapes.clear();
    mPendingDirect = false;
    mPendingPictures = false;
  }

  void MsdfTextGpuRenderer::DrawRasterCache(
    const int head
  )
  {
    // IsActive starts afresh on a new device, so nothing made on the old one is drawn with
    if (!mInitialized || !IsActive()) {
      return;
    }
    mLayerHead = head;
    const scfa::gal::RenderProfileScope profileCache("UiCache"); // render profile: the raster cache's pass
    mCache.SetPlaceWhileResting(ren_UiRasterCacheRestPlaces);    // for the next frame's pieces
    mCache.SetGrow(ren_UiRasterCacheGrow);
    mCache.SetForgetMovesEpoch(!ren_UiRasterCacheForgetQuiet);
    bool startedOver = false;
    const std::vector<UiRasterCache::Queued>& queued = mCache.Place(startedOver);
    if (startedOver) {
      SCFA_PROFILE_COUNT("ui.cache.startover", 1);
    }
    if (mCache.Resting()) {
      SCFA_PROFILE_COUNT("ui.cache.resting", 1);
    }
    if (ren_UiCacheTrace < 0 && (mCache.Frame() & 15u) == 0u) {
      // ren_UiCacheTrace -1: how full the cache is, as per-frame averages in the profile reports
      const UiRasterCache::Usage usage = mCache.Measure();
      SCFA_PROFILE_COUNT("ui.cache.rows", 16.0 * usage.rows);
      SCFA_PROFILE_COUNT("ui.cache.live", 16.0 * usage.live);
      SCFA_PROFILE_COUNT("ui.cache.livearea", 16.0 * static_cast<double>(usage.liveArea));
      SCFA_PROFILE_COUNT("ui.cache.livecells", 16.0 * static_cast<double>(usage.liveCells));
      SCFA_PROFILE_COUNT("ui.cache.entries", 16.0 * static_cast<double>(mCache.Size()));
    }
    if (queued.empty() || !ren_UiRasterCache || mCacheFailed || mCacheProgram == nullptr) {
      mCache.Drawn();
      mCacheJobs.clear();
      mStackLayers.clear();
      if (!ren_UiRasterCache && mCache.Size() != 0u) {
        mCache.Clear(); // turned off: what it held may be stale when it is turned on again
      }
      return;
    }
    const scfa::gal::CpuProfileScope profile("UiCacheDraw");
    Flush();
    // the packs as they are now, before any job looks a Lua-made picture up (an upload draws what is pending)
    if (const std::shared_ptr<const UiVecPack> pack = UI_GetVecPack()) {
      (void)UploadVecPacks(*pack);
    }
    bool fresh = false;
    if (mCacheTarget && mCacheTargetSide != mCache.Side()) {
      // it grew: a new texture of the new size (the old one goes once the GPU is done with it)
      mCacheSurface.reset();
      mCacheTarget.reset();
      SCFA_PROFILE_COUNT("ui.cache.grew", 1);
    }
    if (!mCacheTarget) {
      ID3DDeviceResources::RenderTargetHandle created{};
      D3D_GetDevice()->GetResources()->CreateRenderTarget(created, mCache.Side(), mCache.Side(), kCacheFormat);
      mCacheTarget = created;
      mCacheTargetSide = mCache.Side();
      if (mCacheTarget) {
        (void)mCacheTarget->GetSurface(mCacheSurface);
      }
      if (!mCacheSurface) {
        scfa::Logf(
          "UI raster cache: its %dx%d texture could not be made; pieces are drawn directly",
          mCache.Side(),
          mCache.Side()
        );
        mCacheFailed = true;
        mCacheTarget.reset();
        mCache.Clear();
        mCacheJobs.clear();
        mStackLayers.clear();
        return;
      }
      fresh = true;
    }

    CD3DDevice* const d3d = D3D_GetDevice();
    moho::math::Vector2i savedPos{};
    moho::math::Vector2i savedSize{};
    float savedMinZ = 0.0f;
    float savedMaxZ = 1.0f;
    d3d->GetView(&savedPos, &savedSize, &savedMinZ, &savedMaxZ);
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const std::shared_ptr<scfa::gal::DepthStencilTarget> noDepth;
    const scfa::gal::OutputContext target(mCacheSurface, noDepth);
    device->ClearTarget(&target);
    if (fresh) {
      device->Clear(true, false, false, 0u, 1.0f, 0);
    }
    moho::math::Vector2i origin{0, 0};
    moho::math::Vector2i size{mCache.Side(), mCache.Side()};
    d3d->SetViewport(&origin, &size, 0.0f, 1.0f);

    const VMatrix4 composite = CacheComposite(mCache.Side());
    std::uint32_t drawn = 0u;
    // Added in our engine implementation (ren_UiShapeStacks): stacks' slots are emptied with the other pieces, their
    // layers drawn after them with the program that lays each over the last
    static std::vector<const UiRasterCache::Queued*> sStacks; // the UI draws on one thread
    sStacks.clear();
    for (const UiRasterCache::Queued& item : queued) {
      if (item.slot.w <= 0 || item.payload >= mCacheJobs.size()) {
        continue;
      }
      if (mPending.size() + 4u > kMaxPendingQuads || mPendingShapes.size() + 2u > kMaxPendingShapes) {
        DrawPending(mCacheProgram.get(), composite, 1.0f, 1u);
      }
      const CacheJob& job = mCacheJobs[item.payload];
      // the piece's pixels moved by whole texels into its slot; its shading reads what it read on the screen
      const float dx = static_cast<float>(item.slot.x) - job.originX;
      const float dy = static_cast<float>(item.slot.y) - job.originY;
      if (job.picture) {
        const std::shared_ptr<const UiVecPack> pack = UI_GetVecPack();
        // a Lua-made picture is found again by its serial: its index may have moved since the job was queued
        std::uint32_t shaderPicture = job.pictureIndex;
        const UiVecPicture* record = nullptr;
        if (job.luaSerial != 0u) {
          const int index = mLuaPack ? UI_LuaVecIndex(job.luaSerial) : -1;
          if (index < 0 || static_cast<std::size_t>(index) >= mLuaPack->Pictures().size()) {
            continue;
          }
          record = &mLuaPack->Pictures()[static_cast<std::size_t>(index)];
          shaderPicture = kUiVecLuaBit | static_cast<std::uint32_t>(index);
        } else if (pack && job.pictureIndex < pack->Pictures().size()) {
          record = &pack->Pictures()[job.pictureIndex];
        } else {
          continue;
        }
        const float xs[4] = {job.rect[0], job.rect[2], job.rect[2], job.rect[0]};
        const float ys[4] = {job.rect[1], job.rect[1], job.rect[3], job.rect[3]};
        float us[4];
        float vs[4];
        PictureCorners(record->mViewBox, job.uv, us, vs);
        MsdfUiQuad quad;
        for (int corner = 0; corner < 4; ++corner) {
          quad.mX[corner] = job.view.X(xs[corner]) + dx;
          quad.mY[corner] = job.view.Y(ys[corner]) + dy;
          quad.mU[corner] = us[corner];
          quad.mV[corner] = vs[corner];
          quad.mColor[corner] = job.color;
        }
        quad.mKind = 2u;
        quad.mShape = shaderPicture;
        quad.mPixelRange = job.strokeScale;
        mPending.push_back(quad);
      } else if (job.stack) {
        const float l = static_cast<float>(item.slot.x);
        const float t = static_cast<float>(item.slot.y);
        const float r = l + static_cast<float>(item.slot.w);
        const float b = t + static_cast<float>(item.slot.h);
        const float xs[4] = {l, r, r, l};
        const float ys[4] = {t, t, b, b};
        MsdfUiQuad quad;
        for (int corner = 0; corner < 4; ++corner) {
          quad.mX[corner] = xs[corner];
          quad.mY[corner] = ys[corner];
          quad.mColor[corner] = 0xFFFFFFFFu;
        }
        quad.mKind = 10u;
        mPending.push_back(quad);
        sStacks.push_back(&item);
      } else if (job.row) {
        // the middle's rows lying along the slot: texel i is screen row rowTop + i, read at one column
        const auto shapeIndex = static_cast<std::uint32_t>(mPendingShapes.size());
        mPendingShapes.push_back(job.shape.mShape);
        if (job.hasUnder) {
          UiShapeGpu lower = job.under.mShape;
          lower.mOriginX += job.under.mLeft - job.shape.mLeft;
          lower.mOriginY += job.under.mTop - job.shape.mTop;
          mPendingShapes.push_back(lower);
        }
        const float left = static_cast<float>(item.slot.x);
        const float top = static_cast<float>(item.slot.y);
        const float len = static_cast<float>(job.rowLen);
        const float xs[4] = {left, left + len, left + len, left};
        const float ys[4] = {top, top, top + 1.0f, top + 1.0f};
        const float first = (job.rowTop - job.view.y) / job.view.scale - job.shape.mTop;
        const float last = first + len / job.view.scale;
        const float vs[4] = {first, last, last, first};
        MsdfUiQuad quad;
        for (int corner = 0; corner < 4; ++corner) {
          quad.mX[corner] = xs[corner];
          quad.mY[corner] = ys[corner];
          quad.mU[corner] = job.rowU;
          quad.mV[corner] = vs[corner];
          quad.mColor[corner] = 0xFFFFFFFFu;
        }
        quad.mKind = job.hasUnder ? 8u : 7u;
        quad.mShape = shapeIndex;
        mPending.push_back(quad);
      } else {
        float xs[4][4];
        float ys[4][4];
        int quads = 1;
        if (job.strip) {
          const float x[4] = {job.rect[0], job.rect[2], job.rect[2], job.rect[0]};
          const float y[4] = {job.rect[1], job.rect[1], job.rect[3], job.rect[3]};
          std::copy(std::begin(x), std::end(x), xs[0]);
          std::copy(std::begin(y), std::end(y), ys[0]);
        } else {
          quads = ShapeQuads(job.shape, xs, ys);
        }
        const auto shapeIndex = static_cast<std::uint32_t>(mPendingShapes.size());
        mPendingShapes.push_back(job.shape.mShape);
        for (int q = 0; q < quads; ++q) {
          MsdfUiQuad quad;
          for (int corner = 0; corner < 4; ++corner) {
            quad.mX[corner] = job.view.X(xs[q][corner]) + dx;
            quad.mY[corner] = job.view.Y(ys[q][corner]) + dy;
            quad.mU[corner] = xs[q][corner] - job.shape.mLeft;
            quad.mV[corner] = ys[q][corner] - job.shape.mTop;
            quad.mColor[corner] = 0xFFFFFFFFu;
          }
          quad.mKind = 1u;
          quad.mShape = shapeIndex;
          mPending.push_back(quad);
        }
      }
      ++drawn;
    }
    if (!mPending.empty()) {
      DrawPending(mCacheProgram.get(), composite, 1.0f, 1u);
    }
    for (const UiRasterCache::Queued* const item : sStacks) {
      const CacheJob& job = mCacheJobs[item->payload];
      const float dx = static_cast<float>(item->slot.x) - job.originX;
      const float dy = static_cast<float>(item->slot.y) - job.originY;
      for (std::uint32_t i = 0; i < job.stackCount && job.stackFirst + i < mStackLayers.size(); ++i) {
        const UiShapeQuad& layer = mStackLayers[job.stackFirst + i];
        if (mPending.size() + 4u > kMaxPendingQuads || mPendingShapes.size() + 1u > kMaxPendingShapes) {
          DrawPending(mCacheStackProgram.get(), composite, 1.0f, 2u);
        }
        float xs[4][4];
        float ys[4][4];
        const int quads = ShapeQuads(layer, xs, ys);
        const auto shapeIndex = static_cast<std::uint32_t>(mPendingShapes.size());
        mPendingShapes.push_back(layer.mShape);
        for (int q = 0; q < quads; ++q) {
          MsdfUiQuad quad;
          for (int corner = 0; corner < 4; ++corner) {
            quad.mX[corner] = job.view.X(xs[q][corner]) + dx;
            quad.mY[corner] = job.view.Y(ys[q][corner]) + dy;
            quad.mU[corner] = xs[q][corner] - layer.mLeft;
            quad.mV[corner] = ys[q][corner] - layer.mTop;
            quad.mColor[corner] = 0xFFFFFFFFu;
          }
          quad.mKind = 1u;
          quad.mShape = shapeIndex;
          mPending.push_back(quad);
        }
      }
    }
    if (!mPending.empty()) {
      DrawPending(mCacheStackProgram.get(), composite, 1.0f, 2u);
    }
    SCFA_PROFILE_COUNT("ui.cache.drawn", drawn);

    d3d->SetRenderTarget2(head, false, 0, 1.0f, 0);
    d3d->SetViewport(&savedPos, &savedSize, savedMinZ, savedMaxZ);
    mCache.Drawn();
    mCacheJobs.clear();
    mStackLayers.clear();
  }

  std::uint64_t MsdfTextGpuRenderer::DrawKey(
    const scfa::gal::GpuProgram* const program,
    const VMatrix4& composite,
    const float alpha
  ) const
  {
    std::uint64_t hash = 1469598103934665603ULL;
    // a large draw's quads are some 100 KB, hashed every frame it is drawn: four lanes of eight bytes a step, so one
    // lane's multiply doesn't wait for another's, then eight bytes, then single bytes
    const auto mix = [&hash](const void* const data, const std::size_t bytes) {
      constexpr std::uint64_t kMul = 0x9E3779B97F4A7C15ULL;
      const auto* const p = static_cast<const unsigned char*>(data);
      std::size_t i = 0;
      if (bytes >= 4u * sizeof(std::uint64_t)) {
        std::uint64_t lanes[4] = {
          hash, hash ^ 0x6A09E667F3BCC908ULL, hash ^ 0xBB67AE8584CAA73BULL, hash ^ 0x3C6EF372FE94F82BULL
        };
        for (; i + sizeof(lanes) <= bytes; i += sizeof(lanes)) {
          std::uint64_t words[4];
          std::memcpy(words, p + i, sizeof(words));
          for (int k = 0; k < 4; ++k) {
            lanes[k] = (lanes[k] ^ words[k]) * kMul;
            lanes[k] ^= lanes[k] >> 29u;
          }
        }
        hash = lanes[0];
        for (int k = 1; k < 4; ++k) {
          hash = (hash ^ lanes[k]) * kMul;
          hash ^= hash >> 29u;
        }
      }
      for (; i + sizeof(std::uint64_t) <= bytes; i += sizeof(std::uint64_t)) {
        std::uint64_t word = 0;
        std::memcpy(&word, p + i, sizeof(word));
        hash = (hash ^ word) * 0x9E3779B97F4A7C15ULL;
        hash ^= hash >> 29u;
      }
      for (; i < bytes; ++i) {
        hash = (hash ^ p[i]) * 1099511628211ULL;
      }
    };
    mix(mPending.data(), mPending.size() * sizeof(MsdfUiQuad));
    mix(mPendingShapes.data(), mPendingShapes.size() * sizeof(UiShapeGpu));
    mix(&composite, sizeof(composite));
    mix(&alpha, sizeof(alpha));
    // the quads' texture coordinates are looked up each frame in atlases that only grow or start over, so the same
    // quads read the same images; the raster cache's slots and the vector packs can change under the same quads
    const void* const identities[] = {program, mPage.get(), mBatcher, mCacheSurface.get(), mVecBuffer.get()};
    mix(identities, sizeof(identities));
    // a piece drawn into a free part of the raster cache changes no slot a layer reads, and a forgotten piece's texels
    // stay as they are; the cache's epoch moves when a slot may change (the texture started over or cleared)
    const std::uint64_t generations[] = {mCache.Epoch(), mVecGeneration, mLuaGeneration};
    mix(generations, sizeof(generations));
    return hash;
  }

  bool MsdfTextGpuRenderer::DrawThroughLayer(
    scfa::gal::GpuProgram* const program,
    const VMatrix4& composite,
    const float alpha
  )
  {
    if (mLayerCompositeProgram == nullptr || mLayerProgram == nullptr) {
      return false;
    }
    std::uint64_t key = 0u;
    {
      const scfa::gal::CpuProfileScope profileKey("UiLayerKey");
      key = DrawKey(program, composite, alpha);
    }
    DrawLayer* seen = nullptr;
    for (DrawLayer& layer : mLayers) {
      if (layer.key == key && layer.lastFrame + 1u >= mLayerFrame) {
        seen = &layer;
        break;
      }
    }
    if (ui_LayerWhy > 0) {
      // which of the frame's layered draws this is: its contents change, its place among them mostly stays
      static std::uint64_t sFrame = 0u;
      static std::uint32_t sOrdinal = 0u;
      if (sFrame != mLayerFrame) {
        sFrame = mLayerFrame;
        sOrdinal = 0u;
      }
      const std::uint32_t ordinal = std::min<std::uint32_t>(sOrdinal++, 7u);
      LayerWas& was = sLayerWas[ordinal];
      const auto* const shapeBytes = reinterpret_cast<const unsigned char*>(mPendingShapes.data());
      const std::size_t shapeSize = mPendingShapes.size() * sizeof(UiShapeGpu);
      const std::uint64_t generations[3] = {mCache.Epoch(), mVecGeneration, mLuaGeneration};
      if (seen == nullptr && !was.quads.empty()) {
        --ui_LayerWhy;
        std::size_t first = 0;
        const std::size_t both = std::min(was.quads.size(), mPending.size());
        while (first < both && std::memcmp(&was.quads[first], &mPending[first], sizeof(MsdfUiQuad)) == 0) {
          ++first;
        }
        std::size_t differing = 0;
        for (std::size_t i = first; i < both; ++i) {
          differing += std::memcmp(&was.quads[i], &mPending[i], sizeof(MsdfUiQuad)) != 0 ? 1u : 0u;
        }
        const bool shapesSame = was.shapes.size() == shapeSize &&
          (shapeSize == 0u || std::memcmp(was.shapes.data(), shapeBytes, shapeSize) == 0);
        scfa::Logf(
          "ui_LayerWhy: draw %u frame %llu quads %zu was %zu, %zu differ from %zu; shapes %s matrix %s alpha %s "
          "cache %llu>%llu vec %llu>%llu lua %llu>%llu",
          ordinal,
          static_cast<unsigned long long>(mLayerFrame),
          mPending.size(),
          was.quads.size(),
          differing,
          first,
          shapesSame ? "same" : "differ",
          std::memcmp(&was.composite, &composite, sizeof(composite)) == 0 ? "same" : "differs",
          was.alpha == alpha ? "same" : "differs",
          static_cast<unsigned long long>(was.generations[0]),
          static_cast<unsigned long long>(generations[0]),
          static_cast<unsigned long long>(was.generations[1]),
          static_cast<unsigned long long>(generations[1]),
          static_cast<unsigned long long>(was.generations[2]),
          static_cast<unsigned long long>(generations[2])
        );
        if (first < both) {
          const MsdfUiQuad& a = was.quads[first];
          const MsdfUiQuad& b = mPending[first];
          scfa::Logf(
            "ui_LayerWhy: quad %zu kind %u>%u shape %u>%u x %.2f..%.2f>%.2f..%.2f y %.2f..%.2f>%.2f..%.2f u %.5f>%.5f "
            "v %.5f>%.5f colour %08x>%08x range %.3f>%.3f",
            first,
            a.mKind,
            b.mKind,
            a.mShape,
            b.mShape,
            a.mX[0],
            a.mX[2],
            b.mX[0],
            b.mX[2],
            a.mY[0],
            a.mY[2],
            b.mY[0],
            b.mY[2],
            a.mU[0],
            b.mU[0],
            a.mV[0],
            b.mV[0],
            a.mColor[0],
            b.mColor[0],
            a.mPixelRange,
            b.mPixelRange
          );
        }
      }
      was.quads.assign(mPending.begin(), mPending.end());
      was.shapes.assign(shapeBytes, shapeBytes + shapeSize);
      was.composite = composite;
      was.alpha = alpha;
      std::copy(std::begin(generations), std::end(generations), std::begin(was.generations));
    }
    if (seen == nullptr) {
      // first sight of this draw: drawn directly, remembered in the slot seen longest ago
      DrawLayer* oldest = &mLayers[0];
      for (DrawLayer& layer : mLayers) {
        if (layer.lastFrame < oldest->lastFrame) {
          oldest = &layer;
        }
      }
      oldest->key = key;
      oldest->valid = false;
      oldest->lastFrame = mLayerFrame;
      SCFA_PROFILE_COUNT("ui.layer.direct", 1);
      return false;
    }
    seen->lastFrame = mLayerFrame;
    if (!seen->valid) {
      if (!BuildLayer(*seen, program, composite, alpha)) {
        seen->key = 0u;
        return false;
      }
      SCFA_PROFILE_COUNT("ui.layer.built", 1);
    } else {
      SCFA_PROFILE_COUNT("ui.layer.reused", 1);
    }
    CompositeLayer(*seen);
    return true;
  }

  bool MsdfTextGpuRenderer::BuildLayer(
    DrawLayer& layer,
    scfa::gal::GpuProgram* const program,
    const VMatrix4& composite,
    const float alpha
  )
  {
    CD3DDevice* const d3d = D3D_GetDevice();
    moho::math::Vector2i viewPos{};
    moho::math::Vector2i viewSize{};
    float minZ = 0.0f;
    float maxZ = 1.0f;
    d3d->GetView(&viewPos, &viewSize, &minZ, &maxZ);
    // The view ends past the head's size where the interface stands between the bars of a window (InterfaceInWindow).
    const int width = std::max(d3d->GetHeadWidth(static_cast<unsigned int>(mLayerHead)), viewPos.x + viewSize.x);
    const int height = std::max(d3d->GetHeadHeight(static_cast<unsigned int>(mLayerHead)), viewPos.y + viewSize.y);
    if (width <= 0 || height <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (!layer.target || layer.width != width || layer.height != height) {
      layer.surface.reset();
      layer.target.reset();
      ID3DDeviceResources::RenderTargetHandle created{};
      d3d->GetResources()->CreateRenderTarget(created, width, height, kCacheFormat);
      layer.target = created;
      if (layer.target) {
        (void)layer.target->GetSurface(layer.surface);
      }
      if (!layer.surface) {
        layer.target.reset();
        return false;
      }
      layer.width = width;
      layer.height = height;
    }
    if (!layer.tiles) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "UiLayerTiles";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = kLayerMaxTiles;
      layer.tiles = device->CreateGpuBuffer(desc);
      if (!layer.tiles) {
        return false;
      }
    }
    scfa::gal::GpuProgram* const layerProgram = program == mSlimProgram.get() ? mLayerSlimProgram.get()
      : program == mShapesProgram.get()                                       ? mLayerShapesProgram.get()
                                                                              : mLayerProgram.get();
    if (layerProgram == nullptr) {
      return false;
    }

    // the tiles the quads reach on the screen, from their corners through the composite and the viewport
    const int tilesX = (width + 63) / 64;
    const int tilesY = (height + 63) / 64;
    static std::vector<std::uint8_t> sCovered; // the UI draws on one thread
    sCovered.assign(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesY), 0u);
    for (const MsdfUiQuad& quad : mPending) {
      float minX = 1.0e30f;
      float minY = 1.0e30f;
      float maxX = -1.0e30f;
      float maxY = -1.0e30f;
      for (int corner = 0; corner < 4; ++corner) {
        const float x = quad.mX[corner];
        const float y = quad.mY[corner];
        const float z = quad.mZ;
        const float cx = x * composite.r[0].x + y * composite.r[1].x + z * composite.r[2].x + composite.r[3].x;
        const float cy = x * composite.r[0].y + y * composite.r[1].y + z * composite.r[2].y + composite.r[3].y;
        const float cw = x * composite.r[0].w + y * composite.r[1].w + z * composite.r[2].w + composite.r[3].w;
        if (!(cw > 0.0f)) {
          return false; // not a screen-space draw
        }
        const float px = static_cast<float>(viewPos.x) + (cx / cw * 0.5f + 0.5f) * static_cast<float>(viewSize.x);
        const float py = static_cast<float>(viewPos.y) + (0.5f - cy / cw * 0.5f) * static_cast<float>(viewSize.y);
        minX = std::min(minX, px);
        minY = std::min(minY, py);
        maxX = std::max(maxX, px);
        maxY = std::max(maxY, py);
      }
      // the tiles holding the pixels whose centres the quad can cover: from floor(left) to ceil(right) - 1
      if (maxX <= 0.0f || maxY <= 0.0f) {
        continue;
      }
      const int x0 = std::clamp(static_cast<int>(std::floor(minX / 64.0f)), 0, tilesX - 1);
      const int y0 = std::clamp(static_cast<int>(std::floor(minY / 64.0f)), 0, tilesY - 1);
      const int x1 = std::clamp(static_cast<int>(std::floor((std::ceil(maxX) - 1.0f) / 64.0f)), 0, tilesX - 1);
      const int y1 = std::clamp(static_cast<int>(std::floor((std::ceil(maxY) - 1.0f) / 64.0f)), 0, tilesY - 1);
      if (x1 < x0 || y1 < y0) {
        continue;
      }
      for (int ty = y0; ty <= y1; ++ty) {
        std::fill_n(sCovered.begin() + ty * tilesX + x0, x1 - x0 + 1, std::uint8_t{1});
      }
    }
    static std::vector<std::uint32_t> sTiles;
    sTiles.clear();
    for (int ty = 0; ty < tilesY; ++ty) {
      for (int tx = 0; tx < tilesX; ++tx) {
        if (sCovered[static_cast<std::size_t>(ty * tilesX + tx)] != 0u) {
          sTiles.push_back(static_cast<std::uint32_t>(tx) | (static_cast<std::uint32_t>(ty) << 16u));
        }
      }
    }
    if (sTiles.empty() || sTiles.size() > kLayerMaxTiles) {
      return false;
    }
    device->UpdateGpuBuffer(*layer.tiles, 0u, static_cast<std::uint32_t>(sTiles.size()), sTiles.data());
    layer.tileCount = static_cast<std::uint32_t>(sTiles.size());

    // the quads into the cleared layer, through the same viewport, premultiplied
    const std::shared_ptr<scfa::gal::DepthStencilTarget> noDepth;
    const scfa::gal::OutputContext target(layer.surface, noDepth);
    device->ClearTarget(&target);
    device->Clear(true, false, false, 0u, 1.0f, 0);
    d3d->SetViewport(&viewPos, &viewSize, minZ, maxZ);
    DrawPending(layerProgram, composite, alpha, 3u);
    d3d->SetRenderTarget2(mLayerHead, false, 0, 1.0f, 0);
    d3d->SetViewport(&viewPos, &viewSize, minZ, maxZ);
    layer.valid = true;
    return true;
  }

  void MsdfTextGpuRenderer::CompositeLayer(
    const DrawLayer& layer
  )
  {
    const scfa::gal::RenderProfileScope profileComposite("UiLayerComposite");
    SCFA_PROFILE_COUNT("ui.layer.compositetiles", layer.tileCount);
    moho::math::Vector2i viewPos{};
    moho::math::Vector2i viewSize{};
    float minZ = 0.0f;
    float maxZ = 1.0f;
    D3D_GetDevice()->GetView(&viewPos, &viewSize, &minZ, &maxZ);
    const float constants[4] = {
      static_cast<float>(viewPos.x),
      static_cast<float>(viewPos.y),
      static_cast<float>(viewSize.x),
      static_cast<float>(viewSize.y),
    };
    scfa::gal::GpuDrawCall call{};
    call.program = mLayerCompositeProgram.get();
    call.bindings.constants = constants;
    call.bindings.constantBytes = sizeof(constants);
    call.bindings.readBuffers[0] = layer.tiles.get();
    call.bindings.targets[0] = layer.surface.get();
    call.vertexCountPerInstance = 6u;
    call.instanceCount = layer.tileCount;
    scfa::gal::Device::GetInstance()->DrawGpuProgram(call);
  }

  void MSDF_FlushPendingTextSlow()
  {
    MsdfTextGpuRenderer::Get().Flush();
  }

  void MsdfTextGpuRenderer::FramePresented()
  {
    ++mLayerFrame;
    ++gUiKeptFrame;
    gUiDrawIndex = 0;
    mFrameSlot = (mFrameSlot + 1) % kStreamFrames;
    mFrameQuads[mFrameSlot] = 0u;
    mFrameShapes[mFrameSlot] = 0u;
  }

  void MSDF_FramePresented()
  {
    MsdfTextGpuRenderer::Get().FramePresented();
  }

  void MSDF_DrawRasterCache(
    const int head
  )
  {
    MsdfTextGpuRenderer::Get().DrawRasterCache(head);
  }
} // namespace moho
