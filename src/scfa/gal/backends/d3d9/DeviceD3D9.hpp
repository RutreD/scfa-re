// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include <d3d9.h>

#include <memory>
#include <memory>
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/backends/d3d9/AdapterD3D9.hpp"
#include "scfa/gal/backends/d3d9/AdapterModeD3D9.hpp"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

namespace scfa
{
  namespace gal
  {
    class Head;
    class DeviceContext;
    class Device;
    class CursorContext;
    class OutputContext;
    class CubeRenderTargetContext;
    class DepthStencilTargetContext;
    class EffectContext;
    class IndexBufferContext;
    class RenderTargetContext;
    class TextureContext;
    class VertexBufferContext;
    class CubeRenderTargetD3D9;
    class DepthStencilTargetD3D9;
    class EffectD3D9;
    class IndexBufferD3D9;
    class PipelineStateD3D9;
    class RenderTargetD3D9;
    class TextureD3D9;
    class VertexBufferD3D9;
    class VertexFormatD3D9;

    class DeviceD3D9 : public Device
    {
    public:
      /**
       * Builds an empty device; `Setup` brings it up.
       */
      DeviceD3D9();

      /**
       * Runs `Shutdown`, then destroys the members.
       */
      ~DeviceD3D9() override;
      /**
       * Returns the global D3D9 log-storage lane used by this backend.
       */
      void* GetLog() override;
      /**
       * Dispatches `Func1` pre-hook and returns the embedded device-context lane.
       */
      DeviceContext* GetDeviceContext() override;
      /**
       * Returns the retained current thread-id lane.
       */
      int GetCurThreadId() override;
      void Func1() const override;
      void GetModesForAdapter(fa::vector<HeadAdapterMode>& outModes, int adapterIndex) override;
      /**
       * Returns head `headIndex`'s output context from the array.
       */
      OutputContext* GetHeadOutputContext(unsigned int headIndex) override;
      /**
       * The const overload of slot 7.
       */
      const OutputContext* GetHeadOutputContext(unsigned int headIndex) const override;
      /**
       * Runs the `Func1` pre-hook and returns the device's pipeline state.
       */
      std::shared_ptr<PipelineState> GetPipelineState() override;
      /**
       * Runs the `Func1` pre-hook, then builds the effect from the compiled cache (`CreateEffectFromCachedBinary`) when
       * `context.mUseCache` is set and from source (`CreateEffectFromSourceBuffer`) otherwise.
       */
      std::shared_ptr<Effect> CreateEffect(const EffectContext& context) override;
      /**
       * Creates one D3D9 texture (empty, or decoded from in-memory file data)
       * and wraps it in a `TextureD3D9`.
       */
      std::shared_ptr<Texture> CreateTexture(const TextureContext* context) override;
      /**
       * Creates one `D3DUSAGE_RENDERTARGET` texture of the context's size and
       * format in the default pool and wraps it in a `RenderTargetD3D9`.
       */
      std::shared_ptr<RenderTarget> CreateRenderTarget(const RenderTargetContext* context) override;
      /**
       * Creates one render-target cube texture and wraps it in a
       * `CubeRenderTargetD3D9`.
       */
      std::shared_ptr<CubeRenderTarget> CreateCubeRenderTarget(const CubeRenderTargetContext* context) override;
      /**
       * Creates one depth/stencil surface and wraps it in a
       * `DepthStencilTargetD3D9`.
       */
      std::shared_ptr<DepthStencilTarget> CreateDepthStencilTarget(const DepthStencilTargetContext* context) override;
      /**
       * Creates the D3D9 vertex declaration for gal vertex format
       * `formatCode` and wraps it in a `VertexFormatD3D9`.
       */
      std::shared_ptr<VertexFormat> CreateVertexFormat(std::uint32_t formatCode) override;
      /**
       * Creates one D3D9 vertex buffer described by `context`.
       */
      std::shared_ptr<VertexBuffer> CreateVertexBuffer(const VertexBufferContext* context) override;
      /**
       * Creates one D3D9 index buffer described by `context`.
       */
      std::shared_ptr<IndexBuffer> CreateIndexBuffer(const IndexBufferContext* context) override;
      /**
       * Reads a colour target back into a system-memory texture: `IDirect3DDevice9::GetRenderTargetData` from the
       * target's surface into level 0 of `destination`.
       */
      void GetRenderTargetData(
        const std::shared_ptr<RenderTarget>& source,
        const std::shared_ptr<Texture>& destination
      ) override;
      /**
       * Blits one colour target's surface into another with linear filtering.
       */
      void StretchRect(
        const std::shared_ptr<RenderTarget>& source,
        const std::shared_ptr<RenderTarget>& destination,
        const RECT* sourceRect,
        const RECT* destinationRect
      ) override;
      /**
       * Copies a region of one texture's level 0 into another through
       * `D3DXLoadSurfaceFromSurface`.
       */
      void UpdateSurface(
        const std::shared_ptr<Texture>& source,
        const std::shared_ptr<Texture>& destination,
        const RECT* sourceRect,
        const RECT* destinationRect
      ) override;
      /**
       * Writes one cube render target's texture to `filePath` as DDS.
       */
      void
      SaveCubeRenderTarget(const std::shared_ptr<CubeRenderTarget>& cubeTarget, const fa::string& filePath) override;
      /**
       * Writes one colour target's surface to `filePath` in image format
       * `fileFormat`.
       */
      void SaveRenderTarget(
        const std::shared_ptr<RenderTarget>& renderTarget,
        const fa::string& filePath,
        int fileFormat
      ) override;
      /**
       * Encodes one texture's level 0 to `filePath`, or into `outBuffer` when
       * it is non-null.
       */
      void SaveTexture(
        const std::shared_ptr<Texture>& texture,
        const fa::string& filePath,
        int fileFormat,
        scfa::MemBuffer<char>* outBuffer
      ) override;
      /**
       * Decodes one texture payload from memory and exports block-compressed bytes.
       */
      void GetTexture2D(
        const void* sourceData,
        std::uint32_t sourceBytes,
        scfa::MemBuffer<char>* outTextureData,
        std::uint32_t* outWidth,
        int* outHeight
      ) override;
      /**
       * Dispatches `Func1`, clears caller weak-handle output, and consumes one temporary
       * shared-handle argument by value.
       */
      std::weak_ptr<void>*
      Func7(std::weak_ptr<void>* outWeakHandle, std::shared_ptr<void> temporarySharedHandle) override;
      /**
       * Resets the native D3D9 device for `context`, then rebuilds the
       * capabilities, the heads, the pipeline state and the frame event query.
       */
      void Reset(DeviceContext* context) override;
      /**
       * `Reset(&mDeviceContext)`, through the slot.
       */
      void Reset() override;
      /**
       * Probes native cooperative-level state and maps D3D9 result values into backend
       * status tokens (`0`, `1`, `2`).
       */
      int TestCooperativeLevel() override;
      /**
       * Begins one native D3D9 scene and issues one begin marker on the retained frame
       * event query when available.
       */
      void BeginScene() override;
      /**
       * Ends one native D3D9 scene and throws on failing HRESULT.
       */
      void EndScene() override;
      /**
       * Flushes pending frame-event query data then presents the native swap chain.
       */
      void Present() override;
      /**
       * Resolves one level-0 cursor surface from context texture lanes and binds cursor
       * hotspot/surface properties on the native device.
       */
      void SetCursor(const CursorContext* context) override;
      void InitCursor() override;
      /**
       * bool
       *
       * Dispatches `Func1` pre-hook then forwards to native D3D9 `ShowCursor`.
       */
      int ShowCursor(bool show) override;
      /**
       * Binds one viewport payload on the native D3D9 device lane.
       */
      void SetViewport(const D3DVIEWPORT9* viewport) override;
      /**
       * Reads one native D3D9 viewport into caller-provided payload storage.
       */
      void GetViewport(D3DVIEWPORT9* outViewport) override;
      /**
       * Applies output target/depth-stencil surface bindings from one output-context
       * payload onto the native D3D9 device.
       */
      void ClearTarget(const OutputContext* context) override;
      // Slot 37 is scfa::gal::Device::GetContext.

      /**
       * Derives native D3D clear-mask bits from caller booleans and dispatches one clear
       * with packed color/depth/stencil payload.
       */
      void Clear(
        bool clearTarget,
        bool clearZbuffer,
        bool clearStencil,
        std::uint32_t color,
        float depth,
        int stencil
      ) override;
      /**
       * Dispatches `Func1` pre-hook then clears bound textures through pipeline-state helper.
       */
      void ClearTextures() override;
      /**
       * Binds `vertexFormat`'s D3D9 vertex declaration.
       */
      void SetVertexDeclaration(std::shared_ptr<VertexFormat> vertexFormat) override;
      /**
       * Binds one vertex stream and sets its instancing frequency.
       */
      void SetVertexBuffer(
        std::uint32_t streamSlot,
        std::shared_ptr<VertexBuffer> vertexBuffer,
        int streamFrequencyToken,
        int startVertex
      ) override;
      /**
       * Binds `indexBuffer` as the device's index source.
       */
      void SetBufferIndices(std::shared_ptr<IndexBuffer> indexBuffer) override;
      /**
       * Validates retained pipeline state and forwards one fog-state payload to
       * the pipeline-state owner.
       */
      void SetFogState(bool enable, const Matrix* projection, float fogStart, float fogEnd, int fogColor) override;
      /**
       * bool
       *
       * Validates retained pipeline state and forwards one wireframe-mode toggle.
       */
      void SetWireframeState(bool enabled) override;
      /**
       * bool,bool Validates retained pipeline state and forwards color-write mask toggles.
       */
      void SetColorWriteState(bool writeColor, bool writeAlpha) override;
      /**
       * Validates the topology and issues one indexed draw.
       */
      void DrawIndexedPrimitive(const DrawIndexedContext* context) override;
      /**
       * Validates the topology and issues one non-indexed draw.
       */
      void DrawPrimitive(const DrawContext* context) override;
      /**
       * Validates retained pipeline state then forwards begin-technique state
       * setup.
       */
      void BeginTechnique() override;
      /**
       * Validates retained pipeline state then forwards end-technique cleanup.
       */
      void EndTechnique() override;

      /**
       * Added in our engine implementation (`ren_Info`). Reports the adapter identifier, shader model, available
       * texture memory and presentation state, plus the DXGI budget and usage of the same adapter when DXGI can see it.
       */
      bool GetRuntimeInfo(DeviceRuntimeInfo& out) override;

      /**
       * Brings the device up for `context`: Direct3D, the device, adapters,
       * capabilities, heads, pipeline state and the frame event query.
       */
      void Setup(const DeviceContext* context);

      /**
       * Releases everything `Setup` built and empties the device context.
       */
      void Shutdown();

      /**
       * Builds one reset-parameter block for the requested head index.
       */
      D3DPRESENT_PARAMETERS*
      GetHeadParameters(D3DPRESENT_PARAMETERS* outParameters, const DeviceContext* context, unsigned int headIndex);

      /**
       * Writes reset-parameter blocks for all heads in the supplied context.
       */
      void GetDeviceParameters(D3DPRESENT_PARAMETERS* outParameters, const DeviceContext* context);

      /**
       * Recreates per-head backbuffer/depth wrappers after reset.
       */
      void CreateHeads();

      /**
       * Copies device-context capabilities, probes format/multisample support,
       * and updates shader/capability profile lanes.
       */
      int BuildDeviceCapabilities(const DeviceContext* context);

      /**
       * Compiles the context's source with its macros, creates the D3DX effect, points it at the pipeline state's state
       * manager, writes the compiled bytes to the cache path when it can open it.
       */
      std::shared_ptr<Effect> CreateEffectFromSourceBuffer(const EffectContext& context);

      /**
       * Loads the compiled bytes from the context's cache path, creates the D3DX effect from them, points it at the
       * pipeline state's state manager and wraps the result in an `EffectD3D9`.
       */
      std::shared_ptr<Effect> CreateEffectFromCachedBinary(const EffectContext& context);

      /**
       * Added in our engine implementation.
       */
      [[nodiscard]] bool SupportsVertexTextureFormat(std::uint32_t textureFormat);

    public:
      int mCurThreadId = 0; // thread that ran Setup
      fa::vector<AdapterD3D9> mAdapters;
      DeviceContext mDeviceContext{DeviceApi::Unset}; // the context actually in force
      std::shared_ptr<PipelineStateD3D9> mPipelineState;
      IDirect3D9* mDirect3D = nullptr;
      IDirect3DDevice9* mDevice = nullptr;
      OutputContext* mHeads = nullptr;             // one per head, new[]'d by CreateHeads
      IDirect3DQuery9* mFrameEventQuery = nullptr; // D3DQUERYTYPE_EVENT
    };
  } // namespace gal
} // namespace scfa
