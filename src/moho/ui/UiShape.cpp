// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see UiShape.h).

#include "moho/ui/UiShape.h"

#include <algorithm>
#include <cmath>

namespace moho
{
  namespace
  {
    /**
     * The notch's sides rise 1.7 units across for each unit of depth, as the design's window outline.
     */
    constexpr float kNotchSlope = 1.7f;
    /**
     * The tube's inner halo is this much wider than its core, unblurred (the design's `w + 1.8` stroke).
     */
    constexpr float kInnerHalo = 1.8f;
    /**
     * From this argument on Erf is exactly 1 in float: the exp term is under 1e-9, far below 1.0f's half step (3e-8).
     */
    constexpr float kErfWhole = 4.5f;

    float Saturate(
      const float v
    )
    {
      return std::clamp(v, 0.0f, 1.0f);
    }

    float Coverage(
      const float distance,
      const float aa
    )
    {
      return Saturate(0.5f - distance / aa);
    }

    /**
     * erf, to about 1e-4 (Winitzki's approximation); the shader uses the same.
     */
    float Erf(
      const float x
    )
    {
      const float x2 = x * x;
      const float a = 0.147f;
      const float e = std::sqrt(1.0f - std::exp(-x2 * (1.2732395f + a * x2) / (1.0f + a * x2)));
      return x < 0.0f ? -e : e;
    }

    /**
     * A band `half` wide each side of the outline, blurred by a Gaussian of `sigma`, at `edge` from the outline.
     */
    float Band(
      const float edge,
      const float half,
      const float sigma,
      const float aa
    )
    {
      if (sigma < 0.05f) {
        return Coverage(edge - half, aa);
      }
      const float k = 1.0f / (sigma * 1.41421356f);
      return Saturate(0.5f * (Erf((half - edge) * k) + Erf((half + edge) * k)));
    }

    void Unpack(
      const std::uint32_t argb,
      float out[4]
    )
    {
      out[0] = static_cast<float>((argb >> 16u) & 255u) / 255.0f;
      out[1] = static_cast<float>((argb >> 8u) & 255u) / 255.0f;
      out[2] = static_cast<float>(argb & 255u) / 255.0f;
      out[3] = static_cast<float>(argb >> 24u) / 255.0f;
    }

    /**
     * Premultiplied `acc` under straight colour `c` at coverage `a`.
     */
    void Over(
      float acc[4],
      const float c[3],
      const float a
    )
    {
      for (int i = 0; i < 3; ++i) {
        acc[i] = acc[i] * (1.0f - a) + c[i] * a;
      }
      acc[3] = acc[3] * (1.0f - a) + a;
    }

    float BoxDistance(
      const UiShapeGpu& s,
      const float x,
      const float y
    )
    {
      const float bx = s.mSizeX * 0.5f;
      const float by = s.mSizeY * 0.5f;
      const float cx = x - (s.mOriginX + bx);
      const float cy = y - (s.mOriginY + by);
      const float r =
        cx < 0.0f ? (cy < 0.0f ? s.mCorners[0] : s.mCorners[3]) : (cy < 0.0f ? s.mCorners[1] : s.mCorners[2]);
      float d;
      if (r < 0.0f) {
        const float rr = -r;
        const float qx = std::fabs(cx) - bx + rr;
        const float qy = std::fabs(cy) - by + rr;
        const float ox = std::max(qx, 0.0f);
        const float oy = std::max(qy, 0.0f);
        d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rr;
      } else {
        const float qx = std::fabs(cx) - bx;
        const float qy = std::fabs(cy) - by;
        d = std::max(qx, qy);
        if (r > 0.0f) {
          d = std::max(d, (qx + qy + r) * 0.70710678f);
        }
      }
      if (s.mNotchDepth > 0.0f) {
        const float inward = by - std::fabs(cy);
        const float across = std::fabs(cx) - s.mNotchHalf - (s.mNotchDepth - inward) * kNotchSlope;
        const float notch = std::max(inward - s.mNotchDepth, across / std::sqrt(1.0f + kNotchSlope * kNotchSlope));
        d = std::max(d, -notch);
      }
      return d;
    }

    float SegmentDistance(
      const float px,
      const float py,
      const float ax,
      const float ay,
      const float bx,
      const float by
    )
    {
      const float pax = px - ax;
      const float pay = py - ay;
      const float bax = bx - ax;
      const float bay = by - ay;
      const float len2 = bax * bax + bay * bay;
      const float h = len2 > 0.0f ? Saturate((pax * bax + pay * bay) / len2) : 0.0f;
      const float dx = pax - bax * h;
      const float dy = pay - bay * h;
      return std::sqrt(dx * dx + dy * dy);
    }

    std::uint32_t WithAlpha(
      const std::uint32_t argb,
      const float alpha
    )
    {
      const float a = static_cast<float>(argb >> 24u) * Saturate(alpha);
      return (argb & 0x00FFFFFFu) | (static_cast<std::uint32_t>(std::lround(a)) << 24u);
    }
    float sGlobalScale = 1.0f;
  } // namespace

  float UiShapeGlobalScale()
  {
    return sGlobalScale;
  }

  void UiPlotLayers(
    const UiPlot& plot,
    const float width,
    const float height,
    std::vector<UiShapeLayer>& out
  )
  {
    out.clear();
    if (!(width > 0.0f) || !(height > 0.0f)) {
      return;
    }
    for (const UiPlot::Bar& bar : plot.mBars) {
      if (!(bar.mWidth > 0.0f) || !(bar.mHeight > 0.0f) || (bar.mColor >> 24u) == 0u) {
        continue;
      }
      UiShapeLayer box;
      box.mInset[0] = bar.mLeft;
      box.mInset[1] = bar.mTop;
      box.mInset[2] = width - (bar.mLeft + bar.mWidth);
      box.mInset[3] = height - (bar.mTop + bar.mHeight);
      box.mFillTop = bar.mColor;
      box.mFillBottom = bar.mColor;
      out.push_back(box);
    }
    const int count = static_cast<int>(plot.mValues.size());
    const int slots = std::max(plot.mSlots, count);
    if (count < 2 || slots < 2) {
      return;
    }
    const int first = slots - count; // the values fill the last places
    const auto x = [&](const int i) {
      return static_cast<float>(first + i) / static_cast<float>(slots - 1);
    };
    const auto y = [&](const int i) {
      const float v = plot.mValues[static_cast<std::size_t>(i)];
      const float f = plot.mTop > 0.0f && std::isfinite(v) ? v / plot.mTop : 0.0f;
      return 1.0f - std::clamp(f, 0.0f, 1.0f);
    };
    out.reserve(static_cast<std::size_t>(count - 1) * 2u);
    if ((plot.mFillColor >> 24u) != 0u) {
      for (int i = 0; i + 1 < count; ++i) {
        // a strip from the segment's middle height down: stepped by under a pixel at the graph's spacing
        UiShapeLayer fill;
        fill.mInset[0] = x(i) * width;
        fill.mInset[1] = (y(i) + y(i + 1)) * 0.5f * height;
        fill.mInset[2] = (1.0f - x(i + 1)) * width;
        fill.mFillTop = plot.mFillColor;
        fill.mFillBottom = plot.mFillColor;
        out.push_back(fill);
      }
    }
    for (int i = 0; i + 1 < count; ++i) {
      UiShapeLayer segment;
      segment.mKind = UiShapeKind::Line;
      segment.mPointCount = 2;
      segment.mAnchors[0] = x(i);
      segment.mAnchors[1] = y(i);
      segment.mAnchors[2] = x(i + 1);
      segment.mAnchors[3] = y(i + 1);
      segment.mCoreWidth = plot.mLineWidth;
      segment.mCoreColor = plot.mLineColor;
      segment.mGlow = 0.0f; // the core alone
      out.push_back(segment);
    }
  }

  void UiShapeSetGlobalScale(
    const float scale
  )
  {
    sGlobalScale = std::isfinite(scale) && scale > 0.0f && scale <= 64.0f ? scale : 1.0f;
  }

  bool UiShapeBuild(
    const UiShapeLayer& layer,
    const float left,
    const float top,
    const float right,
    const float bottom,
    const float scale,
    UiShapeQuad& out
  )
  {
    UiShapeGpu& s = out.mShape;
    s = UiShapeGpu{};
    out.mOriented = false;
    out.mHasHole = false;
    out.mHasInterior = false;
    const float k = scale > 0.0f ? scale : 1.0f;
    for (int i = 0; i < 4; ++i) {
      s.mCorners[i] = layer.mCorners[i] * k;
    }
    s.mNotchHalf = layer.mNotchHalf * k;
    s.mNotchDepth = layer.mNotchDepth * k;
    s.mCoreWidth = layer.mCoreWidth * k;
    s.mHaloWidth = layer.mHaloWidth * k;
    s.mHaloBlur = layer.mHaloBlur * k;
    s.mFillTop = WithAlpha(layer.mFillTop, layer.mAlpha);
    s.mFillMid = WithAlpha(layer.mFillMid, layer.mAlpha);
    s.mFillBottom = WithAlpha(layer.mFillBottom, layer.mAlpha);
    s.mFillMidAt = Saturate(layer.mFillMidAt);
    s.mCoreColor = WithAlpha(layer.mCoreColor, layer.mAlpha);
    s.mGlowColor = WithAlpha(layer.mGlowColor, layer.mAlpha);
    s.mGlow = (layer.mGlowColor >> 24u) != 0u ? Saturate(layer.mGlow) : 0.0f;
    s.mScanColor = WithAlpha(layer.mScanColor, layer.mAlpha);
    s.mScanPeriod = layer.mScanPeriod * k;
    s.mWashColor = WithAlpha(layer.mWashColor, layer.mAlpha);
    s.mWashWidth = layer.mWashWidth * k;
    s.mWashBlur = layer.mWashBlur * k;
    s.mEdgeColor = WithAlpha(layer.mEdgeColor, layer.mAlpha);
    s.mEdgeWidth = layer.mEdgeWidth * k;
    s.mShadowBlur = layer.mShadowBlur * k;
    s.mShadowAlpha = Saturate(layer.mShadowAlpha * layer.mAlpha);
    s.mShadowDrop = layer.mShadowDrop * k;

    // What the shape draws outside its outline: the halo (three standard deviations past its band) and the shadow.
    float reach = s.mCoreWidth * 0.5f;
    if (s.mGlow > 0.0f && s.mHaloWidth > 0.0f) {
      reach += s.mHaloWidth * 0.5f + s.mHaloBlur * 3.0f;
    }
    if (s.mShadowAlpha > 0.0f && s.mShadowBlur > 0.0f) {
      reach = std::max(reach, s.mShadowBlur * 3.0f + std::fabs(s.mShadowDrop));
    }
    reach = std::ceil(reach + 1.0f); // the anti-aliased edge, and whole pixels so the quad doesn't land between

    float x0;
    float y0;
    float x1;
    float y1;
    if (layer.mKind == UiShapeKind::Box) {
      const float bx0 = left + layer.mInset[0] * k;
      const float by0 = top + layer.mInset[1] * k;
      const float bx1 = layer.mBoxWidth > 0.0f ? bx0 + layer.mBoxWidth * k : right - layer.mInset[2] * k;
      const float by1 = layer.mBoxHeight > 0.0f ? by0 + layer.mBoxHeight * k : bottom - layer.mInset[3] * k;
      if (!(bx1 > bx0 && by1 > by0)) {
        return false;
      }
      x0 = bx0 - reach;
      y0 = by0 - reach;
      x1 = bx1 + reach;
      y1 = by1 + reach;
      s.mOriginX = reach;
      s.mOriginY = reach;
      s.mSizeX = bx1 - bx0;
      s.mSizeY = by1 - by0;
      s.mKind = static_cast<std::uint32_t>(UiShapeKind::Box);
      // a hollow frame: how deep inside its outline anything still draws, then the rest is left out
      const bool hollow = (s.mFillTop >> 24u) == 0u && (s.mFillMid >> 24u) == 0u && (s.mFillBottom >> 24u) == 0u &&
        ((s.mScanColor >> 24u) == 0u || !(s.mScanPeriod > 0.0f)) && !(s.mShadowAlpha > 0.0f && s.mShadowBlur > 0.0f);
      if (hollow) {
        float depth = s.mCoreWidth * 0.5f + 0.9f; // the core and the glow's bright rim
        if (s.mGlow > 0.0f && s.mHaloWidth > 0.0f) {
          depth = std::max(depth, s.mCoreWidth * 0.5f + s.mHaloWidth * 0.5f + s.mHaloBlur * 3.0f);
        }
        if ((s.mEdgeColor >> 24u) != 0u && s.mEdgeWidth > 0.0f) {
          depth = std::max(depth, s.mEdgeWidth * 0.5f);
        }
        if ((s.mWashColor >> 24u) != 0u && s.mWashWidth > 0.0f) {
          depth = std::max(depth, s.mWashWidth * 0.5f + s.mWashBlur * 3.0f);
        }
        float corner = 0.0f;
        for (const float c : s.mCorners) {
          corner = std::max(corner, std::fabs(c));
        }
        // whole pixels, past the anti-aliased edge; cut corners and the notch reach further in
        const float insetX = std::ceil(depth + 2.0f + corner);
        const float insetY = std::ceil(depth + 2.0f + corner + std::max(0.0f, s.mNotchDepth));
        const float hole[4] = {bx0 + insetX, by0 + insetY, bx1 - insetX, by1 - insetY};
        if (hole[2] - hole[0] >= 4.0f && hole[3] - hole[1] >= 4.0f) {
          std::copy(std::begin(hole), std::end(hole), out.mHole);
          out.mHasHole = true;
        }
      } else {
        // A filled box: how deep inside its outline a band, halo or the shadow's edge can still add anything. A sharp
        // band ends half a pixel past its width; a blurred one where both its erf terms are exactly -1 and 1
        // (kErfWhole standard deviations times the square root of two); the shadow moves at most its drop.
        const auto Blurred = [](const float half, const float sigma) {
          return sigma < 0.05f ? half + 0.5f : half + kErfWhole * 1.41421356f * sigma;
        };
        float depth = 0.5f; // the fill's own anti-aliased edge
        const float half = s.mCoreWidth * 0.5f;
        if (s.mCoreWidth > 0.0f) {
          depth = std::max(depth, half + 0.5f);
        }
        if (s.mGlow > 0.0f && s.mHaloWidth > 0.0f) {
          depth = std::max(depth, Blurred(half + s.mHaloWidth * 0.5f, s.mHaloBlur));
          depth = std::max(depth, half + kInnerHalo * 0.5f + 0.5f);
        }
        if ((s.mEdgeColor >> 24u) != 0u && s.mEdgeWidth > 0.0f) {
          depth = std::max(depth, s.mEdgeWidth * 0.5f + 0.5f);
        }
        if ((s.mWashColor >> 24u) != 0u && s.mWashWidth > 0.0f) {
          depth = std::max(depth, Blurred(s.mWashWidth * 0.5f, s.mWashBlur));
        }
        if (s.mShadowAlpha > 0.0f && s.mShadowBlur > 0.0f) {
          depth = std::max(depth, std::fabs(s.mShadowDrop) + kErfWhole * 1.41421356f * s.mShadowBlur);
        }
        float corner = 0.0f;
        for (const float c : s.mCorners) {
          corner = std::max(corner, std::fabs(c));
        }
        const float insetX = std::ceil(depth + 2.0f + corner);
        const float insetY = std::ceil(depth + 2.0f + corner + std::max(0.0f, s.mNotchDepth));
        const float middle[4] = {bx0 + insetX, by0 + insetY, bx1 - insetX, by1 - insetY};
        if (middle[2] - middle[0] >= 4.0f && middle[3] - middle[1] >= 4.0f) {
          std::copy(std::begin(middle), std::end(middle), out.mInterior);
          out.mHasInterior = true;
        }
      }
    } else {
      const auto AnchorX = [&](const int point) {
        return left + (right - left) * layer.mAnchors[point * 2];
      };
      const auto AnchorY = [&](const int point) {
        return top + (bottom - top) * layer.mAnchors[point * 2 + 1];
      };
      float screen[8] = {};
      int count = 0;
      if (layer.mKind == UiShapeKind::Circle) {
        screen[0] = AnchorX(0) + layer.mPoints[0] * k;
        screen[1] = AnchorY(0) + layer.mPoints[1] * k;
        const float radius = layer.mPoints[2] * k;
        if (!(radius > 0.0f)) {
          return false;
        }
        x0 = screen[0] - radius - reach;
        y0 = screen[1] - radius - reach;
        x1 = screen[0] + radius + reach;
        y1 = screen[1] + radius + reach;
        s.mPoints[2] = radius;
        count = 1;
      } else {
        count = std::clamp(layer.mPointCount, 2, 4);
        x0 = y0 = 1e30f;
        x1 = y1 = -1e30f;
        for (int i = 0; i < count; ++i) {
          screen[i * 2] = AnchorX(i) + layer.mPoints[i * 2] * k;
          screen[i * 2 + 1] = AnchorY(i) + layer.mPoints[i * 2 + 1] * k;
          x0 = std::min(x0, screen[i * 2]);
          x1 = std::max(x1, screen[i * 2]);
          y0 = std::min(y0, screen[i * 2 + 1]);
          y1 = std::max(y1, screen[i * 2 + 1]);
        }
        x0 -= reach;
        y0 -= reach;
        x1 += reach;
        y1 += reach;
      }
      for (int i = 0; i < count; ++i) {
        s.mPoints[i * 2] = screen[i * 2] - x0;
        s.mPoints[i * 2 + 1] = screen[i * 2 + 1] - y0;
      }
      s.mKind = static_cast<std::uint32_t>(layer.mKind) | (static_cast<std::uint32_t>(count) << 8u);
      // a diagonal line: a quad turned along it covers its reach on each side, not the whole box around it
      if (layer.mKind == UiShapeKind::Line && count == 2) {
        const float dx = screen[2] - screen[0];
        const float dy = screen[3] - screen[1];
        const float length = std::sqrt(dx * dx + dy * dy);
        if (length > 0.0f && std::fabs(dx) > 0.5f && std::fabs(dy) > 0.5f) {
          const float ux = dx / length * reach, uy = dy / length * reach; // along the line
          const float nx = -uy, ny = ux;                                  // across it
          const float ax = screen[0] - ux, ay = screen[1] - uy;           // the ends, pushed out by the reach
          const float bx = screen[2] + ux, by = screen[3] + uy;
          const float corners[8] = {ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, ax - nx, ay - ny};
          std::copy(std::begin(corners), std::end(corners), out.mCorners);
          out.mOriented = true;
        }
      }
    }
    out.mLeft = x0;
    out.mTop = y0;
    out.mRight = x1;
    out.mBottom = y1;
    return true;
  }

  float UiShapeDistance(
    const UiShapeGpu& s,
    const float x,
    const float y
  )
  {
    const auto kind = static_cast<UiShapeKind>(s.mKind & 255u);
    if (kind == UiShapeKind::Box) {
      return BoxDistance(s, x, y);
    }
    if (kind == UiShapeKind::Circle) {
      const float dx = x - s.mPoints[0];
      const float dy = y - s.mPoints[1];
      return std::sqrt(dx * dx + dy * dy) - s.mPoints[2];
    }
    const int count = std::clamp(static_cast<int>((s.mKind >> 8u) & 255u), 2, 4);
    float d = 1e30f;
    for (int i = 0; i + 1 < count; ++i) {
      d = std::min(
        d, SegmentDistance(x, y, s.mPoints[i * 2], s.mPoints[i * 2 + 1], s.mPoints[i * 2 + 2], s.mPoints[i * 2 + 3])
      );
    }
    return d;
  }

  namespace
  {
    /**
     * The fill's gradient and the scan lines over `acc`, `inside` the outline's coverage (UiShapeFillAndScan).
     */
    void FillAndScan(
      const UiShapeGpu& s,
      const float y,
      const float inside,
      float acc[4]
    )
    {
      const auto kind = static_cast<UiShapeKind>(s.mKind & 255u);
      float top[4];
      float mid[4];
      float bottom[4];
      Unpack(s.mFillTop, top);
      Unpack(s.mFillMid, mid);
      Unpack(s.mFillBottom, bottom);
      if (top[3] > 0.0f || mid[3] > 0.0f || bottom[3] > 0.0f) {
        const float t = kind == UiShapeKind::Box && s.mSizeY > 0.0f ? Saturate((y - s.mOriginY) / s.mSizeY) : 0.0f;
        float fill[4];
        const float at = s.mFillMidAt;
        for (int i = 0; i < 4; ++i) {
          if (at <= 0.0f || at >= 1.0f) {
            fill[i] = top[i] + (bottom[i] - top[i]) * t;
          } else if (t < at) {
            fill[i] = top[i] + (mid[i] - top[i]) * (t / at);
          } else {
            fill[i] = mid[i] + (bottom[i] - mid[i]) * ((t - at) / (1.0f - at));
          }
        }
        Over(acc, fill, fill[3] * inside);
      }
      float scan[4];
      Unpack(s.mScanColor, scan);
      if (scan[3] > 0.0f && s.mScanPeriod > 0.0f) {
        // a one-pixel line at the start of each period
        const float phase = (y - s.mOriginY) / s.mScanPeriod;
        const float line = (phase - std::floor(phase)) * s.mScanPeriod < 1.0f ? 1.0f : 0.0f;
        Over(acc, scan, scan[3] * line * inside);
      }
    }
  } // namespace

  void UiShapeShade(
    const UiShapeGpu& s,
    const float x,
    const float y,
    float rgba[4]
  )
  {
    constexpr float aa = 1.0f;
    const auto kind = static_cast<UiShapeKind>(s.mKind & 255u);
    const float d = UiShapeDistance(s, x, y);
    float acc[4] = {};
    float edge = d;
    if (kind != UiShapeKind::Line) {
      if (s.mShadowAlpha > 0.0f && s.mShadowBlur > 0.0f) {
        // a Gaussian-blurred copy of the shape: half covered on the outline
        const float ds = UiShapeDistance(s, x, y - s.mShadowDrop);
        const float black[3] = {};
        Over(acc, black, s.mShadowAlpha * 0.5f * (1.0f - Erf(ds / (s.mShadowBlur * 1.41421356f))));
      }
      const float inside = Coverage(d, aa);
      FillAndScan(s, y, inside, acc);
      const float rim = std::fabs(d);
      float edgeColor[4];
      Unpack(s.mEdgeColor, edgeColor);
      if (edgeColor[3] > 0.0f && s.mEdgeWidth > 0.0f) {
        Over(acc, edgeColor, edgeColor[3] * Band(rim, s.mEdgeWidth * 0.5f, 0.0f, aa) * inside);
      }
      float wash[4];
      Unpack(s.mWashColor, wash);
      if (wash[3] > 0.0f && s.mWashWidth > 0.0f) {
        Over(acc, wash, wash[3] * Band(rim, s.mWashWidth * 0.5f, s.mWashBlur, aa) * inside);
      }
      edge = kind == UiShapeKind::Circle ? std::max(d, 0.0f) : rim;
    }
    const float half = s.mCoreWidth * 0.5f;
    if (s.mGlow > 0.0f && s.mHaloWidth > 0.0f) {
      float glow[4];
      Unpack(s.mGlowColor, glow);
      Over(acc, glow, glow[3] * 0.34f * s.mGlow * Band(edge, half + s.mHaloWidth * 0.5f, s.mHaloBlur, aa));
      if (s.mCoreWidth > 0.0f) {
        Over(acc, glow, glow[3] * 0.55f * s.mGlow * Band(edge, half + kInnerHalo * 0.5f, 0.0f, aa));
      }
    }
    if (s.mCoreWidth > 0.0f) {
      float core[4];
      Unpack(s.mCoreColor, core);
      const float strength = s.mGlow > 0.0f ? 0.65f + 0.35f * s.mGlow : 1.0f;
      Over(acc, core, core[3] * strength * Band(edge, half, 0.0f, aa));
    }
    rgba[3] = acc[3];
    for (int i = 0; i < 3; ++i) {
      rgba[i] = acc[3] > 0.0f ? acc[i] / acc[3] : 0.0f;
    }
  }

  void UiShapeInteriorShade(
    const UiShapeGpu& s,
    const float x,
    const float y,
    float rgba[4]
  )
  {
    (void)x;
    float acc[4] = {};
    if (s.mShadowAlpha > 0.0f && s.mShadowBlur > 0.0f) {
      // deep inside, the lowered copy's erf is exactly -1
      const float black[3] = {};
      Over(acc, black, s.mShadowAlpha * 0.5f * (1.0f - -1.0f));
    }
    FillAndScan(s, y, 1.0f, acc); // the outline's coverage is whole here
    rgba[3] = acc[3];
    for (int i = 0; i < 3; ++i) {
      rgba[i] = acc[3] > 0.0f ? acc[i] / acc[3] : 0.0f;
    }
  }

  bool UiShapeMergeMiddle(
    const UiShapeQuad& lower,
    const UiShapeQuad* const between,
    const std::size_t betweenCount,
    const UiShapeQuad& upper,
    float rect[4]
  )
  {
    const auto filled = [](const UiShapeQuad& quad) {
      return quad.mHasInterior && !quad.mOriented && !quad.mHasHole;
    };
    if (!filled(lower) || !filled(upper)) {
      return false;
    }
    const auto cut = [rect](const float* other) {
      rect[0] = std::max(rect[0], other[0]);
      rect[1] = std::max(rect[1], other[1]);
      rect[2] = std::min(rect[2], other[2]);
      rect[3] = std::min(rect[3], other[3]);
    };
    std::copy(std::begin(lower.mInterior), std::end(lower.mInterior), rect);
    cut(upper.mInterior);
    for (std::size_t i = 0; i < betweenCount; ++i) {
      if (!between[i].mHasHole) {
        return false;
      }
      cut(between[i].mHole);
    }
    constexpr float kMinSide = 64.0f;
    return rect[2] - rect[0] >= kMinSide && rect[3] - rect[1] >= kMinSide;
  }

  /**
   * The same arithmetic as UiShapeDistance and UiShapeShade above; the pixel's size in shape units is `aa`.
   */
  const char kUiShapeHlsl[] = R"hlsl(
struct UiShape
{
    float2 origin;
    float2 size;
    float4 corners;
    float notchHalf;
    float notchDepth;
    float coreWidth;
    float haloWidth;
    uint fillTop;
    uint fillMid;
    uint fillBottom;
    float fillMidAt;
    uint coreColor;
    uint glowColor;
    float haloBlur;
    float glow;
    uint scanColor;
    float scanPeriod;
    uint washColor;
    float washWidth;
    float washBlur;
    uint edgeColor;
    float edgeWidth;
    float shadowBlur;
    float shadowAlpha;
    float shadowDrop;
    uint kind;
    float reserved;
    float4 points01;
    float4 points23;
};

float4 UiShapeUnpack(uint c)
{
    return float4((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24) / 255.0;
}

void UiShapeOver(inout float4 acc, float3 c, float a)
{
    acc.rgb = acc.rgb * (1.0 - a) + c * a;
    acc.a = acc.a * (1.0 - a) + a;
}

float UiShapeCoverage(float distance, float aa)
{
    return saturate(0.5 - distance / aa);
}

float UiShapeErf(float x)
{
    float x2 = x * x;
    float e = sqrt(1.0 - exp(-x2 * (1.2732395 + 0.147 * x2) / (1.0 + 0.147 * x2)));
    return x < 0.0 ? -e : e;
}

float UiShapeBand(float edge, float halfWidth, float sigma, float aa)
{
    if (sigma < 0.05)
    {
        return UiShapeCoverage(edge - halfWidth, aa);
    }
    float k = 1.0 / (sigma * 1.41421356);
    return saturate(0.5 * (UiShapeErf((halfWidth - edge) * k) + UiShapeErf((halfWidth + edge) * k)));
}

float UiShapeBoxDistance(UiShape s, float2 p)
{
    float2 b = s.size * 0.5;
    float2 c = p - (s.origin + b);
    float r = c.x < 0.0 ? (c.y < 0.0 ? s.corners.x : s.corners.w) : (c.y < 0.0 ? s.corners.y : s.corners.z);
    float d;
    if (r < 0.0)
    {
        float rr = -r;
        float2 q = abs(c) - b + rr;
        d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
    }
    else
    {
        float2 q = abs(c) - b;
        d = max(q.x, q.y);
        if (r > 0.0)
        {
            d = max(d, (q.x + q.y + r) * 0.70710678);
        }
    }
    if (s.notchDepth > 0.0)
    {
        float inward = b.y - abs(c.y);
        float across = abs(c.x) - s.notchHalf - (s.notchDepth - inward) * 1.7;
        float notch = max(inward - s.notchDepth, across / sqrt(1.0 + 1.7 * 1.7));
        d = max(d, -notch);
    }
    return d;
}

float UiShapeSegment(float2 p, float2 a, float2 b)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float len2 = dot(ba, ba);
    float h = len2 > 0.0 ? saturate(dot(pa, ba) / len2) : 0.0;
    return length(pa - ba * h);
}

float UiShapeDistance(UiShape s, float2 p)
{
    uint kind = s.kind & 255u;
    if (kind == 0u)
    {
        return UiShapeBoxDistance(s, p);
    }
    if (kind == 2u)
    {
        return length(p - s.points01.xy) - s.points01.z;
    }
    uint count = clamp((s.kind >> 8) & 255u, 2u, 4u);
    float d = UiShapeSegment(p, s.points01.xy, s.points01.zw);
    if (count > 2u)
    {
        d = min(d, UiShapeSegment(p, s.points01.zw, s.points23.xy));
    }
    if (count > 3u)
    {
        d = min(d, UiShapeSegment(p, s.points23.xy, s.points23.zw));
    }
    return d;
}

// The fill's gradient and the scan lines over acc, inside the outline's coverage (the CPU's FillAndScan)
void UiShapeFillAndScan(UiShape s, float2 p, float inside, inout float4 acc)
{
    uint kind = s.kind & 255u;
    float4 top = UiShapeUnpack(s.fillTop);
    float4 mid = UiShapeUnpack(s.fillMid);
    float4 bottom = UiShapeUnpack(s.fillBottom);
    if (top.a > 0.0 || mid.a > 0.0 || bottom.a > 0.0)
    {
        float t = (kind == 0u && s.size.y > 0.0) ? saturate((p.y - s.origin.y) / s.size.y) : 0.0;
        float at = s.fillMidAt;
        float4 fill;
        if (at <= 0.0 || at >= 1.0)
        {
            fill = lerp(top, bottom, t);
        }
        else if (t < at)
        {
            fill = lerp(top, mid, t / at);
        }
        else
        {
            fill = lerp(mid, bottom, (t - at) / (1.0 - at));
        }
        UiShapeOver(acc, fill.rgb, fill.a * inside);
    }
    float4 scan = UiShapeUnpack(s.scanColor);
    if (scan.a > 0.0 && s.scanPeriod > 0.0)
    {
        float scanLine = frac((p.y - s.origin.y) / s.scanPeriod) * s.scanPeriod < 1.0 ? 1.0 : 0.0;
        UiShapeOver(acc, scan.rgb, scan.a * scanLine * inside);
    }
}

// UiShapeShade inside a box's middle (UiShapeQuad::mInterior): every band, halo and the shadow's edge add exactly
// nothing there, the outline's coverage is whole and the lowered copy's erf is exactly -1
float4 UiShapeInteriorShade(UiShape s, float2 p)
{
    float4 acc = 0.0;
    if (s.shadowAlpha > 0.0 && s.shadowBlur > 0.0)
    {
        UiShapeOver(acc, float3(0.0, 0.0, 0.0), s.shadowAlpha * 0.5 * (1.0 - -1.0));
    }
    UiShapeFillAndScan(s, p, 1.0, acc);
    return float4(acc.a > 0.0 ? acc.rgb / acc.a : float3(0.0, 0.0, 0.0), acc.a);
}

float4 UiShapeShade(UiShape s, float2 p, float aa)
{
    uint kind = s.kind & 255u;
    float d = UiShapeDistance(s, p);
    float4 acc = 0.0;
    float edge = d;
    if (kind != 1u)
    {
        if (s.shadowAlpha > 0.0 && s.shadowBlur > 0.0)
        {
            float ds = UiShapeDistance(s, p - float2(0.0, s.shadowDrop));
            UiShapeOver(acc, float3(0.0, 0.0, 0.0), s.shadowAlpha * 0.5 * (1.0 - UiShapeErf(ds / (s.shadowBlur * 1.41421356))));
        }
        float inside = UiShapeCoverage(d, aa);
        UiShapeFillAndScan(s, p, inside, acc);
        float rim = abs(d);
        float4 edgeColor = UiShapeUnpack(s.edgeColor);
        if (edgeColor.a > 0.0 && s.edgeWidth > 0.0)
        {
            UiShapeOver(acc, edgeColor.rgb, edgeColor.a * UiShapeBand(rim, s.edgeWidth * 0.5, 0.0, aa) * inside);
        }
        float4 wash = UiShapeUnpack(s.washColor);
        if (wash.a > 0.0 && s.washWidth > 0.0)
        {
            UiShapeOver(acc, wash.rgb, wash.a * UiShapeBand(rim, s.washWidth * 0.5, s.washBlur, aa) * inside);
        }
        edge = kind == 2u ? max(d, 0.0) : rim;
    }
    float halfWidth = s.coreWidth * 0.5;
    if (s.glow > 0.0 && s.haloWidth > 0.0)
    {
        float4 glow = UiShapeUnpack(s.glowColor);
        UiShapeOver(acc, glow.rgb, glow.a * 0.34 * s.glow * UiShapeBand(edge, halfWidth + s.haloWidth * 0.5, s.haloBlur, aa));
        if (s.coreWidth > 0.0)
        {
            UiShapeOver(acc, glow.rgb, glow.a * 0.55 * s.glow * UiShapeBand(edge, halfWidth + 0.9, 0.0, aa));
        }
    }
    if (s.coreWidth > 0.0)
    {
        float4 core = UiShapeUnpack(s.coreColor);
        float strength = s.glow > 0.0 ? 0.65 + 0.35 * s.glow : 1.0;
        UiShapeOver(acc, core.rgb, core.a * strength * UiShapeBand(edge, halfWidth, 0.0, aa));
    }
    return float4(acc.a > 0.0 ? acc.rgb / acc.a : float3(0.0, 0.0, 0.0), acc.a);
}
)hlsl";
} // namespace moho
