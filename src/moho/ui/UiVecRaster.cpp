// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiVecRaster.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

/**
 * Added in our engine implementation: the CPU side of kUiVecHlsl's UiVecShade (UiVecPack.cpp), line for line.
 */
namespace moho
{
  namespace
  {
    constexpr float kFar = 1e30f;
    constexpr int kTile = 8;

    /**
     * The normal distribution's integral up to x (an erf approximation good to about 1e-3), as UiVecPhi.
     */
    float Phi(
      const float x
    )
    {
      // beyond 8 deviations it is 0 or 1 to float precision; the clamp keeps a far point's distance from overflowing
      const float z = std::clamp(x, -8.0f, 8.0f) * 0.70710678f;
      const float z2 = z * z;
      const float e = std::sqrt(1.0f - std::exp(-z2 * (1.2732395f + 0.147f * z2) / (1.0f + 0.147f * z2)));
      return 0.5f + 0.5f * (z < 0.0f ? -e : e);
    }

    /**
     * How much of [0, t] the stripes cover: `height` at the start of every `period`.
     */
    float Stripes(
      const float t,
      const float period,
      const float height
    )
    {
      const float k = std::floor(t / period);
      return k * height + std::min(t - k * period, height);
    }

    UiVecColor Argb(
      const std::uint32_t c
    )
    {
      return {
        static_cast<float>((c >> 16u) & 255u) / 255.0f,
        static_cast<float>((c >> 8u) & 255u) / 255.0f,
        static_cast<float>(c & 255u) / 255.0f,
        static_cast<float>(c >> 24u) / 255.0f
      };
    }

    /**
     * `src` over `dst`, both straight alpha.
     */
    UiVecColor Over(
      const UiVecColor& dst,
      const UiVecColor& src
    )
    {
      const float outA = src.a + dst.a * (1.0f - src.a);
      if (!(outA > 0.0f)) {
        return {dst.r, dst.g, dst.b, outA};
      }
      const float keep = dst.a * (1.0f - src.a);
      return {
        (src.r * src.a + dst.r * keep) / outA,
        (src.g * src.a + dst.g * keep) / outA,
        (src.b * src.a + dst.b * keep) / outA,
        outA
      };
    }

    /**
     * The layers of `picture` shaded at x, y; `distance(index, layer)` gives a layer's signed distance there (a fill's
     * by its rule, a stroke's to its edge).
     */
    template <typename Distance>
    UiVecColor Shade(
      const UiVecPack& pack,
      const UiVecPicture& picture,
      const float x,
      const float y,
      const float aa,
      const UiVecColor& current,
      const float strokeScale,
      Distance&& distance
    )
    {
      const std::span<const UiVecLayer> layers = pack.Layers().subspan(picture.mFirstLayer, picture.mLayerCount);
      UiVecColor result{0.0f, 0.0f, 0.0f, 0.0f};
      // an opacity group's layers are put together here, then go over the result at the group's opacity
      UiVecColor grouped{0.0f, 0.0f, 0.0f, 0.0f};
      std::uint32_t group = 0u;
      // the clip outline last met and its coverage here: layers naming it show only that much
      std::uint32_t clipId = 0u;
      float clipCov = 0.0f;
      float groupOpacity = 1.0f;
      for (std::size_t li = 0; li < layers.size(); ++li) {
        const UiVecLayer& layer = layers[li];
        const std::uint32_t layerGroup = layer.mGroup & 65535u;
        const std::uint32_t layerClip = layer.mGroup >> 16u;
        if (layerGroup != group) {
          if (group != 0u) {
            result = Over(result, {grouped.r, grouped.g, grouped.b, grouped.a * groupOpacity});
          }
          grouped = {0.0f, 0.0f, 0.0f, 0.0f};
          group = layerGroup;
          groupOpacity = layer.mGroupOpacity;
        }
        const std::uint32_t kind = layer.mKind;
        const bool clipLayer = kind >= 5u;
        if (clipLayer) {
          clipId = layerClip;
          clipCov = 0.0f;
        }
        const float* const bounds = layer.mBounds;
        if (x < bounds[0] - aa || y < bounds[1] - aa || x > bounds[2] + aa || y > bounds[3] + aa) {
          continue;
        }
        const bool stroke = kind >= 2u && kind <= 4u;
        const float halfWidth = layer.mHalfWidth * strokeScale;
        const float dist = distance(li, layer);
        float coverage = std::clamp(0.5f - dist / aa, 0.0f, 1.0f);
        if (layer.mBlur > 0.0f) {
          // a Gaussian edge, widened by the pixel's own footprint; a stroke's band is 2 half widths across
          const float spread = std::sqrt(layer.mBlur * layer.mBlur + aa * aa * 0.0833f);
          coverage = stroke ? Phi(-dist / spread) - Phi((-2.0f * halfWidth - dist) / spread) : Phi(-dist / spread);
        }
        if (clipLayer) {
          clipCov = coverage;
          continue;
        }
        if (layerClip != 0u) {
          coverage *= layerClip == clipId ? clipCov : 0.0f;
        }
        const UiVecPaint& paint = pack.Paints()[layer.mPaint];
        UiVecColor color = Argb(paint.mColor0);
        switch (static_cast<UiVecPaintKind>(paint.mKind)) {
        case UiVecPaintKind::Linear: {
          const float dx = paint.mTo[0] - paint.mFrom[0];
          const float dy = paint.mTo[1] - paint.mFrom[1];
          const float along = (x - paint.mFrom[0]) * dx + (y - paint.mFrom[1]) * dy;
          const float t = std::clamp(along / std::max(dx * dx + dy * dy, 1e-12f), 0.0f, 1.0f);
          // stops 4-7 are in the Stops paint right after (UiVecPack::Load checks it is there)
          const UiVecPaint* const more = paint.mStopCount > 4u ? &pack.Paints()[layer.mPaint + 1u] : nullptr;
          float before = static_cast<float>(paint.mOffsets & 255u) / 255.0f;
          for (std::uint32_t si = 1u; si < paint.mStopCount && si < kUiVecMaxStops; ++si) {
            const UiVecPaint& record = si < 4u || more == nullptr ? paint : *more;
            const std::uint32_t slot = si & 3u;
            const std::uint32_t colors[4] = {record.mColor0, record.mColor1, record.mColor2, record.mColor3};
            const float at = static_cast<float>((record.mOffsets >> (slot * 8u)) & 255u) / 255.0f;
            if (t > before) {
              const UiVecColor next = Argb(colors[slot]);
              if (t >= at) {
                color = next;
              } else {
                const float f = (t - before) / std::max(at - before, 1e-6f);
                color = {
                  color.r + (next.r - color.r) * f,
                  color.g + (next.g - color.g) * f,
                  color.b + (next.b - color.b) * f,
                  color.a + (next.a - color.a) * f
                };
              }
            }
            before = at;
          }
          break;
        }
        case UiVecPaintKind::Stripes: {
          // horizontal stripes: the share of the pixel's height they cover
          const float lo = y - 0.5f * aa - paint.mTo[0];
          const float covered =
            Stripes(lo + aa, paint.mFrom[0], paint.mFrom[1]) - Stripes(lo, paint.mFrom[0], paint.mFrom[1]);
          color.a *= std::clamp(covered / std::max(aa, 1e-6f), 0.0f, 1.0f);
          break;
        }
        case UiVecPaintKind::Current:
          color = {current.r, current.g, current.b, color.a}; // the draw's alpha is the caller's
          break;
        default:
          break;
        }
        color.a *= paint.mOpacity * coverage;
        if (group != 0u) {
          grouped = Over(grouped, color);
        } else {
          result = Over(result, color);
        }
      }
      if (group != 0u) {
        result = Over(result, {grouped.r, grouped.g, grouped.b, grouped.a * groupOpacity});
      }
      return result;
    }

    bool IsEndMarker(
      const UiVecSegment& segment
    )
    {
      const std::uint16_t* q = segment.mPoints;
      return q[0] == q[2] && q[2] == q[4] && q[1] == q[3] && q[3] == q[5];
    }

    /**
     * One drawn segment of a layer in picture units, with its control points' box and, for a flat or square-ended
     * stroke, the outward direction of each end a marker opens.
     */
    struct Segment
    {
      float p[6] = {};
      float hull[4] = {}; // the control points' box, which holds the curve
      float box[4] = {};  // the hull grown by the layer's reach
      bool openStart = false;
      bool openEnd = false;
      float startOut[2] = {};
      float endOut[2] = {};
    };

    struct LayerWork
    {
      std::vector<Segment> segments;
      bool stroke = false;
      bool fill = false; // a fill or a clip outline: inside by its winding
      bool evenOdd = false;
      bool square = false;
      float halfWidth = 0.0f;
      float reach = 0.0f;                             // how far from a segment its distance can still change a pixel
      std::vector<std::vector<std::uint32_t>> nearby; // per tile of the current row of tiles: segments within reach
      std::vector<std::pair<float, int>> crossings;   // the current pixel row's ray crossings, x and direction
      int total = 0;
      std::size_t passed = 0;
      int passedSum = 0;
    };

    LayerWork WorkOf(
      const UiVecPack& pack,
      const UiVecPicture& picture,
      const UiVecLayer& layer,
      const float aa
    )
    {
      LayerWork work;
      const auto kind = static_cast<UiVecLayerKind>(layer.mKind);
      work.stroke =
        kind == UiVecLayerKind::Stroke || kind == UiVecLayerKind::StrokeButt || kind == UiVecLayerKind::StrokeSquare;
      work.fill = !work.stroke;
      work.evenOdd = kind == UiVecLayerKind::FillEvenOdd || kind == UiVecLayerKind::ClipEvenOdd;
      work.square = kind == UiVecLayerKind::StrokeSquare;
      work.halfWidth = layer.mHalfWidth;
      const bool capped = work.stroke && kind != UiVecLayerKind::Stroke;
      const float spread = layer.mBlur > 0.0f ? std::sqrt(layer.mBlur * layer.mBlur + aa * aa * 0.0833f) : 0.0f;
      // past 4 deviations a blurred edge moves coverage by under 1e-4 (0.01 of a colour level)
      work.reach = (work.stroke ? work.halfWidth : 0.0f) + 0.5f * aa + 4.0f * spread;
      // a square end reaches half the width past its end point and across: its corner is further, by up to sqrt 2
      const float grow = capped ? work.reach * 1.5f : work.reach;
      const std::span<const UiVecSegment> raw = pack.Segments().subspan(layer.mFirstSegment, layer.mSegmentCount);
      for (std::size_t i = 0; i < raw.size(); ++i) {
        if (capped && IsEndMarker(raw[i])) {
          continue;
        }
        Segment s;
        for (int k = 0; k < 6; ++k) {
          s.p[k] = UiVecDecode(raw[i], picture.mViewBox, k / 2, k % 2);
        }
        if (capped) {
          const std::uint16_t* q = raw[i].mPoints;
          const bool middleAtStart = q[2] == q[0] && q[3] == q[1];
          const bool middleAtEnd = q[2] == q[4] && q[3] == q[5];
          if (i > 0 && IsEndMarker(raw[i - 1]) && raw[i - 1].mPoints[0] == q[0] && raw[i - 1].mPoints[1] == q[1]) {
            s.openStart = true;
            s.startOut[0] = s.p[0] - (middleAtStart ? s.p[4] : s.p[2]);
            s.startOut[1] = s.p[1] - (middleAtStart ? s.p[5] : s.p[3]);
          }
          if (
            i + 1 < raw.size() && IsEndMarker(raw[i + 1]) && raw[i + 1].mPoints[0] == q[4] &&
            raw[i + 1].mPoints[1] == q[5]
          ) {
            s.openEnd = true;
            s.endOut[0] = s.p[4] - (middleAtEnd ? s.p[0] : s.p[2]);
            s.endOut[1] = s.p[5] - (middleAtEnd ? s.p[1] : s.p[3]);
          }
        }
        s.hull[0] = std::min({s.p[0], s.p[2], s.p[4]});
        s.hull[1] = std::min({s.p[1], s.p[3], s.p[5]});
        s.hull[2] = std::max({s.p[0], s.p[2], s.p[4]});
        s.hull[3] = std::max({s.p[1], s.p[3], s.p[5]});
        s.box[0] = s.hull[0] - grow;
        s.box[1] = s.hull[1] - grow;
        s.box[2] = s.hull[2] + grow;
        s.box[3] = s.hull[3] + grow;
        work.segments.push_back(s);
      }
      return work;
    }

    float StrokeDistance(
      const Segment& s,
      const float x,
      const float y,
      const float halfWidth,
      const bool square
    )
    {
      float sd = UiVecQuadDistance(s.p, x, y) - halfWidth;
      if (s.openStart) {
        sd = UiVecCapEnd(sd, x, y, s.p[0], s.p[1], s.startOut[0], s.startOut[1], halfWidth, square);
      }
      if (s.openEnd) {
        sd = UiVecCapEnd(sd, x, y, s.p[4], s.p[5], s.endOut[0], s.endOut[1], halfWidth, square);
      }
      return sd;
    }

    /**
     * How far x, y is from the segment's hull: no point of the curve is nearer.
     */
    float HullDistance(
      const Segment& s,
      const float x,
      const float y
    )
    {
      const float dx = std::max({s.hull[0] - x, 0.0f, x - s.hull[2]});
      const float dy = std::max({s.hull[1] - y, 0.0f, y - s.hull[3]});
      return std::sqrt(dx * dx + dy * dy);
    }

    std::uint8_t Byte(
      const float v
    )
    {
      return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
  } // namespace

  UiVecColor UiVecShadePixel(
    const UiVecPack& pack,
    const UiVecPicture& picture,
    const float x,
    const float y,
    const float aa,
    const UiVecColor current,
    const float strokeScale
  )
  {
    return Shade(pack, picture, x, y, aa, current, strokeScale, [&](std::size_t, const UiVecLayer& layer) {
      return UiVecLayerDistance(pack, picture, layer, x, y, strokeScale);
    });
  }

  void UiVecRasterize(
    const UiVecPack& pack,
    const UiVecPicture& picture,
    const int width,
    const int height,
    const float x0,
    const float y0,
    const float unit,
    const std::span<std::uint8_t> rgba,
    const UiVecColor current
  )
  {
    if (width <= 0 || height <= 0 || rgba.size() < static_cast<std::size_t>(width) * height * 4u) {
      return;
    }
    const std::span<const UiVecLayer> layers = pack.Layers().subspan(picture.mFirstLayer, picture.mLayerCount);
    std::vector<LayerWork> work;
    work.reserve(layers.size());
    for (const UiVecLayer& layer : layers) {
      work.push_back(WorkOf(pack, picture, layer, unit));
    }
    const int columns = (width + kTile - 1) / kTile;
    // pixel i's centre is x0 + (i + 0.5) * unit: the first and last pixel index whose centre lies in [lo, hi]
    const auto firstPixel = [unit](const float lo, const float origin) {
      return static_cast<int>(std::ceil((lo - origin) / unit - 0.5f));
    };
    const auto lastPixel = [unit](const float hi, const float origin) {
      return static_cast<int>(std::floor((hi - origin) / unit - 0.5f));
    };
    for (int tileRow = 0; tileRow * kTile < height; ++tileRow) {
      const int rowLo = tileRow * kTile;
      const int rowHi = std::min(height, rowLo + kTile) - 1;
      for (LayerWork& w : work) {
        w.nearby.assign(static_cast<std::size_t>(columns), {});
        for (std::uint32_t si = 0; si < w.segments.size(); ++si) {
          const float* box = w.segments[si].box;
          if (lastPixel(box[3], y0) < rowLo || firstPixel(box[1], y0) > rowHi) {
            continue;
          }
          const int from = std::max(firstPixel(box[0], x0), 0);
          const int to = std::min(lastPixel(box[2], x0), width - 1);
          for (int column = from / kTile; from <= to && column <= to / kTile; ++column) {
            w.nearby[static_cast<std::size_t>(column)].push_back(si);
          }
        }
      }
      for (int j = rowLo; j <= rowHi; ++j) {
        const float y = y0 + (static_cast<float>(j) + 0.5f) * unit;
        // the winding ray runs a hair below the point, as the shader's
        const float rayY = y + picture.mViewBox[3] * 1e-5f;
        for (std::size_t li = 0; li < work.size(); ++li) {
          LayerWork& w = work[li];
          w.crossings.clear();
          w.total = 0;
          w.passed = 0;
          w.passedSum = 0;
          if (!w.fill || y < layers[li].mBounds[1] - unit || y > layers[li].mBounds[3] + unit) {
            continue;
          }
          for (const Segment& s : w.segments) {
            float xs[2];
            int dirs[2];
            const int count = UiVecQuadCrossings(s.p, rayY, xs, dirs);
            for (int k = 0; k < count; ++k) {
              w.crossings.emplace_back(xs[k], dirs[k]);
              w.total += dirs[k];
            }
          }
          std::sort(w.crossings.begin(), w.crossings.end());
        }
        std::uint8_t* out = rgba.data() + static_cast<std::size_t>(j) * width * 4u;
        for (int i = 0; i < width; ++i, out += 4) {
          const float x = x0 + (static_cast<float>(i) + 0.5f) * unit;
          const std::size_t tile = static_cast<std::size_t>(i / kTile);
          const UiVecColor c = Shade(pack, picture, x, y, unit, current, 1.0f, [&](std::size_t li, const UiVecLayer&) {
            LayerWork& w = work[li];
            float nearest = kFar;
            // a segment whose hull is further than the nearest edge found can't be nearer (a square end reaches
            // up to sqrt 2 times further along its corner)
            if (w.stroke) {
              const float hullScale = w.square ? 0.7f : 1.0f;
              for (const std::uint32_t si : w.nearby[tile]) {
                const Segment& segment = w.segments[si];
                if (HullDistance(segment, x, y) * hullScale - w.halfWidth < nearest) {
                  nearest = std::min(nearest, StrokeDistance(segment, x, y, w.halfWidth, w.square));
                }
              }
              return nearest;
            }
            for (const std::uint32_t si : w.nearby[tile]) {
              const Segment& segment = w.segments[si];
              if (HullDistance(segment, x, y) < nearest) {
                nearest = std::min(nearest, UiVecQuadDistance(segment.p, x, y));
              }
            }
            // a crossing counts while it lies right of the point; x only grows along the row
            while (w.passed < w.crossings.size() && w.crossings[w.passed].first <= x) {
              w.passedSum += w.crossings[w.passed].second;
              ++w.passed;
            }
            const int winding = w.total - w.passedSum;
            const bool inside = w.evenOdd ? (winding & 1) != 0 : winding != 0;
            return inside ? -nearest : nearest;
          });
          out[0] = Byte(c.r);
          out[1] = Byte(c.g);
          out[2] = Byte(c.b);
          out[3] = Byte(c.a);
        }
      }
    }
  }
} // namespace moho
