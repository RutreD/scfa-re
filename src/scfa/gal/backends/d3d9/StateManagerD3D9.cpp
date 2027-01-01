// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "StateManagerD3D9.hpp"

#include <bit>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <Windows.h>
#include "scfa/core/utils/Logging.h"

namespace scfa::gal
{
  namespace
  {
    /**
     * IID_ID3DXEffectStateManager, {79AAB587-6DBC-4FA7-82DE-37FA1781C5CE}
     * (d3dx9effect.h).
     */
    constexpr GUID kIIDEffectStateManager =
      {0x79AAB587, 0x6DBC, 0x4FA7, {0x82, 0xDE, 0x37, 0xFA, 0x17, 0x81, 0xC5, 0xCE}};
  } // namespace

  /**
   * Binds the device with a zero reference count and empty caches.
   */
  StateManagerD3D9::StateManagerD3D9(
    IDirect3DDevice9* const device
  )
    : uses_(0)
    , device_(device)
    , activeVertexShader_(nullptr)
    , activePixelShader_(nullptr)
    , activeFvf_(0)
  {}

  /**
   * Hands out `this`, add-ref'd, for IUnknown and ID3DXEffectStateManager.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::QueryInterface(
    REFIID riid,
    void** const outObject
  )
  {
    if (riid == IID_IUnknown || riid == kIIDEffectStateManager) {
      *outObject = this;
      AddRef();
      return S_OK;
    }

    *outObject = nullptr;
    return E_NOINTERFACE;
  }

  /**
   * Atomically increments `uses_`.
   */
  ULONG STDMETHODCALLTYPE StateManagerD3D9::AddRef()
  {
    return static_cast<ULONG>(InterlockedIncrement(&uses_));
  }

  /**
   * Atomically decrements `uses_` and deletes this object at zero.
   */
  ULONG STDMETHODCALLTYPE StateManagerD3D9::Release()
  {
    const LONG remaining = InterlockedDecrement(&uses_);
    if (remaining != 0) {
      return static_cast<ULONG>(remaining);
    }

    delete this;
    return 0;
  }

  /**
   * Sets a render state unless the device already holds that value.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetRenderState(
    const D3DRENDERSTATETYPE state,
    const DWORD value
  )
  {
    const bool changed = renderStateCache_.Update(state, value);
    if (!changed) {
      return S_OK;
    }

    return device_->SetRenderState(state, value);
  }

  /**
   * `SetRenderState` with the float's bits as the value.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetRenderStateFlt(
    const D3DRENDERSTATETYPE state,
    const float value
  )
  {
    return SetRenderState(state, std::bit_cast<DWORD>(value));
  }

  /**
   * Sets a sampler state unless the device already holds that value. Only
   * samplers 0-15 are cached; the rest always reach the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetSamplerState(
    const DWORD sampler,
    const D3DSAMPLERSTATETYPE type,
    const DWORD value
  )
  {
    const bool changed = sampler >= 16 || samplerStateCache_[sampler].Update(type, value);
    if (!changed) {
      return S_OK;
    }

    return device_->SetSamplerState(sampler, type, value);
  }

  /**
   * Sets a texture-stage state unless the device already holds that value.
   * Only stages 0-7 are cached; the rest always reach the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetTextureStageState(
    const DWORD stage,
    const D3DTEXTURESTAGESTATETYPE type,
    const DWORD value
  )
  {
    if (stage < 8 && !textureStageStateCache_[stage].Update(type, value)) {
      return S_OK;
    }

    return device_->SetTextureStageState(stage, type, value);
  }

  /**
   * `SetTextureStageState` with the float's bits as the value.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetTextureStageStateFlt(
    const DWORD stage,
    const D3DTEXTURESTAGESTATETYPE type,
    const float value
  )
  {
    return SetTextureStageState(stage, type, std::bit_cast<DWORD>(value));
  }

  /**
   * Binds a texture straight to the device; textures are not cached.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetTexture(
    const DWORD stage,
    IDirect3DBaseTexture9* const texture
  )
  {
    return device_->SetTexture(stage, texture);
  }

  /**
   * Sets the N-patch segment count on the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetNPatchMode(
    const FLOAT numSegments
  )
  {
    return device_->SetNPatchMode(numSegments);
  }

  /**
   * Binds a vertex shader unless it is already the active one.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetVertexShader(
    IDirect3DVertexShader9* const shader
  )
  {
    if (activeVertexShader_ == shader) {
      return S_OK;
    }

    activeVertexShader_ = shader;
    return device_->SetVertexShader(shader);
  }

  /**
   * Uploads float4 vertex-shader constants.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetVertexShaderConstantF(
    const UINT registerIndex,
    const FLOAT* const constantData,
    const UINT registerCount
  )
  {
    return device_->SetVertexShaderConstantF(registerIndex, constantData, registerCount);
  }

  /**
   * Uploads int4 vertex-shader constants.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetVertexShaderConstantI(
    const UINT registerIndex,
    const INT* const constantData,
    const UINT registerCount
  )
  {
    return device_->SetVertexShaderConstantI(registerIndex, constantData, registerCount);
  }

  /**
   * Uploads boolean vertex-shader constants.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetVertexShaderConstantB(
    const UINT registerIndex,
    const BOOL* const constantData,
    const UINT registerCount
  )
  {
    return device_->SetVertexShaderConstantB(registerIndex, constantData, registerCount);
  }

  /**
   * Binds a pixel shader unless it is already the active one.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetPixelShader(
    IDirect3DPixelShader9* const shader
  )
  {
    if (activePixelShader_ == shader) {
      return S_OK;
    }

    activePixelShader_ = shader;
    return device_->SetPixelShader(shader);
  }

  /**
   * Uploads float4 pixel-shader constants.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetPixelShaderConstantF(
    const UINT registerIndex,
    const FLOAT* const constantData,
    const UINT registerCount
  )
  {
    return device_->SetPixelShaderConstantF(registerIndex, constantData, registerCount);
  }

  /**
   * Uploads int4 pixel-shader constants.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetPixelShaderConstantI(
    const UINT registerIndex,
    const INT* const constantData,
    const UINT registerCount
  )
  {
    return device_->SetPixelShaderConstantI(registerIndex, constantData, registerCount);
  }

  /**
   * Uploads boolean pixel-shader constants.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetPixelShaderConstantB(
    const UINT registerIndex,
    const BOOL* const constantData,
    const UINT registerCount
  )
  {
    return device_->SetPixelShaderConstantB(registerIndex, constantData, registerCount);
  }

  /**
   * Sets the FVF unless it is already the active one.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetFVF(
    const DWORD fvf
  )
  {
    if (activeFvf_ == fvf) {
      return S_OK;
    }

    activeFvf_ = fvf;
    return device_->SetFVF(fvf);
  }

  /**
   * Sets a transform on the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetTransform(
    const D3DTRANSFORMSTATETYPE state,
    const D3DMATRIX* const matrix
  )
  {
    return device_->SetTransform(state, matrix);
  }

  /**
   * Sets the material on the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetMaterial(
    const D3DMATERIAL9* const material
  )
  {
    return device_->SetMaterial(material);
  }

  /**
   * Sets one light on the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::SetLight(
    const DWORD index,
    const D3DLIGHT9* const light
  )
  {
    return device_->SetLight(index, light);
  }

  /**
   * Enables or disables one light on the device.
   */
  HRESULT STDMETHODCALLTYPE StateManagerD3D9::LightEnable(
    const DWORD index,
    const BOOL enable
  )
  {
    return device_->LightEnable(index, enable);
  }

  /**
   * Destroys the caches: the texture-stage and sampler arrays through
   * `eh vector destructor iterator`, then the render-state cache.
   */
  StateManagerD3D9::~StateManagerD3D9() = default;
} // namespace scfa::gal
