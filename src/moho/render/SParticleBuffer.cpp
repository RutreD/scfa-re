// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/SParticleBuffer.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <utility>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "scfa/gal/VertexBufferContext.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/IndexBuffer.hpp"
#include "scfa/gal/VertexBuffer.hpp"
#include "scfa/gal/VertexFormat.hpp"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"

namespace moho
{
  namespace
  {
    constexpr std::array<float, 8> kParticleQuadVertexLane{-1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f};

    constexpr std::array<std::uint32_t, 3> kParticleQuadIndexLane{
      0x00010000u,
      0x00000002u,
      0x00030002u,
    };

    constexpr std::uint32_t kParticleQuadVertexCount = 4U;
    constexpr std::uint32_t kParticleQuadIndexCount = 6U;
    constexpr std::uint32_t kMostQuadsToADraw = 0x4000U; // what 16-bit indices reach
    constexpr std::uint32_t kPolygonVertexCount = 8U;
    constexpr std::uint32_t kPolygonIndexCount = 3U * (kPolygonVertexCount - 2U);

    /**
     * Draws the bound quads once per instance, in every pass of the current technique.
     */
    void DrawBoundQuads(
      const std::uint32_t quads,
      const ParticleMesh mesh = ParticleMesh::Square
    )
    {
      const bool polygon = mesh == ParticleMesh::Polygon;
      auto* const device = scfa::gal::Device::GetInstance();
      scfa::gal::DrawIndexedContext drawContext;
      drawContext.topology_ = scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST;
      drawContext.vertexCount_ = polygon ? kPolygonVertexCount : kParticleQuadVertexCount * quads;
      drawContext.indexCount_ = polygon ? kPolygonIndexCount : kParticleQuadIndexCount * quads;

      scfa::gal::EffectTechnique* const technique = D3D_GetDevice()->GetCurEffect()->mCurrentTechnique.get();
      const unsigned int passCount = static_cast<unsigned int>(technique->BeginTechnique());
      for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
        technique->BeginPass(static_cast<int>(passIndex));
        device->DrawIndexedPrimitive(&drawContext);
        technique->EndPass();
      }
      technique->EndTechnique();
    }

    /**
     * Added in our engine implementation: a fan of eight corners. In place of a corner of the square each vertex has
     * its number and 2, which the vertex shader turns into the corner of the particle's shape.
     */
    struct PolygonMesh
    {
      std::shared_ptr<scfa::gal::VertexBuffer> vertices;
      std::shared_ptr<scfa::gal::IndexBuffer> indices; // last to be made: there when both are

      [[nodiscard]] bool Initialize()
      {
        if (indices != nullptr) {
          return true;
        }
        scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
        scfa::gal::VertexBufferContext vertexContext{};
        vertexContext.type_ = 2U;
        vertexContext.usage_ = 1U;
        vertexContext.vertexCount_ = kPolygonVertexCount;
        vertexContext.stride_ = 2U * sizeof(float);
        vertices = device->CreateVertexBuffer(&vertexContext);
        scfa::gal::IndexBufferContext indexContext{};
        indexContext.type_ = 1U;
        indexContext.format_ = 1U;
        indexContext.size_ = kPolygonIndexCount;
        std::shared_ptr<scfa::gal::IndexBuffer> fan = device->CreateIndexBuffer(&indexContext);
        if (vertices == nullptr || fan == nullptr) {
          return false;
        }
        auto* const corner = static_cast<float*>(vertices->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));
        auto* index = reinterpret_cast<std::uint16_t*>(fan->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));
        if (corner == nullptr || index == nullptr) {
          return false;
        }
        for (std::uint32_t vertex = 0U; vertex < kPolygonVertexCount; ++vertex) {
          corner[2U * vertex] = 2.0F + static_cast<float>(vertex);
          corner[2U * vertex + 1U] = 0.0F;
        }
        for (std::uint32_t vertex = 2U; vertex < kPolygonVertexCount; ++vertex) {
          *index++ = 0U;
          *index++ = static_cast<std::uint16_t>(vertex - 1U);
          *index++ = static_cast<std::uint16_t>(vertex);
        }
        (void)vertices->Unlock();
        (void)fan->Unlock();
        indices = std::move(fan);
        return true;
      }
    };

    PolygonMesh sPolygon;
  } // namespace

  void ReleaseParticlePolygon()
  {
    sPolygon = {};
  }

  /**
   * Initializes particle-buffer state lanes and null GPU resource handles.
   */
  ParticleBuffer::ParticleBuffer()
    : mMaxParticles(0)
    , mInitialized(false)
    , mVertexFormat()
    , mQuadVertexBuffer()
    , mInstanceVertexBuffer()
    , mQuadIndexBuffer()
  {}

  /**
   * Tears down particle-buffer runtime state and releases retained GPU resources.
   */
  ParticleBuffer::~ParticleBuffer()
  {
    Shutdown();
  }

  /**
   * Releases all retained GPU handles and clears count/initialized lanes.
   */
  void ParticleBuffer::Shutdown()
  {
    mVertexFormat.reset();
    mQuadVertexBuffer.reset();
    mInstanceVertexBuffer.reset();
    mQuadIndexBuffer.reset();
    mInstances.reset();
    mOnCard = 0;
    mMaxParticles = 0;
    mInitialized = false;
  }

  /**
   * Releases all retained GPU handles and clears initialized lane only.
   */
  void ParticleBuffer::Reset()
  {
    mVertexFormat.reset();
    mQuadVertexBuffer.reset();
    mInstanceVertexBuffer.reset();
    mQuadIndexBuffer.reset();
    mOnCard = 0; // the instances stay in memory and go to the next buffer
    mInitialized = false;
    ReleaseParticlePolygon();
  }

  /**
   * Returns configured maximum particle count.
   */
  int ParticleBuffer::Size() const
  {
    return mMaxParticles;
  }

  std::unique_ptr<ParticleBuffer> ParticleBuffer::MakeSibling() const
  {
    auto buffer = std::make_unique<ParticleBuffer>();
    buffer->mMaxParticles = mMaxParticles;
    // Allocate before adding the buffer to the pool. Keep both CPU and GPU instance data private.
    buffer->mInstances = std::make_unique_for_overwrite<Instanced[]>(static_cast<std::size_t>(mMaxParticles));
    if (mInitialized) {
      buffer->mVertexFormat = mVertexFormat;
      buffer->mQuadVertexBuffer = mQuadVertexBuffer;
      buffer->mQuadIndexBuffer = mQuadIndexBuffer;
      buffer->mInitialized = true;
    }
    return buffer;
  }

  /**
   * Ensures particle GPU resources exist, then returns the memory of `count` instances from the start: a new fill.
   */
  ParticleBuffer::Instanced* ParticleBuffer::Lock(
    const int count
  )
  {
    Instanced* const instances = Lock(0, count);
    if (instances != nullptr) {
      mOnCard = 0; // the card's buffer starts over with a discard, as this lock did
    }
    return instances;
  }

  /**
   * Ensures particle GPU resources exist, then returns the memory of one instance subrange, or nullptr outside it.
   */
  ParticleBuffer::Instanced* ParticleBuffer::Lock(
    const int start,
    const int count
  )
  {
    if (!Initialize() || start < 0 || count <= 0 || start > mMaxParticles - count) {
      return nullptr;
    }
    if (mInstances == nullptr) {
      mInstances = std::make_unique_for_overwrite<Instanced[]>(static_cast<std::size_t>(mMaxParticles));
    }
    mOnCard = std::min(mOnCard, start);
    return mInstances.get() + start;
  }

  /**
   * Ends a `Lock`. The instances reach the card when a draw needs them there.
   */
  void ParticleBuffer::UnlockInstanceBuffer() {}

  bool ParticleBuffer::SendToCard(
    const int end
  )
  {
    if (mInstances == nullptr || end > mMaxParticles) {
      return false;
    }
    if (mInstanceVertexBuffer == nullptr) {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      if (device == nullptr) {
        return false;
      }
      scfa::gal::VertexBufferContext instanceVertexContext{};
      instanceVertexContext.type_ = 3U;
      instanceVertexContext.usage_ = 2U;
      instanceVertexContext.vertexCount_ = static_cast<unsigned int>(mMaxParticles);
      instanceVertexContext.stride_ = sizeof(Instanced);
      mInstanceVertexBuffer = device->CreateVertexBuffer(&instanceVertexContext);
      if (mInstanceVertexBuffer == nullptr) {
        return false;
      }
      // Changed in our engine implementation (ren_CopyWrittenOnly): each particle is written once at its
      // birth, after the last discard, and every draw reads ranges written since; a new
      // recording copies only those.
      device->CopyWrittenOnly(*mInstanceVertexBuffer);
      mOnCard = 0;
    }
    if (mOnCard >= end) {
      return true;
    }
    // The first instances go in with a discard and the later ones behind them, as the fills themselves once did.
    const std::size_t offsetBytes = static_cast<std::size_t>(mOnCard) * sizeof(Instanced);
    const std::size_t sizeBytes = static_cast<std::size_t>(end - mOnCard) * sizeof(Instanced);
    void* const locked = mInstanceVertexBuffer->Lock(
      static_cast<unsigned int>(offsetBytes),
      static_cast<unsigned int>(sizeBytes),
      mOnCard == 0 ? scfa::gal::MohoD3DLockFlags::Discard : scfa::gal::MohoD3DLockFlags::NoOverwrite
    );
    if (locked == nullptr) {
      return false;
    }
    std::memcpy(locked, mInstances.get() + mOnCard, sizeBytes);
    mInstanceVertexBuffer->Unlock();
    mOnCard = end;
    return true;
  }

  /**
   * Binds particle instance/quad buffers and renders one instanced-pass chain.
   */
  void ParticleBuffer::Render(
    const int count,
    const int startIndex
  )
  {
    if (count <= 0 || !Initialize()) {
      return;
    }

    int renderCount = mMaxParticles - startIndex;
    if (count < renderCount) {
      renderCount = count;
    }
    if (renderCount <= 0 || !SendToCard(startIndex + renderCount)) {
      return;
    }

    auto* const device = scfa::gal::Device::GetInstance();
    device->SetVertexDeclaration(mVertexFormat);
    device->SetVertexBuffer(0U, mQuadVertexBuffer, renderCount, 0);
    device->SetVertexBuffer(1U, mInstanceVertexBuffer, 1, startIndex);
    device->SetBufferIndices(mQuadIndexBuffer);
    DrawBoundQuads(1U);
  }

  void ParticleBuffer::RenderInstances(
    const std::shared_ptr<scfa::gal::VertexBuffer>& instances,
    const int count,
    const int startIndex,
    ParticleMesh mesh
  )
  {
    if (count <= 0 || instances == nullptr || !Initialize()) {
      return;
    }

    if (mesh == ParticleMesh::Polygon && !sPolygon.Initialize()) {
      mesh = ParticleMesh::Square;
    }
    const bool polygon = mesh == ParticleMesh::Polygon;
    auto* const device = scfa::gal::Device::GetInstance();
    device->SetVertexDeclaration(mVertexFormat);
    device->SetVertexBuffer(0U, polygon ? sPolygon.vertices : mQuadVertexBuffer, count, 0);
    device->SetVertexBuffer(1U, instances, 1, startIndex);
    device->SetBufferIndices(polygon ? sPolygon.indices : mQuadIndexBuffer);
    DrawBoundQuads(1U, mesh);
  }

  bool ParticleVertices::Initialize()
  {
    if (mIndices != nullptr) {
      return true;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    mVertexFormat = device->CreateVertexFormat(kParticleVerticesFormat);

    scfa::gal::IndexBufferContext indexContext{};
    indexContext.type_ = 1U;
    indexContext.format_ = 1U;
    indexContext.size_ = kParticleQuadIndexCount * kMostQuadsToADraw;
    std::shared_ptr<scfa::gal::IndexBuffer> indices = device->CreateIndexBuffer(&indexContext);
    if (mVertexFormat == nullptr || indices == nullptr) {
      return false;
    }
    auto* index = reinterpret_cast<std::uint16_t*>(indices->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));
    if (index == nullptr) {
      return false;
    }
    for (std::uint32_t quad = 0U; quad < kMostQuadsToADraw; ++quad) {
      for (const std::uint32_t vertex : {0U, 1U, 2U, 0U, 2U, 3U}) {
        *index++ = static_cast<std::uint16_t>(quad * kParticleQuadVertexCount + vertex);
      }
    }
    (void)indices->Unlock();
    mIndices = std::move(indices);
    scfa::Logf("particle batch: drawn as plain vertices (ren_ParticleVertices)");
    return true;
  }

  bool ParticleVertices::Render(
    const std::shared_ptr<scfa::gal::VertexBuffer>& particles,
    const std::uint32_t first,
    const std::uint32_t count
  )
  {
    if (!Initialize()) {
      return false;
    }
    auto* const device = scfa::gal::Device::GetInstance();
    device->SetVertexDeclaration(mVertexFormat);
    device->SetBufferIndices(mIndices);
    for (std::uint32_t drawn = 0U; drawn < count; drawn += kMostQuadsToADraw) {
      device->SetVertexBuffer(0U, particles, 1, static_cast<int>((first + drawn) * kParticleQuadVertexCount));
      DrawBoundQuads(std::min(count - drawn, kMostQuadsToADraw));
    }
    return true;
  }

  /**
   * Lazily creates particle vertex/index GPU resources and seeds static quad data.
   */
  bool ParticleBuffer::Initialize()
  {
    if (mInitialized) {
      return true;
    }

    scfa::gal::Device* const deviceBase = scfa::gal::Device::GetInstance();
    if (deviceBase == nullptr) {
      return false;
    }

    auto* const device = deviceBase;

    std::shared_ptr<scfa::gal::VertexFormat> vertexFormat;
    vertexFormat = device->CreateVertexFormat(19U);
    mVertexFormat = vertexFormat;

    scfa::gal::VertexBufferContext quadVertexContext{};
    quadVertexContext.type_ = 2U;
    quadVertexContext.usage_ = 1U;
    quadVertexContext.vertexCount_ = 4U;
    quadVertexContext.stride_ = 8U;

    std::shared_ptr<scfa::gal::VertexBuffer> quadVertexBuffer;
    quadVertexBuffer = device->CreateVertexBuffer(&quadVertexContext);
    mQuadVertexBuffer = quadVertexBuffer;

    void* const quadVertexData = mQuadVertexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None);
    // Raw GPU upload: static particle quad vertex blob into the locked buffer.
    std::copy(
      kParticleQuadVertexLane.begin(),
      kParticleQuadVertexLane.end(),
      static_cast<decltype(kParticleQuadVertexLane)::value_type*>(quadVertexData)
    );
    (void)mQuadVertexBuffer->Unlock();

    // Changed in our engine implementation: the instance buffer is made by the first draw of this buffer alone
    // (SendToCard); a gathered draw never needs it.

    scfa::gal::IndexBufferContext indexContext{};
    indexContext.type_ = 1U;
    indexContext.format_ = 1U;
    indexContext.size_ = 6U;

    std::shared_ptr<scfa::gal::IndexBuffer> indexBuffer;
    indexBuffer = device->CreateIndexBuffer(&indexContext);
    mQuadIndexBuffer = indexBuffer;

    auto* const indexWords =
      reinterpret_cast<std::uint32_t*>(mQuadIndexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));
    indexWords[0] = kParticleQuadIndexLane[0];
    indexWords[1] = kParticleQuadIndexLane[1];
    indexWords[2] = kParticleQuadIndexLane[2];
    (void)mQuadIndexBuffer->Unlock();

    mInitialized = true;
    return mInitialized;
  }
} // namespace moho
