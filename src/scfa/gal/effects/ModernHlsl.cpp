// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see ModernHlsl.h.

#include "ModernHlsl.h"
#include "platform/EnvNames.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "EffectText.h"
#include "RayTracedShadows.h"
#include "ShadowCascades.h"
#include "TextureFiltering.h"

namespace scfa::gal::effects
{
  using namespace text;

  ShadowCascadeConstants gShadowCascades{};
  int gTextureAnisotropy = 8;
  int gTextureDetail = 0;
  std::atomic<bool> gShadowCascadesBlocked{false};
  RayShadowConstants gRayShadows{};
  bool gRayQueryShaders = false;
  int gRayTracing = 0;

  std::string_view RayShadowDeclaration() noexcept
  {
    return "float4 scfa_RayShadows[9]; // added in our engine implementation (ren_RayTracing), filled by the "
           "backend\n";
  }

  bool IsShadowLookupSampler(
    const SamplerDesc& sampler
  )
  {
    return Lower(sampler.texture) == "shadowtexture" && !Lower(sampler.name).contains("blur");
  }

  std::string_view ShadowCascadeDeclaration() noexcept
  {
    return "float4 scfa_ShadowCascades[9]; // added in our engine implementation (ren_ShadowCascades), filled by the "
           "backend\n";
  }

  namespace
  {
    static_assert(kShadowCascadeVectors == 9U, "ShadowCascadeDeclaration's array length");

    /**
     * Added in our engine implementation (ren_ShadowCascades): the lighting shadow samplers' own type;
     * see ShadowCascades.h. The shadow targets have one mip, so every lookup reads level 0 and needs no
     * derivatives: a pixel's neighbours may sit in another tile.
     */
    constexpr const char* kShadowCascadeHelpers = R"hlsl(
// ---- added in our engine implementation (ren_ShadowCascades): shadow lookups through the cascade atlas ----
// HLSL converts between structs whose members match one for one, which would make every tex2D on this
// type ambiguous with scfa_sampler's. The sampler comes first here and the texture first there, so
// neither converts to the other.
struct scfa_shadow_sampler
{
    SamplerState s;
    Texture2D t2;
};
scfa_shadow_sampler scfa_make_shadow_sampler(Texture2D t2, TextureCube tc, Texture3D t3, SamplerState s)
{
    scfa_shadow_sampler r;
    r.s = s;
    r.t2 = t2;
    return r;
}
float2 scfa_shadow_uv(float2 uv)
{
    const int count = (int)scfa_ShadowCascades[0].x;
    if (count <= 0) return uv;
    [unroll] for (int k = 0; k < 4; ++k) {
        if (k < count) {
            const float4 box = scfa_ShadowCascades[1 + 2 * k];
            if (all(uv >= box.xy) && all(uv <= box.zw)) {
                const float4 map = scfa_ShadowCascades[2 + 2 * k];
                return uv * map.xy + map.zw;
            }
        }
    }
    return scfa_ShadowCascades[0].zw;
}
float4 scfa_shadow_read(scfa_shadow_sampler s, float2 uv) { return s.t2.SampleLevel(s.s, scfa_shadow_uv(uv), 0); }
// ---- added in our engine implementation (shadow filtering): a filter that reads the atlas in the texels of the tile that holds its
// centre. tex2Dtile gives that tile's move into the texture (texture uv = uv * xy + zw; x of 0 for a point past the
// shadowed volume, which is lit), tex2Dtilesize the texture's size in texels (the atlas's, not a tile's) and
// tex2Dtileload a read at texture coordinates, which skips the per-lookup remap above. The same names exist for
// scfa_sampler (the prelude), where the move is the identity, so a filter written against them also works without
// cascades. ----
float4 tex2Dtile(scfa_shadow_sampler s, float2 uv)
{
    const int count = (int)scfa_ShadowCascades[0].x;
    if (count <= 0) return float4(1, 1, 0, 0);
    [unroll] for (int k = 0; k < 4; ++k) {
        if (k < count) {
            const float4 box = scfa_ShadowCascades[1 + 2 * k];
            if (all(uv >= box.xy) && all(uv <= box.zw)) return scfa_ShadowCascades[2 + 2 * k];
        }
    }
    return float4(0, 0, scfa_ShadowCascades[0].zw);
}
float2 tex2Dtilesize(scfa_shadow_sampler s)
{
    uint w, h;
    s.t2.GetDimensions(w, h);
    return float2(w, h);
}
float4 tex2Dtileload(scfa_shadow_sampler s, float2 p) { return s.t2.SampleLevel(s.s, p, 0); }
float4 tex2D(scfa_shadow_sampler s, float2 uv) { return scfa_shadow_read(s, uv); }
float4 tex2D(scfa_shadow_sampler s, float2 uv, float2 dx, float2 dy) { return scfa_shadow_read(s, uv); }
float4 tex2Dbias(scfa_shadow_sampler s, float4 uv) { return scfa_shadow_read(s, uv.xy); }
float4 tex2Dproj(scfa_shadow_sampler s, float4 uv) { return scfa_shadow_read(s, uv.xy / uv.w); }
float4 tex2Dlod(scfa_shadow_sampler s, float4 uv) { return scfa_shadow_read(s, uv.xy); }
float4 tex2Dgrad(scfa_shadow_sampler s, float2 uv, float2 dx, float2 dy) { return scfa_shadow_read(s, uv); }
// ---- end of the cascade lookups ----
)hlsl";

    static_assert(kRayShadowVectors == 9U, "RayShadowDeclaration's array length");

    /**
     * Added in our engine implementation (ren_RayWaterReflections): water2.fx reflects the sky cubemap and a mirrored
     * copy of the units. `scfa_ray_water` traces the reflected ray into the ray-traced scene (ground and meshes);
     * where it meets something that is on the screen, it returns where (in the refraction copy's coordinates, the
     * frame drawn before the water), how much to take of it (less towards the screen's edges) and how far along the
     * view axis the hit lies; otherwise zero, and the sky stays. The call site mixes the copy's colour there into the
     * sky reflection, after checking against the scene depth that the copy shows the hit there and not something
     * nearer the camera (the copy holds what the camera sees: an occluder at that pixel would be mirrored in its
     * place).
     */
    constexpr const char* kRayWaterScene = R"hlsl(
[[vk::binding(0, 2)]] RaytracingAccelerationStructure scfa_RayScene : register(t0, space1);
)hlsl";
    constexpr const char* kRayWaterHelpers = R"hlsl(
float4 scfa_ray_water(float3 surface, float3 direction, float4x4 worldToClip, float4 viewportScaleOffset)
{
    if (scfa_RayShadows[8].x <= 0 || direction.y <= 0.01) {
        return float4(0, 0, 0, 0);
    }
    RayDesc ray;
    ray.Origin = surface + float3(0, 0.05, 0);
    ray.Direction = normalize(direction);
    ray.TMin = 0.1;
    ray.TMax = scfa_RayShadows[8].y;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(scfa_RayScene, RAY_FLAG_NONE, 3, ray);
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return float4(0, 0, 0, 0);
    }
    const float3 hit = ray.Origin + ray.Direction * query.CommittedRayT();
    const float4 clip = mul(float4(hit, 1), worldToClip);
    if (clip.w <= 0) {
        return float4(0, 0, 0, 0);
    }
    const float2 ndc = clip.xy / clip.w;
    const float edge = saturate((1 - max(abs(ndc.x), abs(ndc.y))) * 8);
    return float4(ndc * viewportScaleOffset.xy + viewportScaleOffset.zw, edge, clip.w);
}
)hlsl";

    /**
     * Added in our engine implementation (ren_RayWaterReflections): rewrites water2.fx's
     * `float4 <name> = texCUBE(SkySampler, <R>);` in a function that takes `inV` with `mViewVec` (the water surface's.
     */
    [[nodiscard]] std::string PassWaterRays(
      const std::string& body,
      const bool sceneDepth
    )
    {
      const auto skipSpace = [&](std::size_t at) {
        while (at < body.size() && std::isspace(static_cast<unsigned char>(body[at])) != 0) {
          ++at;
        }
        return at;
      };
      const auto expect = [&](std::size_t at, const std::string_view word) -> std::size_t {
        at = skipSpace(at);
        return body.compare(at, word.size(), word) == 0 ? at + word.size() : std::string::npos;
      };
      // The parameter that carries the surface's offset from the eye: `<name> . mViewVec` (water2.fx's `inV`).
      const std::size_t member = body.find("mViewVec");
      if (member == std::string::npos) {
        return body;
      }
      std::size_t dot = member;
      while (dot > 0U && std::isspace(static_cast<unsigned char>(body[dot - 1U])) != 0) {
        --dot;
      }
      if (dot == 0U || body[dot - 1U] != '.') {
        return body;
      }
      std::size_t nameEnd = dot - 1U;
      while (nameEnd > 0U && std::isspace(static_cast<unsigned char>(body[nameEnd - 1U])) != 0) {
        --nameEnd;
      }
      std::size_t nameBegin = nameEnd;
      while (nameBegin > 0U &&
             (std::isalnum(static_cast<unsigned char>(body[nameBegin - 1U])) != 0 || body[nameBegin - 1U] == '_')) {
        --nameBegin;
      }
      if (nameBegin == nameEnd) {
        return body;
      }
      const std::string input = body.substr(nameBegin, nameEnd - nameBegin);
      std::size_t search = 0U;
      while (true) {
        const std::size_t call = body.find("texCUBE", search);
        if (call == std::string::npos) {
          return body;
        }
        search = call + 7U;
        // texCUBE ( SkySampler , <direction> ) ;
        std::size_t at = expect(call + 7U, "(");
        if (
          at == std::string::npos || (at = expect(at, "SkySampler")) == std::string::npos ||
          (at = expect(at, ",")) == std::string::npos
        ) {
          continue;
        }
        const std::size_t directionBegin = skipSpace(at);
        const std::size_t directionEnd = body.find(')', directionBegin);
        if (directionEnd == std::string::npos) {
          return body;
        }
        const std::string direction = body.substr(directionBegin, directionEnd - directionBegin);
        if (direction.find_first_of("(,") != std::string::npos) {
          continue; // only a plain name
        }
        const std::size_t semicolon = expect(directionEnd + 1U, ";");
        if (semicolon == std::string::npos) {
          continue;
        }
        // Back from the call to the statement's start: `float4 <name> =`.
        const std::size_t statement = body.find_last_of(";{}", call);
        const std::size_t begin = (statement == std::string::npos) ? 0U : statement + 1U;
        const std::string head = body.substr(begin, call - begin);
        if (!head.contains("float4") || !head.contains('=')) {
          continue;
        }
        const std::string call_text = body.substr(call, semicolon - 1U - call);
        std::string out = body.substr(0U, begin);
        out += " float4 scfa_water_hit = scfa_ray_water(ViewPosition - " + input + ".mViewVec, " + direction +
          ", mul(WorldToView, Projection), ViewportScaleOffset);";
        if (sceneDepth) {
          // The copy shows the hit only where the scene depth there is the hit's own (a tolerance of 0.75 units and
          // two percent of the distance, faded out over as much again); elsewhere the sky stays. waterSsrParams2.w
          // is 1 while the scene depth copy is bound (WaterReflections.cpp).
          out += " if (waterSsrParams2.w > 0.5) { const float scfa_tolerance = 0.75 + 0.02 * scfa_water_hit.w; "
                 "scfa_water_hit.z *= 1 - saturate((abs(ScfaWaterSceneZ(scfa_water_hit.xy) - scfa_water_hit.w) - "
                 "scfa_tolerance) / scfa_tolerance); }";
          if (body.contains("float scfaTraced = 0.0;")) {
            out +=
              " scfaTraced = scfa_water_hit.z;"; // the water shows what stands there from above too (ren_WaterMirror)
          }
        }
        out += head + "lerp(" + call_text + ", tex2D(RefractionSampler, scfa_water_hit.xy), scfa_water_hit.z);";
        out += body.substr(semicolon);
        return out;
      }
    }

    /**
     * Added in our engine implementation (ren_ShadowCascades): true when every use of `sampler` in `source`, past its
     * own declaration and outside comments, is the first argument of a tex2D-family call.
     */
    [[nodiscard]] bool ShadowSamplerOnlyLookedUp(
      const std::string_view source,
      const SamplerDesc& sampler
    )
    {
      static constexpr std::string_view kCalls[] = {
        "tex2D", "tex2Dbias", "tex2Dproj", "tex2Dlod", "tex2Dgrad", "tex2Dtile", "tex2Dtilesize", "tex2Dtileload"
      };
      const std::string_view name = sampler.name;
      std::size_t index = 0U;
      while (index < source.size()) {
        if (source.compare(index, 2U, "//") == 0) {
          const std::size_t end = source.find('\n', index);
          index = (end == std::string_view::npos) ? source.size() : end;
          continue;
        }
        if (source.compare(index, 2U, "/*") == 0) {
          const std::size_t end = source.find("*/", index + 2U);
          index = (end == std::string_view::npos) ? source.size() : end + 2U;
          continue;
        }
        if (index >= sampler.begin && index < sampler.end) {
          index = sampler.end;
          continue;
        }
        const bool whole = (index == 0U || !IsIdentifierChar(source[index - 1U])) &&
          source.compare(index, name.size(), name) == 0 &&
          (index + name.size() >= source.size() || !IsIdentifierChar(source[index + name.size()]));
        if (!whole) {
          ++index;
          continue;
        }
        std::size_t before = index;
        const auto skipSpace = [&] {
          while (before > 0U && std::isspace(static_cast<unsigned char>(source[before - 1U])) != 0) {
            --before;
          }
        };
        skipSpace();
        if (before == 0U || source[before - 1U] != '(') {
          return false;
        }
        --before;
        skipSpace();
        std::size_t start = before;
        while (start > 0U && IsIdentifierChar(source[start - 1U])) {
          --start;
        }
        const std::string_view call = source.substr(start, before - start);
        if (std::find(std::begin(kCalls), std::end(kCalls), call) == std::end(kCalls)) {
          return false;
        }
        index += name.size();
      }
      return true;
    }
    /**
     * Register numbers of the placeholder views a scfa_sampler carries for the
     * dimensions its texture is never sampled in. The compiler removes them
     * with the dead fields; ModernEffect consumers can check none survive.
     */
    constexpr const char* kPrelude = R"hlsl(
// ---- FAF effect layer prelude (generated) ----
struct scfa_sampler
{
    Texture2D t2;
    TextureCube tc;
    Texture3D t3;
    SamplerState s;
};
scfa_sampler scfa_make_sampler(Texture2D t2, TextureCube tc, Texture3D t3, SamplerState s)
{
    scfa_sampler r;
    r.t2 = t2;
    r.tc = tc;
    r.t3 = t3;
    r.s = s;
    return r;
}
Texture2D scfa_null2D : register(t125);
TextureCube scfa_nullCube : register(t126);
Texture3D scfa_null3D : register(t127);
// The patch constants of a tessellated pass (added in our engine implementation): the factors of the
// edges opposite control points 0, 1 and 2, and of the inside.
struct scfa_tess_factors
{
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};
#ifndef SCFA_TESS_TOPOLOGY
#define SCFA_TESS_TOPOLOGY "triangle_cw"
#endif
#if defined(SCFA_VERTEX_STAGE) || defined(SCFA_HULL_STAGE) || defined(SCFA_DOMAIN_STAGE)
// Vertex shaders have no derivatives: Direct3D 9 sampled mip 0 (hull and domain
// shaders have none either).
float4 tex2D(scfa_sampler s, float2 uv) { return s.t2.SampleLevel(s.s, uv, 0); }
float4 tex2Dbias(scfa_sampler s, float4 uv) { return s.t2.SampleLevel(s.s, uv.xy, 0); }
float4 tex2Dproj(scfa_sampler s, float4 uv) { return s.t2.SampleLevel(s.s, uv.xy / uv.w, 0); }
float4 texCUBE(scfa_sampler s, float3 uv) { return s.tc.SampleLevel(s.s, uv, 0); }
float4 texCUBEbias(scfa_sampler s, float4 uv) { return s.tc.SampleLevel(s.s, uv.xyz, 0); }
float4 texCUBEproj(scfa_sampler s, float4 uv) { return s.tc.SampleLevel(s.s, uv.xyz / uv.w, 0); }
float4 tex3D(scfa_sampler s, float3 uv) { return s.t3.SampleLevel(s.s, uv, 0); }
float4 tex3Dbias(scfa_sampler s, float4 uv) { return s.t3.SampleLevel(s.s, uv.xyz, 0); }
float4 tex3Dproj(scfa_sampler s, float4 uv) { return s.t3.SampleLevel(s.s, uv.xyz / uv.w, 0); }
#else
float4 tex2D(scfa_sampler s, float2 uv) { return s.t2.Sample(s.s, uv); }
float4 tex2Dbias(scfa_sampler s, float4 uv) { return s.t2.SampleBias(s.s, uv.xy, uv.w); }
float4 tex2Dproj(scfa_sampler s, float4 uv) { return s.t2.Sample(s.s, uv.xy / uv.w); }
float4 texCUBE(scfa_sampler s, float3 uv) { return s.tc.Sample(s.s, uv); }
float4 texCUBEbias(scfa_sampler s, float4 uv) { return s.tc.SampleBias(s.s, uv.xyz, uv.w); }
float4 texCUBEproj(scfa_sampler s, float4 uv) { return s.tc.Sample(s.s, uv.xyz / uv.w); }
float4 tex3D(scfa_sampler s, float3 uv) { return s.t3.Sample(s.s, uv); }
float4 tex3Dbias(scfa_sampler s, float4 uv) { return s.t3.SampleBias(s.s, uv.xyz, uv.w); }
float4 tex3Dproj(scfa_sampler s, float4 uv) { return s.t3.Sample(s.s, uv.xyz / uv.w); }
#endif
float4 tex2D(scfa_sampler s, float2 uv, float2 dx, float2 dy) { return s.t2.SampleGrad(s.s, uv, dx, dy); }
float4 tex2Dgrad(scfa_sampler s, float2 uv, float2 dx, float2 dy) { return s.t2.SampleGrad(s.s, uv, dx, dy); }
float4 tex2Dlod(scfa_sampler s, float4 uv) { return s.t2.SampleLevel(s.s, uv.xy, uv.w); }
// Added in our engine implementation (shadow filtering): the plain-texture twins of scfa_shadow_sampler's tile reads (see there).
float4 tex2Dtile(scfa_sampler s, float2 uv) { return float4(1, 1, 0, 0); }
float2 tex2Dtilesize(scfa_sampler s)
{
    uint w, h;
    s.t2.GetDimensions(w, h);
    return float2(w, h);
}
float4 tex2Dtileload(scfa_sampler s, float2 p) { return s.t2.SampleLevel(s.s, p, 0); }
float4 texCUBE(scfa_sampler s, float3 uv, float3 dx, float3 dy) { return s.tc.SampleGrad(s.s, uv, dx, dy); }
float4 texCUBEgrad(scfa_sampler s, float3 uv, float3 dx, float3 dy) { return s.tc.SampleGrad(s.s, uv, dx, dy); }
float4 texCUBElod(scfa_sampler s, float4 uv) { return s.tc.SampleLevel(s.s, uv.xyz, uv.w); }
float4 tex3D(scfa_sampler s, float3 uv, float3 dx, float3 dy) { return s.t3.SampleGrad(s.s, uv, dx, dy); }
float4 tex3Dgrad(scfa_sampler s, float3 uv, float3 dx, float3 dy) { return s.t3.SampleGrad(s.s, uv, dx, dy); }
float4 tex3Dlod(scfa_sampler s, float4 uv) { return s.t3.SampleLevel(s.s, uv.xyz, uv.w); }
// ---- end of prelude ----
)hlsl";

    /**
     * Direct3D 9 shader math that Shader Model 6 lost. A NaN that reaches
     * blending stores zero, so each of these shows as black pixels:
     * - sqrt and rsqrt compile to rsq, which takes the absolute value of its
     *   operand (normal reconstruction sqrt(1 - dot(xy, xy)));
     * - pow with an integer literal exponent compiles to multiplications,
     *   any other pow to log and exp, and log also takes the absolute value.
     *   That is |x|^y, negated for an odd integer exponent. DXC turns every
     *   exponent but 2 into log/exp of x and returns NaN for a negative x
     *   (FresnelSchlick's pow(1 - dot(h, v), 5) when the dot rounds above 1).
     */
    constexpr const char* kDirect3D9Math = R"hlsl(#define sqrt(x) sqrt(abs(x))
#define rsqrt(x) rsqrt(abs(x))
#define pow(x, y) (pow(abs(x), (y)) * (((x) < 0 && frac((y) * 0.5) == 0.5) ? -1 : 1))
)hlsl";

    /**
     * Diagnostics: SCFA_GAL_D3D10_MATH=1 keeps Shader Model 4 sqrt/rsqrt.
     */
    [[nodiscard]] bool UseDirect3D9Math() noexcept
    {
      static const bool keepModern = [] {
        const char* const value = std::getenv(SCFA_ENV("GAL_D3D10_MATH"));
        return value != nullptr && value[0] == '1';
      }();
      return !keepModern;
    }

    /**
     * Diagnostics: SCFA_GAL_NAN_CHECK=1 draws NaN or infinite pixel colours in magenta.
     */
    [[nodiscard]] bool NanCheckRequested() noexcept
    {
      static const bool requested = [] {
        const char* const value = std::getenv(SCFA_ENV("GAL_NAN_CHECK"));
        return value != nullptr && value[0] == '1';
      }();
      return requested;
    }

    constexpr const char* kSamplerTypes[] = {"samplerCUBE", "sampler3D", "sampler2D", "sampler1D", "sampler"};

    [[nodiscard]] const char* ViewSuffix(
      const TextureDimension dimension
    ) noexcept
    {
      switch (dimension) {
      case TextureDimension::TextureCube:
        return "__scfa_cube";
      case TextureDimension::Texture3D:
        return "__scfa_3d";
      default:
        return "";
      }
    }

    [[nodiscard]] const char* ViewType(
      const TextureDimension dimension
    ) noexcept
    {
      switch (dimension) {
      case TextureDimension::TextureCube:
        return "TextureCube";
      case TextureDimension::Texture3D:
        return "Texture3D";
      default:
        return "Texture2D";
      }
    }

    /**
     * The dimensions a sampler can be read in.
     */
    [[nodiscard]] std::vector<TextureDimension> SamplerDimensions(
      const SamplerDesc& sampler,
      const std::string_view source
    )
    {
      const std::string type = Lower(sampler.declaredType);
      if (type == "samplercube") {
        return {TextureDimension::TextureCube};
      }
      if (type == "sampler3d") {
        return {TextureDimension::Texture3D};
      }
      if (type != "sampler") {
        return {TextureDimension::Texture2D};
      }
      // An untyped `sampler` takes the kind of the lookup that reads it: the
      // primitive batcher reads one sampler as 2D or cube per technique.
      std::vector<TextureDimension> dimensions{TextureDimension::Texture2D};
      if (source.contains("texCUBE")) {
        dimensions.push_back(TextureDimension::TextureCube);
      }
      if (source.contains("tex3D")) {
        dimensions.push_back(TextureDimension::Texture3D);
      }
      return dimensions;
    }

    [[nodiscard]] std::string ReplaceSamplerTypes(
      std::string text
    )
    {
      for (const char* const type : kSamplerTypes) {
        text = ReplaceIdentifier(text, type, "scfa_sampler");
      }
      return text;
    }

    /**
     * Strips the annotation block, initializer and semantic of a global declaration.
     */
    [[nodiscard]] std::string GlobalDeclaration(
      const Parameter& parameter
    )
    {
      std::string type = " " + parameter.typeName + " ";
      for (const char* const modifier : {" const ", " uniform ", " shared ", " extern ", " volatile "}) {
        std::size_t position;
        while ((position = type.find(modifier)) != std::string::npos) {
          type.replace(position, std::char_traits<char>::length(modifier), " ");
        }
      }
      std::string declaration = Trim(type) + " " + parameter.name;
      if (parameter.elements != 0U) {
        declaration += "[" + std::to_string(parameter.elements) + "]";
      }
      return declaration + ";";
    }

    [[nodiscard]] std::string LocalCopyType(
      const Parameter& parameter
    )
    {
      std::string type = " " + parameter.typeName + " ";
      for (const char* const modifier :
           {" const ", " uniform ", " shared ", " extern ", " volatile ", " row_major ", " column_major "}) {
        std::size_t position;
        while ((position = type.find(modifier)) != std::string::npos) {
          type.replace(position, std::char_traits<char>::length(modifier), " ");
        }
      }
      return Trim(type);
    }

    /**
     * True when `body` writes `name` (assignment, compound assignment, ++/--), through an index or swizzle too.
     */
    [[nodiscard]] bool AssignsIdentifier(
      const std::string_view body,
      const std::string_view name
    )
    {
      std::size_t index = 0U;
      while ((index = body.find(name, index)) != std::string_view::npos) {
        const std::size_t after = index + name.size();
        const bool whole = (index == 0U || !IsIdentifierChar(body[index - 1U])) &&
          (after >= body.size() || !IsIdentifierChar(body[after]));
        if (!whole) {
          index = after;
          continue;
        }
        std::size_t before = index;
        while (before > 0U && body[before - 1U] == ' ') {
          --before;
        }
        if (before > 0U && body[before - 1U] == '.') {
          index = after;
          continue; // a member of something else
        }
        if (
          before >= 2U &&
          ((body[before - 1U] == '+' && body[before - 2U] == '+') ||
           (body[before - 1U] == '-' && body[before - 2U] == '-'))
        ) {
          return true;
        }
        std::size_t next = after;
        for (;;) {
          while (next < body.size() && body[next] == ' ') {
            ++next;
          }
          if (next < body.size() && body[next] == '[') {
            const std::size_t close = Matching(body, next);
            next = (close == std::string_view::npos) ? body.size() : close + 1U;
            continue;
          }
          if (next < body.size() && body[next] == '.') {
            ++next;
            while (next < body.size() && body[next] == ' ') {
              ++next;
            }
            while (next < body.size() && IsIdentifierChar(body[next])) {
              ++next;
            }
            continue;
          }
          break;
        }
        if (next < body.size()) {
          const char c = body[next];
          const char c2 = (next + 1U < body.size()) ? body[next + 1U] : '\0';
          if (
            (c == '=' && c2 != '=') ||
            ((c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '&' || c == '|' || c == '^') &&
             c2 == '=') ||
            (c == '+' && c2 == '+') || (c == '-' && c2 == '-')
          ) {
            return true;
          }
        }
        index = after;
      }
      return false;
    }

    /**
     * True when `body` declares a local named `name` (`float3 name ...`): the global is shadowed.
     */
    [[nodiscard]] bool DeclaresIdentifier(
      const std::string_view body,
      const std::string_view name
    )
    {
      std::size_t index = 0U;
      while ((index = body.find(name, index)) != std::string_view::npos) {
        const std::size_t after = index + name.size();
        if (
          (index != 0U && IsIdentifierChar(body[index - 1U])) || (after < body.size() && IsIdentifierChar(body[after]))
        ) {
          index = after;
          continue;
        }
        std::size_t end = index;
        while (end > 0U && body[end - 1U] == ' ') {
          --end;
        }
        std::size_t begin = end;
        while (begin > 0U && IsIdentifierChar(body[begin - 1U])) {
          --begin;
        }
        const std::string_view previous = body.substr(begin, end - begin);
        if (
          !previous.empty() && previous != "return" && previous != "else" && previous != "case" && previous != "in" &&
          previous != "out" && previous != "inout" && std::isdigit(static_cast<unsigned char>(previous[0])) == 0
        ) {
          return true;
        }
        index = after;
      }
      return false;
    }

    /**
     * A function definition: `[modifiers] ReturnType Name ( params ) [: semantic] { body }`.
     */
    struct Function
    {
      std::string returnType;
      std::string name;
      std::vector<std::string> parameters; // squeezed, as written
      std::string semantic;                // the return semantic, without ':'
    };

    [[nodiscard]] bool ParseFunctionHead(
      const std::string& head,
      Function& function
    )
    {
      const std::size_t open = head.find('(');
      if (open == std::string::npos) {
        return false;
      }
      const std::size_t close = Matching(head, open);
      if (close == std::string::npos) {
        return false;
      }
      const std::string before = Trim(head.substr(0U, open));
      const std::size_t space = before.rfind(' ');
      if (space == std::string::npos) {
        return false;
      }
      function.name = before.substr(space + 1U);
      function.returnType = Trim(before.substr(0U, space));
      for (const char* const modifier : {"inline ", "static "}) {
        if (function.returnType.starts_with(modifier)) {
          function.returnType = Trim(function.returnType.substr(std::char_traits<char>::length(modifier)));
        }
      }
      function.parameters.clear();
      const std::string list = head.substr(open + 1U, close - open - 1U);
      if (!Trim(list).empty() && Trim(list) != "void") {
        for (const std::string& parameter : SplitTopLevel(list, ',')) {
          function.parameters.push_back(Trim(parameter));
        }
      }
      const std::string after = Trim(head.substr(close + 1U));
      function.semantic = (!after.empty() && after[0] == ':') ? Trim(after.substr(1U)) : std::string();
      return true;
    }

    struct ParameterParts
    {
      std::string modifiers; // in / out / inout / uniform ...
      std::string type;
      std::string name;
      std::string suffix;   // array dimensions
      std::string semantic; // without ':'
      bool isUniform = false;
      bool isOut = false;
    };

    [[nodiscard]] ParameterParts SplitParameter(
      const std::string& parameter
    )
    {
      ParameterParts parts;
      std::string declaration = parameter;
      const std::size_t equals = declaration.find('=');
      if (equals != std::string::npos) {
        declaration = Trim(declaration.substr(0U, equals));
      }
      const std::size_t colon = declaration.find(':');
      if (colon != std::string::npos) {
        parts.semantic = Trim(declaration.substr(colon + 1U));
        declaration = Trim(declaration.substr(0U, colon));
      }
      const std::size_t bracket = declaration.find('[');
      if (bracket != std::string::npos) {
        parts.suffix = Squeeze(declaration.substr(bracket));
        declaration = Trim(declaration.substr(0U, bracket));
      }
      std::vector<std::string> words;
      for (const std::string& word : SplitTopLevel(Squeeze(declaration), ' ')) {
        if (!word.empty()) {
          words.push_back(word);
        }
      }
      if (words.empty()) {
        return parts;
      }
      parts.name = words.back();
      words.pop_back();
      for (const std::string& word : words) {
        if (word == "uniform") {
          parts.isUniform = true;
        } else if (word == "out" || word == "inout") {
          parts.isOut = true;
          parts.modifiers += word + " ";
        } else if (
          word == "in" || word == "const" || word == "linear" || word == "centroid" || word == "nointerpolation" ||
          word == "noperspective" || word == "sample"
        ) {
          parts.modifiers += word + " ";
        } else {
          parts.type += (parts.type.empty() ? "" : " ") + word;
        }
      }
      return parts;
    }

    /**
     * "COLOR1" -> ("COLOR", "1").
     */
    [[nodiscard]] std::pair<std::string, std::string> SplitSemantic(
      const std::string& semantic
    )
    {
      std::size_t digits = semantic.size();
      while (digits > 0U && std::isdigit(static_cast<unsigned char>(semantic[digits - 1U])) != 0) {
        --digits;
      }
      return {Lower(semantic.substr(0U, digits)), semantic.substr(digits)};
    }

    enum class SemanticRole : std::uint8_t
    {
      VertexOutput, // POSITION -> SV_Position
      PixelInput,   // POSITION, VPOS -> SV_Position
      PixelOutput,  // COLORn -> SV_Targetn, DEPTH -> SV_Depth
    };

    [[nodiscard]] std::string ModernSemantic(
      const std::string& semantic,
      const SemanticRole role
    )
    {
      const auto [name, index] = SplitSemantic(semantic);
      switch (role) {
      case SemanticRole::VertexOutput:
        if (name == "position" && (index.empty() || index == "0")) {
          return "SV_Position";
        }
        break;
      case SemanticRole::PixelInput:
        if ((name == "position" && (index.empty() || index == "0")) || name == "vpos") {
          return "SV_Position";
        }
        break;
      case SemanticRole::PixelOutput:
        if (name == "color") {
          return "SV_Target" + (index.empty() ? std::string("0") : index);
        }
        if (name == "depth") {
          return "SV_Depth";
        }
        break;
      }
      return semantic;
    }

    /**
     * Rewrites the member semantics of a struct body for `role`.
     */
    [[nodiscard]] std::string RewriteStructSemantics(
      const std::string& body,
      const SemanticRole role
    )
    {
      std::string out;
      for (const std::string& member : SplitTopLevel(body, ';')) {
        const std::string trimmed = Trim(member);
        if (trimmed.empty()) {
          continue;
        }
        const std::size_t colon = trimmed.rfind(':');
        if (colon == std::string::npos) {
          out += "    " + trimmed + ";\n";
          continue;
        }
        const std::string semantic = Trim(trimmed.substr(colon + 1U));
        out += "    " + Trim(trimmed.substr(0U, colon)) + " : " + ModernSemantic(semantic, role) + ";\n";
      }
      return out;
    }

    [[nodiscard]] std::uint32_t AlignUp(
      const std::uint32_t value,
      const std::uint32_t alignment
    ) noexcept
    {
      return (value + alignment - 1U) / alignment * alignment;
    }
  } // namespace

  const ConstantSlot* ConstantLayout::Find(
    const std::uint32_t parameter
  ) const noexcept
  {
    for (const ConstantSlot& slot : slots) {
      if (slot.parameter == parameter) {
        return &slot;
      }
    }
    return nullptr;
  }

  namespace
  {
    struct Placement
    {
      std::uint32_t offset = 0;
      std::uint32_t size = 0;
      std::uint32_t elementStride = 0;
    };

    /**
     * Places one value at `offset` by the HLSL constant-buffer rules: a scalar or vector packs into the current 16-byte
     * register when it fits; arrays, matrices and structs start a register, and array elements each start one.
     */
    [[nodiscard]] Placement PlaceValue(
      const std::uint32_t offset,
      const ParameterClass parameterClass,
      const std::uint32_t rows,
      const std::uint32_t columns,
      const std::uint32_t elements,
      const bool columnMajor,
      const std::uint32_t structBytes
    )
    {
      std::uint32_t registers = 1U;
      std::uint32_t elementBytes = columns * 4U;
      if (parameterClass == ParameterClass::Matrix) {
        registers = columnMajor ? columns : rows;
        elementBytes = (registers - 1U) * 16U + (columnMajor ? rows : columns) * 4U;
      } else if (parameterClass == ParameterClass::Struct) {
        registers = (structBytes + 15U) / 16U;
        elementBytes = structBytes;
      }

      Placement placement;
      if (elements == 0U && registers == 1U && parameterClass != ParameterClass::Struct) {
        placement.offset = ((offset % 16U) + elementBytes > 16U) ? AlignUp(offset, 16U) : offset;
        placement.size = elementBytes;
        placement.elementStride = 16U;
        return placement;
      }
      placement.offset = AlignUp(offset, 16U);
      placement.elementStride = std::max<std::uint32_t>(registers, 1U) * 16U;
      placement.size = (std::max<std::uint32_t>(elements, 1U) - 1U) * placement.elementStride + elementBytes;
      return placement;
    }
  } // namespace

  ConstantLayout ComputeConstantLayout(
    const EffectDescription& description
  )
  {
    ConstantLayout layout;
    std::uint32_t offset = 0U;
    for (std::uint32_t index = 0U; index < description.parameters.size(); ++index) {
      const Parameter& parameter = description.parameters[index];
      ConstantSlot slot;
      slot.parameter = index;
      std::uint32_t structBytes = 0U;
      if (parameter.parameterClass == ParameterClass::Struct) {
        const StructType* const structType =
          description.FindStruct(parameter.typeName.substr(parameter.typeName.rfind(' ') + 1U));
        if (structType == nullptr) {
          continue;
        }
        for (const StructMember& member : structType->members) {
          if (
            member.parameterClass != ParameterClass::Scalar && member.parameterClass != ParameterClass::Vector &&
            member.parameterClass != ParameterClass::Matrix
          ) {
            structBytes = 0U;
            break; // nothing the shaders read through $Globals
          }
          const Placement placement =
            PlaceValue(structBytes, member.parameterClass, member.rows, member.columns, member.elements, false, 0U);
          slot.members.push_back(
            ConstantMember{
              placement.offset,
              placement.size,
              placement.elementStride,
              member.rows,
              member.columns,
              std::max<std::uint32_t>(member.elements, 1U),
              member.parameterClass,
              member.scalarType,
            }
          );
          structBytes = placement.offset + placement.size;
        }
        if (structBytes == 0U) {
          continue;
        }
      } else if (
        parameter.parameterClass != ParameterClass::Scalar && parameter.parameterClass != ParameterClass::Vector &&
        parameter.parameterClass != ParameterClass::Matrix
      ) {
        continue;
      }
      const Placement placement = PlaceValue(
        offset,
        parameter.parameterClass,
        parameter.rows,
        parameter.columns,
        parameter.elements,
        parameter.columnMajor,
        structBytes
      );
      slot.offset = placement.offset;
      slot.size = placement.size;
      slot.elementStride = placement.elementStride;
      offset = slot.offset + slot.size;
      layout.slots.push_back(std::move(slot));
    }
    layout.size = offset;
    return layout;
  }

  namespace
  {
    /**
     * What GenerateModernHlsl's body needs from the texture views.
     */
    struct TextureViews
    {
      std::vector<std::vector<TextureDimension>> samplerDimensions;
      std::string list; // the texture array's name; empty without one
    };

    /**
     * Texture views and sampler registers.
     */
    TextureViews BuildTextureViews(
      const std::string_view source,
      EffectDescription& description,
      ModernEffect& modern
    )
    {
      TextureViews views;
      std::map<std::string, std::vector<TextureDimension>> textureDimensions;
      std::vector<std::vector<TextureDimension>>& samplerDimensions = views.samplerDimensions;
      for (const SamplerDesc& sampler : description.samplers) {
        samplerDimensions.push_back(SamplerDimensions(sampler, source));
        if (sampler.texture.empty()) {
          continue;
        }
        std::vector<TextureDimension>& dimensions = textureDimensions[sampler.texture];
        for (const TextureDimension dimension : samplerDimensions.back()) {
          if (std::find(dimensions.begin(), dimensions.end(), dimension) == dimensions.end()) {
            dimensions.push_back(dimension);
          }
        }
      }
      for (const Parameter& parameter : description.parameters) {
        if (parameter.parameterClass != ParameterClass::Texture) {
          continue;
        }
        const auto found = textureDimensions.find(parameter.name);
        if (found == textureDimensions.end()) {
          continue; // never sampled
        }
        for (const TextureDimension dimension : found->second) {
          const std::uint32_t slot = static_cast<std::uint32_t>(modern.textures.size());
          modern.textures.push_back(TextureSlot{parameter.name, dimension, slot});
        }
      }
      // Added in our engine implementation: `texture list[48];`, which the shaders read by number.
      for (const Parameter& parameter : description.parameters) {
        if (parameter.parameterClass != ParameterClass::Texture || parameter.elements == 0U) {
          continue;
        }
        if (
          modern.textureList != 0U || parameter.elements > kTextureListSize || modern.textures.size() > kTextureListSlot
        ) {
          modern.notes.push_back("no registers for the texture array " + parameter.name);
          continue;
        }
        modern.textureList = parameter.elements;
        views.list = parameter.name;
      }
      if (modern.textures.size() > kMaxTextureSlots) {
        modern.notes.push_back("more texture views than the register budget");
      }
      if (description.samplers.size() > kMaxSamplerSlots) {
        modern.notes.push_back("more samplers than the register budget");
      }
      return views;
    }

    /**
     * The functions in the source, by name; the first definition of a name wins.
     */
    std::map<std::string, Function> CollectFunctions(
      const std::vector<Item>& items
    )
    {
      std::map<std::string, Function> functions;
      for (const Item& item : items) {
        Function function;
        if (
          item.braced && item.head.contains('(') && !HasTopLevelAssignment(item.head) &&
          ParseFunctionHead(item.head, function) && !functions.contains(function.name)
        ) {
          functions[function.name] = function;
        }
      }
      return functions;
    }

    /**
     * The role each struct plays in a stage's signature.
     */
    std::map<std::string, SemanticRole> AssignStructRoles(
      EffectDescription& description,
      const std::map<std::string, Function>& functions,
      ModernEffect& modern
    )
    {
      std::map<std::string, SemanticRole> structRoles;
      std::set<std::string> vertexInputStructs;
      const auto isStruct = [&](const std::string& name) {
        return description.FindStruct(name) != nullptr;
      };
      // Roles belong to the struct definition, typedef'd names included.
      const auto baseStruct = [&](const std::string& name) {
        const StructType* const found = description.FindStruct(name);
        return (found != nullptr && !found->aliasOf.empty()) ? found->aliasOf : name;
      };
      for (const Technique& technique : description.techniques) {
        for (const Pass& pass : technique.passes) {
          // A domain function's result goes to the rasterizer, as a vertex shader's does.
          // Its control-point parameters are the vertex shader's output struct.
          if (pass.Tessellated()) {
            const auto domain = functions.find(pass.domainShader.function);
            if (domain != functions.end() && isStruct(domain->second.returnType)) {
              structRoles.emplace(baseStruct(domain->second.returnType), SemanticRole::VertexOutput);
            }
          }
          for (const auto& [reference, stage] :
               {std::pair{&pass.vertexShader, ShaderStage::Vertex}, std::pair{&pass.pixelShader, ShaderStage::Pixel}}) {
            const auto found = functions.find(reference->function);
            if (found == functions.end()) {
              continue;
            }
            const Function& function = found->second;
            if (stage == ShaderStage::Vertex) {
              if (isStruct(function.returnType)) {
                structRoles.emplace(baseStruct(function.returnType), SemanticRole::VertexOutput);
              }
              for (const std::string& parameter : function.parameters) {
                const ParameterParts parts = SplitParameter(parameter);
                if (!isStruct(parts.type)) {
                  continue;
                }
                if (parts.isOut) {
                  structRoles.emplace(baseStruct(parts.type), SemanticRole::VertexOutput);
                } else if (!parts.isUniform) {
                  vertexInputStructs.insert(baseStruct(parts.type));
                }
              }
            } else {
              if (isStruct(function.returnType)) {
                structRoles[baseStruct(function.returnType)] = SemanticRole::PixelOutput;
              }
              for (const std::string& parameter : function.parameters) {
                const ParameterParts parts = SplitParameter(parameter);
                if (!isStruct(parts.type)) {
                  continue;
                }
                if (parts.isOut) {
                  structRoles[baseStruct(parts.type)] = SemanticRole::PixelOutput;
                } else if (!parts.isUniform) {
                  structRoles.emplace(baseStruct(parts.type), SemanticRole::PixelInput);
                }
              }
            }
          }
        }
      }
      for (const std::string& name : vertexInputStructs) {
        const auto found = structRoles.find(name);
        if (found != structRoles.end() && found->second != SemanticRole::PixelOutput) {
          modern.notes.push_back(
            "struct " + name + " is both a vertex input and a stage output; semantics left as written"
          );
          structRoles.erase(found);
        }
      }
      return structRoles;
    }
  } // namespace

  ModernEffect GenerateModernHlsl(
    const std::string_view source,
    EffectDescription& description
  )
  {
    ModernEffect modern;
    const std::vector<Item> items = SplitItems(source);

    TextureViews textureViews = BuildTextureViews(source, description, modern);
    std::vector<std::vector<TextureDimension>>& samplerDimensions = textureViews.samplerDimensions;

    // Added in our engine implementation (ren_ShadowCascades): the lighting shadow samplers read through
    // the atlas when the effect carries the cascade parameter (EffectProgram adds it) and only ever
    // looks them up.
    bool shadowCascades = false;
    {
      const bool declared =
        std::any_of(description.parameters.begin(), description.parameters.end(), [](const Parameter& parameter) {
        return parameter.name == kShadowCascadeParameter && parameter.elements == kShadowCascadeVectors;
      });
      bool lookups = true;
      bool any = false;
      for (const SamplerDesc& sampler : description.samplers) {
        if (IsShadowLookupSampler(sampler)) {
          any = true;
          lookups = lookups && ShadowSamplerOnlyLookedUp(source, sampler);
        }
      }
      shadowCascades = declared && any && lookups;
      if (declared && any && !lookups) {
        gShadowCascadesBlocked.store(true);
        modern.notes.push_back("a shadow sampler is used other than in a tex2D lookup; shadow cascades are off");
      }
    }

    // Added in our engine implementation (ren_RayWaterReflections): water2.fx, given the ray constants
    // (EffectRuntime.cpp), with or without the shadow lookups of the units on the water.
    const auto hasParameter = [&](const std::string_view name) {
      return std::any_of(description.parameters.begin(), description.parameters.end(), [&](const Parameter& parameter) {
        return parameter.name == name;
      });
    };
    const auto hasSampler = [&](const std::string_view name) {
      return std::any_of(description.samplers.begin(), description.samplers.end(), [&](const SamplerDesc& sampler) {
        return sampler.name == name;
      });
    };
    const bool rayWater = gRayQueryShaders && hasParameter(kRayShadowParameter) && hasSampler("SkySampler") &&
      hasSampler("RefractionSampler") && hasParameter("ViewPosition") && hasParameter("WorldToView") &&
      hasParameter("Projection") && hasParameter("ViewportScaleOffset");

    // ---- parameters a function writes -------------------------------------------
    std::map<std::string, const Parameter*> numericParameters;
    for (const Parameter& parameter : description.parameters) {
      if (
        parameter.parameterClass == ParameterClass::Scalar || parameter.parameterClass == ParameterClass::Vector ||
        parameter.parameterClass == ParameterClass::Matrix
      ) {
        numericParameters[parameter.name] = &parameter;
      }
    }

    const std::map<std::string, Function> functions = CollectFunctions(items);
    std::map<std::string, SemanticRole> structRoles = AssignStructRoles(description, functions, modern);

    // ---- the body ---------------------------------------------------------------
    std::string body;
    body.reserve(source.size() + 4096U);
    body += kPrelude;
    if (UseDirect3D9Math()) {
      body += kDirect3D9Math;
    }
    std::size_t cursor = 0U;
    const auto keepGap = [&](const std::size_t until) {
      // Whitespace between items.
      if (until > cursor) {
        body.append(source.substr(cursor, until - cursor));
      }
    };

    for (const Item& item : items) {
      keepGap(item.begin);
      cursor = item.end;
      const std::string& head = item.head;
      const std::string original(source.substr(item.begin, item.end - item.begin));

      if (item.directive) {
        // A preprocessor line stays a line of its own.
        body += original;
        if (original.empty() || original.back() != '\n') {
          body += '\n';
        }
        continue;
      }

      if (
        StartsWithWord(head, "technique") || StartsWithWord(head, "technique10") ||
        StartsWithWord(head, "technique11") || StartsWithWord(head, "BlendState") ||
        StartsWithWord(head, "DepthStencilState") || StartsWithWord(head, "RasterizerState") ||
        StartsWithWord(head, "VertexShader") || StartsWithWord(head, "PixelShader") ||
        StartsWithWord(head, "GeometryShader") || StartsWithWord(head, "HullShader") ||
        StartsWithWord(head, "DomainShader") || StartsWithWord(head, "string")
      ) {
        continue; // the effect description carries these
      }

      // Sampler states.
      const auto sampler =
        std::find_if(description.samplers.begin(), description.samplers.end(), [&](const SamplerDesc& candidate) {
        return candidate.begin == item.begin && candidate.end == item.end;
      });
      if (sampler != description.samplers.end()) {
        const std::size_t index = static_cast<std::size_t>(sampler - description.samplers.begin());
        const auto view = [&](const TextureDimension dimension, const char* const placeholder) -> std::string {
          const auto& dimensions = samplerDimensions[index];
          if (
            sampler->texture.empty() || std::find(dimensions.begin(), dimensions.end(), dimension) == dimensions.end()
          ) {
            return placeholder;
          }
          return sampler->texture + ViewSuffix(dimension);
        };
        char declaration[256]{};
        std::snprintf(
          declaration,
          sizeof(declaration),
          "SamplerState scfa_smp_%s : register(s%u);\n",
          sampler->name.c_str(),
          static_cast<unsigned>(index)
        );
        body += declaration;
        const char* const maker =
          (shadowCascades && IsShadowLookupSampler(*sampler)) ? "scfa_make_shadow_sampler(" : "scfa_make_sampler(";
        body += "#define " + sampler->name + " " + maker + view(TextureDimension::Texture2D, "scfa_null2D") + ", " +
          view(TextureDimension::TextureCube, "scfa_nullCube") + ", " +
          view(TextureDimension::Texture3D, "scfa_null3D") + ", scfa_smp_" + sampler->name + ")\n";
        continue;
      }

      // Parameters.
      const auto parameter =
        std::find_if(description.parameters.begin(), description.parameters.end(), [&](const Parameter& candidate) {
        return candidate.begin == item.begin && candidate.end == item.end;
      });
      if (parameter != description.parameters.end()) {
        if (parameter->parameterClass == ParameterClass::Texture) {
          if (parameter->elements != 0U && parameter->name == textureViews.list) {
            body += "Texture2D " + parameter->name + "[" + std::to_string(parameter->elements) + "] : register(t" +
              std::to_string(kTextureListSlot) + ");\n";
          }
          for (const TextureSlot& slot : modern.textures) {
            if (slot.parameter == parameter->name) {
              char declaration[256]{};
              std::snprintf(
                declaration,
                sizeof(declaration),
                "%s %s%s : register(t%u);\n",
                ViewType(slot.dimension),
                slot.parameter.c_str(),
                ViewSuffix(slot.dimension),
                static_cast<unsigned>(slot.slot)
              );
              body += declaration;
            }
          }
        } else if (numericParameters.contains(parameter->name) || parameter->parameterClass == ParameterClass::Struct) {
          body += GlobalDeclaration(*parameter) + "\n";
          if (rayWater && parameter->name == kRayShadowParameter) {
            body += kRayWaterScene;
            body += kRayWaterHelpers;
          }
          if (shadowCascades && parameter->name == kShadowCascadeParameter) {
            body += kShadowCascadeHelpers;
          }
        }
        // Anything else (strings, sampler parameters without state) has no shader-side form.
        continue;
      }

      if (!item.braced) {
        // Static globals, typedefs, prototypes.
        body += ReplaceSamplerTypes(original);
        continue;
      }

      if (StartsWithWord(head, "struct")) {
        const std::string name = Trim(head.substr(6U));
        const auto role = structRoles.find(name);
        if (role == structRoles.end()) {
          body += ReplaceSamplerTypes(original);
        } else {
          body +=
            "struct " + name + "\n{\n" + RewriteStructSemantics(ReplaceSamplerTypes(item.body), role->second) + "};";
        }
        continue;
      }

      Function function;
      if (head.contains('(') && !HasTopLevelAssignment(head) && ParseFunctionHead(head, function)) {
        // A function: local copies of the parameters it writes.
        std::string functionBody = item.body;
        if (description.direct3D9PassStates && function.name == "AlphaTestD3D10") {
          // The effects' D3D10 stand-in for the alpha test. Direct3D 9 never
          // ran it (#ifdef DIRECT3D10) and tested the pass state instead, which
          // the entry wrappers now emulate; some calls also test another value
          // (water2 passes a float4, so it tests red, not the alpha it returns).
          functionBody = " ";
        }
        std::string copies;
        for (const auto& [name, global] : numericParameters) {
          bool shadowed = false;
          for (const std::string& parameterText : function.parameters) {
            if (SplitParameter(parameterText).name == name) {
              shadowed = true;
            }
          }
          if (shadowed || DeclaresIdentifier(functionBody, name) || !AssignsIdentifier(functionBody, name)) {
            continue;
          }
          functionBody = ReplaceIdentifier(functionBody, name, "scfa_local_" + name);
          std::string type = LocalCopyType(*global);
          copies += " " + type + " scfa_local_" + name +
            (global->elements != 0U ? "[" + std::to_string(global->elements) + "]" : "") + " = " + name + ";";
        }
        const std::size_t open = original.find('{', original.find(')'));
        if (rayWater) {
          functionBody = PassWaterRays(functionBody, body.contains("ScfaWaterSceneZ("));
        }
        body += ReplaceSamplerTypes(original.substr(0U, open)) + "{" + copies + ReplaceSamplerTypes(functionBody) + "}";
        continue;
      }

      // Initializer lists and anything else braced at top level.
      body += ReplaceSamplerTypes(original);
    }
    keepGap(source.size());

    // ---- entry points -------------------------------------------------------------
    std::map<std::tuple<ShaderStage, std::string, std::string>, std::string> entryNames;
    std::string wrappers;
    for (Technique& technique : description.techniques) {
      for (Pass& pass : technique.passes) {
        const bool tessellated = pass.Tessellated();
        const bool namedTessellation = !pass.hullShader.function.empty() || !pass.domainShader.function.empty();
        for (const auto& [reference, stage] :
             {std::pair{&pass.vertexShader, ShaderStage::Vertex},
              std::pair{&pass.pixelShader, ShaderStage::Pixel},
              std::pair{&pass.hullShader, ShaderStage::Hull},
              std::pair{&pass.domainShader, ShaderStage::Domain}}) {
          if (reference->function.empty()) {
            continue;
          }
          if (stage == ShaderStage::Hull || stage == ShaderStage::Domain) {
            if (!tessellated) {
              modern.notes.push_back(
                "technique " + technique.name + ": a hull shader needs a domain shader and the reverse; ignored"
              );
              reference->function.clear();
              continue;
            }
            const std::string arguments = Squeeze(reference->arguments);
            const auto key = std::make_tuple(stage, reference->function, arguments);
            const auto known = entryNames.find(key);
            if (known != entryNames.end()) {
              reference->entry = known->second;
              continue;
            }
            const auto found = functions.find(reference->function);
            if (found == functions.end()) {
              modern.notes.push_back(
                "technique " + technique.name + ": shader function " + reference->function + " not found"
              );
              reference->function.clear();
              continue;
            }
            const Function& function = found->second;
            const unsigned index = static_cast<unsigned>(modern.entries.size());
            char name[64]{};
            std::snprintf(name, sizeof(name), "scfa_entry_%s_%u", stage == ShaderStage::Hull ? "hs" : "ds", index);

            // The call: varying parameters take `varying` in order, uniform ones the
            // pass's arguments or their defaults. The control-point type is the type of
            // the first (hull) or second (domain) varying parameter.
            std::vector<std::string> uniformArguments;
            if (!arguments.empty()) {
              for (const std::string& argument : SplitTopLevel(arguments, ',')) {
                uniformArguments.push_back(Trim(argument));
              }
            }
            const std::vector<std::string> varying = (stage == ShaderStage::Hull)
              ? std::vector<std::string>{"scfa_patch[0]", "scfa_patch[1]", "scfa_patch[2]"}
              : std::vector<std::string>{"scfa_weights", "scfa_patch[0]", "scfa_patch[1]", "scfa_patch[2]"};
            std::string callArguments;
            std::string pointType;
            std::size_t nextVarying = 0U;
            std::size_t nextUniform = 0U;
            for (const std::string& parameterText : function.parameters) {
              const ParameterParts parts = SplitParameter(parameterText);
              if (!callArguments.empty()) {
                callArguments += ", ";
              }
              if (parts.isUniform) {
                if (nextUniform < uniformArguments.size()) {
                  callArguments += uniformArguments[nextUniform++];
                } else {
                  const std::size_t equals = parameterText.find('=');
                  callArguments +=
                    (equals != std::string::npos) ? Trim(parameterText.substr(equals + 1U)) : std::string("0");
                }
                continue;
              }
              if (nextVarying == (stage == ShaderStage::Hull ? 0U : 1U)) {
                pointType = parts.type;
              }
              callArguments += (nextVarying < varying.size()) ? varying[nextVarying] : std::string("0");
              ++nextVarying;
            }
            if (nextVarying != varying.size() || pointType.empty()) {
              modern.notes.push_back(
                "technique " + technique.name + ": " + function.name + " needs " + std::to_string(varying.size()) +
                " varying parameters"
              );
              reference->function.clear();
              continue;
            }
            const std::string call = function.name + "(" + callArguments + ")";
            const std::string patch = "InputPatch<" + pointType + ", 3> scfa_patch";
            if (stage == ShaderStage::Hull) {
              char constants[64]{};
              std::snprintf(constants, sizeof(constants), "scfa_hsconst_%u", index);
              wrappers += std::string("scfa_tess_factors ") + constants + "(" + patch +
                ")\n{\n    float4 scfa_f = " + call +
                ";\n    scfa_tess_factors scfa_r;\n    scfa_r.edges[0] = scfa_f.x;\n    scfa_r.edges[1] = scfa_f.y;\n"
                "    scfa_r.edges[2] = scfa_f.z;\n    scfa_r.inside = scfa_f.w;\n    return scfa_r;\n}\n";
              wrappers +=
                std::string(
                  "[domain(\"tri\")]\n[partitioning(\"fractional_odd\")]\n[outputtopology(SCFA_TESS_TOPOLOGY)]\n"
                  "[outputcontrolpoints(3)]\n[patchconstantfunc(\""
                ) +
                constants + "\")]\n[maxtessfactor(64.0)]\n" + pointType + " " + name + "(" + patch +
                ", uint scfa_id : SV_OutputControlPointID)\n{\n    return scfa_patch[scfa_id];\n}\n";
            } else {
              wrappers += "[domain(\"tri\")]\n" + function.returnType + " " + name +
                "(scfa_tess_factors scfa_factors, float3 scfa_weights : SV_DomainLocation, const OutputPatch<" +
                pointType + ", 3> scfa_patch)\n{\n    return " + call + ";\n}\n";
            }
            modern.entries.push_back(ShaderEntry{stage, function.name, arguments, name});
            entryNames.emplace(key, name);
            reference->entry = name;
            continue;
          }
          const std::string arguments = Squeeze(reference->arguments);
          // The Direct3D 9 alpha test is part of the pixel entry: one per test.
          const std::optional<AlphaTestDesc> alphaTest = (stage == ShaderStage::Pixel) ? pass.alphaTest : std::nullopt;
          const std::string alphaTestKey = alphaTest.has_value()
            ? "|alphatest(" + std::to_string(alphaTest->func) + "," + std::to_string(alphaTest->ref) + ")"
            : std::string();
          const auto key = std::make_tuple(stage, reference->function, arguments + alphaTestKey);
          const auto known = entryNames.find(key);
          if (known != entryNames.end()) {
            reference->entry = known->second;
            continue;
          }
          const auto found = functions.find(reference->function);
          if (found == functions.end()) {
            modern.notes.push_back(
              "technique " + technique.name + ": shader function " + reference->function + " not found"
            );
            continue;
          }
          const Function& function = found->second;
          char name[64]{};
          std::snprintf(
            name,
            sizeof(name),
            "scfa_entry_%s_%u",
            stage == ShaderStage::Vertex ? "vs" : "ps",
            static_cast<unsigned>(modern.entries.size())
          );

          std::vector<std::string> uniformArguments;
          if (!arguments.empty()) {
            for (const std::string& argument : SplitTopLevel(arguments, ',')) {
              uniformArguments.push_back(Trim(argument));
            }
          }
          std::string parameters;
          std::string callArguments;
          std::size_t nextUniform = 0U;
          std::map<std::string, std::string> inputsBySemantic;
          for (const std::string& parameterText : function.parameters) {
            const ParameterParts parts = SplitParameter(parameterText);
            if (!callArguments.empty()) {
              callArguments += ", ";
            }
            if (parts.isUniform) {
              if (nextUniform < uniformArguments.size()) {
                callArguments += uniformArguments[nextUniform++];
              } else {
                // A uniform parameter the pass leaves out takes its default.
                const std::size_t equals = parameterText.find('=');
                callArguments +=
                  (equals != std::string::npos) ? Trim(parameterText.substr(equals + 1U)) : std::string("0");
              }
              continue;
            }
            if (!parts.isOut && !parts.semantic.empty()) {
              // Two inputs on one semantic (mesh.fx reads NORMAL0 as `normal`
              // and NORMAL as `UnusedNormal`): FXC bound both to one
              // register; DXIL refuses the overlap, so the second reads the first.
              const auto [semanticName, semanticIndex] = SplitSemantic(parts.semantic);
              const std::string key = semanticName + (semanticIndex.empty() ? std::string("0") : semanticIndex);
              const auto earlier = inputsBySemantic.find(key);
              if (earlier != inputsBySemantic.end()) {
                callArguments += "(" + parts.type + ")" + earlier->second;
                continue;
              }
              inputsBySemantic.emplace(key, parts.name);
            }
            callArguments += parts.name;
            std::string semantic = parts.semantic;
            if (!semantic.empty()) {
              const SemanticRole role = (stage == ShaderStage::Vertex) ? SemanticRole::VertexOutput
                : parts.isOut                                          ? SemanticRole::PixelOutput
                                                                       : SemanticRole::PixelInput;
              if (stage == ShaderStage::Pixel || parts.isOut) {
                semantic = ModernSemantic(semantic, role);
              }
            }
            if (!parameters.empty()) {
              parameters += ", ";
            }
            parameters += parts.modifiers + ReplaceSamplerTypes(parts.type) + " " + parts.name + parts.suffix +
              (semantic.empty() ? std::string() : " : " + semantic);
          }
          std::string returnSemantic = function.semantic;
          if (!returnSemantic.empty()) {
            returnSemantic = ModernSemantic(
              returnSemantic, stage == ShaderStage::Vertex ? SemanticRole::VertexOutput : SemanticRole::PixelOutput
            );
          }
          const bool returnsVoid = (function.returnType == "void");
          // The pixel colour the wrapper post-processes: the float4 the
          // function returns, or the first member of its output struct.
          std::string colour;
          if (stage == ShaderStage::Pixel && function.returnType == "float4") {
            colour = "scfa_output";
          } else if (stage == ShaderStage::Pixel) {
            for (const StructType& type : description.structs) {
              if (
                type.name == function.returnType && !type.members.empty() && type.members.front().typeName == "float4"
              ) {
                colour = "scfa_output." + type.members.front().name;
              }
            }
          }
          std::string post;
          if (!colour.empty() && alphaTest.has_value()) {
            // D3D9 compares the alpha the blender receives, in 8-bit units.
            static constexpr const char* kComparisons[] = {
              "false",
              "false",
              "scfa_alpha < scfa_ref",
              "scfa_alpha == scfa_ref",
              "scfa_alpha <= scfa_ref",
              "scfa_alpha > scfa_ref",
              "scfa_alpha != scfa_ref",
              "scfa_alpha >= scfa_ref",
              "true",
            };
            post += "    uint scfa_alpha = (uint)round(saturate(" + colour +
              ".a) * 255.0);\n    uint scfa_ref = " + std::to_string(alphaTest->ref) + "u;\n    if (!(" +
              kComparisons[alphaTest->func] + ")) discard;\n";
          } else if (alphaTest.has_value()) {
            modern.notes.push_back(
              "technique " + technique.name + ": alpha test on " + function.name + " without a float4 colour"
            );
          }
          if (!colour.empty() && NanCheckRequested()) {
            // Diagnostics: a pixel whose colour is NaN or infinite turns magenta.
            post += "    if (any(isnan(" + colour + ")) || any(isinf(" + colour + "))) " + colour +
              " = float4(1, 0, 1, 1);\n";
          }
          const std::string signature = function.returnType + " " + name + "(" + parameters + ")" +
            (returnSemantic.empty() ? std::string() : " : " + returnSemantic);
          const std::string call = function.name + "(" + callArguments + ")";
          if (post.empty()) {
            wrappers += signature + "\n{\n    " + (returnsVoid ? "" : "return ") + call + ";\n}\n";
          } else {
            wrappers += signature + "\n{\n    " + function.returnType + " scfa_output = " + call + ";\n" + post +
              "    return scfa_output;\n}\n";
          }

          modern.entries.push_back(ShaderEntry{stage, function.name, arguments, name, alphaTestKey});
          entryNames.emplace(key, name);
          reference->entry = name;
        }
        // A hull or domain function that couldn't be wrapped, or one named without the other, leaves the pass
        // with neither, and it says so (ProgramEffect::TechniqueCompiles fails it).
        if (namedTessellation && (pass.hullShader.function.empty() || pass.domainShader.function.empty())) {
          pass.hullShader = ShaderReference{};
          pass.domainShader = ShaderReference{};
          pass.tessellationDropped = true;
        }
      }
    }

    modern.hlsl = std::move(body);
    modern.hlsl += "\n// ---- entry points (generated) ----\n";
    modern.hlsl += wrappers;
    modern.constants = ComputeConstantLayout(description);
    return modern;
  }
} // namespace scfa::gal::effects
