// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace scfa::gal
{
  class VertexBufferContext
  {
  public:
    /**
     * Initializes vertex-buffer context metadata lanes to zero.
     */
    VertexBufferContext();

    /**
     * Initializes vertex-buffer context lanes from explicit
     * `vertexCount/stride/type/usage` payload values.
     */
    VertexBufferContext(std::uint32_t vertexCount, std::uint32_t stride, std::uint32_t type, std::uint32_t usage);

    virtual ~VertexBufferContext();

    /**
     * Copies vertex-buffer metadata payload lanes from another context.
     */
    VertexBufferContext& AssignFrom(const VertexBufferContext& other);

  public:
    std::uint32_t type_ = 0;
    std::uint32_t usage_ = 0;
    /**
     * The buffer is `vertexCount_ * stride_` bytes (`CreateVertexBuffer`), and
     * the stream setter binds `stride_` to `IASetVertexBuffers` and scales the
     * start vertex by it.
     */
    std::uint32_t vertexCount_ = 0;
    std::uint32_t stride_ = 0;
  };
} // namespace scfa::gal
