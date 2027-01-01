// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <memory>
#include <new>

#include "CubeRenderTargetContext.hpp"
#include "DepthStencilTarget.hpp"
#include "DepthStencilTargetContext.hpp"
#include "Device.hpp"
#include "DeviceContext.hpp"
#include "DrawContext.hpp"
#include "DrawIndexedContext.hpp"
#include "EffectContext.hpp"
#include "EffectMacro.hpp"
#include "Error.hpp"
#include "IndexBuffer.hpp"
#include "IndexBufferContext.hpp"
#include "OutputContext.hpp"
#include "RenderTarget.hpp"
#include "RenderTargetContext.hpp"
#include "Texture.hpp"
#include "TextureContext.h"
#include "VertexBuffer.hpp"
#include "VertexBufferContext.hpp"
#include "VertexFormat.hpp"
#include "StringUtils.h"

#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/SharedPtrUtils.h"

#include <cstring>
#include <new>

namespace scfa::gal
{
  namespace
  {
    /**
     * Scans one contiguous `[first,last)` effect-macro range and returns the first entry whose key text exactly matches
     * `needleKey`; returns `last` when no exact key match exists. The needle is a free `fa::string`.
     */
    EffectMacro** FindEffectMacroByKeyInRange(
      EffectMacro** const outPosition,
      EffectMacro* first,
      EffectMacro* last,
      const fa::string& needleKey
    ) noexcept
    {
      EffectMacro* cursor = first;
      if (first != last) {
        const char* const needleText = needleKey.raw_data_unsafe();
        const std::size_t needleLength = needleKey.size();

        while (cursor != last) {
          const char* const candidateText = cursor->keyText_.raw_data_unsafe();
          const std::size_t candidateLength = cursor->keyText_.size();
          const std::size_t compareLength = candidateLength < needleLength ? candidateLength : needleLength;
          const int compareResult = STR_Compare(candidateText, needleText, compareLength);
          if (compareResult == 0 && candidateLength == needleLength) {
            break;
          }

          ++cursor;
        }
      }

      if (outPosition != nullptr) {
        *outPosition = cursor;
      }
      return outPosition;
    }

    /**
     * Throws `scfa::gal::Error(file, line, message)`.
     */
    [[noreturn]] void ThrowEffectContextError(
      const char* const file,
      const int line,
      const char* const message
    )
    {
      const std::size_t fileLength = (file != nullptr) ? std::strlen(file) : 0U;
      const std::size_t messageLength = (message != nullptr) ? std::strlen(message) : 0U;
      throw Error(
        fa::string((file != nullptr) ? file : "", static_cast<unsigned int>(fileLength)),
        line,
        fa::string((message != nullptr) ? message : "", static_cast<unsigned int>(messageLength))
      );
    }

  } // namespace

  /**
   * Installs the abstract vertex-buffer vtable.
   */
  VertexBuffer::VertexBuffer() = default;

  /**
   * Reinstalls the abstract vertex-buffer vtable. Both backend destructors
   * inline it.
   */
  VertexBuffer::~VertexBuffer() = default;

  /**
   * Initializes index-buffer context metadata lanes to zero.
   */
  IndexBufferContext::IndexBufferContext()
    : format_(0)
    , size_(0)
    , type_(0)
  {}

  /**
   * Initializes index-buffer size/format/type lanes from explicit payload values.
   */
  IndexBufferContext::IndexBufferContext(
    const std::uint32_t size,
    const std::uint32_t format,
    const std::uint32_t type
  )
    : format_(format)
    , size_(size)
    , type_(type)
  {}

  /**
   * Copies index-buffer metadata payload lanes from another context.
   */
  IndexBufferContext& IndexBufferContext::AssignFrom(
    const IndexBufferContext& other
  )
  {
    format_ = other.format_;
    size_ = other.size_;
    type_ = other.type_;
    return *this;
  }

  /**
   * Initializes vertex-buffer context metadata lanes to zero.
   */
  VertexBufferContext::VertexBufferContext()
    : type_(0)
    , usage_(0)
    , vertexCount_(0)
    , stride_(0)
  {}

  /**
   * Initializes vertex-buffer count/stride/type/usage lanes from explicit payload values.
   */
  VertexBufferContext::VertexBufferContext(
    const std::uint32_t vertexCount,
    const std::uint32_t stride,
    const std::uint32_t type,
    const std::uint32_t usage
  )
    : type_(type)
    , usage_(usage)
    , vertexCount_(vertexCount)
    , stride_(stride)
  {}

  /**
   * Copies vertex-buffer metadata payload lanes from another context.
   */
  VertexBufferContext& VertexBufferContext::AssignFrom(
    const VertexBufferContext& other
  )
  {
    type_ = other.type_;
    usage_ = other.usage_;
    vertexCount_ = other.vertexCount_;
    stride_ = other.stride_;
    return *this;
  }

  /**
   * Creates one texture on the active device. Callers: `RD3DTextureResource` and
   * `CD3DDynamicTextureSheet`.
   */
  std::shared_ptr<Texture> Texture::Create(
    const TextureContext& context
  )
  {
    return Device::GetInstance()->CreateTexture(&context);
  }

  /**
   * Initializes texture-context metadata and string/control lanes to zero.
   */
  TextureContext::TextureContext()
    : source_(0)
    , location_()
    , dataBuffer_()
    , type_(0)
    , usage_(0)
    , format_(0)
    , mipmapLevels_(0)
    , reserved0x44_(0)
    , width_(0)
    , height_(0)
    , reserved0x50_(0)
  {}

  /**
   * Initializes archive-backed texture source metadata from one location
   * string plus explicit format and dimensions.
   */
  TextureContext::TextureContext(
    const char* const location,
    const std::uint32_t format,
    const std::uint32_t width,
    const std::uint32_t height
  )
    : source_(1U)
    , location_(
        (location != nullptr) ? location : "",
        static_cast<unsigned int>(std::strlen((location != nullptr) ? location : ""))
      )
    , dataBuffer_()
    , type_(0U)
    , usage_(1U)
    , format_(format)
    , mipmapLevels_(0U)
    , reserved0x44_(0U)
    , width_(width)
    , height_(height)
    , reserved0x50_(0U)
  {}

  /**
   * Initializes archive-backed texture source metadata from one location string, one retained shared data buffer view,
   * and explicit format/dimension payload lanes.
   */
  TextureContext::TextureContext(
    const char* const location,
    const scfa::MemBuffer<const char>& data,
    const std::uint32_t format,
    const std::uint32_t width,
    const std::uint32_t height
  )
    : source_(1U)
    , location_(
        (location != nullptr) ? location : "",
        static_cast<unsigned int>(std::strlen((location != nullptr) ? location : ""))
      )
    , dataBuffer_(data)
    , type_(0U)
    , usage_(1U)
    , format_(format)
    , mipmapLevels_(0U)
    , reserved0x44_(0U)
    , width_(width)
    , height_(height)
    , reserved0x50_(0U)
  {}

  /**
   * Copy-constructs one texture-context payload, including location string
   * data and shared-data ownership lanes.
   */
  TextureContext::TextureContext(
    const TextureContext& other
  )
    : source_(other.source_)
    , location_()
    , dataBuffer_()
    , type_(other.type_)
    , usage_(other.usage_)
    , format_(other.format_)
    , mipmapLevels_(other.mipmapLevels_)
    , reserved0x44_(other.reserved0x44_)
    , width_(other.width_)
    , height_(other.height_)
    , reserved0x50_(other.reserved0x50_)
  {
    location_.assign(other.location_, 0U, fa::string::npos);
    dataBuffer_ = other.dataBuffer_;
  }

  /**
   * Installs the abstract depth-stencil-target vtable.
   */
  DepthStencilTarget::DepthStencilTarget() = default;

  /**
   * Reinstalls the abstract depth-stencil-target vtable; the body the
   * derived constructors' unwind funclets call.
   */
  DepthStencilTarget::~DepthStencilTarget() = default;

  /**
   * Copies texture-context payload fields and shared-count ownership lanes.
   */
  void TextureContext::AssignFrom(
    const TextureContext& other
  )
  {
    source_ = other.source_;
    location_.assign(other.location_, 0U, fa::string::npos);
    dataBuffer_ = other.dataBuffer_;
    type_ = other.type_;
    usage_ = other.usage_;
    format_ = other.format_;
    mipmapLevels_ = other.mipmapLevels_;
    reserved0x44_ = other.reserved0x44_;
    width_ = other.width_;
    height_ = other.height_;
    reserved0x50_ = other.reserved0x50_;
  }

  /**
   * Initializes cube render-target context dimensions/format lanes to zero.
   */
  CubeRenderTargetContext::CubeRenderTargetContext()
    : dimension_(0)
    , format_(0)
  {}

  /**
   * Initializes cube render-target context with explicit dimension and format.
   */
  CubeRenderTargetContext::CubeRenderTargetContext(
    const std::uint32_t dimension,
    const std::uint32_t format
  )
    : dimension_(dimension)
    , format_(format)
  {}

  /**
   * Copies cube render-target dimension/format lanes from another context.
   */
  CubeRenderTargetContext& CubeRenderTargetContext::AssignFrom(
    const CubeRenderTargetContext& other
  )
  {
    dimension_ = other.dimension_;
    format_ = other.format_;
    return *this;
  }

  /**
   * Initializes depth-stencil context dimensions/format/flag lanes to zero.
   */
  DepthStencilTargetContext::DepthStencilTargetContext()
    : width_(0)
    , height_(0)
    , format_(0)
    , field0x10_(false)
  {}

  /**
   * Initializes depth-stencil context with explicit dimensions, format, and flag.
   */
  DepthStencilTargetContext::DepthStencilTargetContext(
    const std::uint32_t width,
    const std::uint32_t height,
    const std::uint32_t format,
    const bool field0x10
  )
    : width_(width)
    , height_(height)
    , format_(format)
    , field0x10_(field0x10)
  {}

  /**
   * Initializes render-target context dimensions/format lanes to zero.
   */
  RenderTargetContext::RenderTargetContext()
    : width_(0)
    , height_(0)
    , format_(0)
  {}

  /**
   * Initializes render-target context with explicit width, height, and
   * format lanes.
   */
  RenderTargetContext::RenderTargetContext(
    const std::uint32_t width,
    const std::uint32_t height,
    const std::uint32_t format
  )
    : width_(width)
    , height_(height)
    , format_(format)
  {}

  /**
   * Copies render-target width/height/format lanes from another context.
   */
  RenderTargetContext::RenderTargetContext(
    const RenderTargetContext& other
  )
    : width_(other.width_)
    , height_(other.height_)
    , format_(other.format_)
  {}

  /**
   * Non-deleting destructor body resets vtable ownership for the cube-render-target context base lane. Scalar-delete
   * thunk reuses this body then releases storage when requested.
   */
  CubeRenderTargetContext::~CubeRenderTargetContext() = default;

  /**
   * Defaulted because this class owns no non-trivial member resources directly.
   */
  DepthStencilTargetContext::~DepthStencilTargetContext() = default;

  /**
   * Creates one depth/stencil target on the active device.
   */
  std::shared_ptr<DepthStencilTarget> DepthStencilTarget::Create(
    const DepthStencilTargetContext& context
  )
  {
    return Device::GetInstance()->CreateDepthStencilTarget(&context);
  }

  /**
   * Tears down one device-context base lane; deleting-thunk dispatch uses
   * the same canonical destructor body.
   */
  DeviceContext::~DeviceContext() = default;

  /**
   * Stores the topology, the vertex count and the first vertex.
   */
  DrawContext::DrawContext(
    const TOPOLOGY topology,
    const std::uint32_t vertexCount,
    const std::uint32_t startVertex
  )
    : topology_(topology)
    , vertexCount_(vertexCount)
    , startVertex_(startVertex)
  {}

  /**
   * Restores the DrawContext vtable.
   */
  DrawContext::~DrawContext() = default;

  /**
   * Zeroes every field.
   */
  DrawIndexedContext::DrawIndexedContext()
    : topology_(static_cast<DrawContext::TOPOLOGY>(0))
    , minVertexIndex_(0)
    , vertexCount_(0)
    , indexCount_(0)
    , startIndex_(0)
    , baseVertexIndex_(0)
  {}

  /**
   * A draw whose minimum vertex index is zero.
   */
  DrawIndexedContext::DrawIndexedContext(
    const DrawContext::TOPOLOGY topology,
    const std::uint32_t vertexCount,
    const std::uint32_t indexCount,
    const std::uint32_t startIndex,
    const std::uint32_t baseVertexIndex
  )
    : topology_(topology)
    , minVertexIndex_(0)
    , vertexCount_(vertexCount)
    , indexCount_(indexCount)
    , startIndex_(startIndex)
    , baseVertexIndex_(static_cast<std::int32_t>(baseVertexIndex))
  {}

  /**
   * A draw with an explicit minimum vertex index.
   */
  DrawIndexedContext::DrawIndexedContext(
    const DrawContext::TOPOLOGY topology,
    const std::uint32_t minVertexIndex,
    const std::uint32_t vertexCount,
    const std::uint32_t indexCount,
    const std::uint32_t startIndex,
    const std::int32_t baseVertexIndex
  )
    : topology_(topology)
    , minVertexIndex_(minVertexIndex)
    , vertexCount_(vertexCount)
    , indexCount_(indexCount)
    , startIndex_(startIndex)
    , baseVertexIndex_(baseVertexIndex)
  {}

  /**
   * Restores the DrawIndexedContext vtable.
   */
  DrawIndexedContext::~DrawIndexedContext() = default;

  /**
   * Converts `count` vertices (or indices) into a primitive count for
   * `topology`, throwing when the count cannot form whole primitives.
   */
  std::uint32_t DrawContext::CountPrimitives(
    const TOPOLOGY topology,
    const std::uint32_t count
  )
  {
    switch (topology) {
    case TOPOLOGY_POINTLIST:
      return count;
    case TOPOLOGY_LINELIST:
      if ((count & 1U) != 0U) {
        throw Error("DrawContext.cpp", 35, "vertex count not valid for a line list");
      }
      return count >> 1U;
    case TOPOLOGY_LINESTRIP:
      if (count <= 1U) {
        throw Error("DrawContext.cpp", 39, "vertex count not valid for a line strip");
      }
      return count - 1U;
    case TOPOLOGY_TRIANGLELIST:
      if ((count % 3U) != 0U) {
        throw Error("DrawContext.cpp", 43, "vertex count not valid for a triangle list");
      }
      return count / 3U;
    case TOPOLOGY_TRIANGLESTRIP:
      if (count <= 2U) {
        throw Error("DrawContext.cpp", 47, "vertex count not valid for a triangle list");
      }
      return count - 2U;
    default:
      throw Error("DrawContext.cpp", 51, "topology is not recognised");
    }
  }

  /**
   * The number of primitives `vertexCount_` vertices make in this topology.
   */
  std::uint32_t DrawContext::GetPrimitiveCount() const
  {
    return CountPrimitives(topology_, vertexCount_);
  }

  /**
   * The number of primitives `indexCount_` indices make in this topology.
   */
  std::uint32_t DrawIndexedContext::GetPrimitiveCount() const
  {
    return DrawContext::CountPrimitives(topology_, indexCount_);
  }

  /**
   * Initializes effect source/cache string lanes, source-buffer ownership
   * metadata, and macro vector storage to their default empty state.
   */
  EffectContext::EffectContext()
    : mSourceType(0U)
    , mUseCache(false)
  {}

  /**
   * Copies effect-context source/cache paths, source-buffer ownership lanes,
   * and effect-macro vector storage from one source context.
   */
  EffectContext::EffectContext(
    const EffectContext& other
  )
    : mSourceType(other.mSourceType)
    , mUseCache(other.mUseCache)
    , mSourcePath(other.mSourcePath)
    , mCachePath(other.mCachePath)
    , mSourceBuffer(other.mSourceBuffer)
    , mMacros(other.mMacros)
  {}

  /**
   * Assigns every lane from `other` behind a self-check. The paths are whole-string assigns and the source buffer is a
   * shared-owner copy, so the two contexts end up sharing one buffer.
   */
  EffectContext& EffectContext::operator=(
    const EffectContext& other
  )
  {
    if (this == &other) {
      return *this;
    }

    mSourceType = other.mSourceType;
    mUseCache = other.mUseCache;
    mSourcePath.assign(other.mSourcePath, 0U, fa::string::npos);
    mCachePath.assign(other.mCachePath, 0U, fa::string::npos);
    mSourceBuffer = other.mSourceBuffer;
    mMacros = other.mMacros;
    return *this;
  }

  /**
   * Initializes one effect context from explicit cache/path/source-buffer
   * payload and copies the effect-macro vector lane.
   */
  EffectContext::EffectContext(
    const bool useCachePayload,
    const scfa::StrArg sourcePath,
    const scfa::StrArg cachePath,
    const scfa::MemBuffer<char>& sourceBuffer,
    const fa::vector<EffectMacro>& macros
  )
    : mSourceType(2U)
    , mUseCache(useCachePayload)
    , mSourcePath((sourcePath != nullptr) ? sourcePath : "")
    , mCachePath((cachePath != nullptr) ? cachePath : "")
    , mSourceBuffer(sourceBuffer)
    , mMacros(macros)
  {}

  /**
   * Releases effect-macro vector storage, decrements source-buffer shared
   * count ownership, and resets both path string lanes to empty state.
   */
  EffectContext::~EffectContext() = default;

  /**
   * Looks up `name` in this context's effect-macro vector lane.
   */
  void EffectContext::DefineMacro(
    const char* const name,
    const char* const value
  )
  {
    const char* const nameText = (name != nullptr) ? name : "";
    const char* const valueText = (value != nullptr) ? value : "";

    bool isDuplicate = false;
    {
      const fa::string needleKey(nameText, static_cast<unsigned int>(std::strlen(nameText)));

      EffectMacro* foundPosition = mMacros.end();
      (void)FindEffectMacroByKeyInRange(&foundPosition, mMacros.begin(), mMacros.end(), needleKey);
      isDuplicate = (foundPosition != mMacros.end());
    }

    if (isDuplicate) {
      ThrowEffectContextError(__FILE__, 76, "effect macro defined twice");
    }

    const EffectMacro newMacro(nameText, valueText);
    // `fa::vector<EffectMacro>::push_back`; its capacity-full path is the
    // single-value `insert`.
    mMacros.push_back(newMacro);
  }

  IndexBufferContext::~IndexBufferContext() = default;

  /**
   * Creates one index buffer on the active device. Caller: `CD3DIndexSheet::CreateBuffer`.
   */
  std::shared_ptr<IndexBuffer> IndexBuffer::Create(
    const IndexBufferContext& context
  )
  {
    return Device::GetInstance()->CreateIndexBuffer(&context);
  }

  /**
   * Initializes one output context with empty target handles; `face` is left
   * uninitialized.
   */
  OutputContext::OutputContext()
    : cubeTarget()
    , surface()
    , depthStencil()
  {}

  /**
   * Binds a 2D colour target and its depth/stencil target: copies the two by-value handles, retaining each, and
   * leaves the cube handle empty.
   */
  OutputContext::OutputContext(
    const std::shared_ptr<RenderTarget> surface,
    const std::shared_ptr<DepthStencilTarget> depthStencil
  )
    : cubeTarget()
    , surface(surface)
    , depthStencil(depthStencil)
  {}

  /**
   * Binds face `face` of a cube target plus its depth/stencil target,
   * leaving the 2D surface handle empty.
   */
  OutputContext::OutputContext(
    const std::shared_ptr<CubeRenderTarget> cubeTarget,
    const std::int32_t face,
    const std::shared_ptr<DepthStencilTarget> depthStencil
  )
    : cubeTarget(cubeTarget)
    , face(face)
    , surface()
    , depthStencil(depthStencil)
  {}

  /**
   * Copies one output context, retaining every target handle.
   */
  OutputContext::OutputContext(
    const OutputContext& other
  )
    : cubeTarget(other.cubeTarget)
    , face(other.face)
    , surface(other.surface)
    , depthStencil(other.depthStencil)
  {}

  /**
   * Releases the depth/stencil, surface and cube-target handles in reverse
   * declaration order.
   */
  OutputContext::~OutputContext() = default;

  OutputContext* NewOutputContexts(
    const std::uint32_t count
  )
  {
    if (count == 0U) {
      return nullptr;
    }
    std::allocator<OutputContext> allocator;
    OutputContext* const contexts = allocator.allocate(count);
    for (std::uint32_t index = 0U; index < count; ++index) {
      ::new (static_cast<void*>(contexts + index)) OutputContext();
    }
    return contexts;
  }

  void DeleteOutputContexts(
    OutputContext* const contexts,
    const std::uint32_t count
  ) noexcept
  {
    if (contexts == nullptr) {
      return;
    }
    for (std::uint32_t index = count; index > 0U; --index) {
      contexts[index - 1U].~OutputContext();
    }
    std::allocator<OutputContext>().deallocate(contexts, count);
  }

  /**
   * Defaulted because this class owns no non-trivial member resources directly.
   */
  RenderTargetContext::~RenderTargetContext() = default;

  /**
   * Creates one render target on the active device.
   */
  std::shared_ptr<RenderTarget> RenderTarget::Create(
    const RenderTargetContext& context
  )
  {
    return Device::GetInstance()->CreateRenderTarget(&context);
  }

  /**
   * Releases texture payload shared-count ownership before string/member teardown.
   */
  TextureContext::~TextureContext() = default;

  void TextureContext::SetDataBuffer(
    const scfa::MemBuffer<const char>& data
  )
  {
    dataBuffer_ = data;
  }

  void TextureContext::ClearDataBuffer() noexcept
  {
    dataBuffer_.Reset();
  }

  std::size_t TextureContext::DataSizeBytes() const noexcept
  {
    if (dataBuffer_.mBegin == dataBuffer_.mEnd || dataBuffer_.mEnd < dataBuffer_.mBegin) {
      return 0;
    }
    return dataBuffer_.Size();
  }

  VertexBufferContext::~VertexBufferContext() = default;

  /**
   * Creates one vertex buffer on the active device. Caller: `CD3DVertexStream::CreateBuffer`.
   */
  std::shared_ptr<VertexBuffer> VertexBuffer::Create(
    const VertexBufferContext& context
  )
  {
    return Device::GetInstance()->CreateVertexBuffer(&context);
  }

  /**
   * Creates gal vertex format `formatCode` on the active device. Caller:
   * `CD3DVertexFormat`'s constructor.
   */
  std::shared_ptr<VertexFormat> VertexFormat::Create(
    const std::uint32_t formatCode
  )
  {
    return Device::GetInstance()->CreateVertexFormat(formatCode);
  }
} // namespace scfa::gal
