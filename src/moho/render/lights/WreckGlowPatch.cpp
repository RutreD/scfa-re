// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lights/WreckGlowPatch.h"
#include "moho/render/ExactNoise.h"

#include <cstddef>
#include <string>
#include <utility>

namespace moho::lights
{
  namespace
  {
    /**
     * `age` and `born` in game ticks, ten a second. The wrecks of a map are born with the game.
     */
    constexpr const char* kGlowCode = R"HLSL(
// ---- FAF wreck glow (WreckGlowPatch.cpp, ren_WreckGlow) ----
)HLSL" SCFA_EXACT_NOISE_HLSL R"HLSL(
float ScfaWreckNoise(float3 p)
{
    float3 cell = floor(p);
    float3 f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    float4 low, high;
    ExactCorners3(cell, low, high);
    float4 z = lerp(low, high, f.z);
    float2 y = lerp(z.xy, z.zw, f.y);
    return lerp(y.x, y.y, f.x);
}

// The light of the melted metal at `world`: pools that run down the hull, bright in the middle and red at their rims,
// with a dark crust that breaks up as they cool; the rest of the hull stays dark. Each pool cools at its own pace.
float3 ScfaWreckGlow(float age, float born, float3 world, float height)
{
    float heat = (age >= 0.0 && born > 30.0 && height > 0.0) ? saturate(1.0 - age / 90.0) : 0.0;
    if (heat <= 0.0) {
        return float3(0, 0, 0);
    }
    float bend = ScfaWreckNoise(world * 3.1);
    // drawn out along the vertical, so a pool on a wall runs down it
    float3 run = world * float3(1.5, 0.65, 1.5) + float3(bend, 0.4 * bend, -bend) * 0.55;
    float pool = ScfaWreckNoise(run) * 0.72 + ScfaWreckNoise(run * 2.7 + 9.0) * 0.28;
    float hold = ScfaWreckNoise(world * 0.8 + 17.0);
    float hot = saturate(heat * 1.45 - 0.6 * hold);
    float level = 0.27 + 0.13 * hot;                       // a quarter to a third of the hull at first, less as it cools
    float deep = saturate((level - pool) / 0.13);
    float crust = ScfaWreckNoise(world * 7.3 + bend * 2.0);
    float skin = smoothstep(0.35, 0.6, crust + 0.55 * hot + 0.35 * deep - 0.35);
    float melt = smoothstep(0.0, 0.45, deep) * lerp(0.12, 1.0, skin) * hot;
    float rim = smoothstep(level + 0.10, level, pool) * hot * hot * 0.14;
    float3 colour = lerp(float3(0.75, 0.05, 0.004), float3(1.0, 0.42, 0.07), saturate(melt * 1.5 - 0.25));
    colour = lerp(colour, float3(1.0, 0.72, 0.32), saturate(deep * melt * 1.6 - 0.75));
    return colour * (melt * 2.0) + float3(0.7, 0.07, 0.01) * rim;
}


// The stock wreck texture darkens the hull with blue. Red and alpha still have detail where blue is black.
// Follow the same mipmapped grain as the metal, even on sloping plates.
float3 ScfaWreckAsh(float3 normal, float height, float4 wear)
{
    float top = smoothstep(-0.12, 0.75, normal.y) * (height > 0.0 ? 1.0 : 0.0);
    float flecks = smoothstep(0.10, 0.64, wear.r + 0.42 * wear.a);
    float grain = (0.18 + 0.82 * saturate(2.7 * wear.b)) * (0.36 + 0.64 * flecks);
    return float3(0.151, 0.147, 0.138) * top * grain;
}
)HLSL";

    bool Once(
      const std::string& text,
      const std::string& needle,
      const std::size_t from,
      const std::size_t to
    )
    {
      const std::size_t at = text.find(needle, from);
      return at != std::string::npos && at < to && text.find(needle, at + 1U) >= to;
    }
  } // namespace

  bool PatchWreckGlow(
    std::string& source,
    std::string& error
  )
  {
    const std::string head = "float4 WreckagePS( NORMALMAPPED_VERTEX vertex) : COLOR0";
    const std::string wear = "float4 specular = tex2D( specularSampler,";
    const std::string water = "color = ApplyWaterColor(vertex.depth.x, vertex.viewDirection, color);";
    const std::string last = "return float4( color, glowMinimum );";
    const std::size_t begin = source.find(head);
    const std::size_t end = begin != std::string::npos ? source.find("\n}", begin) : std::string::npos;
    if (
      end == std::string::npos || source.find(head, begin + 1U) != std::string::npos ||
      !Once(source, water, begin, end) || !Once(source, last, begin, end) ||
      source.find("ScfaWreckGlow") != std::string::npos
    ) {
      error = "WreckagePS or its last lines not found exactly once";
      return false;
    }
    if (!Once(source, wear, begin, source.find(water, begin))) {
      error = "WreckagePS needs one wreck texture sample before ApplyWaterColor";
      return false;
    }
    // the vertex shader hands on the place in the world where it had the shadow lookup, which wrecks don't use
    const std::string vertexHead = "NORMALMAPPED_VERTEX WreckageVS_HighFidelity(";
    const std::string lookup = "vertex.shadow = ComputeShadowTexcoord( vertex.position);";
    const std::size_t vertexBegin = source.find(vertexHead);
    const std::size_t vertexEnd =
      vertexBegin != std::string::npos ? source.find("\n}", vertexBegin) : std::string::npos;
    if (vertexEnd == std::string::npos || vertexEnd > begin || !Once(source, lookup, vertexBegin, vertexEnd)) {
      error = "WreckageVS_HighFidelity or its shadow lookup not found exactly once before WreckagePS";
      return false;
    }
    std::string text = source;
    text.replace(
      text.find(last, begin),
      last.size(),
      "float3 scfaGlow = ScfaWreckGlow(vertex.material.x, time - vertex.material.x, vertex.shadow.xyz, "
      "vertex.depth.x);\n"
      "    return float4( color + scfaGlow, glowMinimum + scfaGlow.r * 0.3 );"
    );
    text.insert(
      text.find(water, begin),
      "color += ScfaWreckAsh(normal, vertex.depth.x, specular) * ComputeLight( dotLightNormal, 1);\n    "
    );
    text.insert(begin, kGlowCode);
    text.replace(text.find(lookup, vertexBegin), lookup.size(), "vertex.shadow = float4( vertex.position.xyz, 1);");
    source = std::move(text);
    return true;
  }

} // namespace moho::lights
