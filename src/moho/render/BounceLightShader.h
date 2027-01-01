// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation (`ren_RayBounce`, BounceLight.h): one bounce of diffuse light. `BounceCS` runs
// at half resolution: it rebuilds each point and its normal from the depth (as ren_Ao does), traces a few
// cosine-weighted rays over the half-sphere above it into the ray-traced scene, and where one meets the ground or a
// unit that is on the screen and not hidden there, takes the colour drawn there (the frame so far, lit, or its copy)
// as the light that surface sends back, weighted by how close it is. `BounceCompositeVS`/`PS` blur the
// half-resolution terms over 4x4 samples, weighted by distance, and brighten the colour by them
// (GpuBlend::Brighten: colour * (1 + light)).
//
// With `SCFA_RAY_POINTS` defined, and RayPointsShader.h's helpers in front, the same entries trace on a coarser grid
// (`ren_RayPoints`): one point every RayGrid.x pixels, each with the surface it lies on, and a composite that takes
// only the points of a pixel's own surface. With `SCFA_LIGHT_LAYER` too, and LightLayerShader.h's helpers, `BounceCS`
// adds its light to the points of the light layer (`ren_LightLayer`), which draws them.
//
// `SCFA_RAY_ROOFS` (`ren_RayRoofs`, RayRoofsShader.h's helpers in front) traces only the rays that can meet something.
// The picture is the same.
//
// The frame is read at t4, the scene depth at t6 (Vulkan binding 10), the ray scene at t0 space1 (Vulkan
// set 2, binding 0), as ren_RayAo's pass does.

namespace moho
{
  inline constexpr char kBounceLightShaderSource[] = R"hlsl(
cbuffer BounceConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: world = p.xyz / p.w + Eye.xyz (EyeRelative.h)
    row_major float4x4 ViewProjection;
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 BufferSize; // samples across and down, then their reciprocals
    float4 Eye;        // camera position, then the fade-out distance
    float4 Params;     // ray length, strength, rays per point, lift per unit of camera distance
    float4 Params2;    // how far under the traced ground a drawn point can lie (RayTracedShadows.h [7].y), the water's
                       // surface height (-1e9: no water), unused, unused
#if defined(SCFA_RAY_POINTS) || defined(SCFA_RAY_ROOFS)
    float4 RayGrid;    // the coarser grid (RayPoints.h): pixels between two points, a point's place in its block of
                       // pixels (x, y), world units between two points at camera distance 1
#endif
#if defined(SCFA_LIGHT_LAYER) || defined(SCFA_RAY_ROOFS)
    float4 Lamps;      // how the lamps' light goes over the frame (LayerLampsOver)
    float4 LampsBright; // its falloff on bright pixels, and how much more light open ground has at noon
#endif
#ifdef SCFA_RAY_ROOFS
    float4 GroundRoofs; // RayRoofs.h's maps for rays of Params.x: the ground's place and size, then the meshes'
    float4 GroundRoofsSize;
    float4 MeshRoofs;
    float4 MeshRoofsSize;
#endif
#ifdef SCFA_RAY_ROOFS_CLOSER
    float4 GroundRoofsCloser; // the same with cells half as wide, for a second look
    float4 GroundRoofsCloserSize;
    float4 MeshRoofsCloser;
    float4 MeshRoofsCloserSize;
#endif
};

#ifdef SCFA_RAY_POINTS
// One element a point (its light and camera distance as four half floats, RaySurface, the surface's plane), then
// RayDepthsEach elements a point with the depths of its block's pixels.
RWStructuredBuffer<uint4> BounceTerms : register(u0);
StructuredBuffer<uint4> BounceInput : register(t0);
#else
RWStructuredBuffer<float4> BounceTerms : register(u0);
StructuredBuffer<float4> BounceInput : register(t0);
#endif
Texture2D<float4> Frame : register(t4);
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);
#ifdef __spirv__
[[vk::binding(0, 2)]]
#endif
RaytracingAccelerationStructure RayScene : register(t0, space1);

float3 WorldPosition(int2 pixel, float depth)
{
    const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 world = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
    return world.xyz / world.w + Eye.xyz;
}

float3 WorldPositionAt(int2 pixel)
{
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    pixel = clamp(pixel, low, high);
    return WorldPosition(pixel, SceneDepth.Load(int3(pixel, 0)));
}

float3 Tangent(float3 center, int2 pixel, int2 step)
{
    const float3 forward = WorldPositionAt(pixel + step) - center;
    const float3 backward = center - WorldPositionAt(pixel - step);
    const float ahead = dot(forward, forward);
    const float behind = dot(backward, backward);
    // At the view's edge one neighbour is clamped onto the pixel itself, a zero step: take the other one (a zero
    // tangent made the normal 0/0, NaN, on the view's left column and top row).
    if (behind <= 1.0e-12) {
        return forward;
    }
    if (ahead <= 1.0e-12) {
        return backward;
    }
    return ahead < behind ? forward : backward;
}

// The nearest opaque hit along `direction` (trees count as solid), or -1.
float Hit(float3 origin, float3 direction, float tMin, uint mask)
{
    if (tMin >= Params.x) {
        return -1.0;
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = tMin;
    ray.TMax = Params.x;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(RayScene, RAY_FLAG_NONE, mask, ray);
    query.Proceed();
    return (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? query.CommittedRayT() : -1.0;
}

// How far under the traced ground `p` lies, 0 when it doesn't (as ren_RayAo's TracedUnderGround).
float UnderGround(float3 p)
{
    RayDesc ray;
    ray.Origin = p;
    ray.Direction = float3(0, 1, 0);
    ray.TMin = 0;
    ray.TMax = 200;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(RayScene, RAY_FLAG_NONE, 1, ray);
    query.Proceed();
    return (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? query.CommittedRayT() : 0.0;
}

// Ray `i` of `count` around `normal`, cosine-weighted.
float3 BounceDirection(int i, int count, float3 tangent, float3 bitangent, float3 normal, float spin)
{
    const float u = (i + 0.5) / count;
    const float angle = i * 2.39996323 + spin;
    const float r = sqrt(u);
    return normalize(tangent * (r * cos(angle)) + bitangent * (r * sin(angle)) + normal * sqrt(max(1.0 - u, 0.0)));
}

// The light a hit point sends back: the frame's colour there when it is on the screen and not hidden behind
// something nearer the camera; none otherwise.
float3 Bounced(float3 hit)
{
    const float4 clip = mul(float4(hit, 1.0), ViewProjection);
    if (clip.w <= 0.0) {
        return 0.0;
    }
    const float3 ndc = clip.xyz / clip.w;
    if (any(abs(ndc.xy) > 1.0)) {
        return 0.0;
    }
    // Under the water's surface: the screen shows the water there, not this point (and the copy is taken before
    // the water draws, so it would hand back the seabed's colour).
    if (hit.y < Params2.y) {
        return 0.0;
    }
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    const int2 pixel = clamp(int2(ViewRect.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * ViewRect.zw), low, high);
    const float3 seen = WorldPosition(pixel, SceneDepth.Load(int3(pixel, 0)));
    const float3 toHit = hit - Eye.xyz;
    const float3 toSeen = seen - Eye.xyz;
    // Hidden when the screen shows something clearly nearer the camera at that pixel.
    if (dot(toSeen, toSeen) < dot(toHit, toHit) * 0.9 - 1.0) {
        return 0.0;
    }
#ifdef SCFA_LIGHT_LAYER
    // The ambient light and the lamps are not on the copy yet: those of the point whose block the pixel is in.
    const int2 cell = min((pixel - low) / (int)RayGrid.x, int2(BufferSize.xy) - 1);
    const uint2 stored = BounceTerms[cell.y * (int)BufferSize.x + cell.x].xw;
    const float3 lit = Frame.Load(int3(pixel, 0)).rgb * LayerAmbient(stored.x);
    return LayerLampsOver(lit, LayerLight(stored.y), Lamps, LampsBright);
#else
    return Frame.Load(int3(pixel, 0)).rgb;
#endif
}

#ifdef SCFA_RAY_POINTS
// How rough the depth around `center` is, 0 to 1, as ren_Ao's DepthRoughness: both axes bend at cut-out foliage alone.
float DepthRoughness(float3 center, int2 pixel)
{
    const float3 left = WorldPositionAt(pixel - int2(2, 0));
    const float3 right = WorldPositionAt(pixel + int2(2, 0));
    const float3 up = WorldPositionAt(pixel - int2(0, 2));
    const float3 down = WorldPositionAt(pixel + int2(0, 2));
    const float bendX = length((left + right) * 0.5 - center) / (length(right - left) + 1.0e-4);
    const float bendY = length((up + down) * 0.5 - center) / (length(down - up) + 1.0e-4);
    return saturate((min(bendX, bendY) - 0.15) / 0.25);
}

// The depths of the pixels in point `id`'s block, for the composite: each pixel is weighed by its own place.
void StoreDepths(uint2 id, uint index)
{
    const uint step = (uint)RayGrid.x;
    const uint each = RayDepthsEach(step);
    const uint first = (uint)BufferSize.x * (uint)BufferSize.y + index * each;
    const int2 corner = int2(ViewRect.xy) + int2(id * step);
    const int2 high = int2(ViewRect.xy) + int2(ViewRect.zw) - 1;
    for (uint slot = 0; slot < each; ++slot) {
        float4 depths = 0.0;
        [unroll]
        for (uint i = 0; i < 4; ++i) {
            const uint at = slot * 4 + i;
            depths[i] = SceneDepth.Load(int3(min(corner + int2(at % step, at / step), high), 0));
        }
        BounceTerms[first + slot] = asuint(depths);
    }
}
#endif

// A sample's light and its camera distance (1e9 for the sky). The coarser grid also keeps the surface at `center`,
// facing `normal`.
void StoreTerm(uint index, float3 light, float distance, float3 center, float3 normal, int2 pixel)
{
#ifdef SCFA_LIGHT_LAYER
    BounceTerms[index].z = LayerColor(light); // the rest of the point is there already
#elif defined(SCFA_RAY_POINTS)
    const uint surface = RaySurface(normal, DepthRoughness(center, pixel));
    const uint4 halves = f32tof16(float4(light, min(distance, 65000.0)));
    BounceTerms[index] = uint4(halves.x | (halves.y << 16), halves.z | (halves.w << 16), surface,
                               asuint(dot(RaySurfaceNormal(surface), center - Eye.xyz)));
#else
    BounceTerms[index] = float4(light, distance);
#endif
}

[numthreads(8, 8, 1)]
void BounceCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
    const uint index = id.y * (uint)BufferSize.x + id.x;
#ifdef SCFA_RAY_POINTS
    const int2 pixel = int2(ViewRect.xy) + RayPointPixel(int2(id.xy), RayGrid, int2(ViewRect.zw));
#ifndef SCFA_LIGHT_LAYER
    StoreDepths(id.xy, index);
#endif
#else
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy) * 2;
#endif
    const float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0 || depth >= 1.0) {
#ifdef SCFA_LIGHT_LAYER
        return; // the sky: the point holds no light
#elif defined(SCFA_RAY_POINTS)
        // The sky: a plane no pixel lies on, at the farthest distance the half float holds.
        BounceTerms[index] = uint4(0, f32tof16(65000.0) << 16, RaySurface(float3(0.0, 1.0, 0.0), 0.0), asuint(1.0e9));
#else
        BounceTerms[index] = float4(0.0, 0.0, 0.0, 1.0e9);
#endif
        return;
    }
    const float3 center = WorldPosition(pixel, depth);
    const float distance = length(center - Eye.xyz);
    if (distance > Eye.w) {
#ifdef SCFA_RAY_POINTS
        // Out of reach: no light, whichever way the surface faces.
        StoreTerm(index, 0.0, distance, center, float3(0.0, 1.0, 0.0), pixel);
#else
        BounceTerms[index] = float4(0.0, 0.0, 0.0, distance);
#endif
        return;
    }
#ifdef SCFA_LIGHT_LAYER
    const float3 normal = LayerNormal(BounceTerms[index].x);
#else
    const float3 across = cross(Tangent(center, pixel, int2(2, 0)), Tangent(center, pixel, int2(0, 2)));
    float3 normal = (dot(across, across) > 1.0e-20) ? normalize(across) : float3(0.0, 1.0, 0.0);
    if (dot(normal, Eye.xyz - center) < 0.0) {
        normal = -normal;
    }
#endif
    const float3 helper = (abs(normal.y) < 0.9) ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(helper, normal));
    const float3 bitangent = cross(normal, tangent);
#ifdef SCFA_RAY_POINTS
    const float spin = RayPointSpin(id.xy, RayGrid);
#else
    const float spin = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715)))) * 6.2831853;
#endif
    const float lift = 0.05 + Params.w * distance;
    const int count = clamp((int)Params.z, 1, 16);
    float3 light = 0.0;
#ifdef SCFA_RAY_ROOFS
    // The rays that can meet a mesh, and the ground, one bit each. They are asked from where the point is before it
    // moves up onto the traced ground: from higher up they meet no more.
    uint toMeshes = 0u;
    uint toGround = 0u;
    for (int ray = 0; ray < count; ++ray) {
        const float3 way = BounceDirection(ray, count, tangent, bitangent, normal, spin);
        const float past = Params2.x / max(way.y, 0.2) + 0.05;
        if (!RAY_MISSES_ROOFS(center + normal * lift, way, 0.01, Params.x, Mesh)) {
            toMeshes |= 1u << ray;
        }
        if (past < Params.x) {
            if (!RAY_MISSES_ROOFS(center + normal * lift, way, past, Params.x, Ground)) {
                toGround |= 1u << ray;
            }
        }
    }
    float3 origin = 0.0;
    if ((toMeshes | toGround) != 0u) {
        origin = center + float3(0, UnderGround(center), 0) + normal * lift;
    }
    for (uint left = toMeshes | toGround; left != 0u; left &= left - 1u) {
        const int i = (int)firstbitlow(left);
        const bool meetsMeshes = ((toMeshes >> i) & 1u) != 0u;
        const bool meetsGround = ((toGround >> i) & 1u) != 0u;
#else
    const float3 origin = center + float3(0, UnderGround(center), 0) + normal * lift;
    for (int i = 0; i < count; ++i) {
        const bool meetsMeshes = true;
        const bool meetsGround = true;
#endif
        const float3 direction = BounceDirection(i, count, tangent, bitangent, normal, spin);
        // Meshes from the surface; the traced ground only past the depth a drawn point can lie under it.
        float t = -1.0;
        if (meetsMeshes) {
            t = Hit(origin, direction, 0.01, 2);
        }
        if (t < 0.0 && meetsGround) {
            t = Hit(origin, direction, Params2.x / max(direction.y, 0.2) + 0.05, 1);
        }
        if (t >= 0.0) {
            light += Bounced(origin + direction * t) * (1.0 - t / Params.x);
        }
    }
    const float fade = saturate((Eye.w - distance) / (0.2 * Eye.w));
    StoreTerm(index, light / count * Params.y * fade, distance, center, normal, pixel);
}

float4 BounceCompositeVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

#ifdef SCFA_RAY_POINTS
// The points around the pixel, those on its own surface alone where there are any (RayPointWeight).
float4 BounceCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const int2 view = int2(ViewRect.zw);
    const int2 local = clamp(int2(position.xy) - int2(ViewRect.xy), int2(0, 0), view - 1);
    const uint2 slot = RayDepthSlot(uint2(local), (uint)RayGrid.x, uint2(size));
    const float depth = asfloat(BounceInput[slot.x][slot.y]);
    if (depth <= 0.0 || depth >= 1.0) {
        return float4(0.0, 0.0, 0.0, 1.0); // the sky
    }
    const float3 seen = WorldPosition(int2(ViewRect.xy) + local, depth) - Eye.xyz;
    const float reference = length(seen);
    const int2 base = int2(floor((float2(local) - RayGrid.yz) / RayGrid.x));
    float3 total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(base + int2(x, y), int2(0, 0), size - 1);
            const uint4 term = BounceInput[cell.y * size.x + cell.x];
            const float4 stored = f16tof32(uint4(term.x, term.x >> 16, term.y, term.y >> 16));
            const float2 d = float2(local - RayPointPixel(cell, RayGrid, view)) / RayGrid.x;
            const float w = exp(-0.5 * dot(d, d)) *
                RayPointWeight(term.z, asfloat(term.w), stored.w, seen, min(reference, 65000.0), RayGrid.w);
            total += stored.rgb * w;
            weight += w;
        }
    }
    // Brighten blending: colour * light + colour.
    return float4(total / weight, 1.0);
}
#else
float4 BounceCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const float2 local = floor(position.xy) - ViewRect.xy;
    const float2 at = local * 0.5;
    const int2 nearest = clamp(int2(at), int2(0, 0), size - 1);
    const float reference = BounceInput[nearest.y * size.x + nearest.x].w;
    float3 total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(int2(floor(at)) + int2(x, y), int2(0, 0), size - 1);
            const float4 term = BounceInput[cell.y * size.x + cell.x];
            const float2 d = at - float2(cell);
            const float near = saturate(1.0 - abs(term.w - reference) / (min(reference, 1.0e6) * 0.03 + 0.05));
            const float w = exp(-0.5 * dot(d, d)) * near + 1.0e-4;
            total += term.rgb * w;
            weight += w;
        }
    }
    // Brighten blending: colour * light + colour.
    return float4(total / weight, 1.0);
}
#endif
)hlsl";
} // namespace moho
