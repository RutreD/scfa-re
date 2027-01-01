// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lighting/ModernLightingPatch.h"

#include <cstddef>
#include <initializer_list>
#include <string>

namespace moho::lighting
{
  namespace
  {
    /**
     * What both effects share: the parameters, the colour conversions and the sun's response. The parameters are set
     * every frame (ModernLighting.cpp BindFrame).
     */
    constexpr const char* kCommonCode = R"HLSL(
// ---- modern lighting (ModernLightingPatch.cpp, ren_ModernLighting) ----
float4 scfaModernLight = float4(1.4, 1.1, 0.75, 0.7);   // sun strength, sky strength, exposure, share of the reflection kept
float4 scfaModernLight2 = float4(0.5, 0.5, 1, 7);       // fill share, ambient share, 1 = the curve is applied here, sky mip
float4 scfaSkyLight = float4(0, 0, 0, 0);               // rgb: the sky's light on level ground (linear), added to the ground's fill
// The map's own light in linear light, the same for every pixel (ModernLighting.cpp BindModernMapLight).
float4 scfaSunLinear = float4(1, 1, 1, 0);              // rgb: the sun's, times the map's multiplier and the sun's strength
float4 scfaFillLinear = float4(0, 0, 0, 0);             // rgb: the shadow side's, from the shadow fill and the ambient colour;
                                                        // w: how much hollows of the ground darken

float3 ScfaLinear(float3 c)
{
    return pow(max(c, 0), 2.2);
}

// Linear light to what the frame stores: exposed, through the filmic curve unless the HDR pass applies one, encoded.
float3 ScfaToFrame(float3 c)
{
    c = max(c * scfaModernLight.z, 0);
    if (scfaModernLight2.z > 0.5) {
        c = saturate(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14));
    }
    return pow(c, 1.0 / 2.2);
}

// The reflected share of the environment for a surface of facing reflectance f0, as a polynomial fit of the
// integrated GGX response over roughness and viewing angle.
float3 ScfaEnvironmentResponse(float3 f0, float roughness, float nDotV)
{
    float4 r = roughness * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
    float bias = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
    float2 scaleBias = float2(-1.04, 1.04) * bias + r.zw;
    return f0 * scaleBias.x + scaleBias.y;
}

// The sun's response per unit of its irradiance: Lambert plus a GGX highlight (Smith visibility, Schlick fresnel)
// whose strength is `highlight`. `f90` is what it mirrors at a grazing view: 1 for a closed surface, less for soil.
// Multiply by the sun's light, n.l and the shadow.
float3 ScfaSunResponse(float3 diffuseColor, float3 f0, float f90, float roughness, float highlight, float3 n, float3 v, float3 l)
{
    float3 h = normalize(v + l);
    float nDotL = saturate(dot(n, l));
    float nDotV = abs(dot(n, v)) + 0.001;
    float nDotH = saturate(dot(n, h));
    float alpha = roughness * roughness;
    float alpha2 = alpha * alpha;
    float spread = nDotH * nDotH * (alpha2 - 1) + 1;
    float distribution = alpha2 / (3.14159265 * spread * spread);
    float k = alpha * 0.5;
    float visibility = 0.25 / ((nDotL * (1 - k) + k) * (nDotV * (1 - k) + k));
    float3 fresnel = f0 + (max(f90, f0) - f0) * pow(1 - saturate(dot(v, h)), 5);
    return diffuseColor + distribution * visibility * fresnel * (highlight * 3.14159265);
}

// The map's own light for the shadow side, brighter on what faces up.
float3 ScfaMapFill(float3 n)
{
    return scfaFillLinear.rgb * (0.75 + 0.25 * n.y);
}
)HLSL";

    /**
     * mesh.fx: the units' PBR() with linear light, the sky from the environment cube.
     */
    constexpr const char* kMeshCode = R"HLSL(
float4 scfaGroundLight = float4(0, 0, 0, 0);            // rgb: the light the ground throws up (linear), w: 1 when known

float3 ScfaEnvironment(float3 direction, float mip)
{
    // (no texCUBElod in this dialect: the gradient picks the mip, as PBR() does)
    float s = exp2(mip) / 256;
    return texCUBEgrad(environmentSampler, direction, float3(s, 0, 0), float3(0, s, 0)).rgb;
}

float3 ScfaModernMeshPBR(NORMALMAPPED_VERTEX vertex, float3 albedo, float metallic, float roughness, float3 n, uniform bool hiDefShadows, float facingSpecular, float ao)
{
    float3 v = normalize(vertex.viewDirection);
    if (vertex.depth.x < 0) {
        facingSpecular *= 0.05;   // the reflection of a dielectric mostly goes under water
    }
    roughness = clamp(roughness, 0.05, 1);
    float3 base = ScfaLinear(albedo);
    float3 f0 = lerp(float3(facingSpecular, facingSpecular, facingSpecular), base, metallic);
    float3 diffuseColor = base * (1 - metallic);

    float shadow = ComputeShadow(vertex.shadow, hiDefShadows);
    float3 color = ScfaSunResponse(diffuseColor, f0, 1, roughness, scfaModernLight.w, n, v, sunDirection) * scfaSunLinear.rgb * (saturate(dot(n, sunDirection)) * shadow);

    float mip = scfaModernLight2.w;
    // what faces down sees the ground, not the cube's floor
    float below = saturate(0.5 - 0.5 * n.y);
    float3 env = lerp(ScfaLinear(ScfaEnvironment(n, mip)), scfaGroundLight.rgb, below * scfaGroundLight.w);
    float3 skyDiffuse = env + ScfaMapFill(n);
    // metal sees the ground in what it mirrors below the horizon, the edge softer the rougher it is
    float3 r = reflect(-v, n);
    float mirrorBelow = saturate(0.5 - 0.5 * r.y / max(roughness, 0.2)) * scfaGroundLight.w;
    float3 skyMirror = lerp(ScfaLinear(ScfaEnvironment(r, roughness * mip)), scfaGroundLight.rgb, mirrorBelow);
    float nDotV = abs(dot(n, v)) + 0.001;
    color += (diffuseColor * skyDiffuse + skyMirror * ScfaEnvironmentResponse(f0, roughness, nDotV) * scfaModernLight.w) * (scfaModernLight.y * ao);
    return ScfaToFrame(color);
}
)HLSL";

    /**
     * mesh.fx: trees, rocks and the other things a map places. Their textures were painted for the old light and are
     * far darker than what they show, leaves most of all. A forest is drawn many layers deep, so what is the same for
     * the whole frame comes from the engine (BindPropLight) and no cube is read.
     */
    constexpr const char* kPropCode = R"HLSL(
float4 scfaPropLight = float4(1, 0, 0, 0);   // x: 1 lights props this way; y: how much snow lies on the ground, 0 to 1
float4 scfaPropSun = float4(1, 1, 1, 1.37);  // rgb: the sun's light, linear and exposed; w: how much brighter leaves are shown
float4 scfaPropUp = float4(0, 0, 0, 0.35);   // rgb: the light on what faces up, away from the sun; w: the share of the sun that comes through leaves
float4 scfaPropDown = float4(0, 0, 0, 0);    // rgb: the light on what faces down; w: how dark rock may be, squared

// cut: 1 for a texture cut out by its alpha; height: how far over the water the pixel lies
float3 ScfaModernProp(float3 albedo, float2 uv, float cut, float3 n, float3 v, float gloss, float shadow, float height)
{
    // The texture's smallest level: its mean colour, and in alpha the share that is there, 1 unless it is cut into leaves.
    float4 whole = tex2Dbias(albedoSampler, float4(uv, 0, 12));
    float leaves = cut * saturate((0.95 - whole.a) * 12);
    float facing = dot(n, sunDirection);
    // the sun comes through needles and leaves, yellower, and gets round inside a crown where its shadow map says none does
    float through = leaves * scfaPropUp.w * (0.4 + 0.6 * saturate(-facing)) * (0.3 + 0.7 * shadow);
    // a crown is open to the sky on all sides, not the way one flat card of it faces
    float open = 0.5 + 0.5 * lerp(n.y, 1, 0.5 * leaves);
    float mean = max(dot(whole.rgb * whole.rgb, float3(0.2126, 0.7152, 0.0722)), 0.004);
    float snow = 0;
    float3 needles = 1;
    [branch] if (scfaPropLight.y > 0) {
        // Snow lies on what faces up; of a crown the top is all that shows from above, whichever way its cards face.
        // It takes the bright parts of the texture first, the outer needles and the edges of a stone.
        float up = lerp(n.y, max(n.y, v.y), 0.75 * leaves);
        float grain = saturate(0.5 * sqrt(dot(albedo * albedo, float3(0.2126, 0.7152, 0.0722)) / mean));
        // gone by the time the ground's last patches melt
        float lying = saturate((scfaPropLight.y - 0.2) / 0.8);
        snow = (height > 0.05 || surfaceElevation <= 0 ? 0.92 : 0) * saturate(lying * 6) * saturate((0.7 * up + 0.5 * grain - lerp(1.2, 0.5, lying)) / 0.25);
        // what shows between the snow is wet and in its shade: darker and less yellow than in summer
        needles = lerp(1, float3(0.6, 0.7, 0.8), leaves * lying);
    }
    float3 light = scfaPropSun.rgb * (saturate(facing) * shadow + through * lerp(float3(1.1, 1.15, 0.6), 0.95, snow)) + lerp(scfaPropDown.rgb, scfaPropUp.rgb, open);
    // The upright needles of a pine catch little light and are shown brighter; a round crown lies open to the sun, its
    // leaves shade each other, and shown brighter it glowed over dark ground.
    // Some rocks were painted darker than any stone is: those are lifted as a whole, so their cracks stay.
    albedo *= lerp(sqrt(sqrt(1 + scfaPropDown.w / (mean * mean))), lerp(scfaPropSun.w, 0.85, saturate(n.y)), leaves) * needles;
    albedo = lerp(albedo, float3(0.92, 0.94, 0.96), snow);
    float3 color;
    [branch] if (scfaModernLight2.z > 0.5) {
        color = ScfaLinear(albedo) * light;
        color = pow(saturate(color * (2.51 * color + 0.03) / (color * (2.43 * color + 0.59) + 0.14)), 1.0 / 2.2);
    } else {
        color = albedo * pow(max(light, 0), 1.0 / 2.2);   // the frame holds encoded colour: only the light has to be encoded
    }
    float glint = saturate(dot(reflect(sunDirection, n), -v));
    glint *= glint;
    glint *= glint;
    return color + saturate(sunDiffuse) * (0.3 * gloss * shadow * glint * glint);
}
)HLSL";

    /**
     * terrain.fx: the ground. No environment cube here (the effect is at its sampler limit): the sky's light comes from
     * the map's fill and ambient colours plus scfaSkyLight.
     */
    constexpr const char* kTerrainCode = R"HLSL(
// The shine of ground without roughness of its own: what its textures say, as far as the map wants any. Most maps set
// 0.31, which counts as all of it; a third of them set 0.
float ScfaGroundShine(float textureShine)
{
    return saturate(textureShine) * saturate(SpecularColor.x * 3.25);
}

// `shine` 0 is dry soil, which mirrors nothing at any angle, 1 a smooth closed surface.
float ScfaGroundRoughness(float shine)
{
    return lerp(0.95, 0.75, shine);
}

float3 ScfaGroundSky(float3 n)
{
    return ScfaMapFill(n) + scfaSkyLight.rgb * (0.6 + 0.4 * saturate(n.y));
}

// The dynamic lights go on top of the result (LightEffectPatch), as they do on the classic colour.
float3 ScfaModernGround(float3 n, float2 ground, float3 v, float3 albedo, float3 f0, float f90, float roughness, float shadow, float occlusion)
{
    // The sides of a crack keep some of the sun and the sky off its bottom. Both by the same: where the sky gives most
    // of the light, in the evening and at night, a deeper cut turned every dent of the ground black.
    float crease = 0.5 + 0.5 * ScfaGroundCrease(ground);
    occlusion *= crease;
    shadow *= crease;
    float3 base = ScfaLinear(albedo);
    float3 color = ScfaSunResponse(base, f0, f90, roughness, scfaModernLight.w, n, v, SunDirection) * scfaSunLinear.rgb * (saturate(dot(n, SunDirection)) * shadow);
    color += base * ScfaGroundSky(n) * (scfaModernLight.y * occlusion);
    return ScfaToFrame(color);
}
)HLSL";

    constexpr const char* kCreaseSkyCode = R"HLSL(
// How much of the sky a hollow or a ridge of the relief sees. The normals of a hollow lean towards each other, those of
// a ridge apart: how fast they do so along the ground, per pixel.
float ScfaCreaseSky(float2 groundX, float2 groundY, float2 leanX, float2 leanY, float strength)
{
    float area = groundX.x * groundY.y - groundX.y * groundY.x;
    float apart = leanX.x * groundY.y - leanY.x * groundX.y + leanY.y * groundX.x - leanX.y * groundY.x;
    apart *= (area < 0 ? -1 : 1) / sqrt(max(abs(area), 1e-10));
    return 1 + strength * clamp(6 * apart, -0.7, 0.2);
}
)HLSL";

    /**
     * Where the pixel lies in the ground's picture of normals, noted as the shader reads its own (SampleScreen), and
     * the four beside it. The changes ddx() and ddy() give are the same for two by two pixels and showed as blocks.
     */
    constexpr const char* kCreaseCode = R"HLSL(
float ScfaGroundCrease(float2 ground)
{
    float2 groundX = ddx(ground);
    float2 groundY = ddy(ground);
    float2 pixel = float2(ddx(scfaNormalAt.x), ddy(scfaNormalAt.y));
    float crease = 1;
    [branch] if (scfaFillLinear.w > 0 && scfaNormalAt.x >= 0) {
        // stored halved, so the difference of two pixels apart is the change over one
        float2 leanX = tex2Dlod(NormalSampler, float4(scfaNormalAt + float2(pixel.x, 0), 0, 0)).xz -
                       tex2Dlod(NormalSampler, float4(scfaNormalAt - float2(pixel.x, 0), 0, 0)).xz;
        float2 leanY = tex2Dlod(NormalSampler, float4(scfaNormalAt + float2(0, pixel.y), 0, 0)).xz -
                       tex2Dlod(NormalSampler, float4(scfaNormalAt - float2(0, pixel.y), 0, 0)).xz;
        crease = ScfaCreaseSky(groundX, groundY, leanX, leanY, scfaFillLinear.w);
    }
    return crease;
}
)HLSL";

    /**
     * A file that reads the normals another way is lit without the creases.
     */
    constexpr const char* kNoCreaseCode = R"HLSL(
float ScfaGroundCrease(float2 ground)
{
    return 1;
}
)HLSL";

    std::size_t Count(
      const std::string& text,
      const std::string& needle,
      const std::size_t from = 0,
      const std::size_t to = std::string::npos
    )
    {
      std::size_t n = 0;
      for (std::size_t p = text.find(needle, from); p != std::string::npos && p < to; p = text.find(needle, p + 1)) {
        ++n;
      }
      return n;
    }

    /**
     * The end of the function body that starts at `begin`: the first closing brace at the start of a line.
     */
    std::size_t BodyEnd(
      const std::string& text,
      const std::size_t begin
    )
    {
      return text.find("\n}\n", begin);
    }
  } // namespace

  PatchResult PatchMeshLighting(
    std::string& source
  )
  {
    PatchResult result;
    if (source.find(kLightParameter) != std::string::npos) {
      result.error = "mesh.fx: already patched";
      return result;
    }
    const std::string head = "float3 PBR(\n    NORMALMAPPED_VERTEX vertex,";
    if (Count(source, head) != 1) {
      result.error = "mesh.fx: PBR() not found exactly once";
      return result;
    }
    for (const char* needed :
         {"float3      sunDiffuse;",
          "float3      sunAmbient;",
          "float3      shadowFill;",
          "samplerCUBE environmentSampler"}) {
      if (Count(source, needed) != 1) {
        result.error = std::string("mesh.fx: declaration not found: ") + needed;
        return result;
      }
    }
    const std::size_t begin = source.find(head);
    const std::size_t end = BodyEnd(source, begin);
    if (
      end == std::string::npos ||
      Count(source, "float shadow = ComputeShadow(vertex.shadow, hiDefShadows);", begin, end) != 1
    ) {
      result.error = "mesh.fx: the body of PBR() changed";
      return result;
    }
    std::string text = source;
    // the new PBR() after the old one, which keeps its body under another name (nothing calls it any more)
    const std::string wrapper =
      "\n\nfloat3 PBR(\n    NORMALMAPPED_VERTEX vertex,\n    float3 albedo,\n    float metallic,\n    float "
      "roughness,\n"
      "    float3 n,\n    uniform bool hiDefShadows,\n    float facingSpecular = .04,\n    float ao = 1\n) : "
      "COLOR0\n{\n"
      "    return ScfaModernMeshPBR(vertex, albedo, metallic, roughness, n, hiDefShadows, facingSpecular, ao);\n}\n";
    text.insert(end + 2, wrapper);
    text.replace(begin, head.size(), "float3 ScfaClassicPBR(\n    NORMALMAPPED_VERTEX vertex,");
    text.insert(begin, std::string(kCommonCode) + kMeshCode + "\n");
    source = std::move(text);
    result.patched = true;
    result.sites = 1;
    return result;
  }

  PatchResult PatchPropLighting(
    std::string& source
  )
  {
    PatchResult result;
    if (source.find(kLightParameter) == std::string::npos || source.find(kPropParameter) != std::string::npos) {
      result.error = "mesh.fx: the units' lighting isn't in it, or the props' is already";
      return result;
    }
    // Near trees, rocks and deposits; burnt trees; stones and ice with a texture that is not cut out; and the far
    // trees, which have no normal map. Missiles and some units draw with the same shaders: HardwareMeshBatch marks
    // them in material.w and they keep FAF's light.
    struct Site
    {
      const char* head;
      const char* shadow;  // the shadow as it reads it
      const char* classic; // the line that makes the colour
      const char* modern;
    };
    static constexpr Site kSites[] = {
      {"float4 NormalMappedPS( NORMALMAPPED_VERTEX vertex,",
       "ComputeShadow( vertex.shadow, hiDefShadows)",
       "    float3 color = albedo.rgb * ( emissive.r + light + phongMultiplicative) + phongAdditive;\n",
       "    if (!maskAlbedo && !glow && scfaPropLight.x > 0.5 && vertex.material.w < 0.5) { color = "
       "ScfaModernProp(albedo.rgb, vertex.texcoord0.xy, alphaTestEnable ? 1 : 0, normal, vertex.viewDirection, "
       "specular.g, scfaPropShadow, vertex.depth.x) + albedo.rgb * emissive; }   // modern lighting\n"},
      {"float4 BlackenedNormalMappedPS( NORMALMAPPED_VERTEX vertex,",
       "ComputeShadow( vertex.shadow, hiDefShadows)",
       "    float3 color = albedo.rgb * ( emissive.r + light + phongMultiplicative) + phongAdditive;\n",
       "    if (!maskAlbedo && !glow && scfaPropLight.x > 0.5 && vertex.material.w < 0.5) { color = "
       "ScfaModernProp(albedo.rgb, vertex.texcoord0.xy, alphaTestEnable ? 1 : 0, normal, vertex.viewDirection, "
       "specular.g, scfaPropShadow, vertex.depth.x) + albedo.rgb * emissive; }   // modern lighting\n"},
      {"float4 NormalMappedTerrainPS( NORMALMAPPED_VERTEX vertex )",
       "ComputeShadow(vertex.shadow, true)",
       "    float3 color = light * albedo.rgb;\n",
       "    if (scfaPropLight.x > 0.5 && vertex.material.w < 0.5) { color = ScfaModernProp(albedo.rgb, "
       "vertex.texcoord0.xy, 0, normal, vertex.viewDirection, 0, scfaPropShadow, vertex.depth.x); }   // modern "
       "lighting\n"},
      {"float4 VertexNormalPS_HighFidelity( VERTEXNORMAL_VERTEX vertex,",
       "ComputeShadow( vertex.shadow, hiDefShadows)",
       "    float3 color = vertex.color.rgb * albedo.rgb * light;\n",
       "    if (scfaPropLight.x > 0.5 && vertex.material.w < 0.5) { color = ScfaModernProp(vertex.color.rgb * "
       "albedo.rgb, vertex.texcoord0.xy, alphaTestEnable ? 1 : 0, vertex.normal, vertex.viewDirection, 0, "
       "scfaPropShadow, vertex.depth.x); }   // modern lighting\n"},
    };
    const std::string lightHead = "    float3 light = ComputeLight( dotLightNormal, ";
    std::string text = source;
    for (const Site& site : kSites) {
      const std::string shadow = site.shadow;
      const std::size_t begin = Count(text, site.head) == 1 ? text.find(site.head) : std::string::npos;
      const std::size_t end = begin == std::string::npos ? std::string::npos : BodyEnd(text, begin);
      if (
        end == std::string::npos || Count(text, shadow, begin, end) != 1 || Count(text, lightHead, begin, end) != 1 ||
        Count(text, site.classic, begin, end) != 1
      ) {
        result.error = std::string("mesh.fx: changed: ") + site.head;
        return result;
      }
      const std::size_t colorAt = text.find(site.classic, begin) + std::string(site.classic).size();
      text.insert(colorAt, site.modern);
      // the shadow map is read once, for both
      text.replace(text.find(shadow, begin), shadow.size(), "scfaPropShadow");
      const std::size_t readAt = std::min(text.find("scfaPropShadow", begin), text.find(lightHead, begin));
      text.insert(text.rfind('\n', readAt) + 1U, "    float scfaPropShadow = " + shadow + ";\n");
      ++result.sites;
    }
    // the sky's picture the old light mirrors is read only for it
    const std::string mirror =
      "    float3 environment = texCUBE( environmentSampler, reflect( -vertex.viewDirection, normal));\n";
    const std::size_t nearBody = text.find(kSites[0].head);
    if (const std::size_t end = BodyEnd(text, nearBody); Count(text, mirror, nearBody, end) == 1) {
      text.replace(
        text.find(mirror, nearBody),
        mirror.size(),
        "    float3 environment = 0;\n    [branch] if (maskAlbedo || glow || scfaPropLight.x < 0.5) { environment = "
        "texCUBE( environmentSampler, reflect( -vertex.viewDirection, normal)).rgb; }\n"
      );
    }
    text.insert(std::min(text.find(kSites[0].head), text.find(kSites[3].head)), std::string(kPropCode) + "\n");
    source = std::move(text);
    result.patched = true;
    return result;
  }

  PatchResult PatchTerrainLighting(
    std::string& source
  )
  {
    PatchResult result;
    if (source.find(kLightParameter) != std::string::npos) {
      result.error = "terrain.fx: already patched";
      return result;
    }
    const std::string litAnchor = "// calculate the lit pixels\nfloat4 CalculateLighting(";
    const std::string pbrHead =
      "float3 PBR(VS_OUTPUT inV, float3 albedo, float3 n, float roughness, float waterDepth) {";
    if (Count(source, litAnchor) != 1 || Count(source, pbrHead) != 1) {
      result.error = "terrain.fx: CalculateLighting or PBR() not found exactly once";
      return result;
    }

    // CalculateLighting: the modern colour in place of the classic one, before the water's tint.
    const std::size_t litBegin = source.find(litAnchor);
    const std::size_t litEnd = BodyEnd(source, litBegin);
    const std::string mapping = "    light = LightingMultiplier * light + ShadowFillColor * ( 1 - light );\n";
    const std::string classicColor = "    color.rgb = light * inAlbedo;\n";
    if (
      litEnd == std::string::npos || Count(source, mapping, litBegin, litEnd) != 1 ||
      Count(source, classicColor, litBegin, litEnd) != 1 ||
      source.find(mapping, litBegin) > source.find(classicColor, litBegin)
    ) {
      result.error = "terrain.fx: the light term of CalculateLighting changed";
      return result;
    }

    // PBR(): the modern colour in place of the classic one at its end.
    const std::size_t pbrBegin = source.find(pbrHead);
    const std::size_t pbrEnd = BodyEnd(source, pbrBegin);
    const std::string pbrReturn = "\n    return color;\n}\n";
    // where the closing lines start ("\n}\n" ends them)
    const std::size_t returnAt = pbrEnd == std::string::npos ? std::string::npos : pbrEnd + 3 - pbrReturn.size();
    if (
      pbrEnd == std::string::npos || pbrEnd < pbrBegin + pbrReturn.size() ||
      source.compare(returnAt, pbrReturn.size(), pbrReturn) != 0
    ) {
      result.error = "terrain.fx: the end of PBR() changed";
      return result;
    }
    for (const char* needed :
         {"float3 v = normalize(-inV.mViewDirection);",
          "float3 F0 = float3(facingSpecular, facingSpecular, facingSpecular);"}) {
      if (Count(source, needed, pbrBegin, pbrEnd) != 1) {
        result.error = std::string("terrain.fx: PBR() changed: ") + needed;
        return result;
      }
    }

    const std::string screenHead = "float4 SampleScreen(sampler inSampler, float4 inTex)\n";
    const std::string screenReturn = "    return tex2Dproj( inSampler, inTex );\n";
    const std::string screenRead = screenHead + "{\n    inTex.xy *=  ViewportScale;\n" +
      "    inTex.xy += (ViewportOffset * inTex.w);\n" + screenReturn;
    const bool creases = Count(source, screenRead) == 1 && source.find(screenRead) < litBegin;

    std::string text = source;
    // from the back, so the earlier positions stay valid
    const bool pbrFirst = pbrBegin < litBegin;
    const auto patchPbr = [&]() {
      text.insert(
        returnAt + 1,
        "    color = ScfaModernGround(n, inV.mTexWT.xy, v, albedo, F0, 1, roughness, shadow, "
        "ambientOcclusion);   // modern lighting\n"
      );
    };
    const auto patchLit = [&]() {
      const std::size_t colorAt = text.find(classicColor, litBegin);
      text.insert(
        colorAt + classicColor.size(),
        "    float scfaShine = ScfaGroundShine(specAmount);\n"
        "    color.rgb = ScfaModernGround(inNormal, worldTerrain.xy, -viewDirection, inAlbedo, float3(0.04, 0.04, "
        "0.04) * "
        "scfaShine, scfaShine, ScfaGroundRoughness(scfaShine), shadow, "
        "ambientOcclusion);   // modern lighting\n"
      );
      text.insert(
        litBegin,
        std::string(kCommonCode) + kCreaseSkyCode + (creases ? kCreaseCode : kNoCreaseCode) + kTerrainCode + "\n"
      );
    };
    if (pbrFirst) {
      patchLit();
      // (the insertions above lie after PBR())
      patchPbr();
    } else {
      patchPbr();
      patchLit();
    }
    if (creases) {
      const std::string note =
        "    scfaNormalAt = inTex.xy / inTex.w;   // modern lighting: the creases read beside it\n";
      text.insert(text.find(screenRead) + screenRead.size() - screenReturn.size(), note);
      text.insert(text.find(screenHead), "static float2 scfaNormalAt = -1;\n");
    }
    source = std::move(text);
    result.patched = true;
    result.sites = 2;
    return result;
  }
} // namespace moho::lighting
