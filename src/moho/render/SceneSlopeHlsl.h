// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the world point and the slope that the scene's depth shows at a pixel, as HLSL
// text. The including source declares ViewRect, Eye and InverseViewProjection (without the camera's position) in its
// constants and, before this text, `float SceneDepthAt(int2 pixel)`, the depth at a pixel of the target.
#define SCFA_SCENE_SLOPE_HLSL                                                                                          \
  R"hlsl(
// Where the pixel's surface lies. Precise, as is all that a slope is worked out from: the last bit decides whether an
// upright face looks up or down, and the passes that need its slope must agree on it, however the driver rounds the
// rest.
float3 ScenePosition(int2 pixel, float depth)
{
    precise const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    precise const float2 at = float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
    precise const float4 world = at.x * InverseViewProjection[0] + at.y * InverseViewProjection[1] +
        depth * InverseViewProjection[2] + InverseViewProjection[3];
    precise const float3 p = world.xyz / world.w + Eye.xyz;
    return p;
}

// The slope the depth shows at a pixel, from the nearer of each pair of neighbours, turned to look up. At the view's
// border the only neighbour counts: the missing one would give no slope at all.
float3 DepthNormal(int2 pixel, float depth, float3 p, int2 low, int2 last)
{
    const int2 left = int2(max(pixel.x - 1, low.x), pixel.y);
    const int2 right = int2(min(pixel.x + 1, last.x), pixel.y);
    const int2 up = int2(pixel.x, max(pixel.y - 1, low.y));
    const int2 down = int2(pixel.x, min(pixel.y + 1, last.y));
    const float dl = SceneDepthAt(left);
    const float dr = SceneDepthAt(right);
    const float du = SceneDepthAt(up);
    const float dd = SceneDepthAt(down);
    const bool toRight = pixel.x < last.x && (pixel.x <= low.x || abs(dr - depth) < abs(dl - depth));
    const bool toDown = pixel.y < last.y && (pixel.y <= low.y || abs(dd - depth) < abs(du - depth));
    const float3 px = toRight ? ScenePosition(right, dr) - p : p - ScenePosition(left, dl);
    const float3 py = toDown ? ScenePosition(down, dd) - p : p - ScenePosition(up, du);
    precise const float3 n = normalize(cross(py, px));
    return n.y < 0.0 ? -n : n;
}
)hlsl"
