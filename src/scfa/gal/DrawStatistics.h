// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace scfa::gal
{
  /**
   * FAF instrumentation - not part of the GAL.
   *
   * What the active backend's DrawPrimitive / DrawIndexedPrimitive submitted
   * since the last `TakeDrawStatistics()`. `CD3DDevice::PublishDrawStatistics`
   * feeds one frame's worth into the engine's own `Render_DrawPrimCalls`,
   * `Render_PrimitiveCount` and `Render_VertexCount` stats (`ShowStats render`).
   *
   * Counts are per submission. An instanced draw adds its mesh's primitives
   * and vertices once, however many instances it covers, so `drawCalls` is the
   * figure that tracks the renderer's D3D9 CPU cost. Draws D3DX issues on its
   * own (ID3DXFont text) never reach the backend's entry points and are not
   * counted. Every draw is issued from the render thread, so the counters are
   * plain integers.
   */
  struct DrawStatistics
  {
    std::uint32_t drawCalls = 0;
    std::uint32_t primitives = 0;
    std::uint32_t vertices = 0;
    /**
     * Bytes the CPU handed to the GPU: buffer locks/updates and texture uploads
     * (backends that count them; effect constant buffers are not included).
     */
    std::uint64_t uploadBytes = 0;
    /**
     * Pipeline state changes: effect passes applied, input layouts, vertex and
     * index buffers, textures and GPU-driven programs bound.
     */
    std::uint32_t stateChanges = 0;
  };

  [[nodiscard]] inline DrawStatistics& PendingDrawStatistics() noexcept
  {
    static DrawStatistics sPending{};
    return sPending;
  }

  /**
   * Called by a backend after each successful draw submission.
   */
  inline void RecordDraw(
    const std::uint32_t primitiveCount,
    const std::uint32_t vertexCount
  ) noexcept
  {
    DrawStatistics& pending = PendingDrawStatistics();
    ++pending.drawCalls;
    pending.primitives += primitiveCount;
    pending.vertices += vertexCount;
  }

  /**
   * Called by a backend for every upload from the CPU (see `DrawStatistics::uploadBytes`).
   */
  inline void RecordUpload(
    const std::uint64_t bytes
  ) noexcept
  {
    PendingDrawStatistics().uploadBytes += bytes;
  }

  /**
   * Called by a backend for every pipeline state change (see `DrawStatistics::stateChanges`).
   */
  inline void RecordStateChange(
    const std::uint32_t count = 1U
  ) noexcept
  {
    PendingDrawStatistics().stateChanges += count;
  }

  /**
   * Returns everything recorded since the previous call and starts a new tally.
   */
  [[nodiscard]] inline DrawStatistics TakeDrawStatistics() noexcept
  {
    DrawStatistics& pending = PendingDrawStatistics();
    const DrawStatistics taken = pending;
    pending = DrawStatistics{};
    return taken;
  }
} // namespace scfa::gal
