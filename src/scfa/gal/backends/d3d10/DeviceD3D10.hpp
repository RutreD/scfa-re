// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <d3d10.h>
#include <d3dx10async.h>
#include <d3dx10core.h>
#include <d3dx10tex.h>
#include <dxgi.h>

#include "AdapterD3D10.hpp"
#include "CursorD3D10.hpp"
#include <memory>
#include <memory>
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/Texture.hpp"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

namespace scfa
{
  namespace gal
  {
    class Device;
    class OutputContext;
    class CursorContext;
    class DeviceContext;
    class DrawContext;
    class DrawIndexedContext;
    class CubeRenderTargetContext;
    class DepthStencilTargetContext;
    class EffectContext;
    class IndexBufferContext;
    class RenderTargetContext;
    class TextureContext;
    class VertexBufferContext;
    class CubeRenderTargetD3D10;
    class DepthStencilTargetD3D10;
    class Effect;
    class EffectD3D10;
    class PipelineStateD3D10;
    class IndexBufferD3D10;
    class RenderTargetD3D10;
    class TextureD3D10;
    class VertexBufferD3D10;
    class VertexFormatD3D10;
    class IndexBuffer;
    class PipelineState;
    class VertexBuffer;
    class VertexFormat;

    class DeviceD3D10 : public Device
    {
    public:
      /**
       * Releases the device objects and unloads the D3D10 modules, then
       * destroys the members.
       */
      ~DeviceD3D10() override;
      /**
       * Returns the retained device log-storage lane.
       */
      void* GetLog() override;
      /**
       * Returns the retained device-context pointer lane.
       */
      DeviceContext* GetDeviceContext() override;
      /**
       * Returns the current thread-id lane.
       */
      int GetCurThreadId() override;
      void Func1() const override;
      void GetModesForAdapter(fa::vector<HeadAdapterMode>& outModes, int adapterIndex) override;
      /**
       * Returns head `headIndex`'s output context from `mHeadOutputContexts`.
       */
      OutputContext* GetHeadOutputContext(unsigned int headIndex) override;
      /**
       * The const overload of slot 7.
       */
      const OutputContext* GetHeadOutputContext(unsigned int headIndex) const override;
      /**
       * Returns the device's pipeline state.
       */
      std::shared_ptr<PipelineState> GetPipelineState() override;
      /**
       * Compiles the context's source with the D3D10 state macros added and wraps the result in an `EffectD3D10`,
       * constructed straight into the caller's return slot.
       */
      std::shared_ptr<Effect> CreateEffect(const EffectContext& context) override;
      /**
       * Creates one texture with its shader-resource view and wraps both in a
       * `TextureD3D10`.
       */
      std::shared_ptr<Texture> CreateTexture(const TextureContext* context) override;
      /**
       * Creates one render-target texture with its RTV/SRV pair and wraps them
       * in a `RenderTargetD3D10`.
       */
      std::shared_ptr<RenderTarget> CreateRenderTarget(const RenderTargetContext* context) override;
      /**
       * Returns an empty `CubeRenderTargetD3D10`; D3D10 has no cube targets.
       */
      std::shared_ptr<CubeRenderTarget> CreateCubeRenderTarget(const CubeRenderTargetContext* context) override;
      /**
       * Creates one depth texture with its DSV (and SRV when sampleable) and
       * wraps them in a `DepthStencilTargetD3D10`.
       */
      std::shared_ptr<DepthStencilTarget> CreateDepthStencilTarget(const DepthStencilTargetContext* context) override;
      /**
       * Builds the input layout for gal vertex format `formatToken`.
       */
      std::shared_ptr<VertexFormat> CreateVertexFormat(std::uint32_t formatToken) override;
      /**
       * Creates one GPU vertex buffer and its staging buffer.
       */
      std::shared_ptr<VertexBuffer> CreateVertexBuffer(const VertexBufferContext* context) override;
      /**
       * Creates one GPU index buffer and its staging buffer.
       */
      std::shared_ptr<IndexBuffer> CreateIndexBuffer(const IndexBufferContext* context) override;
      /**
       * Copies one colour target's texture into `destination` with a native
       * `CopyResource`.
       */
      void GetRenderTargetData(
        const std::shared_ptr<RenderTarget>& source,
        const std::shared_ptr<Texture>& destination
      ) override;
      /**
       * Copies directly when source and destination match in size and format;
       * otherwise draws the source into the destination through the RTT effect.
       */
      void StretchRect(
        const std::shared_ptr<RenderTarget>& source,
        const std::shared_ptr<RenderTarget>& destination,
        const RECT* sourceRect,
        const RECT* destinationRect
      ) override;
      /**
       * Copies directly when the two textures match in size and format; otherwise round-trips the source through an
       * encoded blob. Only the destination rectangle's top-left corner is used.
       */
      void UpdateSurface(
        const std::shared_ptr<Texture>& source,
        const std::shared_ptr<Texture>& destination,
        const RECT* sourceRect,
        const RECT* destinationRect
      ) override;
      /**
       * D3D10 cannot save a cube target (`ret 8`).
       */
      void
      SaveCubeRenderTarget(const std::shared_ptr<CubeRenderTarget>& cubeTarget, const fa::string& filePath) override;
      /**
       * Writes one colour target's texture to `filePath` in image format
       * `fileFormat`.
       */
      void SaveRenderTarget(
        const std::shared_ptr<RenderTarget>& renderTarget,
        const fa::string& filePath,
        int fileFormat
      ) override;
      /**
       * Encodes one texture to `filePath`, or into `outBuffer` when it is
       * non-null.
       */
      void SaveTexture(
        const std::shared_ptr<Texture>& texture,
        const fa::string& filePath,
        int fileFormat,
        scfa::MemBuffer<char>* outBuffer
      ) override;
      /**
       * Decodes one texture resource from in-memory bytes and exports mapped blocks
       * into caller `MemBuffer`, writing decoded width/height lanes.
       */
      void GetTexture2D(
        const void* sourceData,
        std::uint32_t sourceBytes,
        scfa::MemBuffer<char>* outTextureData,
        std::uint32_t* outWidth,
        int* outHeight
      ) override;
      /**
       * Resets caller weak-handle output lane and consumes one temporary shared-handle
       * argument by value.
       */
      std::weak_ptr<void>*
      Func7(std::weak_ptr<void>* outWeakHandle, std::shared_ptr<void> temporarySharedHandle) override;
      /**
       * Nothing: D3D10 has no device reset (`ret 4`).
       */
      void Reset(DeviceContext* context) override;
      /**
       * Nothing, for the same reason.
       */
      void Reset() override;
      int TestCooperativeLevel() override;
      void BeginScene() override;
      void EndScene() override;
      /**
       * Presents each retained swapchain and throws on first failing HRESULT.
       */
      void Present() override;
      /**
       * Delegates cursor rebuild/apply state to the retained `CursorD3D10` lane.
       */
      void SetCursor(const CursorContext* context) override;
      /**
       * Delegates cursor initialization validation to the retained
       * `CursorD3D10` lane.
       */
      void InitCursor() override;
      /**
       * bool Delegates native cursor show/hide loop control to the retained `CursorD3D10` lane.
       */
      int ShowCursor(bool show) override;
      /**
       * Binds one native viewport using caller-provided D3D10 viewport payload.
       */
      void SetViewport(const D3DVIEWPORT9* viewport) override;
      /**
       * Reads one native viewport and copies it into caller-provided payload.
       */
      void GetViewport(D3DVIEWPORT9* outViewport) override;
      /**
       * `Device::ClearTarget` (the base copy of the context), then binds its render-target and depth-stencil views.
       * Slot 37 (`GetContext`) is the base's own body in this vtable too.
       */
      void ClearTarget(const OutputContext* context) override;
      /**
       * bool,bool,bool,uint32_t,float,int
       *
       * Clears the bound colour and/or depth-stencil views.
       */
      void Clear(
        bool clearColor,
        bool clearDepth,
        bool clearStencil,
        std::uint32_t packedColor,
        float depth,
        int stencil
      ) override;
      /**
       * Tail-calls the pipeline state's `ClearTextures`.
       */
      void ClearTextures() override;
      /**
       * Binds `vertexFormat`'s input layout.
       */
      void SetVertexDeclaration(std::shared_ptr<VertexFormat> vertexFormat) override;
      /**
       * Binds one vertex stream and records its frequency.
       */
      void SetVertexBuffer(
        std::uint32_t streamSlot,
        std::shared_ptr<VertexBuffer> vertexBuffer,
        int streamFrequencyToken,
        int startVertex
      ) override;
      /**
       * Binds `indexBuffer` as the index source.
       */
      void SetBufferIndices(std::shared_ptr<IndexBuffer> indexBuffer) override;
      void SetFogState(bool enable, const Matrix* projection, float fogStart, float fogEnd, int fogColor) override;
      void SetWireframeState(bool enabled) override;
      void SetColorWriteState(bool writeColor, bool writeAlpha) override;
      /**
       * Applies topology mapping and dispatches indexed draw or indexed-instanced draw.
       */
      void DrawIndexedPrimitive(const DrawIndexedContext* context) override;
      /**
       * Applies topology mapping and dispatches draw or draw-instanced.
       */
      void DrawPrimitive(const DrawContext* context) override;
      /**
       * Tail-calls the pipeline state's `BeginTechnique`.
       */
      void BeginTechnique() override;
      /**
       * Tail-calls the pipeline state's (empty) `EndTechnique`.
       */
      void EndTechnique() override;

      /**
       * Dynamically resolves required D3D10/D3DX10/DXGI module exports used by
       * backend startup.
       */
      void DynamicLink();

      /**
       * Enumerates DXGI adapters, probes adapter output mode caches, and stores
       * valid adapters into the backend adapter list.
       */
      int SetupDXGIDevice();

      /**
       * Builds RTT helper effect/state resources (effect, technique, quad VB,
       * and input layout) used by stretch-rect paths.
       */
      void SetUpRTT();

      /**
       * Copies the requested device context into runtime, validates requested
       * head count, and populates per-head format/sample capability lanes.
       */
      std::uint32_t CheckAvailableFormats(DeviceContext* context);

      /**
       * Reports whether vertex shaders can read a texture of gal format `textureFormat`. Direct3D 10 has no per-stage
       * texture caps, so any format a shader can sample as a 2D texture qualifies. Added in our engine implementation.
       */
      [[nodiscard]] bool SupportsVertexTextureFormat(std::uint32_t textureFormat);

      /**
       * Creates per-head backbuffer render/depth target wrappers and stores
       * them in the runtime output-context array.
       */
      void CreateRenderTargets();

      /**
       * Executes full D3D10 startup setup chain for one requested device context (dynamic link,
       * DXGI/device/swapchain/effects/state/capability initialization).
       */
      void Setup(DeviceContext* context);

      /**
       * Builds the output context, zeroes the module/export/COM lanes, builds the embedded device context with no heads
       * and arms the cursor.
       */
      DeviceD3D10();

      /**
       * Releases everything `Setup` built - head targets, swap chains, adapters, pipeline state, the factory, the
       * device, the two helper effects and the RTT quad - empties the context and the log, and unloads dxgi.dll.
       */
      void Shutdown();

      /**
       * Draws `source` into `destination`, a `width` x `height` target, with the RTT effect's fullscreen strip, then
       * restores the viewport and the render targets it found bound.
       */
      void
      StretchRectBlit(UINT width, UINT height, ID3D10RenderTargetView* destination, ID3D10ShaderResourceView* source);

      /**
       * `D3D10CreateBlob` through the linked export (the call's own arguments
       * go straight through).
       */
      HRESULT CreateBlob(SIZE_T size, ID3D10Blob** outBlob);

      /**
       * `D3DX10SaveTextureToMemory` through the linked export.
       */
      HRESULT SaveTextureToMemory(ID3D10Resource* texture, D3DX10_IMAGE_FILE_FORMAT format, ID3D10Blob** outBlob);

      /**
       * Exports resolved by `DynamicLink`. d3d10.dll and dxgi.dll keep their
       * SDK signatures. d3dx10.dll is the unversioned library of the early
       * (Feb/Apr 2007) SDKs, whose loaders took fewer parameters than the June
       * 2010 headers declare: `CreateEffectFromMemory` has no `pProfile` (the
       * calls pass their HLSL flags, 0x800 and 0x1000, where that slot later
       * went) and no `pHResult`, `CreateTextureFromMemory` no `pHResult`, and
       * `SaveTextureToMemory` no `Flags`. The parameter types are the SDK's.
       */
      using D3D10CreateDeviceFn = decltype(&::D3D10CreateDevice);
      using D3D10CreateBlobFn = decltype(&::D3D10CreateBlob);
      using D3DX10CreateEffectFromMemoryFn = HRESULT(WINAPI*)(
        LPCVOID data,
        SIZE_T dataLength,
        LPCSTR sourceFileName,
        const D3D10_SHADER_MACRO* defines,
        ID3D10Include* include,
        UINT hlslFlags,
        UINT fxFlags,
        ID3D10Device* device,
        ID3D10EffectPool* effectPool,
        ID3DX10ThreadPump* pump,
        ID3D10Effect** outEffect,
        ID3D10Blob** outErrors
      );
      using D3DX10CreateTextureFromMemoryFn = HRESULT(WINAPI*)(
        ID3D10Device* device,
        LPCVOID sourceData,
        SIZE_T sourceDataSize,
        D3DX10_IMAGE_LOAD_INFO* loadInfo,
        ID3DX10ThreadPump* pump,
        ID3D10Resource** outTexture
      );
      using D3DX10SaveTextureToFileFn =
        HRESULT(WINAPI*)(ID3D10Resource* texture, D3DX10_IMAGE_FILE_FORMAT format, LPCSTR fileName);
      using D3DX10SaveTextureToMemoryFn =
        HRESULT(WINAPI*)(ID3D10Resource* texture, D3DX10_IMAGE_FILE_FORMAT format, ID3D10Blob** outBlob);
      using CreateDXGIFactoryFn = decltype(&::CreateDXGIFactory);

      /**
       * Layout from the constructor and the allocation in
       * `func_CreateDeviceD3D`. Each lane is named for what the code that fills
       * it stores there, not for what an overlay called it.
       */
      HMODULE mD3D10Module = nullptr;  // LoadLibraryA("d3d10.dll")
      HMODULE mD3DX10Module = nullptr; // LoadLibraryA("d3dx10.dll")
      HMODULE mDXGIModule = nullptr;   // LoadLibraryA("dxgi.dll")
      D3D10CreateDeviceFn mD3D10CreateDevice = nullptr;
      D3D10CreateBlobFn mD3D10CreateBlob = nullptr;
      D3DX10CreateEffectFromMemoryFn mD3DX10CreateEffectFromMemory = nullptr;
      D3DX10CreateTextureFromMemoryFn mD3DX10CreateTextureFromMemory = nullptr;
      D3DX10SaveTextureToFileFn mD3DX10SaveTextureToFileA = nullptr;
      D3DX10SaveTextureToMemoryFn mD3DX10SaveTextureToMemory = nullptr;
      CreateDXGIFactoryFn mCreateDXGIFactory = nullptr;
      int mCurThreadId = 0;
      fa::vector<fa::string> mLog{};
      DeviceContext mDeviceContext{DeviceApi::Unset};
      fa::vector<AdapterD3D10> mAdapters{};
      fa::vector<IDXGISwapChain*> mSwapChains{};
      std::shared_ptr<PipelineStateD3D10> mPipelineState{};
      IDXGIFactory* mDXGIFactory = nullptr;
      ID3D10Device* mDevice = nullptr;
      ID3D10Effect* mSignatureEffect = nullptr;       // from kSignaturePreambleEffectSource
      ID3D10Effect* mRttEffect = nullptr;             // from kRttEffectSource
      ID3D10EffectTechnique* mRttTechnique = nullptr; // GetTechniqueByName("RTT")
      ID3D10Buffer* mRttQuadVertexBuffer = nullptr;
      ID3D10InputLayout* mRttInputLayout = nullptr;
      /**
       * The frequency `SetVertexBuffer` was last given for each input slot;
       * the draws read slot 0's as the instance count. Not written by the
       * constructor; `Setup` clears all
       * sixteen before anything reads them.
       */
      std::int32_t mStreamFrequencies[16];
      OutputContext* mHeadOutputContexts = nullptr; // new[]'d, one per head
      CursorD3D10 mCursor{};
    };
  } // namespace gal
} // namespace scfa
