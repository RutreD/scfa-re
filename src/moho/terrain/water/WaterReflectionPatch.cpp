// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/WaterReflectionPatch.h"

#include <cstddef>
#include <string_view>
#include <utility>

#include "moho/render/ExactNoise.h"

/**
 * The text of the water pixel shader's reflection, thickness, caustic, sheen and shadow additions
 * (docs/graphics/WATER_REFLECTIONS.md). Pure text in, text out; the engine side that fills the parameters is
 * WaterReflections.cpp.
 */
namespace moho::water
{
  namespace
  {
    constexpr const char* kDeclarations = R"HLSL(
// ---- FAF water reflections (WaterReflectionPatch.cpp, docs/graphics/WATER_REFLECTIONS.md): screen-space reflections of the scene -------------
texture waterSceneDepth;
sampler2D waterSceneDepthSampler = sampler_state
{
    Texture   = (waterSceneDepth);
    MipFilter = NONE;
    MinFilter = POINT;
    MagFilter = POINT;
    AddressU  = CLAMP;
    AddressV  = CLAMP;
};
float4 waterSsrParams;    // x: steps of the march (0: off), y: the longest ray in world units, zw: the size of the depth buffer in pixels
float4 waterSsrParams2;   // x: how much the hits replace the reflection, y: 1 = show the hits, z: how much of the normal's tilt the marched ray keeps, w: 1 = the scene depth copy is bound (the traced reflections check their hits against it)

float4 waterLook;         // x: how much of the units and the land the water mirrors from above too (0: only what the angle gives), y: size of the waves, z: their steepness, w: how dark units under deep water show

// The distance along the view axis of a depth value (the engine's projection is right handed: Projection[2][3] is -1, the eye z is negative).
float ScfaWaterViewZ(float depth)
{
    return -Projection[3][2] / (depth * Projection[2][3] - Projection[2][2]);
}

float2 ScfaWaterScreen(float4 clip)
{
    return clip.xy / clip.w * ViewportScaleOffset.xy + ViewportScaleOffset.zw;
}

float ScfaWaterSceneZ(float2 uv)
{
    return ScfaWaterViewZ(tex2Dlod(waterSceneDepthSampler, float4(uv, 0.0, 0.0)).x);
}

float4 waterAbsorbParams; // w: how far the Fresnel and the sky tint are moved from the shipped look (0..1); x: 0 = the baked depth map, 1 = the real depth, 2 = the real depth and colour extinction, y: the depth in world units of 63 percent tint

// The sun shadow map (the one the terrain and the meshes read), on the water plane. 1 = lit. The texture is named ShadowTexture on purpose:
// that is the name by which the effect layer knows a lighting shadow lookup (scfa/gal/effects/ShadowCascades.h), so with ren_ShadowCascades
// on the lookup below goes through the cascade atlas like the terrain's and the meshes' do, and outside the tiles it reads "lit".
float4x4 waterShadowMatrix;
texture ShadowTexture;
sampler2D waterShadowSampler = sampler_state
{
    Texture   = (ShadowTexture);
    MipFilter = LINEAR;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    AddressU  = BORDER;
    AddressV  = BORDER;
    BorderColor = float4(1, 1, 1, 1);
};
float4 waterShadowParams; // x: how much the shade darkens the water (0: off), y: world units per depth unit of the shadow map, z: caster distance that still shades fully, w: distance over which it fades out

float ScfaWaterShadow(float3 position)
{
    if (waterShadowParams.x <= 0.0)
    {
        return 1.0;
    }
    float4 coord = mul(float4(position, 1.0), waterShadowMatrix);
    // the matrix gives clip space; the terrain's vertex shaders map it to texture space the same way (x right, y down), so does this
    coord.xy = float2(coord.x + coord.w, -coord.y + coord.w) * 0.5 / coord.w;
    coord.z /= coord.w;
    float4 texel = tex2Dlod(waterShadowSampler, float4(coord.xy, 0.0, 0.0));
    // The map stores the depth of the nearest caster (R) and the blurred shade (G) without knowing the receiver. A caster far up the sun ray from the
    // water (a tree on a hill, a cliff top) is not what shades the water next to it. Only casters within reach of the surface count, the way
    // the shadow of a tree on the shore or of a unit afloat falls on the water. The ground is a caster in the map too: the sea bed and the
    // land under the surface lie behind the water along the ray (negative gap, lit), the bank beside it casts as it should.
    float gap = (coord.z - texel.r) * waterShadowParams.y;
    float reach = (gap > 0.0) ? saturate(1.0 - (gap - waterShadowParams.z) / waterShadowParams.w) : 0.0;
    return lerp(1.0, texel.g, reach);
}

// The apparent size of a penumbra grows as the receiver leaves the hull.
// Filter the shadow before compositing the reflections. Water colour,
// whitecaps and the normal at the wet edge keep their local contrast.
float ScfaHullLight(float3 p, float extent, float close, float2 ripple)
{
    float c = ScfaWaterShadow(p);
    [branch] if (extent <= 0.001 || waterShadowParams.x <= 0.0) return c;
    float s = lerp(0.186,0.055,close);
    float3 shift=float3(ripple.x,0,ripple.y)*0.13;
    float3 u=float3(0.93,0,0.37)*s, v=float3(-0.37,0,0.93)*s;
    float3 q=p+shift;
    float shade = 0.14*c;
    shade += 0.128*(ScfaWaterShadow(q+u*0.56)+ScfaWaterShadow(q-u*0.56)
                   + ScfaWaterShadow(q+v*0.56)+ScfaWaterShadow(q-v*0.56));
    float3 a=(u+v)*0.803,b=(u-v)*0.803;
    shade += 0.087*(ScfaWaterShadow(q+a)+ScfaWaterShadow(q-a)
                   + ScfaWaterShadow(q+b)+ScfaWaterShadow(q-b));
    return lerp(c,lerp(1.0,shade,0.60+0.25*close),saturate(extent));
}

// What is left of the light in the water where its surface is in shade. The bed under clear, shallow water has a shadow
// of its own: with this one on top a unit that wades cast two.
float ScfaWaterShade(float lit, float depth)
{
    return lerp(1.0 - waterShadowParams.x * smoothstep(0.1, 0.6, depth), 1.0, lit);
}

// The debug views 10 to 13 of ren_WaterSSRDebug: what the shadow map holds at the water point (G, R, the distance to the caster, the coordinate).
float3 ScfaWaterShadowDebug(float3 position, float mode)
{
    float4 coord = mul(float4(position, 1.0), waterShadowMatrix);
    coord.xy = float2(coord.x + coord.w, -coord.y + coord.w) * 0.5 / coord.w;
    coord.z /= coord.w;
    float4 texel = tex2Dlod(waterShadowSampler, float4(coord.xy, 0.0, 0.0));
    float gap = (coord.z - texel.r) * waterShadowParams.y;
    if (mode < 10.5) { return float3(texel.g, texel.g, texel.g); }
    if (mode < 11.5) { return float3(texel.r, texel.r, texel.r); }
    if (mode < 12.5) { return float3(saturate(gap / 32.0), saturate(-gap / 32.0), 0.0); }
    return float3(frac(coord.xy), saturate(coord.z));
}

// ---- caustics on the sea bed (replaces the finite differences of the 2 unit normal map, which aliased and had nothing to do with the surface) ----
// The slope of the simulated surface at a world position and how far the simulation reaches there (x, z: slope, w: weight). Without the
// simulation (SCFA_WATER_SIM is defined by the patch only when the simulation patch is in the shader) the surface is treated as flat.
float3 ScfaCausticWaves(float2 xz)
{
#ifdef SCFA_WATER_SIM
    float4 r = ScfaWaterRipple(xz);
    return float3(r.x, r.y, r.w);
#else
    return float3(0.0, 0.0, 0.0);
#endif
}

)HLSL" SCFA_EXACT_NOISE_HLSL R"HLSL(
// ---- CAUSTIC WEB BEGIN (tools/watersimlab caustic compiles this text as it is, after ExactNoise.h) ----
// A smooth, bounded web of bright lines (an iterated warp of sines; no texture lookups, so nothing to alias but its own lines). One layer repeats
// every 10 units and evolves with `t` (radians of its slowest clock).
float ScfaCausticLayer(float2 xz, float t)
{
    const float tau = 6.28318530718;
    float2 p = fmod(xz * (tau / 14.0), tau) - 250.0;
    float2 i = p;
    float c = 1.0;
    [unroll] for (int n = 0; n < 5; ++n)
    {
        float tt = t * (1.0 - 3.5 / (float(n) + 1.0));
        i = p + float2(cos(tt - i.x) + sin(tt + i.y), sin(tt - i.y) + cos(tt + i.x));
        c += 1.0 / length(float2(p.x / (sin(i.x + tt) / 0.005), p.y / (cos(i.y + tt) / 0.005)));
    }
    c = 1.17 - pow(c / 5.0, 1.4);
    float c2 = c * c;
    return c2 * c * 2.03;
}

float ScfaCausticNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float4 h = ExactCorners(i);
    return lerp(lerp(h.x, h.y, f.x), lerp(h.z, h.w, f.x), f.y);
}

// Two layers of different scale and heading (1.37 times finer, turned by 37 degrees), the position warped by a slow noise: a single layer repeats
// every 10 units and the eye finds the tiles; two that do not fit, on a ground that is bent a little differently everywhere, do not. Mean 1.
float ScfaCausticWeb(float2 xz, float t)
{
    float2 warp = float2(ScfaCausticNoise(xz * 0.045 + 3.1), ScfaCausticNoise(xz * 0.045 + 17.3)) - 0.5;
    float2 a = xz + warp * 16.0;
    float2 b = float2(a.x * 0.8 - a.y * 0.6, a.x * 0.6 + a.y * 0.8) * 1.37 + float2(31.0, 17.0);
    float web = 0.5 * (ScfaCausticLayer(a, t) + ScfaCausticLayer(b, t * 0.71 + 3.0));
    return max(1.0 + 1.5 * (web - 1.0), 0.05);
}
// ---- CAUSTIC WEB END ----

// The debug views 6 to 9 of ren_WaterSSRDebug: the caustic factor, and the channels of the wave simulation at the point of the surface.
float3 ScfaWaterDebugView(float mode, float caustic, float2 xz)
{
    float3 view = float3(1.0, 1.0, 1.0) * saturate(0.5 * caustic);
#ifdef SCFA_WATER_SIM
    if (mode > 6.5)
    {
        float4 t = float4(0.0, 0.0, 0.0, 0.0);
        if (waterSimParams2.x > 0.5)
        {
            t = tex2Dlod(waterSimSampler, float4(xz * waterSimParams.x, 0.0, 0.0));
        }
        if (mode < 7.5)
        {
            float h = t.z * 4.0;
            view = h > 0.0 ? float3(saturate(h), 0.25 * saturate(h), 0.0) : float3(0.0, 0.25 * saturate(-h), saturate(-h));
        }
        else if (mode < 8.5)
        {
            view = float3(1.0, 1.0, 1.0) * saturate(t.w);
        }
        else
        {
            view = float3(saturate(abs(t.x) * 8.0), saturate(abs(t.y) * 8.0), 0.0);
        }
    }
#endif
    return view;
}

// The light the surface focuses on the bed point `bedXZ` under `depth` units of water. The sun ray that reaches the bed there entered the surface
// up-sun of it (shifted by the refracted sun direction times the depth), so the pattern is pinned to the surface and slides with the depth and the
// sun. The simulated waves act on it as they act on light: their slope displaces it (refraction), their curvature focuses it (a crest is a lens),
// and calm water gives a soft pattern, rough water a contrasty one. `footprint` is the size of a pixel on the surface: a web finer than that fades out.
float ScfaCaustic(float2 bedXZ, float depth, float footprint)
{
    float2 toSun = SunDirection.xz;
    toSun = SunDirection.y < 0.0 ? -toSun : toSun;
    float sinI = min(length(toSun), 0.98);
    float tanR = sinI / sqrt(1.7689 - sinI * sinI);
    float2 entry = bedXZ + (sinI > 0.001 ? toSun / sinI : float2(0.0, 0.0)) * (tanR * depth);

    float3 w = ScfaCausticWaves(entry);
    const float e = 1.0;
    float3 wx0 = ScfaCausticWaves(entry - float2(e, 0.0));
    float3 wx1 = ScfaCausticWaves(entry + float2(e, 0.0));
    float3 wz0 = ScfaCausticWaves(entry - float2(0.0, e));
    float3 wz1 = ScfaCausticWaves(entry + float2(0.0, e));
    float curvature = ((wx1.x - wx0.x) + (wz1.y - wz0.y)) / (2.0 * e);   // the Laplacian of the height: negative on a crest
    float shake = w.z * saturate(length(w.xy) * 4.0);                       // how steep the waves are here, 0 in calm water and outside the simulation

    // the waves shift the pattern (refraction), by at most a unit: the slope of a rough sea is noise and a long shift only jumbles the web
    float2 shift = w.xy * (w.z * depth * 1.2);
    shift *= min(1.0, 1.0 / max(length(shift), 1.0e-4));
    float2 pos = entry - shift;
    // `Time` counts game ticks (ten a second): an eighth of a radian a second (the slowest clock of the web) moves its fastest line about half a unit a second: the picture is a new one in ten seconds or so
    float web = ScfaCausticWeb(pos, Time * 0.0125);
    float focus = exp(clamp(-curvature * w.z * depth * 8.0, -0.8, 0.8));
    float contrast = 0.45 + 0.55 * shake;
    float caustic = lerp(1.0, web * focus, contrast);
    return lerp(1.0, caustic, saturate(1.5 - footprint * 1.5));
}

// The distance the view ray travels through the water before it meets what the scene drew at uv (0 when the scene is in front of the water).
float ScfaWaterPath(float2 uv, float surfaceZ, float eyeDistance)
{
    float sceneZ = ScfaWaterSceneZ(uv);
    if (!(sceneZ > 0.0))
    {
        sceneZ = 100000.0;                          // nothing drawn there: as deep as it gets
    }
    return max(sceneZ - surfaceZ, 0.0) * eyeDistance / max(surfaceZ, 0.01);
}

// The height of the bed (WaterReflections.cpp): what the scene drew above it stands on it or swims.
texture waterBed;
sampler2D waterBedSampler = sampler_state
{
    Texture   = (waterBed);
    MipFilter = NONE;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    AddressU  = CLAMP;
    AddressV  = CLAMP;
};
float4 waterBedParams;    // xy: texture coordinates a world unit, zw: those of the map's corner

// 1 where what the scene drew at `uv` stands above the bed (a unit, a wreck, a rock or a submarine) and below the surface.
// `ray`: the way from the eye through that pixel for a step of 1 in depth. Far terrain is drawn coarser than the bed is known.
float ScfaOverBed(float3 eye, float3 ray, float2 uv, float surfaceY)
{
    float sceneZ = ScfaWaterSceneZ(uv);
    float3 place = eye + ray * sceneZ;
    float bed = tex2Dlod(waterBedSampler, float4(place.xz * waterBedParams.xy + waterBedParams.zw, 0.0, 0.0)).x;
    float least = 0.5 + 0.006 * max(sceneZ - 100.0, 0.0);
    return sceneZ > 0.0 && place.y < surfaceY ? smoothstep(least, least + 0.9, place.y - bed) : 0.0;
}

// How much of a unit shows where the scene was read at `uv` (0..1): the deeper, the softer its outline and the fainter it is.
// `toEye` runs from the surface to the eye. Over its depth it changes by the same step from pixel to pixel all over the screen.
float ScfaStandsOnBed(float3 surface, float3 toEye, float surfaceZ, float deep, float2 uv, float2 screenPos)
{
    float3 ray = -toEye / max(surfaceZ, 0.01);
    float3 rayX = ddx(ray);
    float3 rayY = ddy(ray);
    float stands = 0.0;
    [branch] if (waterLook.w > 0.0)
    {
        float2 bent = (uv - screenPos) * waterSsrParams.zw;
        stands = ScfaOverBed(surface + toEye, ray + rayX * bent.x + rayY * bent.y, uv, surface.y);
        float spread = min(min(0.03 * deep, 0.6) / max(length(rayX) * surfaceZ, 0.0001), 48.0);    // pixels
        [branch] if (deep > 3.0 && spread > 0.6)
        {
            const float2 around[4] = { float2(0.38, 0.92), float2(0.92, -0.38), float2(-0.38, -0.92), float2(-0.92, 0.38) };
            for (int i = 0; i < 4; ++i)
            {
                float2 beside = bent + around[i] * spread;
                stands += ScfaOverBed(
                    surface + toEye, ray + rayX * beside.x + rayY * beside.y, screenPos + beside / waterSsrParams.zw, surface.y);
            }
            stands = saturate(stands * 0.4);    // whole from half of them on, or narrow arms and barrels would thin out
        }
        stands *= 0.6 + 0.4 * exp(-max(deep - 8.0, 0.0) / 12.0);
    }
    return stands;
}

// 1 for a sea or a lake, 0 for swamps, acid and lava: those maps let only a little of a glaring colour through, and keep their look.
float ScfaIsSea(float3 colour)
{
    return saturate(4.0 * (colour.b - max(colour.r, colour.g)) / max(colour.b, 0.001));
}

// What lies under `path` of water as it shows through it (waterAbsorbParams.x from 3 on): the light on its way down and up loses first the
// colours the water has least of, and the water's own colour takes their place, from the map's over the shallows to a darker one
// where no bed is seen. Clear at the waterline, closed in the deep, with no step between. A unit on a bed 8 units down
// still shows a third of its contrast.
// Seas are navy where they are deep and turquoise over a bed, by waterAbsorbParams.x above 3 (ren_WaterDepthHue): at 3
// the colour goes toward grey with depth instead.
// `stands` 0..1: a unit there. Its own colours are gone in the deep, so the water over it is darker: a shape one can still see.
float3 ScfaWaterByDepth(float3 below, float path, float vertical, float3 colour, float stands)
{
    float way = min(0.5 * (path + vertical), 1000.0) / waterAbsorbParams.y;
    float3 hue = saturate(colour / max(max(colour.r, max(colour.g, colour.b)), 0.001));
    float sea = (waterAbsorbParams.x - 3.0) * ScfaIsSea(colour);
    hue.g = lerp(hue.g, max(hue.g, 0.8), sea);
    float3 kept = exp(-way * (0.9 - 0.75 * hue));
    float3 grey = dot(colour, float3(0.2126, 0.7152, 0.0722)).xxx;
    float3 deep = lerp(lerp(grey, colour, 0.32) * 0.28, lerp(grey, colour, 0.8) * 0.16, sea);
    float3 shallow = lerp(lerp(grey, colour, 0.65) * 0.7, colour.b * float3(0.03, 0.37, 0.36), sea);
    float3 own = lerp(deep, shallow, exp(-0.6 * way));
    float open = exp(-0.55 * way);
    return lerp(own, below * kept, open) * (1.0 - waterLook.w * stands * (1.0 - open));
}

// The share of the reflection in what the water shows. Water seen from above mirrors 2 to 8 percent, which hides a ship's
// own image: with ren_WaterMirror what stands on or beside the water (`stands` 0..1) shows from there as well.
float ScfaMirrorShare(float share, float stands)
{
    return max(share, waterLook.x * saturate(stands));
}

// The march of ScfaWaterSSR below.
float4 ScfaWaterMarch(float3 position, float3 dir, float2 pixel)
{
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    float4x4 viewProjection = mul(WorldToView, Projection);
    float4 c0 = mul(float4(position, 1.0), viewProjection);
    float4 dc = mul(float4(dir, 0.0), viewProjection);
    if (c0.w < 0.5)
    {
        return result;
    }
    float len = waterSsrParams.y;
    if (dc.w < 0.0)
    {
        len = min(len, (c0.w - 0.5) / -dc.w);       // the ray ends in front of the camera plane
    }
    float4 c1 = c0 + dc * len;
    float k0 = 1.0 / c0.w;
    float k1 = 1.0 / c1.w;
    float2 s0 = ScfaWaterScreen(c0);
    float2 s1 = ScfaWaterScreen(c1);
    float2 delta = s1 - s0;
    float smax = 1.0;                               // the part of the ray that stays on the screen
    if (delta.x > 0.0001) { smax = min(smax, (1.0 - s0.x) / delta.x); }
    if (delta.x < -0.0001) { smax = min(smax, -s0.x / delta.x); }
    if (delta.y > 0.0001) { smax = min(smax, (1.0 - s0.y) / delta.y); }
    if (delta.y < -0.0001) { smax = min(smax, -s0.y / delta.y); }
    if (smax <= 0.0)
    {
        return result;
    }
    // A fixed, unrolled march with a latched hit: the dynamic loop with a break that stood here took the GPU down (a device hang with a page fault
    // in the water draw within a minute or two of play, on Direct3D 12; the same shader with the march skipped ran for good).
    float jitter = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    float sPrev = 0.0;
    float hit = -1.0;
    [unroll] for (int i = 0; i < 32; ++i)
    {
        float s = smax * (float(i) + jitter) / 32.0;
        float rayZ = 1.0 / lerp(k0, k1, s);
        float sceneZ = ScfaWaterSceneZ(lerp(s0, s1, s));
        float nextZ = 1.0 / lerp(k0, k1, s + smax / 32.0);
        float stride = abs(nextZ - rayZ);
        float gap = rayZ - sceneZ;
        bool open = hit < 0.0;
        bool found = open && gap > 0.0 && gap < stride * 2.0 + 0.3;   // the ray went behind what the scene drew, by less than a step: a hit, not an occluder
        sPrev = (open && !found) ? s : sPrev;
        hit = found ? s : hit;
    }
    if (hit < 0.0)
    {
        return result;
    }
    float lo = sPrev;
    float hi = hit;
    [unroll] for (int j = 0; j < 5; ++j)
    {
        float mid = 0.5 * (lo + hi);
        float midZ = 1.0 / lerp(k0, k1, mid);
        if (midZ > ScfaWaterSceneZ(lerp(s0, s1, mid))) { hi = mid; } else { lo = mid; }
    }
    float2 uv = lerp(s0, s1, hi);
    float2 edge = min(uv, 1.0 - uv);
    float confidence = saturate(min(edge.x, edge.y) * 10.0) * (1.0 - smoothstep(0.7, 1.0, hi / smax));
    result.rgb = tex2Dlod(RefractionSampler, float4(uv, 0.0, 0.0)).rgb;
    result.a = confidence;
    return result;
}

// rgb: the scene colour the reflected ray meets; a: how sure the hit is (0: nothing, use the sky and the mirrored units).
// `view` points from the surface to the camera. Seen from above, the reflected ray goes up past nearly everything and the Fresnel term leaves 8 to 11 %
// of what it meets, so the reflection fades in from 30 degrees over the surface down to 17 and the march (32 depth reads a pixel) runs only there.
// Measured on the usual game camera it changed 0.03 % of the pixels and cost up to 0.8 ms (TITAN RTX, 1920x1080).
// From above the ships on the water show by the mirrored units alone (ren_WaterMirror): a short march there looked the same
// and cost 2.3 ms (GTX 1060, 1920x1080).
float4 ScfaWaterSSR(float3 position, float3 view, float3 dir, float2 pixel)
{
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    float grazing = saturate((0.5 - view.y) * 5.0);
    [branch] if (waterSsrParams.x > 0.5 && dir.y > 0.02 && grazing > 0.0)
    {
        result = ScfaWaterMarch(position, dir, pixel);
        result.a *= grazing;
    }
    return result;
}

// The ray of a surface with the normal `normal`: the wave normal with its tilt scaled (ren_WaterSSRTilt).
float4 ScfaWaterReflection(float3 position, float3 view, float3 normal, float2 screenPos)
{
    float3 flatter = normalize(float3(normal.x * waterSsrParams2.z, normal.y, normal.z * waterSsrParams2.z));
    float4 hit = ScfaWaterSSR(position, view, reflect(-view, flatter), screenPos * waterSsrParams.zw);
    hit.a = saturate(hit.a * waterSsrParams2.x);
    return hit;
}

)HLSL";
  } // namespace

  ReflectionPatchResult PatchWaterReflections(
    std::string& source
  )
  {
    ReflectionPatchResult result;
    const auto count = [&](const std::string& needle) {
      std::size_t n = 0;
      for (std::size_t p = source.find(needle); p != std::string::npos; p = source.find(needle, p + needle.size())) {
        ++n;
      }
      return n;
    };
    const std::string shader = "float4 HighFidelityPS(";
    const std::string mixLine =
      "float3 reflections = lerp(skyReflection.rgb, unitReflections.rgb, saturate(unitReflections.a));";
    const std::string unitSun = "sunReflection *= (1 - saturate(unitReflections.a * 4));";
    const std::string sunAdd = "water += sunReflection;";
    const std::string refractOffset = "refractionPos -= sqrt(waterDepth) * refractionScale * N.xz * OneOverW;";
    const std::string tintLine = "refractedPixels.rgb = lerp(refractedPixels.rgb, waterColor, factor);";
    const std::string waterMix =
      "float3 water = lerp(refractedPixels, reflections, saturate(fresnel * skyreflectionAmount));";
    if (
      count(waterMix) != 1 || count(shader) != 1 || count(mixLine) != 1 || count(unitSun) != 1 || count(sunAdd) != 1 ||
      count(refractOffset) != 1 || count(tintLine) != 1 || source.contains("ScfaWaterSSR")
    ) {
      result.error = "HighFidelityPS, the reflection mix lines or the refraction lines not found exactly once";
      return result;
    }
    if (
      !source.contains("sampler RefractionSampler") || !source.contains("ViewportScaleOffset;") ||
      !source.contains("Projection;") || !source.contains("WorldToView;") || !source.contains("float waterDepth") ||
      !source.contains("mScreenPos")
    ) {
      result.error =
        "RefractionSampler, ViewportScaleOffset, Projection, WorldToView, waterDepth or mScreenPos not declared";
      return result;
    }
    std::string text = source;
    // Fresnel: the shipped term is F0 0.08 on the sharpened per-pixel normal. F0 of water is 0.02; the normal of a
    // rough sea reflects the sky as the average of its facets does, so the grazing angle is taken on a smoothed normal
    // (the per-pixel tilt is kept at 35 percent). The reflection of a sky that is grey or beige is tinted toward the
    // colour of the water, which it mixes with. All of it scales with waterAbsorbParams.w (the cvar ren_WaterSheen).
    const std::string fresnelLine = "float fresnel = FresnelSchlick(NDotV, 0.08);";
    if (text.find(fresnelLine) != std::string::npos && text.find(fresnelLine) == text.rfind(fresnelLine)) {
      text.replace(
        text.find(fresnelLine),
        fresnelLine.size(),
        "float fresnel = lerp(FresnelSchlick(NDotV, 0.08), FresnelSchlick(saturate(dot(viewVector, "
        "normalize(float3(N.x * 0.35, N.y, N.z * 0.35)))), 0.03), waterAbsorbParams.w);"
      );
    }
    // the later line first, so the earlier anchors stay valid: the extinction of the colours (before the tint toward
    // the deep colour)
    const std::size_t tintAt = text.find(tintLine);
    text.insert(
      tintAt,
      "float2 scfaSurfaceXZ = ViewPosition.xz - inV.mViewVec.xz;"
      "\n    float scfaFoot = length(ddx(scfaSurfaceXZ)) + length(ddy(scfaSurfaceXZ));"
      "\n    if (waterAbsorbParams.x > 1.5 && waterAbsorbParams.x < 2.5) { refractedPixels.rgb *= exp(-float3(1.0, "
      "0.4, 0.15) * scfaPath / "
      "(waterAbsorbParams.y * 4.0)); }"
      // Deep water, the map's baked shade and far water have no caustics to show: most of a map's water skips the web.
      "\n    float scfaVerticalDepth = scfaPath * abs(viewVector.y);"
      "\n    float scfaCausticAmount = waterAbsorbParams.x > 0.5 && scfaPath > 0.0 ? waterAbsorbParams.z * "
      "waterTexture.r * "
      "exp(-scfaVerticalDepth / (waterAbsorbParams.y * 0.5)) - 0.004 : 0.0;"
      "\n    [branch] if (scfaCausticAmount > 0.0 && scfaFoot < 1.0)"
      "\n    {"
      "\n        float3 scfaBed = ViewPosition - inV.mViewVec - viewVector * scfaPath;"
      "\n        scfaDebugCaustic = ScfaCaustic(scfaBed.xz, scfaVerticalDepth, scfaFoot);"
      "\n        refractedPixels.rgb *= 1.0 + scfaCausticAmount * (scfaDebugCaustic - 1.0);"
      "\n    }"
      "\n    "
    );
    text.replace(
      text.find(tintLine),
      tintLine.size(),
      "refractedPixels.rgb = waterAbsorbParams.x > 2.5 ? lerp(lerp(refractedPixels.rgb, waterColor, factor), "
      "ScfaWaterByDepth(refractedPixels.rgb, scfaPath, "
      "scfaVerticalDepth, waterColor, ScfaStandsOnBed(ViewPosition - inV.mViewVec, inV.mViewVec, "
      "scfaSurfaceZ, scfaPath * abs(viewVector.y), refractionPos, screenPos)), ScfaIsSea(waterColor)) : "
      "lerp(refractedPixels.rgb, waterColor, "
      "factor);"
    );
    // the sun glint is not seen where a scene hit is reflected: first the later line, so the earlier anchor stays valid
    const std::size_t sunAddAt = text.find(sunAdd);
    text.insert(
      sunAddAt + sunAdd.size(),
      "\n    if (waterSsrParams2.y > 0.5 && waterSsrParams2.y < 1.5) { water = lerp(float3(0.0, 0.0, 0.4), float3(1.0, "
      "0.0, 0.0), ssrHit.a); }"
      "\n    if (waterSsrParams2.y > 1.5 && waterSsrParams2.y < 2.5) { water = float3(scfaShadow, scfaShadow, "
      "waterShadowParams.x > 0.0 ? scfaShadow : 0.0); }"
      "\n    if (waterSsrParams2.y > 2.5 && waterSsrParams2.y < 3.5) { water = sunReflection; }"
      "\n    if (waterSsrParams2.y > 3.5 && waterSsrParams2.y < 4.5) { water = reflections * saturate(fresnel * "
      "skyreflectionAmount); }"
      "\n    if (waterSsrParams2.y > 4.5 && waterSsrParams2.y < 5.5) { water = float3(saturate(fresnel * "
      "skyreflectionAmount), 0.0, 0.0); }"
      "\n    if (waterSsrParams2.y > 5.5) { water = ScfaWaterDebugView(waterSsrParams2.y, scfaDebugCaustic, "
      "ViewPosition.xz - inV.mViewVec.xz); }"
      "\n    if (waterSsrParams2.y > 9.5) { water = ScfaWaterShadowDebug(ViewPosition - inV.mViewVec, "
      "waterSsrParams2.y); }"
    );
    const std::size_t unitSunAt = text.find(unitSun);
    text.insert(unitSunAt + unitSun.size(), "\n\tsunReflection *= (1.0 - ssrHit.a) * scfaShadow;");
    // the transmitted light is darker where a unit, a building or a tree shades the surface
    text.insert(text.find(waterMix), "refractedPixels.rgb *= ScfaWaterShade(scfaShadow, waterDepth);\n    ");
    text.replace(
      text.find(waterMix),
      waterMix.size(),
      "float3 water = lerp(refractedPixels, reflections, ScfaMirrorShare(saturate(fresnel * skyreflectionAmount), "
      "max(max(max(saturate(unitReflections.a), scfaShip), ssrHit.a), scfaTraced) * saturate(waterDepth * 8.0)));"
    );
    const std::size_t mixAt = text.find(mixLine);
    text.insert(
      mixAt + mixLine.size(),
      "\n    reflections *= lerp(float3(1.0, 1.0, 1.0), waterColor / max(max(waterColor.r, max(waterColor.g, "
      "waterColor.b)), 0.001), 0.3 * waterAbsorbParams.w);"
      "\n    float scfaShadow = ScfaWaterShadow(ViewPosition - inV.mViewVec);"
      "\n    float4 ssrHit = ScfaWaterReflection(ViewPosition - inV.mViewVec, viewVector, N, screenPos);"
      "\n    float scfaShip = waterLook.x > 0.0 ? saturate(unitReflections.a * 2.0) : 0.0;"
      "\n    reflections = lerp(lerp(reflections, ssrHit.rgb, ssrHit.a), unitReflections.rgb, scfaShip);"
    );
    // The thickness the view ray crosses replaces the baked depth: the map's waterLerp range, the refraction strength
    // and the tint keep their meaning (the depth stays 0..1). The first pass sizes the refraction offset, the second
    // reads the thickness where the refracted ray lands; a refracted pixel in front of the water plane (a unit, a
    // bridge, the shore) falls back to the straight view.
    const std::size_t offsetAt = text.find(refractOffset);
    text.insert(
      offsetAt + refractOffset.size(),
      "\n    if (waterAbsorbParams.x > 0.5)"
      "\n    {"
      "\n        if (ScfaWaterSceneZ(refractionPos) < scfaSurfaceZ - 0.05) { refractionPos = screenPos; }"
      "\n        scfaPath = ScfaWaterPath(refractionPos, scfaSurfaceZ, scfaEye);"
      "\n        waterDepth = 1.0 - exp(-scfaPath / waterAbsorbParams.y);"
      "\n    }"
    );
    text.insert(
      offsetAt,
      "float scfaTraced = 0.0;"
      "\n    float scfaSurfaceZ = inV.mScreenPos.w;"
      "\n    float scfaDebugCaustic = 1.0;"
      "\n    float scfaEye = length(inV.mViewVec);"
      "\n    float scfaPath = 0.0;"
      "\n    if (waterAbsorbParams.x > 0.5)"
      "\n    {"
      "\n        scfaPath = ScfaWaterPath(screenPos, scfaSurfaceZ, scfaEye);"
      "\n        waterDepth = 1.0 - exp(-scfaPath / waterAbsorbParams.y);"
      "\n    }"
      "\n    "
    );
    // the caustics follow the wave simulation when its patch is in the shader (ScfaWaterRipple is declared before the
    // pixel shader then)
    text.insert(
      text.find(shader),
      std::string(text.contains("float4 ScfaWaterRipple(") ? "#define SCFA_WATER_SIM 1\n" : "") + kDeclarations
    );
    if (text.contains("ScfaLift scfaLip")) {
      const std::string call = "ScfaWaterShadow(ViewPosition - inV.mViewVec)";
      if (const auto p = text.find(call); p != std::string::npos) {
        text.replace(
          p, call.size(), "ScfaHullLight(ViewPosition - inV.mViewVec,scfaLip.nearby,scfaLip.touch,scfaLip.slope)"
        );
      }
    }
    source = std::move(text);
    result.patched = true;
    return result;
  }

  ReflectionPatchResult PatchWaterDetailReflections(
    std::string& source
  )
  {
    ReflectionPatchResult result;
    std::string text = source;
    const auto replace = [&](const std::string_view anchor, const std::string_view replacement) {
      const std::size_t at = text.find(anchor);
      if (at == std::string::npos || text.find(anchor, at + anchor.size()) != std::string::npos) {
        result.error = "not found exactly once: " + std::string(anchor);
        return false;
      }
      text.replace(at, anchor.size(), replacement);
      return true;
    };
    constexpr std::string_view kMix =
      "float3 reflections = lerp(skyReflection.rgb, unitReflections.rgb, saturate(unitReflections.a));";
    if (text.contains("ScfaWaterReflection(")) {
      result.error = "already patched";
      return result;
    }
    // The detailed water keeps its own depth tint and its own caustics, whose strength follows ren_WaterCaustics (the
    // default 50 is the strength the file has): it takes the reflections of the scene and the shade of units, buildings
    // and trees. The debug views (ren_WaterSSRDebug) are in FAF's shader, which draws while one is on.
    if (
      !replace("float4 WaterHdPS(", "float4 WaterHdPS(") ||
      !replace(
        kMix,
        std::string(kMix) +
          "\n    const float scfaShadow = ScfaWaterShadow(worldPos);"
          "\n    const float4 ssrHit = ScfaWaterReflection(worldPos, viewVector, N, screenPos);"
          "\n    const float scfaShip = waterLook.x > 0.0 ? saturate(unitReflections.a * 2.0) : 0.0;"
          "\n    reflections = lerp(lerp(reflections, ssrHit.rgb, ssrHit.a), unitReflections.rgb, scfaShip);"
          "\n    refractedPixels.rgb *= ScfaWaterShade(scfaShadow, waterDepth);"
      ) ||
      !replace(
        "const float sunVisible = waterTexture.r * (1.0 - saturate(unitReflections.a * 4.0)) * step(0.0, L.y);",
        "const float sunVisible = waterTexture.r * (1.0 - saturate(unitReflections.a * 4.0)) * step(0.0, L.y) * "
        "(1.0 - ssrHit.a) * scfaShadow;"
      ) ||
      !replace(
        "const float strength = WaterHdCausticGain * shallow",
        "const float strength = WaterHdCausticGain * 4.0 * waterAbsorbParams.z * shallow"
      ) ||
      // With the look by depth, from the scene behind the surface: a hull or a submarine by its own depth, not the
      // bed's. A bent read that meets something in front of the water is taken back.
      !replace(
        "refractedPixels.rgb = lerp(refractedPixels.rgb, waterColor, tint);",
        "float scfaTraced = 0.0;"
        "\n    [branch] if (waterAbsorbParams.x > 2.5) {"
        "\n        const float scfaSurfaceZ = 1.0 / OneOverW;"
        "\n        float2 scfaBehind = refractionPos;"
        "\n        if (ScfaWaterSceneZ(scfaBehind) < scfaSurfaceZ - 0.05) {"
        "\n            scfaBehind = screenPos;"
        "\n            refractedPixels.rgb = backGroundPixels.rgb;"
        "\n        }"
        "\n        const float scfaPath = ScfaWaterPath(scfaBehind, scfaSurfaceZ, viewDistance);"
        "\n        refractedPixels.rgb = lerp(lerp(refractedPixels.rgb, waterColor, tint), "
        "ScfaWaterByDepth(refractedPixels.rgb, scfaPath, scfaPath * abs(viewVector.y), "
        "waterColor, ScfaStandsOnBed(worldPos, inV.mViewVec, scfaSurfaceZ, scfaPath * abs(viewVector.y), "
        "scfaBehind, screenPos)), ScfaIsSea(waterColor));"
        "\n    } else {"
        "\n        refractedPixels.rgb = lerp(refractedPixels.rgb, waterColor, tint);"
        "\n    }"
      ) ||
      !replace(
        "saturate(fresnel * skyAmount) * lerp(WaterHdClearReflection, 1.0, distant) * shoreReflection);",
        "ScfaMirrorShare(saturate(fresnel * skyAmount) * lerp(WaterHdClearReflection, 1.0, distant) * shoreReflection,"
        "\n            max(max(max(saturate(unitReflections.a), scfaShip), ssrHit.a), scfaTraced) * "
        "saturate(waterDepth * 8.0)));"
      ) ||
      // the size of the swell
      !replace(
        "const float4 slopes = WaterHdSwellSlopes;", "const float4 slopes = WaterHdSwellSlopes * waterLook.z;"
      ) ||
      !replace("perWave, 41.0,", "perWave, 41.0 * waterLook.y,") ||
      !replace("perWave, 26.0,", "perWave, 26.0 * waterLook.y,") ||
      !replace("perWave, 16.5,", "perWave, 16.5 * waterLook.y,") ||
      !replace("perWave, 6.6,", "perWave, 6.6 * waterLook.y,") ||
      !replace("if (WaterHdEnabled > 0.5) {", "if (WaterHdEnabled > 0.5 && waterSsrParams2.y < 0.5) {")
    ) {
      return result;
    }
    if (text.contains("ScfaLift scfaLip")) {
      const std::string call = "ScfaWaterShadow(worldPos)";
      if (const auto p = text.find(call); p != std::string::npos) {
        text.replace(p, call.size(), "ScfaHullLight(worldPos,scfaLip.nearby,scfaLip.touch,scfaLip.slope)");
      }
    }
    source = std::move(text);
    result.patched = true;
    return result;
  }
} // namespace moho::water
