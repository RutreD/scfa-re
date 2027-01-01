// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for a bolt of lightning (Lightning.h): `BoltVS`/`PS` draw one strike as ribbons turned to the camera, one quad
// per stretch of its path (LightningModel.h `Point`). Neighbouring quads share their edge, so the added light has no
// bright beads at the corners. A thin channel with a hot core, a broad soft glow along it, and round glows where it
// leaves the cloud and where it hits; all added to the frame and tested against the scene's depth. What comes close to
// the camera fades out, so a bolt never covers the screen of a player who looks from high up.

namespace moho
{
  inline constexpr char kLightningShaderSource[] = R"hlsl(
cbuffer LightningConstants : register(b0)
{
    row_major float4x4 ViewProjection; // world to clip
    float4 View;   // half the view's size in pixels, the projection's vertical scale, how far it shows (0..1)
    float4 Eye;    // camera position, then how far down the path has come (0..1)
    float4 Bolt;   // the strike's first point in the buffer, its points, its brightness (0..1), highest colour value
};

struct BoltPoint
{
    float3 position;
    float halfWidth;
    float bright;
    float reach;
    float kind; // 0 channel, 1 glow along it, 2 round glow
    float last; // 1: the run ends here
};
StructuredBuffer<BoltPoint> Points : register(t0);

struct BoltOut
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;               // across (and for a round glow, up): -1 to 1
    nointerpolation float kind : TEXCOORD1;
    float bright : TEXCOORD2;
};

BoltOut Nothing()
{
    BoltOut o;
    o.position = float4(2.0, 2.0, 2.0, 1.0); // outside the clip volume
    o.uv = 0.0;
    o.kind = 0.0;
    o.bright = 0.0;
    return o;
}

// A place on the screen in pixels; w is kept away from 0 for places behind the camera, which are culled.
float2 OnScreen(float4 clip)
{
    return clip.xy / max(clip.w, 0.05) * View.xy;
}

// The way across the ribbon at a corner between two stretches: halfway between theirs, no longer than a kink allows.
float2 Across(float2 before, float2 at, float2 after)
{
    const float2 a = at - before;
    const float2 b = after - at;
    const float la = length(a);
    const float lb = length(b);
    const float2 da = la > 1.0e-3 ? a / la : (lb > 1.0e-3 ? b / lb : float2(0.0, 1.0));
    const float2 db = lb > 1.0e-3 ? b / lb : da;
    const float2 sum = da + db;
    const float len = length(sum);
    const float2 along = len > 1.0e-3 ? sum / len : da;
    const float stretch = 1.0 / max(dot(along, da), 0.7);
    return float2(-along.y, along.x) * stretch;
}

BoltOut BoltVS(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    static const float2 corners[6] = {
        float2(-1.0, 0.0), float2(1.0, 0.0), float2(-1.0, 1.0),
        float2(-1.0, 1.0), float2(1.0, 0.0), float2(1.0, 1.0),
    };
    const uint first = (uint)Bolt.x;
    const uint count = (uint)Bolt.y;
    const uint i = min(instanceId, count - 1u);
    const float2 corner = corners[vertexId % 6];
    const BoltPoint here = Points[first + i];
    const bool single = here.kind > 1.5;
    if (!single && here.last > 0.5) {
        return Nothing();
    }
    if (here.reach > Eye.w) {
        return Nothing(); // the path has not come this far
    }

    BoltOut o;
    o.kind = here.kind;
    if (single) {
        const float4 clip = mul(float4(here.position, 1.0), ViewProjection);
        const float away = length(here.position - Eye.xyz);
        const float close = saturate((away - here.halfWidth) / (2.0 * here.halfWidth + 20.0));
        if (clip.w <= 0.05 || close <= 0.0) {
            return Nothing();
        }
        const float2 square = float2(corner.x, corner.y * 2.0 - 1.0);
        const float size = here.halfWidth * View.y * View.z; // pixels times the distance
        o.position = float4(clip.xy + square * size / View.xy, clip.zw);
        o.uv = square;
        o.bright = here.bright * close;
        return o;
    }

    const uint next = min(i + 1u, count - 1u);
    const uint at = corner.y > 0.5 ? next : i;
    const BoltPoint p = Points[first + at];
    // The neighbours of this corner, where the run has them.
    const uint before = at > 0u ? at - 1u : 0u;
    const uint after = min(at + 1u, count - 1u);
    const BoltPoint pb = Points[first + before];
    const BoltPoint pa = Points[first + after];
    const float4 clip = mul(float4(p.position, 1.0), ViewProjection);
    const float4 clipB = mul(float4(pb.position, 1.0), ViewProjection);
    const float4 clipA = mul(float4(pa.position, 1.0), ViewProjection);
    const float4 other = mul(float4(Points[first + (corner.y > 0.5 ? i : next)].position, 1.0), ViewProjection);
    if (min(clip.w, other.w) <= 0.05) {
        return Nothing();
    }
    const float2 s = OnScreen(clip);
    const float2 sb = (at > 0u && pb.last < 0.5 && clipB.w > 0.05) ? OnScreen(clipB) : s;
    const float2 sa = (p.last < 0.5 && clipA.w > 0.05) ? OnScreen(clipA) : s;
    const float2 across = Across(sb, s, sa);

    // The channel is drawn three times as wide as it is, for the glow close round it; never under a pixel and a half,
    // and fainter where it would be thinner than that. It stays a thin line also where it passes near the camera.
    const bool channel = p.kind < 0.5;
    const float scale = View.y * View.z / clip.w;
    const float pixels = p.halfWidth * (channel ? min(scale, View.y / 40.0) : scale);
    const float least = 0.75;
    const float wide = channel ? max(pixels, least) * 3.0 : pixels;
    const float thin = channel ? saturate(pixels / least * 0.6 + 0.4) : 1.0;
    const float2 screen = s + across * corner.x * wide;
    const float close = saturate((length(p.position - Eye.xyz) - 25.0) / 70.0);
    o.position = float4(screen / View.xy * clip.w, clip.zw);
    o.uv = float2(corner.x, 0.0);
    o.bright = p.bright * thin * close;
    return o;
}

float4 BoltPS(BoltOut i) : SV_Target
{
    const float strength = i.bright * Bolt.z * View.w;
    const float3 kGlow = float3(0.42, 0.52, 1.0);
    const float3 kHot = float3(0.93, 0.95, 1.0);
    float3 light;
    if (i.kind < 0.5) {
        const float d = abs(i.uv.x) * 3.0; // 1 at the channel's own edge
        const float hot = saturate(1.0 - d / 1.7);
        const float edge = saturate(1.0 - d / 3.0);
        const float3 core = lerp(kGlow, kHot, saturate(strength * 1.6)); // what glows faintly is blue, not grey
        light = core * hot * hot * 3.6 + kGlow * edge * edge * 0.7;
    } else {
        const float d2 = dot(i.uv, i.uv);
        const float soft = saturate(1.0 - d2);
        light = kGlow * soft * soft * 0.42;
    }
    light = min(light * strength, Bolt.w);
    if (max(light.r, light.b) <= 0.002) {
        discard;
    }
    return float4(light, 1.0);
}
)hlsl";
} // namespace moho
