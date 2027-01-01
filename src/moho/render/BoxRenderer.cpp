// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/BoxRenderer.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "scfa/gal/VertexBufferContext.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/IndexBuffer.hpp"
#include "scfa/gal/VertexBuffer.hpp"

namespace
{
  struct BoxVertex
  {
    float x;
    float y;
    float z;
  };

  constexpr std::array<BoxVertex, 8> kUnitBoxVertices = {{
    {-1.0f, -1.0f, -1.0f},
    {1.0f, -1.0f, -1.0f},
    {1.0f, -1.0f, 1.0f},
    {-1.0f, -1.0f, 1.0f},
    {-1.0f, 1.0f, -1.0f},
    {1.0f, 1.0f, -1.0f},
    {1.0f, 1.0f, 1.0f},
    {-1.0f, 1.0f, 1.0f},
  }};

  /**
   * The winding matters: CastBoundaryCW/CCW select faces by cull mode, while
   * vision.fx and range.fx leave D3DRS_TWOSIDEDSTENCILMODE on (BeginTechnique,
   * never resets it). The reversed winding this table used to have sent the
   * box's far faces through the leaked CCW stencil ops, so the Boundary pass
   * blacked out the whole playable area once fog of war had drawn a frame.
   */
  constexpr std::array<std::uint16_t, 36> kUnitBoxIndices = {{
    4, 1, 0, 1, 4, 5, 5, 2, 1, 2, 5, 6, 6, 3, 2, 3, 6, 7, 0, 3, 7, 7, 4, 0, 7, 5, 4, 7, 6, 5, 0, 2, 3, 0, 1, 2,
  }};
} // namespace

namespace moho
{
  BoxRenderer::~BoxRenderer()
  {
    ResetRenderResources();
  }

  void BoxRenderer::ResetRenderResources() noexcept
  {
    mGeometry.Reset();
  }

  void BoxRenderer::InitializeGeometryResources()
  {
    ResetRenderResources();

    auto* const device = scfa::gal::Device::GetInstance();
    if (!device) {
      return;
    }

    mGeometry.mVertexFormat = device->CreateVertexFormat(1u);

    scfa::gal::VertexBufferContext vertexBufferContext{};
    vertexBufferContext.vertexCount_ = static_cast<std::uint32_t>(kUnitBoxVertices.size());
    vertexBufferContext.stride_ = sizeof(BoxVertex);
    vertexBufferContext.type_ = 1u;
    vertexBufferContext.usage_ = 1u;
    mGeometry.mVertexBuffer = device->CreateVertexBuffer(&vertexBufferContext);

    scfa::gal::IndexBufferContext indexBufferContext{};
    indexBufferContext.size_ = static_cast<std::uint32_t>(kUnitBoxIndices.size());
    indexBufferContext.format_ = 1u;
    indexBufferContext.type_ = 1u;
    mGeometry.mIndexBuffer = device->CreateIndexBuffer(&indexBufferContext);

    if (mGeometry.mVertexBuffer) {
      void* const vertexStorage = mGeometry.mVertexBuffer->Lock(0u, 0u, static_cast<scfa::gal::MohoD3DLockFlags>(0));
      if (vertexStorage) {
        // Raw GPU upload: static unit-box vertex blob into the locked buffer.
        std::copy(
          kUnitBoxVertices.begin(),
          kUnitBoxVertices.end(),
          static_cast<decltype(kUnitBoxVertices)::value_type*>(vertexStorage)
        );
      }
      mGeometry.mVertexBuffer->Unlock();
    }

    if (mGeometry.mIndexBuffer) {
      std::int16_t* const indexStorage =
        mGeometry.mIndexBuffer->Lock(0u, 0u, static_cast<scfa::gal::MohoD3DLockFlags>(0));
      if (indexStorage) {
        // Raw GPU upload: static unit-box index blob into the locked buffer.
        std::copy(kUnitBoxIndices.begin(), kUnitBoxIndices.end(), indexStorage);
      }
      mGeometry.mIndexBuffer->Unlock();
    }
  }
} // namespace moho
