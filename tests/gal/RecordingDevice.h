// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/IndexBuffer.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "scfa/gal/VertexBuffer.hpp"
#include "scfa/gal/VertexBufferContext.hpp"
#include "scfa/gal/VertexFormat.hpp"

/**
 * A graphics device in main memory, for tests that call the engine's real drawing code without a graphics card: it
 * keeps the vertex and index buffers, and records every lock and every indexed draw. What no test needed yet throws.
 */
namespace scfa::gal::recording
{
  /**
   * One `VertexBuffer::Lock`, in bytes.
   */
  struct BufferLock
  {
    std::size_t offset = 0;
    std::size_t size = 0;
    MohoD3DLockFlags flags = MohoD3DLockFlags::None;
  };

  class RecordedVertexBuffer final : public VertexBuffer
  {
  public:
    explicit RecordedVertexBuffer(
      const VertexBufferContext& context
    )
    {
      mContext.AssignFrom(context);
      bytes.assign(static_cast<std::size_t>(context.vertexCount_) * context.stride_, kUnwritten);
    }

    VertexBufferContext* GetContext() override
    {
      return &mContext;
    }

    void* Lock(
      const unsigned int offset,
      const unsigned int size,
      const MohoD3DLockFlags lockFlags
    ) override
    {
      if (onLock) {
        onLock();
      }
      const std::size_t length = size != 0U ? size : bytes.size() - offset;
      if (locked || offset > bytes.size() || length > bytes.size() - offset) {
        throw std::logic_error("a vertex buffer was locked twice or outside its size");
      }
      if (lockFlags == MohoD3DLockFlags::Discard) {
        bytes.assign(bytes.size(), kUnwritten); // a card hands out other memory then
      }
      locked = true;
      locks.push_back({offset, length, lockFlags});
      return bytes.data() + offset;
    }

    void Unlock() override
    {
      if (!locked) {
        throw std::logic_error("a vertex buffer was unlocked without a lock");
      }
      locked = false;
      if (onUnlock) {
        onUnlock();
      }
    }

    std::function<void()> onLock;
    std::function<void()> onUnlock;

    static constexpr std::uint8_t kUnwritten = 0xCD;

    std::vector<std::uint8_t> bytes;
    std::vector<BufferLock> locks;
    bool locked = false;

  private:
    VertexBufferContext mContext;
  };

  class RecordedIndexBuffer final : public IndexBuffer
  {
  public:
    explicit RecordedIndexBuffer(
      const IndexBufferContext& context
    )
      : words(context.size_)
    {
      mContext.AssignFrom(context);
    }

    IndexBufferContext* GetContext() override
    {
      return &mContext;
    }

    std::int16_t* Lock(
      const unsigned int offset,
      const unsigned int size,
      MohoD3DLockFlags
    ) override
    {
      if (offset != 0U || size > words.size() * sizeof(std::int16_t)) {
        throw std::logic_error("an index buffer was locked outside its size");
      }
      return words.data();
    }

    void Unlock() override {}

    std::vector<std::int16_t> words;

  private:
    IndexBufferContext mContext;
  };

  class RecordedVertexFormat final : public VertexFormat
  {
  public:
    explicit RecordedVertexFormat(
      const std::uint32_t formatCode
    )
    {
      formatCode_ = formatCode;
    }
  };

  /**
   * One indexed draw, with what was bound for it.
   */
  struct IndexedDraw
  {
    struct Stream
    {
      std::shared_ptr<VertexBuffer> buffer;
      int frequency = 0;
      int startVertex = 0;
    };

    std::string technique;
    std::uint32_t formatCode = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t startIndex = 0;
    std::int32_t baseVertex = 0;
    std::shared_ptr<IndexBuffer> indices;
    Stream streams[2];
    std::vector<std::uint8_t> contents[2];             // the streams' buffers as they were at the draw
    std::vector<std::shared_ptr<Texture>> textureList; // SetEffectTextureList's
    CoarseShading coarse = CoarseShading::Off;         // SetCoarseShading's

    [[nodiscard]] const std::uint8_t* At(
      const std::size_t stream,
      const std::size_t offset,
      const std::size_t size
    ) const
    {
      const std::vector<std::uint8_t>& from = contents[stream];
      if (offset > from.size() || size > from.size() - offset) {
        throw std::logic_error("a draw reads outside its vertex buffer");
      }
      return from.data() + offset;
    }
  };

  class RecordingDevice final : public Device
  {
  public:
    [[noreturn]] static void NotRecorded()
    {
      throw std::logic_error("the recording device doesn't do this yet");
    }

    std::vector<IndexedDraw> draws;
    std::vector<std::shared_ptr<RecordedVertexBuffer>> vertexBuffers; // all that were made, in order
    std::string technique;                                            // the one that is drawing
    std::function<bool(std::uint32_t)> allowVertexBuffer;             // called with the requested vertex count
    std::function<void(std::uint32_t)> beforeVertexFormat;            // called with the format's code
    std::function<void(DeviceContext&)> onReset;                      // without it a reset throws
    std::function<void()> onPresent;
    bool showsAhead = false;  // each picture is shown when it is drawn, as by d3d_ShowAhead
    int cooperativeLevel = 0; // 0 fine, 1 wants a reset, 2 lost
    std::uint32_t verifiedPaths = 0U;
    std::uint32_t features = 0U; // of the kGpuFeature... bits
    bool samplesBoundDepth = false;
    std::uint32_t viewport[2] = {0U, 0U};           // width and height, for a test that asks for them
    std::map<std::uint32_t, std::uint32_t> strides; // bytes a vertex, of the formats with one stream that a test needs

    void* GetLog() override
    {
      return nullptr;
    }
    DeviceContext* GetDeviceContext() override
    {
      return &mContext;
    }
    int GetCurThreadId() override
    {
      return 0;
    }
    void Func1() const override {}
    void GetModesForAdapter(
      fa::vector<HeadAdapterMode>&,
      int
    ) override
    {
      NotRecorded();
    }
    OutputContext* GetHeadOutputContext(
      unsigned int
    ) override
    {
      return &outputContext_;
    }
    const OutputContext* GetHeadOutputContext(
      unsigned int
    ) const override
    {
      return &outputContext_;
    }
    std::shared_ptr<PipelineState> GetPipelineState() override
    {
      NotRecorded();
    }
    std::shared_ptr<Effect> CreateEffect(
      const EffectContext&
    ) override
    {
      NotRecorded();
    }
    std::shared_ptr<Texture> CreateTexture(
      const TextureContext*
    ) override
    {
      NotRecorded();
    }
    std::shared_ptr<RenderTarget> CreateRenderTarget(
      const RenderTargetContext*
    ) override
    {
      NotRecorded();
    }
    std::shared_ptr<CubeRenderTarget> CreateCubeRenderTarget(
      const CubeRenderTargetContext*
    ) override
    {
      NotRecorded();
    }
    std::shared_ptr<DepthStencilTarget> CreateDepthStencilTarget(
      const DepthStencilTargetContext*
    ) override
    {
      NotRecorded();
    }
    std::shared_ptr<VertexFormat> CreateVertexFormat(
      const std::uint32_t formatCode
    ) override
    {
      if (beforeVertexFormat) {
        beforeVertexFormat(formatCode);
      }
      auto format = std::make_shared<RecordedVertexFormat>(formatCode);
      if (const auto known = strides.find(formatCode); known != strides.end()) {
        format->streamStrides_.push_back(known->second);
      }
      return format;
    }
    std::shared_ptr<VertexBuffer> CreateVertexBuffer(
      const VertexBufferContext* const context
    ) override
    {
      if (allowVertexBuffer && !allowVertexBuffer(context->vertexCount_)) {
        return {};
      }
      return vertexBuffers.emplace_back(std::make_shared<RecordedVertexBuffer>(*context));
    }
    std::shared_ptr<IndexBuffer> CreateIndexBuffer(
      const IndexBufferContext* const context
    ) override
    {
      return std::make_shared<RecordedIndexBuffer>(*context);
    }
    void GetRenderTargetData(
      const std::shared_ptr<RenderTarget>&,
      const std::shared_ptr<Texture>&
    ) override
    {
      NotRecorded();
    }
    void StretchRect(
      const std::shared_ptr<RenderTarget>&,
      const std::shared_ptr<RenderTarget>&,
      const RECT*,
      const RECT*
    ) override
    {
      NotRecorded();
    }
    void UpdateSurface(
      const std::shared_ptr<Texture>&,
      const std::shared_ptr<Texture>&,
      const RECT*,
      const RECT*
    ) override
    {
      NotRecorded();
    }
    void SaveCubeRenderTarget(
      const std::shared_ptr<CubeRenderTarget>&,
      const fa::string&
    ) override
    {
      NotRecorded();
    }
    void SaveRenderTarget(
      const std::shared_ptr<RenderTarget>&,
      const fa::string&,
      int
    ) override
    {
      NotRecorded();
    }
    void SaveTexture(
      const std::shared_ptr<Texture>&,
      const fa::string&,
      int,
      scfa::MemBuffer<char>*
    ) override
    {
      NotRecorded();
    }
    void GetTexture2D(
      const void*,
      std::uint32_t,
      scfa::MemBuffer<char>*,
      std::uint32_t*,
      int*
    ) override
    {
      NotRecorded();
    }
    std::weak_ptr<void>* Func7(
      std::weak_ptr<void>*,
      std::shared_ptr<void>
    ) override
    {
      NotRecorded();
    }
    void Reset(
      DeviceContext* const context
    ) override
    {
      if (!onReset) {
        NotRecorded();
      }
      onReset(*context);
    }
    void Reset() override
    {
      NotRecorded();
    }
    int TestCooperativeLevel() override
    {
      return cooperativeLevel;
    }
    void BeginScene() override {}
    void EndScene() override {}
    void Present() override
    {
      if (onPresent) {
        onPresent();
      }
    }
    bool EndFrame(
      bool
    ) override
    {
      return showsAhead;
    }
    void SetCursor(
      const CursorContext*
    ) override
    {}
    void InitCursor() override {}
    int ShowCursor(
      bool
    ) override
    {
      return 0;
    }
    void SetViewport(
      const D3DVIEWPORT9*
    ) override
    {}
    void GetViewport(
      D3DVIEWPORT9* const out
    ) override
    {
      if (viewport[0] == 0U) {
        NotRecorded();
      }
      *out = D3DVIEWPORT9{};
      out->Width = viewport[0];
      out->Height = viewport[1];
    }
    void Clear(
      bool,
      bool,
      bool,
      std::uint32_t,
      float,
      int
    ) override
    {}
    void ClearTextures() override {}
    void SetVertexDeclaration(
      std::shared_ptr<VertexFormat> vertexFormat
    ) override
    {
      mBound.formatCode = vertexFormat != nullptr ? vertexFormat->formatCode_ : 0U;
    }
    void SetVertexBuffer(
      const std::uint32_t streamSlot,
      std::shared_ptr<VertexBuffer> vertexBuffer,
      const int streamFrequencyToken,
      const int startVertex
    ) override
    {
      mBound.streams[streamSlot] = {std::move(vertexBuffer), streamFrequencyToken, startVertex};
    }
    void SetBufferIndices(
      std::shared_ptr<IndexBuffer> indexBuffer
    ) override
    {
      mBound.indices = std::move(indexBuffer);
    }
    void SetFogState(
      bool,
      const Matrix*,
      float,
      float,
      int
    ) override
    {}
    void SetWireframeState(
      bool
    ) override
    {}
    void SetColorWriteState(
      bool,
      bool
    ) override
    {}
    void DrawIndexedPrimitive(
      const DrawIndexedContext* const context
    ) override
    {
      IndexedDraw& draw = draws.emplace_back(mBound);
      draw.technique = technique;
      draw.vertexCount = context->vertexCount_;
      draw.indexCount = context->indexCount_;
      draw.startIndex = context->startIndex_;
      draw.baseVertex = context->baseVertexIndex_;
      for (std::size_t stream = 0; stream < std::size(draw.streams); ++stream) {
        if (draw.streams[stream].buffer == nullptr) {
          continue;
        }
        const auto& buffer = static_cast<const RecordedVertexBuffer&>(*draw.streams[stream].buffer);
        if (buffer.locked) {
          throw std::logic_error("a draw reads a vertex buffer that is still locked");
        }
        if (keepContents) {
          draw.contents[stream] = buffer.bytes;
        }
      }
      if (onDraw) {
        onDraw(draw);
      }
    }
    void DrawPrimitive(
      const DrawContext*
    ) override
    {
      NotRecorded();
    }
    void BeginTechnique() override {}
    void EndTechnique() override {}
    [[nodiscard]] std::uint32_t GetGpuDrivenVerified() const override
    {
      return verifiedPaths;
    }

    [[nodiscard]] std::uint32_t GetGpuDrivenFeatures() const override
    {
      return features;
    }

    [[nodiscard]] bool SamplesBoundDepth() const noexcept override
    {
      return samplesBoundDepth;
    }
    void SetEffectTextureList(
      const std::shared_ptr<Texture>* const textures,
      const std::uint32_t count
    ) override
    {
      mBound.textureList.assign(textures, textures + count);
    }
    void SetCoarseShading(
      const CoarseShading how
    ) override
    {
      mBound.coarse = how;
    }

    /**
     * Off when `onDraw` takes what it needs itself: the buffers of a large scene are not copied per draw then.
     */
    bool keepContents = true;
    std::function<void(const IndexedDraw&)> onDraw;

  private:
    DeviceContext mContext;
    IndexedDraw mBound;
  };

  /**
   * A technique of one pass that tells the device its name while it draws.
   */
  class RecordedTechnique final : public EffectTechnique
  {
  public:
    RecordedTechnique(
      const char* const name,
      RecordingDevice& device
    )
      : mName(name)
      , mDevice(device)
    {}

    fa::string* GetName() override
    {
      return &mName;
    }
    int BeginTechnique() override
    {
      mDevice.technique = mName.c_str();
      return 1;
    }
    void EndTechnique() override
    {
      mDevice.technique.clear();
    }
    void BeginPass(
      int
    ) override
    {}
    void EndPass() override {}
    bool GetAnnotationBool(
      bool*,
      const fa::string&
    ) override
    {
      return false;
    }
    bool GetAnnotationInt(
      int*,
      const fa::string&
    ) override
    {
      return false;
    }
    bool GetAnnotationFloat(
      float*,
      const fa::string&
    ) override
    {
      return false;
    }
    bool GetAnnotationString(
      fa::string*,
      const fa::string&
    ) override
    {
      return false;
    }

  private:
    fa::string mName;
    RecordingDevice& mDevice;
  };

  /**
   * A variable that keeps the last vectors it was given. What no test needed yet throws.
   */
  class RecordedVectors final : public EffectVariable
  {
  public:
    std::vector<float> values;

    fa::string* GetName() override
    {
      return &mName;
    }
    void SetCubeRenderTarget(
      std::shared_ptr<CubeRenderTarget>
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetRenderTarget(
      std::shared_ptr<RenderTarget>
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetTexture(
      std::shared_ptr<Texture>
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetMatrix4x4(
      const Matrix*
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetFloatArray(
      std::uint32_t,
      const float*
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetVector(
      const float* const vector4
    ) override
    {
      values.assign(vector4, vector4 + 4);
    }
    void SetValue(
      const void*,
      std::uint32_t
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetFloat(
      float
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetInt(
      int
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetBool(
      bool
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetMatrixArray(
      std::uint32_t,
      const Matrix*
    ) override
    {
      RecordingDevice::NotRecorded();
    }
    void SetVectorArray(
      const std::uint32_t count,
      const float* const vectors4
    ) override
    {
      values.assign(vectors4, vectors4 + 4U * std::size_t{count});
    }
    bool GetAnnotationBool(
      bool*,
      const fa::string&
    ) override
    {
      return false;
    }
    bool GetAnnotationInt(
      int*,
      const fa::string&
    ) override
    {
      return false;
    }
    bool GetAnnotationFloat(
      float*,
      const fa::string&
    ) override
    {
      return false;
    }
    bool GetAnnotationString(
      fa::string*,
      const fa::string&
    ) override
    {
      return false;
    }

  private:
    fa::string mName;
  };

  /**
   * An effect that has a technique of every name, and the variables a test gives it.
   */
  class RecordedEffect final : public Effect
  {
  public:
    explicit RecordedEffect(
      RecordingDevice& device
    )
      : mDevice(device)
    {}

    std::map<std::string, std::shared_ptr<EffectVariable>> variables;
    TechniqueState state = TechniqueState::Missing; // of every technique

    EffectContext* GetContext() override
    {
      return nullptr;
    }
    void GetTechniques(
      fa::vector<std::shared_ptr<EffectTechnique>>&
    ) override
    {}
    std::shared_ptr<EffectVariable> GetVariable(
      const char* const name
    ) override
    {
      const auto known = variables.find(name);
      return known != variables.end() ? known->second : nullptr;
    }
    [[nodiscard]] TechniqueState CheckTechnique(
      const char*
    ) override
    {
      return state;
    }
    std::shared_ptr<EffectTechnique> GetTechnique(
      const char* const name
    ) override
    {
      return std::make_shared<RecordedTechnique>(name, mDevice);
    }
    void OnReset() override {}
    void OnLost() override {}

  private:
    RecordingDevice& mDevice;
  };
} // namespace scfa::gal::recording
