// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>

namespace moho
{
  /**
   * GeomCamera3 is a struct everywhere else, including its own definition.
   */
  struct GeomCamera3;
  class ID3DVertexSheet;

  /**
   * Draws the full-screen quad the silhouette pass renders through. The whole
   * object is that one quad: `Init` builds a four-vertex sheet sized to the
   * primary head, and the destructor releases it.
   *
   * The namespace is folded to `moho` to match every other type in this tree.
   */
  class Silhouette
  {
  public:
    /**
     * The compiler inlined the shared_ptr release sequence (use-count decrement + optional dispose vcall, weak-count
     * decrement + optional destroy vcall) twice over the same slot.
     */
    virtual ~Silhouette();

    /**
     * Rebuilds the silhouette pass's full-screen quad. Drops whatever sheet was held, allocates a fresh four-vertex
     * sheet, and writes a quad scaled to the primary head's pixel size.
     */
    void Init();

  public:
    /**
     * Draws the silhouette overlay into one render target and composites it
     * with the frame effect's `TSilhouette` technique.
     */
    void Render(const GeomCamera3& camera, std::int32_t renderTargetIndex);

    std::shared_ptr<ID3DVertexSheet> mQuadVertexSheet;
  };

  // sizeof(Silhouette) is at least 0x0C (pi_}), so no hard size_assert here.
} // namespace moho
