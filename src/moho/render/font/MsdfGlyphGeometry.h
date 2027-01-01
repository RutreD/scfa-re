// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "moho/render/font/MsdfFontCook.h"
#include "scfa/core/containers/Rect2.h"

namespace moho
{
  struct SMsdfGlyphPlacement
  {
    float mBaseline;
    float mSize;  // screen pixels per em
    float mScale; // screen pixels per nominal pixel
    float mPageX;
    float mPageY;
    float mInversePageWidth;
    float mInversePageHeight;
  };

  struct SMsdfGlyphStrip
  {
    float mTop;
    float mBottom;
    float mV0;
    float mV1;
  };

  struct SMsdfGlyphGeometry
  {
    /**
     * The strips share the same horizontal span and texture coordinates.
     */
    float mLeft = 0.0f;
    float mRight = 0.0f;
    float mU0 = 0.0f;
    float mU1 = 0.0f;
    std::array<SMsdfGlyphStrip, SMsdfGlyphRows::kMaxStrips> mStrips{};
    std::size_t mCount = 0;
    bool mHasInk = false;

    /**
     * The legacy glyph counter includes ink culled by the clip.
     */
    [[nodiscard]] std::uint32_t GlyphCount() const
    {
      return mHasInk ? 1u : 0u;
    }
  };

  /**
   * Place the bound font's geometry, then cut it against the run's clip.
   */
  class MsdfGlyphRunGeometry
  {
  public:
    MsdfGlyphRunGeometry(
      const MsdfHeightMap& map,
      const SMsdfGlyphPlacement& place,
      const scfa::Rect2f* clip
    )
      : mMap(map)
      , mPlace(place)
      , mClip(clip)
    {}

    [[nodiscard]] SMsdfGlyphGeometry Make(const SMsdfGlyph& glyph, float penX) const;

  private:
    const MsdfHeightMap& mMap;
    SMsdfGlyphPlacement mPlace;
    const scfa::Rect2f* mClip;
  };

  [[nodiscard]] inline SMsdfGlyphGeometry MsdfGlyphRunGeometry::Make(
    const SMsdfGlyph& glyph,
    const float penX
  ) const
  {
    SMsdfGlyphGeometry geometry;
    if (glyph.mAtlasRight <= glyph.mAtlasLeft) {
      return geometry;
    }
    geometry.mHasInk = true;
    geometry.mLeft = penX + glyph.mPlaneLeft * mPlace.mSize;
    geometry.mRight = penX + glyph.mPlaneRight * mPlace.mSize;
    geometry.mU0 = (glyph.mAtlasLeft + mPlace.mPageX) * mPlace.mInversePageWidth;
    geometry.mU1 = (glyph.mAtlasRight + mPlace.mPageX) * mPlace.mInversePageWidth;
    if (mClip != nullptr) {
      const float left = (std::max)(geometry.mLeft, mClip->x0);
      const float right = (std::min)(geometry.mRight, mClip->x1);
      if (left >= right || mClip->z0 >= mClip->z1) {
        return geometry;
      }
      if (left != geometry.mLeft || right != geometry.mRight) {
        const float width = geometry.mRight - geometry.mLeft;
        const float u0 = geometry.mU0;
        geometry.mU0 = std::lerp(u0, geometry.mU1, (left - geometry.mLeft) / width);
        geometry.mU1 = std::lerp(u0, geometry.mU1, (right - geometry.mLeft) / width);
        geometry.mLeft = left;
        geometry.mRight = right;
      }
    }

    const auto rows = mMap.GlyphRows(glyph);
    float top = rows.mEdges[0].ScreenY(mPlace.mBaseline, mPlace.mScale);
    float v0 = (rows.mEdges[0].mAtlasY + mPlace.mPageY) * mPlace.mInversePageHeight;
    for (std::size_t i = 1; i < rows.mCount; ++i) {
      const float bottom = rows.mEdges[i].ScreenY(mPlace.mBaseline, mPlace.mScale);
      const float v1 = (rows.mEdges[i].mAtlasY + mPlace.mPageY) * mPlace.mInversePageHeight;
      const float clippedTop = mClip == nullptr ? top : (std::max)(top, mClip->z0);
      const float clippedBottom = mClip == nullptr ? bottom : (std::min)(bottom, mClip->z1);
      if (clippedTop < clippedBottom) {
        if (clippedTop == top && clippedBottom == bottom) {
          geometry.mStrips[geometry.mCount++] = {top, bottom, v0, v1};
        } else {
          const float height = bottom - top;
          geometry.mStrips[geometry.mCount++] = {
            clippedTop,
            clippedBottom,
            std::lerp(v0, v1, (clippedTop - top) / height),
            std::lerp(v0, v1, (clippedBottom - top) / height),
          };
        }
      }
      top = bottom;
      v0 = v1;
    }
    return geometry;
  }
} // namespace moho
