// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/Cartographic.h"

#include "scfa/gal/HalfFloat.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>

// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include <d3d9.h>
#endif

#include "legacy/containers/Vector.h"
#include "platform/BinaryObjectBytes.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "scfa/gal/VertexBufferContext.hpp"
#include "legacy/containers/String.h"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/IndexBuffer.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/TextureD3D9.hpp"
#endif
#include "scfa/gal/VertexBuffer.hpp"
#include "scfa/gal/VertexFormat.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#endif
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Head.hpp"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "moho/console/CConCommand.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/particles/CWorldParticles.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/render/BoundaryRenderer.h"
#include "moho/render/IRenderWorldView.h"
#include "moho/terrain/water/WaterBodySurfaces.h"
#include "moho/render/RangeRenderer.h"
#include "moho/render/SelectionBracketRenderer.h"
#include "moho/render/VisionRenderer.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{
  extern float cam_DefaultMiniLOD;
} // namespace moho

namespace
{
  constexpr std::size_t kCartographicNodeStorageSize = platform::BinaryObjectBytes(0x7C);
  constexpr std::size_t kCartographicDecalNodeStorageSize = platform::BinaryObjectBytes(0x30);

  /**
   * Allocates one or more fixed-size cartographic runtime nodes and refuses
   * when multiplication overflows the 32-bit lane.
   */
  [[nodiscard]] void* AllocateCartographicNodeStorage(
    const std::uint32_t count
  )
  {
    if (count != 0u && (std::numeric_limits<std::uint32_t>::max() / count) < kCartographicNodeStorageSize) {
      scfa::MemoryRefused::ThrowForMany(count, kCartographicNodeStorageSize);
    }

    return ::operator new(static_cast<std::size_t>(count) * kCartographicNodeStorageSize);
  }

  /**
   * Allocates one cartographic node and resets its intrusive prev/next lanes
   * to a self-linked singleton.
   */
  [[nodiscard]] moho::CartographicListNode* CreateCartographicListSentinel()
  {
    auto* const sentinel = static_cast<moho::CartographicListNode*>(AllocateCartographicNodeStorage(1u));
    sentinel->mNext = sentinel;
    sentinel->mPrev = sentinel;
    return sentinel;
  }

  constexpr std::array<float, 8> kCartographicQuadVertices{
    -1.0f,
    1.0f,
    -1.0f,
    -1.0f,
    1.0f,
    1.0f,
    1.0f,
    -1.0f,
  };

  constexpr std::array<std::uint32_t, 3> kCartographicQuadIndexWords{
    0x00010000u,
    0x00030002u,
    0x00010002u,
  };

  constexpr std::uint32_t kCartographicVertexFormatToken = 22U;
  constexpr std::uint32_t kCartographicQuadVertexCount = 4U;
  constexpr std::uint32_t kCartographicMaxDecalInstances = 1024U;
  constexpr std::uint32_t kCartographicInstanceFloatCount = 9U;

  /**
   * Resolves the `"cartographic"` effect from the device resources and returns its gal effect -- the same body as
   * `Cartographic::GetEffect`, emitted a second time for the decal renderer.
   */
  [[nodiscard]] std::shared_ptr<scfa::gal::Effect> GetCartographicEffect()
  {
    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    moho::ID3DDeviceResources* const resources = device->GetResources();
    moho::CD3DEffect* const effect = resources->FindEffect("cartographic");
    return effect->GetBaseEffect();
  }

  /**
   * Clears one cartographic decal intrusive-list payload lane, relinks the
   * sentinel to itself, and deletes all detached nodes.
   */
  void ClearCartographicDecalList(
    moho::CartographicDecalList* const list
  ) noexcept
  {
    if (list == nullptr || list->mDecalSentinel == nullptr) {
      return;
    }

    moho::CartographicDecalNode* const sentinel = list->mDecalSentinel;
    moho::CartographicDecalNode* node = sentinel->mNext;

    sentinel->mNext = sentinel;
    sentinel->mPrev = sentinel;
    list->mDecalCount = 0;

    while (node != nullptr && node != sentinel) {
      moho::CartographicDecalNode* const next = node->mNext;
      node->mDecal.~CartographicDecal();
      ::operator delete(node);
      node = next;
    }
  }

  [[nodiscard]] void* AllocateCartographicDecalNodeStorage(
    const std::uint32_t count
  )
  {
    if (count != 0u && (std::numeric_limits<std::uint32_t>::max() / count) < kCartographicDecalNodeStorageSize) {
      scfa::MemoryRefused::ThrowForMany(count, kCartographicDecalNodeStorageSize);
    }

    return ::operator new(static_cast<std::size_t>(count) * kCartographicDecalNodeStorageSize);
  }

  /**
   * Allocates one 48-byte `CartographicDecalNode` lane through the shared checked-array allocator and self-links it
   * (`mNext = mPrev = this`) so it can serve as an empty intrusive-list sentinel.
   */
  [[nodiscard]] moho::CartographicDecalNode* CreateCartographicDecalSentinelNode()
  {
    auto* const sentinel = fa::detail::allocate_checked<moho::CartographicDecalNode>(1u);
    sentinel->mNext = sentinel;
    sentinel->mPrev = sentinel;
    return sentinel;
  }

  /**
   * Allocates a fresh CartographicDecalNode (48 bytes via the legacy checked operator new[] lane), wires its
   * `mNext`/`mPrev` link fields, and copy-constructs the embedded CartographicDecal payload from `decal`.
   */
  [[nodiscard]] moho::CartographicDecalNode* CreateCartographicDecalNodeBefore(
    moho::CartographicDecalNode* const next,
    moho::CartographicDecalNode* const prev,
    const moho::CartographicDecal& decal
  )
  {
    auto* const node = static_cast<moho::CartographicDecalNode*>(AllocateCartographicDecalNodeStorage(1u));
    node->mNext = next;
    node->mPrev = prev;
    try {
      ::new (static_cast<void*>(&node->mDecal)) moho::CartographicDecal(decal);
    } catch (...) {
      ::operator delete(node);
      throw;
    }

    return node;
  }

  /**
   * Per-iteration "append one decal before the sentinel" step of the cartographic decal list copy loop. Allocates one
   * node via `CreateCartographicDecalNodeBefore`.
   */
  void AppendCartographicDecalListNodeBeforeSentinel(
    moho::CartographicDecalList& destination,
    const moho::CartographicDecal& decal
  )
  {
    moho::CartographicDecalNode* const sentinel = destination.mDecalSentinel;
    moho::CartographicDecalNode* const node = CreateCartographicDecalNodeBefore(sentinel, sentinel->mPrev, decal);
    sentinel->mPrev = node;
    node->mPrev->mNext = node;
    ++destination.mDecalCount;
  }

  /**
   * Legacy VC8 `std::list<CartographicDecal>::erase(iterator)` lane: unlinks one non-sentinel decal node, destroys the
   * embedded decal, frees the node and decrements the count, returning the successor.
   */
  moho::CartographicDecalNode* EraseCartographicDecalNode(
    moho::CartographicDecalList& list,
    moho::CartographicDecalNode* const node
  ) noexcept
  {
    moho::CartographicDecalNode* const successor = node->mNext;
    if (node != list.mDecalSentinel) {
      node->mPrev->mNext = successor;
      successor->mPrev = node->mPrev;
      node->mDecal.~CartographicDecal();
      ::operator delete(node);
      --list.mDecalCount;
    }

    return successor;
  }

  /**
   * Walks the source `[first, sentinel)` range and, for each source decal node, creates a new decal node before the
   * destination sentinel's `mPrev` lane using the shared `CreateCartographicDecalNodeBefore` helper.
   */
  void CopyCartographicDecalNodesIntoSentinel(
    moho::CartographicDecalList& destination,
    const moho::CartographicDecalNode* const sourceFirst,
    const moho::CartographicDecalNode* const sourceSentinel
  )
  {
    // `_Where` there is the destination sentinel.
    std::size_t appended = 0;
    try {
      for (const moho::CartographicDecalNode* sourceNode = sourceFirst; sourceNode != sourceSentinel;
           sourceNode = sourceNode->mNext) {
        AppendCartographicDecalListNodeBeforeSentinel(destination, sourceNode->mDecal);
        ++appended;
      }
    } catch (...) {
      while (appended-- > 0) {
        (void)EraseCartographicDecalNode(destination, destination.mDecalSentinel->mPrev);
      }
      throw;
    }
  }

  /**
   * Initializes a destination cartographic decal list with a fresh sentinel and
   * deep-copies every source decal node in list order.
   */
  void CopyCartographicDecalList(
    moho::CartographicDecalList& destination,
    const moho::CartographicDecalList& source
  )
  {
    destination.mAllocatorCookie = nullptr;
    destination.mDecalSentinel = CreateCartographicDecalSentinelNode();
    destination.mDecalCount = 0;

    try {
      const moho::CartographicDecalNode* const sourceSentinel = source.mDecalSentinel;
      if (sourceSentinel != nullptr) {
        CopyCartographicDecalNodesIntoSentinel(destination, sourceSentinel->mNext, sourceSentinel);
      }
    } catch (...) {
      ClearCartographicDecalList(&destination);
      ::operator delete(destination.mDecalSentinel);
      destination.mDecalSentinel = nullptr;
      throw;
    }
  }

  /**
   * Clears the cartographic decal-batch intrusive list, relinks the sentinel
   * to itself, destroys every batch node, and resets the owner count.
   */
  void ClearCartographicBatchList(
    moho::Cartographic& owner
  ) noexcept
  {
    moho::CartographicListNode* const sentinel = owner.mListSentinel;
    if (sentinel == nullptr) {
      owner.mBatchCount = 0;
      return;
    }

    moho::CartographicListNode* node = sentinel->mNext;
    sentinel->mNext = sentinel;
    sentinel->mPrev = sentinel;
    owner.mBatchCount = 0;

    while (node != nullptr && node != sentinel) {
      moho::CartographicListNode* const next = node->mNext;
      node->mBatch.~CartographicDecalBatch();
      ::operator delete(node);
      node = next;
    }
  }

  /**
   * Allocates one cartographic batch-list node, installs caller-provided
   * intrusive links, and copy-constructs the embedded decal batch.
   */
  [[nodiscard]] moho::CartographicListNode* CreateCartographicBatchNode(
    moho::CartographicListNode* const next,
    moho::CartographicListNode* const prev,
    const moho::CartographicDecalBatch& sourceBatch
  )
  {
    auto* const node = static_cast<moho::CartographicListNode*>(AllocateCartographicNodeStorage(1u));
    node->mNext = next;
    node->mPrev = prev;

    try {
      ::new (static_cast<void*>(&node->mBatch)) moho::CartographicDecalBatch(sourceBatch);
    } catch (...) {
      ::operator delete(node);
      throw;
    }

    return node;
  }

  /**
   * Serializes one decal payload lane as five fixed write segments
   * (`8 + 4 + 8 + 8 + 8` bytes) into the writer stream.
   */
  void WriteCartographicDecalPayload(
    scfa::BinaryWriter& writer,
    const moho::CartographicDecal& decal
  )
  {
    for (const float value : decal.mVertexData) {
      writer.Write(value);
    }
  }

  // --- Cartographic terrain / frame initialization constants ---------------

  constexpr std::uint32_t kCartographicFrameVertexFormatToken = 7U;
  constexpr std::uint32_t kCartographicTerrainVertexFormatToken = 10U;

  constexpr std::uint32_t kCartographicFrameVertexCount = 4U;
  constexpr std::uint32_t kCartographicFrameVertexStride = 24U;
  constexpr std::uint32_t kCartographicTerrainVertexCount = 4U;
  constexpr std::uint32_t kCartographicTerrainVertexStride = 8U;
  constexpr std::uint32_t kCartographicQuadIndexCount = 6U;

  constexpr std::uint32_t kCartographicBufferTypeManaged = 1U;
  constexpr std::uint32_t kCartographicBufferUsageStatic = 1U;
  constexpr std::uint32_t kCartographicBufferUsageDynamic = 2U;
  constexpr std::uint32_t kCartographicIndexFormat16Bit = 1U;

  constexpr std::uint32_t kCartographicTextureSourceDevice = 2U;
  constexpr std::uint32_t kCartographicTextureType2D = 1U;
  constexpr std::uint32_t kCartographicTextureUsageStatic = 1U;
  constexpr std::uint32_t kCartographicTextureMipLevels = 1U;

  /**
   * GAL surface-format tokens as written into TextureContext::format_.
   */
  constexpr std::uint32_t kCartographicElevationTextureFormat = 14U;
  constexpr std::uint32_t kCartographicHypsometricTextureFormat = 2U;
  constexpr std::uint32_t kCartographicTopographicTextureFormat = 5U;

  /**
   * Both lookup ramps are one row of 256 texels indexed by normalized height.
   */
  constexpr std::int32_t kCartographicRampTexelCount = 256;

  /**
   * The elevation map is a two-channel 16-bit surface; only the first channel
   * carries the packed height, so consecutive texels are two words apart.
   */
  constexpr std::ptrdiff_t kCartographicElevationTexelWordStride = 2;

  /**
   * InitializeTerrainTextures clamps the requested contour count into [1, 100].
   */
  constexpr std::int32_t kCartographicMinTopographicBands = 1;
  constexpr std::int32_t kCartographicMaxTopographicBands = 100;

  constexpr float kCartographicHeightWordScale = 1.0f / 128.0f;
  constexpr float kCartographicHeightWordsPerUnit = 128.0f;

  /**
   * Sentinel written into the elevation lanes when the map has no water.
   */
  constexpr float kCartographicNoWaterElevation = -10000.0f;

  constexpr float kCartographicInverseRampRange = 1.0f / 255.0f;

  /**
   * Topographic contour shading maps a band ceiling onto [16, 255].
   */
  constexpr float kCartographicContourShadeScale = 239.0f;
  constexpr float kCartographicContourShadeBias = 16.0f;
  constexpr std::int32_t kCartographicContourShadeMinimum = 16;
  constexpr std::int32_t kCartographicContourShadeMaximum = 255;

  /**
   * The terrain's `STIMap`, which the cartographic init path reads the
   * heightfield from. `IWldTerrainRes` publishes `GetHeightField()`,
   * `IsWaterEnabled()` and `GetWaterElevation()`, but not the deep-water lane
   * this path also needs.
   */

  [[nodiscard]] moho::STIMap& CartographicTerrainMap(
    const moho::IWldTerrainRes& terrain
  ) noexcept
  {
    return *terrain.mMap;
  }

  /**
   * Blends two packed 8-bit-per-channel colors channel by channel with `from + (to - from) * t`, truncating each
   * channel back to a byte.
   */
  [[nodiscard]] std::int32_t BlendPackedColor(
    const std::int32_t fromColor,
    const std::int32_t toColor,
    const float weight
  ) noexcept
  {
    const auto from = static_cast<std::uint32_t>(fromColor);
    const auto to = static_cast<std::uint32_t>(toColor);

    std::uint32_t blended = 0U;
    for (unsigned int channelShift = 0U; channelShift < 32U; channelShift += 8U) {
      const auto fromChannel = static_cast<std::int32_t>((from >> channelShift) & 0xFFU);
      const auto toChannel = static_cast<std::int32_t>((to >> channelShift) & 0xFFU);
      const float channel = (static_cast<float>(toChannel - fromChannel) * weight) + static_cast<float>(fromChannel);
      const auto packedChannel = static_cast<std::uint32_t>(static_cast<std::int32_t>(channel)) & 0xFFU;
      blended |= packedChannel << channelShift;
    }

    return static_cast<std::int32_t>(blended);
  }

  /**
   * Applies the legacy 3x3 cartographic elevation kernel to one clamped heightfield sample and normalizes the weighted
   * sum by `1/7`. The weight table is byte-verified as `{0,1,0, 1,3,1, 0,1,0}`.
   */
  [[nodiscard]] float SampleCartographicHeightKernel(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z,
    const float baseline,
    const float scale
  ) noexcept
  {
    constexpr std::array<float, 9> kKernelWeights{
      0.0f,
      1.0f,
      0.0f,
      1.0f,
      3.0f,
      1.0f,
      0.0f,
      1.0f,
      0.0f,
    };
    constexpr float kKernelNormalize = 0.142857149f;

    const std::int32_t clampedX = std::max(0, std::min(x - 1, field.width - 1));
    const std::int32_t clampedZ = std::max(0, std::min(z - 1, field.height - 1));
    const std::uint16_t heightWord = field.data[(clampedZ * field.width) + clampedX];
    const float normalizedHeight = (static_cast<float>(heightWord) * kCartographicHeightWordScale) - baseline;

    float weightedHeight = 0.0f;
    for (const float weight : kKernelWeights) {
      weightedHeight += (normalizedHeight * weight) * scale;
    }

    return weightedHeight * kKernelNormalize;
  }

  /**
   * Locks the whole of texture level 0 and hands back the mapped bytes.
   */
  [[nodiscard]] void* LockWholeCartographicTexture(
    scfa::gal::Texture& texture
  )
  {
    const RECT wholeSurface{};
    return texture.Lock(0, wholeSurface, 0).bits;
  }

  void FillCartographicTextureContext(
    scfa::gal::TextureContext& context,
    const std::uint32_t format,
    const std::uint32_t width,
    const std::uint32_t height
  ) noexcept
  {
    context.source_ = kCartographicTextureSourceDevice;
    context.type_ = kCartographicTextureType2D;
    context.usage_ = kCartographicTextureUsageStatic;
    context.format_ = format;
    context.mipmapLevels_ = kCartographicTextureMipLevels;
    context.width_ = width;
    context.height_ = height;
  }

  // ---------------------------------------------------------------------
  // Render-arm constants.

  /**
   * Opaque black, the colour `RenderTerrainStage0` clears the offscreen
   * cartographic frame to.
   */
  constexpr std::uint32_t kCartographicFrameClearColor = 0xFF000000u;

  /**
   * Opaque white, the colour `Cartographic::Render` clears the head to just
   * before the UI pass.
   */
  constexpr std::uint32_t kCartographicHeadClearColor = 0xFFFFFFFFu;

  constexpr float kCartographicClearDepth = 1.0f;
  constexpr std::int32_t kCartographicClearStencil = 0;

  constexpr float kCartographicHalfTexel = 0.5f;

  /**
   * Top-left corner of the composite quad in screen space, byte-verified
   * 0xBF000000.
   */
  constexpr float kCartographicScreenQuadOrigin = -0.5f;

  /**
   * The `1.0f` the composite quad uses for `z`, `rhw` and the far texture
   * coordinates. Held, byte-verified 0x3F800000.
   */
  constexpr float kCartographicScreenQuadUnit = 1.0f;

  constexpr float kCartographicScreenQuadZero = 0.0f;

  /**
   * Four `(x, y, z, rhw, u, v)` corners, 24 bytes each.
   */
  constexpr std::size_t kCartographicFrameVertexFloatCount = 24U;
  constexpr std::uint32_t kCartographicFrameVertexByteSize = 96U;

  /**
   * Head viewport depth range used by both `SetViewport` payloads.
   */
  constexpr float kCartographicViewportMinDepth = 0.0f;
  constexpr float kCartographicViewportMaxDepth = 1.0f;

  /**
   * Builds the screen-space quad `RenderTerrainStage1` composites the offscreen cartographic frame with: four
   * `(x, y, z, rhw, u, v)` corners spanning the whole head.
   */
  [[nodiscard]] std::array<float, kCartographicFrameVertexFloatCount> BuildCartographicFrameQuad(
    const float frameWidth,
    const float frameHeight
  )
  {
    const float left = kCartographicScreenQuadOrigin;
    const float bottom = kCartographicScreenQuadOrigin;
    const float right = frameWidth - kCartographicHalfTexel;
    const float top = frameHeight - kCartographicHalfTexel;

    constexpr float one = kCartographicScreenQuadUnit;
    constexpr float zero = kCartographicScreenQuadZero;

    return {
      left,  top, one, one, zero, one, left,  bottom, one, one, zero, zero,
      right, top, one, one, one,  one, right, bottom, one, one, one,  zero,
    };
  }

  /**
   * Fills one D3D9 viewport payload. `scfa::gal::Device::SetViewport` (slot 34) forwards its opaque argument
   * straight to `IDirect3DDevice9::SetViewport`, so the payload is a plain `D3DVIEWPORT9`.
   */
  [[nodiscard]] D3DVIEWPORT9 MakeCartographicViewport(
    const std::int32_t left,
    const std::int32_t top,
    const std::int32_t width,
    const std::int32_t height
  ) noexcept
  {
    D3DVIEWPORT9 viewport{};
    viewport.X = static_cast<DWORD>(left);
    viewport.Y = static_cast<DWORD>(top);
    viewport.Width = static_cast<DWORD>(width);
    viewport.Height = static_cast<DWORD>(height);
    viewport.MinZ = kCartographicViewportMinDepth;
    viewport.MaxZ = kCartographicViewportMaxDepth;
    return viewport;
  }
} // namespace

namespace moho
{
  /**
   * Defined in `moho/app/WxRuntimeTypes.cpp`, which declares it locally too -
   * there is no owning header for it yet.
   */
  void REN_DebugStuff(std::shared_ptr<CD3DPrimBatcher> batcher, int head);

  /**
   * Initializes one cartographic decal payload object and installs the
   * decal runtime vtable lane.
   */
  CartographicDecal::CartographicDecal() = default;

  /**
   * Copy-constructs one cartographic decal batch, retaining shared render
   * handles and deep-copying the intrusive decal payload list.
   */
  CartographicDecalBatch::CartographicDecalBatch(
    const CartographicDecalBatch& other
  )
    : mTechniqueName()
    , mTexturePath()
    , mDecalTexture(other.mDecalTexture)
    , mVertexFormat(other.mVertexFormat)
    , mQuadVertexBuffer(other.mQuadVertexBuffer)
    , mInstanceVertexBuffer(other.mInstanceVertexBuffer)
    , mIndexBuffer(other.mIndexBuffer)
    , mNeedsVertexUpload(other.mNeedsVertexUpload)
    , mDecals{}
  {
    mTechniqueName.reset_and_assign(other.mTechniqueName);
    mTexturePath.reset_and_assign(other.mTexturePath);
    CopyCartographicDecalList(mDecals, other.mDecals);
  }

  /**
   * Default-initializes the batch's empty SSO string lanes, null render-resource shared-pointers, dirty vertex-upload
   * flag, and a fresh self-linked decal-list sentinel.
   */
  CartographicDecalBatch::CartographicDecalBatch(
    const std::uint32_t version,
    scfa::BinaryReader& reader
  )
    : mTechniqueName()
    , mTexturePath()
    , mDecalTexture()
    , mVertexFormat()
    , mQuadVertexBuffer()
    , mInstanceVertexBuffer()
    , mIndexBuffer()
    , mNeedsVertexUpload(true)
    , mDecals{}
  {
    // The member-init list above already places both fa::string lanes in
    // empty-SSO state (mySize=0, myRes=15, bx.buf[0]='\0'). Initialize the
    // intrusive decal-list sentinel before forwarding into Read; the first
    // thing Read does is Shutdown() which is null-safe on the list lane but the
    // subsequent decal-append loop expects a valid sentinel.
    mDecals.mAllocatorCookie = nullptr;
    mDecals.mDecalSentinel = CreateCartographicDecalSentinelNode();
    mDecals.mDecalCount = 0;

    Read(version, reader);
  }

  /**
   * Clears both batch name/string lanes, releases retained shared resource
   * handles, clears intrusive decal nodes, and marks the vertex upload lane dirty.
   */
  void CartographicDecalBatch::Shutdown()
  {
    mTechniqueName.clear();
    mTexturePath.clear();

    mDecalTexture.reset();
    mVertexFormat.reset();
    mQuadVertexBuffer.reset();
    mInstanceVertexBuffer.reset();
    mIndexBuffer.reset();

    ClearCartographicDecalList(&mDecals);
    mNeedsVertexUpload = true;
  }

  /**
   * Runs the shutdown lane, clears/deletes the intrusive decal sentinel, and
   * tidies both embedded legacy string lanes back to inline-empty form.
   */
  CartographicDecalBatch::~CartographicDecalBatch()
  {
    Shutdown();
    ClearCartographicDecalList(&mDecals);

    if (mDecals.mDecalSentinel != nullptr) {
      ::operator delete(mDecals.mDecalSentinel);
      mDecals.mDecalSentinel = nullptr;
    }

    mIndexBuffer.reset();
    mInstanceVertexBuffer.reset();
    mQuadVertexBuffer.reset();
    mVertexFormat.reset();
    mDecalTexture.reset();

    mTexturePath.tidy(true, 0U);
    mTechniqueName.tidy(true, 0U);
  }

  /**
   * Initializes cartographic render-state defaults, color lanes, and one
   * self-linked list sentinel used by cartographic runtime storage.
   */
  Cartographic::Cartographic()
  {
    constexpr std::int32_t kOpaqueBlack = static_cast<std::int32_t>(0xFF000000u);

    mInitialized = false;

    for (float& value : mGridSizeCoeff) {
      value = 0.0f;
    }
    for (float& value : mTerrainSizeCoeff) {
      value = 0.0f;
    }
    mTerrainHeightScale = 0.0f;
    mElevMaximum = 0.0f;
    mElevMinimum = 0.0f;

    mHasElevationBounds = false;
    mSurfaceElevation = 0.0f;
    mWaterElevation = 0.0f;
    mDefaultElevation = 0.0f;

    for (std::int32_t& color : mHypsometricColors) {
      color = kOpaqueBlack;
    }

    mListSentinel = CreateCartographicListSentinel();
    mBatchCount = 0;

    // The eight GPU resource handles are zero-initialized empty shared_ptrs
    // (px = nullptr, pn.pi_ = nullptr) exactly as the ctor writes them; the
    // members' default constructors produce that state.
    mTopographicTexture.reset();
    mHypsometricTexture.reset();
    mElevTexture.reset();
    mTerrainVertexFormat.reset();
    mTerrainVertexBuffer.reset();
    mFrameVertexFormat.reset();
    mFrameVertexBuffer.reset();
    mQuadIndexBuffer.reset();
  }

  /**
   * Shuts down all cartographic render resources, releases retained handles,
   * clears decal-batch storage, and deletes the list sentinel.
   */
  Cartographic::~Cartographic()
  {
    Shutdown();
    ClearCartographicBatchList(*this);
    ::operator delete(mListSentinel);
    mListSentinel = nullptr;
  }

  namespace
  {
    void DropMinimapKeeps();
  } // namespace

  /**
   * Clears cartographic decal batches, releases render/runtime handles, resets
   * projection state, and marks the runtime uninitialized.
   */
  void Cartographic::Shutdown()
  {
    ClearCartographicBatchList(*this);

    DropMinimapKeeps();

    mHypsometricTexture.reset();
    mTopographicTexture.reset();
    mElevTexture.reset();
    mFrameVertexBuffer.reset();
    mFrameVertexFormat.reset();
    mTerrainVertexBuffer.reset();
    mTerrainVertexFormat.reset();
    mQuadIndexBuffer.reset();

    mSurfaceElevation = 0.0f;
    mWaterElevation = 0.0f;
    mDefaultElevation = 0.0f;
    mInitialized = false;
  }

  /**
   * Returns whether the cartographic runtime lane has been initialized.
   */
  bool Cartographic::IsInitialized() const
  {
    return mInitialized;
  }

  /**
   * Builds one copied decal-batch node from source storage, then increments
   * owner count with legacy list overflow guard before relinking list heads.
   */
  std::int32_t InsertCartographicDecalBatchCopy(
    const CartographicDecalBatch& sourceBatch,
    Cartographic& owner
  )
  {
    CartographicListNode* const sentinel = owner.mListSentinel;
    CartographicListNode* const node = CreateCartographicBatchNode(sentinel, sentinel->mPrev, sourceBatch);

    constexpr std::int32_t kMaxNodeCountBeforeOverflow = 0x0234F72C;
    if (owner.mBatchCount == kMaxNodeCountBeforeOverflow) {
      node->mBatch.~CartographicDecalBatch();
      ::operator delete(node);
      throw std::length_error("list<T> overlong");
    }

    const std::int32_t newCount = owner.mBatchCount + 1;
    owner.mBatchCount = newCount;

    sentinel->mPrev = node;
    node->mPrev->mNext = node;
    return newCount;
  }

  /**
   * Writes the batch-count lane first, then serializes each intrusive
   * cartographic decal-batch node through its runtime payload view.
   */
  void Cartographic::WriteDecals(
    scfa::BinaryWriter& writer
  )
  {
    writer.Write(mBatchCount);

    CartographicListNode* const sentinel = mListSentinel;
    for (CartographicListNode* node = sentinel->mNext; node != sentinel; node = node->mNext) {
      node->mBatch.Write(writer);
    }
  }

  /**
   * Drops every existing cartographic decal-batch node, reads a fresh batch count lane from the stream, and then
   * deserializes each archived batch through the `CartographicDecalBatch(version, reader)` constructor.
   */
  void Cartographic::ReadDecals(
    const std::uint32_t version,
    scfa::BinaryReader& reader
  )
  {
    ClearCartographicBatchList(*this);

    std::int32_t batchCount = 0;
    reader.Read(&batchCount, sizeof(batchCount));

    while (batchCount > 0) {
      CartographicDecalBatch localBatch(version, reader);
      (void)InsertCartographicDecalBatchCopy(localBatch, *this);
      --batchCount;
    }
  }

  /**
   * Writes batch header lanes, emits one decal-count dword, then serializes
   * each decal payload from the intrusive entry list.
   */
  void CartographicDecalBatch::Write(
    scfa::BinaryWriter& writer
  )
  {
    writer.WriteString(mTechniqueName);
    writer.WriteString(mTexturePath);
    writer.Write(mDecals.mDecalCount);

    const CartographicDecalNode* const sentinel = mDecals.mDecalSentinel;
    for (const CartographicDecalNode* node = sentinel->mNext; node != sentinel; node = node->mNext) {
      WriteCartographicDecalPayload(writer, node->mDecal);
    }
  }

  /**
   * Deserializes one batch payload from `reader` at the given map version. The wire format is:.
   */
  void CartographicDecalBatch::Read(
    const std::uint32_t version,
    scfa::BinaryReader& reader
  )
  {
    Shutdown();

    // 1. Technique name (defaulted to "Decal" for legacy maps).
    fa::string techniqueName{};
    if (version < 0x3Cu) {
      techniqueName.assign("Decal", 5u);
    } else {
      reader.ReadString(&techniqueName);
    }
    mTechniqueName.assign(techniqueName, 0u, ~0u);

    // 2. Texture resource path.
    fa::string texturePath{};
    reader.ReadString(&texturePath);
    mTexturePath.assign(texturePath, 0u, ~0u);

    // 3. Decal payload count.
    std::int32_t decalCount = 0;
    reader.Read(&decalCount, sizeof(decalCount));

    // 4. Per-decal nine-float instance payload.
    for (std::int32_t remaining = decalCount; remaining > 0; --remaining) {
      CartographicDecal decal{};

      reader.ReadExactArray(&decal.mVertexData[0], std::size(decal.mVertexData));

      // More than the instance buffer holds are read but not kept.
      if (mDecals.mDecalCount < static_cast<std::int32_t>(kCartographicMaxDecalInstances)) {
        AppendCartographicDecalListNodeBeforeSentinel(mDecals, decal);
      }
    }
  }

  /**
   * Lazily creates the cartographic decal vertex declaration, quad vertex
   * buffer, dynamic decal-instance buffer, and quad index buffer.
   */
  void CartographicDecalBatch::InitializeRenderResources()
  {
    if (mVertexFormat) {
      return;
    }

    auto* const device = scfa::gal::Device::GetInstance();

    std::shared_ptr<scfa::gal::VertexFormat> vertexFormat;
    vertexFormat = device->CreateVertexFormat(kCartographicVertexFormatToken);
    mVertexFormat = vertexFormat;

    scfa::gal::VertexBufferContext quadVertexContext{};
    quadVertexContext.type_ = 2U;
    quadVertexContext.usage_ = 1U;
    quadVertexContext.vertexCount_ = kCartographicQuadVertexCount;
    quadVertexContext.stride_ = static_cast<std::uint32_t>(sizeof(float) * 2U);

    std::shared_ptr<scfa::gal::VertexBuffer> quadVertexBuffer;
    quadVertexBuffer = device->CreateVertexBuffer(&quadVertexContext);
    mQuadVertexBuffer = quadVertexBuffer;

    void* const quadVertexData = mQuadVertexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None);
    // Raw GPU upload: static quad vertex blob into the locked buffer.
    std::copy(kCartographicQuadVertices.begin(), kCartographicQuadVertices.end(), static_cast<float*>(quadVertexData));
    (void)mQuadVertexBuffer->Unlock();

    scfa::gal::VertexBufferContext instanceVertexContext{};
    instanceVertexContext.type_ = 3U;
    instanceVertexContext.usage_ = 2U;
    instanceVertexContext.vertexCount_ = kCartographicMaxDecalInstances;
    instanceVertexContext.stride_ = static_cast<std::uint32_t>(sizeof(float) * kCartographicInstanceFloatCount);

    std::shared_ptr<scfa::gal::VertexBuffer> instanceVertexBuffer;
    instanceVertexBuffer = device->CreateVertexBuffer(&instanceVertexContext);
    mInstanceVertexBuffer = instanceVertexBuffer;

    scfa::gal::IndexBufferContext indexContext{};
    indexContext.type_ = 1U;
    indexContext.format_ = 1U;
    indexContext.size_ = kCartographicQuadIndexCount;

    std::shared_ptr<scfa::gal::IndexBuffer> indexBuffer;
    indexBuffer = device->CreateIndexBuffer(&indexContext);
    mIndexBuffer = indexBuffer;

    auto* const indexWords =
      reinterpret_cast<std::uint32_t*>(mIndexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));
    // Raw GPU upload: static quad index blob into the locked buffer.
    std::copy(kCartographicQuadIndexWords.begin(), kCartographicQuadIndexWords.end(), indexWords);
    (void)mIndexBuffer->Unlock();
  }

  /**
   * Lazily resolves the decal texture resource named by the texture-path
   * string lane and retains its base GAL texture handle.
   */
  void CartographicDecalBatch::ResolveDecalTexture()
  {
    if (mDecalTexture) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();

    ID3DDeviceResources::TextureResourceHandle textureResource;
    resources->GetTexture(textureResource, mTexturePath.c_str(), 0, true);
    if (textureResource) {
      textureResource->GetTexture(mDecalTexture);
    }
  }

  /**
   * Uploads each decal node's nine-float instance payload into the dynamic
   * decal vertex buffer when the dirty flag is set.
   */
  void CartographicDecalBatch::UploadDecalVerticesIfDirty()
  {
    if (!mNeedsVertexUpload) {
      return;
    }

    float* writeCursor = static_cast<float*>(mInstanceVertexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));
    CartographicDecalNode* const sentinel = mDecals.mDecalSentinel;
    for (CartographicDecalNode* node = sentinel->mNext; node != sentinel; node = node->mNext) {
      // Raw GPU upload: per-decal vertex blob into the locked instance buffer.
      std::copy(std::begin(node->mDecal.mVertexData), std::end(node->mDecal.mVertexData), writeCursor);
      writeCursor += kCartographicInstanceFloatCount;
    }

    (void)mInstanceVertexBuffer->Unlock();
    mNeedsVertexUpload = false;
  }

  /**
   * Ensures cartographic decal GPU resources and texture state exist, uploads dirty decal instance vertices, binds the
   * cartographic effect, and draws one instanced quad pass for each technique pass.
   */
  void CartographicDecalBatch::Render(
    const GeomCamera3& camera
  )
  {
    InitializeRenderResources();
    const std::int32_t decalCount = mDecals.mDecalCount;
    ResolveDecalTexture();

    if (decalCount == 0 || !mDecalTexture) {
      return;
    }

    UploadDecalVerticesIfDirty();

    auto* const device = scfa::gal::Device::GetInstance();
    std::shared_ptr<scfa::gal::Effect> effect = GetCartographicEffect();
    std::shared_ptr<scfa::gal::EffectTechnique> technique = effect->GetTechnique(mTechniqueName.c_str());

    device->SetVertexDeclaration(mVertexFormat);
    device->SetVertexBuffer(0U, mQuadVertexBuffer, decalCount, 0);
    device->SetVertexBuffer(1U, mInstanceVertexBuffer, 1, 0);
    device->SetBufferIndices(mIndexBuffer);

    effect->GetVariable("viewMatrix")->SetMatrix4x4(&camera.view);
    effect->GetVariable("projMatrix")->SetMatrix4x4(&camera.projection);
    effect->GetVariable("decalTexture")->SetTexture(mDecalTexture);

    const unsigned int passCount = static_cast<unsigned int>(technique->BeginTechnique());
    for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
      technique->BeginPass(static_cast<int>(passIndex));
      scfa::gal::DrawIndexedContext drawContext(
        scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST, kCartographicQuadVertexCount, kCartographicQuadIndexCount, 0, 0
      );
      (void)device->DrawIndexedPrimitive(&drawContext);
      technique->EndPass();
    }
    technique->EndTechnique();
  }

  /**
   * Returns the gal effect of the device resources' `"cartographic"` effect.
   */
  std::shared_ptr<scfa::gal::Effect> Cartographic::GetEffect()
  {
    return D3D_GetDevice()->GetResources()->FindEffect("cartographic")->GetBaseEffect();
  }

  /**
   * Forwards one cartographic particle pass to `sWorldParticles::RenderEffects`
   * with fixed flags `(renderWaterSurface=0, suppressTLight=1)`.
   */
  void Cartographic::RenderParticles(
    const std::int32_t tick,
    const float frameAlpha,
    const GeomCamera3& camera
  )
  {
    (void)moho::sWorldParticles.RenderEffects(const_cast<GeomCamera3*>(&camera), 0, 1, tick, frameAlpha);
  }
  /**
   * Creates the cartographic frame vertex declaration (format token 7), the four-vertex / 24-byte-stride frame vertex
   * buffer, and the shared quad index buffer, then uploads the same two-triangle index list the decal batches use.
   */
  void Cartographic::InitializeFrame()
  {
    auto* const device = scfa::gal::Device::GetInstance();

    std::shared_ptr<scfa::gal::VertexFormat> frameVertexFormat;
    frameVertexFormat = device->CreateVertexFormat(kCartographicFrameVertexFormatToken);
    mFrameVertexFormat = frameVertexFormat;

    scfa::gal::VertexBufferContext frameVertexContext(
      kCartographicFrameVertexCount,
      kCartographicFrameVertexStride,
      kCartographicBufferTypeManaged,
      kCartographicBufferUsageDynamic
    );

    std::shared_ptr<scfa::gal::VertexBuffer> frameVertexBuffer;
    frameVertexBuffer = device->CreateVertexBuffer(&frameVertexContext);
    mFrameVertexBuffer = frameVertexBuffer;

    scfa::gal::IndexBufferContext quadIndexContext(
      kCartographicQuadIndexCount, kCartographicIndexFormat16Bit, kCartographicBufferUsageStatic
    );

    std::shared_ptr<scfa::gal::IndexBuffer> quadIndexBuffer;
    quadIndexBuffer = device->CreateIndexBuffer(&quadIndexContext);
    mQuadIndexBuffer = quadIndexBuffer;

    auto* const indexWords = reinterpret_cast<std::uint32_t*>(
      mQuadIndexBuffer->Lock(0U, sizeof(kCartographicQuadIndexWords), scfa::gal::MohoD3DLockFlags::None)
    );
    // Raw GPU upload: static quad index blob into the locked buffer.
    std::copy(kCartographicQuadIndexWords.begin(), kCartographicQuadIndexWords.end(), indexWords);
    (void)mQuadIndexBuffer->Unlock();
  }

  /**
   * Builds the three cartographic lookup textures from the elevation band that `InitializeTerrain` just derived: -
   * `mElevTexture`: a `gridWidth x gridHeight` half-float surface holding.
   */
  void Cartographic::InitializeTerrainTextures(
    const CHeightField& heightField,
    const std::int32_t gridWidth,
    const std::int32_t gridHeight,
    const std::int32_t topographicSamples
  )
  {
    const std::int32_t bandCount =
      std::clamp(topographicSamples, kCartographicMinTopographicBands, kCartographicMaxTopographicBands);

    auto* const device = scfa::gal::Device::GetInstance();

    // Everything below works in "normalized elevation": 0 at the tier box
    // floor, 1 at its ceiling. A degenerate band keeps a unit scale so the
    // ramps stay well defined.
    const float elevationSpan = mElevMaximum - mElevMinimum;
    const float inverseElevationSpan = elevationSpan > 0.0f ? 1.0f / elevationSpan : 1.0f;

    const float normalizedSurface = (mSurfaceElevation - mElevMinimum) * inverseElevationSpan;
    const float normalizedWater = (mWaterElevation - mElevMinimum) * inverseElevationSpan;
    const float normalizedDefault = (mDefaultElevation - mElevMinimum) * inverseElevationSpan;

    const float sampleStepX = static_cast<float>(heightField.width - 1) / static_cast<float>(gridWidth - 1);
    const float sampleStepZ = static_cast<float>(heightField.height - 1) / static_cast<float>(gridHeight - 1);

    // 1. Half-float elevation map at cartographic grid resolution.
    {
      scfa::gal::TextureContext elevationContext;
      FillCartographicTextureContext(
        elevationContext,
        kCartographicElevationTextureFormat,
        static_cast<std::uint32_t>(gridWidth),
        static_cast<std::uint32_t>(gridHeight)
      );

      mElevTexture = device->CreateTexture(&elevationContext);

      auto* rowCursor = static_cast<std::uint16_t*>(LockWholeCartographicTexture(*mElevTexture));
      for (std::int32_t z = 0; z < gridHeight; ++z) {
        const auto sampleZ = static_cast<std::int32_t>(static_cast<float>(z) * sampleStepZ);
        std::uint16_t* texel = rowCursor;
        for (std::int32_t x = 0; x < gridWidth; ++x) {
          const auto sampleX = static_cast<std::int32_t>(static_cast<float>(x) * sampleStepX);
          const float elevation =
            SampleCartographicHeightKernel(heightField, sampleX, sampleZ, mElevMinimum, inverseElevationSpan);
          *texel = scfa::gal::FloatToHalf(elevation);
          texel += kCartographicElevationTexelWordStride;
        }
        rowCursor += kCartographicElevationTexelWordStride * gridWidth;
      }
      (void)mElevTexture->Unlock(0);
    }

    // 2. Hypsometric colour ramp.
    {
      scfa::gal::TextureContext hypsometricContext;
      FillCartographicTextureContext(
        hypsometricContext,
        kCartographicHypsometricTextureFormat,
        static_cast<std::uint32_t>(kCartographicRampTexelCount),
        1U
      );

      mHypsometricTexture = device->CreateTexture(&hypsometricContext);

      auto* const rampTexels = static_cast<std::int32_t*>(LockWholeCartographicTexture(*mHypsometricTexture));
      for (std::int32_t texelIndex = 0; texelIndex < kCartographicRampTexelCount; ++texelIndex) {
        const float normalized = static_cast<float>(texelIndex) * kCartographicInverseRampRange;

        if (!mHasElevationBounds) {
          rampTexels[texelIndex] = BlendPackedColor(
            mHypsometricColors[3], mHypsometricColors[4], (normalized - normalizedSurface) / (1.0f - normalizedSurface)
          );
        } else if (normalizedDefault >= normalized) {
          rampTexels[texelIndex] = mHypsometricColors[0];
        } else if (normalizedWater >= normalized) {
          rampTexels[texelIndex] = mHypsometricColors[1];
        } else if (normalizedSurface >= normalized) {
          rampTexels[texelIndex] = mHypsometricColors[2];
        } else {
          rampTexels[texelIndex] = BlendPackedColor(
            mHypsometricColors[3], mHypsometricColors[4], (normalized - normalizedSurface) / (1.0f - normalizedSurface)
          );
        }
      }
      (void)mHypsometricTexture->Unlock(0);
    }

    // 3. Topographic contour ramp. The land range above the deep-water line is
    //    split into `bandCount` equal bands; each ramp texel takes the shade of
    //    the first band whose ceiling reaches it.
    const float landSpan = 1.0f - normalizedWater;
    const float bandStep = landSpan / static_cast<float>(bandCount);

    std::array<float, static_cast<std::size_t>(kCartographicMaxTopographicBands) + 1U> bandCeilings{};
    bandCeilings[0] = bandStep + normalizedWater;
    for (std::int32_t band = 1; band < bandCount; ++band) {
      bandCeilings[static_cast<std::size_t>(band)] = bandCeilings[static_cast<std::size_t>(band) - 1U] + bandStep;
    }

    {
      scfa::gal::TextureContext topographicContext;
      FillCartographicTextureContext(
        topographicContext,
        kCartographicTopographicTextureFormat,
        static_cast<std::uint32_t>(kCartographicRampTexelCount),
        1U
      );

      mTopographicTexture = device->CreateTexture(&topographicContext);

      auto* const rampTexels = static_cast<std::uint8_t*>(LockWholeCartographicTexture(*mTopographicTexture));
      for (std::int32_t texelIndex = 0; texelIndex < kCartographicRampTexelCount; ++texelIndex) {
        const float normalized = static_cast<float>(texelIndex) * kCartographicInverseRampRange;

        if (mHasElevationBounds && normalizedWater >= normalized) {
          rampTexels[texelIndex] = 0U;
          continue;
        }

        std::int32_t band = 0;
        while (band < bandCount && bandCeilings[static_cast<std::size_t>(band)] < normalized) {
          ++band;
        }

        const float shade = (((bandCeilings[static_cast<std::size_t>(band)] - normalizedWater) / landSpan) *
                             kCartographicContourShadeScale) +
          kCartographicContourShadeBias;
        rampTexels[texelIndex] = static_cast<std::uint8_t>(std::clamp(
          static_cast<std::int32_t>(shade), kCartographicContourShadeMinimum, kCartographicContourShadeMaximum
        ));
      }
      (void)mTopographicTexture->Unlock(0);
    }
  }

  namespace
  {
    /**
     * Added in our engine implementation: `WaterBodiesGeneration` of the map the textures
     * were last built for.
     */
    std::uint32_t sCartographicWaterBodies = 0;
  } // namespace

  bool CartographicWaterBodiesStale(
    const STIMap& map
  ) noexcept
  {
    return WaterBodiesGeneration(map) != sCartographicWaterBodies;
  }

  /**
   * Derives every cartographic shader constant from the terrain resource's heightfield and its owning map: -
   * `mGridSizeCoeff` / `mTerrainSizeCoeff` from the half-resolution.
   */
  void Cartographic::InitializeTerrain(
    IWldTerrainRes* const terrain,
    const std::int32_t topographicSamples,
    const std::uint32_t hypsometricColor0,
    const std::uint32_t hypsometricColor1,
    const std::uint32_t hypsometricColor2,
    const std::uint32_t hypsometricColor3,
    const std::uint32_t hypsometricColor4
  )
  {
    auto* const device = scfa::gal::Device::GetInstance();

    STIMap& map = CartographicTerrainMap(*terrain);
    const CHeightField& heightField = *map.GetHeightField();

    const std::int32_t sampleSpanX = heightField.width - 1;
    const std::int32_t sampleSpanZ = heightField.height - 1;

    // The cartographic grid is half the heightfield resolution on each axis.
    const std::int32_t gridWidth = sampleSpanX >> 1;
    const std::int32_t gridHeight = sampleSpanZ >> 1;

    // Inlined `CHeightField::GetBounds3D()`: tier count from `mGrids`, then
    // `GetTierBox(0, 0, tierCount)`.
    const moho::math::AxisAlignedBox3f tierBox = heightField.GetBounds3D();

    mGridSizeCoeff[0] = 1.0f / static_cast<float>(gridWidth);
    mGridSizeCoeff[1] = 1.0f / static_cast<float>(gridHeight);
    mGridSizeCoeff[2] = 0.0f;
    mGridSizeCoeff[3] = 1.0f;

    mTerrainSizeCoeff[0] = static_cast<float>(gridWidth) / static_cast<float>(heightField.width - 1);
    mTerrainSizeCoeff[1] = static_cast<float>(gridHeight) / static_cast<float>(heightField.height - 1);
    mTerrainSizeCoeff[2] = 0.0f;
    mTerrainSizeCoeff[3] = 1.0f;

    mTerrainHeightScale = kCartographicHeightWordScale;
    mElevMaximum = tierBox.Max.y;
    mElevMinimum = tierBox.Min.y;

    // The inner test can never fail once the outer one has passed, so the
    // sentinel is unreachable in practice.
    mHasElevationBounds = map.mWaterEnabled != 0U;
    const float waterSurfaceElevation = map.mWaterEnabled != 0U ? map.mWaterElevation : kCartographicNoWaterElevation;
    const float waterDeepElevation = map.mWaterEnabled != 0U ? map.mWaterElevationDeep : kCartographicNoWaterElevation;

    mSurfaceElevation = mHasElevationBounds ? waterSurfaceElevation : tierBox.Min.y;
    mWaterElevation = mHasElevationBounds ? waterDeepElevation : tierBox.Min.y;
    mDefaultElevation = mHasElevationBounds ? waterDeepElevation : tierBox.Min.y;

    mHypsometricColors[0] = static_cast<std::int32_t>(hypsometricColor0);
    mHypsometricColors[1] = static_cast<std::int32_t>(hypsometricColor1);
    mHypsometricColors[2] = static_cast<std::int32_t>(hypsometricColor2);
    mHypsometricColors[3] = static_cast<std::int32_t>(hypsometricColor3);
    mHypsometricColors[4] = static_cast<std::int32_t>(hypsometricColor4);

    InitializeTerrainTextures(heightField, gridWidth, gridHeight, topographicSamples);

    // Added in our engine implementation (water bodies, .plans/water-levels/PLAN.md): the ramp
    // colours water by elevation below the sea, so a vertex of a body shows the depth below its
    // own level as that depth below the sea (scaled from the body's deep range to the sea's), and
    // a vertex of a dry body shows as the lowest land. Needs a sea, which gives the ramp its
    // water colours.
    if (map.HasWaterBodies() && mHasElevationBounds && mElevTexture) {
      const float elevationSpan = mElevMaximum - mElevMinimum;
      const float inverseSpan = elevationSpan > 0.0f ? 1.0f / elevationSpan : 1.0f;
      const float seaRange = mSurfaceElevation - mWaterElevation;
      const float stepX = static_cast<float>(heightField.width - 1) / static_cast<float>(gridWidth - 1);
      const float stepZ = static_cast<float>(heightField.height - 1) / static_cast<float>(gridHeight - 1);
      const CWaterBodies& bodies = *map.mWaterBodies;

      auto* rowCursor = static_cast<std::uint16_t*>(LockWholeCartographicTexture(*mElevTexture));
      for (std::int32_t z = 0; z < gridHeight; ++z) {
        // The sample InitializeTerrainTextures' kernel reads for this texel.
        const std::int32_t vz =
          std::clamp(static_cast<std::int32_t>(static_cast<float>(z) * stepZ) - 1, 0, heightField.height - 1);
        std::uint16_t* texel = rowCursor;
        for (std::int32_t x = 0; x < gridWidth; ++x, texel += kCartographicElevationTexelWordStride) {
          const std::int32_t vx =
            std::clamp(static_cast<std::int32_t>(static_cast<float>(x) * stepX) - 1, 0, heightField.width - 1);
          const std::uint8_t number = bodies.BodyOfVertex(vx, vz);
          if (number == 0u) {
            continue;
          }
          const SWaterBody& body = bodies.Body(number);
          const float terrain =
            static_cast<float>(heightField.data[(vz * heightField.width) + vx]) * kCartographicHeightWordScale;
          float shown;
          if (body.elevation == kWaterBodyNoWater) {
            shown = std::max(terrain, mSurfaceElevation + 0.01f * elevationSpan);
          } else {
            // The depth under the body's own level at the vertex (a river's level slopes), against the
            // body's deep range.
            const float below = bodies.LevelOfVertex(vx, vz, body.elevation) - terrain;
            const float bodyRange = body.elevation - body.deep;
            shown = mSurfaceElevation - ((bodyRange > 0.0f && seaRange > 0.0f) ? below * seaRange / bodyRange : below);
          }
          *texel = scfa::gal::FloatToHalf((shown - mElevMinimum) * inverseSpan);
        }
        rowCursor += kCartographicElevationTexelWordStride * gridWidth;
      }
      (void)mElevTexture->Unlock(0);
    }
    sCartographicWaterBodies = WaterBodiesGeneration(map);

    std::shared_ptr<scfa::gal::VertexFormat> terrainVertexFormat;
    terrainVertexFormat = device->CreateVertexFormat(kCartographicTerrainVertexFormatToken);
    mTerrainVertexFormat = terrainVertexFormat;

    // The ground quad lives in heightfield sample space with the elevation
    // carried as a raw height word, so it is 4 x int16 per corner.
    const auto elevationWord =
      static_cast<std::int16_t>(static_cast<std::int32_t>(mSurfaceElevation * kCartographicHeightWordsPerUnit));
    const auto cornerX = static_cast<std::int16_t>(sampleSpanX);
    const auto cornerZ = static_cast<std::int16_t>(sampleSpanZ);

    const std::array<std::int16_t, 16> terrainQuadVertices{
      0,
      elevationWord,
      cornerZ,
      1,
      0,
      elevationWord,
      0,
      1,
      cornerX,
      elevationWord,
      cornerZ,
      1,
      cornerX,
      elevationWord,
      0,
      1,
    };

    scfa::gal::VertexBufferContext terrainVertexContext(
      kCartographicTerrainVertexCount,
      kCartographicTerrainVertexStride,
      kCartographicBufferTypeManaged,
      kCartographicBufferUsageStatic
    );

    std::shared_ptr<scfa::gal::VertexBuffer> terrainVertexBuffer;
    terrainVertexBuffer = device->CreateVertexBuffer(&terrainVertexContext);
    mTerrainVertexBuffer = terrainVertexBuffer;

    void* const vertexData =
      mTerrainVertexBuffer->Lock(0U, sizeof(terrainQuadVertices), scfa::gal::MohoD3DLockFlags::None);
    // Raw GPU upload: terrain quad vertex blob into the locked buffer.
    std::copy(terrainQuadVertices.begin(), terrainQuadVertices.end(), static_cast<std::int16_t*>(vertexData));
    (void)mTerrainVertexBuffer->Unlock();
  }

  /**
   * Brings the cartographic view up: frame resources first, then the terrain pass fed with the terrain resource's own
   * topographic sample count and hypsometric palette, then the initialized flag.
   */
  void Cartographic::Initialize(
    IWldTerrainRes* const terrain,
    [[maybe_unused]] const std::uint32_t hypsometricColor0,
    [[maybe_unused]] const std::uint32_t hypsometricColor1,
    [[maybe_unused]] const std::uint32_t hypsometricColor2,
    [[maybe_unused]] const std::uint32_t hypsometricColor3,
    [[maybe_unused]] const std::uint32_t hypsometricColor4
  )
  {
    try {
      InitializeFrame();

      // MSVC evaluates the argument list right to left, then the sample count.
      InitializeTerrain(
        terrain,
        terrain->GetTopographicSamples(),
        terrain->GetHypsometricColor(0),
        terrain->GetHypsometricColor(1),
        terrain->GetHypsometricColor(2),
        terrain->GetHypsometricColor(3),
        terrain->GetHypsometricColor(4)
      );

      mInitialized = true;
    } catch (...) {
      Shutdown();
      throw;
    }
  }

  /**
   * Binds this view's hypsometric ramp into the shared `"mesh"` effect (`ID3DDeviceResources::FindEffect`) and makes
   * that effect current.
   */
  void Cartographic::RenderMeshes(
    const std::int32_t gameTick,
    const float deltaFrame,
    const GeomCamera3& camera
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();
    CD3DEffect* const meshEffect = resources->FindEffect("mesh");

    const std::shared_ptr<scfa::gal::Effect> meshBaseEffect = meshEffect->GetBaseEffect();
    const std::shared_ptr<scfa::gal::EffectVariable> hypsometricTextureVar =
      meshBaseEffect->GetVariable("hypsometricTexture");
    hypsometricTextureVar->SetTexture(mHypsometricTexture);

    (void)device->SetCurEffect(meshEffect);

    MeshRenderer* const meshRenderer = MeshRenderer::GetInstance();
    meshRenderer->Batch(gameTick, deltaFrame, camera, camera.viewport.r[1], MeshAutoLodPixels(camera));
    meshRenderer->RenderCartographic(mSurfaceElevation, mElevMinimum, mElevMaximum, camera, meshRenderer->meshes);
  }

  /**
   * Paints the cartographic terrain into whatever offscreen frame is currently bound. Clears it to opaque black,
   * resolves the `"cartographic"` effect, binds the `"Terrain_Stage0"` technique together with the camera matrices.
   */
  void Cartographic::RenderTerrainStage0(
    const GeomCamera3& camera,
    [[maybe_unused]] const bool mirrored
  )
  {
    auto* const device = scfa::gal::Device::GetInstance();
    device->Clear(true, true, true, kCartographicFrameClearColor, kCartographicClearDepth, kCartographicClearStencil);

    const std::shared_ptr<scfa::gal::Effect> effect = GetEffect();
    scfa::gal::Effect& cartographicEffect = *effect;

    const std::shared_ptr<scfa::gal::EffectTechnique> technique = cartographicEffect.GetTechnique("Terrain_Stage0");

    const std::shared_ptr<scfa::gal::EffectVariable> viewMatrixVar = cartographicEffect.GetVariable("viewMatrix");
    const std::shared_ptr<scfa::gal::EffectVariable> projMatrixVar = cartographicEffect.GetVariable("projMatrix");
    const std::shared_ptr<scfa::gal::EffectVariable> gridSizeCoeffVar = cartographicEffect.GetVariable("gridSizeCoeff");
    const std::shared_ptr<scfa::gal::EffectVariable> terrainSizeCoeffVar =
      cartographicEffect.GetVariable("terrainSizeCoeff");
    const std::shared_ptr<scfa::gal::EffectVariable> terrainHeightScaleVar =
      cartographicEffect.GetVariable("terrainHeightScale");
    const std::shared_ptr<scfa::gal::EffectVariable> elevMaximumVar = cartographicEffect.GetVariable("elevMaximum");
    const std::shared_ptr<scfa::gal::EffectVariable> elevMinimumVar = cartographicEffect.GetVariable("elevMinimum");
    const std::shared_ptr<scfa::gal::EffectVariable> elevTextureVar = cartographicEffect.GetVariable("elevTexture");
    const std::shared_ptr<scfa::gal::EffectVariable> hypsometricTextureVar =
      cartographicEffect.GetVariable("hypsometricTexture");
    const std::shared_ptr<scfa::gal::EffectVariable> topographicTextureVar =
      cartographicEffect.GetVariable("topographicTexture");

    viewMatrixVar->SetMatrix4x4(&camera.view);
    projMatrixVar->SetMatrix4x4(&camera.projection);
    // Slot 7 binds a `float4`; both coefficient lanes are four floats.
    gridSizeCoeffVar->SetVector(mGridSizeCoeff);
    terrainSizeCoeffVar->SetVector(mTerrainSizeCoeff);
    terrainHeightScaleVar->SetFloat(mTerrainHeightScale);
    elevMaximumVar->SetFloat(mElevMaximum);
    elevMinimumVar->SetFloat(mElevMinimum);
    elevTextureVar->SetTexture(mElevTexture);
    hypsometricTextureVar->SetTexture(mHypsometricTexture);
    topographicTextureVar->SetTexture(mTopographicTexture);

    device->SetVertexDeclaration(mTerrainVertexFormat);
    device->SetVertexBuffer(0U, mTerrainVertexBuffer, 1, 0);
    device->SetBufferIndices(mQuadIndexBuffer);

    const auto passCount = static_cast<unsigned int>(technique->BeginTechnique());
    for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
      technique->BeginPass(static_cast<int>(passIndex));
      scfa::gal::DrawIndexedContext drawContext(
        scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST, kCartographicQuadVertexCount, kCartographicQuadIndexCount, 0, 0
      );
      (void)device->DrawIndexedPrimitive(&drawContext);
      technique->EndPass();
    }
    technique->EndTechnique();
  }

  /**
   * Composites the offscreen cartographic frame back onto the head. Clears the head to opaque black, rewrites the
   * four-corner screen quad in the frame vertex buffer to cover the head's render target.
   */
  void Cartographic::RenderTerrainStage1(
    const std::int32_t headIndex,
    const std::shared_ptr<scfa::gal::RenderTarget> colorTarget
  )
  {
    auto* const device = scfa::gal::Device::GetInstance();
    // The head's output context, its colour target, and that target's creation
    // descriptor (`RenderTarget` slot 1).
    const scfa::gal::RenderTargetContext& headTarget =
      *device->GetHeadOutputContext(static_cast<unsigned int>(headIndex))->surface->GetContext();

    device->Clear(true, true, true, kCartographicFrameClearColor, kCartographicClearDepth, kCartographicClearStencil);

    const auto frameWidth = static_cast<float>(static_cast<std::int32_t>(headTarget.width_));
    const auto frameHeight = static_cast<float>(static_cast<std::int32_t>(headTarget.height_));

    const std::array<float, kCartographicFrameVertexFloatCount> frameQuad =
      BuildCartographicFrameQuad(frameWidth, frameHeight);

    void* const vertexData =
      mFrameVertexBuffer->Lock(0U, kCartographicFrameVertexByteSize, scfa::gal::MohoD3DLockFlags::Discard);
    // Raw GPU upload: frame quad vertex blob into the locked buffer.
    std::copy(frameQuad.begin(), frameQuad.end(), static_cast<float*>(vertexData));
    (void)mFrameVertexBuffer->Unlock();

    const std::shared_ptr<scfa::gal::Effect> effect = GetEffect();
    scfa::gal::Effect& cartographicEffect = *effect;

    const std::shared_ptr<scfa::gal::EffectTechnique> technique = cartographicEffect.GetTechnique("Terrain_Stage1");
    const std::shared_ptr<scfa::gal::EffectVariable> frameWidthVar = cartographicEffect.GetVariable("frameWidth");
    const std::shared_ptr<scfa::gal::EffectVariable> frameHeightVar = cartographicEffect.GetVariable("frameHeight");
    const std::shared_ptr<scfa::gal::EffectVariable> frameTextureVar = cartographicEffect.GetVariable("frameTexture");

    device->SetVertexDeclaration(mFrameVertexFormat);
    device->SetVertexBuffer(0U, mFrameVertexBuffer, 1, 0);
    device->SetBufferIndices(mQuadIndexBuffer);

    frameWidthVar->SetFloat(frameWidth);
    frameHeightVar->SetFloat(frameHeight);
    frameTextureVar->SetRenderTarget(colorTarget);

    const auto passCount = static_cast<unsigned int>(technique->BeginTechnique());
    for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
      technique->BeginPass(static_cast<int>(passIndex));
      scfa::gal::DrawIndexedContext drawContext(
        scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST, kCartographicQuadVertexCount, kCartographicQuadIndexCount, 0, 0
      );
      (void)device->DrawIndexedPrimitive(&drawContext);
      technique->EndPass();
    }
    technique->EndTechnique();
  }

  /**
   * FAF FA-Binary-Patches #158 (Minimap performance improvements): `ren_MinimapRanges`, FAF's own name.
   */
  bool ren_MinimapRanges = true;
  TConVar<bool> gTConVar_ren_MinimapRanges(
    "ren_MinimapRanges",
    "Draw weapon and intel range rings on the minimap (1, the default). 0 skips that pass and its cost, "
    "which grows with the units under the active range overlays.",
    &ren_MinimapRanges
  );

  /**
   * FAF FA-Binary-Patches #158 switch: 1 brings back the debug overlays drawn into the minimap.
   */
  bool ren_MinimapDebugOverlays = false;
  TConVar<bool> gTConVar_ren_MinimapDebugOverlays(
    "ren_MinimapDebugOverlays",
    "Also draw the debug overlays (ren_ShowFrameTimes, ren_ShowNetworkStats, ren_ShowBandwidthUsage, "
    "UI_ShowControlUnderMouse) into the minimap, as the original engine did. 0, the default, draws them on the "
    "screen only.",
    &ren_MinimapDebugOverlays
  );

  /**
   * Added in our engine implementation: how often the minimap is drawn anew.
   */
  int ren_MinimapFps = 60;
  TConVar<int> gTConVar_ren_MinimapFps(
    "ren_MinimapFps",
    "How many times a second the minimap is drawn anew (60 by default); on the frames between, the picture kept "
    "from its last draw is shown again, which saves its share of the frame. A game running slower than this draws "
    "it every frame as before. A change of the minimap's own camera or place draws it at once, and the main "
    "camera's outline on it is drawn every frame. 0 draws it every frame.",
    &ren_MinimapFps
  );

  namespace
  {
    /**
     * Added in our engine implementation (`ren_MinimapFps`): the minimap's last drawn picture on one head.
     */
    struct MinimapKeep
    {
      ID3DDeviceResources::RenderTargetHandle picture;
      const IRenderWorldView* view = nullptr;
      RECT place{};
      std::uint32_t headWidth = 0;
      std::uint32_t headHeight = 0;
      scfa::gal::Matrix viewProjection{};
      std::chrono::steady_clock::time_point due{}; // when the next draw is due
      bool valid = false;
    };
    std::array<MinimapKeep, 4> sMinimapKeep;

    /**
     * The view's rectangle on the head, or false when it is not wholly on it or too small to be worth keeping.
     */
    [[nodiscard]] bool MinimapPlace(
      const D3DVIEWPORT9& viewport,
      const scfa::gal::Head& head,
      RECT& place
    )
    {
      place.left = static_cast<LONG>(viewport.X);
      place.top = static_cast<LONG>(viewport.Y);
      place.right = static_cast<LONG>(viewport.X + viewport.Width);
      place.bottom = static_cast<LONG>(viewport.Y + viewport.Height);
      return viewport.Width >= 8 && viewport.Height >= 8 && place.right <= static_cast<LONG>(head.mWidth) &&
        place.bottom <= static_cast<LONG>(head.mHeight);
    }

    [[nodiscard]] bool SameRect(
      const RECT& a,
      const RECT& b
    )
    {
      return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    }

    /**
     * Releases the kept pictures with the rest of the minimap's device objects.
     */
    void DropMinimapKeeps()
    {
      for (MinimapKeep& keep : sMinimapKeep) {
        keep = MinimapKeep{};
      }
    }
  } // namespace

  /**
   * Draws one whole cartographic ("strategic") frame for one device head. - forces `ui_AlwaysRenderStrategicIcons` on
   * for the duration and restores the caller's value on the way out.
   */
  void Cartographic::Render(
    const unsigned int headIndex,
    const std::int32_t gameTick,
    const float deltaFrame,
    IRenderWorldView* const worldView,
    RangeRenderer* const rangeRenderer,
    VisionRenderer* const visionRenderer,
    BoundaryRenderer* const boundaryRenderer,
    const std::shared_ptr<scfa::gal::RenderTarget> colorTarget,
    const std::shared_ptr<scfa::gal::DepthStencilTarget> depthStencilTarget,
    const std::shared_ptr<CD3DPrimBatcher> primBatcher
  )
  {
    const bool previousAlwaysRenderStrategicIcons = ui_AlwaysRenderStrategicIcons;
    ui_AlwaysRenderStrategicIcons = true;

    auto* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::Head& head = device->GetDeviceContext()->GetHead(headIndex);
    scfa::gal::OutputContext& headOutputContext = *device->GetHeadOutputContext(headIndex);
    (void)device->ClearTextures();

    CWldSession* const session = WLD_GetActiveSession();
    CameraImpl* const camera = worldView->GetCamera();
    const GeomCamera3& cameraView = *worldView->GetCameraView();

    // The world view publishes its screen rectangle as row 3 of the camera's
    // viewport matrix.
    const D3DVIEWPORT9 worldViewViewport = MakeCartographicViewport(
      static_cast<std::int32_t>(cameraView.viewport.r[3].x),
      static_cast<std::int32_t>(cameraView.viewport.r[3].y),
      static_cast<std::int32_t>(cameraView.viewport.r[3].z),
      static_cast<std::int32_t>(cameraView.viewport.r[3].w)
    );

    const D3DVIEWPORT9 fullHeadViewport =
      MakeCartographicViewport(0, 0, static_cast<std::int32_t>(head.mWidth), static_cast<std::int32_t>(head.mHeight));

    // Added in our engine implementation (`ren_MinimapFps`): between two draws of the minimap its kept picture is
    // copied back, and the depth and stencil are left as a full draw leaves them.
    MinimapKeep* keep = nullptr;
    RECT place{};
    const auto now = std::chrono::steady_clock::now();
    std::chrono::steady_clock::duration interval{};
    bool sameMinimap = false;
    if (
      ren_MinimapFps > 0 && headIndex < sMinimapKeep.size() && worldView->IsMiniMap() &&
      MinimapPlace(worldViewViewport, head, place)
    ) {
      keep = &sMinimapKeep[headIndex];
      interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(1.0 / ren_MinimapFps)
      );
      sameMinimap = keep->valid && keep->picture != nullptr && keep->view == worldView &&
        SameRect(keep->place, place) && keep->headWidth == head.mWidth && keep->headHeight == head.mHeight &&
        std::memcmp(&keep->viewProjection, &cameraView.viewProjection, sizeof(scfa::gal::Matrix)) == 0;
      // A frame that ends within a quarter of the interval before the due time draws: the game's frames rarely
      // line up with the interval, and waiting for the next one would halve the rate.
      if (sameMinimap && now + interval / 4 < keep->due) {
        const scfa::gal::RenderProfileScope profileKept("CartoKept"); // FAF instrumentation
        ID3DRenderTarget::SurfaceHandle keptSurface{};
        keep->picture->GetSurface(keptSurface);
        const RECT whole{0, 0, place.right - place.left, place.bottom - place.top};
        device->StretchRect(keptSurface, headOutputContext.surface, &whole, &place);
        device->ClearTarget(&headOutputContext);
        device->SetViewport(&worldViewViewport);
        device->Clear(
          false, true, true, kCartographicHeadClearColor, kCartographicClearDepth, kCartographicClearStencil
        );
        device->SetViewport(&fullHeadViewport);
        ui_AlwaysRenderStrategicIcons = previousAlwaysRenderStrategicIcons;
        return;
      }
    }

    {
      const scfa::gal::OutputContext cartographicTarget(colorTarget, depthStencilTarget);
      device->ClearTarget(&cartographicTarget);
    }

    device->SetViewport(&worldViewViewport);

    std::optional<scfa::gal::RenderProfileScope> profileStep(std::in_place, "CartoTerrain0"); // FAF instrumentation
    RenderTerrainStage0(cameraView, false);

    if (session != nullptr) {
      // FAF FA-Binary-Patches #158 (Minimap performance improvements): the range rings can be turned
      // off (`ren_MinimapRanges`), with their cost, which grows with the overlaid units.
      if (ren_MinimapRanges && rangeRenderer != nullptr && camera != nullptr) {
        profileStep.reset();
        profileStep.emplace("CartoRanges");
        rangeRenderer->Render(session, camera, headIndex, deltaFrame);
      }

      if (visionRenderer != nullptr) {
        profileStep.reset();
        profileStep.emplace("CartoFog");
        RenderFogOfWar(*session, *visionRenderer, headIndex, cameraView, deltaFrame);
      }

      if (boundaryRenderer != nullptr) {
        profileStep.reset();
        profileStep.emplace("CartoBoundary");
        RenderPlayableBoundary(headIndex, *boundaryRenderer, *session, cameraView);
      }
    }

    device->ClearTarget(&headOutputContext);
    device->SetViewport(&worldViewViewport);

    profileStep.reset();
    profileStep.emplace("CartoTerrain1");
    RenderTerrainStage1(static_cast<std::int32_t>(headIndex), colorTarget);
    // FAF's minimap sets it to 0 after creating the view.
    if (std::bit_cast<std::uint32_t>(cam_DefaultMiniLOD) != 0u) {
      profileStep.reset();
      profileStep.emplace("CartoMeshes");
      RenderMeshes(gameTick, deltaFrame, cameraView);
    }

    // Calling it by name keeps both the behaviour and the symbol.
    profileStep.reset();
    profileStep.emplace("CartoParticles");
    RenderParticles(gameTick, deltaFrame, cameraView);

    profileStep.reset();
    profileStep.emplace("CartoBatches");
    const CartographicListNode* const batchSentinel = mListSentinel;
    for (CartographicListNode* node = mListSentinel->mNext; node != batchSentinel; node = node->mNext) {
      node->mBatch.Render(cameraView);
    }

    if (session != nullptr) {
      profileStep.reset();
      profileStep.emplace("CartoRenUI");
      RenUI(session, &cameraView, primBatcher.get(), deltaFrame, 0.0f);
    }

    device->Clear(false, true, true, kCartographicHeadClearColor, kCartographicClearDepth, kCartographicClearStencil);

    // It is slot 0's `tickFraction`, the sub-tick interpolation fraction the
    // frame loop passes as `sDeltaFrame`. Nothing else drives slot 0 for a
    // cartographic view, so leaving this call out left every world-space
    // overlay the view owns unpainted: resource splats, strategic icons,
    // projectile icons and arcs, mesh previews, command splats, the economy
    // readout and the command graph.
    profileStep.reset();
    profileStep.emplace("CartoWorldView");
    worldView->Render(primBatcher.get(), static_cast<int>(headIndex), deltaFrame, 0.0f);
    profileStep.reset();

    // FAF FA-Binary-Patches #158 (Minimap performance improvements): the debug overlays (frame times,
    // network stats, bandwidth, control under mouse) are not drawn into the minimap any more; they
    // belong on the screen, where WRenViewport::RenderUI draws them anyway.
    if (ren_MinimapDebugOverlays) {
      REN_DebugStuff(primBatcher, static_cast<int>(headIndex));
    }

    // Added in our engine implementation (`ren_MinimapFps`): the finished minimap is kept for the frames between.
    if (keep != nullptr) {
      const scfa::gal::RenderProfileScope profileKeep("CartoKeep"); // FAF instrumentation
      const int width = static_cast<int>(place.right - place.left);
      const int height = static_cast<int>(place.bottom - place.top);
      if (keep->picture == nullptr || !SameRect(keep->place, place)) {
        keep->picture.reset();
        constexpr int kHeadTargetFormat = 2; // the format of the viewport's own head copies
        if (CD3DDevice* const d3dDevice = D3D_GetDevice(); d3dDevice != nullptr) {
          if (ID3DDeviceResources* const resources = d3dDevice->GetResources(); resources != nullptr) {
            resources->CreateRenderTarget(keep->picture, width, height, kHeadTargetFormat);
          }
        }
      }
      keep->valid = keep->picture != nullptr;
      if (keep->valid) {
        ID3DRenderTarget::SurfaceHandle keptSurface{};
        keep->picture->GetSurface(keptSurface);
        const RECT whole{0, 0, width, height};
        device->StretchRect(headOutputContext.surface, keptSurface, &place, &whole);
        device->ClearTarget(&headOutputContext);
        keep->view = worldView;
        keep->place = place;
        keep->headWidth = head.mWidth;
        keep->headHeight = head.mHeight;
        keep->viewProjection = cameraView.viewProjection;
        // The due times keep their rhythm while the game keeps up, and start again from now when it does not.
        keep->due = sameMinimap ? std::max(keep->due + interval, now + interval / 2) : now + interval;
      }
    }

    device->SetViewport(&fullHeadViewport);

    ui_AlwaysRenderStrategicIcons = previousAlwaysRenderStrategicIcons;
  }
} // namespace moho
