// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_Ao` (AmbientOcclusionRenderer), with contact shadows and terrain shadows
// from the heightfield (`TerrainShadowCS` bakes them once per map): screen-space ambient occlusion
// from the depth of terrain and opaque meshes. Each sample counts by how steeply
// it rises above the surface (the cosine to the normal) less an allowance.
// `AoCS` runs at half resolution and writes one {occlusion, distance} pair per
// sample into a buffer, then the distances of the sample's 2x2 pixels; `AoCompositeVS`/`AoCompositePS` draw one
// triangle over the view that blurs those pairs, weighting neighbours by how close their distance is to the
// pixel's own, and multiplies the result into the colour (alpha holds the glow
// amount and the water mask, so the program doesn't write it).
//
// With GTAO as the occlusion kernel (AmbientOcclusion.h) `KernelOff` skips the screen-space samples: the pass then adds
// only the contact and terrain shadows (and the traced occlusion, while the frame has a ray-traced scene, in place of
// both kernels).
//
// With `SCFA_RAY_POINTS` defined, and RayPointsShader.h's helpers in front, the same entries trace on a coarser grid
// (`ren_RayPoints`): the traced occlusion alone, one point every RayGrid.x pixels, each with the surface it lies on,
// and a composite that takes only the points of a pixel's own surface. With `SCFA_LIGHT_LAYER` too, and
// LightLayerShader.h's helpers, `AoCS` writes the points of the light layer (`ren_LightLayer`), which draws them.
//
// Two more, each the same picture for less work: `SCFA_RAY_ROOFS` (`ren_RayRoofs`, RayRoofsShader.h's helpers in
// front) traces only the rays that can meet something, `SCFA_AO_READ_ONCE` (`ren_AoReadOnce`) reads the depths around a
// point once for its normal and its roughness.
//
// `SCFA_AO_QUADS` (`ren_AoQuads`) adds `AoCompositeInQuadsPS`, the composite with a quarter of the reads a pixel;
// QuadShare.h's helpers go in front of it.
//
// `SCFA_AO_PROBE` (`ren_AoProbe`), to measure what `AoCS` waits for: 1 takes the kernel's samples from the pixels next
// to the point, as many depths as ever but all near it; 2 reads one depth, writes "no occlusion" and is done.
//
// `SCFA_AO_EVERY_OTHER` (`ren_AoEveryOther`, AoEveryOther.h) adds `AoEveryOtherCS`, `AoCS` for two points at a time: it
// works out one, and takes the other from the last frame where that one shows the same surface.
//
// `SCFA_AO_OPEN_TILES` (`ren_AoOpenTiles`, AoOpenTiles.h): `AoCS` and `AoEveryOtherCS` also mark the parts of the view
// that a point with less than all of the light reaches, and `AoTilesVS` draws those alone, with either composite.
//
// Positions are rebuilt in world space from the camera's inverse view-projection.
// The scene depth is the depth target bound when the dispatch runs
// (`GpuBindings::readBoundDepth`), at t6; on Vulkan that is binding 10.

namespace moho
{
  inline constexpr char kAmbientOcclusionShaderSource[] = R"hlsl(
cbuffer AoConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: world = p.xyz / p.w + Eye.xyz (EyeRelative.h)
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 BufferSize; // samples across and down, then their reciprocals
    float4 Eye;        // camera position, then the number this draw's marks have (AoOpenTiles.h), 0 without marks
    float Radius;      // world units
    float Intensity;
    float ProjScale;   // samples per world unit at distance 1
    float Bias;        // cosine a neighbour must rise above the surface before it occludes
    float FadeStart;   // camera distance where occlusion starts to fade
    float FadeEnd;     // and where it is gone
    float KernelOff;   // 1 when another kernel (GTAO) does the occlusion: this pass only adds the contact and terrain shadows
    float SunShare;    // the sun's share of a sunlit surface's light: occlusion darkens only the rest
    row_major float4x4 ViewProjection;
    float4 Sun;        // direction towards the sun, then the contact shadow strength (0: off)
    float4 Contact;    // contact ray length and the thickness that counts as a blocker, world units, then how much
                       // less occlusion rough depth (cut-out foliage) takes, 0..1
    float4 TerrainGrid;   // heightfield width and depth, field cells per terrain-shadow cell, strength (0: off)
    float4 TerrainShadowSize; // terrain-shadow cells across and down, shadow map reach (0: none), unused
    row_major float4x4 ShadowMatrix; // world to the sun's clip space, terrain.fx's ShadowMatrix
    float4 ShadowParams;  // 1 when ShadowMap holds this frame's sun shadow (contact shadows only where it is sunlit), then
                          // 1 when GtaoResult holds GTAO's occlusion, back buffer pixels per GTAO pixel, GTAO's intensity
    float4 ShadowCascades[9]; // the effects' scfa_ShadowCascades (ren_ShadowCascades, scfa/gal/effects/ShadowCascades.h)
    float4 RayParams;     // 1 when occlusion is traced (ren_RayAo), rays per point, ray lift per unit of camera distance,
                          // how far under the traced ground a drawn ground point can lie (RayTracedShadows.h [7].y)
#if defined(SCFA_RAY_POINTS) || defined(SCFA_RAY_ROOFS)
    float4 RayGrid;       // the coarser grid (RayPoints.h): pixels between two points, a point's place in its block of
                          // pixels (x, y), world units between two points at camera distance 1
#endif
#ifdef SCFA_AO_EVERY_OTHER
    float4 OthersOnly[5]; // what only the programs above and below declare
    row_major float4x4 LastFromHere; // from a place relative to the camera to the last frame's clip space
    float4 LastStep;      // how far the camera moved since the last frame, then 1 when its points may be taken over
    float4 Turn;          // which half of the board this frame works out (x: 0 or 1), the last frame the other one
#endif
#ifdef SCFA_RAY_ROOFS
    float4 GroundRoofs;     // RayRoofs.h's maps for rays of Radius: the ground's place and size, then the meshes'
    float4 GroundRoofsSize;
    float4 MeshRoofs;
    float4 MeshRoofsSize;
#endif
#ifdef SCFA_RAY_ROOFS_CLOSER
    float4 EveryOtherOnly[6]; // what only that program declares
    float4 GroundRoofsCloser; // the same with cells half as wide, for a second look
    float4 GroundRoofsCloserSize;
    float4 MeshRoofsCloser;
    float4 MeshRoofsCloserSize;
#endif
};

#define CONTACT_STEPS 8

#define AO_SAMPLES 12
#define AO_TURNS 7.0

#ifdef SCFA_RAY_POINTS
// One element a point (the bits of its occlusion and camera distance, RaySurface, the surface's plane), then
// RayDepthsEach elements a point with the depths of its block's pixels.
RWStructuredBuffer<uint4> AoTerms : register(u0);
StructuredBuffer<uint4> AoInput : register(t0);
#else
RWStructuredBuffer<float2> AoTerms : register(u0);
StructuredBuffer<float2> AoInput : register(t0);
#endif
#ifdef SCFA_AO_EVERY_OTHER
// The points a frame worked out itself, for the next one, and those of the last frame: half a row of the grid a row.
RWStructuredBuffer<float2> KeptPoints : register(u1);
StructuredBuffer<float2> LastPoints : register(t3);
#else
RWStructuredBuffer<float> TerrainShadowOut : register(u1);
#endif
StructuredBuffer<uint> TerrainHeights : register(t1); // two 16-bit samples per element, row by row
StructuredBuffer<float> TerrainShadow : register(t2);
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);
// The sun's shadow texture the terrain samples: green is 1 in sunlight, 0 in shadow (terrain.fx).
Texture2D<float4> ShadowMap : register(t4);
// Added in our engine implementation: GTAO's occlusion / 1.25 (its headroom) and depth, when ShadowParams.y is 1.
Texture2D<float2> GtaoResult : register(t5);

#ifdef SCFA_RAY_QUERY
// Added in our engine implementation (ren_RayAo): the device's ray-traced scene (scfa/gal/RayTracing.h, moho/render/RayScene.h).
#ifdef __spirv__
[[vk::binding(0, 2)]]
#endif
RaytracingAccelerationStructure RayScene : register(t0, space1);
// Alpha-tested pieces (trees): as ModernHlsl.cpp's scfa_ray_solid.
#ifdef __spirv__
[[vk::binding(1, 2)]]
#endif
ByteAddressBuffer RayAttributes : register(t1, space1);
#ifdef __spirv__
[[vk::binding(2, 2)]]
#endif
StructuredBuffer<uint4> RayRecords : register(t2, space1);
#ifdef __spirv__
[[vk::binding(3, 2)]]
#endif
Texture2D RayTextures[64] : register(t0, space2);
#ifdef __spirv__
[[vk::binding(4, 2)]]
#endif
SamplerState RaySampler : register(s0, space1);
bool TracedSolid(uint instance, uint primitive, float2 bary)
{
    const uint4 record = RayRecords[instance];
    if (record.w == 0) {
        return true;
    }
    const uint3 corner = RayAttributes.Load3(record.x + primitive * 12);
    const float2 uv0 = asfloat(RayAttributes.Load2(record.y + corner.x * 8));
    const float2 uv1 = asfloat(RayAttributes.Load2(record.y + corner.y * 8));
    const float2 uv2 = asfloat(RayAttributes.Load2(record.y + corner.z * 8));
    const float2 uv = uv0 + bary.x * (uv1 - uv0) + bary.y * (uv2 - uv0);
    return RayTextures[NonUniformResourceIndex(record.z)].SampleLevel(RaySampler, uv, 1).a >= 0.5;
}

// Ambient light that reaches `center` by rays: RayParams.y rays spread over the hemisphere around `normal`
// (cosine-weighted, turned per point by `spin`), each up to Radius long; a hit takes more of the light the
// closer it is. Occluders off the screen and behind others count, which the depth samples miss.
// The nearest hit along `direction` between tMin and Radius among the instances in `mask` (RayTracing.h:
// 1 ground, 2 meshes), or -1.
float TracedHit(float3 origin, float3 direction, float tMin, uint mask)
{
    if (tMin >= Radius) {
        return -1.0;
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = tMin;
    ray.TMax = Radius;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(RayScene, RAY_FLAG_NONE, mask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            TracedSolid(query.CandidateInstanceIndex(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics())) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    return (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? query.CommittedRayT() : -1.0;
}

// How far under the traced ground `p` lies, 0 when it doesn't (ModernHlsl.cpp's scfa_ray_under_ground): the
// drawn ground is coarser than the traced height field with camera distance, by more than any fixed lift.
float TracedUnderGround(float3 p)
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

// Ray `i` of `count` around `normal`: a spiral over the disc, lifted onto the hemisphere, cosine-weighted.
float3 TracedDirection(int i, int count, float3 tangent, float3 bitangent, float3 normal, float spin)
{
    const float u = (i + 0.5) / count;
    const float angle = i * 2.39996323 + spin;
    const float r = sqrt(u);
    return normalize(tangent * (r * cos(angle)) + bitangent * (r * sin(angle)) + normal * sqrt(max(1.0 - u, 0.0)));
}

// `center` is rebuilt from the depth buffer, whose error grows with camera distance; the rays leave from
// above the surface by more than that error (RayParams.z per unit of distance), or they would start under
// the ground and hit it from below. A point under the traced ground moves up onto it first.
float TracedOcclusion(float3 center, float3 normal, float spin, float distance)
{
    const float3 helper = (abs(normal.y) < 0.9) ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(helper, normal));
    const float3 bitangent = cross(normal, tangent);
    const int count = clamp((int)RayParams.y, 1, 16);
    const float lift = 0.05 + RayParams.z * distance;
    const float under = RayParams.w;
#ifdef SCFA_RAY_ROOFS
    // The rays that can meet a mesh, and the ground, one bit each. They are asked from where the point is before it
    // moves up: from higher up they meet no more.
    uint toMeshes = 0u;
    uint toGround = 0u;
    for (int ray = 0; ray < count; ++ray) {
        const float3 way = TracedDirection(ray, count, tangent, bitangent, normal, spin);
        const float past = (under > 0.0) ? under / max(way.y, 0.2) : 0.01;
        if (!RAY_MISSES_ROOFS(center + normal * lift, way, 0.01, Radius, Mesh)) {
            toMeshes |= 1u << ray;
        }
        if (past < Radius) {
            if (!RAY_MISSES_ROOFS(center + normal * lift, way, past, Radius, Ground)) {
                toGround |= 1u << ray;
            }
        }
    }
    if ((toMeshes | toGround) == 0u) {
        return 1.0;
    }
#endif
    const float3 origin = center + float3(0, TracedUnderGround(center), 0) + normal * lift;
    float blocked = 0.0;
#ifdef SCFA_RAY_ROOFS
    for (uint left = toMeshes | toGround; left != 0u; left &= left - 1u) {
        const int i = (int)firstbitlow(left);
        const bool meetsMeshes = ((toMeshes >> i) & 1u) != 0u;
        const bool meetsGround = ((toGround >> i) & 1u) != 0u;
#else
    for (int i = 0; i < count; ++i) {
        const bool meetsMeshes = true;
        const bool meetsGround = true;
#endif
        const float3 direction = TracedDirection(i, count, tangent, bitangent, normal, spin);
        float t = -1.0;
        if (under > 0.0) {
            // The traced ground can lie above the drawn one here (a coarse field, tessellation): meshes from the
            // surface, the traced ground only past the depth a drawn point can lie under it.
            if (meetsMeshes) {
                t = TracedHit(origin, direction, 0.01, 2);
            }
            if (t < 0.0 && meetsGround) {
                t = TracedHit(origin, direction, under / max(direction.y, 0.2), 1);
            }
        } else {
            t = TracedHit(origin, direction, 0.01, 0xFF);
        }
        if (t >= 0.0) {
            const float near = 1.0 - t / Radius;
            blocked += 0.35 + 0.65 * near;
        }
    }
    return saturate(1.0 - Intensity * 1.5 * blocked / count);
}
#endif

// How much sun the shadow map gives this point: 1 when there is no shadow map.
float SunVisibility(float3 world)
{
    if (ShadowParams.x <= 0.0) {
        return 1.0;
    }
    // Clip space to texture space as terrain.fx's vertex shaders do it.
    const float4 coord = mul(float4(world, 1.0), ShadowMatrix);
    float2 uv = float2(coord.x + coord.w, coord.w - coord.y) * 0.5 / coord.w;
    if (any(uv < 0.0) || any(uv > 1.0)) {
        return 1.0;
    }
    // The finest cascade tile that holds the point, as the effects' shadow lookups pick it.
    const int count = (int)ShadowCascades[0].x;
    if (count > 0) {
        bool found = false;
        [unroll] for (int k = 0; k < 4; ++k) {
            if (!found && k < count) {
                const float4 box = ShadowCascades[1 + 2 * k];
                if (all(uv >= box.xy) && all(uv <= box.zw)) {
                    const float4 map = ShadowCascades[2 + 2 * k];
                    uv = uv * map.xy + map.zw;
                    found = true;
                }
            }
        }
        if (!found) {
            return 1.0;
        }
    }
    uint width;
    uint height;
    ShadowMap.GetDimensions(width, height);
    // uv may be exactly 1 (the test above and the cascade boxes are inclusive): the last texel, not the one past it.
    const int2 texel = min(int2(uv * float2(width, height)), int2(width, height) - 1);
    return saturate(ShadowMap.Load(int3(texel, 0)).g);
}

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

// The camera distance of a pixel, 1e9 for the sky (as AoCS stores it).
float PixelDistance(int2 pixel)
{
    pixel = min(pixel, int2(ViewRect.xy) + int2(ViewRect.zw) - 1);
    const float depth = SceneDepth.Load(int3(pixel, 0));
    return (depth <= 0.0 || depth >= 1.0) ? 1.0e9 : length(WorldPosition(pixel, depth) - Eye.xyz);
}

// How far the depth strays from a plane around `pixel`, against the span it is measured over, the smaller of the two
// axes: near 0 on ground and hulls, one axis only at a crease, both on cut-out foliage whose depth jumps between needles.
float RoughnessOf(float3 center, float3 left, float3 right, float3 up, float3 down)
{
    const float bendX = length((left + right) * 0.5 - center) / (length(right - left) + 1.0e-4);
    const float bendY = length((up + down) * 0.5 - center) / (length(down - up) + 1.0e-4);
    return saturate((min(bendX, bendY) - 0.15) / 0.25);
}

float DepthRoughness(float3 center, int2 pixel)
{
    const float3 left = WorldPositionAt(pixel - int2(2, 0));
    const float3 right = WorldPositionAt(pixel + int2(2, 0));
    const float3 up = WorldPositionAt(pixel - int2(0, 2));
    const float3 down = WorldPositionAt(pixel + int2(0, 2));
    return RoughnessOf(center, left, right, up, down);
}

// Of the two neighbours on one axis, the one on the same surface: the smaller step.
float3 TangentOf(float3 center, float3 before, float3 after)
{
    const float3 forward = after - center;
    const float3 backward = center - before;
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

float3 Tangent(float3 center, int2 pixel, int2 step)
{
    return TangentOf(center, WorldPositionAt(pixel - step), WorldPositionAt(pixel + step));
}

// The sim's heightfield: one sample per world unit, raw heights in 1/128 units.
float FieldHeight(int2 cell)
{
    cell = clamp(cell, int2(0, 0), int2(TerrainGrid.xy) - 1);
    const uint index = (uint)cell.y * (uint)TerrainGrid.x + (uint)cell.x;
    const uint pair = TerrainHeights[index >> 1];
    return (float)(((index & 1) != 0) ? (pair >> 16) : (pair & 0xFFFF)) * 0.0078125;
}

float FieldHeightAt(float2 xz)
{
    const float2 base = floor(xz);
    const float2 f = xz - base;
    const int2 c = int2(base);
    return lerp(lerp(FieldHeight(c), FieldHeight(c + int2(1, 0)), f.x), lerp(FieldHeight(c + int2(0, 1)), FieldHeight(c + int2(1, 1)), f.x), f.y);
}

#ifndef SCFA_AO_EVERY_OTHER
// Bakes sun visibility over the heightfield once per map: each cell marches towards the sun in growing
// steps and keeps how far the ray clears the ground, softened with distance into a penumbra.
[numthreads(8, 8, 1)]
void TerrainShadowCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)TerrainShadowSize.x || id.y >= (uint)TerrainShadowSize.y) {
        return;
    }
    const float2 xz = (float2(id.xy) + 0.5) * TerrainGrid.z;
    const float3 start = float3(xz.x, FieldHeightAt(xz) + 0.1, xz.y);
    float visibility = Sun.y > 0.0 ? 1.0 : 0.0;
    float t = 0.5;
    [loop]
    for (int i = 0; i < 160 && visibility > 0.0; ++i) {
        t += 0.5 + t * 0.04;
        const float3 q = start + Sun.xyz * t;
        if (q.x < 0.0 || q.z < 0.0 || q.x > TerrainGrid.x - 1.0 || q.z > TerrainGrid.y - 1.0) {
            break;
        }
        const float clearance = q.y - FieldHeightAt(q.xz);
        visibility = min(visibility, saturate(0.5 + clearance / (0.03 * t + 0.4)));
    }
    TerrainShadowOut[id.y * (uint)TerrainShadowSize.x + id.x] = visibility;
}
#endif

// How much of the sun's direct light the heightfield's shadow takes from this point, beyond the reach
// of the shadow map. Lighting falls with the heightfield's own normal, so far terrain stays smooth.
float TerrainShadowFactor(float3 world, float distance)
{
    if (TerrainGrid.w <= 0.0) {
        return 1.0;
    }
    const float reach = TerrainShadowSize.z;
    // over the last 15% of the reach, where the shadow map's shadows fade out (PublishShadowFade in Shadow.cpp)
    const float fadeIn = reach > 0.0 ? saturate((distance - 0.85 * reach) / (0.15 * reach + 1.0)) : 1.0;
    if (fadeIn <= 0.0) {
        return 1.0;
    }
    const float2 at = world.xz / TerrainGrid.z - 0.5;
    const float2 base = floor(at);
    const float2 f = at - base;
    const int2 size = int2(TerrainShadowSize.xy);
    const int2 c0 = clamp(int2(base), int2(0, 0), size - 1);
    const int2 c1 = clamp(int2(base) + 1, int2(0, 0), size - 1);
    const float v = lerp(lerp(TerrainShadow[c0.y * size.x + c0.x], TerrainShadow[c0.y * size.x + c1.x], f.x),
                         lerp(TerrainShadow[c1.y * size.x + c0.x], TerrainShadow[c1.y * size.x + c1.x], f.x), f.y);
    const float2 xz = world.xz;
    const float3 normal = normalize(float3(FieldHeightAt(xz - float2(1.0, 0.0)) - FieldHeightAt(xz + float2(1.0, 0.0)), 2.0,
                                           FieldHeightAt(xz - float2(0.0, 1.0)) - FieldHeightAt(xz + float2(0.0, 1.0))));
    const float lit = saturate(dot(normal, Sun.xyz));
    return 1.0 - TerrainGrid.w * (1.0 - v) * lit * fadeIn;
}

#ifdef SCFA_AO_EVERY_OTHER
static int gKeepAt = -1; // where in KeptPoints the point being worked out goes, -1 nowhere
#endif

#ifdef SCFA_AO_OPEN_TILES
static uint2 gPoint = uint2(0u, 0u); // the point being worked out

// Marks across and down: one for 4x4 points, which are 8x8 pixels.
uint2 AoMarks()
{
    return (uint2(BufferSize.xy) + 3u) >> 2;
}

// Where a mark lies: behind the points and the distances of their pixels.
uint MarkPlace(uint2 mark)
{
    return (uint)BufferSize.x * (uint)BufferSize.y * 3u + mark.y * AoMarks().x + mark.x;
}

// Marks what the point `id` darkens. All sixteen terms of any other pixel are 1, and so is what it would be multiplied
// with. Threads that write the same mark write the same number, and one that is left from an earlier draw has another.
void MarkReached(uint2 id, float light)
{
    [branch]
    if (asuint(light) != 0x3F800000u) { // anything but 1
        // A block of 2x2 pixels takes the points from the one before its own to the second one after it.
        const uint2 low = uint2(max(int2(id) - 2, 0)) >> 2;
        const uint2 high = min(id + 1u, uint2(BufferSize.xy) - 1u) >> 2;
        const float2 mark = float2(Eye.w, 0.0);
        AoTerms[MarkPlace(low)] = mark;
        AoTerms[MarkPlace(uint2(high.x, low.y))] = mark;
        AoTerms[MarkPlace(uint2(low.x, high.y))] = mark;
        AoTerms[MarkPlace(high)] = mark;
    }
}
#endif

#ifndef SCFA_RAY_POINTS
// Every value the kernel works out passes here: what the next frame takes over is this frame's own work.
void StorePoint(uint index, float2 term)
{
    AoTerms[index] = term;
#ifdef SCFA_AO_OPEN_TILES
    MarkReached(gPoint, term.x);
#endif
#ifdef SCFA_AO_EVERY_OTHER
    if (gKeepAt >= 0) {
        KeptPoints[gKeepAt] = term;
    }
#endif
}
#endif

// A sample's result: the light it leaves and its camera distance (1e9 for the sky). The coarser grid also keeps the
// surface at `center`, facing `normal`, its depth `rough` around it.
void StoreTerm(uint index, float light, float distance, float3 center, float3 normal, float rough)
{
#ifdef SCFA_RAY_POINTS
#ifdef SCFA_LIGHT_LAYER
    AoTerms[index] = LayerPoint(normal, rough, light, center - Eye.xyz, distance);
    return;
#endif
    const uint surface = RaySurface(normal, rough);
    AoTerms[index] = uint4(asuint(light), asuint(distance), surface, asuint(dot(RaySurfaceNormal(surface), center - Eye.xyz)));
#else
    StorePoint(index, float2(light, distance));
#endif
}

// The sky's share of the light at a surface facing `normal` that `sunlit` of the sun reaches.
float SkyShare(float sunlit, float3 normal)
{
    return 1.0 - SunShare * sunlit * saturate(dot(normal, Sun.xyz) * 2.0);
}

#ifdef SCFA_RAY_POINTS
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
        AoTerms[first + slot] = asuint(depths);
    }
}
#endif

#ifdef SCFA_AO_EVERY_OTHER
void WorkOut(uint2 id)
#else
[numthreads(8, 8, 1)]
void AoCS(uint3 id : SV_DispatchThreadID)
#endif
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
    const uint index = id.y * (uint)BufferSize.x + id.x;
#ifdef SCFA_AO_OPEN_TILES
    gPoint = id.xy;
#endif
#ifdef SCFA_RAY_POINTS
    const int2 pixel = int2(ViewRect.xy) + RayPointPixel(int2(id.xy), RayGrid, int2(ViewRect.zw));
    StoreDepths(id.xy, index);
    const float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0 || depth >= 1.0) {
#ifdef SCFA_LIGHT_LAYER
        AoTerms[index] = LayerSky();
        return;
#endif
        // The sky: a plane no pixel lies on.
        AoTerms[index] = uint4(asuint(1.0), asuint(1.0e9), RaySurface(float3(0.0, 1.0, 0.0), 0.0), asuint(1.0e9));
        return;
    }
#else
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy) * 2;
    // The distances of the 2x2 pixels this sample stands for, after the terms: the composite weighs by the pixel's own.
    const uint count = (uint)BufferSize.x * (uint)BufferSize.y;
#if SCFA_AO_PROBE == 2
    const float away = PixelDistance(pixel);
    AoTerms[count + index * 2] = away;
    AoTerms[count + index * 2 + 1] = away;
    if (ShadowParams.y > 0.0) {
        AoTerms[count * 3 + index] = float2(0.0, -1.0);
    }
    AoTerms[index] = float2(1.0, away);
    return;
#endif
    AoTerms[count + index * 2] = float2(PixelDistance(pixel), PixelDistance(pixel + int2(1, 0)));
    AoTerms[count + index * 2 + 1] = float2(PixelDistance(pixel + int2(0, 1)), PixelDistance(pixel + int2(1, 1)));
    const float depth = SceneDepth.Load(int3(pixel, 0));
    // Cleared depth is the sky; 0 is what a backend without a readable depth target returns.
    // After the distances: the sky's share and the foliage factor where GTAO's result went into the term (the
    // composite redoes it at each pixel's own GTAO value; y -1 where it did not).
    if (ShadowParams.y > 0.0) {
        AoTerms[count * 3 + index] = float2(0.0, -1.0);
    }
    if (depth <= 0.0 || depth >= 1.0) {
        StorePoint(index, float2(1.0, 1.0e9));
        return;
    }
#endif

    const float3 center = WorldPosition(pixel, depth);
    const float distance = length(center - Eye.xyz);
    const float terrain = TerrainShadowFactor(center, distance);
    const float fade = saturate((FadeEnd - distance) / max(FadeEnd - FadeStart, 0.001));
    const float sampleRadius = Radius * ProjScale / max(distance, 0.001);

#ifdef SCFA_AO_READ_ONCE
    const float3 left = WorldPositionAt(pixel - int2(2, 0));
    const float3 right = WorldPositionAt(pixel + int2(2, 0));
    const float3 up = WorldPositionAt(pixel - int2(0, 2));
    const float3 down = WorldPositionAt(pixel + int2(0, 2));
    const float measured = RoughnessOf(center, left, right, up, down);
#define STORED_ROUGHNESS measured
    const float3 across = cross(TangentOf(center, left, right), TangentOf(center, up, down));
#else
#define STORED_ROUGHNESS DepthRoughness(center, pixel)
    const float3 across = cross(Tangent(center, pixel, int2(2, 0)), Tangent(center, pixel, int2(0, 2)));
#endif
    float3 normal = (dot(across, across) > 1.0e-20) ? normalize(across) : float3(0.0, 1.0, 0.0);
    if (dot(normal, Eye.xyz - center) < 0.0) {
        normal = -normal;
    }
    const float3 facing = normal;
    // Cut-out foliage: the normal from its depth is noise, and a crown read as a deep crease went black. Its
    // hemisphere turns up and it takes less occlusion (Contact.z).
#ifdef SCFA_AO_READ_ONCE
    const float rough = (Contact.z > 0.0) ? measured : 0.0;
#else
    const float rough = (Contact.z > 0.0) ? DepthRoughness(center, pixel) : 0.0;
#endif
    normal = normalize(lerp(normal, float3(0.0, 1.0, 0.0), rough));
    const float porous = 1.0 - Contact.z * rough;
#ifdef SCFA_RAY_ROOFS
    if (RayParams.x > 0.0) {
        // Traced, as below, but where the sun reaches is looked up only for a point that something occludes: the others
        // keep all of the sky's light whatever its share is.
        float light = terrain;
        if (fade > 0.0 && sampleRadius >= 1.0) {
#ifdef SCFA_RAY_POINTS
            const float turn = RayPointSpin(id.xy, RayGrid);
#else
            const float turn = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715)))) * 6.2831853;
#endif
            const float traced = lerp(1.0, TracedOcclusion(center, normal, turn, distance), fade * porous);
            if (traced < 1.0) {
                const float reached = (ShadowParams.x > 0.0) ? SunVisibility(center) : 0.0;
                light = (1.0 - (1.0 - traced) * SkyShare(reached, normal)) * terrain;
            }
        }
        StoreTerm(index, light, distance, center, facing, STORED_ROUGHNESS);
        return;
    }
#endif
    // Occlusion blocks the sky's light: where the sun reaches, its share of the light is left alone (a sunlit
    // treetop inside a dense crown stays lit; the shade between the trees takes it all).
    const float sunlit = SunVisibility(center);
    const float sky = SkyShare((ShadowParams.x > 0.0) ? sunlit : 0.0, normal);
    float gtao = 1.0;
    if (ShadowParams.y > 0.0) {
        const float stored = GtaoResult.Load(int3(int2(float2(pixel) / ShadowParams.z), 0)).x;
        gtao = 1.0 - saturate((1.0 - stored * 1.25) * ShadowParams.w) * porous;
    }
    const bool gtaoInTerm = ShadowParams.y > 0.0 && KernelOff > 0.5;
    if (fade <= 0.0 || sampleRadius < 1.0) {
        StoreTerm(index, (1.0 - (1.0 - gtao) * sky) * terrain, distance, center, facing, STORED_ROUGHNESS);
#ifndef SCFA_RAY_POINTS
        if (gtaoInTerm) {
            AoTerms[count * 3 + index] = float2(sky, porous);
        }
#endif
        return;
    }

    // Interleaved gradient noise turns the spiral per sample; the composite blur averages it out.
#ifdef SCFA_RAY_POINTS
    const float spin = RayPointSpin(id.xy, RayGrid);
#else
    const float spin = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715)))) * 6.2831853;
#endif
#ifdef SCFA_RAY_QUERY
    if (RayParams.x > 0.0) {
        // Traced: occlusion by rays with the terrain bake; the screen-space contact shadow is the kernel's alone.
        const float traced = lerp(1.0, TracedOcclusion(center, normal, spin, distance), fade * porous);
        StoreTerm(index, (1.0 - (1.0 - traced) * sky) * terrain, distance, center, facing, STORED_ROUGHNESS);
        return;
    }
#endif
#ifndef SCFA_RAY_POINTS
    const float radius2 = Radius * Radius;
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    float sum = 0.0;
    float taps = 0.0;
    [unroll]
    for (int i = 0; i < AO_SAMPLES; ++i) {
        if (KernelOff > 0.5) {
            break;
        }
        const float along = (i + 0.5) / AO_SAMPLES;
        const float angle = along * AO_TURNS * 6.2831853 + spin;
#if SCFA_AO_PROBE == 1
        const int2 tap = pixel + int2(round(float2(cos(angle), sin(angle))));
#else
        const int2 tap = pixel + int2(round(float2(cos(angle), sin(angle)) * (along * sampleRadius * 2.0)));
#endif
        // Off the view there is nothing to read: clamping would make the edge an occluder.
        if (any(tap < low) || any(tap > high)) {
            continue;
        }
        const float3 v = WorldPositionAt(tap) - center;
        const float vv = dot(v, v);
        // How steeply the neighbour rises above the surface, less the allowance that keeps the
        // shallow creases between terrain triangles clean, faded out towards the radius.
        const float rise = dot(v, normal) * rsqrt(vv + 1.0e-6);
        sum += max(rise - Bias, 0.0) * saturate(1.0 - vv / radius2);
        taps += 1.0;
    }
    const float kernel = (taps > 0.0) ? saturate(1.0 - Intensity * 2.0 * sum / (taps * (1.0 - Bias))) : 1.0;
    float contact = 1.0;

    // Contact shadow: a short ray towards the sun, blocked where the depth in front of it shows a
    // surface closer to the camera within the blocker thickness. It catches the contact the shadow
    // map is too coarse for; surfaces facing away from the sun are the shadow map's alone, and so
    // are points the shadow map already shades: darkening them again turned the ground under trees
    // near-black. Partly lit points (the blurred shadow edge) take the part that is lit.
    if (Sun.w > 0.0 && sunlit > 0.0 && dot(normal, Sun.xyz) > 0.05) {
        const float3 start = center + normal * 0.03;
        [unroll]
        for (int s = 1; s <= CONTACT_STEPS; ++s) {
            const float3 q = start + Sun.xyz * (Contact.x * s / CONTACT_STEPS);
            const float4 clip = mul(float4(q, 1.0), ViewProjection);
            const float2 ndc = clip.xy / clip.w;
            const int2 at = int2(ViewRect.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * ViewRect.zw);
            if (any(at < low) || any(at > high)) {
                break;
            }
            const float3 seen = WorldPosition(at, SceneDepth.Load(int3(at, 0)));
            const float gap = length(q - Eye.xyz) - length(seen - Eye.xyz);
            if (gap > 0.02 && gap < Contact.y) {
                // A blocker further along the ray shades less, so the shadow fades out instead of ending in a
                // hard rim where the ray stops.
                const float along = 1.0 - float(s - 1) / CONTACT_STEPS;
                contact = 1.0 - Sun.w * sunlit * along;
                break;
            }
        }
    }
    const float ambient = lerp(1.0, kernel, fade * porous) * gtao;
    StoreTerm(index, (1.0 - (1.0 - ambient) * sky) * lerp(1.0, contact, fade) * terrain, distance, center, facing,
              STORED_ROUGHNESS);
    if (gtaoInTerm) {
        AoTerms[count * 3 + index] = float2(sky, porous);
    }
#endif
}

#ifdef SCFA_AO_EVERY_OTHER
// The point the last frame worked out at `cell`: its light and its distance from the camera then, -1 off the view.
float2 LastPoint(int2 cell)
{
    const int2 size = int2(BufferSize.xy);
    if (any(cell < 0) || any(cell >= size)) {
        return float2(1.0, -1.0);
    }
    return LastPoints[cell.y * ((size.x + 1) / 2) + cell.x / 2];
}

// Whether a point `stored` away from the last frame's camera, `off` points beside the place looked for, lies on the
// surface that should be `expected` away there and whose distance changes by `slope` a pixel.
bool SameSurface(float stored, float expected, float2 off, float2 slope)
{
    // A step larger than this from one pixel to the next is an edge, not a slope.
    const float2 believed = min(slope, expected * 0.004);
    return abs(stored - expected) <= expected * 0.002 + 0.01 + 2.0 * dot(abs(off), believed);
}

// Takes the point `id` over from the last frame, which worked out the points beside this frame's; false where that one
// saw something else at its place, and it has to be worked out.
bool TakeOver(uint2 id)
{
    const uint2 size = uint2(BufferSize.xy);
    if (LastStep.w <= 0.0 || any(id >= size)) {
        return false;
    }
    const uint index = id.y * size.x + id.x;
    const uint count = size.x * size.y;
    const int2 pixel = int2(ViewRect.xy) + int2(id) * 2;
    const float4 around = float4(PixelDistance(pixel), PixelDistance(pixel + int2(1, 0)),
                                 PixelDistance(pixel + int2(0, 1)), PixelDistance(pixel + int2(1, 1)));
    AoTerms[count + index * 2] = around.xy;
    AoTerms[count + index * 2 + 1] = around.zw;
    if (around.x >= 1.0e9) {
        AoTerms[index] = float2(1.0, 1.0e9); // the sky
        return true;
    }

    // Where it was in the last frame, in points of the grid.
    const float3 seen = WorldPosition(pixel, SceneDepth.Load(int3(pixel, 0))) - Eye.xyz;
    const float4 clip = mul(float4(seen, 1.0), LastFromHere);
    if (clip.w <= 0.0) {
        return false;
    }
    const float2 ndc = clip.xy / clip.w;
    const float2 at = (float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * ViewRect.zw - 0.5) * 0.5;
    if (!all(at > -1.0) || !all(at < BufferSize.xy)) {
        return false;
    }
    // Of the four points around that place the last frame worked out two, across from each other. The nearer one first.
    const int2 corner = int2(floor(at));
    const int odd = (corner.x + corner.y + (int)Turn.x + 1) & 1;
    int2 first = corner + int2(odd, 0);
    int2 second = corner + int2(1 - odd, 1);
    if (dot(float2(second) - at, float2(second) - at) < dot(float2(first) - at, float2(first) - at)) {
        const int2 other = first;
        first = second;
        second = other;
    }
    const float expected = length(seen + LastStep.xyz);
    const float2 slope = abs(around.yz - around.x);
    const float2 near = LastPoint(first);
    const float2 far = LastPoint(second);
    float light = -1.0;
    if (SameSurface(near.y, expected, float2(first) - at, slope)) {
        light = near.x;
    } else if (SameSurface(far.y, expected, float2(second) - at, slope)) {
        light = far.x;
    }
    if (light < 0.0) {
        return false;
    }
    AoTerms[index] = float2(light, around.x); // not into KeptPoints: nothing is taken over twice
#ifdef SCFA_AO_OPEN_TILES
    MarkReached(id, light);
#endif
    return true;
}

[numthreads(8, 8, 1)]
void AoEveryOtherCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = uint2(BufferSize.xy);
    if (id.x * 2 >= size.x || id.y >= size.y) {
        return;
    }
    const uint odd = (id.y + (uint)Turn.x) & 1u;
    const uint2 fresh = uint2(id.x * 2 + odd, id.y);
    const uint2 other = uint2(id.x * 2 + 1u - odd, id.y);
    // A loop, not two calls: threads that work out both do so together, and the others leave after one round.
    uint left = TakeOver(other) ? 1u : 3u;
    [loop]
    while (left != 0u) {
        const bool own = (left & 1u) != 0u;
        gKeepAt = own ? (int)(id.y * ((size.x + 1) / 2) + id.x) : -1;
        WorkOut(own ? fresh : other); // leaves a point past the view's edge alone
        left &= left - 1u;
    }
}
#endif

// GTAO's share of a term at its stored value `stored` (GtaoResult), as AoCS put it in: 1 - (1 - G) * sky.
float GtaoShare(float stored, float sky, float porous)
{
    const float g = 1.0 - saturate((1.0 - stored * 1.25) * ShadowParams.w) * porous;
    return 1.0 - (1.0 - g) * sky;
}

#ifndef SCFA_RAY_POINTS
// GTAO at full size: the term of `nearest` holds its value at the sample's pixel; the pixel at `local` in the view takes
// its own instead. What to multiply the blurred term with.
float GtaoOwn(float2 local, int2 nearest)
{
    float own = 1.0;
    [branch]
    if (ShadowParams.y > 0.0) {
        const int2 size = int2(BufferSize.xy);
        const float2 handed = AoInput[size.x * size.y * 3 + nearest.y * size.x + nearest.x];
        if (handed.y >= 0.0) {
            const int2 at = int2((local + ViewRect.xy) / ShadowParams.z);
            const int2 sampled = int2((float2(nearest * 2) + ViewRect.xy) / ShadowParams.z);
            const float atSample = GtaoShare(GtaoResult.Load(int3(sampled, 0)).x, handed.x, handed.y);
            own = GtaoShare(GtaoResult.Load(int3(at, 0)).x, handed.x, handed.y) / max(atSample, 0.05);
        }
    }
    return own;
}
#endif

float4 AoCompositeVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

#ifdef SCFA_AO_OPEN_TILES
// Six vertices for each tile of 2x2 marks: the rectangle round its marked parts, or off the screen without one. Its
// edges lie on whole marks, so the tiles share no pixel and cut no block of 2x2 pixels.
float4 AoTilesVS(uint vertexId : SV_VertexID) : SV_Position
{
    static const uint2 kCorners[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint2 marks = AoMarks();
    const uint across = (marks.x + 1u) >> 1;
    const uint tile = vertexId / 6u;
    const uint2 first = uint2(tile % across, tile / across) * 2u;
    uint2 low = uint2(2u, 2u);
    uint2 high = uint2(0u, 0u);
    [unroll]
    for (uint i = 0; i < 4; ++i) {
        const uint2 part = uint2(i & 1u, i >> 1);
        if (all(first + part < marks)) {
            if (AoInput[MarkPlace(first + part)].x == Eye.w) {
                low = min(low, part);
                high = max(high, part + 1u);
            }
        }
    }
    float4 position = float4(2.0, 2.0, 2.0, 1.0);
    if (high.x != 0u) {
        const uint2 corner = kCorners[vertexId % 6u];
        const float2 edge = float2((first + low + corner * (high - low)) * 8u);
        // A quarter of a pixel before the pixels that begin there: clear of their centres with the viewport where it is
        // and half a pixel further, as the engine has it.
        const float2 at = (min(edge, ViewRect.zw) - 0.25) / ViewRect.zw;
        position = float4(at * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    }
    return position;
}
#endif

#ifdef SCFA_RAY_POINTS
// The points around the pixel, those on its own surface alone where there are any (RayPointWeight).
float4 AoCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const int2 view = int2(ViewRect.zw);
    const int2 local = clamp(int2(position.xy) - int2(ViewRect.xy), int2(0, 0), view - 1);
    const uint2 slot = RayDepthSlot(uint2(local), (uint)RayGrid.x, uint2(size));
    const float depth = asfloat(AoInput[slot.x][slot.y]);
    if (depth <= 0.0 || depth >= 1.0) {
        return 1.0; // the sky
    }
    const float3 seen = WorldPosition(int2(ViewRect.xy) + local, depth) - Eye.xyz;
    const float reference = length(seen);
    const int2 base = int2(floor((float2(local) - RayGrid.yz) / RayGrid.x));
    float total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(base + int2(x, y), int2(0, 0), size - 1);
            const uint4 term = AoInput[cell.y * size.x + cell.x];
            const float2 d = float2(local - RayPointPixel(cell, RayGrid, view)) / RayGrid.x;
            const float w = exp(-0.5 * dot(d, d)) *
                RayPointWeight(term.z, asfloat(term.w), asfloat(term.y), seen, reference, RayGrid.w);
            total += asfloat(term.x) * w;
            weight += w;
        }
    }
    const float light = total / weight;
    return float4(light, light, light, 1.0);
}
#else
float4 AoCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const float2 local = floor(position.xy) - ViewRect.xy;
    const float2 at = local * 0.5;
    const int2 nearest = clamp(int2(at), int2(0, 0), size - 1);
    // This pixel's own distance: a sample's distance stands for one pixel of its four, and next to a nearer part's
    // edge that is the part, whose unshaded value then drew a light line on the surface behind it.
    const int2 sub = int2(local) - int2(at) * 2;
    const float2 pair = AoInput[size.x * size.y + (nearest.y * size.x + nearest.x) * 2 + sub.y];
    const float reference = sub.x == 0 ? pair.x : pair.y;

    float total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(int2(floor(at)) + int2(x, y), int2(0, 0), size - 1);
            const float2 term = AoInput[cell.y * size.x + cell.x];
            const float2 d = at - float2(cell);
            const float near = saturate(1.0 - abs(term.y - reference) / (reference * 0.03 + 0.05));
            const float w = exp(-0.5 * dot(d, d)) * near + 1.0e-4;
            total += term.x * w;
            weight += w;
        }
    }
    const float occlusion = total / weight * GtaoOwn(local, nearest);
    return float4(occlusion, occlusion, occlusion, 1.0);
}

#ifdef SCFA_AO_QUADS
// AoCompositePS for a view at even pixels (QuadShare.h): the 4x4 terms are the same for a block of 2x2 pixels, so each
// pixel reads four of them, weighs them for the whole block, and the block adds up.
float4 AoCompositeInQuadsPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const uint2 place = uint2(position.xy) & 1u;
    const float2 turn = QuadTurn(place);
    const int2 local = int2(position.xy) - int2(ViewRect.xy);
    const int2 middle = local / 2;
    const int2 nearest = min(middle, size - 1);
    // The distances of the block's pixels, in QuadTotal's order.
    const int distances = size.x * size.y + (nearest.y * size.x + nearest.x) * 2;
    const float2 upper = AoInput[distances];
    const float2 lower = AoInput[distances + 1];
    const float4 rows = (place.y == 0) ? float4(upper, lower) : float4(lower, upper);
    const float4 references = (place.x == 0) ? rows : rows.yxwz;
    const float4 nearer = 1.0 / (references * 0.03 + 0.05);

    // This pixel's two columns and two rows of the 4x4 terms, and what each counts at the block's two columns and two
    // rows of pixels, this pixel's own first.
    const int2 base = middle - 1 + int2(place) * 2;
    const int2 across = clamp(base.x + int2(0, 1), 0, size.x - 1);
    const int2 down = clamp(base.y + int2(0, 1), 0, size.y - 1);
    const float2 here = float2(middle) + 0.5 * float2(place);
    const float2 there = float2(middle) + 0.5 * float2(1u - place);
    const float4 dx = float4(here.xx, there.xx) - float4(across, across);
    const float4 dy = float4(here.yy, there.yy) - float4(down, down);
    const float4 byColumn = exp(-0.5 * dx * dx);
    const float4 byRow = exp(-0.5 * dy * dy);

    float4 totals = 0.0;
    float4 weights = 0.0;
    [unroll]
    for (uint y = 0; y < 2; ++y) {
        [unroll]
        for (uint x = 0; x < 2; ++x) {
            const float2 term = AoInput[down[y] * size.x + across[x]];
            const float4 beside = float2(byColumn[x], byColumn[x + 2]).xyxy * float2(byRow[y], byRow[y + 2]).xxyy;
            const float4 w = beside * saturate(1.0 - abs(term.y - references) * nearer) + 1.0e-4;
            totals += term.x * w;
            weights += w;
        }
    }
    float4 sums[4];
    [unroll]
    for (uint to = 0; to < 4; ++to) {
        sums[to] = float4(totals[to], weights[to], 0.0, 0.0);
    }
    const float2 all = QuadTotal(sums, turn).xy;
    const float occlusion = all.x / all.y * GtaoOwn(float2(local), nearest);
    return float4(occlusion, occlusion, occlusion, 1.0);
}
#endif
#endif
)hlsl";
} // namespace moho
