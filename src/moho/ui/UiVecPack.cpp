// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiVecPack.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace moho
{
  namespace
  {
    template <typename T>
    std::span<const T> Table(
      const std::vector<std::uint8_t>& bytes,
      std::uint64_t offset,
      std::uint32_t count
    )
    {
      return {reinterpret_cast<const T*>(bytes.data() + offset), count};
    }

    float Dot(
      float ax,
      float ay,
      float bx,
      float by
    )
    {
      return ax * bx + ay * by;
    }
  } // namespace

  bool UiVecPack::Load(
    std::vector<std::uint8_t> bytes,
    std::string& why
  )
  {
    *this = UiVecPack{};
    if (bytes.size() < sizeof(UiVecHeader)) {
      why = "shorter than its header";
      return false;
    }
    UiVecHeader header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.mMagic != kUiVecMagic || header.mVersion != kUiVecVersion) {
      why = "not a vector picture pack of version " + std::to_string(kUiVecVersion);
      return false;
    }
    // every table, in order, must fit the bytes; 64-bit sums so huge counts can't wrap
    const std::uint64_t pictures = sizeof(UiVecHeader);
    const std::uint64_t layers = pictures + std::uint64_t{header.mPictureCount} * sizeof(UiVecPicture);
    const std::uint64_t paints = layers + std::uint64_t{header.mLayerCount} * sizeof(UiVecLayer);
    const std::uint64_t segments = paints + std::uint64_t{header.mPaintCount} * sizeof(UiVecPaint);
    const std::uint64_t names = segments + std::uint64_t{header.mSegmentCount} * sizeof(UiVecSegment);
    const std::uint64_t end = names + header.mNameBytes;
    if (end > bytes.size()) {
      why = "its tables run past its end";
      return false;
    }
    if (header.mNameBytes == 0u || bytes[static_cast<std::size_t>(end - 1u)] != 0u) {
      // the names end in a NUL (padding is NULs too), so a name read up to its NUL stays inside
      if (header.mPictureCount != 0u) {
        why = "its names don't end in a NUL";
        return false;
      }
    }
    mBytes = std::move(bytes);
    mPictures = Table<UiVecPicture>(mBytes, pictures, header.mPictureCount);
    mLayers = Table<UiVecLayer>(mBytes, layers, header.mLayerCount);
    mPaints = Table<UiVecPaint>(mBytes, paints, header.mPaintCount);
    mSegments = Table<UiVecSegment>(mBytes, segments, header.mSegmentCount);
    mNames = {reinterpret_cast<const char*>(mBytes.data() + names), header.mNameBytes};

    for (const UiVecPicture& picture : mPictures) {
      if (
        picture.mNameOffset >= mNames.size() ||
        std::uint64_t{picture.mFirstLayer} + picture.mLayerCount > mLayers.size() || !(picture.mViewBox[2] > 0.0f) ||
        !(picture.mViewBox[3] > 0.0f) || !std::isfinite(picture.mViewBox[0]) || !std::isfinite(picture.mViewBox[1])
      ) {
        why = "a picture's name, layers or view box is out of range";
        *this = UiVecPack{};
        return false;
      }
    }
    for (const UiVecLayer& layer : mLayers) {
      if (
        std::uint64_t{layer.mFirstSegment} + layer.mSegmentCount > mSegments.size() || layer.mPaint >= mPaints.size() ||
        layer.mKind > static_cast<std::uint32_t>(UiVecLayerKind::ClipEvenOdd) || !(layer.mHalfWidth >= 0.0f) ||
        !(layer.mBlur >= 0.0f && layer.mBlur < 1e6f) || !(layer.mGroupOpacity >= 0.0f && layer.mGroupOpacity <= 1.0f)
      ) {
        why = "a layer's segments, paint, kind or width is out of range";
        *this = UiVecPack{};
        return false;
      }
    }
    constexpr auto kLinear = static_cast<std::uint32_t>(UiVecPaintKind::Linear);
    constexpr auto kStops = static_cast<std::uint32_t>(UiVecPaintKind::Stops);
    for (std::size_t i = 0; i < mPaints.size(); ++i) {
      const UiVecPaint& paint = mPaints[i];
      const bool badStripes = paint.mKind == static_cast<std::uint32_t>(UiVecPaintKind::Stripes) &&
        !(paint.mFrom[0] > 0.0f && paint.mFrom[0] < 1e30f && paint.mFrom[1] >= 0.0f);
      // a gradient of over 4 stops is followed by its Stops paint, and a Stops paint only follows one
      const std::uint32_t maxStops = paint.mKind == kLinear ? kUiVecMaxStops : 4u;
      const bool needsMore = paint.mKind == kLinear && paint.mStopCount > 4u;
      const bool badMore = needsMore && (i + 1 >= mPaints.size() || mPaints[i + 1].mKind != kStops);
      const bool badStops =
        paint.mKind == kStops && (i == 0 || mPaints[i - 1].mKind != kLinear || mPaints[i - 1].mStopCount <= 4u);
      if (
        paint.mStopCount < 2u || paint.mStopCount > maxStops || paint.mKind > kStops || badStripes || badMore ||
        badStops
      ) {
        why = "a paint's kind, gradient stop count or stripes are out of range";
        *this = UiVecPack{};
        return false;
      }
    }
    for (const UiVecLayer& layer : mLayers) {
      if (mPaints[layer.mPaint].mKind == kStops) {
        why = "a layer names a gradient's second stop record as its paint";
        *this = UiVecPack{};
        return false;
      }
    }
    return true;
  }

  std::string_view UiVecPack::NameOf(
    const UiVecPicture& picture
  ) const
  {
    const std::string_view rest = mNames.substr(picture.mNameOffset);
    return rest.substr(0, rest.find('\0'));
  }

  const UiVecPicture* UiVecPack::Find(
    const std::string_view name
  ) const
  {
    const std::uint32_t hash = UiVecNameHash(name.data(), name.size());
    for (const UiVecPicture& picture : mPictures) {
      if (picture.mNameHash == hash && NameOf(picture) == name) {
        return &picture;
      }
    }
    return nullptr;
  }

  float UiVecQuadDistance(
    const float p[6],
    const float x,
    const float y
  )
  {
    // the nearest point of B(t) = (1-t)^2 A + 2t(1-t) B + t^2 C: a cubic in t, solved in closed form
    const float ax = p[2] - p[0], ay = p[3] - p[1];
    const float bx = p[0] - 2.0f * p[2] + p[4], by = p[1] - 2.0f * p[3] + p[5];
    const float cx = ax * 2.0f, cy = ay * 2.0f;
    const float dx = p[0] - x, dy = p[1] - y;
    const float bb = Dot(bx, by, bx, by);
    auto at = [&](float t) {
      t = std::clamp(t, 0.0f, 1.0f);
      const float qx = dx + (cx + bx * t) * t;
      const float qy = dy + (cy + by * t) * t;
      return std::sqrt(Dot(qx, qy, qx, qy));
    };
    const float lx = p[4] - p[0], ly = p[5] - p[1];
    const float ll = Dot(lx, ly, lx, ly);
    // straight, or bent by under 1 % of its length (a stored line's rounded middle): the cubic below is ill-conditioned
    // there, so the chord, at most 0.25 % of the length off the curve
    if (bb <= 1e-4f * ll || bb < 1e-12f) {
      const float t = ll > 0.0f ? Dot(x - p[0], y - p[1], lx, ly) / ll : 0.0f;
      const float tc = std::clamp(t, 0.0f, 1.0f);
      const float qx = p[0] + lx * tc - x, qy = p[1] + ly * tc - y;
      return std::sqrt(Dot(qx, qy, qx, qy));
    }
    const float kk = 1.0f / bb;
    const float kx = kk * Dot(ax, ay, bx, by);
    const float ky = kk * (2.0f * Dot(ax, ay, ax, ay) + Dot(dx, dy, bx, by)) / 3.0f;
    const float kz = kk * Dot(dx, dy, ax, ay);
    const float pp = ky - kx * kx;
    const float q = kx * (2.0f * kx * kx - 3.0f * ky) + kz;
    const float h = q * q + 4.0f * pp * pp * pp;
    if (h >= 0.0f) {
      const float hs = std::sqrt(h);
      const float ux = (hs - q) / 2.0f, uy = (-hs - q) / 2.0f;
      const float t = std::cbrt(ux) + std::cbrt(uy) - kx;
      return at(t);
    }
    const float z = std::sqrt(-pp);
    const float v = std::acos(std::clamp(q / (pp * z * 2.0f), -1.0f, 1.0f)) / 3.0f;
    const float m = std::cos(v), n = std::sin(v) * 1.732050808f;
    return std::min(at((m + m) * z - kx), at((-n - m) * z - kx));
  }

  int UiVecQuadWinding(
    const float p[6],
    const float x,
    const float y
  )
  {
    float xs[2];
    int directions[2];
    const int count = UiVecQuadCrossings(p, y, xs, directions);
    int winding = 0;
    for (int i = 0; i < count; ++i) {
      winding += xs[i] > x ? directions[i] : 0;
    }
    return winding;
  }

  int UiVecQuadCrossings(
    const float p[6],
    const float y,
    float xs[2],
    int directions[2]
  )
  {
    // y(t) = y: a t^2 + b t + c = 0; a root in [0, 1) right of x counts +1 going down, -1 going up
    const float a = p[1] - 2.0f * p[3] + p[5];
    const float b = 2.0f * (p[3] - p[1]);
    const float c = p[1] - y;
    float roots[2];
    int count = 0;
    if (std::fabs(a) < 1e-9f) {
      if (std::fabs(b) > 1e-12f) {
        roots[count++] = -c / b;
      }
    } else {
      const float disc = b * b - 4.0f * a * c;
      if (disc >= 0.0f) {
        // the stable form: no difference of two near-equal numbers when a is tiny (a stored line's rounded middle)
        const float q = -0.5f * (b + (b < 0.0f ? -std::sqrt(disc) : std::sqrt(disc)));
        if (q != 0.0f) {
          roots[count++] = q / a;
          roots[count++] = c / q;
        } else {
          roots[count++] = 0.0f;
        }
      }
    }
    int crossings = 0;
    for (int i = 0; i < count; ++i) {
      float t = roots[i];
      const float slope0 = 2.0f * a * t + b;
      if (slope0 != 0.0f) {
        t -= ((a * t + b) * t + c) / slope0; // one Newton step
      }
      if (t < 0.0f || t >= 1.0f) {
        continue;
      }
      const float u = 1.0f - t;
      const float rx = u * u * p[0] + 2.0f * u * t * p[2] + t * t * p[4];
      const float slope = 2.0f * a * t + b; // dy/dt
      if (slope != 0.0f) {
        xs[crossings] = rx;
        directions[crossings] = slope > 0.0f ? 1 : -1;
        ++crossings;
      }
    }
    return crossings;
  }

  namespace
  {
    bool IsEndMarker(
      const UiVecSegment& segment
    )
    {
      const std::uint16_t* q = segment.mPoints;
      return q[0] == q[2] && q[2] == q[4] && q[1] == q[3] && q[3] == q[5];
    }

    bool MarksPoint(
      const UiVecSegment& marker,
      const UiVecSegment& segment,
      const int point
    )
    {
      return IsEndMarker(marker) && marker.mPoints[0] == segment.mPoints[point * 2] &&
        marker.mPoints[1] == segment.mPoints[point * 2 + 1];
    }

  } // namespace

  float UiVecCapEnd(
    const float distance,
    const float x,
    const float y,
    const float ex,
    const float ey,
    float ox,
    float oy,
    const float halfWidth,
    const bool square
  )
  {
    const float length = std::sqrt(Dot(ox, oy, ox, oy));
    if (!(length > 0.0f)) {
      return distance;
    }
    ox /= length;
    oy /= length;
    const float u = Dot(x - ex, y - ey, ox, oy);
    const float flat = std::max(distance, u);
    if (!square) {
      return flat;
    }
    const float across = std::fabs(ox * (y - ey) - oy * (x - ex));
    return std::min(flat, std::max(std::max(u - halfWidth, -u), across - halfWidth));
  }

  float UiVecLayerDistance(
    const UiVecPack& pack,
    const UiVecPicture& picture,
    const UiVecLayer& layer,
    const float x,
    const float y,
    const float strokeScale
  )
  {
    const auto kind = static_cast<UiVecLayerKind>(layer.mKind);
    const bool stroke =
      kind == UiVecLayerKind::Stroke || kind == UiVecLayerKind::StrokeButt || kind == UiVecLayerKind::StrokeSquare;
    const float halfWidth = layer.mHalfWidth * strokeScale;
    float nearest = std::numeric_limits<float>::max();
    int winding = 0;
    // the winding ray runs a hair below the point, so it never passes exactly through a vertex (counted twice or not
    // at all); the shader does the same
    const float rayY = y + picture.mViewBox[3] * 1e-5f;
    const std::span<const UiVecSegment> segments = pack.Segments().subspan(layer.mFirstSegment, layer.mSegmentCount);
    for (std::size_t i = 0; i < segments.size(); ++i) {
      const UiVecSegment& segment = segments[i];
      if (stroke && kind != UiVecLayerKind::Stroke && IsEndMarker(segment)) {
        continue;
      }
      float p[6];
      for (int k = 0; k < 6; ++k) {
        p[k] = UiVecDecode(segment, picture.mViewBox, k / 2, k % 2);
      }
      const float d = UiVecQuadDistance(p, x, y);
      if (!stroke) {
        nearest = std::min(nearest, d);
        winding += UiVecQuadWinding(p, x, rayY);
        continue;
      }
      float sd = d - halfWidth;
      if (kind != UiVecLayerKind::Stroke) {
        const bool square = kind == UiVecLayerKind::StrokeSquare;
        const bool middleAtStart = segment.mPoints[2] == segment.mPoints[0] && segment.mPoints[3] == segment.mPoints[1];
        const bool middleAtEnd = segment.mPoints[2] == segment.mPoints[4] && segment.mPoints[3] == segment.mPoints[5];
        if (i > 0 && MarksPoint(segments[i - 1], segment, 0)) {
          const float ox = p[0] - (middleAtStart ? p[4] : p[2]);
          const float oy = p[1] - (middleAtStart ? p[5] : p[3]);
          sd = UiVecCapEnd(sd, x, y, p[0], p[1], ox, oy, halfWidth, square);
        }
        if (i + 1 < segments.size() && MarksPoint(segments[i + 1], segment, 2)) {
          const float ox = p[4] - (middleAtEnd ? p[0] : p[2]);
          const float oy = p[5] - (middleAtEnd ? p[1] : p[3]);
          sd = UiVecCapEnd(sd, x, y, p[4], p[5], ox, oy, halfWidth, square);
        }
      }
      nearest = std::min(nearest, sd);
    }
    switch (kind) {
    case UiVecLayerKind::Stroke:
    case UiVecLayerKind::StrokeButt:
    case UiVecLayerKind::StrokeSquare:
      return nearest;
    case UiVecLayerKind::FillEvenOdd:
    case UiVecLayerKind::ClipEvenOdd:
      return (winding & 1) != 0 ? -nearest : nearest;
    case UiVecLayerKind::FillNonZero:
    default:
      return winding != 0 ? -nearest : nearest;
    }
  }

  namespace
  {
    /**
     * the render thread's: loaded and read there
     */
    std::shared_ptr<const UiVecPack> sVecPack;
    std::uint32_t sVecPackGeneration = 0u;
  } // namespace

  std::shared_ptr<const UiVecPack> UI_GetVecPack()
  {
    return sVecPack;
  }

  std::uint32_t UI_VecPackGeneration()
  {
    return sVecPackGeneration;
  }

  void UI_SetVecPack(
    std::shared_ptr<const UiVecPack> pack
  )
  {
    sVecPack = std::move(pack);
    ++sVecPackGeneration;
  }

  /**
   * The pack as a StructuredBuffer<uint> (UiVecPacks, t2), read field by field; the same arithmetic as above.
   */
  const char kUiVecHlsl[] = R"hlsl(
StructuredBuffer<uint> UiVecPacks : register(t2);

float UiVecQuadDistanceHlsl(float2 p0, float2 p1, float2 p2, float2 pos)
{
    float2 a = p1 - p0;
    float2 b = p0 - 2.0 * p1 + p2;
    float2 c = a * 2.0;
    float2 d = p0 - pos;
    float bb = dot(b, b);
    float2 l = p2 - p0;
    if (bb <= 1e-4 * dot(l, l) || bb < 1e-12)
    {
        float t = saturate(dot(pos - p0, l) / max(dot(l, l), 1e-12));
        return length(p0 + l * t - pos);
    }
    float kk = 1.0 / bb;
    float kx = kk * dot(a, b);
    float ky = kk * (2.0 * dot(a, a) + dot(d, b)) / 3.0;
    float kz = kk * dot(d, a);
    float p = ky - kx * kx;
    float q = kx * (2.0 * kx * kx - 3.0 * ky) + kz;
    float h = q * q + 4.0 * p * p * p;
    if (h >= 0.0)
    {
        float hs = sqrt(h);
        float2 x = (float2(hs, -hs) - q) / 2.0;
        float2 uv = sign(x) * pow(abs(x), 1.0 / 3.0);
        float t = saturate(uv.x + uv.y - kx);
        float2 r = d + (c + b * t) * t;
        return length(r);
    }
    float z = sqrt(-p);
    float v = acos(clamp(q / (p * z * 2.0), -1.0, 1.0)) / 3.0;
    float m = cos(v);
    float n = sin(v) * 1.732050808;
    float t0 = saturate((m + m) * z - kx);
    float t1 = saturate((-n - m) * z - kx);
    float2 r0 = d + (c + b * t0) * t0;
    float2 r1 = d + (c + b * t1) * t1;
    return sqrt(min(dot(r0, r0), dot(r1, r1)));
}

int UiVecQuadWindingHlsl(float2 p0, float2 p1, float2 p2, float2 pos)
{
    float a = p0.y - 2.0 * p1.y + p2.y;
    float b = 2.0 * (p1.y - p0.y);
    float c = p0.y - pos.y;
    float roots[2] = { -1.0, -1.0 };
    // only real roots are refined: a Newton step from an unused slot can land on a real root (a line's, always)
    int count = 0;
    if (abs(a) < 1e-9)
    {
        if (abs(b) > 1e-12) { roots[0] = -c / b; count = 1; }
    }
    else
    {
        float disc = b * b - 4.0 * a * c;
        if (disc >= 0.0)
        {
            float q = -0.5 * (b + (b < 0.0 ? -sqrt(disc) : sqrt(disc)));
            roots[0] = q != 0.0 ? q / a : 0.0;
            roots[1] = q != 0.0 ? c / q : -1.0;
            count = q != 0.0 ? 2 : 1;
        }
    }
    int winding = 0;
    [unroll] for (int i = 0; i < 2; ++i)
    {
        if (i >= count) { continue; }
        float t = roots[i];
        float slope0 = 2.0 * a * t + b;
        t -= slope0 != 0.0 ? ((a * t + b) * t + c) / slope0 : 0.0;
        if (t >= 0.0 && t < 1.0)
        {
            float u = 1.0 - t;
            float rx = u * u * p0.x + 2.0 * u * t * p1.x + t * t * p2.x;
            float slope = 2.0 * a * t + b;
            if (rx > pos.x && slope != 0.0) { winding += slope > 0.0 ? 1 : -1; }
        }
    }
    return winding;
}

float2 UiVecPoint(uint packed, float4 viewBox)
{
    float2 q = float2(packed & 65535u, packed >> 16) / 65535.0;
    return viewBox.xy - viewBox.zw * 0.5 + q * viewBox.zw * 2.0;
}

float4 UiVecArgb(uint c)
{
    return float4((c >> 16) & 255u, (c >> 8) & 255u, c & 255u, c >> 24) / 255.0;
}

// `src` over `dst`, both straight alpha.
float4 UiVecOver(float4 dst, float4 src)
{
    float outA = src.a + dst.a * (1.0 - src.a);
    float3 rgb = outA > 0.0 ? (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA : dst.rgb;
    return float4(rgb, outA);
}

// How much of [0, t] the stripes cover: `height` at the start of every `period`.
float UiVecStripes(float t, float period, float height)
{
    float k = floor(t / period);
    return k * height + min(t - k * period, height);
}

// The normal distribution's integral up to x (an erf approximation good to about 1e-3).
float UiVecPhi(float x)
{
    float z = x * 0.70710678;
    float z2 = z * z;
    float e = sqrt(1.0 - exp(-z2 * (1.2732395 + 0.147 * z2) / (1.0 + 0.147 * z2)));
    return 0.5 + 0.5 * (z < 0.0 ? -e : e);
}

// A stroke's `sd` (round ends) cut at its open end `e`, whose outward direction is `o`: flat there (kind 3), or
// squared half the width past it (kind 4).
float UiVecCapEnd(float sd, float2 pos, float2 e, float2 o, float halfWidth, uint kind)
{
    float len = length(o);
    if (!(len > 0.0)) { return sd; }
    o /= len;
    float2 r = pos - e;
    float u = dot(r, o);
    float flat = max(sd, u);
    float across = abs(o.x * r.y - o.y * r.x);
    return kind == 3u ? flat : min(flat, max(max(u - halfWidth, -u), across - halfWidth));
}

// Straight-alpha RGBA of `picture` at `pos` (picture units), `aa` picture units per pixel; `current` is the draw's
// colour, whose RGB a currentColor paint takes (its alpha the caller applies); strokes are `strokeScale` times as wide.
float4 UiVecShade(uint picture, float2 pos, float aa, float4 current, float strokeScale)
{
    // the high bit names a picture of the second pack, the Lua-made pictures', which starts at the word the first
    // pack's header keeps spare
    uint base = (picture & 0x80000000u) != 0u ? UiVecPacks[7] : 0u;
    picture &= 0x7fffffffu;
    uint pictures = base + 8u;
    uint layers = pictures + UiVecPacks[base + 2u] * 8u;
    uint paints = layers + UiVecPacks[base + 3u] * 12u;
    uint segments = paints + UiVecPacks[base + 4u] * 12u;
    uint at = pictures + picture * 8u;
    float4 viewBox = float4(asfloat(UiVecPacks[at + 2u]), asfloat(UiVecPacks[at + 3u]), asfloat(UiVecPacks[at + 4u]),
                            asfloat(UiVecPacks[at + 5u]));
    uint firstLayer = UiVecPacks[at + 6u];
    uint layerCount = UiVecPacks[at + 7u];
    float rayY = pos.y + viewBox.w * 1e-5;
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    // an opacity group's layers are put together here, then go over the result at the group's opacity
    float4 grouped = float4(0.0, 0.0, 0.0, 0.0);
    uint group = 0u;
    // the clip outline last met and its coverage here: layers naming it show only that much
    uint clipId = 0u;
    float clipCov = 0.0;
    float groupOpacity = 1.0;
    for (uint li = 0u; li < layerCount; ++li)
    {
        uint l = layers + (firstLayer + li) * 12u;
        uint layerWord = UiVecPacks[l + 6u];
        uint layerGroup = layerWord & 65535u;
        uint layerClip = layerWord >> 16;
        if (layerGroup != group)
        {
            if (group != 0u)
            {
                result = UiVecOver(result, float4(grouped.rgb, grouped.a * groupOpacity));
            }
            grouped = float4(0.0, 0.0, 0.0, 0.0);
            group = layerGroup;
            groupOpacity = asfloat(UiVecPacks[l + 7u]);
        }
        uint kind = UiVecPacks[l + 2u];
        bool clipLayer = kind >= 5u;
        if (clipLayer)
        {
            clipId = layerClip;
            clipCov = 0.0;
        }
        float4 bounds = float4(asfloat(UiVecPacks[l + 8u]), asfloat(UiVecPacks[l + 9u]), asfloat(UiVecPacks[l + 10u]),
                               asfloat(UiVecPacks[l + 11u]));
        if (pos.x < bounds.x - aa || pos.y < bounds.y - aa || pos.x > bounds.z + aa || pos.y > bounds.w + aa)
        {
            continue;
        }
        uint first = UiVecPacks[l + 0u];
        uint count = UiVecPacks[l + 1u];
        bool stroke = kind >= 2u && kind <= 4u;
        bool capped = kind == 3u || kind == 4u;
        float halfWidth = asfloat(UiVecPacks[l + 4u]) * strokeScale;
        // a fill's distance to its outline; a stroke's signed distance to its edge
        float nearest = 1e30;
        int winding = 0;
        for (uint si = 0u; si < count; ++si)
        {
            uint s = segments + (first + si) * 3u;
            uint w0 = UiVecPacks[s + 0u];
            uint w1 = UiVecPacks[s + 1u];
            uint w2 = UiVecPacks[s + 2u];
            // a flat or square end's marker draws nothing
            if (capped && w0 == w1 && w1 == w2) { continue; }
            float2 p0 = UiVecPoint(w0, viewBox);
            float2 p1 = UiVecPoint(w1, viewBox);
            float2 p2 = UiVecPoint(w2, viewBox);
            float d = UiVecQuadDistanceHlsl(p0, p1, p2, pos);
            if (!stroke)
            {
                nearest = min(nearest, d);
                winding += UiVecQuadWindingHlsl(p0, p1, p2, float2(pos.x, rayY));
                continue;
            }
            float sd = d - halfWidth;
            if (capped)
            {
                if (si > 0u && UiVecPacks[s - 3u] == w0 && UiVecPacks[s - 2u] == w0 && UiVecPacks[s - 1u] == w0)
                {
                    sd = UiVecCapEnd(sd, pos, p0, p0 - (w1 != w0 ? p1 : p2), halfWidth, kind);
                }
                if (si + 1u < count && UiVecPacks[s + 3u] == w2 && UiVecPacks[s + 4u] == w2 && UiVecPacks[s + 5u] == w2)
                {
                    sd = UiVecCapEnd(sd, pos, p2, p2 - (w1 != w2 ? p1 : p0), halfWidth, kind);
                }
            }
            nearest = min(nearest, sd);
        }
        bool evenOdd = kind == 1u || kind == 6u;
        float dist = stroke ? nearest : ((evenOdd ? (winding & 1) != 0 : winding != 0) ? -nearest : nearest);
        float coverage = saturate(0.5 - dist / aa);
        float blur = asfloat(UiVecPacks[l + 5u]);
        if (blur > 0.0)
        {
            // a Gaussian edge (SVG filter: blur), widened by the pixel's own footprint; a stroke's band is 2 half
            // widths across, its far edge that much further in
            float spread = sqrt(blur * blur + aa * aa * 0.0833);
            coverage = stroke ? UiVecPhi(-dist / spread) - UiVecPhi((-2.0 * halfWidth - dist) / spread)
                              : UiVecPhi(-dist / spread);
        }
        if (clipLayer)
        {
            clipCov = coverage;
            continue;
        }
        if (layerClip != 0u)
        {
            coverage *= layerClip == clipId ? clipCov : 0.0;
        }
        uint pa = paints + UiVecPacks[l + 3u] * 12u;
        uint paintKind = UiVecPacks[pa + 0u];
        float4 paint = UiVecArgb(UiVecPacks[pa + 1u]);
        if (paintKind == 1u)
        {
            float2 from = float2(asfloat(UiVecPacks[pa + 4u]), asfloat(UiVecPacks[pa + 5u]));
            float2 to = float2(asfloat(UiVecPacks[pa + 6u]), asfloat(UiVecPacks[pa + 7u]));
            float2 dir = to - from;
            float t = saturate(dot(pos - from, dir) / max(dot(dir, dir), 1e-12));
            // stops 0-3: colours in words 1, 2, 8, 9, offsets a byte each in word 11; stops 4-7 the same in the
            // Stops paint right after
            uint stopCount = UiVecPacks[pa + 10u];
            float before = float(UiVecPacks[pa + 11u] & 255u) / 255.0;
            paint = UiVecArgb(UiVecPacks[pa + 1u]);
            for (uint si = 1u; si < stopCount; ++si)
            {
                uint rec = si < 4u ? pa : pa + 12u;
                uint slot = si & 3u;
                float at = float((UiVecPacks[rec + 11u] >> (slot * 8u)) & 255u) / 255.0;
                if (t > before)
                {
                    float4 next = UiVecArgb(UiVecPacks[rec + (slot < 2u ? 1u + slot : 6u + slot)]);
                    paint = t >= at ? next : lerp(paint, next, (t - before) / max(at - before, 1e-6));
                }
                before = at;
            }
        }
        else if (paintKind == 3u)
        {
            // horizontal stripes: the share of the pixel's height they cover
            float period = asfloat(UiVecPacks[pa + 4u]);
            float height = asfloat(UiVecPacks[pa + 5u]);
            float lo = pos.y - 0.5 * aa - asfloat(UiVecPacks[pa + 6u]);
            float covered = UiVecStripes(lo + aa, period, height) - UiVecStripes(lo, period, height);
            paint.a *= saturate(covered / max(aa, 1e-6));
        }
        else if (paintKind == 2u)
        {
            paint = float4(current.rgb, paint.a); // the draw's alpha is the caller's, once for every paint
        }
        paint.a *= asfloat(UiVecPacks[pa + 3u]) * coverage;
        // this layer over what the earlier ones drew
        if (group != 0u)
        {
            grouped = UiVecOver(grouped, paint);
        }
        else
        {
            result = UiVecOver(result, paint);
        }
    }
    if (group != 0u)
    {
        result = UiVecOver(result, float4(grouped.rgb, grouped.a * groupOpacity));
    }
    return result;
}
)hlsl";
} // namespace moho
