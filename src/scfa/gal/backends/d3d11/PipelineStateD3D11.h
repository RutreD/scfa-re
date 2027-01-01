// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the Direct3D 11 counterparts of
// PipelineStateD3D10 and CursorD3D10.

#include <cstdint>

#include <d3d11.h>
#include <wrl/client.h>

#include <memory>
#include "scfa/gal/PipelineState.hpp"
#include "platform/Platform.h"

namespace scfa::gal
{
  class CursorContext;
  class Texture;

  /**
   * The two fixed state packs of the D3D10 backend (`CreateState1`, and
   * `CreateState2`), plus FAF's colour-write and wireframe overrides, which the
   * D3D10 backend keeps in file statics.
   */
  class PipelineStateD3D11 final : public PipelineState
  {
  public:
    PipelineStateD3D11(ID3D11Device* device, ID3D11DeviceContext* immediate);
    ~PipelineStateD3D11() override;

    /**
     * Binds the start-up pack: no culling, ALWAYS depth, linear wrap sampler on every slot.
     */
    void SetDeviceState();
    /**
     * Unbinds every pixel-shader resource slot.
     */
    void ClearTextures();
    /**
     * Binds the pack every technique begins with: back-face culling, LESS_EQUAL depth.
     */
    void BeginTechnique();
    void EndTechnique();

    void SetColorWriteMask(bool writeColor, bool writeAlpha) noexcept;
    void SetWireframe(
      bool enabled
    ) noexcept
    {
      mWireframe = enabled;
    }

    /**
     * Lays the colour-write mask and wireframe fill over the state an effect pass just bound, as D3D9 does with
     * COLORWRITEENABLE / FILLMODE: only where the pass sets no blend (rasterizer) state of its own.
     */
    void ApplyOverrides(bool passSetsBlend, bool passSetsRasterizer);

  private:
    Microsoft::WRL::ComPtr<ID3D11Device> mDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> mImmediate;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> mStartupRasterizer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mStartupDepthStencil;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mStartupBlend;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> mStartupSampler;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> mTechniqueRasterizer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mTechniqueDepthStencil;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mTechniqueBlend;
    UINT8 mColorWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    bool mWireframe = false;
  };
} // namespace scfa::gal
