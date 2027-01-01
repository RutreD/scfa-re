// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * These passes are appended to FAF's terrain.fx and primbatcher.fx only on Direct3D 9.
 */
namespace moho
{
  inline constexpr char kWeatherGroundSource[] = R"FX(
// Wetness, lightning and overcast dimming over the ground (the snow is TWeatherSnow, WeatherSnow.h, appended
// before this). Draw on the same geometry as the terrain. Wet ground is darker and matte, with a soft sheen; only the
// puddles, on level ground, mirror the sky.
float4 WeatherWetLook = float4(0.24, -1, 1, 1); // how much it darkens, unused here, the sheen, how far puddles spread
float4 WeatherGroundPS(VS_OUTPUT input) : COLOR
{
    float3 p = input.mTexWT.xzy;
    float3 n = normalize(cross(ddy(p), ddx(p)));
    n *= sign(n.y);
    float dry = step(WaterElevation + 0.05, p.y);
    float flat = saturate((n.y - 0.972) * 50.0) * saturate(WeatherWetLook.w * 8.0);
    float2 a = float2(dot(p.xz, float2(0.8, 0.6)), dot(p.xz, float2(-0.6, 0.8)));
    float2 b = float2(dot(p.xz, float2(0.28, -0.96)), dot(p.xz, float2(0.96, 0.28)));
    // some stretches of land hold far more water than others
    float2 c = float2(dot(p.xz, float2(0.6, 0.8)), dot(p.xz, float2(-0.8, 0.6)));
    float damp = WeatherGradientNoise(c / 34.0 + 61.0);
    float level = 0.5 + 0.16 * damp + 0.32 * WeatherGradientNoise(a / 9.0 + 41.0)
        + 0.22 * WeatherGradientNoise(b / 2.9 + 5.0);
    float wet = WeatherGround.x * dry;
    float3 view = normalize(-input.mViewDirection);
    float grazing = 1.0 - saturate(dot(n, view));
    float pool = flat * wet * saturate((level - lerp(1.05, 0.76 - 0.1 * WeatherWetLook.w, wet)) * 25.0);
    // from the strategic view hardly a puddle shows
    pool *= 1.0 - 0.92 * saturate((CameraPosition.y - p.y - 80.0) / 70.0);
    float3 h = normalize(view + SunDirection);
    float near = saturate(1.0 - distance(p, CameraPosition) / 160.0);
    float specular = pow(saturate(dot(n, h)), 8.0) * 0.03 * WeatherWetLook.z * (1.0 - pool)
        + pow(saturate(dot(n, h)), 200.0) * 0.35 * pool;
    float patches = lerp(0.5, 1.45, smoothstep(0.0, 1.0, saturate(0.5 + 0.9 * damp + 0.7 * (level - 0.5))));
    float3 light = pool * (0.12 + 0.12 * grazing * grazing * grazing) + wet * specular * near * SunColor;
    float alpha = wet * saturate(WeatherWetLook.x * patches * lerp(0.55, 1.0, n.y * n.y) + 0.08 * pool);
    float3 tint = light;
    tint = lerp(tint * (1.0 - WeatherGround.w), 1.0, WeatherGround.z * 0.35);
    alpha = 1.0 - (1.0 - alpha) * (1.0 - WeatherGround.w) * (1.0 - WeatherGround.z * 0.35);
    return float4(tint / max(alpha, 1e-4), alpha);
}

technique TWeatherGround
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable_LessEqual_Write_None )
        AlphaTestEnable = false;
        VertexShader = compile vs_3_0 TerrainVS(false);
        PixelShader = compile ps_3_0 WeatherGroundPS();
    }
}
)FX";
  inline constexpr char kWeatherQuadsSource[] = R"FX(
// The four corners share a seed in POSITION. Wrap a world-space fall in the same moving box as
// PrecipitationVS. Extrude in screen pixels to keep distant streaks narrow at any camera pitch.
float4 WeatherBox;
float4 WeatherFall; // velocity, then time in seconds
float4 WeatherFallen; // how far the drops have fallen, wrapped into the box
float4 WeatherPixels; // half viewport, projection scale, snow
float4 WeatherColor;

VS_OUTPUT WeatherFallVS(float3 seed : POSITION, float4 color : COLOR0, float2 uv : TEXCOORD0)
{
    bool snow = WeatherPixels.w > 0.5;
    float3 world = seed * (WeatherBox.w * 4.0) + WeatherFallen.xyz;
    if (snow) {
        world.xz += 0.4 * sin(WeatherFall.w * float2(1.3, 1.1) + 40.0 * seed.xz);
    }
    float3 f = frac((world - WeatherBox.xyz) / WeatherBox.w);
    float3 edge = min(f, 1.0 - f);
    float fade = saturate(min(edge.x, min(edge.y, edge.z)) * 8.0);
    float3 p = WeatherBox.xyz + f * WeatherBox.w;
    float4 head = mul(float4(p, 1.0), CompositeMatrix);
    float4 tail = mul(float4(p - (snow ? 0.0 : 0.035) * WeatherFall.xyz, 1.0), CompositeMatrix);
    float2 pixels = WeatherPixels.xy;
    float2 a = head.xy / max(head.w, 0.05) * pixels;
    float2 b = tail.xy / max(tail.w, 0.05) * pixels;
    float2 d = b - a;
    float len2 = dot(d, d);
    float2 along = len2 > 1e-4 ? d * rsqrt(max(len2, 1e-4)) : float2(0, 1);
    float width = (snow ? 0.035 * (0.6 + 0.8 * frac(seed.y * 7.31)) : 0.02) * pixels.y * WeatherPixels.z / max(head.w, 0.05);
    float minWidth = snow ? 1.2 : 1.25;
    float2 offset = (uv.x - 0.5) * float2(-along.y, along.x) + (uv.y - 0.5) * along;
    float2 point = lerp(a, b, uv.y) + offset * clamp(width, minWidth, snow ? 6.0 : 2.5);
    float2 zw = lerp(head.zw, tail.zw, uv.y);
    VS_OUTPUT o;
    o.Pos = min(head.w, tail.w) > 0.05 ? float4(point / pixels * zw.y, zw) : float4(0, 0, -1, 1);
    o.Color = float4(WeatherColor.rgb, color.a * WeatherColor.a * fade * lerp(0.35, 1.0, saturate(width / minWidth)));
    o.Tex1 = uv;
    return o;
}

float4 WeatherFallPS(float4 color : COLOR0, float2 uv : TEXCOORD0) : COLOR
{
    // Keep the sign for the dot product. The legacy compiler folds abs(d) into just
    // one operand of dp2add, which otherwise leaves a hard corner on each flake.
    float2 d = 2.0 * uv - 1.0;
    float2 edge = min(uv, 1.0 - uv);
    float shape = WeatherPixels.w > 0.5 ? saturate(1.0 - dot(d, d)) : 2.0 * edge.x * saturate(4.0 * edge.y);
    return float4(color.rgb, color.a * shape);
}

technique TWeatherFall
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable_LessEqual_Write_None )
        RasterizerState( Rasterizer_Cull_None )
        AlphaTestEnable = false;
        VertexShader = compile vs_3_0 WeatherFallVS();
        PixelShader = compile ps_3_0 WeatherFallPS();
    }
}

// A bolt's ribbons and round glows (Lightning.cpp RenderQuads), added: v says which a quad is. 0.25: the channel, 0.75:
// the soft ribbon along it, 1 to 2: a round glow, whose up is v - 1.
float4 WeatherBoltPS(float4 color : COLOR0, float2 uv : TEXCOORD0) : COLOR
{
    float across = 2.0 * uv.x - 1.0;
    float up = uv.y > 0.9 ? 2.0 * uv.y - 3.0 : 0.0;
    float d = 3.0 * sqrt(across * across + 1e-6);
    float edge = saturate(1.0 - d / 3.0);
    float soft = saturate(1.0 - across * across - up * up);
    float3 glow = float3(0.42, 0.52, 1.0);
    float hot = saturate(1.0 - d / 1.7);
    float3 core = lerp(glow, float3(0.93, 0.95, 1.0), saturate(color.a * 1.6));
    float3 channel = core * hot * hot * 3.6 + glow * edge * edge * 0.7;
    float3 light = uv.y < 0.5 ? channel : glow * soft * soft * 0.42;
    return float4(saturate(light), color.a);
}

technique TWeatherBolt
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_One_Write_RGB )
        DepthState( Depth_Enable_LessEqual_Write_None )
        RasterizerState( Rasterizer_Cull_None )
        AlphaTestEnable = false;
        VertexShader = compile vs_1_1 PrimBatcherVS();
        PixelShader = compile ps_2_a WeatherBoltPS();
    }
}

// x modulo 4093, exact for whole x up to 2^24 however a driver rounds: the rings' hash counts in whole numbers.
float3 WeatherWhole3(float3 x)
{
    x -= 4093.0 * floor(x * (1.0 / 4093.0));
    x += 4093.0 * step(x, -0.5);
    return x - 4093.0 * step(4093.0, x);
}

// A depth-tested patch of the water plane. Each half-unit cell hosts an expanding ring.
float4 WeatherWater; // eye xz, time, opacity
float4 WeatherRainPS(float2 xz : TEXCOORD0) : COLOR
{
    float2 cell = floor(xz * 2.0);
    float3 hash = WeatherWhole3(cell.xyx + float3(0.0, 1009.0, 2003.0));
    hash = WeatherWhole3(hash * 2503.0 + hash.yzx);
    hash = WeatherWhole3(hash * hash + hash.yzx * 7.0);
    float3 r = WeatherWhole3(hash * hash + hash.yzx * 5.0) * (1.0 / 4093.0);
    float t = frac(WeatherWater.z * 2.4 + r.z);
    float2 d = frac(2.0 * xz) - (0.35 + 0.3 * r.xy);
    float radius = length(d);
    float ring = saturate(1.0 - abs(radius - t * 0.35) * 30.0);
    float fade = saturate(1.0 - distance(WeatherWater.xy, xz) / 65.0);
    return float4(0.73, 0.86, 1.0, WeatherWater.w * fade * ring * (1.0 - t) * step(0.56, r.x));
}

technique TWeatherWater
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable_LessEqual_Write_None )
        RasterizerState( Rasterizer_Cull_None )
        AlphaTestEnable = false;
        VertexShader = compile vs_1_1 PrimBatcherVS();
        PixelShader = compile ps_2_a WeatherRainPS();
    }
}
)FX";
} // namespace moho
