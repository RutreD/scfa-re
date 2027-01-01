// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the vector picture pack (UiVecFormat.h) as the engine holds it - the bytes,
// checked once on load so nothing later reads past them, and the arithmetic the GPU repeats for a picture's layers
// (a CPU copy for tests and for renderers that bake pictures into textures).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "moho/ui/UiVecFormat.h"

namespace moho
{
  class UiVecPack
  {
  public:
    /**
     * Takes `bytes` as the pack; false with `why` set when its header, tables or indices don't fit them.
     */
    [[nodiscard]] bool Load(std::vector<std::uint8_t> bytes, std::string& why);

    /**
     * The picture of that name, or nullptr.
     */
    [[nodiscard]] const UiVecPicture* Find(std::string_view name) const;
    [[nodiscard]] std::string_view NameOf(const UiVecPicture& picture) const;

    [[nodiscard]] std::span<const UiVecPicture> Pictures() const
    {
      return mPictures;
    }
    [[nodiscard]] std::span<const UiVecLayer> Layers() const
    {
      return mLayers;
    }
    [[nodiscard]] std::span<const UiVecPaint> Paints() const
    {
      return mPaints;
    }
    [[nodiscard]] std::span<const UiVecSegment> Segments() const
    {
      return mSegments;
    }
    /**
     * The whole pack as loaded, for an upload as it is.
     */
    [[nodiscard]] std::span<const std::uint8_t> Bytes() const
    {
      return mBytes;
    }

  private:
    std::vector<std::uint8_t> mBytes;
    std::span<const UiVecPicture> mPictures;
    std::span<const UiVecLayer> mLayers;
    std::span<const UiVecPaint> mPaints;
    std::span<const UiVecSegment> mSegments;
    std::string_view mNames;
  };

  /**
   * Signed distance, in picture units, from point x, y to `layer` of `picture`: a fill is negative inside (by its
   * rule), a stroke is negative within half its width of the outline.
   */
  [[nodiscard]] float UiVecLayerDistance(
    const UiVecPack& pack,
    const UiVecPicture& picture,
    const UiVecLayer& layer,
    float x,
    float y,
    float strokeScale = 1.0f
  );

  /**
   * Distance from x, y to the quadratic Bezier p0, p1, p2 (closed form, as the shader).
   */
  [[nodiscard]] float UiVecQuadDistance(const float p[6], float x, float y);

  /**
   * Signed crossings of the ray from x, y towards +x with the quadratic p0, p1, p2 (its winding share).
   */
  [[nodiscard]] int UiVecQuadWinding(const float p[6], float x, float y);

  /**
   * Where the line at height y crosses the quadratic p0, p1, p2: up to 2 x values, each with +1 going down or -1
   * going up; UiVecQuadWinding counts those right of its x. Added in our engine implementation.
   */
  [[nodiscard]] int UiVecQuadCrossings(const float p[6], float y, float xs[2], int directions[2]);

  /**
   * A stroke's signed `distance` (round ends) cut at its open end ex, ey whose outward direction is ox, oy: flat
   * there, or (`square`) squared half the width past it. Added in our engine implementation.
   */
  [[nodiscard]] float
  UiVecCapEnd(float distance, float x, float y, float ex, float ey, float ox, float oy, float halfWidth, bool square);

  /**
   * The interface's pack, set once it is loaded; null until then.
   */
  [[nodiscard]] std::shared_ptr<const UiVecPack> UI_GetVecPack();
  /**
   * Counts `UI_SetVecPack` calls, so a GPU copy knows when it is stale.
   */
  [[nodiscard]] std::uint32_t UI_VecPackGeneration();
  void UI_SetVecPack(std::shared_ptr<const UiVecPack> pack);

  /**
   * The shader side of `UiVecLayerDistance`: `UiVecShade(picture, pos, aa, colour)` over the pack bound at t2.
   */
  extern const char kUiVecHlsl[];
} // namespace moho
