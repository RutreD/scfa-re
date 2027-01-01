// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CD3DPrimBatcher.h"

#include "moho/render/HeadDraws.h"
#include "moho/render/d3d/PrimClip.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "scfa/gal/DrawStatistics.h"
#include "scfa/gal/RenderProfiler.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <new>
#include <stdexcept>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/gal/EffectVariable.hpp"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/ID3DIndexSheet.h"
#include "moho/render/ID3DTextureSheet.h"
#include "scfa/gal/Device.hpp"
#include "moho/render/ID3DVertexStream.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DIndexSheet.h"
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/sim/STIMap.h"
#include "moho/ui/CUIManager.h"
#include "moho/ui/UiPlacement.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace moho
{
  /**
   * Added in our engine implementation: small uncompressed pictures (the interface's SVG art) share one 32-bit atlas
   * instead of each binding a sheet of its own, which ended the batch at every picture.
   */
  bool ren_UiRgbaAtlas = true;

  namespace
  {
    TConVar<bool> gTConVar_ren_UiRgbaAtlas(
      "ren_UiRgbaAtlas",
      "Small uncompressed interface pictures share one 32-bit atlas, so they draw in one batch (1, the default), or "
      "each binds its own sheet (0). Read at each picture.",
      &ren_UiRgbaAtlas
    );
    constexpr std::int32_t kRgbaAtlasSize = 1024;
    constexpr std::uint32_t kRgbaAtlasMaxTexels = 128; // larger pictures keep their own sheet

    // SCFA_GPU_PROFILE: why a prim batcher flush was requested (the rest are explicit Flush() calls).
    enum class FlushReason : std::uint8_t
    {
      Texture,
      QueueFull,
      Mode,
      AtlasFull,
      Matrix,
    };

    void ProfileFlushReason(
      const FlushReason reason
    ) noexcept
    {
      switch (reason) {
      case FlushReason::Texture:
        SCFA_PROFILE_COUNT("prim.flush.texture", 1);
        break;
      case FlushReason::QueueFull:
        SCFA_PROFILE_COUNT("prim.flush.queuefull", 1);
        break;
      case FlushReason::Mode:
        SCFA_PROFILE_COUNT("prim.flush.mode", 1);
        break;
      case FlushReason::AtlasFull:
        SCFA_PROFILE_COUNT("prim.flush.atlasfull", 1);
        break;
      case FlushReason::Matrix:
        SCFA_PROFILE_COUNT("prim.flush.matrix", 1);
        break;
      }
    }
  } // namespace
  // Declared in moho/math/QuaternionMath.h; that header is not included here because its header-scope yaw constants
  // would add dynamic initializers to this translation unit.
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);
  moho::math::Quaternionf* QuatCrossAdd(
    moho::math::Quaternionf* dest,
    moho::math::Vector3f v1,
    moho::math::Vector3f v2,
    const moho::math::Vector3f& fallbackAxis
  );
} // namespace moho

namespace
{
  // Fixed queue capacity the constructor reserves for both batcher queues;
  // Draw*/Add* flush before a primitive would overflow it.
  constexpr std::uint32_t kPrimQueueCapacity = 0x8000u;
  constexpr std::int32_t kLineListPrimitiveType = 2;
  constexpr std::int32_t kTriangleListPrimitiveType = 4;
  constexpr std::uint32_t kRectEdgeSubdivisionCount = 10u;
  constexpr float kRectEdgeSubdivisionStep = 1.0f / 10.0f;
  constexpr float kRectTerrainBias = 0.1f;
  /**
   * FAF FA-Binary-Patches (hooks/HDraw.cpp): 48 segments instead of the shipped
   * 20, and the angle step 2*pi/48.
   */
  constexpr std::uint32_t kOvalSegmentCount = moho::kDrawOvalSegmentCount;
  constexpr float kOvalAngleStep = 0.1308996939f;
  /**
   * FAF FA-Binary-Patches (section/DrawCircleSetColor.cpp, hooks/HDraw.cpp): the colour and the
   * band half width became the globals CIRCLE_COLOR and THICKNESS, which UI_DrawCircle
   * overwrites. These are the globals' initial values; UI_DrawCircle changes them through
   * DRAW_SetCircleStyle, and the build-assist circle draws with whatever it set last.
   */
  constexpr std::uint32_t kOvalBandColor = 0xFF00D800u;
  constexpr float kOvalBandHalfWidth = 0.1f;
  std::uint32_t sCircleBandColor = kOvalBandColor;
  float sCircleBandHalfWidth = kOvalBandHalfWidth;

  static_assert(
    sizeof(moho::VMatrix4) == sizeof(scfa::gal::Matrix),
    "CD3DPrimBatcher camera matrix lanes must match VMatrix4 storage"
  );

  [[nodiscard]] moho::Vector3f BuildGlyphCorner(
    const moho::Vector3f& origin,
    const moho::Vector3f& xAxis,
    const float xScale,
    const moho::Vector3f& yAxis,
    const float yScale
  ) noexcept
  {
    return origin + (xAxis * xScale) + (yAxis * yScale);
  }

  [[nodiscard]] moho::CD3DPrimBatcher::Vertex MakeVertex(
    const moho::Vector3f& position,
    const std::uint32_t color,
    const float u,
    const float v
  ) noexcept
  {
    return {position.x, position.y, position.z, color, u, v};
  }

  // `QuatCrossAdd` used to be duplicated here with the textbook `.w`-scalar
  // field layout (dot product in `.w`, cross terms in `.x/.y/.z`).

  [[nodiscard]] moho::Vector3f RotateByQuaternion(
    const moho::Vector3f& vector,
    const moho::math::Quaternionf& orientation
  ) noexcept
  {
    moho::Vector3f rotated{};
    moho::MultQuadVec(&rotated, &vector, &orientation);
    return rotated;
  }

  [[nodiscard]] moho::CD3DPrimBatcher::Vertex BuildTransformedVertex(
    const moho::CD3DPrimBatcher& runtime,
    const moho::CD3DPrimBatcher::Vertex& source
  ) noexcept
  {
    moho::CD3DPrimBatcher::Vertex transformed = source;
    transformed.mU = runtime.mP2x + (runtime.mP1x * source.mU);
    transformed.mV = runtime.mP2y + (runtime.mP1y * source.mV);
    return transformed;
  }

  [[nodiscard]] float SampleTerrainClampedElevation(
    const moho::CHeightField& heightField,
    const moho::Vector3f& position,
    const float minimumElevation
  )
  {
    return std::max(minimumElevation, heightField.GetElevation(position.x, position.z)) + kRectTerrainBias;
  }

  void AppendPrimitiveIndex(
    moho::CD3DPrimBatcher& runtime,
    const std::uint16_t index
  )
  {
    runtime.mPrimitives.push_back(static_cast<std::int16_t>(index));
  }
} // namespace

namespace moho
{
  std::uint32_t gPrimBatcherFlushes = 0u;

  /**
   * Initializes one prim-batcher runtime lane, allocates three dynamic vertex sheets and one dynamic index sheet from
   * device resources, and seeds identity view/projection/composite matrices.
   */
  CD3DPrimBatcher::CD3DPrimBatcher(
    CD3DTextureBatcher* const textureBatcher
  )
    : mTextureBatcher(textureBatcher)
  {
    auto* const runtime = this;

    const VMatrix4 identity = VMatrix4::Identity();
    runtime->mViewMatrix = identity;
    runtime->mProjectionMatrix = identity;
    runtime->mComposite = identity;

    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();
    for (CD3DVertexSheet*& sheet : runtime->mVertexSheets) {
      CD3DVertexFormat* const vertexFormat = resources->GetVertexFormat(6);
      sheet = resources->NewVertexSheet(1u, 0x8000, vertexFormat);
    }

    runtime->mIndexSheet = resources->CreateIndexSheet(true, 0x8000);

    // Binary order: the vertex queue reserve is emitted first, then the index
    // queue reserve. Both preallocate the 0x8000-element flush capacity.
    runtime->mVertices.reserve(kPrimQueueCapacity);
    runtime->mPrimitives.reserve(kPrimQueueCapacity);
  }

  /**
   * Destroys the three vertex sheets and the index sheet through their typed `Destroy` virtuals.
   */
  CD3DPrimBatcher::~CD3DPrimBatcher()
  {
    for (CD3DVertexSheet* const sheet : mVertexSheets) {
      if (sheet != nullptr) {
        sheet->Destroy();
      }
    }

    if (mIndexSheet != nullptr) {
      mIndexSheet->Destroy();
    }
  }

  /**
   * Selects one prim-batcher effect file/technique pair and invalidates the
   * currently uploaded composite matrix lane.
   */
  CD3DPrimBatcher* CD3DPrimBatcher::Setup(
    const char* const techniqueName
  )
  {
    MSDF_FlushPendingText();
    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("primbatcher");
    device->SelectTechnique(techniqueName);

    this->mRebuildComposite = 0;
    return this;
  }

  /**
   * Whether `view` only enlarges by `pixels` and moves by whole pixels, as for the interface and a panel that was
   * moved.
   */
  [[nodiscard]] static bool ShowsUnits(
    const VMatrix4& view,
    const float pixels
  ) noexcept
  {
    constexpr float kRounding = 0.01f; // of a shift that Lua counted in units
    VMatrix4 units = UI_IdentityMatrix();
    units.r[0].x = pixels;
    units.r[1].y = pixels;
    units.r[3].x = view.r[3].x;
    units.r[3].y = view.r[3].y;
    return std::memcmp(&view, &units, sizeof(units)) == 0 &&
      std::fabs(view.r[3].x - std::round(view.r[3].x)) < kRounding &&
      std::fabs(view.r[3].y - std::round(view.r[3].y)) < kRounding;
  }

  /**
   * Flushes queued primitives when needed, then updates the current view matrix
   * and marks the composite matrix lane as dirty.
   */
  void CD3DPrimBatcher::SetViewMatrix(
    const VMatrix4& matrix
  )
  {
    MSDF_FlushPendingText();
    auto* const runtime = this;
    if (!runtime->mVertices.empty()) {
      ProfileFlushReason(FlushReason::Matrix);
      Flush();
    }

    runtime->mViewMatrix = matrix;
    runtime->mResetComposite = 1;
    // Added in our engine implementation (issue #1113): the interface drawn larger or smaller than its units.
    mPixelsPerUnit = UI_PixelsPerUnit() != 1.0f && ShowsUnits(matrix, UI_PixelsPerUnit()) ? UI_PixelsPerUnit() : 0.0f;
  }

  /**
   * Flushes queued primitives when needed, then updates the current projection
   * matrix and marks the composite matrix lane as dirty.
   */
  void CD3DPrimBatcher::SetProjectionMatrix(
    const VMatrix4& matrix
  )
  {
    MSDF_FlushPendingText();
    auto* const runtime = this;
    if (!runtime->mVertices.empty()) {
      ProfileFlushReason(FlushReason::Matrix);
      Flush();
    }

    runtime->mProjectionMatrix = matrix;
    runtime->mResetComposite = 1;
  }

  /**
   * Flushes queued primitives when needed, then updates both view/projection
   * matrices from one camera payload and marks the composite matrix lane dirty.
   */
  void CD3DPrimBatcher::SetViewProjMatrix(
    const GeomCamera3& camera
  )
  {
    MSDF_FlushPendingText();
    auto* const runtime = this;
    if (!runtime->mVertices.empty()) {
      ProfileFlushReason(FlushReason::Matrix);
      Flush();
    }

    runtime->mViewMatrix = camera.view;
    runtime->mProjectionMatrix = camera.projection;
    runtime->mResetComposite = 1;
  }

  bool CD3DPrimBatcher::UseRgbaAtlas(
    const std::shared_ptr<CD3DBatchTexture>& texture
  )
  {
    const std::uint32_t texelsX = texture->mPixelWidth != 0u ? texture->mPixelWidth : texture->mWidth;
    const std::uint32_t texelsY = texture->mPixelHeight != 0u ? texture->mPixelHeight : texture->mHeight;
    if (texelsX > kRgbaAtlasMaxTexels || texelsY > kRgbaAtlasMaxTexels) {
      return false;
    }
    if (!mRgbaAtlas) {
      mRgbaAtlas = std::make_shared<CD3DTextureBatcher>(kRgbaAtlasSize, kRgbaAtlasSize, true);
    }
    CD3DTextureBatcher& atlas = *mRgbaAtlas;
    if (!atlas.mDynTexSheet) {
      return false; // no sheet (no device yet): the picture's own sheet
    }
    const bool bound = mDynamicTexSheet == atlas.mDynTexSheet;
    if (!mVertices.empty() && !bound) {
      ProfileFlushReason(FlushReason::Texture);
      SCFA_PROFILE_COUNT("prim.flush.texture.torgba", 1);
      Flush();
    }
    const scfa::Rect2f* uvRect = atlas.AddTexture(texture);
    if (uvRect == nullptr) {
      // full: what is queued reads the atlas as it is, so it goes out before the atlas starts over (the instanced
      // list's quads too)
      MSDF_FlushPendingText();
      if (!mVertices.empty()) {
        ProfileFlushReason(FlushReason::AtlasFull);
        Flush();
      }
      atlas.Reset();
      uvRect = atlas.AddTexture(texture);
      if (uvRect == nullptr) {
        return false;
      }
    }
    SCFA_PROFILE_COUNT("prim.rgbaatlas", 1);
    mTexture.reset();
    mDynamicTexSheet = atlas.mDynTexSheet;
    mP2x = uvRect->x0;
    mP2y = uvRect->z0;
    mP1x = uvRect->x1 - uvRect->x0;
    mP1y = uvRect->z1 - uvRect->z0;
    return true;
  }

  /**
   * Switches between direct-texture and atlas-texture paths, flushing queued
   * primitives on mode changes and updating UV scale/border lanes.
   */
  void CD3DPrimBatcher::SetTexture(
    const std::shared_ptr<CD3DBatchTexture>& texture
  )
  {
    auto* const runtime = this;

    const std::uint32_t atlasHalfWidth = static_cast<std::uint32_t>(runtime->mTextureBatcher->mWidth) >> 1u;
    const std::uint32_t atlasHalfHeight = static_cast<std::uint32_t>(runtime->mTextureBatcher->mHeight) >> 1u;
    // Changed in our engine implementation: an uncompressed picture has a sheet of its own, the atlas is BC3.
    const bool useDirectTexture =
      texture->mUncompressed || texture->mWidth >= atlasHalfWidth || texture->mHeight >= atlasHalfHeight;

    if (texture->mUncompressed && ren_UiRgbaAtlas && UseRgbaAtlas(texture)) {
      return;
    }

    if (useDirectTexture) {
      if (!runtime->mVertices.empty() && runtime->mTexture.get() != texture.get()) {
        ProfileFlushReason(FlushReason::Texture);
        SCFA_PROFILE_COUNT("prim.flush.texture.direct", 1);
        Flush();
      }

      runtime->mTexture = texture;

      CD3DBatchTexture::TextureSheetHandle textureSheet{};
      moho::math::Vector2f uvScale{};
      moho::math::Vector2f uvBorder{};
      texture->GetTextureSheet(textureSheet, uvScale, uvBorder);

      runtime->mDynamicTexSheet = texture->mTextureSheet;
      runtime->mP1x = uvScale.x;
      runtime->mP1y = uvScale.y;
      runtime->mP2x = uvBorder.x;
      runtime->mP2y = uvBorder.y;
      return;
    }

    if (!runtime->mVertices.empty() && runtime->mDynamicTexSheet) {
      ProfileFlushReason(FlushReason::Texture);
      SCFA_PROFILE_COUNT("prim.flush.texture.tobc3", 1);
      Flush();
    }

    const scfa::Rect2f* uvRect = runtime->mTextureBatcher->AddTexture(texture);
    if (uvRect == nullptr) {
      // Added in our engine implementation: pending instanced quads use this atlas too, and it's
      // about to start over.
      MSDF_FlushPendingText();
      if (!runtime->mVertices.empty()) {
        ProfileFlushReason(FlushReason::AtlasFull);
        Flush();
      }
      runtime->mTextureBatcher->Reset();
      uvRect = runtime->mTextureBatcher->AddTexture(texture);
    }

    // Both lanes are dropped before the atlas UV rect is published, so a
    // subsequent Flush takes the composite-atlas branch.
    runtime->mTexture.reset();
    runtime->mDynamicTexSheet.reset();

    runtime->mP2x = uvRect->x0;
    runtime->mP2y = uvRect->z0;
    runtime->mP1x = uvRect->x1 - uvRect->x0;
    runtime->mP1y = uvRect->z1 - uvRect->z0;
  }

  /**
   * Binds one retained dynamic texture sheet directly without going through the atlas path. Flushes queued primitives
   * if a different sheet is already bound, releases any held batch-texture handle.
   */
  void CD3DPrimBatcher::SetTexture(
    std::shared_ptr<ID3DTextureSheet> sheet
  )
  {
    auto* const runtime = this;

    if (!runtime->mVertices.empty() && runtime->mDynamicTexSheet.get() != sheet.get()) {
      ProfileFlushReason(FlushReason::Texture);
      SCFA_PROFILE_COUNT("prim.flush.texture.sheet", 1);
      Flush();
    }

    runtime->mTexture.reset();
    runtime->mDynamicTexSheet = std::move(sheet);

    runtime->mP2x = 0.0f;
    runtime->mP2y = 0.0f;
    runtime->mP1x = 1.0f;
    runtime->mP1y = 1.0f;
  }

  CD3DPrimBatcher::TextureBinding CD3DPrimBatcher::GetTextureBinding() const
  {
    return {mDynamicTexSheet, mTexture, mP1x, mP1y, mP2x, mP2y};
  }

  void CD3DPrimBatcher::SetTextureBinding(
    const TextureBinding& binding
  )
  {
    mDynamicTexSheet = binding.mSheet;
    mTexture = binding.mTexture;
    mP1x = binding.mP1x;
    mP1y = binding.mP1y;
    mP2x = binding.mP2x;
    mP2y = binding.mP2y;
  }

  /**
   * Appends one textured quad as 4 transformed vertices + 6 indices and
   * flushes first when primitive mode/capacity lanes would overflow.
   */
  void CD3DPrimBatcher::DrawQuad(
    const Vertex& topLeft,
    const Vertex& topRight,
    const Vertex& bottomRight,
    const Vertex& bottomLeft,
    const QuadClip clip
  )
  {
    auto* const runtime = this;

    auto ensureCapacity = [&](const std::uint32_t neededVerts, const std::uint32_t neededPrims) {
      if (!runtime->mVertices.empty()) {
        const std::uint32_t vertexCount = static_cast<std::uint32_t>(runtime->mVertices.size());
        const std::uint32_t primitiveCount = static_cast<std::uint32_t>(runtime->mPrimitives.size());
        if (
          runtime->mMode != static_cast<std::uint32_t>(kTriangleListPrimitiveType) ||
          (vertexCount + neededVerts) > kPrimQueueCapacity || (primitiveCount + neededPrims) > kPrimQueueCapacity
        ) {
          ProfileFlushReason(
            (runtime->mMode != static_cast<std::uint32_t>(kTriangleListPrimitiveType)) ? FlushReason::Mode
                                                                                       : FlushReason::QueueFull
          );
          Flush();
        }
      }
      runtime->mMode = static_cast<std::uint32_t>(kTriangleListPrimitiveType);
    };

    // UI draws under `SetToViewport` (pixel ortho projection) and `BuildTransformedVertex` only remaps atlas
    // UVs (`mU`/`mV`), so vertex X/Y stay in UI pixels matching `CMauiControl::ComputeEffectiveClipRect`.
    Vertex clippedTl{};
    Vertex clippedTr{};
    Vertex clippedBr{};
    Vertex clippedBl{};
    const Vertex* quadTl = &topLeft;
    const Vertex* quadTr = &topRight;
    const Vertex* quadBr = &bottomRight;
    const Vertex* quadBl = &bottomLeft;
    if (clip == QuadClip::Apply && runtime->mHasClipRect) {
      if (!IsAxisAlignedQuad(topLeft, topRight, bottomRight, bottomLeft)) {
        std::array<Vertex, 8> clippedPoly{};
        const std::size_t polyCount =
          ClipConvexQuad(topLeft, topRight, bottomRight, bottomLeft, runtime->mClipRect, clippedPoly);
        if (polyCount < 3uz) {
          return;
        }
        const std::uint32_t triCount = static_cast<std::uint32_t>(polyCount - 2uz);
        ensureCapacity(static_cast<std::uint32_t>(polyCount), triCount * 3u);
        const std::uint16_t baseVertexIndex = static_cast<std::uint16_t>(runtime->mVertices.size());
        for (std::size_t i = 0uz; i < polyCount; ++i) {
          runtime->mVertices.push_back(BuildTransformedVertex(*runtime, clippedPoly[i]));
        }
        for (std::uint16_t i = 1u; i + 1u < static_cast<std::uint16_t>(polyCount); ++i) {
          AppendPrimitiveIndex(*runtime, baseVertexIndex);
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + i));
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + i + 1u));
        }
        return;
      }
      clippedTl = topLeft;
      clippedTr = topRight;
      clippedBr = bottomRight;
      clippedBl = bottomLeft;
      if (!ClipAxisAlignedQuad(clippedTl, clippedTr, clippedBr, clippedBl, runtime->mClipRect, true)) {
        return;
      }
      quadTl = &clippedTl;
      quadTr = &clippedTr;
      quadBr = &clippedBr;
      quadBl = &clippedBl;
    }

    // Added in our engine implementation (issue #1113): whole units are not whole pixels at 125 or 150 %, and a side
    // between two pixels is blurred.
    if (mPixelsPerUnit != 0.0f && IsAxisAlignedQuad(*quadTl, *quadTr, *quadBr, *quadBl)) {
      clippedTl = *quadTl;
      clippedTr = *quadTr;
      clippedBr = *quadBr;
      clippedBl = *quadBl;
      SnapQuadToPixels(clippedTl, clippedTr, clippedBr, clippedBl, mPixelsPerUnit);
      quadTl = &clippedTl;
      quadTr = &clippedTr;
      quadBr = &clippedBr;
      quadBl = &clippedBl;
    }

    // Added in our engine implementation: with nothing queued here and an atlas bound (BC3, or the uncompressed
    // pictures' one), an interface quad joins the instanced list, which keeps submission order and is one draw.
    if (
      runtime->mVertices.empty() &&
      MsdfTextGpuRenderer::Get().QueueImageQuad(*runtime, *quadTl, *quadTr, *quadBr, *quadBl)
    ) {
      return;
    }

    ensureCapacity(4u, 6u);

    const std::uint16_t baseVertexIndex = static_cast<std::uint16_t>(runtime->mVertices.size());

    runtime->mVertices.push_back(BuildTransformedVertex(*runtime, *quadTl));
    runtime->mVertices.push_back(BuildTransformedVertex(*runtime, *quadTr));
    runtime->mVertices.push_back(BuildTransformedVertex(*runtime, *quadBr));
    runtime->mVertices.push_back(BuildTransformedVertex(*runtime, *quadBl));

    AppendPrimitiveIndex(*runtime, baseVertexIndex);
    AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + 1u));
    AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + 2u));
    AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + 2u));
    AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + 3u));
    AppendPrimitiveIndex(*runtime, baseVertexIndex);
  }

  /**
   * Builds one unit-UV quad from four position corners and delegates to the
   * vertex-quad path.
   */
  void CD3DPrimBatcher::DrawQuad(
    const Vector3f& topLeft,
    const Vector3f& topRight,
    const Vector3f& bottomRight,
    const Vector3f& bottomLeft,
    const std::uint32_t color
  )
  {
    const Vertex topLeftVertex = MakeVertex(topLeft, color, 0.0f, 0.0f);
    const Vertex topRightVertex = MakeVertex(topRight, color, 1.0f, 0.0f);
    const Vertex bottomRightVertex = MakeVertex(bottomRight, color, 1.0f, 1.0f);
    const Vertex bottomLeftVertex = MakeVertex(bottomLeft, color, 0.0f, 1.0f);
    DrawQuad(topLeftVertex, topRightVertex, bottomRightVertex, bottomLeftVertex);
  }

  void CD3DPrimBatcher::DrawScreenQuads(
    const ScreenQuad* const quads,
    const std::size_t quadCount
  )
  {
    auto* const runtime = this;
    if (runtime->mHasClipRect) {
      // Clipping turns the bulk block into per-quad `DrawQuad` calls so each screen quad clips cleanly.
      for (std::size_t i = 0; i < quadCount; ++i) {
        const ScreenQuad& quad = quads[i];
        DrawQuad(
          {quad.mLeft, quad.mTop, 0.0f},
          {quad.mRight, quad.mTop, 0.0f},
          {quad.mRight, quad.mBottom, 0.0f},
          {quad.mLeft, quad.mBottom, 0.0f},
          quad.mColor
        );
      }
      return;
    }
    std::size_t done = 0;
    while (done < quadCount) {
      // `DrawQuad`'s flush test, run once per block: each block ends where the next single-quad
      // call would flush, so the batches come out exactly as the per-quad calls make them.
      if (!runtime->mVertices.empty()) {
        const std::uint32_t vertexCount = static_cast<std::uint32_t>(runtime->mVertices.size());
        const std::uint32_t primitiveCount = static_cast<std::uint32_t>(runtime->mPrimitives.size());
        if (
          runtime->mMode != static_cast<std::uint32_t>(kTriangleListPrimitiveType) ||
          (vertexCount + 4u) > kPrimQueueCapacity || (primitiveCount + 6u) > kPrimQueueCapacity
        ) {
          ProfileFlushReason(
            (runtime->mMode != static_cast<std::uint32_t>(kTriangleListPrimitiveType)) ? FlushReason::Mode
                                                                                       : FlushReason::QueueFull
          );
          Flush();
        }
      }
      runtime->mMode = static_cast<std::uint32_t>(kTriangleListPrimitiveType);

      const std::size_t vertexCount = runtime->mVertices.size();
      const std::size_t primitiveCount = runtime->mPrimitives.size();
      const std::size_t fit = std::min(
        (kPrimQueueCapacity - std::min<std::size_t>(vertexCount, kPrimQueueCapacity)) / 4u,
        (kPrimQueueCapacity - std::min<std::size_t>(primitiveCount, kPrimQueueCapacity)) / 6u
      );
      const std::size_t block = std::min(std::max<std::size_t>(fit, 1u), quadCount - done);

      // Built in small stack batches and appended with one range insert each, so the queues are
      // written once per vertex rather than value-filled by a resize first.
      constexpr std::size_t kStagedQuads = 128u;
      Vertex stagedVertices[kStagedQuads * 4u];
      std::int16_t stagedIndices[kStagedQuads * 6u];
      for (std::size_t first = 0; first < block; first += kStagedQuads) {
        const std::size_t count = std::min(kStagedQuads, block - first);
        Vertex* vertices = stagedVertices;
        std::int16_t* indices = stagedIndices;
        for (std::size_t i = 0; i < count; ++i, vertices += 4, indices += 6) {
          const ScreenQuad& quad = quads[done + first + i];
          vertices[0] =
            BuildTransformedVertex(*runtime, MakeVertex({quad.mLeft, quad.mTop, 0.0f}, quad.mColor, 0.0f, 0.0f));
          vertices[1] =
            BuildTransformedVertex(*runtime, MakeVertex({quad.mRight, quad.mTop, 0.0f}, quad.mColor, 1.0f, 0.0f));
          vertices[2] =
            BuildTransformedVertex(*runtime, MakeVertex({quad.mRight, quad.mBottom, 0.0f}, quad.mColor, 1.0f, 1.0f));
          vertices[3] =
            BuildTransformedVertex(*runtime, MakeVertex({quad.mLeft, quad.mBottom, 0.0f}, quad.mColor, 0.0f, 1.0f));

          const std::uint16_t base = static_cast<std::uint16_t>(vertexCount + ((first + i) * 4u));
          indices[0] = static_cast<std::int16_t>(base);
          indices[1] = static_cast<std::int16_t>(base + 1u);
          indices[2] = static_cast<std::int16_t>(base + 2u);
          indices[3] = static_cast<std::int16_t>(base + 2u);
          indices[4] = static_cast<std::int16_t>(base + 3u);
          indices[5] = static_cast<std::int16_t>(base);
        }
        runtime->mVertices.insert(runtime->mVertices.end(), stagedVertices, stagedVertices + (count * 4u));
        runtime->mPrimitives.insert(runtime->mPrimitives.end(), stagedIndices, stagedIndices + (count * 6u));
      }
      done += block;
    }
  }

  /**
   * Flushes on primitive-mode mismatch and appends one non-indexed quad batch.
   */
  void CD3DPrimBatcher::DrawQuads(
    const Vertex* const sourceVertices,
    const std::uint32_t quadCount
  )
  {
    if (quadCount == 0u) {
      return;
    }

    auto* const runtime = this;
    if (!runtime->mVertices.empty() && runtime->mMode != static_cast<std::uint32_t>(kTriangleListPrimitiveType)) {
      ProfileFlushReason(FlushReason::Mode);
      Flush();
    }

    runtime->mMode = static_cast<std::uint32_t>(kTriangleListPrimitiveType);
    AddVerts(sourceVertices, quadCount, 4u);
  }

  /**
   * Flushes on primitive-mode mismatch and appends one non-indexed triangle
   * batch.
   */
  void CD3DPrimBatcher::DrawTriangles(
    const Vertex* const sourceVertices,
    const std::uint32_t triangleCount
  )
  {
    if (triangleCount == 0u) {
      return;
    }

    auto* const runtime = this;
    if (!runtime->mVertices.empty() && runtime->mMode != static_cast<std::uint32_t>(kTriangleListPrimitiveType)) {
      ProfileFlushReason(FlushReason::Mode);
      Flush();
    }

    runtime->mMode = static_cast<std::uint32_t>(kTriangleListPrimitiveType);
    AddVerts(sourceVertices, triangleCount, 3u);
  }

  /**
   * Appends one textured line as 2 transformed vertices + 2 indices and
   * flushes first when primitive mode/capacity lanes would overflow.
   */
  void CD3DPrimBatcher::DrawLine(
    const Vertex& start,
    const Vertex& end
  )
  {
    auto* const runtime = this;

    // Matches `LazyVar` UI pixel coordinates directly under `SetToViewport` (`BuildTransformedVertex` only remaps UVs).
    Vertex clippedStart{};
    Vertex clippedEnd{};
    const Vertex* lineStart = &start;
    const Vertex* lineEnd = &end;
    if (runtime->mHasClipRect) {
      clippedStart = start;
      clippedEnd = end;
      if (!ClipLineSegment(clippedStart, clippedEnd, runtime->mClipRect)) {
        return;
      }
      lineStart = &clippedStart;
      lineEnd = &clippedEnd;
    }

    if (!runtime->mVertices.empty()) {
      const std::uint32_t vertexCount = static_cast<std::uint32_t>(runtime->mVertices.size());
      const std::uint32_t primitiveCount = static_cast<std::uint32_t>(runtime->mPrimitives.size());
      if (
        runtime->mMode != static_cast<std::uint32_t>(kLineListPrimitiveType) ||
        (vertexCount + 2u) > kPrimQueueCapacity || (primitiveCount + 2u) > kPrimQueueCapacity
      ) {
        ProfileFlushReason(
          (runtime->mMode != static_cast<std::uint32_t>(kLineListPrimitiveType)) ? FlushReason::Mode
                                                                                 : FlushReason::QueueFull
        );
        Flush();
      }
    }

    runtime->mMode = static_cast<std::uint32_t>(kLineListPrimitiveType);

    const std::uint16_t baseVertexIndex = static_cast<std::uint16_t>(runtime->mVertices.size());

    runtime->mVertices.push_back(BuildTransformedVertex(*runtime, *lineStart));
    runtime->mVertices.push_back(BuildTransformedVertex(*runtime, *lineEnd));

    AppendPrimitiveIndex(*runtime, baseVertexIndex);
    AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + 1u));
  }

  /**
   * Copies transformed source vertices into the batch queue and emits either
   * direct sequential indices or quad-expanded triangle-list indices.
   */
  void CD3DPrimBatcher::AddVerts(
    const Vertex* sourceVertices,
    std::uint32_t primitiveCount,
    const std::uint32_t verticesPerPrimitive
  )
  {
    if (primitiveCount == 0u) {
      return;
    }

    auto* const runtime = this;
    while (primitiveCount != 0u) {
      const std::uint32_t indicesPerPrimitive = (verticesPerPrimitive == 4u) ? 6u : verticesPerPrimitive;
      const std::uint32_t usedPrimitiveIndices = static_cast<std::uint32_t>(runtime->mPrimitives.size());
      const std::uint32_t usedVertices = static_cast<std::uint32_t>(runtime->mVertices.size());

      const std::uint32_t maxByIndices = (kPrimQueueCapacity - usedPrimitiveIndices) / indicesPerPrimitive;
      const std::uint32_t maxByVertices = (kPrimQueueCapacity - usedVertices) / verticesPerPrimitive;
      const std::uint32_t batchPrimitiveCount = std::min(primitiveCount, std::min(maxByIndices, maxByVertices));
      if (batchPrimitiveCount == 0u) {
        ProfileFlushReason(FlushReason::QueueFull);
        Flush();
        continue;
      }

      const std::uint16_t baseVertexIndex = static_cast<std::uint16_t>(usedVertices);
      const std::uint32_t vertexBatchCount = verticesPerPrimitive * batchPrimitiveCount;

      for (std::uint32_t vertexIndex = 0; vertexIndex < vertexBatchCount; ++vertexIndex) {
        runtime->mVertices.push_back(BuildTransformedVertex(*runtime, sourceVertices[vertexIndex]));
      }
      sourceVertices += vertexBatchCount;

      if (verticesPerPrimitive == 4u) {
        std::uint16_t quadBaseVertex = baseVertexIndex;
        for (std::uint32_t quadIndex = 0; quadIndex < batchPrimitiveCount; ++quadIndex) {
          AppendPrimitiveIndex(*runtime, quadBaseVertex);
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(quadBaseVertex + 1u));
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(quadBaseVertex + 2u));
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(quadBaseVertex + 2u));
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(quadBaseVertex + 3u));
          AppendPrimitiveIndex(*runtime, quadBaseVertex);
          quadBaseVertex = static_cast<std::uint16_t>(quadBaseVertex + 4u);
        }
      } else {
        for (std::uint32_t vertexIndex = 0; vertexIndex < vertexBatchCount; ++vertexIndex) {
          AppendPrimitiveIndex(*runtime, static_cast<std::uint16_t>(baseVertexIndex + vertexIndex));
        }
      }

      primitiveCount -= batchPrimitiveCount;
    }
  }

  /**
   * Uploads queued vertices/indices, updates prim-batcher shader variables,
   * submits one indexed draw call, and resets queue tails.
   */
  void CD3DPrimBatcher::Flush()
  {
    // Added in our engine implementation: glyphs waiting for an instanced draw were submitted
    // before this batch.
    MSDF_FlushPendingText();

    auto* const runtime = this;
    if (runtime->mVertices.empty()) {
      return;
    }

    // SCFA_GPU_PROFILE: this flush's time and what it uploads; flushes by reason are counted where they are requested.
    // The prim batcher draws the world's overlays as well as the interface, so these aren't UI-only. Vertices, not
    // quads: a line batch has 2 indices per primitive, a quad batch 6.
    ++gPrimBatcherFlushes;
    scfa::gal::CpuProfileScope profileFlush("PrimFlush");
    const scfa::gal::RenderProfileScope profileFlushGpu("PrimDraws");
    SCFA_PROFILE_COUNT("prim.vertices", runtime->mVertices.size());
    SCFA_PROFILE_COUNT(
      "prim.uploadbytes",
      runtime->mVertices.size() * sizeof(Vertex) + runtime->mPrimitives.size() * sizeof(runtime->mPrimitives[0])
    );

    if (runtime->mResetComposite != 0u) {
      runtime->mComposite = VMatrix4::Multiply(runtime->mViewMatrix, runtime->mProjectionMatrix);
      runtime->mRebuildComposite = 0;
    }

    if (runtime->mRebuildComposite == 0u) {
      if (shaderVarPrimBatcherCompositeMatrix.Exists()) {
        shaderVarPrimBatcherCompositeMatrix.mEffectVariable->SetMatrix4x4(&runtime->mComposite);
      }
      runtime->mRebuildComposite = 1;
    }

    if (shaderVarPrimBatcherAlphaMultiplier.Exists()) {
      shaderVarPrimBatcherAlphaMultiplier.mEffectVariable->SetFloat(runtime->mAlphaMultiplier);
    }

    if (runtime->mDynamicTexSheet) {
      if (runtime->mRgbaAtlas && runtime->mDynamicTexSheet == runtime->mRgbaAtlas->mDynTexSheet) {
        (void)runtime->mRgbaAtlas->GetCompositeTexture(); // the pictures added since the last draw
      }
      shaderVarPrimBatcherTexture1.GetTexture(runtime->mDynamicTexSheet);
    } else {
      (void)runtime->mTextureBatcher->GetCompositeTexture();
      shaderVarPrimBatcherTexture1.GetTexture(runtime->mTextureBatcher->mDynTexSheet);
    }

    runtime->mCurVertexSheet = (runtime->mCurVertexSheet + 1) % 3;

    ID3DVertexStream* const vertexStream = runtime->mVertexSheets[runtime->mCurVertexSheet]->GetVertStream(0);
    const std::uint32_t vertexCount = static_cast<std::uint32_t>(runtime->mVertices.size());
    // Added in our engine implementation: the draw below reads only these
    // vertices and indices.
    {
      ID3DVertexStream::BufferHandle vertexBuffer;
      scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
      if (vertexStream->GetBuffer(vertexBuffer)) {
        galDevice->CopyLockedRangeOnly(*vertexBuffer);
      }
      CD3DIndexSheet::BufferHandle indexBuffer;
      if (runtime->mIndexSheet->GetBuffer(indexBuffer)) {
        galDevice->CopyLockedRangeOnly(*indexBuffer);
      }
    }
    void* const lockedVertices = vertexStream->Lock(0, static_cast<int>(vertexCount), false, true);
    // Raw GPU upload: vertex blob into the locked D3D stream.
    std::copy_n(runtime->mVertices.data(), vertexCount, static_cast<Vertex*>(lockedVertices));
    vertexStream->Unlock();

    const std::uint32_t primitiveCount = static_cast<std::uint32_t>(runtime->mPrimitives.size());
    std::int16_t* const lockedPrimitives = runtime->mIndexSheet->Lock(0, primitiveCount, false, true);
    // Raw GPU upload: index blob into the locked D3D sheet.
    std::copy_n(runtime->mPrimitives.data(), primitiveCount, lockedPrimitives);
    runtime->mIndexSheet->Unlock();

    SD3DIndexRange indexSheetView{};
    indexSheetView.sheet = runtime->mIndexSheet;
    indexSheetView.startIndex = 0;
    indexSheetView.indexCount = static_cast<std::int32_t>(primitiveCount);

    SD3DVertexRange vertexSheetView{};
    vertexSheetView.sheet = runtime->mVertexSheets[runtime->mCurVertexSheet];
    vertexSheetView.startVertex = 0;
    vertexSheetView.baseVertex = 0;
    vertexSheetView.endVertex = static_cast<std::int32_t>(vertexCount) - 1;

    std::int32_t primitiveType = static_cast<std::int32_t>(runtime->mMode);
    CD3DDevice* const device = D3D_GetDevice();
    const std::uint32_t drawsBefore = scfa::gal::PendingDrawStatistics().drawCalls;
    (void)device->DrawTriangleList(&vertexSheetView, &indexSheetView, &primitiveType);
    // Added in our engine implementation (ren_HdrBeginRect): the interface frames under the world say where they are.
    if (HeadDraws& headDraws = HeadDraws::Get(); headDraws.Watching()) {
      moho::math::Vector2i position{};
      moho::math::Vector2i size{};
      float nearest = 0.0f;
      float farthest = 1.0f;
      device->GetView(&position, &size, &nearest, &farthest);
      const ScreenRect view{position.x, position.y, position.x + size.x, position.y + size.y};
      headDraws.Note(
        scfa::gal::PendingDrawStatistics().drawCalls - drawsBefore,
        PointsCover(&runtime->mComposite.r[0].x, runtime->mVertices.data(), runtime->mVertices.size(), view)
      );
    }

    runtime->mVertices.clear();
    runtime->mPrimitives.clear();
  }

  /**
   * Emits one glyph quad from cached font extents using caller-supplied basis
   * vectors and origin.
   */
  void CD3DPrimBatcher::DrawChar(
    const Vector3f& xAxis,
    const Vector3f& yAxis,
    const CD3DFontCharInfo& charInfo,
    const Vector3f& origin,
    const std::uint32_t color
  )
  {
    SetTexture(charInfo.mTex);

    const Vector3f topLeftPos = BuildGlyphCorner(origin, xAxis, charInfo.mV2, yAxis, charInfo.mV5);
    const Vector3f topRightPos = BuildGlyphCorner(origin, xAxis, charInfo.mV4, yAxis, charInfo.mV5);
    const Vector3f bottomRightPos = BuildGlyphCorner(origin, xAxis, charInfo.mV4, yAxis, charInfo.mV3);
    const Vector3f bottomLeftPos = BuildGlyphCorner(origin, xAxis, charInfo.mV2, yAxis, charInfo.mV3);

    const Vertex topLeft{topLeftPos.x, topLeftPos.y, topLeftPos.z, color, 0.0f, 0.0f};
    const Vertex topRight{topRightPos.x, topRightPos.y, topRightPos.z, color, 1.0f, 0.0f};
    const Vertex bottomRight{bottomRightPos.x, bottomRightPos.y, bottomRightPos.z, color, 1.0f, 1.0f};
    const Vertex bottomLeft{bottomLeftPos.x, bottomLeftPos.y, bottomLeftPos.z, color, 0.0f, 1.0f};

    DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
  }

  /**
   * The corner computation at the head of `DRAW_Rect`. Expands the rectangle `topLeft`, `+widthAxis`,
   * `+widthAxis+heightAxis`.
   */
  DrawRectRing DRAW_RectRing(
    const float borderWidth,
    const Vector3f& heightAxis,
    const Vector3f& widthAxis,
    const Vector3f& topLeft
  )
  {
    const float halfBorderWidth = borderWidth * 0.5f;

    const Vector3f outerExpansion =
      moho::math::Vector3f::NormalizeOrZero(heightAxis + widthAxis, 0.0f) * halfBorderWidth;
    const Vector3f edgeExpansion =
      moho::math::Vector3f::NormalizeOrZero(heightAxis - widthAxis, 0.0f) * halfBorderWidth;

    DrawRectRing ring{};
    ring.outer[0] = topLeft - outerExpansion;
    ring.outer[1] = topLeft + widthAxis - edgeExpansion;
    ring.outer[2] = topLeft + widthAxis + heightAxis + outerExpansion;
    ring.outer[3] = topLeft + heightAxis + edgeExpansion;

    ring.inner[0] = topLeft + outerExpansion;
    ring.inner[1] = topLeft + widthAxis + edgeExpansion;
    ring.inner[2] = topLeft + widthAxis + heightAxis - outerExpansion;
    ring.inner[3] = topLeft + heightAxis - edgeExpansion;
    return ring;
  }

  /**
   * Builds a rectangular border ring from basis vectors and either emits four
   * direct border quads or terrain-clamped subdivided strips per edge.
   */
  void DRAW_Rect(
    CD3DPrimBatcher* const primBatcher,
    const float borderWidth,
    const Vector3f& heightAxis,
    const Vector3f& widthAxis,
    const Vector3f& topLeft,
    const std::uint32_t color,
    const CHeightField* const heightField,
    const float elevation
  )
  {
    if (primBatcher == nullptr) {
      return;
    }

    const DrawRectRing ring = DRAW_RectRing(borderWidth, heightAxis, widthAxis, topLeft);
    const Vector3f& topOuterLeft = ring.outer[0];
    const Vector3f& topOuterRight = ring.outer[1];
    const Vector3f& bottomOuterRight = ring.outer[2];
    const Vector3f& bottomOuterLeft = ring.outer[3];
    const Vector3f& topInnerLeft = ring.inner[0];
    const Vector3f& topInnerRight = ring.inner[1];
    const Vector3f& bottomInnerRight = ring.inner[2];
    const Vector3f& bottomInnerLeft = ring.inner[3];

    if (heightField == nullptr) {
      primBatcher->DrawQuad(topOuterLeft, topInnerLeft, topInnerRight, topOuterRight, color);
      primBatcher->DrawQuad(topOuterRight, topInnerRight, bottomInnerRight, bottomOuterRight, color);
      // The corner ring is bottomInnerLeft, bottomOuterLeft, bottomOuterRight, bottomInnerRight. With the two outer
      // corners swapped the quad folded into a bowtie and the bottom edge drew half covered and half
      // doubled.
      primBatcher->DrawQuad(bottomInnerLeft, bottomOuterLeft, bottomOuterRight, bottomInnerRight, color);
      primBatcher->DrawQuad(topOuterLeft, bottomOuterLeft, bottomInnerLeft, topInnerLeft, color);
      return;
    }

    const std::array<Vector3f, 4>& outerCorners = ring.outer;
    const std::array<Vector3f, 4>& innerCorners = ring.inner;

    for (std::size_t sideIndex = 0; sideIndex < outerCorners.size(); ++sideIndex) {
      const std::size_t nextSideIndex = (sideIndex + 1u) % outerCorners.size();

      const Vector3f& outerStart = outerCorners[sideIndex];
      const Vector3f& outerEnd = outerCorners[nextSideIndex];
      const Vector3f& innerStart = innerCorners[sideIndex];
      const Vector3f& innerEnd = innerCorners[nextSideIndex];

      const float outerStartY = SampleTerrainClampedElevation(*heightField, outerStart, elevation);
      const float outerEndY = SampleTerrainClampedElevation(*heightField, outerEnd, elevation);
      const float innerEndY = SampleTerrainClampedElevation(*heightField, innerEnd, elevation);
      const float innerStartY = SampleTerrainClampedElevation(*heightField, innerStart, elevation);

      const Vector3f outerStep{
        (outerEnd.x - outerStart.x) * kRectEdgeSubdivisionStep,
        (outerEndY - outerStartY) * kRectEdgeSubdivisionStep,
        (outerEnd.z - outerStart.z) * kRectEdgeSubdivisionStep,
      };
      const Vector3f innerStep{
        (innerEnd.x - innerStart.x) * kRectEdgeSubdivisionStep,
        (innerEndY - innerStartY) * kRectEdgeSubdivisionStep,
        (innerEnd.z - innerStart.z) * kRectEdgeSubdivisionStep,
      };

      for (std::uint32_t segment = 0; segment < kRectEdgeSubdivisionCount; ++segment) {
        const float segmentF = static_cast<float>(segment);

        const Vector3f segmentOuterStart{
          outerStart.x + (outerStep.x * segmentF),
          outerStartY + (outerStep.y * segmentF),
          outerStart.z + (outerStep.z * segmentF),
        };
        const Vector3f segmentOuterEnd = segmentOuterStart + outerStep;

        const Vector3f segmentInnerStart{
          innerStart.x + (innerStep.x * segmentF),
          innerStartY + (innerStep.y * segmentF),
          innerStart.z + (innerStep.z * segmentF),
        };
        const Vector3f segmentInnerEnd = segmentInnerStart + innerStep;

        primBatcher->DrawQuad(segmentOuterStart, segmentOuterEnd, segmentInnerEnd, segmentInnerStart, color);
      }
    }
  }

  /**
   * Draws one filled oval band (48 quads with FAF's segment patch) from inner/outer axis pairs, in `color`.
   */
  void DRAW_Oval(
    CD3DPrimBatcher* const primBatcher,
    const Vector3f& center,
    const Vector3f& innerSinAxis,
    const Vector3f& outerCosAxis,
    const Vector3f& outerSinAxis,
    const Vector3f& innerCosAxis,
    const std::uint32_t color
  )
  {
    if (primBatcher == nullptr) {
      return;
    }

    for (std::uint32_t segment = 0; segment < kOvalSegmentCount; ++segment) {
      const std::uint32_t nextSegment = (segment + 1u) % kOvalSegmentCount;

      const float currentAngle = DRAW_OvalSegmentAngle(segment);
      const float nextAngle = DRAW_OvalSegmentAngle(nextSegment);

      const float cosCurrent = std::cos(currentAngle);
      const float sinCurrent = std::sin(currentAngle);
      const float cosNext = std::cos(nextAngle);
      const float sinNext = std::sin(nextAngle);

      const Vector3f innerCurrent{center + (innerCosAxis * cosCurrent) + (innerSinAxis * sinCurrent)};
      const Vector3f innerNext{center + (innerCosAxis * cosNext) + (innerSinAxis * sinNext)};
      const Vector3f outerCurrent{center + (outerCosAxis * cosCurrent) + (outerSinAxis * sinCurrent)};
      const Vector3f outerNext{center + (outerCosAxis * cosNext) + (outerSinAxis * sinNext)};

      primBatcher->DrawQuad(innerCurrent, outerCurrent, outerNext, innerNext, color);
    }
  }

  /**
   * Builds rotated inner/outer oval axes around `normal` and delegates to `DRAW_Oval`. They are kept in the signature,
   * for ABI/name fidelity, and are `[[maybe_unused]]` rather than given invented names.
   */
  void DRAW_Circle(
    CD3DPrimBatcher* const primBatcher,
    [[maybe_unused]] const float unusedFloat0,
    const Vector3f& center,
    const Vector3f& normal,
    [[maybe_unused]] const float unusedFloat1,
    [[maybe_unused]] const std::uint32_t unusedUInt0,
    [[maybe_unused]] const std::uint32_t unusedUInt1,
    [[maybe_unused]] const CHeightField* const heightField,
    [[maybe_unused]] const bool unusedBool0,
    const float radius
  )
  {
    DRAW_Circle(primBatcher, center, normal, radius, sCircleBandHalfWidth, sCircleBandColor);
  }

  void DRAW_SetCircleStyle(
    const float bandHalfWidth,
    const std::uint32_t color
  )
  {
    sCircleBandHalfWidth = bandHalfWidth;
    sCircleBandColor = color;
  }

  /**
   * Draws a `2 * bandHalfWidth` wide ring of `radius` around `center` in the plane whose normal is `normal`.
   */
  void DRAW_Circle(
    CD3DPrimBatcher* const primBatcher,
    const Vector3f& center,
    const Vector3f& normal,
    const float radius,
    const float bandHalfWidth,
    const std::uint32_t color
  )
  {
    if (primBatcher == nullptr) {
      return;
    }

    const DrawOvalAxes axes = DRAW_CircleAxes(normal, radius, bandHalfWidth);
    DRAW_Oval(primBatcher, center, axes.innerSin, axes.outerCos, axes.outerSin, axes.innerCos, color);
  }

  /**
   * The axis computation of `DRAW_Circle`. `normal` is rotated with a hardcoded +Z axis (0,0,1) via the real
   * `moho::QuatCrossAdd` (Sim.cpp).
   */
  DrawOvalAxes DRAW_CircleAxes(
    const Vector3f& normal,
    const float radius,
    const float bandHalfWidth
  )
  {
    moho::math::Quaternionf orientation{};
    (void)QuatCrossAdd(&orientation, {0.0f, 0.0f, 1.0f}, normal, {1.0f, 0.0f, 0.0f});

    const float innerRadius = radius - bandHalfWidth;
    const float outerRadius = radius + bandHalfWidth;

    DrawOvalAxes axes{};
    axes.innerSin = RotateByQuaternion({0.0f, innerRadius, 0.0f}, orientation);
    axes.innerCos = RotateByQuaternion({innerRadius, 0.0f, 0.0f}, orientation);
    axes.outerSin = RotateByQuaternion({0.0f, outerRadius, 0.0f}, orientation);
    axes.outerCos = RotateByQuaternion({outerRadius, 0.0f, 0.0f}, orientation);
    return axes;
  }

  /**
   * The angle of `DRAW_Oval`'s segment `segment`.
   */
  float DRAW_OvalSegmentAngle(
    const std::uint32_t segment
  ) noexcept
  {
    return static_cast<float>(segment) * kOvalAngleStep;
  }

  /**
   * Clips one quad against `clipRect` and remaps UVs to the clipped position. A quad whose edges all lie inside
   * `clipRect` is drawn as it is, with no emptiness test: CMauiBitmap::Draw passes the same rect twice.
   */
  void DRAW_ClippedQuad(
    CD3DPrimBatcher* const primBatcher,
    const scfa::Rect2f& quadRect,
    const scfa::Rect2f& uvRect,
    const scfa::Rect2f& clipRect,
    const std::uint32_t color
  )
  {
    if (primBatcher == nullptr) {
      return;
    }

    if (
      quadRect.x0 >= clipRect.x0 && quadRect.x1 <= clipRect.x1 && quadRect.z0 >= clipRect.z0 &&
      quadRect.z1 <= clipRect.z1
    ) {
      const CD3DPrimBatcher::Vertex topLeft = MakeVertex({quadRect.x0, quadRect.z0, 0.0f}, color, uvRect.x0, uvRect.z0);
      const CD3DPrimBatcher::Vertex topRight =
        MakeVertex({quadRect.x1, quadRect.z0, 0.0f}, color, uvRect.x1, uvRect.z0);
      const CD3DPrimBatcher::Vertex bottomRight =
        MakeVertex({quadRect.x1, quadRect.z1, 0.0f}, color, uvRect.x1, uvRect.z1);
      const CD3DPrimBatcher::Vertex bottomLeft =
        MakeVertex({quadRect.x0, quadRect.z1, 0.0f}, color, uvRect.x0, uvRect.z1);
      primBatcher->DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
      return;
    }

    const float clippedX0 = std::max(quadRect.x0, clipRect.x0);
    const float clippedX1 = std::min(quadRect.x1, clipRect.x1);
    const float clippedZ0 = std::max(quadRect.z0, clipRect.z0);
    const float clippedZ1 = std::min(quadRect.z1, clipRect.z1);

    if (!(clippedX1 > clippedX0 && clippedZ1 > clippedZ0)) {
      return;
    }

    const float quadWidth = quadRect.x1 - quadRect.x0;
    const float quadHeight = quadRect.z1 - quadRect.z0;
    if (quadWidth == 0.0f || quadHeight == 0.0f) {
      return;
    }

    const float uvWidth = uvRect.x1 - uvRect.x0;
    const float uvHeight = uvRect.z1 - uvRect.z0;

    const float u0 = uvRect.x0 + (((clippedX0 - quadRect.x0) / quadWidth) * uvWidth);
    const float u1 = uvRect.x0 + (((clippedX1 - quadRect.x0) / quadWidth) * uvWidth);
    const float v0 = uvRect.z0 + (((clippedZ0 - quadRect.z0) / quadHeight) * uvHeight);
    const float v1 = uvRect.z0 + (((clippedZ1 - quadRect.z0) / quadHeight) * uvHeight);

    const CD3DPrimBatcher::Vertex topLeft = MakeVertex({clippedX0, clippedZ0, 0.0f}, color, u0, v0);
    const CD3DPrimBatcher::Vertex topRight = MakeVertex({clippedX1, clippedZ0, 0.0f}, color, u1, v0);
    const CD3DPrimBatcher::Vertex bottomRight = MakeVertex({clippedX1, clippedZ1, 0.0f}, color, u1, v1);
    const CD3DPrimBatcher::Vertex bottomLeft = MakeVertex({clippedX0, clippedZ1, 0.0f}, color, u0, v1);
    primBatcher->DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
  }

  /**
   * Splits one tiled destination range into unit tiles and draws each via `DRAW_ClippedQuad`.
   */
  void DRAW_TiledQuad(
    CD3DPrimBatcher* const primBatcher,
    const scfa::Rect2f& clipRect,
    const scfa::Rect2f& tileRect,
    const scfa::Rect2f& outputRect,
    const std::uint32_t color
  )
  {
    if (primBatcher == nullptr) {
      return;
    }

    const float clippedX0 = std::max(clipRect.x0, outputRect.x0);
    const float clippedX1 = std::min(clipRect.x1, outputRect.x1);
    const float clippedZ0 = std::max(clipRect.z0, outputRect.z0);
    const float clippedZ1 = std::min(clipRect.z1, outputRect.z1);
    if (!(clippedX1 > clippedX0 && clippedZ1 > clippedZ0)) {
      return;
    }

    const float tileX0 = std::min(tileRect.x0, tileRect.x1);
    const float tileX1 = std::max(tileRect.x0, tileRect.x1);
    const float tileZ0 = std::min(tileRect.z0, tileRect.z1);
    const float tileZ1 = std::max(tileRect.z0, tileRect.z1);
    if (!(tileX1 > tileX0 && tileZ1 > tileZ0)) {
      return;
    }

    const float firstTileX = static_cast<float>(std::floor(tileX0));
    const float endTileX = static_cast<float>(std::ceil(tileX1));
    const float firstTileZ = static_cast<float>(std::floor(tileZ0));
    const float endTileZ = static_cast<float>(std::ceil(tileZ1));

    constexpr scfa::Rect2f kUnitUv{0.0f, 0.0f, 1.0f, 1.0f};
    const scfa::Rect2f clippedArea{clippedX0, clippedZ0, clippedX1, clippedZ1};

    for (float tileX = firstTileX; tileX < endTileX; tileX += 1.0f) {
      for (float tileZ = firstTileZ; tileZ < endTileZ; tileZ += 1.0f) {
        const float mappedX0 =
          outputRect.x0 + (((tileX - tileX0) / (tileX1 - tileX0)) * (outputRect.x1 - outputRect.x0));
        const float mappedX1 =
          outputRect.x0 + ((((tileX + 1.0f) - tileX0) / (tileX1 - tileX0)) * (outputRect.x1 - outputRect.x0));
        const float mappedZ0 =
          outputRect.z0 + (((tileZ - tileZ0) / (tileZ1 - tileZ0)) * (outputRect.z1 - outputRect.z0));
        const float mappedZ1 =
          outputRect.z0 + ((((tileZ + 1.0f) - tileZ0) / (tileZ1 - tileZ0)) * (outputRect.z1 - outputRect.z0));

        const scfa::Rect2f tileOutput{mappedX0, mappedZ0, mappedX1, mappedZ1};
        DRAW_ClippedQuad(primBatcher, tileOutput, kUnitUv, clippedArea, color);
      }
    }
  }

  /**
   * Builds per-head UI orthographic matrices from the head's size and
   * applies UI alpha multiplier from the owning CUIManager.
   */
  void CD3DPrimBatcher::SetToViewport(
    const int head,
    const CUIManager& manager
  )
  {
    MSDF_FlushPendingText();
    if (head < 0) {
      return;
    }

    const std::size_t headIndex = static_cast<std::size_t>(head);
    if (headIndex >= manager.mInputWindows.Size()) {
      return;
    }

    if (manager.mInputWindows[headIndex] == nullptr) {
      return;
    }

    // Changed in our engine implementation (issue #879): the size of the head's picture. The original asked the input
    // window, which can have more pixels.
    const int width = D3D_GetDevice()->GetHeadWidth(static_cast<unsigned int>(head));
    const int height = D3D_GetDevice()->GetHeadHeight(static_cast<unsigned int>(head));
    if (width <= 0 || height <= 0) {
      return;
    }

    const float widthF = static_cast<float>(width);
    const float heightF = static_cast<float>(height);

    VMatrix4 projection{};
    projection.r[0] = {2.0f / widthF, 0.0f, 0.0f, 0.0f};
    projection.r[1] = {0.0f, 2.0f / (-heightF), 0.0f, 0.0f};
    projection.r[2] = {0.0f, 0.0f, -0.5f, 0.0f};
    projection.r[3] = {
      (widthF / (-widthF)) - (1.0f / widthF),
      (heightF / heightF) + (1.0f / heightF),
      0.5f,
      1.0f,
    };

    SetProjectionMatrix(projection);
    // Added in our engine implementation (issue #1113): the interface counts in units, each this many pixels.
    VMatrix4 units = UI_IdentityMatrix();
    units.r[0].x = UI_PixelsPerUnit();
    units.r[1].y = UI_PixelsPerUnit();
    SetViewMatrix(units);
    this->mAlphaMultiplier = manager.mUIControlsAlpha;
  }
} // namespace moho
