// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/Rect2.h"

namespace moho
{
  namespace detail
  {
    template <class VertexT>
    concept ClipVertexLike = requires(VertexT& v) {
      { v.mX } -> std::convertible_to<float>;
      { v.mY } -> std::convertible_to<float>;
      { v.mZ } -> std::convertible_to<float>;
      { v.mU } -> std::convertible_to<float>;
      { v.mV } -> std::convertible_to<float>;
      { v.mColor } -> std::convertible_to<std::uint32_t>;
    };

    template <class QuadT>
    concept MsdfQuadLike = requires(QuadT& q, std::size_t i) {
      { q.mX[i] } -> std::convertible_to<float>;
      { q.mY[i] } -> std::convertible_to<float>;
      { q.mU[i] } -> std::convertible_to<float>;
      { q.mV[i] } -> std::convertible_to<float>;
      { q.mColor[i] } -> std::convertible_to<std::uint32_t>;
      { q.mZ } -> std::convertible_to<float>;
    };

    inline constexpr float kAxisAlignEps = 1.0e-3f;

    struct ClipSample
    {
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      float u = 0.0f;
      float v = 0.0f;
      std::uint32_t color = 0u;
    };

    [[nodiscard]] inline float BilerpQuadValue(
      const float tl,
      const float tr,
      const float br,
      const float bl,
      const float tx,
      const float ty
    ) noexcept
    {
      const float top = tl + ((tr - tl) * tx);
      const float bottom = bl + ((br - bl) * tx);
      return top + ((bottom - top) * ty);
    }

    /**
     * Linearly interpolates two packed ARGB colors channel-by-channel.
     */
    [[nodiscard]] inline std::uint32_t LerpArgbColor(
      const std::uint32_t c0,
      const std::uint32_t c1,
      const float t
    ) noexcept
    {
      if (c0 == c1) {
        return c0;
      }

      std::uint32_t out = 0u;
      for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        const float ch0 = static_cast<float>((c0 >> shift) & 0xFFu);
        const float ch1 = static_cast<float>((c1 >> shift) & 0xFFu);
        const float mixed = ch0 + ((ch1 - ch0) * t);
        const float clamped = (mixed > 0.0f) ? (mixed < 255.0f ? mixed : 255.0f) : 0.0f;
        const auto rounded = static_cast<std::uint32_t>(clamped + 0.5f);
        out |= (rounded & 0xFFu) << shift;
      }
      return out;
    }

    [[nodiscard]] inline std::uint32_t BilerpArgbColor(
      const std::uint32_t c00,
      const std::uint32_t c10,
      const std::uint32_t c11,
      const std::uint32_t c01,
      const float tx,
      const float ty
    ) noexcept
    {
      if (c00 == c10 && c00 == c11 && c00 == c01) {
        return c00;
      }

      return LerpArgbColor(LerpArgbColor(c00, c10, tx), LerpArgbColor(c01, c11, tx), ty);
    }

    [[nodiscard]] inline ClipSample LerpSample(
      const ClipSample& a,
      const ClipSample& b,
      const float t
    ) noexcept
    {
      return ClipSample{
        a.x + ((b.x - a.x) * t),
        a.y + ((b.y - a.y) * t),
        a.z + ((b.z - a.z) * t),
        a.u + ((b.u - a.u) * t),
        a.v + ((b.v - a.v) * t),
        LerpArgbColor(a.color, b.color, t),
      };
    }

    template <ClipVertexLike VertexT>
    [[nodiscard]] inline ClipSample ToSample(
      const VertexT& v
    ) noexcept
    {
      return ClipSample{v.mX, v.mY, v.mZ, v.mU, v.mV, v.mColor};
    }

    template <ClipVertexLike VertexT>
    inline void FromSample(
      VertexT& v,
      const ClipSample& s
    ) noexcept
    {
      v.mX = s.x;
      v.mY = s.y;
      v.mZ = s.z;
      v.mU = s.u;
      v.mV = s.v;
      v.mColor = s.color;
    }

    [[nodiscard]] inline bool IsAxisAlignedQuadSamples(
      const std::array<ClipSample, 4>& corners
    ) noexcept
    {
      return std::fabs(corners[0].y - corners[1].y) <= kAxisAlignEps &&
        std::fabs(corners[3].y - corners[2].y) <= kAxisAlignEps &&
        std::fabs(corners[0].x - corners[3].x) <= kAxisAlignEps &&
        std::fabs(corners[1].x - corners[2].x) <= kAxisAlignEps;
    }

    enum class ClipStatus : std::uint8_t
    {
      Culled = 0u,
      Unchanged,
      Clipped,
    };

    /**
     * Clips an axis-aligned 4-corner quad (TL, TR, BR, BL) in screen space against `clip`.
     * Returns `Culled` when the clipped area is empty, `Unchanged` when already inside (or when
     * non-axis-aligned and overlapping `clip`), and `Clipped` when `corners` were rewritten.
     */
    [[nodiscard]] inline ClipStatus ClipAxisAlignedQuadSamples(
      std::array<ClipSample, 4>& corners,
      const scfa::Rect2f& clip,
      const bool knownAxisAligned = false
    ) noexcept
    {
      const ClipSample tl = corners[0];
      const ClipSample tr = corners[1];
      const ClipSample br = corners[2];
      const ClipSample bl = corners[3];

      if (!knownAxisAligned && !IsAxisAlignedQuadSamples(corners)) {
        if (clip.x1 <= clip.x0 || clip.z1 <= clip.z0) {
          return ClipStatus::Culled;
        }
        const float minX = (std::min)((std::min)(tl.x, tr.x), (std::min)(br.x, bl.x));
        const float maxX = (std::max)((std::max)(tl.x, tr.x), (std::max)(br.x, bl.x));
        const float minY = (std::min)((std::min)(tl.y, tr.y), (std::min)(br.y, bl.y));
        const float maxY = (std::max)((std::max)(tl.y, tr.y), (std::max)(br.y, bl.y));
        return (maxX > clip.x0 && minX < clip.x1 && maxY > clip.z0 && minY < clip.z1) ? ClipStatus::Unchanged
                                                                                      : ClipStatus::Culled;
      }

      const float xStart = tl.x;
      const float xEnd = tr.x;
      const float yStart = tl.y;
      const float yEnd = bl.y;

      const float minX = (std::min)(xStart, xEnd);
      const float maxX = (std::max)(xStart, xEnd);
      const float minY = (std::min)(yStart, yEnd);
      const float maxY = (std::max)(yStart, yEnd);

      const float clipMinX = (std::max)(minX, clip.x0);
      const float clipMaxX = (std::min)(maxX, clip.x1);
      const float clipMinY = (std::max)(minY, clip.z0);
      const float clipMaxY = (std::min)(maxY, clip.z1);

      if (clipMaxX <= clipMinX || clipMaxY <= clipMinY) {
        return ClipStatus::Culled;
      }

      if (clipMinX == minX && clipMaxX == maxX && clipMinY == minY && clipMaxY == maxY) {
        return ClipStatus::Unchanged;
      }

      const float newXStart = (xStart <= xEnd) ? clipMinX : clipMaxX;
      const float newXEnd = (xStart <= xEnd) ? clipMaxX : clipMinX;
      const float newYStart = (yStart <= yEnd) ? clipMinY : clipMaxY;
      const float newYEnd = (yStart <= yEnd) ? clipMaxY : clipMinY;

      const float spanX = xEnd - xStart;
      const float spanY = yEnd - yStart;
      const float tx0 = (newXStart - xStart) / spanX;
      const float tx1 = (newXEnd - xStart) / spanX;
      const float ty0 = (newYStart - yStart) / spanY;
      const float ty1 = (newYEnd - yStart) / spanY;

      const std::array<float, 4> tx{tx0, tx1, tx1, tx0};
      const std::array<float, 4> ty{ty0, ty0, ty1, ty1};
      const std::array<float, 4> px{newXStart, newXEnd, newXEnd, newXStart};
      const std::array<float, 4> py{newYStart, newYStart, newYEnd, newYEnd};

      for (std::size_t i = 0uz; i < 4uz; ++i) {
        corners[i].x = px[i];
        corners[i].y = py[i];
        corners[i].z = BilerpQuadValue(tl.z, tr.z, br.z, bl.z, tx[i], ty[i]);
        corners[i].u = BilerpQuadValue(tl.u, tr.u, br.u, bl.u, tx[i], ty[i]);
        corners[i].v = BilerpQuadValue(tl.v, tr.v, br.v, bl.v, tx[i], ty[i]);
        corners[i].color = BilerpArgbColor(tl.color, tr.color, br.color, bl.color, tx[i], ty[i]);
      }
      return ClipStatus::Clipped;
    }

    /**
     * Clips a convex 4-corner quad against all 4 edges of `clip` using Sutherland-Hodgman.
     * Returns the clipped polygon vertex count (0 when empty, `< 3` vertices, or degenerate overflow).
     */
    [[nodiscard]] inline std::size_t ClipConvexQuadSamples(
      const std::array<ClipSample, 4>& input,
      const scfa::Rect2f& clip,
      std::array<ClipSample, 8>& output
    ) noexcept
    {
      if (clip.x1 <= clip.x0 || clip.z1 <= clip.z0) {
        return 0uz;
      }

      std::array<ClipSample, 8> work{};
      std::size_t count = 4uz;
      for (std::size_t i = 0uz; i < 4uz; ++i) {
        output[i] = input[i];
      }

      // Ping-pong across 4 edges (`output -> work -> output -> work -> output`) so the final result
      // lands directly in `output` with zero per-edge copies.
      for (std::size_t edge = 0uz; edge < 4uz; ++edge) {
        if (count == 0uz) {
          return 0uz;
        }

        const ClipSample* const src = (edge & 1uz) == 0uz ? output.data() : work.data();
        ClipSample* const dst = (edge & 1uz) == 0uz ? work.data() : output.data();

        auto isInside = [&](const ClipSample& s) noexcept {
          switch (edge) {
          case 0uz:
            return s.x >= clip.x0;
          case 1uz:
            return s.x <= clip.x1;
          case 2uz:
            return s.y >= clip.z0;
          default:
            return s.y <= clip.z1;
          }
        };

        auto intersectEdge = [&](const ClipSample& a, const ClipSample& b) noexcept {
          const bool verticalEdge = edge < 2uz;
          const float boundary = (edge == 0uz) ? clip.x0 : (edge == 1uz) ? clip.x1 : (edge == 2uz) ? clip.z0 : clip.z1;
          const float ca = verticalEdge ? a.x : a.y;
          const float cb = verticalEdge ? b.x : b.y;
          const float denom = cb - ca;
          const float t = (denom != 0.0f) ? std::clamp((boundary - ca) / denom, 0.0f, 1.0f) : 0.0f;
          ClipSample s = LerpSample(a, b, t);
          if (verticalEdge) {
            s.x = boundary;
          } else {
            s.y = boundary;
          }
          return s;
        };

        std::size_t outCount = 0uz;
        auto pushOut = [&](const ClipSample& s) noexcept {
          if (outCount >= output.size()) {
            return false;
          }
          dst[outCount++] = s;
          return true;
        };

        ClipSample prev = src[count - 1uz];
        bool prevInside = isInside(prev);
        for (std::size_t i = 0uz; i < count; ++i) {
          const ClipSample& curr = src[i];
          const bool currInside = isInside(curr);
          if (currInside) {
            if (!prevInside && !pushOut(intersectEdge(prev, curr))) {
              return 0uz;
            }
            if (!pushOut(curr)) {
              return 0uz;
            }
          } else if (prevInside && !pushOut(intersectEdge(prev, curr))) {
            return 0uz;
          }
          prev = curr;
          prevInside = currInside;
        }

        count = outCount;
      }

      return count < 3uz ? 0uz : count;
    }
  } // namespace detail

  /**
   * Returns true when the four quad vertices (TL, TR, BR, BL) form an axis-aligned rectangle.
   */
  template <detail::ClipVertexLike VertexT>
  [[nodiscard]] inline bool IsAxisAlignedQuad(
    const VertexT& topLeft,
    const VertexT& topRight,
    const VertexT& bottomRight,
    const VertexT& bottomLeft
  ) noexcept
  {
    return std::fabs(topLeft.mY - topRight.mY) <= detail::kAxisAlignEps &&
      std::fabs(bottomLeft.mY - bottomRight.mY) <= detail::kAxisAlignEps &&
      std::fabs(topLeft.mX - bottomLeft.mX) <= detail::kAxisAlignEps &&
      std::fabs(topRight.mX - bottomRight.mX) <= detail::kAxisAlignEps;
  }

  /**
   * Moves the sides of an axis-aligned quad (TL, TR, BR, BL) onto whole pixels, `scale` of them to a unit. Quads that
   * share a side still share it. Only a line of up to two units may cover a pixel of its neighbour, as it has one
   * thickness wherever it lies.
   */
  template <detail::ClipVertexLike VertexT>
  inline void SnapQuadToPixels(
    VertexT& topLeft,
    VertexT& topRight,
    VertexT& bottomRight,
    VertexT& bottomLeft,
    const float scale
  ) noexcept
  {
    constexpr float kLineUnits = 2.0f;
    const auto pixel = [scale](const float units) {
      return std::floor((units * scale) + 0.5f);
    };
    const auto side = [&pixel](const float from, const float to) {
      const float length = to - from;
      if (std::fabs(length) > kLineUnits) {
        return pixel(to);
      }
      return pixel(from) + std::copysign(pixel(std::fabs(length)), length);
    };
    const float right = side(topLeft.mX, topRight.mX) / scale;
    const float bottom = side(topLeft.mY, bottomLeft.mY) / scale;
    const float left = pixel(topLeft.mX) / scale;
    const float top = pixel(topLeft.mY) / scale;
    topLeft.mX = bottomLeft.mX = left;
    topRight.mX = bottomRight.mX = right;
    topLeft.mY = topRight.mY = top;
    bottomLeft.mY = bottomRight.mY = bottom;
  }

  /**
   * Clips one axis-aligned quad (TL, TR, BR, BL) to `clip`,
   * proportionally remapping UV coordinates, depth, and vertex colors.
   * Non-axis-aligned quads are culled by AABB when outside `clip` and otherwise pass through unclipped.
   */
  template <detail::ClipVertexLike VertexT>
  [[nodiscard]] inline bool ClipAxisAlignedQuad(
    VertexT& topLeft,
    VertexT& topRight,
    VertexT& bottomRight,
    VertexT& bottomLeft,
    const scfa::Rect2f& clip,
    const bool knownAxisAligned = false
  ) noexcept
  {
    std::array<detail::ClipSample, 4> samples{{
      detail::ToSample(topLeft),
      detail::ToSample(topRight),
      detail::ToSample(bottomRight),
      detail::ToSample(bottomLeft),
    }};

    const detail::ClipStatus status = detail::ClipAxisAlignedQuadSamples(samples, clip, knownAxisAligned);
    if (status == detail::ClipStatus::Culled) {
      return false;
    }
    if (status == detail::ClipStatus::Clipped) {
      detail::FromSample(topLeft, samples[0]);
      detail::FromSample(topRight, samples[1]);
      detail::FromSample(bottomRight, samples[2]);
      detail::FromSample(bottomLeft, samples[3]);
    }
    return true;
  }

  /**
   * Clips a convex/rotated quad (TL, TR, BR, BL) against `clip` using Sutherland-Hodgman.
   * Writes the resulting convex polygon (3..8 vertices) into `outVerts` and returns vertex count (0 if culled).
   */
  template <detail::ClipVertexLike VertexT>
  [[nodiscard]] inline std::size_t ClipConvexQuad(
    const VertexT& topLeft,
    const VertexT& topRight,
    const VertexT& bottomRight,
    const VertexT& bottomLeft,
    const scfa::Rect2f& clip,
    std::array<VertexT, 8>& outVerts
  ) noexcept
  {
    const std::array<detail::ClipSample, 4> input{{
      detail::ToSample(topLeft),
      detail::ToSample(topRight),
      detail::ToSample(bottomRight),
      detail::ToSample(bottomLeft),
    }};
    std::array<detail::ClipSample, 8> output{};
    const std::size_t count = detail::ClipConvexQuadSamples(input, clip, output);
    for (std::size_t i = 0uz; i < count; ++i) {
      detail::FromSample(outVerts[i], output[i]);
    }
    return count;
  }

  /**
   * Clips one axis-aligned `MsdfUiQuad` (MSDF glyph or batched UI quad) to `clip`,
   * proportionally remapping UVs while keeping `mPixelRange` invariant.
   * Non-axis-aligned quads are culled by AABB when outside `clip` and otherwise pass through unclipped.
   */
  template <detail::MsdfQuadLike MsdfQuadT>
  [[nodiscard]] inline bool ClipMsdfQuad(
    MsdfQuadT& quad,
    const scfa::Rect2f& clip
  ) noexcept
  {
    std::array<detail::ClipSample, 4> samples{};
    for (std::size_t i = 0uz; i < 4uz; ++i) {
      samples[i] = {quad.mX[i], quad.mY[i], quad.mZ, quad.mU[i], quad.mV[i], quad.mColor[i]};
    }

    const detail::ClipStatus status = detail::ClipAxisAlignedQuadSamples(samples, clip);
    if (status == detail::ClipStatus::Culled) {
      return false;
    }
    if (status == detail::ClipStatus::Clipped) {
      for (std::size_t i = 0uz; i < 4uz; ++i) {
        quad.mX[i] = samples[i].x;
        quad.mY[i] = samples[i].y;
        quad.mU[i] = samples[i].u;
        quad.mV[i] = samples[i].v;
        quad.mColor[i] = samples[i].color;
      }
      quad.mZ = samples[0].z;
    }
    return true;
  }

  /**
   * Clips one 2D line segment against `clip` using Liang-Barsky.
   * Returns false if the segment lies completely outside `clip`.
   */
  template <detail::ClipVertexLike VertexT>
  [[nodiscard]] inline bool ClipLineSegment(
    VertexT& start,
    VertexT& end,
    const scfa::Rect2f& clip
  ) noexcept
  {
    if (clip.x1 <= clip.x0 || clip.z1 <= clip.z0) {
      return false;
    }

    const float dx = end.mX - start.mX;
    const float dy = end.mY - start.mY;

    float t0 = 0.0f;
    float t1 = 1.0f;
    const std::array<float, 4> p{-dx, dx, -dy, dy};
    const std::array<float, 4> q{start.mX - clip.x0, clip.x1 - start.mX, start.mY - clip.z0, clip.z1 - start.mY};

    for (std::size_t i = 0uz; i < 4uz; ++i) {
      if (p[i] == 0.0f) {
        if (q[i] < 0.0f) {
          return false;
        }
        continue;
      }
      const float r = q[i] / p[i];
      if (p[i] < 0.0f) {
        if (r > t1) {
          return false;
        }
        t0 = (std::max)(t0, r);
      } else {
        if (r < t0) {
          return false;
        }
        t1 = (std::min)(t1, r);
      }
    }

    if (t0 == 0.0f && t1 == 1.0f) {
      return true;
    }

    const detail::ClipSample origStart = detail::ToSample(start);
    const detail::ClipSample origEnd = detail::ToSample(end);
    detail::FromSample(start, detail::LerpSample(origStart, origEnd, t0));
    detail::FromSample(end, detail::LerpSample(origStart, origEnd, t1));
    return true;
  }
} // namespace moho
