// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/gal/VertexBuffer.hpp"
#include "moho/render/CRenFrame.h"
#include "moho/render/RenderGeometryBuffers.h"

namespace scfa::gal
{
  class Effect;
}

namespace moho
{
  class CWldSession;
  struct GeomCamera3;

  class VisionRenderer
  {
  public:
    /**
     * Initializes vision-render frame-pass state and geometry ownership lanes.
     */
    VisionRenderer();

    /**
     * Releases vision-render geometry resources and tears down frame-pass state.
     */
    virtual ~VisionRenderer();

    /**
     * Rebuilds vertex/index geometry used by fog-of-war vision rendering.
     */
    void Init();

    /**
     * Clears and releases vision-render dynamic resources.
     */
    void ResetRenderResources() noexcept;

  public:
    std::uint32_t mIndexCount = 0;
    std::uint32_t mVertexCount = 0;
    RenderGeometryBuffers mGeometry;
    /**
     * Write cursor, in whole `moho::math::Circle2f` instances, into the dynamic
     * per-instance vertex buffer below. `Init` sizes that buffer to 12288
     * circles and `LockVisionInstanceRange` sub-allocates from it with
     * `D3DLOCK_NOOVERWRITE`, wrapping back to 0 with `D3DLOCK_DISCARD`.
     */
    std::uint32_t mInstanceRingCursor = 0;
    std::shared_ptr<scfa::gal::VertexBuffer> mVertexBuffer2;
    CRenFrame mFrame;
  };

  /**
   * Resolves the `"vision"` D3D effect from the device resources and returns its base GAL effect handle.
   */
  [[nodiscard]] std::shared_ptr<scfa::gal::Effect> AcquireVisionBaseEffect();

  /**
   * Added in our engine implementation: at the start of a frame that will draw the fog of war, lets a worker sort out
   * the vision circles that others cover.
   */
  void PrepareFogOfWar(const CWldSession& session);

  /**
   * Draws one frame of the fog-of-war overlay: collects every visible vision circle inside the camera's terrain
   * footprint (`VisionDB::TryAdd`), publishes the count to the `Vision_Total` engine stat, clears the stencil.
   */
  void RenderFogOfWar(
    CWldSession& session,
    VisionRenderer& renderer,
    unsigned int headIndex,
    const GeomCamera3& camera,
    float interpolant
  );
} // namespace moho
