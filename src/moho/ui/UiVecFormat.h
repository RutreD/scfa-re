// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the vector picture pack. The interface's SVG pictures are compiled
// (UiVecSvg.h) into quadratic Bezier segments with their layers and paints, once: the pack goes to the GPU as it is,
// and a picture on screen is one small record naming it. This header is the format's reference.
//
// Layout, little-endian, every table 4-byte aligned and in this order after the header:
//   UiVecHeader, UiVecPicture[pictureCount], UiVecLayer[layerCount], UiVecPaint[paintCount],
//   UiVecSegment[segmentCount], then nameBytes of NUL-terminated UTF-8 names.

#include <cstddef>
#include <cstdint>

namespace moho
{
  inline constexpr std::uint32_t kUiVecMagic = 0x43455653u; // "SVEC"
  inline constexpr std::uint32_t kUiVecVersion = 2u; // 2: up to 4 gradient stops per paint (8 with a Stops paint)
  /**
   * Added in our engine implementation: a gradient of 5 to 8 stops keeps stops 4-7 in a Stops paint right after it
   */
  inline constexpr std::uint32_t kUiVecMaxStops = 8u;

  struct UiVecHeader
  {
    std::uint32_t mMagic = kUiVecMagic;
    std::uint32_t mVersion = kUiVecVersion;
    std::uint32_t mPictureCount = 0u;
    std::uint32_t mLayerCount = 0u;
    std::uint32_t mPaintCount = 0u;
    std::uint32_t mSegmentCount = 0u;
    std::uint32_t mNameBytes = 0u;
    std::uint32_t mReserved = 0u;
  };
  static_assert(sizeof(UiVecHeader) == 32);

  /**
   * One picture: its SVG viewBox and its layers, drawn first to last.
   */
  struct UiVecPicture
  {
    std::uint32_t mNameOffset = 0u; // into the names
    std::uint32_t mNameHash = 0u;   // FNV-1a (32-bit) of the name's bytes
    float mViewBox[4] = {};         // x, y, width, height in picture units
    std::uint32_t mFirstLayer = 0u;
    std::uint32_t mLayerCount = 0u;
  };
  static_assert(sizeof(UiVecPicture) == 32);

  enum class UiVecLayerKind : std::uint32_t
  {
    FillNonZero = 0u,
    FillEvenOdd = 1u,
    Stroke = 2u,       // round ends
    StrokeButt = 3u,   // open ends cut flat at the end point (SVG's default)
    StrokeSquare = 4u, // open ends squared half the width past the end point
    ClipNonZero = 5u,  // a clip-path outline: draws nothing; later layers naming it (mGroup >> 16) show only inside
    ClipEvenOdd = 6u,
  };

  /**
   * A flat- or square-ended stroke marks each open end with a segment whose three points are that end; it draws
   * nothing and tells the segment next to it that its end there is open.
   */

  /**
   * One painted outline: a run of segments filled by a rule or stroked with a width.
   */
  struct UiVecLayer
  {
    std::uint32_t mFirstSegment = 0u;
    std::uint32_t mSegmentCount = 0u;
    std::uint32_t mKind = 0u;  // UiVecLayerKind
    std::uint32_t mPaint = 0u; // index into the paints
    float mHalfWidth = 0.0f;   // a stroke's half width in picture units
    float mBlur = 0.0f;        // a Gaussian's deviation softening the layer (SVG filter: blur), picture units
    // low 16 bits: opacity group, layers sharing one (not 0) are put together, then mGroupOpacity applies; high 16
    // bits: the clip outline (a Clip layer before them with the same number) they show only inside, 0 for none
    std::uint32_t mGroup = 0u;
    float mGroupOpacity = 1.0f;
    float mBounds[4] = {}; // left, top, right, bottom in picture units, the stroke's width included
  };
  static_assert(sizeof(UiVecLayer) == 48);

  enum class UiVecPaintKind : std::uint32_t
  {
    Solid = 0u,
    Linear = 1u,  // mStopCount stops from (x0, y0) to (x1, y1), clamped; colours 0, 1, 2, 3 in order
    Current = 2u, // the colour the draw passes (an SVG's currentColor), times mColor0's alpha
    Stripes = 3u, // mColor0 in horizontal stripes: mFrom[1] tall every mFrom[0], the first starting at y mTo[0]
    Stops = 4u,   // a Linear paint's stops 4-7 (it has over 4): colours 0-3 and mOffsets as its; no layer names it
  };

  struct UiVecPaint
  {
    std::uint32_t mKind = 0u;   // UiVecPaintKind
    std::uint32_t mColor0 = 0u; // ARGB
    std::uint32_t mColor1 = 0u;
    float mOpacity = 1.0f;
    float mFrom[2] = {}; // a linear gradient's ends in picture units
    float mTo[2] = {};
    std::uint32_t mColor2 = 0u;
    std::uint32_t mColor3 = 0u;
    std::uint32_t mStopCount = 2u;        // 2 to 4
    std::uint32_t mOffsets = 0xffff0000u; // stop i's offset along the gradient in byte i, 0 to 255
  };
  static_assert(sizeof(UiVecPaint) == 48);

  /**
   * A quadratic Bezier p0, p1, p2 (a line has p1 at its middle). Coordinates are 16-bit fractions of the picture's
   * viewBox widened by half its size on every side: value 0 is viewBox.x - width / 2, 65535 is viewBox.x + 1.5 * width,
   * so control points a little outside the box still fit. 1/32768 of the width per step.
   */
  struct UiVecSegment
  {
    std::uint16_t mPoints[6] = {}; // x0 y0 x1 y1 x2 y2
  };
  static_assert(sizeof(UiVecSegment) == 12);

  /**
   * A coordinate of `segment` in picture units (`axis` 0 for x, 1 for y; `point` 0..2).
   */
  [[nodiscard]] inline float UiVecDecode(
    const UiVecSegment& segment,
    const float viewBox[4],
    int point,
    int axis
  )
  {
    const float origin = viewBox[axis];
    const float size = viewBox[2 + axis];
    return origin - size * 0.5f + (static_cast<float>(segment.mPoints[point * 2 + axis]) / 65535.0f) * size * 2.0f;
  }

  /**
   * FNV-1a, 32-bit: the picture names' hash in the pack.
   */
  [[nodiscard]] constexpr std::uint32_t UiVecNameHash(
    const char* name,
    std::size_t length
  )
  {
    std::uint32_t hash = 2166136261u;
    for (std::size_t i = 0; i < length; ++i) {
      hash ^= static_cast<std::uint8_t>(name[i]);
      hash *= 16777619u;
    }
    return hash;
  }
} // namespace moho
