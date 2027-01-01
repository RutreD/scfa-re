// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_HiddenUnits`, HiddenUnits.h): the constants and the HLSL of the pass that
// outlines units standing behind the ground.
//
// The pass reads the depth of the nearest unit on each pixel (the mesh effect's depth technique writes clip-space z
// as colour; 0 is no unit) and draws one triangle over the view, with the depth test set to "farther than what is
// there". The pixel shader gives each pixel the unit's own depth, moved towards the eye by a margin, so the test
// passes only where the unit lies behind the ground by more than that margin. A part of a unit that is under the
// ground at its own place (a foundation on a slope, sunk tracks) is not behind a hill: the pixel's place in the world
// is compared with the map's height there (GroundHeights) and left out. A pixel that passes is a line where one of
// its eight neighbours has no unit or a unit much farther away, a softer line one pixel further in, and the fill
// everywhere else.

#include <algorithm>
#include <cmath>
#include <string_view>

namespace moho
{
  /**
   * The constant block of `HiddenPS`.
   */
  struct HiddenUnitsConstants
  {
    float depth[4];  // clip z = view z * [0] + [1], clip w = view z * [2] + [3]
    float margin[4]; // nearer by [0] + distance * [1]; a line where a neighbour is farther by [2] + distance * [3]
    float look[4];   // the line's reach in pixels, the fill's alpha, the line's alpha, 0
    float view[4];   // the view's first and last pixel: left, top, right, bottom
    float fill[4];
    float line[4];  // rgb, and in [3] how much of the line the second pixel in keeps
    float field[4]; // the height copy's samples across and down, world units between them (0 across: no ground test)
    float eye[4];   // the camera's place in the world
    float inverseViewProjection[16]; // clip to the world round the camera, row-major (EyeRelative.h)
  };
  static_assert(sizeof(HiddenUnitsConstants) == 192, "HiddenUnitsConstants matches the shader's cbuffer");

  /**
   * The level `ren_HiddenUnits` starts with: the shape and its outline.
   */
  inline constexpr int kHiddenUnitsDefaultLevel = 2;

  /**
   * How the pass looks at one level of `ren_HiddenUnits` (1 outline, 2 silhouette).
   */
  struct HiddenUnitsLook
  {
    float fillAlpha;
    float lineAlpha;
  };

  [[nodiscard]] constexpr HiddenUnitsLook HiddenUnitsLookFor(
    const int level
  ) noexcept
  {
    return level >= 2 ? HiddenUnitsLook{0.6f, 0.9f} : HiddenUnitsLook{0.0f, 0.9f};
  }

  /**
   * The line's reach in pixels for a view `height` pixels high: one pixel up to 1080 lines, then with the height.
   */
  [[nodiscard]] inline int HiddenUnitsLineReach(
    const int height
  ) noexcept
  {
    return std::max(1, static_cast<int>(std::lround(static_cast<float>(height) / 1080.0f)));
  }

  /**
   * The constants for a view at (`x`, `y`), `width` by `height`, whose projection gives clip z = view z * `zScale` +
   * `zOffset` and clip w = view z * `wScale` + `wOffset`. `bias` is how far behind the ground, in world units, a unit
   * must be to count as hidden.
   */
  [[nodiscard]] inline HiddenUnitsConstants MakeHiddenUnitsConstants(
    const float zScale,
    const float zOffset,
    const float wScale,
    const float wOffset,
    const int level,
    const float bias,
    const int x,
    const int y,
    const int width,
    const int height
  ) noexcept
  {
    // The half-float target keeps 11 bits of a depth, so the margin grows with the distance.
    constexpr float kMarginPerDistance = 0.004f;
    // A neighbour this much farther away is another unit, or another part of the same one, behind this pixel.
    constexpr float kEdgeGap = 0.6f;
    constexpr float kEdgeGapPerDistance = 0.012f;

    const HiddenUnitsLook look = HiddenUnitsLookFor(level);
    HiddenUnitsConstants constants{};
    constants.depth[0] = zScale;
    constants.depth[1] = zOffset;
    constants.depth[2] = wScale;
    constants.depth[3] = wOffset;
    constants.margin[0] = std::max(bias, 0.0f);
    constants.margin[1] = kMarginPerDistance;
    constants.margin[2] = kEdgeGap;
    constants.margin[3] = kEdgeGapPerDistance;
    constants.look[0] = static_cast<float>(HiddenUnitsLineReach(height));
    constants.look[1] = look.fillAlpha;
    constants.look[2] = look.lineAlpha;
    constants.view[0] = static_cast<float>(x);
    constants.view[1] = static_cast<float>(y);
    constants.view[2] = static_cast<float>(x + width - 1);
    constants.view[3] = static_cast<float>(y + height - 1);
    // the fill is a flat dark grey over the ground; the line a light grey that reads on dark and on bright ground
    constants.fill[0] = 0.13f;
    constants.fill[1] = 0.12f;
    constants.fill[2] = 0.13f;
    constants.line[0] = 0.74f;
    constants.line[1] = 0.69f;
    constants.line[2] = 0.70f;
    constants.line[3] = 0.4f;
    return constants;
  }

  /**
   * Turns the ground test on: `inverseViewProjection` (16 floats, row-major) takes clip space to the world round the
   * camera at `eye`, and the height copy has `across` by `down` samples, `stride` world units apart.
   */
  inline void SetHiddenUnitsGround(
    HiddenUnitsConstants& constants,
    const float* const inverseViewProjection,
    const float* const eye,
    const int across,
    const int down,
    const int stride
  ) noexcept
  {
    constants.field[0] = static_cast<float>(across);
    constants.field[1] = static_cast<float>(down);
    constants.field[2] = static_cast<float>(std::max(stride, 1));
    std::copy_n(eye, 3, constants.eye);
    std::copy_n(inverseViewProjection, 16, constants.inverseViewProjection);
  }

  /**
   * Whether a material draws a unit: the mesh effect names the technique of a material's strategic-view drawing in
   * its `cartographicTechnique` annotation, and units (finished or being built) have these two.
   */
  [[nodiscard]] constexpr bool IsUnitCartographicTechnique(
    const std::string_view technique
  ) noexcept
  {
    return technique == "CartographicUnit" || technique == "CartographicBuild";
  }

  inline constexpr char kHiddenUnitsShaderSource[] = R"hlsl(
cbuffer HiddenUnitsConstants : register(b0)
{
    float4 Depth;      // clip z = view z * x + y, clip w = view z * z + w
    float4 Margin;     // nearer by x + distance * y; a line where a neighbour is farther by z + distance * w
    float4 Look;       // the line's reach in pixels, the fill's alpha, the line's alpha
    float4 View;       // the view's first and last pixel: left, top, right, bottom
    float4 FillColour;
    float4 LineColour; // rgb; a: how much of the line the second pixel in keeps
    float4 Field;      // the height copy's samples across and down, world units between them; x 0: no ground test
    float4 Eye;        // the camera's place in the world
    row_major float4x4 InverseViewProjection; // clip to the world round the camera
};

StructuredBuffer<uint> TerrainHeights : register(t1); // two 16-bit samples per element, row by row (GroundHeights)
Texture2D<float4> UnitDepth : register(t4);

float4 HiddenVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// The clip-space z of the nearest unit on a pixel of the view; 0 where there is none.
float UnitAt(int2 pixel)
{
    return UnitDepth.Load(int3(clamp(pixel, int2(View.xy), int2(View.zw)), 0)).r;
}

float ViewZ(float clipZ)
{
    return (clipZ - Depth.y) / Depth.x;
}

float FieldHeight(int2 cell)
{
    cell = clamp(cell, int2(0, 0), int2(Field.xy) - 1);
    const uint index = (uint)cell.y * (uint)Field.x + (uint)cell.x;
    const uint pair = TerrainHeights[index >> 1];
    return (float)(((index & 1) != 0) ? (pair >> 16) : (pair & 0xFFFF)) * 0.0078125;
}

float FieldHeightAt(float2 world)
{
    const float2 xz = world / Field.z;
    const float2 base = floor(xz);
    const float2 f = xz - base;
    const int2 c = int2(base);
    return lerp(lerp(FieldHeight(c), FieldHeight(c + int2(1, 0)), f.x),
                lerp(FieldHeight(c + int2(0, 1)), FieldHeight(c + int2(1, 1)), f.x), f.y);
}

// Whether the unit's surface on this pixel lies under the ground of its own place.
bool Buried(float2 position, float clipZ, float viewZ, float range)
{
    bool buried = false;
    if (Field.x >= 1.0) {
        const float2 size = View.zw - View.xy + 1.0;
        const float2 ndc = (position - View.xy) / size * float2(2.0, -2.0) + float2(-1.0, 1.0);
        const float clipW = viewZ * Depth.z + Depth.w;
        const float4 world = mul(float4(ndc * clipW, clipZ, clipW), InverseViewProjection);
        const float3 at = world.xyz / world.w + Eye.xyz;
        // Clearly under it only: a tank is half a unit high, and the depth is a half float whose step grows with
        // the distance, so a unit standing on the ground keeps its feet.
        buried = at.y < FieldHeightAt(at.xz) - (0.05 + range * 0.001);
    }
    return buried;
}

struct Painted
{
    float4 colour : SV_Target;
    float depth : SV_Depth;
};

Painted HiddenPS(float4 position : SV_Position)
{
    const int2 pixel = int2(position.xy);
    const float unit = UnitAt(pixel);
    if (unit <= 0.0) {
        discard;
    }
    const float unitZ = ViewZ(unit);
    const float range = abs(unitZ);
    const float nearer = range - (Margin.x + range * Margin.y);
    if (nearer <= 0.0 || Buried(position.xy, unit, unitZ, range)) {
        discard;
    }
    const float testZ = unitZ < 0.0 ? -nearer : nearer;

    static const int2 kAround[8] = {
        int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1), int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1)
    };
    const float gap = Margin.z + range * Margin.w;
    const int reach = (int)Look.x;
    // 1 on the rim, LineColour.a one pixel further in, 0 inside
    float rim = 0.0;
    for (int ring = 2; ring >= 1; --ring) {
        for (int i = 0; i < 8; ++i) {
            const float other = UnitAt(pixel + kAround[i] * reach * ring);
            if (other <= 0.0 || abs(ViewZ(other)) - range > gap) {
                rim = ring == 1 ? 1.0 : LineColour.a;
            }
        }
    }

    Painted painted;
    // without a fill the softer pixel is the line's own colour, fainter
    painted.colour.rgb = lerp(FillColour.rgb, LineColour.rgb, Look.y > 0.0 ? rim : 1.0);
    painted.colour.a = lerp(Look.y, Look.z, rim);
    painted.depth = saturate((testZ * Depth.x + Depth.y) / (testZ * Depth.z + Depth.w));
    if (painted.colour.a <= 0.0) {
        discard;
    }
    return painted;
}
)hlsl";
} // namespace moho
