// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/gal/CubeRenderTarget.hpp"
#include "scfa/gal/DepthStencilTarget.hpp"
#include "scfa/gal/RenderTarget.hpp"

namespace scfa::gal
{
  /**
   * Where the device draws: either a 2D colour target (`surface`) or one face
   * of a cube target (`cubeTarget` + `face`), plus the depth/stencil target
   * that goes with it. `Device::ClearTarget` binds one; each device head owns
   * one built around its back buffer.
   */
  class OutputContext
  {
  public:
    /**
     * Initializes one output context with empty target handles, leaving
     * `face` uninitialized.
     */
    OutputContext();

    /**
     * Binds a 2D colour target and its depth/stencil target; the cube
     * handle stays empty. Both handles arrive by value (`ret 0x10`).
     */
    OutputContext(std::shared_ptr<RenderTarget> surface, std::shared_ptr<DepthStencilTarget> depthStencil);

    /**
     * Binds one face of a cube target and its depth/stencil target; the 2D
     * surface handle stays empty. `ret 0x14`: two handles and the face.
     */
    OutputContext(
      std::shared_ptr<CubeRenderTarget> cubeTarget,
      std::int32_t face,
      std::shared_ptr<DepthStencilTarget> depthStencil
    );

    /**
     * Copies one output context, retaining every target handle.
     */
    OutputContext(const OutputContext& other);

    /**
     * Releases the three target handles.
     */
    virtual ~OutputContext();

    OutputContext& operator=(const OutputContext&) = default;

    std::shared_ptr<CubeRenderTarget> cubeTarget;
    std::int32_t face;
    std::shared_ptr<RenderTarget> surface;
    std::shared_ptr<DepthStencilTarget> depthStencil;
  };

  /**
   * Added in our engine implementation: a device's per-head output contexts, `count` of them constructed empty. Null
   * for 0.
   */
  [[nodiscard]] OutputContext* NewOutputContexts(std::uint32_t count);

  /**
   * Destroys and frees what `NewOutputContexts(count)` returned, with the same `count`. Null does nothing.
   */
  void DeleteOutputContexts(OutputContext* contexts, std::uint32_t count) noexcept;
} // namespace scfa::gal
