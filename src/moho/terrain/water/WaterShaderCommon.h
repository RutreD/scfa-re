// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * HLSL shared by the water simulation shader (compute), the patched water effect (pixel) and the headless lab
 * (tools/watersimlab), so that the lab renders the foam with the very code of the game. Plain HLSL: no effect-file
 * syntax, no samplers.
 */
namespace moho::water
{
  /**
   * Hash-based value noise: smooth, no texture, no repeat within 887 cells (a sum of sines shows as regular chevrons).
   * The hash counts in whole numbers under 2^22, exact however a driver rounds or fuses them. One that is not gives
   * other numbers whenever the driver compiles the shader anew, and the pattern jumps.
   */
  constexpr char kWaterNoiseHlsl[] = R"HLSL(
// x modulo 887, for a whole x under 2^22
float4 ScfaWhole(float4 x)
{
    return x - 887.0 * floor((x + 0.5) * (1.0 / 887.0));
}

// A random number, 0 .. 1, for each corner of the cell at a whole `f`: (0, 0), (1, 0), (0, 1), (1, 1). The 13 keeps
// neighbours along y apart: without it their numbers change slowly in places and show as streaks.
float4 ScfaNoiseCorners(float2 f)
{
    float4 c = ScfaWhole(f.xyxy * float4(1.0, 13.0, 1.0, 13.0));
    c.zw += float2(1.0, 13.0);
    float2 x = ScfaWhole((c * c).xzxz).xy;
    x = ScfaWhole((x * c.xz).xyxy).xy;
    float4 h = x.xyxy + c.yyww;
    return (ScfaWhole(h * h + x.xyxy) + 0.5) * (1.0 / 887.0);
}

// The same for a triangle's corners: (0, 0), `mid` and (1, 1). A third of the work, but it repeats after 29 cells, so
// only for what covers a few of them, such as the water along a hull.
float3 ScfaTriangleCorners(float2 f, float2 mid)
{
    float3 t = ScfaWhole((f.x + 48.0 * f.y).xxxx).xyz + float3(0.0, mid.x + 48.0 * mid.y, 49.0);
    float3 h = ScfaWhole((t * t).xyzz).xyz;
    return (ScfaWhole((h * t).xyzz).xyz + 0.5) * (1.0 / 887.0);
}

// 0 .. 1, smooth
float ScfaNoise2(float2 p)
{
    float2 f = floor(p);
    float2 u = p - f;
    u = u * u * (3.0 - 2.0 * u);
    float4 h = ScfaNoiseCorners(f);
    return lerp(lerp(h.x, h.y, u.x), lerp(h.z, h.w, u.x), u.y);
}
)HLSL";

  /**
   * Gradient noise (Perlin): -0.5 .. 0.5 around 0.5 after the shift, and unlike the value noise above it has no lattice
   * aligned look: used with a turned domain it is what the foam is made of (value noise ridges run along the lattice
   * and the foam showed them as a grid).
   */
  constexpr char kWaterGradientNoiseHlsl[] = R"HLSL(
// 0 .. 1 (about 0.1 .. 0.9), smooth, C2
float ScfaGradNoise(float2 p)
{
    float2 f = floor(p);
    float2 u = p - f;
    float2 q = u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
    // the slopes of the corners, all round a square on its tip: as good as a circle here, without a sine
    float4 a = 4.0 * ScfaNoiseCorners(f) - 2.0;
    float4 g = (1.0 - abs(a)) * (u.x - float4(0.0, 1.0, 0.0, 1.0)) +
        max(1.0 - abs(a - 1.0), -2.0 - a) * (u.y - float4(0.0, 0.0, 1.0, 1.0));
    return saturate(0.5 + 1.347 * lerp(lerp(g.x, g.y, q.x), lerp(g.z, g.w, q.x), q.y));
}

// the domain turned by 33 degrees: the next octave of a sum must not share the axes of the last
float2 ScfaTurn(float2 p)
{
    return float2(0.8387 * p.x - 0.5446 * p.y, 0.5446 * p.x + 0.8387 * p.y);
}
)HLSL";

  /**
   * The foam field follows the water. Break it into patches at fixed world scales: changing the size of a bubble
   * with the footprint of a pixel makes the whole pattern slide over the surface as the camera moves.
   */
  constexpr char kWaterFoamLookHlsl[] = R"HLSL(
// Fade an octave to its mean before its features get smaller than a few pixels.
float ScfaFoamGrain(float2 p, float frequency, float footprint)
{
    float visible = 1.0 - smoothstep(0.30, 0.95, footprint * frequency);
    float grain = 0.0;
    [branch] if (visible > 0.0)
    {
        grain = visible * (ScfaGradNoise(p * frequency) - 0.5);
    }
    return grain;
}

float ScfaFoamAmount(float foam, float2 xz, float sumA)
{
    float pix = max(fwidth(xz.x), fwidth(xz.y));
    float amount = 0.0;
    [branch] if (foam >= 0.01)
    {
        // The moving crest texture breaks up the edge, but cannot make foam where the simulation has none.
        float density = saturate(foam * (1.65 + 0.25 * saturate(sumA * 0.5)) / (1.0 + 1.15 * foam));
        float2 p = ScfaTurn(xz);
        float2 curl = float2(ScfaFoamGrain(p, 0.85, pix), ScfaFoamGrain(p + float2(7.1, 4.3), 0.85, pix));
        float2 q = p + 0.34 * curl;
        float clumps = ScfaFoamGrain(q, 1.35, pix);
        float threads = ScfaFoamGrain(ScfaTurn(q), 4.1, pix);
        float spray = ScfaFoamGrain(ScfaTurn(p - 0.11 * curl), 9.0, pix);
        float bubbles = ScfaFoamGrain(q, 19.0, pix);

        // Dense wash hangs together as streaky clumps; as it thins it turns into a milky, streaked veil. The fine spray
        // and bubble octaves only roughen it: strong, they made every patch a field of hard white flecks.
        float broken = density + 0.44 * clumps + 0.62 * threads + 0.3 * spray + 0.2 * bubbles;
        float patches = smoothstep(0.4, 1.25, broken);
        float veil = 0.3 * density * saturate(0.75 + threads);
        amount = lerp(veil, 0.62, patches) * smoothstep(0.01, 0.62, density);
    }
    return amount;
}
)HLSL";
} // namespace moho::water
