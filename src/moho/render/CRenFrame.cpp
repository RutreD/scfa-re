// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/CRenFrame.h"

#include <algorithm>
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include <d3d9.h>
#endif

#include <cstdint>
#include <cstring>

#include <memory>
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#endif
#include "scfa/gal/EffectVariable.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/TextureD3D9.hpp"
#endif
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/ID3DVertexSheet.h"
#include "moho/render/ID3DVertexStream.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/ShaderVar.h"

namespace moho
{
  // ---------------------------------------------------------------------------
  // Bloom tuning globals consumed by the frame post-process pass.
  //
  // They follow the same definition pattern as the other moho `ren_*`
  // render-tuning globals.
  // ---------------------------------------------------------------------------
  float ren_BloomBlurKernelScale = 1.5f;
  float ren_BloomGlowCopyScale = 2.0f;

  namespace
  {
    constexpr int kRenFrameVertexFormatToken = 8;
    constexpr int kRenFrameVertexCountToken = 6;
    constexpr float kHalfPixelOffset = 0.5f;

    constexpr std::int32_t kTriangleStripPrimitiveToken = 5;
    constexpr std::int32_t kTriangleListPrimitiveToken = 4;
    constexpr std::int32_t kRenFrameQuadLastVertexIndex = 3;

    struct RenFrameTransformedVertex
    {
      float x;
      float y;
      float z;
      float rhw;
      float u0;
      float v0;
      float u1;
      float v1;
    };

    static_assert(sizeof(RenFrameTransformedVertex) == 0x20, "RenFrameTransformedVertex size must be 0x20");

    // -------------------------------------------------------------------------
    // "frame" effect shader-variable set.
    //
    // These are the global ShaderVar slots the frame/bloom post-process effect
    // binds.
    //
    // Mirrors the DEFINE_WATER2_SHADER_VAR_GETTER lazy-register idiom
    // (see moho/terrain/water/WaterShaderVars.cpp).
    // -------------------------------------------------------------------------
#define DEFINE_FRAME_SHADER_VAR_GETTER(FUNC_NAME, VARIABLE_NAME)                                                       \
  [[nodiscard]] ShaderVar& FUNC_NAME()                                                                                 \
  {                                                                                                                    \
    static ShaderVar shaderVar{};                                                                                      \
    static const bool registered = (RegisterShaderVar(VARIABLE_NAME, &shaderVar, "frame"), true);                      \
    (void)registered;                                                                                                  \
    return shaderVar;                                                                                                  \
  }

    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameFrameTexture1ShaderVar,
      "FrameTexture1"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameFrameTexture2ShaderVar,
      "FrameTexture2"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameFrameTexture3ShaderVar,
      "FrameTexture3"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameFrameTexture4ShaderVar,
      "FrameTexture4"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameBlurScaleShaderVar,
      "BlurScale"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameGlowCopyScaleShaderVar,
      "GlowCopyScale"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameFrameWidthShaderVar,
      "framewidth"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameFrameHeightShaderVar,
      "frameheight"
    )
    DEFINE_FRAME_SHADER_VAR_GETTER(
      GetFrameViewPortShaderVar,
      "viewport"
    )

#undef DEFINE_FRAME_SHADER_VAR_GETTER

    // -------------------------------------------------------------------------
    // Remaining "frame"-scope shader-vars. Unlike the nine above, no code
    // anywhere in this binary reads these back, never a `SetFloat`/
    // `SetMatrix4x4`/`Exists()` call site. `CRenFrame::Render` (the sole
    // consumer of the "frame" effect scope) is fully above and does not touch
    // any of them. They are modeled as plain registration-only globals -- no
    // accessor is added, since inventing one nothing calls would itself be
    // unreferenced source.
    // -------------------------------------------------------------------------
#define DEFINE_FRAME_SHADER_VAR_REGISTRAR(GLOBAL_NAME, FUNC_NAME, VARIABLE_NAME)                                       \
  ShaderVar GLOBAL_NAME{};                                                                                             \
  void FUNC_NAME()                                                                                                     \
  {                                                                                                                    \
    RegisterShaderVar(VARIABLE_NAME, &GLOBAL_NAME, "frame");                                                           \
  }

    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameObjectToWorld,
      register_ShaderVarFrameObjectToWorld,
      "ObjectToWorld"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameWorldToView,
      register_ShaderVarFrameWorldToView,
      "WorldToView"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameProjection,
      register_ShaderVarFrameProjection,
      "Projection"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameTexture1Amount,
      register_ShaderVarFrameTexture1Amount,
      "Texture1Amount"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameTexture2Amount,
      register_ShaderVarFrameTexture2Amount,
      "Texture2Amount"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameTexture3Amount,
      register_ShaderVarFrameTexture3Amount,
      "Texture3Amount"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameTexture4Amount,
      register_ShaderVarFrameTexture4Amount,
      "Texture4Amount"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameFrameScreenLoc,
      register_ShaderVarFrameFrameScreenLoc,
      "FrameScreenLoc"
    )
    DEFINE_FRAME_SHADER_VAR_REGISTRAR(
      shaderVarFrameWorldSize,
      register_ShaderVarFrameWorldSize,
      "WorldSize"
    )

#undef DEFINE_FRAME_SHADER_VAR_REGISTRAR

    struct UnconsumedFrameShaderVarBootstrap
    {
      UnconsumedFrameShaderVarBootstrap()
      {
        register_ShaderVarFrameObjectToWorld();
        register_ShaderVarFrameWorldToView();
        register_ShaderVarFrameProjection();
        register_ShaderVarFrameTexture1Amount();
        register_ShaderVarFrameTexture2Amount();
        register_ShaderVarFrameTexture3Amount();
        register_ShaderVarFrameTexture4Amount();
        register_ShaderVarFrameFrameScreenLoc();
        register_ShaderVarFrameWorldSize();
      }
    };

    [[maybe_unused]] UnconsumedFrameShaderVarBootstrap gUnconsumedFrameShaderVarBootstrap;

    /**
     * It takes the shared_ptr<ID3DRenderTarget> as-is - no cast, and nothing to
     * lock.
     */
    void BindFrameTexture(
      ShaderVar& shaderVar,
      const std::shared_ptr<ID3DRenderTarget>& renderTarget
    )
    {
      shaderVar.SetRenderTargetTexture(renderTarget);
    }
  } // namespace

  CRenFrame::CRenFrame()
    : mName()
    , mVertexSheet(nullptr)
    , mWidth(0.0f)
    , mHeight(0.0f)
    , mFrameTexture1()
    , mFrameTexture2()
    , mFrameTexture3()
    , mFrameTexture4()
  {}

  CRenFrame::~CRenFrame()
  {
    ResetTransientResources();
  }

  void CRenFrame::SetTexture(
    const unsigned int textureSlot,
    std::shared_ptr<ID3DRenderTarget> texture
  )
  {
    (void)textureSlot;
    mFrameTexture1 = texture;
  }

  /**
   * float width, float height Rebuilds the cached transformed fullscreen-quad vertices used by CRenFrame pass
   * rendering, with a half-pixel screen-space offset.
   */
  void CRenFrame::InitTransformedVerts(
    const float width,
    const float height
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();
    CD3DVertexFormat* const vertexFormat = resources->GetVertexFormat(kRenFrameVertexFormatToken);
    if (vertexFormat == nullptr) {
      scfa::Die("CRenFrame::InitVerts: Could not create vertex format");
    }

    if (mVertexSheet != nullptr) {
      if (mWidth == width && mHeight == height) {
        return;
      }
    } else {
      mVertexSheet = resources->NewVertexSheet(0U, kRenFrameVertexCountToken, vertexFormat);
    }

    if (mVertexSheet == nullptr) {
      scfa::Die("CRenFrame::InitVerts: Could not create vertex sheet");
    }

    const float maxX = width - kHalfPixelOffset;
    const float maxY = height - kHalfPixelOffset;
    mWidth = width;
    mHeight = height;

    const RenFrameTransformedVertex quadVertices[4] = {
      {-0.5f, -0.5f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},
      {maxX, -0.5f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f},
      {-0.5f, maxY, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f},
      {maxX, maxY, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    };

    ID3DVertexStream* const vertexStream = mVertexSheet->GetVertStream(0U);
    const int vertexCount = mVertexSheet->Func5();
    void* const lockedVertices = vertexStream->Lock(0, vertexCount, false, false);
    // Raw GPU upload: frame quad vertex blob into the locked stream.
    std::copy(
      std::begin(quadVertices), std::end(quadVertices), static_cast<RenFrameTransformedVertex*>(lockedVertices)
    );
    mVertexSheet->GetVertStream(0U)->Unlock();
  }

  /**
   * Releases the frame's dynamic vertex sheet and clears the slot. Every binary site that drops this lane -
   * `RangeRenderer::ResetRenderResources`.
   */
  void CRenFrame::ResetTransientResources() noexcept
  {
    if (ID3DVertexSheet* const vertexSheet = mVertexSheet; vertexSheet != nullptr) {
      vertexSheet->Destroy();
      mVertexSheet = nullptr;
    }
  }

  /**
   * Runs one frame/bloom post-process pass: selects the "frame" effect and this pass's technique (mName), binds the
   * four frame render targets into the FrameTexture1..4 shader variables.
   */
  void CRenFrame::Render(
    const int width,
    const int height
  )
  {
    BindPass(width, height);

    SD3DVertexRange quadView{};
    quadView.sheet = mVertexSheet;
    quadView.startVertex = 0;
    quadView.baseVertex = 0;
    quadView.endVertex = kRenFrameQuadLastVertexIndex;

    std::int32_t primitiveType = kTriangleStripPrimitiveToken;
    (void)D3D_GetDevice()->DrawPrimitiveList(&quadView, &primitiveType);
  }

  void CRenFrame::RenderList(
    const int width,
    const int height,
    ID3DVertexSheet* const sheet,
    const int vertexCount
  )
  {
    if (sheet == nullptr || vertexCount < 3) {
      return;
    }
    BindPass(width, height);

    SD3DVertexRange listView{};
    listView.sheet = sheet;
    listView.startVertex = 0;
    listView.baseVertex = 0;
    listView.endVertex = vertexCount - 1;

    std::int32_t primitiveType = kTriangleListPrimitiveToken;
    (void)D3D_GetDevice()->DrawPrimitiveList(&listView, &primitiveType);
  }

  /**
   * Selects the "frame" effect and this pass's technique (mName) and sets its textures, sizes and viewport.
   */
  void CRenFrame::BindPass(
    const int width,
    const int height
  )
  {
    auto* const galDevice = scfa::gal::Device::GetInstance();

    CD3DDevice* device = D3D_GetDevice();
    device->SelectFxFile("frame");

    device = D3D_GetDevice();
    device->SelectTechnique(mName.c_str());

    BindFrameTexture(GetFrameFrameTexture1ShaderVar(), mFrameTexture1);
    BindFrameTexture(GetFrameFrameTexture2ShaderVar(), mFrameTexture2);
    BindFrameTexture(GetFrameFrameTexture3ShaderVar(), mFrameTexture3);
    BindFrameTexture(GetFrameFrameTexture4ShaderVar(), mFrameTexture4);

    // Each scalar is written only when its shader variable resolves against the
    // loaded "frame" effect.
    if (ShaderVar& blurScale = GetFrameBlurScaleShaderVar(); blurScale.Exists()) {
      blurScale.mEffectVariable->SetFloat(ren_BloomBlurKernelScale);
    }
    if (ShaderVar& glowCopyScale = GetFrameGlowCopyScaleShaderVar(); glowCopyScale.Exists()) {
      glowCopyScale.mEffectVariable->SetFloat(ren_BloomGlowCopyScale);
    }
    if (ShaderVar& frameWidth = GetFrameFrameWidthShaderVar(); frameWidth.Exists()) {
      frameWidth.mEffectVariable->SetFloat(static_cast<float>(width));
    }
    if (ShaderVar& frameHeight = GetFrameFrameHeightShaderVar(); frameHeight.Exists()) {
      frameHeight.mEffectVariable->SetFloat(static_cast<float>(height));
    }

    D3DVIEWPORT9 viewport{};
    viewport.MaxZ = 1.0f;
    galDevice->GetViewport(&viewport);

    const float viewportRect[4] = {
      static_cast<float>(viewport.X),
      static_cast<float>(viewport.Y),
      static_cast<float>(viewport.Width),
      static_cast<float>(viewport.Height),
    };
    if (ShaderVar& viewPort = GetFrameViewPortShaderVar(); viewPort.Exists()) {
      viewPort.mEffectVariable->SetFloatArray(4U, viewportRect);
    }
  }
} // namespace moho
