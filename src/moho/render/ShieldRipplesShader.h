// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// HLSL for ShieldRipples: each dome with a wave on it is drawn once more as a ball of light, added to the frame. A wave
// is one ring that runs along the surface from where it started, with a trough behind it that gives no light; the
// heights of all waves at a pixel are added before anything is lit, so rings that cross are brighter there and a ring
// in another's trough is dark, as on water. The other looks (ren_ShieldRipples) run as discharges: thin arcs that
// writhe over the surface where a wave passes, a front that is a bolt itself, or bolts that run out from the hit.

namespace moho
{
  inline constexpr char kShieldRipplesShaderSource[] = R"hlsl(
cbuffer ShieldRippleConstants : register(b0)
{
    row_major float4x4 ViewProjection; // world to clip
    float4 Eye;                        // camera position, then the water's level
    float4 Grid;                       // a ball's cells around and down, how bright the waves are, how much of
                                       // the picture behind them their own light covers (EffectCover.h)
};

struct Dome
{
    float4 place; // its middle, then its radius
    float4 tint;  // the colour of its waves, then its first wave in Waves
    float4 more;  // how many waves it has, their look (RippleLook), the seconds the arcs move by
};

struct Wave
{
    float4 from;  // where it starts, a direction from the dome's middle; then its age in seconds
    float4 shape; // strength, speed along the surface, its length (the ring and the trough behind it), seconds it lasts
};

StructuredBuffer<Dome> Domes : register(t0);
StructuredBuffer<Wave> Waves : register(t1);

struct RippleVertex
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    nointerpolation float dome : TEXCOORD1;
};

RippleVertex RippleVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const uint2 kCorner[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint around = (uint)Grid.x;
    const uint quad = vertex / 6;
    const uint2 cell = uint2(quad % around, quad / around) + kCorner[vertex % 6];
    const float turn = 6.2831853 * (float)cell.x / Grid.x;
    const float tilt = 3.14159265 * (float)cell.y / Grid.y;
    const float3 outwards = float3(sin(tilt) * cos(turn), cos(tilt), sin(tilt) * sin(turn));
    const Dome dome = Domes[instance];
    RippleVertex result;
    result.world = dome.place.xyz + outwards * dome.place.w;
    // The game fills the depth buffer with the dome's own surface, so the ball is drawn a little towards the camera:
    // at the dome's radius its flat cells and the dome's would hide each other in patches.
    const float3 towards = Eye.xyz - result.world;
    const float3 lifted = result.world + towards * ((0.02 * dome.place.w + 0.1) / max(length(towards), 1.0));
    result.position = mul(float4(lifted, 1.0), ViewProjection);
    result.dome = (float)instance;
    return result;
}

// What is left of a wave's strength at `angle` round the ball from its start.
float Left(Wave wave, float angle)
{
    // a ring thins as it widens and gathers again on the far side of the ball
    const float gathered = 0.55 + 0.45 / sqrt(max(sin(angle), 0.12));
    const float left = wave.shape.w - wave.from.w;
    return wave.shape.x * gathered * exp(-1.4 * wave.from.w / wave.shape.w) * saturate(left / (0.25 * wave.shape.w));
}

// One wave's height at `along` (the way along the surface from its start) on a ball where that is `angle` round.
float WaveHeight(Wave wave, float along, float angle)
{
    const float behind = wave.from.w * wave.shape.y - along; // how far the front is past this point
    // one ring: its crest takes the first half of the wave's length, a trough half as deep the rest; flat beyond both
    const float through = saturate(behind / wave.shape.z);
    const float ring = sin(6.2831853 * through) * (through < 0.5 ? 1.0 : 0.5);
    return ring * Left(wave, angle);
}

float3 Scatter(float3 cell)
{
    float3 v = frac(cell * float3(0.1031, 0.1030, 0.0973));
    v += dot(v, v.yxz + 33.33);
    return frac((v.xxy + v.yxx) * v.zyx) * 2.0 - 1.0;
}

// Three values between -1 and 1 that run on evenly from cell to cell. With `bent` 0 they run straight between the cells,
// so a line along them has the kinks of a spark; with 1 they are smooth.
float3 Drift(float3 at, float bent)
{
    const float3 cell = floor(at);
    const float3 part = at - cell;
    const float3 share = lerp(part, part * part * (3.0 - 2.0 * part), bent);
    const float3 low = lerp(lerp(Scatter(cell), Scatter(cell + float3(1, 0, 0)), share.x),
        lerp(Scatter(cell + float3(0, 1, 0)), Scatter(cell + float3(1, 1, 0)), share.x), share.y);
    const float3 high = lerp(lerp(Scatter(cell + float3(0, 0, 1)), Scatter(cell + float3(1, 0, 1)), share.x),
        lerp(Scatter(cell + float3(0, 1, 1)), Scatter(cell + float3(1, 1, 1)), share.x), share.y);
    return lerp(low, high, share.z);
}

// An arc's light `off` world units from its middle: x its thin core, y the glow round it. An arc thinner than a pixel
// (`pixel` world units) is drawn a pixel wide and that much weaker, so it does not sparkle from afar.
float2 ArcLight(float off, float width, float pixel)
{
    const float drawn = max(width, 0.75 * pixel);
    const float wide = max(5.0 * width, 1.5 * pixel);
    return float2(exp(-off * off / (drawn * drawn)) * width / drawn,
        0.35 * exp(-off / wide) * 5.0 * width / wide);
}

static const float kLookArcs = 1.0;  // arcs all over the ring
static const float kLookFront = 2.0; // the front is one bolt, with arcs behind it
static const float kLookBolts = 3.0; // bolts that run out from the hit
static const float kLookSolid = 4.0; // a ring of light

// The light of a dome's waves as discharges at `at` on a ball of radius `radius`: x the arcs' cores, y the glow.
float2 Discharges(Dome dome, float3 outwards, float pixel)
{
    const float radius = dome.place.w;
    const float look = dome.more.y;
    const float cell = 0.2 * radius + 1.2;       // world units from arc to arc
    const float width = 0.0045 * radius + 0.045; // of an arc's core
    const float3 place = outwards * radius / cell;
    const float time = dome.more.z;
    const float3 kink = Drift(place * 2.3 + float3(0.0, 2.6 * time, 0.0), 0.0);
    const float3 fine = Drift(place * 6.1 - float3(3.9 * time, 0.0, 0.0), 0.0);
    const float3 jag = 0.30 * kink + 0.10 * fine;
    // the arcs are where two slow fields pass zero, bent by the kinks; about 1.2 is how fast a field changes in a cell
    const float3 field = Drift(place + jag + float3(0.0, 0.0, 0.45 * time), 1.0);
    const float2 web = ArcLight(abs(field.x) * cell / 1.2, width, pixel) +
        0.6 * ArcLight(abs(field.y) * cell / 1.2, 0.7 * width, pixel);
    // here and there an arc goes out and comes back
    const float lit = saturate(0.75 + 1.6 * field.z + 0.9 * kink.x);

    float2 light = 0.0;
    const uint first = (uint)dome.tint.w;
    const uint count = (uint)dome.more.x;
    [loop]
    for (uint i = 0; i < count; ++i) {
        const Wave wave = Waves[first + i];
        const float turn = clamp(dot(outwards, wave.from.xyz), -1.0, 1.0);
        const float angle = acos(turn);
        const float behind = wave.from.w * wave.shape.y - angle * radius; // how far the front is past this point
        // the arcs reach out of the ring here and there, so it has no even edge
        const float through = (behind + cell * jag.y) / wave.shape.z;
        const float strength = Left(wave, angle);
        if (look == kLookFront) {
            const float rim = behind + 1.3 * cell * jag.x + 0.4 * cell * jag.y;
            const float second = rim - 0.35 * cell * (1.0 + 1.5 * jag.z);
            const float trail = saturate(4.0 * through) * exp(-3.5 * max(through, 0.0));
            light += strength * (1.1 * ArcLight(abs(rim), 1.25 * width, pixel) +
                0.4 * ArcLight(abs(second), 0.7 * width, pixel) + 0.55 * trail * lit * web);
        } else if (look == kLookBolts) {
            // the way round the hit, in an even number of bolts so it closes
            const float3 side = normalize(abs(wave.from.y) < 0.9 ? cross(wave.from.xyz, float3(0, 1, 0))
                                                                 : cross(wave.from.xyz, float3(1, 0, 0)));
            const float3 up = cross(wave.from.xyz, side);
            const float bolts = 9.0;
            const float way = bolts * (atan2(dot(outwards, up), dot(outwards, side)) / 6.2831853 + 0.5);
            const float ring = max(radius * sin(angle), 0.05);
            const float apart = 6.2831853 * ring / bolts; // world units from bolt to bolt
            // a bolt strays as far as a good part of the way to the next, and little where they all start
            const float strayed = way + min(0.9, 0.9 * cell / apart) * (0.9 * jag.x + 0.5 * jag.y) * 1.6;
            const float number = floor(strayed);
            const float reach = 0.5 + 0.5 * Scatter(float3(fmod(number + bolts, bolts), (float)(first + i), 7.0)).x;
            const float off = abs(strayed - number - 0.5) * apart;
            const float trailing = wave.shape.z * (1.0 + 0.8 * reach);
            const float head = saturate((behind - (1.0 - reach) * 0.5 * wave.shape.z) / (0.3 * cell));
            const float body = head * exp(-2.2 * max(behind, 0.0) / trailing);
            const float trail = saturate(4.0 * through) * exp(-4.0 * max(through, 0.0));
            light += strength * ((2.0 * body) * ArcLight(off, 1.3 * width, pixel) + 0.9 * trail * lit * web);
        } else {
            // soon up at the front, slowly down behind it
            const float passing = saturate(7.0 * through) * exp(-1.7 * max(through, 0.0));
            light += strength * passing * (0.7 + 2.3 * lit) * web;
        }
    }
    // under steady fire many waves run at once: each then adds less, so the dome crackles and is not covered
    return light * rsqrt(1.0 + 0.35 * max((float)count - 1.0, 0.0));
}

float4 RipplePS(RippleVertex input) : SV_Target
{
    const Dome dome = Domes[(uint)input.dome];
    const float3 outwards = normalize(input.world - dome.place.xyz);
    const float3 at = dome.place.xyz + outwards * dome.place.w;
    const float pixel = max(length(ddx(at)), length(ddy(at)));
    const uint first = (uint)dome.tint.w;
    const uint count = (uint)dome.more.x;
    float height = 0.0;
    float flash = 0.0;
    [loop]
    for (uint i = 0; i < count; ++i) {
        const Wave wave = Waves[first + i];
        const float angle = acos(clamp(dot(outwards, wave.from.xyz), -1.0, 1.0));
        const float along = angle * dome.place.w;
        height += WaveHeight(wave, along, angle);
        const float close = along / (0.12 * dome.place.w + 0.4);
        flash += wave.shape.x * exp(-close * close) * exp(-wave.from.w / 0.3);
    }
    // under steady fire many waves run at once: each then adds less, so the dome ripples and does not turn into stripes
    height *= rsqrt(1.0 + 0.35 * max((float)count - 1.0, 0.0));
    // only what stands above the surface lights up; crests that cross are brighter, up to a limit
    const float crest = 1.0 - exp(-1.5 * max(height, 0.0));
    const bool solid = dome.more.y == kLookSolid;
    // behind the arcs a wave is only a hint of light
    const float glow = crest * (0.45 + 0.75 * crest) * (solid ? 1.0 : 0.09);
    const float3 toEye = Eye.xyz - at;
    const float away = length(toEye);
    const float facing = dot(outwards, toEye / max(away, 0.001));
    const float edge = 1.0 - abs(facing);
    // The far side shows through, dimmer. From inside a dome its whole surface is the far side and fills the view,
    // and a wave passing close to the camera would cover the screen: fainter there, and gone right at the camera.
    const float inside = saturate((dome.place.w - length(Eye.xyz - dome.place.xyz)) / (0.15 * dome.place.w));
    const float seen = (1.0 + 0.6 * edge * edge) * (facing < 0.0 ? lerp(0.55, 0.3, inside) : 1.0) *
        saturate(away / (0.6 * dome.place.w + 3.0));
    float3 colour = dome.tint.rgb * glow * seen;
    colour += lerp(dome.tint.rgb, 1.0, 0.5) * (0.35 * min(flash, 1.2) * seen + 0.2 * glow * glow);
    [branch]
    if (!solid) {
        const float2 arcs = 1.0 - exp(-1.6 * Discharges(dome, outwards, pixel));
        colour += seen * (dome.tint.rgb * (1.1 * arcs.y + 0.5 * arcs.x) + lerp(dome.tint.rgb, 1.0, 0.6) * 0.95 * arcs.x);
    }
    colour *= saturate(1.0 - (Eye.w - at.y) * 0.6); // under water it is soon gone
    colour *= Grid.z;
    return float4(colour, saturate(Grid.w * max(colour.r, max(colour.g, colour.b))));
}
)hlsl";
} // namespace moho
