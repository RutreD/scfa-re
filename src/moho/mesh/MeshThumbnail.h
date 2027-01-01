// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/Rect2.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/math/Quaternion.h"

namespace moho
{
  class ID3DTextureSheet;
  class MeshInstance;

  class MeshThumbnail
  {
  public:
    /**
     * Initializes one empty thumbnail request with default camera state, identity-forward orientation lane, magenta
     * tint sentinel, and normalized output rectangle `[0,0,1,1]`.
     */
    MeshThumbnail();

    /**
     * Deep-copies the embedded camera payload and value-copy lanes, then
     * bumps shared ownership on the output-sheet smart pointer lane.
     */
    MeshThumbnail(const MeshThumbnail& rhs);

    /**
     * Member-wise copy assignment, the implicit operator's shape: `requestId`, `camera` through
     * `GeomCamera3::operator=`, `meshInstance`, `orientation`, `color`, `outputRect`.
     */
    MeshThumbnail& operator=(const MeshThumbnail& rhs);

    /**
     * Initializes one thumbnail request payload with camera/mesh/output metadata.
     */
    MeshThumbnail(
      const GeomCamera3& camera,
      std::uint32_t requestId,
      MeshInstance* meshInstance,
      const moho::math::Quaternionf& orientation,
      std::uint32_t color,
      const scfa::Rect2f& outputRect,
      const std::shared_ptr<ID3DTextureSheet>& outputSheet
    );

    /**
     * Releases output-sheet ownership and destroys embedded camera payload.
     */
    virtual ~MeshThumbnail();

  public:
    /**
     * The class is 8-aligned through `camera`, which leaves two padding gaps;
     * the constructor and copy skip both.
     */
    std::uint32_t requestId;
    GeomCamera3 camera;
    MeshInstance* meshInstance;
    moho::math::Quaternionf orientation;
    std::uint32_t color;
    scfa::Rect2f outputRect;
    std::shared_ptr<ID3DTextureSheet> outputSheet;
  };
} // namespace moho
