// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/AppPrivate.h"
#include "moho/render/EffectCover.h"
#include "moho/render/LeanBloom.h"

namespace moho
{
  /**
   * Bloom-pass engine globals consumed by CBloomRenderer::DoBloom.
   */
  extern int ren_BloomBlurCount;
  extern ShaderVar shaderVarFrameGlowCopyAdd;
} // namespace moho

namespace
{

  void DestroyFrameVertexSheet(
    moho::ID3DVertexSheet*& vertexSheet
  ) noexcept
  {
    moho::ID3DVertexSheet* const retainedSheet = vertexSheet;
    if (retainedSheet == nullptr) {
      return;
    }

    retainedSheet->Destroy();
    vertexSheet = nullptr;
  }
} // namespace

// ---------------------------------------------------------------------------
// CBloomRenderer
// ---------------------------------------------------------------------------

moho::CBloomRenderer::CBloomRenderer()
{
  mHeight = 0;
  mWidth = 0;
  mHead = 0;
}

moho::CBloomRenderer::~CBloomRenderer()
{
  ResetRenderTargets();
}

void moho::CBloomRenderer::ResetRenderTargets() noexcept
{
  DestroyFrameVertexSheet(mExtractFrame.mVertexSheet);
  DestroyFrameVertexSheet(mCompositeFrame.mVertexSheet);
  mRenderTargets[0].reset();
  mRenderTargets[1].reset();
}

int moho::CBloomRenderer::Init(
  const int head
)
{
  mHead = static_cast<std::uint32_t>(head);

  const unsigned int headIndex = static_cast<unsigned int>(head);
  mWidth = static_cast<std::uint32_t>(D3D_GetDevice()->GetHeadWidth(headIndex)) >> 1;
  mHeight = static_cast<std::uint32_t>(D3D_GetDevice()->GetHeadHeight(headIndex)) >> 1;

  // Both targets are created at the cached half size.
  for (auto& renderTarget : mRenderTargets) {
    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();
    ID3DDeviceResources::RenderTargetHandle newTarget{};
    resources->CreateRenderTarget(newTarget, static_cast<int>(mWidth), static_cast<int>(mHeight), 2);
    renderTarget = newTarget;
  }

  mCompositeFrame.InitTransformedVerts(static_cast<float>(mWidth), static_cast<float>(mHeight));

  // The extract quad covers the whole head, not the half-size target.
  mExtractFrame.InitTransformedVerts(
    static_cast<float>(static_cast<unsigned int>(D3D_GetDevice()->GetHeadWidth(headIndex))),
    static_cast<float>(static_cast<unsigned int>(D3D_GetDevice()->GetHeadHeight(headIndex)))
  );

  return 1;
}

void moho::CBloomRenderer::RenderToBlur(
  const char* const technique,
  std::shared_ptr<ID3DRenderTarget> texture
)
{
  CRenFrame& frame = mCompositeFrame;
  frame.mName = technique;

  frame.SetTexture(0u, texture);
  frame.Render(static_cast<int>(mWidth), static_cast<int>(mHeight));
}

void moho::CBloomRenderer::RenderToBackBuffer(
  std::shared_ptr<ID3DRenderTarget> texture,
  const float room
)
{
  CRenFrame& frame = mExtractFrame;
  // Added in our engine implementation (ren_HdrBloomRoom): the pass that stops short of white.
  frame.mName = effectcover::BindBloomRoom(room) ? "TScfaFrameAddRoom" : "TFrameAdd";
  frame.SetTexture(0u, texture);

  scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
  scfa::gal::DeviceContext* const context = device->GetDeviceContext();
  const scfa::gal::Head& head = context->GetHead(mHead);
  frame.Render(static_cast<int>(head.mWidth), static_cast<int>(head.mHeight));
}

/**
 * `amount` is the glow-copy bias. An earlier revision read those two slots as one and hard-wired GlowCopyAdd = 1.0.
 */
void moho::CBloomRenderer::DoBloom(
  const float amount,
  const float room,
  const bool leaveOnto
)
{
  // Both targets must be present.
  if (mRenderTargets[0].get() == nullptr || mRenderTargets[1].get() == nullptr) {
    return;
  }

  scfa::gal::Device* const deviceInstance = scfa::gal::Device::GetInstance();

  std::shared_ptr<CD3DDepthStencil> activeDepthStencil;
  ID3DDepthStencil* const depthStencil = D3D_GetDevice()->GetDepthStencil(activeDepthStencil).get();

  D3DVIEWPORT9 savedViewport{};

  // Acquire this head's writer-lock render target, then StretchRect it into
  // the blur target. This seeds the blur target with the current back buffer.
  std::shared_ptr<ID3DRenderTarget> writerLock;
  D3D_GetDevice()->GetWriterLock1(writerLock, static_cast<int>(mHead));
  // Added in our engine implementation (ren_BloomLean): the extract reads the head itself, and the blurs read less.
  LeanBloom& lean = LeanBloom::Get();
  ID3DRenderTarget::SurfaceHandle headSurface{};
  ID3DRenderTarget::SurfaceHandle surfaces[2]{};
  if (writerLock && lean.IsActive()) {
    (void)writerLock->GetSurface(headSurface);
    (void)mRenderTargets[0]->GetSurface(surfaces[0]);
    (void)mRenderTargets[1]->GetSurface(surfaces[1]);
  }
  const bool drawsLean = headSurface && surfaces[0] && surfaces[1];
  if (!drawsLean) {
    D3D_GetDevice()->SetViewRect(writerLock.get(), mRenderTargets[1].get(), nullptr, nullptr);
  }

  // Save the current device viewport, then install a full-frame viewport
  // (0,0,width,height,0,1) for the post-process passes.
  deviceInstance->GetViewport(&savedViewport);

  D3DVIEWPORT9 bloomViewport{};
  bloomViewport.X = 0u;
  bloomViewport.Y = 0u;
  bloomViewport.Width = mWidth;
  bloomViewport.Height = mHeight;
  bloomViewport.MinZ = 0.0f;
  bloomViewport.MaxZ = 1.0f;
  deviceInstance->SetViewport(&bloomViewport);

  if (shaderVarFrameGlowCopyAdd.Exists()) {
    shaderVarFrameGlowCopyAdd.SetFloat(amount);
  }

  // Copy the glowing scene into the extract target, sourced from the blur
  // target.
  const int width = static_cast<int>(mWidth);
  const int height = static_cast<int>(mHeight);
  D3D_GetDevice()->SetRenderTarget1(mRenderTargets[0].get(), depthStencil, false, 0, 1.0f, 0);
  if (drawsLean) {
    lean.Extract(*headSurface, width, height, amount);
  } else {
    RenderToBlur("TCopyGlowingStuff", mRenderTargets[1]);
  }

  // Ping-pong Gaussian blur: horizontal pass reads the glow target and writes
  // the blur target, vertical pass reads the blur target and writes the glow
  // target, repeated ren_BloomBlurCount times.
  for (int pass = 0; pass < ren_BloomBlurCount; ++pass) {
    D3D_GetDevice()->SetRenderTarget1(mRenderTargets[1].get(), depthStencil, false, 0, 1.0f, 0);
    if (drawsLean) {
      lean.Blur(*surfaces[0], width, height, false);
    } else {
      RenderToBlur("TBlurHorizontal", mRenderTargets[0]);
    }

    D3D_GetDevice()->SetRenderTarget1(mRenderTargets[0].get(), depthStencil, false, 0, 1.0f, 0);
    if (drawsLean) {
      lean.Blur(*surfaces[1], width, height, true);
    } else {
      RenderToBlur("TBlurVertical", mRenderTargets[1]);
    }
  }

  // Restore the saved viewport, rebind this head's back buffer as the render
  // target, and additively composite the accumulated glow onto it.
  deviceInstance->SetViewport(&savedViewport);
  D3D_GetDevice()->SetRenderTarget2(static_cast<int>(mHead), false, 0, 1.0f, 0);
  if (!leaveOnto) {
    RenderToBackBuffer(mRenderTargets[0], room);
  }
}
