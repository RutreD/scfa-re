// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// HLSL for WreckGround, after GroundPatchShader.h's helpers: the scorched ground under a wreck, its glowing flecks
// while the wreck is hot, and the torn pieces of metal round it. Everything comes from the wreck's place, size and
// seed, so it never moves.

namespace moho
{
  inline constexpr char kWreckGroundShaderSource[] = R"hlsl(
cbuffer WreckGroundConstants : register(b0)
{
    row_major float4x4 ViewProjection; // world to clip
    float4 ViewRect;  // origin and size of the view, in target pixels
    float4 Eye;       // camera position, then pixels per world unit at distance 1
    float4 Field;     // the heightfield copy's samples across and down, world units between them, the first wreck drawn
    float4 Sun;       // towards the sun; 1 when SunOnGround is there
    float4 SunLight;  // the sun's light on a surface that faces it; cells along a scorch's side
    float4 SkyLight;  // the light in shadow
    float4 Ground;    // snow height, piece half length limit, minimum half length in pixels
};

struct Wreck
{
    float2 at;      // middle on the ground, xz
    float heat;     // 1 as it is made, 0 once cold
    float seed;     // 0..1
    float4 shape;   // scorch radius and strength, or piece scatter: half spans, angle, half length
};

StructuredBuffer<Wreck> Wrecks : register(t0);

#define SCORCH_REACH 2.1
#define PIECES_PER_GROUP 4u

struct ScorchVertex
{
    float4 position : SV_Position;
    float2 local : TEXCOORD0;               // from the wreck's middle, in its radii
    nointerpolation float4 wreck : TEXCOORD1; // heat, strength, seed, radius
};

ScorchVertex ScorchVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    const Wreck wreck = Wrecks[(uint)Field.w + instance];
    ScorchVertex result;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    result.local = 0.0;
    const float radius = wreck.shape.x;
    result.wreck = float4(wreck.heat, wreck.shape.y, wreck.seed, radius);
    float2 xz;
    float3 world;
    if (!GroundGrid(vertex, (uint)SunLight.w, wreck.at, radius * SCORCH_REACH, Ground.x, Eye.xyz, Field, xz, world)) {
        return result;
    }
    result.position = mul(float4(world, 1.0), ViewProjection);
    result.local = (xz - wreck.at) / radius;
    return result;
}

// How burnt the ground is (0..1): black under and beside the wreck, ragged tongues outwards, thrown spots past them.
float ScorchAt(float2 local, float seed, float radius)
{
    const float away = length(local);
    const float2 world = local * radius;
    const float2 way = local / max(away, 0.001);
    const float tongues = Cloud(way * 2.6 + 11.0, seed * 61.0);
    const float ragged = Cloud(world * 1.3, seed * 53.0);
    const float edge = 0.75 + 1.1 * tongues;
    const float burnt = smoothstep(edge + 0.45, edge - 0.55, away + (ragged - 0.5) * 1.3);
    const float spots = smoothstep(0.62, 0.74, Cloud(world * 1.9 + 40.0, seed * 71.0)) * smoothstep(SCORCH_REACH, 1.1, away);
    return max(burnt, spots * 0.55) * smoothstep(SCORCH_REACH, SCORCH_REACH - 0.35, away);
}

// Multiplies the lit ground: soot, with the churned earth's bumps in the sun and paler ash in patches.
float4 ScorchPS(ScorchVertex input) : SV_Target
{
    const float seed = input.wreck.z;
    const float radius = input.wreck.w;
    const float burnt = ScorchAt(input.local, seed, radius) * input.wreck.y;
    clip(burnt - 0.004);
    const float2 world = input.local * radius;
    const float2 toSun = normalize(Sun.xz + 1.0e-4);
    const float relief = clamp((Cloud(world * 5.0, seed * 13.0) - Cloud((world + toSun * 0.06) * 5.0, seed * 13.0)) * 3.0, -0.5, 0.8);
    const float ash = smoothstep(0.56, 0.72, Cloud(world * 1.7 + 90.0, seed * 43.0)) * 0.2;
    const float3 soot = float3(0.36, 0.33, 0.31) * (1.0 + relief) + ash;
    // The ground already carries the blast. Thin the extra soot between hulls without changing the relief or embers.
    const float cover = lerp(0.15, 0.8, smoothstep(1.65, 0.35, length(input.local)));
    return float4(lerp(1.0, soot, burnt * cover), 1.0);
}

// Added on top while the wreck is hot: flecks of melted metal in the soot and the glow it throws on the ground.
float4 EmberPS(ScorchVertex input) : SV_Target
{
    const float heat = input.wreck.x;
    const float seed = input.wreck.z;
    const float radius = input.wreck.w;
    const float away = length(input.local);
    const float2 world = input.local * radius;
    const float burnt = ScorchAt(input.local, seed, radius);
    // small splashes, drawn a little outwards, each cooling at its own pace from its rim in
    const float2 way = input.local / max(away, 0.001);
    const float2 drawn = world * 2.6 - way * dot(world, way) * 1.2;
    const float splash = Cloud(drawn, seed * 97.0);
    const float hold = Noise(world * 1.7 + 70.0, seed * 19.0);
    const float hot = saturate(heat * 1.5 - 0.6 * hold - 0.2 * away);
    const float level = 0.74 - 0.05 * hot;
    const float deep = saturate((splash - level) / 0.09);
    // a dark crust that cracks: bright only in the seams and where the splash is deep
    const float crust = Cloud(world * 7.0, seed * 23.0 + 3.0);
    const float seam = smoothstep(0.09, 0.0, abs(crust - 0.5));
    const float skin = saturate(0.16 + seam * 0.8 + smoothstep(0.5, 1.0, deep * hot) * 0.7);
    const float melt = smoothstep(0.0, 0.5, deep) * hot * smoothstep(1.7, 0.9, away) * skin;
    const float3 colour = lerp(float3(0.7, 0.05, 0.004), float3(1.0, 0.45, 0.09), saturate(deep * hot * skin * 1.8 - 0.2));
    const float3 thrown = float3(1.0, 0.32, 0.06) * 0.10 * heat * heat * smoothstep(1.9, 0.6, away) * (0.4 + 0.6 * burnt);
    return float4(colour * melt * 1.9 + thrown, 1.0);
}

struct PieceVertex
{
    float4 position : SV_Position;
    float3 fromEye : TEXCOORD0;
    float3 local : TEXCOORD1;               // on the piece, -1..1
    nointerpolation float3 piece : TEXCOORD2; // heat, seed, relative half length
};

// A torn piece of plate: a thin bent bar whose corners are pulled about, lying on the ground.
PieceVertex PieceVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    // The two bent top faces come first. At a distance we submit just these same twelve vertices.
    static const uint3 kQuad[10] = { // corners: x step 0..2, y 0..1, z 0..1, packed as x + 3y + 6z; a, then a's two neighbours
        uint3(3, 9, 4), uint3(4, 10, 5), uint3(0, 1, 6), uint3(1, 2, 7), uint3(0, 3, 1), uint3(1, 4, 2),
        uint3(6, 7, 9), uint3(7, 8, 10), uint3(0, 6, 3), uint3(2, 5, 8)};
    const Wreck wreck = Wrecks[(uint)Field.w + instance / PIECES_PER_GROUP];
    const uint number = instance % PIECES_PER_GROUP;
    PieceVertex result;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    result.fromEye = 0.0;
    result.local = 0.0;
    result.piece = 0.0;
    const float own = Hash(float3(number, wreck.seed * 173.0, 3.0));
    const float4 pick = float4(Hash(float3(number, wreck.seed * 91.0, 5.0)), Hash(float3(number, wreck.seed * 57.0, 7.0)),
                               Hash(float3(number, wreck.seed * 131.0, 9.0)), Hash(float3(number, wreck.seed * 37.0, 11.0)));
    const float size = wreck.shape.w * lerp(0.74, 1.0, pick.x);
    const float large = size / Ground.y;
    // Scatter along the hull's own axes, leaving the heaviest plates near the sides.
    float2 way;
    sincos(wreck.seed * 6.2831853 + (float)number * 2.399963 + (pick.y - 0.5) * 1.25, way.y, way.x);
    const float2 offset = way * wreck.shape.xy * (lerp(1.23, 1.98, pick.z) - 0.17 * large);
    float2 axis;
    sincos(wreck.shape.z, axis.y, axis.x);
    const float2 xz = wreck.at + axis * offset.x + float2(-axis.y, axis.x) * offset.y;
    const float3 centre = float3(xz.x, FieldHeightAt(xz, Field), xz.y);
    // All vertices must pass the same distance test or a triangle can stretch to the rejected position.
    const float pixels = size * Eye.w / max(length(centre - Eye.xyz), 0.001);
    if (pixels <= Ground.z) {
        return result;
    }
    const float visibleSize = size * smoothstep(Ground.z, 1.65 * Ground.z, pixels);
    const uint3 quad = kQuad[vertex / 6];
    const uint corner = vertex % 6;
    const uint fourth = quad.y + quad.z - quad.x;
    const uint index = corner == 0 ? quad.x : (corner == 1 || corner == 4 ? quad.y : (corner == 2 || corner == 3 ? quad.z : fourth));
    const float3 step = float3(index % 3, (index / 3) % 2, index / 6);
    float3 local = step * float3(1.0, 2.0, 2.0) - 1.0;
    result.local = local;
    const float3 pull = float3(Hash(float3(index, own * 71.0, 1.0)), Hash(float3(index, own * 83.0, 2.0)), Hash(float3(index, own * 59.0, 4.0))) - 0.5;
    // Thin strips and bent plates, with a torn end. Keep the middle low enough to touch the ground.
    float3 shape = local * float3(1.0, 0.07 + 0.07 * pick.w, lerp(0.25, 0.67, pick.y)) + pull * float3(0.45, 0.09, 0.36);
    // Taper one end and shear one corner back, keeping the top and sides joined.
    const float tip = max(local.x, 0.0);
    shape.z *= 1.0 - tip * (0.10 + 0.45 * own);
    shape.x -= 0.48 * tip * max(0.0, local.z * (pick.w * 2.0 - 1.0));
    shape.y += abs(local.x) * (pick.z - 0.28) * 0.4 + shape.z * (pick.w - 0.5) * 0.65;
    float2 r;
    sincos(own * 6.2831853, r.y, r.x);
    shape = float3(shape.x * r.x - shape.z * r.y, shape.y + 0.07, shape.x * r.y + shape.z * r.x);
    const float3 world = centre + shape * visibleSize;
    result.position = mul(float4(world, 1.0), ViewProjection);
    result.fromEye = world - Eye.xyz;
    result.piece = float3(saturate(wreck.heat * 1.7 - 0.7 - 0.35 * (1.0 - large) * own), own, large);
    return result;
}

float4 PiecePS(PieceVertex input) : SV_Target
{
    float3 normal = normalize(cross(ddx(input.fromEye), ddy(input.fromEye)));
    const float3 toEye = -normalize(input.fromEye);
    normal = dot(normal, toEye) < 0.0 ? -normal : normal;
    const float seed = input.piece.y;
    // Wider patches of exposed metal and short streaks along the tear. Keep contrast in shadow.
    const float2 p = input.local.xz + seed * 31.0;
    const float worn = Noise(p * 1.9 + input.local.y, 5.0) * 0.65 + Noise(p * float2(3.0, 9.0), 9.0) * 0.35;
    // A small chip exposes proportionally more bare metal than a broad panel.
    const float rim = max(input.local.x, abs(input.local.z) * 0.88);
    const float edge = smoothstep(0.48 + 0.20 * input.piece.z, 1.0, rim) * smoothstep(0.22, 0.65, worn);
    const float3 steel = lerp(float3(0.20, 0.22, 0.24), float3(0.24, 0.21, 0.18), seed);
    float3 albedo = lerp(float3(0.043, 0.042, 0.04), steel, smoothstep(0.22, 0.72, worn));
    albedo = lerp(albedo, float3(0.35, 0.37, 0.39), edge);
    const float sun = SunAt(int2(input.position.xy), ViewRect, Sun.w);
    const float3 light = SkyLight.rgb * (0.7 + 0.3 * normal.y) + SunLight.rgb * (sun * saturate(dot(normal, Sun.xyz)));
    const float shine = pow(saturate(dot(normal, normalize(Sun.xyz + toEye))), 14.0) * sun * edge;
    float3 colour = albedo * light + SunLight.rgb * shine * 0.14;
    // glows from one torn end inwards
    const float hot = saturate(input.piece.x * 1.6 - (1.0 - input.local.x) * 0.45 - worn * 0.4);
    colour += lerp(float3(0.7, 0.05, 0.005), float3(1.0, 0.5, 0.12), saturate(hot * 1.4 - 0.3)) * hot * 1.6;
    return float4(colour, 1.0);
}
)hlsl";
} // namespace moho
