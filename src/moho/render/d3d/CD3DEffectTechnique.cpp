// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectContext.hpp"
#include "scfa/gal/EffectMacro.hpp"
#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/TextureContext.h"
#include "moho/console/CConCommand.h"
#include "moho/mesh/MeshBoneEffectPatch.h"
#include "moho/mesh/MeshDepthFirstPatch.h"
#include "moho/render/EffectCover.h"
#include "moho/render/EffectCoverPatch.h"
#include "moho/render/GroundSlope.h"
#include "moho/render/GroundSlopePatch.h"
#include "moho/render/LeanBloom.h"
#include "moho/render/LeanBloomShader.h"
#include "moho/render/lights/LightEffectPatch.h"
#include "moho/render/lights/LightFeeds.h"
#include "moho/render/shadow/ShadowEffectPatch.h"
#include "moho/render/shadow/ShadowFilter.h"
#include "moho/render/lighting/ModernLighting.h"
#include "moho/render/lighting/ModernLightingPatch.h"
#include "moho/render/lights/PropsMaterialPatch.h"
#include "moho/render/lights/WreckGlowPatch.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleLowRes.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/particles/ParticleRamp.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/QuadShare.h"
#include "moho/render/Weather.h"
#include "moho/render/WeatherD3D9.h"
#include "moho/render/WeatherSnow.h"
#include "moho/terrain/water/RiverFlow.h"
#include "moho/terrain/water/RiverFlowBind.h"
#include "moho/terrain/water/WaterBanks.h"
#include "moho/terrain/water/WaterBanksBind.h"
#include "moho/terrain/TerrainDecalEarlyOut.h"
#include "moho/terrain/TerrainTessellation.h"
#include "moho/terrain/TerrainDecalPatch.h"
#include "moho/terrain/TerrainNormalsBlocks.h"
#include "moho/terrain/TerrainStrataPatch.h"
#include "moho/terrain/TerrainStrataSkip.h"
#include "moho/terrain/water/TerrainWaterLevelPatch.h"
#include "moho/terrain/water/TerrainWaterLevels.h"
#include "moho/terrain/water/WaterEffectPatch.h"
#include "moho/terrain/water/WaterOcean.h"
#include "moho/terrain/water/WaterQuality.h"
#include "moho/terrain/water/WaterReflectionPatch.h"
#include "moho/terrain/water/WaterReflections.h"
#include "moho/terrain/water/WaterSimulation.h"

namespace moho
{
  fa::string GetEngineVersion();

  bool ren_TerrainTessellation = false;

  TConVar<bool> gTConVar_ren_TerrainTessellation(
    "ren_TerrainTessellation",
    "Direct3D 12 and Vulkan: split the terrain into fine triangles near the camera and sink them where the ground "
    "texture is darker than its surroundings, so cracks and gaps between rocks get real depth "
    "(scfa/effects/terrain_tess.fx). Rebuilds the terrain effect the first time it is turned on. "
    "Off by default.",
    &ren_TerrainTessellation
  );

  bool ren_WaterDetail = true;

  TConVar<bool> gTConVar_ren_WaterDetail(
    "ren_WaterDetail",
    "Direct3D 9, 12 and Vulkan, high graphics fidelity: draw the water with scfa/effects/water_hd.fx (swell along "
    "the wind, a sun path that widens with distance, sun sparkles, colour by depth, a soft waterline and foam lapping "
    "at the shore) instead of FAF's water. Live. On by default; 0 draws FAF's water.",
    &ren_WaterDetail
  );

  namespace
  {
    using Implementation = CD3DEffect::Technique::Implementation;

    using IntAnnotationTree = Implementation::IntAnnotationTree;
    using StringAnnotationTree = Implementation::StringAnnotationTree;
    using TechniqueSet = CD3DEffect::TechniqueSet;

    /**
     * MSVC8's `std::set` handed out a mutable iterator. This container follows the modern rule and makes the element
     * const, so the edit needs saying out loud - the key the tree orders on is `mName`, and nothing below touches it.
     */
    [[nodiscard]] CD3DEffect::Technique& MutableTechnique(
      const TechniqueSet::iterator it
    ) noexcept
    {
      return const_cast<CD3DEffect::Technique&>(*it);
    }

    /**
     * Added in our engine implementation (issue #307).
     *
     * The technique MSDF text draws with, appended to `primbatcher.fx`, which is FAF's game data. It
     * uses that file's vertex shader, sampler and variables. The distance range in screen pixels comes
     * as a constant rather than from `fwidth`, so it stays within `ps_2_0` for Direct3D 9.
     */
    constexpr const char kMsdfTechniqueSource[] = R"fx(

float MsdfPixelRange = 1.0;

float4 MsdfTextPS(
    float4 Pos : POSITION,
    float4 Diff : COLOR0,
    float2 Tex1 : TEXCOORD0) : COLOR
{
    float3 field = tex2D(LinearSampler, Tex1).rgb;
    float median = max(min(field.r, field.g), min(max(field.r, field.g), field.b));
    float4 color = Diff;
    color.a *= saturate(MsdfPixelRange * (median - 0.5) + 0.5) * AlphaMultiplier;
    return color;
}

technique TMsdfText
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Disable )
        RasterizerState( Rasterizer_Cull_None )

#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0;
        AlphaFunc = Greater;
#endif

        VertexShader = compile vs_1_1 PrimBatcherVS();
        PixelShader = compile ps_2_0 MsdfTextPS();
    }
}
)fx";

  } // namespace

  bool ren_EditorMeshOutline = false;

  namespace
  {
    /**
     * Added in our engine implementation (ren_EditorMeshOutline, the map editor's hovered prop): appended to FAF's
     * `mesh.fx`, using its vertex inputs, `ComputeWorldMatrix`, `CompatSwizzle`, `albedoSampler`, matrices and
     * NormalMappedAlpha's shaders. `EditorOutline`: the model's front faces pushed out along their normals by a share
     * of their distance to the camera, so the rim is about the same width on the screen at any zoom, in the instance's
     * colour, drawn after the water and before the effects with no depth test. An inverted hull (back faces) drew
     * nothing on FAF's rocks, open domes sunk into the ground with no back faces seen from above, and its rim was
     * under the terrain anyway. `EditorPropOver`, NormalMappedAlpha's passes after the effects with no depth test,
     * then draws the prop again over the shell's middle, so only the rim stays. `EditorOutlineAlpha` cuts out by the
     * albedo's alpha as the alpha-tested props do (trees' leaf cards), with the pass states NormalMappedAlpha uses.
     */
    constexpr const char kEditorOutlineSource[] = R"fx(

VERTEXNORMAL_VERTEX EditorOutlineVS(
    float3 position : POSITION0,
    float3 normal : NORMAL0,
    float3 UnusedTangent : TANGENT,
    float3 UnusedBinormal : BINORMAL,
    float4 texcoord0 : TEXCOORD0,
    int boneIndex[4] : BLENDINDICES,
    float3 row0 : TEXCOORD1,
    float3 row1 : TEXCOORD2,
    float3 row2 : TEXCOORD3,
    float3 row3 : TEXCOORD4,
    anim_t anim : TEXCOORD5,
    float4 material : TEXCOORD6,
    float4 color : COLOR0,
    uniform float width,
    uniform bool sway
)
{
    VERTEXNORMAL_VERTEX vertex = (VERTEXNORMAL_VERTEX)0;
    CompatSwizzle(color);
    int bone = anim.y + boneIndex[0];
    float4x4 worldMatrix = ComputeWorldMatrix( bone, row0, row1, row2, row3);
    float4 world = mul( float4(position,1), worldMatrix);
    if (sway) {
        // UndulatingNormalMappedVS's wind, so the shell moves with a swaying tree.
        float sinSq = sin( 0.05 * time - dot(windDirection, row3.xyz));
        world.xyz += 0.003 * position.y * sinSq * sinSq * windDirection;
    }
    float3 worldNormal = normalize( mul( normal, (float3x3)worldMatrix));
    float distance = abs( mul( world, viewMatrix).z);
    world.xyz += worldNormal * distance * width;
    vertex.position = mul( world, mul( viewMatrix, projMatrix));
    vertex.texcoord0 = texcoord0;
    vertex.color = color;
    vertex.normal = worldNormal;
    vertex.material = material;
    return vertex;
}

float4 EditorOutlinePS( VERTEXNORMAL_VERTEX vertex) : COLOR0
{
    return float4( vertex.color.rgb, 1);
}

float4 EditorOutlineAlphaPS( VERTEXNORMAL_VERTEX vertex) : COLOR0
{
    return float4( vertex.color.rgb, tex2D( albedoSampler, vertex.texcoord0.xy).a);
}

// The shell: the prop's front faces pushed out, drawn after the water and before the effects over everything (no
// depth test or write), so the rim shows even where the prop is sunk into the ground; EditorPropOver then draws the prop
// again over its middle.
technique EditorOutline_HighFidelity
<
    int fidelity = FIDELITY_HIGH;
    string abstractTechnique = "EditorOutline";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
        VertexShader = compile vs_1_1 EditorOutlineVS(0.002, false);
        PixelShader = compile ps_2_0 EditorOutlinePS();
    }
}

technique EditorOutline_MedFidelity
<
    int fidelity = FIDELITY_MEDIUM;
    string abstractTechnique = "EditorOutline";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
        VertexShader = compile vs_1_1 EditorOutlineVS(0.002, false);
        PixelShader = compile ps_2_0 EditorOutlinePS();
    }
}

technique EditorOutline_LowFidelity
<
    int fidelity = FIDELITY_LOW;
    string abstractTechnique = "EditorOutline";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
        VertexShader = compile vs_1_1 EditorOutlineVS(0.002, false);
        PixelShader = compile ps_2_0 EditorOutlinePS();
    }
}

technique EditorOutlineAlpha_HighFidelity
<
    int fidelity = FIDELITY_HIGH;
    string abstractTechnique = "EditorOutlineAlpha";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 EditorOutlineVS(0.002, false);
        PixelShader = compile ps_2_0 EditorOutlineAlphaPS();
    }
}

technique EditorOutlineAlpha_MedFidelity
<
    int fidelity = FIDELITY_MEDIUM;
    string abstractTechnique = "EditorOutlineAlpha";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 EditorOutlineVS(0.002, false);
        PixelShader = compile ps_2_0 EditorOutlineAlphaPS();
    }
}

technique EditorOutlineAlpha_LowFidelity
<
    int fidelity = FIDELITY_LOW;
    string abstractTechnique = "EditorOutlineAlpha";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 EditorOutlineVS(0.002, false);
        PixelShader = compile ps_2_0 EditorOutlineAlphaPS();
    }
}

technique EditorOutlineAlphaSway_HighFidelity
<
    int fidelity = FIDELITY_HIGH;
    string abstractTechnique = "EditorOutlineAlphaSway";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 EditorOutlineVS(0.0007, true);
        PixelShader = compile ps_2_0 EditorOutlineAlphaPS();
    }
}

technique EditorOutlineAlphaSway_MedFidelity
<
    int fidelity = FIDELITY_MEDIUM;
    string abstractTechnique = "EditorOutlineAlphaSway";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 EditorOutlineVS(0.0007, true);
        PixelShader = compile ps_2_0 EditorOutlineAlphaPS();
    }
}

technique EditorOutlineAlphaSway_LowFidelity
<
    int fidelity = FIDELITY_LOW;
    string abstractTechnique = "EditorOutlineAlphaSway";
    int renderStage = STAGE_POSTWATER + STAGE_PREEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 EditorOutlineVS(0.0007, false);
        PixelShader = compile ps_2_0 EditorOutlineAlphaPS();
    }
}

// The prop again over the shell's middle: NormalMappedAlpha's passes (most props' shader), drawn after the effects,
// without a depth test (drawn again, the prop's own depth didn't match closely enough to pass), so it shows over what
// stands in front of it, as an editor's highlight does.
technique EditorPropOver_HighFidelity
<
    int fidelity = FIDELITY_HIGH;
    string abstractTechnique = "EditorPropOver";
    int renderStage = STAGE_POSTWATER + STAGE_POSTEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_2_a NormalMappedPS(false,false,true,  true, d3d_Greater, 0x80 );
    }
}

technique EditorPropOver_MedFidelity
<
    int fidelity = FIDELITY_MEDIUM;
    string abstractTechnique = "EditorPropOver";
    int renderStage = STAGE_POSTWATER + STAGE_POSTEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_2_a NormalMappedPS(false,false,false,  true, d3d_Greater, 0x80 );
    }
}

technique EditorPropOver_LowFidelity
<
    int fidelity = FIDELITY_LOW;
    string abstractTechnique = "EditorPropOver";
    int renderStage = STAGE_POSTWATER + STAGE_POSTEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 VertexNormalVS();
        PixelShader = compile ps_2_0 VertexNormalPS_LowFidelity( true, d3d_Greater, 0x80 );
    }
}

// The swaying props (UndulatingNormalMappedAlpha: the trees) drawn again the same way, swaying as they do.
technique EditorPropOverSway_HighFidelity
<
    int fidelity = FIDELITY_HIGH;
    string abstractTechnique = "EditorPropOverSway";
    int renderStage = STAGE_POSTWATER + STAGE_POSTEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 UndulatingNormalMappedVS();
        PixelShader = compile ps_2_a NormalMappedPS(false,false,true,  true, d3d_Greater, 0x80 );
    }
}

technique EditorPropOverSway_MedFidelity
<
    int fidelity = FIDELITY_MEDIUM;
    string abstractTechnique = "EditorPropOverSway";
    int renderStage = STAGE_POSTWATER + STAGE_POSTEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 UndulatingNormalMappedVS();
        PixelShader = compile ps_2_a NormalMappedPS(false,false,false,  true, d3d_Greater, 0x80 );
    }
}

technique EditorPropOverSway_LowFidelity
<
    int fidelity = FIDELITY_LOW;
    string abstractTechnique = "EditorPropOverSway";
    int renderStage = STAGE_POSTWATER + STAGE_POSTEFFECT;
    int parameter = PARAM_FRACTIONCOMPLETE;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_CW )
        DepthState( Depth_Disable )
#ifndef DIRECT3D10
        AlphaTestEnable = true;
        AlphaRef = 0x80;
        AlphaFunc = Greater;
#endif
        VertexShader = compile vs_1_1 VertexNormalVS();
        PixelShader = compile ps_2_0 VertexNormalPS_LowFidelity( true, d3d_Greater, 0x80 );
    }
}


// ---- FAF Studio's mesh terrain, as the map editor draws a mesh map (editor/view/EdMapSceneMesh.cpp, BakeMeshMaterial
// packs the material into the five samplers): texcoord0.xy the layers' coordinates (they tile), .zw the second set (the
// light masks'). albedo / secondary: the two layers; normals: layer A's normal x, y and layer B's; lookup: layer A's
// glow and highlight, then layer B's; specular: 2 x 2 tiles, light masks 0, 1 (alpha: the layers' blend), 2, and the
// constants tile (four bands: the void colour and the fade on; the shadow fill colour and its pull; the fade's level
// and span in 16 bits each; the alpha test's reference).

float3 EditorMeshLinear( float3 c)
{
    return pow( max( c, 0.0001), 2.2);
}

// A light mask's tile at the second coordinates (wrapping), with the unwrapped coordinates' gradients (no mip jump at
// the wrap).
float4 EditorMeshLightTile( float2 uv, float2 tile, float2 gx, float2 gy)
{
    float2 t = clamp( frac( uv), 0.002, 0.998);
    return tex2Dgrad( specularSampler, ( t + tile) * 0.5, gx * 0.5, gy * 0.5);
}

float4 EditorMeshConstant( float band)
{
    return tex2Dlod( specularSampler, float4( 0.75, 0.5 + ( band + 0.5) * 0.125, 0, 0));
}

float EditorMeshWord( float high, float low)
{
    return ( floor( high * 255.0 + 0.5) * 256.0 + floor( low * 255.0 + 0.5)) / 65535.0;
}

float3 EditorMeshNormal( float2 xy)
{
    float2 n = xy * 2 - 1;
    return float3( n, sqrt( saturate( 1 - dot( n, n))));
}

float4 EditorMeshTerrainPS( NORMALMAPPED_VERTEX vertex, uniform bool lightMasks, uniform bool alphaTest) : COLOR0
{
    if ( 1 == mirrored ) clip( vertex.depth.x);
    float2 uv = vertex.texcoord0.xy;
    float2 uv2 = vertex.texcoord0.zw;
    float2 gx = ddx( uv2);
    float2 gy = ddy( uv2);
    float4 l0 = EditorMeshLightTile( uv2, float2( 0, 0), gx, gy);
    float4 l1 = EditorMeshLightTile( uv2, float2( 1, 0), gx, gy);
    float4 l2 = EditorMeshLightTile( uv2, float2( 0, 1), gx, gy);
    float4 voidColor = EditorMeshConstant( 0);
    float4 fill = EditorMeshConstant( 1);
    float4 fade = EditorMeshConstant( 2);
    float blend = lightMasks ? l1.a : 0;
    float4 diffuse = lerp( tex2D( albedoSampler, uv), tex2D( secondarySampler, uv), blend);
    if ( alphaTest ) clip( diffuse.a - EditorMeshConstant( 3).r);
    float4 packed = tex2D( normalsSampler, uv);
    float3 n = normalize( lerp( EditorMeshNormal( packed.xy), EditorMeshNormal( packed.zw), blend));
    float3 world = normalize( n.x * vertex.tangent + n.y * vertex.binormal + n.z * vertex.normal);
    // Lit where the shadow map holds nothing for this point: zoomed out past ren_ShadowLOD the light camera isn't
    // fitted (the map cleared, its matrix the last one or none), and the whole map would fail the depth test.
    float3 shadowAt = float3( vertex.shadow.xy / vertex.shadow.w, vertex.shadow.z);
    float shadow = all( shadowAt == saturate( shadowAt)) ? ComputeShadow( vertex.shadow, true) : 1.0;
    float4 masks = tex2D( lookupSampler, uv);
    float2 mask = lerp( masks.xy, masks.zw, blend); // glow, highlight (with Studio's strength)
    float3 view = normalize( vertex.viewDirection);
    float3 reflection = -reflect( view, world);
    float specular = pow( max( 0.000001, dot( sunDirection, reflection)), 20.0) * shadow;
    float3 color;
    if ( lightMasks ) {
        // Studio's radiosity normal mapping: each light mask weighted by the normal over its basis direction, the fill
        // in a moving shadow, the glow, the sun highlight, then the tone curve.
        float3 dp = saturate( float3( dot( n, float3( 0.81649658, 0.0, 0.57735027)),
                                      dot( n, float3( -0.40824829, 0.70710678, 0.57735027)),
                                      dot( n, float3( -0.40824829, -0.70710678, 0.57735027))));
        float3 light = dp.x * EditorMeshLinear( l0.rgb) + dp.y * EditorMeshLinear( l1.rgb) + dp.z * EditorMeshLinear( l2.rgb);
        float3 shade = min( fill.rgb, light * 0.4);
        light = lerp( light, shade, ( 1 - shadow) * fill.a * max( l0.a, 0.5));
        light = lerp( light, 1.0, mask.x);
        float3 highlight = sunDiffuse * mask.y * specular * l0.a;
        color = pow( EditorMeshLinear( diffuse.rgb) * light + highlight, 1.0 / 2.2);
        color = min( color, 0.7) + 0.3 * ( 1.0 - exp( max( color - 0.7, 0.0) / -0.3));
    } else {
        // No light masks (an OBJ just imported): the sun as the game's models take it, the glow, the highlight.
        float3 light = ComputeLight( dot( sunDirection, world), shadow);
        color = lerp( light * diffuse.rgb, diffuse.rgb, mask.x) + sunDiffuse * mask.y * specular;
    }
    color = ApplyWaterColor( vertex.depth.x, vertex.viewDirection, color);
    // The fade into the void colour below the haze level (canyon maps; off with water).
    float height = vertex.depth.x + surfaceElevation;
    float level = EditorMeshWord( fade.r, fade.g) * 4096.0 - 1024.0;
    float span = max( EditorMeshWord( fade.b, fade.a) * 4096.0, 0.001);
    float haze = saturate( ( level - height) / span) * voidColor.a;
    color = lerp( color, voidColor.rgb, haze);
    return FINISH_PIXEL( float4( color, 0.4 * mask.x * ( 1.0 - haze)), vertex);
}

// Sky pieces (SC2's): they follow the camera (their instance placed at the camera less the map's middle each frame),
// just in front of the far plane, unlit, blended over what is behind. The fill uses the same far plane.
NORMALMAPPED_VERTEX EditorMeshSkyVS(
    float3 position : POSITION0,
    float3 normal : NORMAL0,
    float3 tangent : TANGENT0,
    float3 binormal : BINORMAL0,
    float4 texcoord0 : TEXCOORD0,
    int boneIndex[4] : BLENDINDICES,
    float3 row0 : TEXCOORD1,
    float3 row1 : TEXCOORD2,
    float3 row2 : TEXCOORD3,
    float3 row3 : TEXCOORD4,
    anim_t anim : TEXCOORD5,
    float4 material : TEXCOORD6,
    float4 color : COLOR0,
    float1 colorLookup : TEXCOORD7
)
{
    NORMALMAPPED_VERTEX vertex = NormalMappedVS( position, normal, tangent, binormal, texcoord0, boneIndex, row0, row1,
                                                 row2, row3, anim, material, color, colorLookup);
    vertex.position.z = vertex.position.w * 0.99999;
    return vertex;
}

float4 EditorMeshSkyPS( NORMALMAPPED_VERTEX vertex) : COLOR0
{
    return FINISH_PIXEL( tex2D( albedoSampler, vertex.texcoord0.xy), vertex);
}

// The fill to the horizon past the mesh (Studio's): at the far plane, so it shows only where nothing else was drawn;
// the deep water's colour, or the void's, unlit.
float4 EditorMeshFillPS( NORMALMAPPED_VERTEX vertex) : COLOR0
{
    return FINISH_PIXEL( float4( tex2D( albedoSampler, vertex.texcoord0.xy).rgb, 0), vertex);
}

technique EditorMeshTerrain
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(true, false);
    }
}

technique EditorMeshTerrainAlpha
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(true, true);
    }
}

technique EditorMeshTerrainSun
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(false, false);
    }
}

technique EditorMeshTerrainSunAlpha
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(false, true);
    }
}

technique EditorMeshTerrainBoth
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None_Bias_Neg001 )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(true, false);
    }
}

technique EditorMeshTerrainAlphaBoth
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None_Bias_Neg001 )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(true, true);
    }
}

technique EditorMeshTerrainSunBoth
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None_Bias_Neg001 )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(false, false);
    }
}

technique EditorMeshTerrainSunAlphaBoth
<
    string depthTechnique = "Depth";
    string cartographicTechnique = "CartographicFeature";
    int renderStage = STAGE_DEPTH + STAGE_REFLECTION + STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGBA )
        RasterizerState( Rasterizer_Cull_None_Bias_Neg001 )
        DepthState( Depth_Enable_Less )
        VertexShader = compile vs_1_1 NormalMappedVS();
        PixelShader = compile ps_3_0 EditorMeshTerrainPS(false, true);
    }
}

technique EditorMeshSky
<
    int renderStage = STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_LessEqual_Write_None )
        VertexShader = compile vs_1_1 EditorMeshSkyVS();
        PixelShader = compile ps_2_0 EditorMeshSkyPS();
    }
}

technique EditorMeshSkyAdd
<
    int renderStage = STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_One_Write_RGB )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_LessEqual_Write_None )
        VertexShader = compile vs_1_1 EditorMeshSkyVS();
        PixelShader = compile ps_2_0 EditorMeshSkyPS();
    }
}

technique EditorMeshFill
<
    int renderStage = STAGE_PREWATER + STAGE_PREEFFECT;
    int parameter = PARAM_UNUSED;
>
{
    pass P0
    {
        AlphaState( AlphaBlend_Disable_Write_RGB )
        RasterizerState( Rasterizer_Cull_None )
        DepthState( Depth_Enable_LessEqual_Write_None )
        VertexShader = compile vs_1_1 EditorMeshSkyVS();
        PixelShader = compile ps_2_0 EditorMeshFillPS();
    }
}
)fx";

    [[nodiscard]] scfa::MemBuffer<char> AppendSource(
      const scfa::MemBuffer<char>& source,
      const char* const tail,
      const std::size_t tailBytes
    )
    {
      const std::size_t sourceBytes = source.Size();
      scfa::MemBuffer<char> merged = scfa::AllocMemBuffer(sourceBytes + 1u + tailBytes);
      std::memcpy(merged.data(), source.data(), sourceBytes);
      merged.data()[sourceBytes] = '\n'; // the source may end without one
      std::memcpy(merged.data() + sourceBytes + 1u, tail, tailBytes);
      return merged;
    }

    /**
     * Added in our engine implementation (ren_TerrainTessellation).
     */
    [[nodiscard]] scfa::MemBuffer<const char> TerrainTessellationSource(
      const scfa::gal::DeviceContext* const deviceContext,
      FWaitHandleSet* const waitHandleSet
    )
    {
      if (
        deviceContext == nullptr ||
        (deviceContext->mDeviceType != scfa::gal::DeviceApi::Direct3D12 &&
         deviceContext->mDeviceType != scfa::gal::DeviceApi::Vulkan)
      ) {
        return {};
      }
      fa::string mountedPath{};
      (void)waitHandleSet->mHandle->FindFile(&mountedPath, "/scfa/effects/terrain_tess.fx", nullptr);
      if (mountedPath.empty()) {
        scfa::Logf("terrain: /scfa/effects/terrain_tess.fx not found; no terrain tessellation");
        return {};
      }
      return DISK_MemoryMapFile(mountedPath.c_str());
    }

    /**
     * The detailed water technique, `scfa/effects/water_hd.fx` next to the executable (data/scfa in the repository),
     * appended to FAF's `water2.fx` on Direct3D 9, 12 and Vulkan.
     */
    [[nodiscard]] scfa::MemBuffer<const char> WaterDetailSource(
      const scfa::gal::DeviceContext* const deviceContext,
      FWaitHandleSet* const waitHandleSet
    )
    {
      if (
        deviceContext == nullptr ||
        (deviceContext->mDeviceType != scfa::gal::DeviceApi::Direct3D9 &&
         deviceContext->mDeviceType != scfa::gal::DeviceApi::Direct3D12 &&
         deviceContext->mDeviceType != scfa::gal::DeviceApi::Vulkan)
      ) {
        return {};
      }
      fa::string mountedPath{};
      (void)waitHandleSet->mHandle->FindFile(&mountedPath, "/scfa/effects/water_hd.fx", nullptr);
      if (mountedPath.empty()) {
        scfa::Logf("water: /scfa/effects/water_hd.fx not found; no detailed water");
        return {};
      }
      return DISK_MemoryMapFile(mountedPath.c_str());
    }

    /**
     * Decides whether an effect is compiled with FAF_BONE_TEXTURE, which makes FAF's mesh.fx read the skinning palette
     * from a vertex texture (see `HardwareMeshBatch::UsesBoneTexture`).
     */
    [[nodiscard]] bool WantsBoneTextureVariant(
      const scfa::gal::DeviceContext* const deviceContext,
      const scfa::MemBuffer<const char>& source
    )
    {
      constexpr std::string_view kMacroName = "FAF_BONE_TEXTURE";

      if (deviceContext == nullptr || scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType)) {
        return false;
      }

      const char* const text = source.GetPtr(0U, 0U);
      if (text == nullptr || !std::string_view(text, source.Size()).contains(kMacroName)) {
        return false;
      }

      if (CFG_GetArgOption("/nobonetexture", 0U, nullptr)) {
        return false;
      }

      return scfa::gal::SupportsVertexTextureFormat(scfa::gal::kTextureFormatFloat4);
    }

    /**
     * A lane counts as defined once it has been given a non-empty name. Every lane is constructed up front.
     */
    [[nodiscard]] bool HasConstructedLaneName(
      const Implementation& lane
    ) noexcept
    {
      return lane.mName.mySize != 0U;
    }

    [[nodiscard]] std::int32_t ResolveGraphicsFidelityIndex()
    {
      return graphics_Fidelity;
    }

    /**
     * Added in our engine implementation (ren_TechniqueMemo): the techniques each effect's `SetTechnique`
     * resolved. A lookup built a whole `Technique` (three lanes, each with a string and two maps) as its
     * search key, then had the gal effect search its techniques by name and allocate a new technique object,
     * for every batch of every pass. An effect's entry holds its gal effect and the fidelity it was resolved
     * at, and is dropped when either changes, when the effect loads a file and when it is destroyed - before
     * its gal effect is released, so no technique outlives the effect it came from. Only successful
     * resolutions are kept, so an invalid fidelity definition still logs at each call.
     */
    bool ren_TechniqueMemo = true;
    TConVar<bool> gTConVar_ren_TechniqueMemo(
      "ren_TechniqueMemo",
      "An effect finds a technique it selected before in a small table (1, the default), or looks it up by name each "
      "time (0). Read at each selection.",
      &ren_TechniqueMemo
    );

    struct EffectTechniqueMemo
    {
      static constexpr std::size_t kTechniques = 24U;
      const scfa::gal::Effect* galEffect = nullptr;
      std::int32_t fidelity = 0;
      std::vector<std::pair<std::string, std::shared_ptr<scfa::gal::EffectTechnique>>> techniques;
    };

    struct TechniqueMemoTable
    {
      std::mutex mutex;
      std::unordered_map<const CD3DEffect*, EffectTechniqueMemo> effects;
    };

    [[nodiscard]] TechniqueMemoTable& GetTechniqueMemoTable()
    {
      // Never destroyed: an effect still alive at exit would otherwise have its techniques released after
      // the device is gone.
      static TechniqueMemoTable* const table = new TechniqueMemoTable();
      return *table;
    }

    void ForgetEffectTechniques(
      const CD3DEffect* const effect
    )
    {
      TechniqueMemoTable& table = GetTechniqueMemoTable();
      EffectTechniqueMemo dropped;
      {
        const std::lock_guard<std::mutex> lock(table.mutex);
        const auto found = table.effects.find(effect);
        if (found == table.effects.end()) {
          return;
        }
        dropped = std::move(found->second);
        table.effects.erase(found);
      }
    }
  } // namespace

  /**
   * Initializes one technique implementation lane with empty annotation trees.
   */
  CD3DEffect::Technique::Implementation::Implementation() = default;

  /**
   * Initializes one implementation lane and copies one lane-name string.
   */
  CD3DEffect::Technique::Implementation::Implementation(
    const fa::string& implementationName
  )
  {
    mName.assign(implementationName, 0U, fa::string::npos);
  }

  /**
   * Destroys both annotation trees and releases the implementation name.
   */
  CD3DEffect::Technique::Implementation::~Implementation()
  {
    mName.tidy(true, 0U);
  }

  /**
   * Copies the lane name and both annotation trees from the source lane.
   */
  CD3DEffect::Technique::Implementation& CD3DEffect::Technique::Implementation::operator=(
    const Implementation& other
  )
  {
    mName.assign(other.mName, 0U, fa::string::npos);
    mIntegerAnnotations = other.mIntegerAnnotations;
    mStringAnnotations = other.mStringAnnotations;
    return *this;
  }

  /**
   * Looks up one integer annotation by key and writes the found value.
   */
  bool CD3DEffect::Technique::Implementation::TryGetIntegerAnnotation(
    const fa::string& annotationName,
    std::int32_t* const outValue
  ) const
  {
    const auto node = mIntegerAnnotations.find(annotationName);
    if (node == mIntegerAnnotations.end()) {
      return false;
    }

    *outValue = node->second;
    return true;
  }

  /**
   * Looks up one string annotation by key and copies the stored value.
   */
  bool CD3DEffect::Technique::Implementation::TryGetStringAnnotation(
    const fa::string& annotationName,
    fa::string* const outValue
  ) const
  {
    const auto node = mStringAnnotations.find(annotationName);
    if (node == mStringAnnotations.end()) {
      return false;
    }

    outValue->assign(node->second, 0U, fa::string::npos);
    return true;
  }

  void CD3DEffect::Technique::Implementation::UnknownVirtualSlot() {}

  /**
   * Initializes one technique with name text and three implementation lanes.
   */
  CD3DEffect::Technique::Technique(
    const fa::string& techniqueName
  )
  {
    mName.assign(techniqueName, 0U, fa::string::npos);
  }

  /**
   * Destroys all implementation lanes and releases the technique name.
   */
  CD3DEffect::Technique::~Technique()
  {
    mName.tidy(true, 0U);
  }

  /**
   * Fills missing fidelity lanes by cloning the first available implementation.
   */
  void CD3DEffect::Technique::FinalizeMissingImplementations()
  {
    Implementation* const lanes = mImplementations;
    if (HasConstructedLaneName(lanes[0]) && HasConstructedLaneName(lanes[1]) && HasConstructedLaneName(lanes[2])) {
      return;
    }

    std::optional<Implementation> sharedFallback{};
    auto resolveSourceLane = [&](
                               const std::uint32_t primary, const std::uint32_t secondary, const std::uint32_t tertiary
                             ) -> const Implementation* {
      if (HasConstructedLaneName(lanes[primary])) {
        return &lanes[primary];
      }
      if (HasConstructedLaneName(lanes[secondary])) {
        return &lanes[secondary];
      }
      if (HasConstructedLaneName(lanes[tertiary])) {
        return &lanes[tertiary];
      }

      if (!sharedFallback.has_value()) {
        sharedFallback.emplace(mName);
      }
      return &sharedFallback.value();
    };

    const Implementation* const lane0Source = resolveSourceLane(0U, 1U, 2U);
    lanes[0] = *lane0Source;

    const Implementation* const lane1Source = resolveSourceLane(1U, 0U, 2U);
    lanes[1] = *lane1Source;

    const Implementation* const lane2Source = resolveSourceLane(2U, 1U, 0U);
    lanes[2] = *lane2Source;
  }

  /**
   * Initializes one effect object with empty technique tree and cleared shared handles.
   */
  CD3DEffect::CD3DEffect()
    : WeakObject()
    , mTechniques{}
    , mName{}
    , mFile{}
    , mEffect{}
    , mCurrentTechnique{}
  {}

  /**
   * Releases effect/technique shared handles, clears metadata strings, destroys
   * technique tree storage, and unlinks attached callback links.
   */
  CD3DEffect::~CD3DEffect()
  {
    // Until that head is modelled, the walk stays in this body and the handles
    // are dropped here to keep them ahead of it.
    ForgetEffectTechniques(this); // Added in our engine implementation (ren_TechniqueMemo): before the gal effect goes
    mCurrentTechnique.reset();
    mEffect.reset();

    mFile.tidy(true, 0U);
    mName.tidy(true, 0U);
    // ~WeakObject then clears every shader var still bound to this effect.
  }

  /**
   * Parses one sample-count argument and forwards it to the active D3D device.
   */
  void CD3DEffect::CON_d3d_AntiAliasingSamples(
    const fa::vector<fa::string>& args
  )
  {
    if (args.size() != 2U) {
      return;
    }

    const fa::string* const sampleCountText = ConCommandArg(args, 1U);
    if (sampleCountText == nullptr) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr) {
      return;
    }

    device->SetAntiAliasingSamples(std::atoi(sampleCountText->c_str()));
  }

  /**
   * Loads one effect source file, merges compatibility preamble state,
   * creates one gal effect object, and rebuilds fidelity definitions.
   */
  bool CD3DEffect::InitEffectFromFile(
    const char* const effectFilePath
  )
  {
    const fa::string engineVersion = GetEngineVersion();
    ForgetEffectTechniques(
      this
    ); // Added in our engine implementation (ren_TechniqueMemo): the techniques belong to the old effect
    mEffect.reset();

    try {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      const scfa::gal::DeviceContext* const deviceContext = (device != nullptr) ? device->GetDeviceContext() : nullptr;
      const char* const compatResourcePath =
        (deviceContext != nullptr && scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType))
        ? "/effects/d3d10states.compat"
        : "/effects/d3d9states.compat";

      FILE_EnsureWaitHandleSet();
      FWaitHandleSet* const waitHandleSet = FILE_GetWaitHandleSet();
      if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
        return false;
      }

      fa::string compatPath{};
      (void)waitHandleSet->mHandle->FindFile(&compatPath, compatResourcePath, nullptr);
      const scfa::MemBuffer<const char> compatStateBuffer = DISK_MemoryMapFile(compatPath.c_str());
      const fa::string cacheDirectory = USER_GetAppCacheDir();
      const fa::string effectBaseName = FILE_Base(effectFilePath, true);

      mName.assign(effectBaseName, 0U, fa::string::npos);
      mFile.assign(effectFilePath, std::char_traits<char>::length(effectFilePath));

      scfa::MemBuffer<const char> effectSourceBuffer = DISK_MemoryMapFile(mFile.c_str());
      const std::size_t compatByteCount = compatStateBuffer.Size();
      std::size_t effectByteCount = effectSourceBuffer.Size();
      scfa::MemBuffer<char> mergedBuffer = scfa::AllocMemBuffer(compatByteCount + effectByteCount);
      if (compatByteCount > 0U) {
        // Raw effect-code blob copy into the merged buffer.
        std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
      }
      if (effectByteCount > 0U) {
        // Raw effect-code blob copy into the merged buffer.
        std::copy_n(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount, mergedBuffer.GetPtr(compatByteCount, 0U));
      }

      // Added in our engine implementation (TerrainWaterLevelPatch.h): terrain.fx computes the tint under the water
      // per pixel on a map with water bodies. It is the first patch of the chain (the shadow filter and the light
      // patch continue from its text, which keeps all their anchors), independent of both; the cache name carries a
      // tag. SCFA_NO_RENDER_ADDITIONS=1 leaves the effect alone.
      std::string terrainLevelVariant;
      std::string_view weatherSource{};
      // Added in our engine implementation (ren_PropsGgx, PropsMaterialPatch.h, #512): mesh.fx's NormalMappedPS
      // (props, trees) takes the sun's GGX lobe. Also the first patch of its chain (the light patch continues from its
      // text); a tag of its own.
      if (std::strcmp(effectBaseName.c_str(), "mesh") == 0) {
        const bool patchable = deviceContext != nullptr &&
          scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) && effectByteCount > 0U;
        const bool propsWanted = patchable && lights::PropsGgxWanted();
        const bool glowWanted = patchable && lights::ren_WreckGlow != 0; // WreckGlowPatch.h
        lights::SetPropsGgxBuilt(lights::PropsGgxWanted());
        lights::SetWreckGlowBuilt(lights::ren_WreckGlow != 0);
        // EffectCoverPatch.h: shields that keep their colour in the floating-point frame
        const bool shieldsWanted = patchable && effectcover::Wanted();
        if (propsWanted || glowWanted || shieldsWanted) {
          std::string text(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount);
          if (propsWanted) {
            const lights::PropsPatchResult patch = lights::PatchPropsMaterial(text);
            if (patch.patched) {
              terrainLevelVariant = ".propsggx1";
              scfa::Logf("Props material: %s patched, NormalMappedPS takes the GGX lobe", effectBaseName.c_str());
            } else {
              scfa::Warnf("Props material: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (glowWanted) {
            std::string error;
            if (lights::PatchWreckGlow(text, error)) {
              terrainLevelVariant += ".wreckglow4";
              scfa::Logf("Wreck glow: %s patched", effectBaseName.c_str());
            } else {
              scfa::Warnf("Wreck glow: %s not patched: %s", effectBaseName.c_str(), error.c_str());
            }
          }
          if (shieldsWanted) {
            const effectcover::PatchResult patch = effectcover::PatchShieldCover(text);
            if (patch.patched) {
              terrainLevelVariant += ".shieldhdr1";
              scfa::Logf(
                "Bright effects: %s patched, %d shield shaders in %d techniques",
                effectBaseName.c_str(),
                patch.shaders,
                patch.techniques
              );
            } else {
              scfa::Warnf("Bright effects: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (!terrainLevelVariant.empty()) {
            effectSourceBuffer = scfa::CopyMemBuffer(text.data(), text.size());
            effectByteCount = text.size();
            mergedBuffer = scfa::AllocMemBuffer(compatByteCount + effectByteCount);
            if (compatByteCount > 0U) {
              std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
            }
            std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
          }
        }
      }
      // Added in our engine implementation (ren_DecalEarlyOut, TerrainDecalPatch.h): the albedo decal shaders stop
      // before their lighting in the 2 x 2 blocks they leave as they are. First in the terrain chain, on the shipped
      // text; the patches after it find their anchors as before. Direct3D 12 and Vulkan (shader model 6 derivatives).
      // With it, on the same two (ren_TerrainStrataSkip, TerrainStrataPatch.h): the ground's shaders read only the
      // layers that show.
      if (std::strcmp(effectBaseName.c_str(), "terrain") == 0) {
        const bool decalsWanted = terrain::DecalEarlyOutWanted();
        const int strataWanted = terrain::StrataSkipWanted();
        terrain::SetDecalEarlyOutBuilt(decalsWanted);
        terrain::SetStrataSkipBuilt(strataWanted);
        TERRAIN_SetTessellationBuilt(ren_TerrainTessellation);
        if (
          deviceContext != nullptr &&
          (deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
           deviceContext->mDeviceType == scfa::gal::DeviceApi::Vulkan) &&
          effectByteCount > 0U && !water::TerrainWaterLevelsAdditionsDisabled() && (decalsWanted || strataWanted != 0)
        ) {
          std::string text(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount);
          bool changed = false;
          if (decalsWanted) {
            const terrain::TerrainDecalPatchResult patch = terrain::PatchTerrainDecalEarlyOut(text);
            if (patch.patched) {
              changed = true;
              terrainLevelVariant += ".decalq1";
              scfa::Logf(
                "Decals: %s patched, %d albedo decal shaders skip the blocks they leave as they are%s%s",
                effectBaseName.c_str(),
                patch.sites,
                patch.error.empty() ? "" : "; skipped: ",
                patch.error.c_str()
              );
            } else {
              scfa::Warnf("Decals: %s not patched with the early-out: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (strataWanted != 0) {
            const bool check = strataWanted == 2;
            const terrain::TerrainStrataPatchResult patch = terrain::PatchTerrainStrataSkip(text, check);
            if (patch.patched) {
              changed = true;
              terrainLevelVariant += check ? ".strata1c" : ".strata1";
              scfa::Logf(
                "Terrain layers: %s patched, %d shaders read %d layer values only where their masks show them%s",
                effectBaseName.c_str(),
                patch.shaders,
                patch.reads,
                check ? " (check: a skipped layer glares)" : ""
              );
            } else {
              scfa::Warnf("Terrain layers: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (changed) {
            effectSourceBuffer = scfa::CopyMemBuffer(text.data(), text.size());
            effectByteCount = text.size();
            mergedBuffer = scfa::AllocMemBuffer(compatByteCount + effectByteCount);
            if (compatByteCount > 0U) {
              std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
            }
            std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
          }
        }
      }
      if (std::strcmp(effectBaseName.c_str(), "terrain") == 0) {
        water::SetTerrainWaterLevelsPatched(false);
        if (
          deviceContext != nullptr && scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) &&
          effectByteCount > 0U && !water::TerrainWaterLevelsAdditionsDisabled() && water::TerrainWaterLevelsWanted()
        ) {
          std::string text(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount);
          const water::TerrainWaterLevelPatchResult patch = water::PatchTerrainWaterLevels(text);
          if (patch.patched) {
            effectSourceBuffer = scfa::CopyMemBuffer(text.data(), text.size());
            effectByteCount = text.size();
            mergedBuffer = scfa::AllocMemBuffer(compatByteCount + effectByteCount);
            if (compatByteCount > 0U) {
              std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
            }
            std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
            terrainLevelVariant += ".wlev1";
            water::SetTerrainWaterLevelsPatched(true);
            scfa::Logf(
              "Water: %s patched, the tint under water bodies is computed per pixel (%d reads)",
              effectBaseName.c_str(),
              patch.sites
            );
          } else {
            scfa::Warnf("Water: %s not patched with the water levels: %s", effectBaseName.c_str(), patch.error.c_str());
          }
        }
      }
      // Added in our engine implementation (ren_ModernLighting, docs/graphics/MODERN_LIGHTING.md): mesh.fx and
      // terrain.fx light in linear light. After the props and water level patches, before the shadow filter and the
      // light patch, which find all their anchors in its text; a tag of its own.
      bool lightingEffect = false; // mesh.fx or terrain.fx, and whether its text took the lighting patch
      bool lightingPatched = false;
      if (std::strcmp(effectBaseName.c_str(), "mesh") == 0 || std::strcmp(effectBaseName.c_str(), "terrain") == 0) {
        lightingEffect = true;
        const bool terrainEffect = std::strcmp(effectBaseName.c_str(), "terrain") == 0;
        const bool modernWanted = deviceContext != nullptr &&
          scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) && effectByteCount > 0U &&
          lighting::ModernLightingWanted();
        lighting::SetModernLightingBuilt(effectBaseName.c_str(), lighting::ModernLightingWanted());
        if (modernWanted) {
          std::string text(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount);
          const lighting::PatchResult patch =
            terrainEffect ? lighting::PatchTerrainLighting(text) : lighting::PatchMeshLighting(text);
          if (patch.patched) {
            if (!terrainEffect) {
              const lighting::PatchResult props = lighting::PatchPropLighting(text);
              if (!props.patched) {
                scfa::Warnf("Modern lighting: trees and rocks keep FAF's: %s", props.error.c_str());
              }
            }
            effectSourceBuffer = scfa::CopyMemBuffer(text.data(), text.size());
            effectByteCount = text.size();
            mergedBuffer = scfa::AllocMemBuffer(compatByteCount + effectByteCount);
            if (compatByteCount > 0U) {
              std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
            }
            std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
            terrainLevelVariant += ".modern8";
            lightingPatched = true;
            scfa::Logf(
              "Modern lighting: %s patched, %d functions light in linear light", effectBaseName.c_str(), patch.sites
            );
          } else {
            scfa::Warnf("Modern lighting: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
          }
        }
      }
      // Added in our engine implementation (Shadow Filtering, docs/graphics/SHADOW_FILTERING.md): mesh.fx and
      // terrain.fx get the filtered shadow-map lookup on the Direct3D 10 dialect backends (Direct3D 11, 12, Vulkan)
      // while the Shadow Filtering option is not Off. It is the first patch of the chain: the light patch below
      // continues from its text (and knows the lookups it leaves). The cache name carries a tag; a patched effect the
      // backend compiler rejects is built again without the patch (see createEffect below). Unrecognised text compiles
      // unpatched.
      std::string shadowVariant;
      std::string shadowSource; // the effect's text with the shadow patch, when it has one
      const bool shadowEffect = deviceContext != nullptr && shadowfilter::Supported(deviceContext->mDeviceType) &&
        effectByteCount > 0U && shadowfilter::HandlesEffect(std::string(effectBaseName.c_str()));
      const auto assembleShadow = [&]() {
        shadowVariant.clear();
        shadowSource.clear();
        if (!shadowEffect || !shadowfilter::EffectPatchWanted(deviceContext->mDeviceType)) {
          return;
        }
        const std::string baseName(effectBaseName.c_str());
        const bool terrain = baseName == "terrain";
        std::string text(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount);
        const bool tileAware = shadowfilter::TileAware(deviceContext->mDeviceType);
        const shadowfilter::PatchResult patch =
          terrain ? shadowfilter::PatchTerrainEffect(text, tileAware) : shadowfilter::PatchMeshEffect(text, tileAware);
        if (!patch.patched) {
          scfa::Warnf("ShadowFilter: %s not patched: %s", baseName.c_str(), patch.error.c_str());
          return;
        }
        scfa::Logf(
          "ShadowFilter: %s patched, %d shadow lookups go through the filter%s",
          baseName.c_str(),
          patch.lookups,
          patch.groundSun ? ", the ground's sun term can be stored (ren_GroundSunOnce)" : ""
        );
        shadowSource = std::move(text);
        shadowVariant = tileAware ? ".shadowf1t" : ".shadowf1";
        mergedBuffer = scfa::AllocMemBuffer(compatByteCount + shadowSource.size());
        if (compatByteCount > 0U) {
          std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
        }
        std::copy_n(shadowSource.data(), shadowSource.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
      };
      const scfa::MemBuffer<char> plainBuffer = mergedBuffer;
      assembleShadow();

      // Added in our engine implementation (Dynamic Lights, docs/graphics/DYNAMIC_LIGHTS.md): mesh.fx and terrain.fx
      // get the light pass on the Direct3D 10 dialect backends (Direct3D 11, 12, Vulkan) while the Dynamic Lights
      // option is not Off (or /dynlights is on the command line). The cache name carries a tag, so the lit and the
      // shipped effect compile to files of their own. The lit text is built here, from the source as the file has it; a
      // lit effect the backend compiler rejects is built again without the sun shadow reads of the terrain's PBR
      // shaders, then without the light pass (see createEffect below).
      std::string lightVariant;
      // the terrain's PBR shadow reads sample the light field; dropped when that does not compile (sampler limit).
      // Direct3D 11 has 16 samplers and never compiles them, so it does not try (the failed compile took 20 s at every
      // start with lights on, and when they are switched on).
      bool lightsSunReads = deviceContext == nullptr || deviceContext->mDeviceType != scfa::gal::DeviceApi::Direct3D11;
      scfa::MemBuffer<char> unlitBuffer = mergedBuffer; // with the shadow patch, without the light pass
      const auto assembleLit = [&]() {
        lightVariant.clear();
        mergedBuffer = unlitBuffer;
        if (
          deviceContext == nullptr || !scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) ||
          effectByteCount == 0U
        ) {
          return;
        }
        const lights::PatchedEffect which = lights::EffectForName(std::string(effectBaseName.c_str()));
        if (
          which == lights::PatchedEffect::None ||
          !(CFG_GetArgOption("/dynlights", 0U, nullptr) || lights::LightsWanted(deviceContext->mDeviceType))
        ) {
          return;
        }
        const int flood = CFG_GetArgOption("/dynlightsflood2", 0U, nullptr)
          ? 2
          : (CFG_GetArgOption("/dynlightsflood", 0U, nullptr) ? 1 : 0);
        std::string text =
          shadowSource.empty() ? std::string(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount) : shadowSource;
        const lights::EffectPatchResult patch = which == lights::PatchedEffect::Mesh
          ? lights::PatchMeshEffect(text, flood)
          : lights::PatchTerrainEffect(text, flood, lightsSunReads);
        if (!patch.patched) {
          scfa::Warnf("DynLights: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
          return;
        }
        scfa::Logf(
          "DynLights: %s patched, %d techniques have the light pass (%d draw the ground again under the light, %d "
          "light "
          "it in CalculateLighting), terrain sun shadow: %d reads",
          effectBaseName.c_str(),
          patch.techniques,
          patch.litOver,
          patch.litInside,
          patch.sunShadowSites
        );
        mergedBuffer = scfa::AllocMemBuffer(compatByteCount + text.size());
        if (compatByteCount > 0U) {
          std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
        }
        std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
        lightVariant = ".dynlights7";
      };
      assembleLit();

      // Added in our engine implementation: what the engine adds to particle.fx and frame.fx on the Direct3D 10 dialect
      // backends. `built` is what the text to build has; a build that fails is tried again with less (below).
      //   - ParticleEffectPatch.h: the low-resolution twins of the large-particle techniques and the soft-particle
      //     pixel shaders, while the soft particles, the large-particle quality or ren_ParticleDiscard above 0 are on
      //     (particlelowres::PatchWanted; the live switch builds the effect again when that changes). Off with a
      //     viewport too small for the low-resolution path, /noparticlelowres or SCFA_NO_RENDER_ADDITIONS=1.
      //   - `ren_ParticleVertices`: the techniques that draw particles as plain vertices.
      //   - EffectCoverPatch.h: the techniques that cover the ground they shine on, last, so those of the two parts
      //     above have theirs too; frame.fx gets the bloom pass that stops short of white. Used while ren_Hdr draws.
      //   - ParticleMerge.h (`ren_ParticleMerge`): the techniques that draw several buckets of particles at once, made
      //     from the ones that are there by then.
      //   - ParticleTrim.h (`ren_ParticleTrim`): the vertex shaders that draw particles as polygons, before the merged
      //     techniques, which are written from them.
      //   - ParticleRamp.h (`ren_ParticleRampOnce`): the ramp colour read in the vertex shaders, between those two.
      //   - `ren_ParticleCoarse`: the merged techniques say which particles are shaded in blocks of pixels.
      EffectAdditions built;
      particlemerge::Techniques merged;
      std::vector<particletrim::Technique> trimmed;
      const bool particleEffect = std::strcmp(effectBaseName.c_str(), "particle") == 0;
      const bool frameEffect = std::strcmp(effectBaseName.c_str(), "frame") == 0;
      // ren_GroundSlopeRelief: frame.fx gets a second pass for the ground's normals on slopes (GroundSlopePatch.h).
      bool slopePass = false;
      if (frameEffect) {
        LeanBloom::Get().SetFrameKnown(false); // ren_BloomLean
      }
      if (
        frameEffect && deviceContext != nullptr && scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) &&
        effectByteCount > 0U && !water::TerrainWaterLevelsAdditionsDisabled()
      ) {
        std::string text(mergedBuffer.GetPtr(compatByteCount, 0U), mergedBuffer.Size() - compatByteCount);
        LeanBloom::Get().SetFrameKnown(leanbloom::KnowsFrame(text));
        slopePass = groundslope::PatchFrame(text);
        if (slopePass) {
          mergedBuffer = scfa::AllocMemBuffer(compatByteCount + text.size());
          if (compatByteCount > 0U) {
            std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
          }
          std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
        } else {
          scfa::Warnf("Ground slopes: %s is not the known file; its normals stay as shipped", effectFilePath);
        }
      }
      scfa::MemBuffer<char> bareBuffer = mergedBuffer; // with none of the additions
      const auto noteAdditions = [&]() {
        if (particleEffect) {
          SetParticleEffectPatched(built.lowResolution);
          SetParticleVerticesReady(built.vertices);
          effectcover::SetTwinsBuilt(built.cover);
          particlemerge::SetBuiltTechniques(merged);
          particletrim::SetBuiltTechniques(trimmed);
        } else if (frameEffect) {
          effectcover::SetBloomRoomBuilt(built.cover);
        }
      };
      const auto assembleAdditions = [&](const EffectAdditions& wanted) {
        built = {};
        merged = {};
        trimmed.clear();
        mergedBuffer = bareBuffer;
        std::string text(bareBuffer.GetPtr(compatByteCount, 0U), bareBuffer.Size() - compatByteCount);
        if (wanted.lowResolution) {
          const ParticleEffectPatchResult patch = PatchParticleEffect(text);
          built.lowResolution = patch.patched;
          if (patch.patched) {
            scfa::Logf(
              "ParticleLowRes: %s patched, %d low-resolution techniques, %d soft",
              effectBaseName.c_str(),
              patch.techniques,
              patch.softened
            );
          } else {
            scfa::Warnf("ParticleLowRes: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
          }
        }
        if (wanted.vertices) {
          const int techniques = AddParticleVertices(text);
          built.vertices = techniques != 0;
          scfa::Logf("ParticleVertices: %s built with %d techniques", effectBaseName.c_str(), techniques);
        }
        if (wanted.cover) {
          const effectcover::PatchResult patch =
            particleEffect ? effectcover::PatchParticleCover(text) : effectcover::PatchBloomRoom(text);
          built.cover = patch.patched;
          if (patch.patched) {
            scfa::Logf("Bright effects: %s patched, %d techniques", effectBaseName.c_str(), patch.techniques);
          } else {
            scfa::Warnf("Bright effects: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
          }
        }
        if (wanted.trim) {
          built.trim = particletrim::AddParticleTrim(text, wanted.merge ? particlemerge::kMaxRuns : 1U, trimmed);
          scfa::Logf(
            "ParticleTrim: %s has %zu techniques whose particles may be polygons",
            effectBaseName.c_str(),
            trimmed.size()
          );
        }
        if (wanted.ramp) {
          built.ramp = particleramp::AddParticleRamp(text);
          scfa::Logf(
            "ParticleRamp: %s %s", effectBaseName.c_str(), built.ramp ? "patched" : "not patched, not as known"
          );
        }
        if (wanted.merge) {
          built.merge = particlemerge::AddMergedParticleTechniques(text, merged, wanted.coarse);
          built.coarse = merged.coarse;
          scfa::Logf(
            "ParticleMerge: %s has %zu techniques that %zu merged ones draw",
            effectBaseName.c_str(),
            merged.variants.size(),
            merged.families.size()
          );
        }
        if (built.Any()) {
          mergedBuffer = scfa::AllocMemBuffer(compatByteCount + text.size());
          if (compatByteCount > 0U) {
            std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
          }
          std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
        }
        noteAdditions();
      };
      if (
        (particleEffect || frameEffect) && deviceContext != nullptr &&
        scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) && effectByteCount > 0U
      ) {
        assembleAdditions(
          EffectAdditions{
            particleEffect && particlelowres::PatchWanted(),
            particleEffect && particlelowres::VerticesWanted(),
            effectcover::Wanted(),
            particleEffect && particlelowres::MergeWanted(),
            particleEffect && particlelowres::TrimWanted(),
            particleEffect && particlelowres::RampWanted(),
            particleEffect && particlelowres::CoarseWanted()
          }
        );
      } else {
        noteAdditions();
      }

      // Builds the effect, from its compiled copy in the cache when that is at
      // least as new as the source. FAF: `boneTexture` compiles the variant
      // with FAF_BONE_TEXTURE defined (see WantsBoneTextureVariant); it turns
      // into different shaders, so it is cached under a name of its own. So
      // does `msdfText`, the source with the MSDF technique appended, and
      // `terrainTess`, terrain.fx with the tessellated techniques appended.
      scfa::MemBuffer<const char> terrainTess{};
      scfa::MemBuffer<const char> waterDetail{};
      const bool d3d9Water = deviceContext != nullptr &&
        deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D9 && std::strcmp(mName.c_str(), "water2") == 0;
      std::string waterDetailText; // water_hd.fx as appended (patched with the wave simulation when water2.fx is)
      scfa::MemBuffer<char> waterMerged{};
      std::string waterVariant; // the patches water2.fx got (see below), part of its cache name
      // Added in our engine implementation (ren_Weather, WeatherSnow.h): the ground's snow pass goes on the end of
      // terrain.fx on the Direct3D 10 dialect backends (on Direct3D 9 it comes with the weather passes below). A build
      // that fails with it is tried again without it; when that fails too, the failure is not the snow's.
      bool snowAppend = deviceContext != nullptr && scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) &&
        effectByteCount > 0U && std::strcmp(mName.c_str(), "terrain") == 0 &&
        !water::TerrainWaterLevelsAdditionsDisabled() &&
        WeatherSnowFits(std::string_view(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount));
      if (
        !snowAppend && std::strcmp(mName.c_str(), "terrain") == 0 && deviceContext != nullptr &&
        scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) && effectByteCount > 0U &&
        !water::TerrainWaterLevelsAdditionsDisabled()
      ) {
        scfa::Warnf("Weather: %s lacks what the snow pass reads; snow stays on the screen-space pass", effectFilePath);
      }
      // Added in our engine implementation (ren_MeshBoneTexture): see createEffectBuild.
      const bool meshBonesWanted = deviceContext != nullptr &&
        scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType) && std::strcmp(mName.c_str(), "mesh") == 0 &&
        meshbones::Wanted();
      bool meshBonesFailed = false;
      if (std::strcmp(mName.c_str(), "mesh") == 0) {
        meshbones::SetBuilt(meshbones::Wanted());
      }
      const auto createEffectBuild = [&](
                                       const bool boneTexture,
                                       const bool msdfText = false,
                                       const bool withTerrainTess = false,
                                       const bool editorOutline = false,
                                       const bool withWaterDetail = false
                                     ) {
        const auto fnv1a = [](const std::string_view text) {
          std::uint32_t hash = 2166136261u;
          for (const char c : text) {
            hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
          }
          return hash;
        };
        // The outline's appended text is the editor's own, not a file whose date the cache checks: its hash names its
        // cache. So does water_hd.fx's (the cache compares its date with water2.fx's only).
        char outlineVariant[32];
        if (editorOutline) {
          (void)std::snprintf(
            outlineVariant,
            sizeof(outlineVariant),
            ".edoutline%08x.",
            fnv1a(std::string_view(kEditorOutlineSource, sizeof(kEditorOutlineSource) - 1u))
          );
        } else if (withWaterDetail) {
          (void)std::snprintf(
            outlineVariant, sizeof(outlineVariant), d3d9Water ? ".water9%08x." : ".waterhd%08x.", fnv1a(waterDetailText)
          );
        } else if (withTerrainTess) {
          // terrain_tess.fx is another file than the one whose date the cache checks: its hash names its cache.
          (void)std::snprintf(
            outlineVariant,
            sizeof(outlineVariant),
            ".tess%08x.",
            fnv1a(std::string_view(terrainTess.GetPtr(0U, 0U), terrainTess.Size()))
          );
        }
        const char* const variant = boneTexture
          ? ".bonetex."
          : (msdfText ? ".msdf." : ((editorOutline || withWaterDetail || withTerrainTess) ? outlineVariant : "."));
        char weatherVariant[24]{};
        if (!weatherSource.empty()) {
          (void)std::snprintf(weatherVariant, sizeof(weatherVariant), ".weather9%08x", fnv1a(weatherSource));
        }
        scfa::MemBuffer<char> source = msdfText
          ? AppendSource(mergedBuffer, kMsdfTechniqueSource, sizeof(kMsdfTechniqueSource) - 1u)
          : withTerrainTess ? AppendSource(mergedBuffer, terrainTess.GetPtr(0U, 0U), terrainTess.Size())
          : editorOutline   ? AppendSource(mergedBuffer, kEditorOutlineSource, sizeof(kEditorOutlineSource) - 1u)
          : withWaterDetail ? waterMerged
                            : mergedBuffer;
        bool snowTessAppended = false;
        // the snow from noises shared by blocks of pixels (ren_WeatherSnowQuads) needs shader model 6
        const bool snowQuads = snowAppend &&
          (deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
           deviceContext->mDeviceType == scfa::gal::DeviceApi::Vulkan);
        if (snowAppend) {
          if (WeatherSnowFits(std::string_view(source.data(), source.Size()))) {
            source = AppendSource(source, kWeatherSnowSource, sizeof(kWeatherSnowSource) - 1u);
            if (snowQuads) {
              source = AppendSource(source, kQuadShareShaderHelpers, sizeof(kQuadShareShaderHelpers) - 1u);
              source = AppendSource(source, kWeatherSnowLeanSource, sizeof(kWeatherSnowLeanSource) - 1u);
            }
            // the tessellated build also gets the snow's tessellated twin, when terrain_tess.fx has what it reads
            if (withTerrainTess && WeatherSnowTessFits(std::string_view(source.data(), source.Size()))) {
              source = AppendSource(source, kWeatherSnowTessSource, sizeof(kWeatherSnowTessSource) - 1u);
              if (snowQuads) {
                source = AppendSource(source, kWeatherSnowLeanTessSource, sizeof(kWeatherSnowLeanTessSource) - 1u);
              }
              snowTessAppended = true;
              scfa::Logf("Weather: %s gets the snow pass for tessellated ground too", effectFilePath);
            }
          } else {
            snowAppend = false; // a patch took a name the pass reads; the compute pass snows the ground
            scfa::Warnf("Weather: the patched %s lacks what the snow pass reads; no ground snow pass", effectFilePath);
          }
        }
        // Added in our engine implementation (ren_WeatherSnowRateNormals): the ground's normals under the snow in the
        // same blocks as the snow. On the text as it is built, whose hash names the cache.
        if (snowAppend && snowQuads && deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D12) {
          std::string text(source.data(), source.Size());
          if (terrain::PatchNormalsInBlocks(text)) {
            source = scfa::AllocMemBuffer(text.size());
            std::memcpy(source.data(), text.data(), text.size());
          } else {
            scfa::Warnf("Weather: %s's normals can't be drawn in blocks under snow", effectFilePath);
          }
        }
        // Added in our engine implementation (MeshDepthFirstPatch.h): copies of mesh.fx's techniques that write the
        // depth before they light. On the text as it is built, after the passes of the other patches, which the
        // copies take over; its hash names the cache.
        const scfa::MemBuffer<char> withoutCopies = source;
        bool depthFirstCopies = false;
        if (
          deviceContext != nullptr && std::strcmp(mName.c_str(), "mesh") == 0 &&
          (deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
           deviceContext->mDeviceType == scfa::gal::DeviceApi::Vulkan) &&
          !water::TerrainWaterLevelsAdditionsDisabled()
        ) {
          std::string text(source.data(), source.Size());
          if (const depthfirst::PatchResult trees = depthfirst::PatchTreesDepthFirst(text); trees.patched) {
            depthFirstCopies = true;
            scfa::Logf("%s: %d tree techniques can write their depth first", effectFilePath, trees.techniques);
          } else {
            scfa::Warnf("%s: the trees' depth is not drawn first: %s", effectFilePath, trees.error.c_str());
          }
          if (const depthfirst::PatchResult units = depthfirst::PatchUnitsDepthFirst(text); units.patched) {
            depthFirstCopies = true;
            scfa::Logf("%s: %d unit techniques can write their depth first", effectFilePath, units.techniques);
          } else {
            scfa::Warnf("%s: the units' depth is not drawn first: %s", effectFilePath, units.error.c_str());
          }
          if (depthFirstCopies) {
            source = scfa::AllocMemBuffer(text.size());
            std::memcpy(source.data(), text.data(), text.size());
          }
        }
        // the snow pass's text is ours, not a file whose date the cache checks: its hash names its cache
        char snowVariant[24]{};
        if (snowAppend) {
          (void)std::snprintf(
            snowVariant,
            sizeof(snowVariant),
            ".snow%08x",
            fnv1a(std::string_view(kWeatherSnowSource, sizeof(kWeatherSnowSource) - 1u)) ^
              (snowQuads
                 ? fnv1a(std::string(kQuadShareShaderHelpers) + kWeatherSnowLeanSource + kWeatherSnowLeanTessSource)
                 : 0U) ^
              (snowTessAppended ? fnv1a(std::string_view(kWeatherSnowTessSource, sizeof(kWeatherSnowTessSource) - 1u))
                                : 0U)
          );
        }
        fa::vector<scfa::gal::EffectMacro> effectMacros{};
        if (boneTexture) {
          effectMacros.push_back(scfa::gal::EffectMacro("FAF_BONE_TEXTURE", "1"));
        } else if (withWaterDetail && d3d9Water) {
          effectMacros.push_back(scfa::gal::EffectMacro("SCFA_D3D9_WATER", "1"));
        } else if (!weatherSource.empty()) {
          // Added in our engine implementation: the Direct3D 9 weather passes build without dynamic branches, which
          // the legacy compiler otherwise weighs for minutes in the snow pass.
          effectMacros.push_back(scfa::gal::EffectMacro("SCFA_D3D9_WEATHER", "1"));
        }
        // Builds `text`, from its compiled copy in the cache when there is one; `extraVariant` goes into the cache's
        // name. Added in our engine implementation: so does the text's hash, as a changed shader can carry an older
        // file date than the copy.
        const auto buildFrom = [&](const scfa::MemBuffer<char>& text, const char* const extraVariant) {
          char textVariant[24]{};
          (void)std::snprintf(
            textVariant, sizeof(textVariant), ".src%08x", fnv1a(std::string_view(text.data(), text.Size()))
          );
          const fa::string cachePath = cacheDirectory + "/" + mName + terrainLevelVariant.c_str() +
            shadowVariant.c_str() + lightVariant.c_str() + (built.lowResolution ? ".lowres" : "") +
            (built.vertices ? ".vertices" : "") + (built.cover ? (frameEffect ? ".bloomroom1" : ".cover1") : "") +
            (built.merge ? ".merged" : "") + (built.trim ? ".trim1" : "") + (built.ramp ? ".ramp1" : "") +
            (built.coarse ? ".coarse1" : "") + waterVariant.c_str() + weatherVariant + snowVariant + extraVariant +
            textVariant + variant + engineVersion;
          SDiskFileInfo cacheInfo{};
          const bool useCachePayload = waitHandleSet->GetFileInfo(cachePath.c_str(), &cacheInfo, false);
          const scfa::gal::EffectContext context(useCachePayload, mFile.c_str(), cachePath.c_str(), text, effectMacros);
          mEffect = scfa::gal::Effect::Create(context);
        };
        // Added in our engine implementation (ren_MeshBoneTexture, MeshBoneEffectPatch.h): mesh.fx reads its bones
        // from the bone palette texture. On the text as it is built, after every other patch and appended pass, so
        // their shaders read the texture too; the patch's hash names the cache. Text the patch doesn't know, or a
        // build that fails with it, builds as it would without: the bones then stay in the shader constants.
        bool builtWithBones = false;
        if (meshBonesWanted && !meshBonesFailed && !boneTexture) {
          std::string text(source.data(), source.Size());
          const meshbones::PatchResult patch = meshbones::PatchMeshEffect(text);
          if (patch.patched) {
            scfa::MemBuffer<char> patched = scfa::AllocMemBuffer(text.size());
            std::memcpy(patched.data(), text.data(), text.size());
            char boneVariant[24]{};
            (void)std::snprintf(boneVariant, sizeof(boneVariant), ".bones%08x", meshbones::PatchHash());
            try {
              buildFrom(patched, boneVariant);
              builtWithBones = true;
              scfa::Logf(
                "Mesh bones: %s patched, %d bone indices and %d palette reads take the bone palette texture",
                mName.c_str(),
                patch.indexSites,
                patch.paletteReads
              );
            } catch (const std::exception& exception) {
              mEffect.reset();
              meshBonesFailed = true;
              scfa::Warnf(
                "Mesh bones: %s with the bone palette texture: %s; built without", mName.c_str(), exception.what()
              );
            }
          } else {
            meshBonesFailed = true;
            scfa::Warnf("Mesh bones: %s not patched: %s", mName.c_str(), patch.error.c_str());
          }
        }
        if (!builtWithBones) {
          try {
            buildFrom(source, "");
          } catch (const std::exception& exception) {
            if (!depthFirstCopies) {
              throw;
            }
            mEffect.reset();
            scfa::Warnf("%s: %s; built without the depth-first techniques", effectFilePath, exception.what());
            buildFrom(withoutCopies, "");
          }
        }
        if (std::strcmp(mName.c_str(), "mesh") == 0) {
          meshbones::SetPatched(builtWithBones);
        }
        if (std::strcmp(mName.c_str(), "terrain") == 0) {
          SetSnowGroundBuilt(
            snowAppend || std::string_view(weatherSource).find("TWeatherSnow") != std::string_view::npos,
            snowAppend && snowQuads
          );
        }
      };
      const auto createEffectOnce = [&](
                                      const bool boneTexture,
                                      const bool msdfText = false,
                                      const bool withTerrainTess = false,
                                      const bool editorOutline = false,
                                      const bool withWaterDetail = false
                                    ) {
        if (!snowAppend) {
          createEffectBuild(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
          return;
        }
        try {
          createEffectBuild(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
          return;
        } catch (const std::exception& exception) {
          mEffect.reset();
          scfa::Warnf("%s: %s; building it without the snow pass", effectFilePath, exception.what());
        }
        snowAppend = false;
        try {
          createEffectBuild(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
        } catch (...) {
          snowAppend = true;
          throw;
        }
      };

      // Added in our engine implementation (Dynamic Lights): a lit effect the backend compiler rejects is built again
      // without the sun shadow reads of the terrain's PBR shaders (each such read samples the light field: a shader
      // model with 16 samplers cannot take them in a technique that already uses 15), and if that does not compile
      // either, without the light pass. When the unlit build fails as well, the failure is not the lights': the lit
      // state is put back for the caller (a variant that falls back on its own, such as the tessellated terrain), and
      // the error goes on.
      const auto createEffectLit = [&](
                                     const bool boneTexture,
                                     const bool msdfText = false,
                                     const bool withTerrainTess = false,
                                     const bool editorOutline = false,
                                     const bool withWaterDetail = false
                                   ) {
        if (lightVariant.empty()) {
          createEffectOnce(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
          return;
        }
        try {
          createEffectOnce(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
          return;
        } catch (const std::exception& exception) {
          mEffect.reset();
          if (lightsSunReads && std::strcmp(mName.c_str(), "terrain") == 0) {
            scfa::Warnf(
              "%s: %s; building it without the sun shadow reads of the PBR shaders", effectFilePath, exception.what()
            );
            lightsSunReads = false;
            assembleLit();
            if (!lightVariant.empty()) {
              try {
                createEffectOnce(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
                return;
              } catch (const std::exception&) {
                mEffect.reset();
              }
            }
          } else {
            scfa::Warnf("%s: %s; building it without the light pass", effectFilePath, exception.what());
          }
        }
        const scfa::MemBuffer<char> litBuffer = mergedBuffer;
        const std::string litVariant = lightVariant;
        lightVariant.clear();
        mergedBuffer = unlitBuffer;
        try {
          createEffectOnce(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
        } catch (...) {
          lightVariant = litVariant;
          mergedBuffer = litBuffer;
          throw;
        }
      };

      // Added in our engine implementation (Shadow Filtering): an effect with the shadow patch that the backend
      // compiler rejects (with or without the light pass: createEffectLit tries that) is built again without the
      // shadow patch, and the filter stays off (Active() needs both effects patched).
      const auto createEffect = [&](
                                  const bool boneTexture,
                                  const bool msdfText = false,
                                  const bool withTerrainTess = false,
                                  const bool editorOutline = false,
                                  const bool withWaterDetail = false
                                ) {
        if (shadowVariant.empty()) {
          createEffectLit(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
          return;
        }
        try {
          createEffectLit(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
        } catch (const std::exception& exception) {
          mEffect.reset();
          scfa::Warnf("%s: %s; building it without the shadow filter", effectFilePath, exception.what());
          const std::string patchedVariant = shadowVariant;
          const std::string patchedSource = shadowSource;
          const scfa::MemBuffer<char> patchedUnlit = unlitBuffer;
          shadowVariant.clear();
          shadowSource.clear();
          unlitBuffer = plainBuffer;
          mergedBuffer = plainBuffer;
          assembleLit();
          try {
            createEffectLit(boneTexture, msdfText, withTerrainTess, editorOutline, withWaterDetail);
          } catch (...) {
            // not the filter's failure (a variant that falls back on its own, such as the tessellated terrain): its
            // state is put back
            shadowVariant = patchedVariant;
            shadowSource = patchedSource;
            unlitBuffer = patchedUnlit;
            mergedBuffer = patchedUnlit;
            assembleLit();
            throw;
          }
        }
      };

      // A bone texture variant that fails to build falls back to the plain
      // effect, which keeps the skinning palette in shader constants.
      if (WantsBoneTextureVariant(deviceContext, effectSourceBuffer)) {
        try {
          createEffect(true);
        } catch (const std::exception& exception) {
          scfa::Warnf("%s: %s; building it without FAF_BONE_TEXTURE", effectFilePath, exception.what());
          mEffect.reset();
        }
      }
      // Compile the optional passes with the same state preamble as the map. If the game data
      // or device cannot accept them, retry the original effect, including MSDF text as usual.
      if (!mEffect && deviceContext != nullptr && deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D9) {
        const bool batch = std::strcmp(mName.c_str(), "primbatcher") == 0;
        if (batch || std::strcmp(mName.c_str(), "terrain") == 0) {
          const auto original = mergedBuffer;
          // the ground's snow pass comes first when the file has what it reads (WeatherSnowFits)
          static const std::string groundWeather = std::string(kWeatherSnowSource) + kWeatherGroundSource;
          static const std::string groundWeatherNoSnow = std::string("float4 WeatherGround;\n") + kWeatherGroundSource;
          const bool snowFits = WeatherSnowFits(std::string_view(original.GetPtr(0U, 0U), original.Size()));
          weatherSource = batch ? std::string_view(kWeatherQuadsSource)
                                : std::string_view(snowFits ? groundWeather : groundWeatherNoSnow);
          try {
            mergedBuffer = AppendSource(original, weatherSource.data(), weatherSource.size());
            createEffect(false, batch);
            fa::vector<fa::string> techniques{};
            EnumerateValidTechniques(techniques);
            const auto available = [&](const char* name) {
              return std::any_of(techniques.begin(), techniques.end(), [name](const fa::string& entry) {
                return std::strcmp(entry.c_str(), name) == 0;
              });
            };
            if (
              batch ? (!available("TWeatherFall") || !available("TWeatherWater"))
                    : (!available("TWeatherGround") || (snowFits && !available("TWeatherSnow")))
            ) {
              throw std::runtime_error("weather pass unavailable on this device");
            }
          } catch (const std::exception& exception) {
            scfa::Warnf("%s: %s, retrying without weather", effectFilePath, exception.what());
            mEffect.reset();
            mergedBuffer = original;
            weatherSource = {};
          }
        }
      }
      // The MSDF technique goes on the end of primbatcher.fx, which is FAF's
      // game data and which every renderer compiles from this same buffer. If
      // it doesn't compile against that file, text stays on the old path.
      if (!mEffect && std::strcmp(mName.c_str(), "primbatcher") == 0) {
        try {
          createEffect(false, true);
        } catch (const std::exception& exception) {
          scfa::Warnf("%s: %s; building it without MSDF text", effectFilePath, exception.what());
          mEffect.reset();
        }
      }
      // Added in our engine implementation (ren_TerrainTessellation): terrain.fx with
      // terrain_tess.fx on its end, on Direct3D 12 and Vulkan, when the switch is on as the effect
      // loads and the device draws hull and domain shaders. Otherwise the terrain effect is the
      // checking it costs a moment of loading. If it doesn't compile, the terrain is drawn as
      // before.
      scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
      const bool tessellationDrawn =
        galDevice != nullptr && (galDevice->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureTessellation) != 0U;
      if (!mEffect && ren_TerrainTessellation && tessellationDrawn && std::strcmp(mName.c_str(), "terrain") == 0) {
        terrainTess = TerrainTessellationSource(deviceContext, waitHandleSet);
        if (terrainTess.Size() > 0U) {
          try {
            createEffect(false, false, true);
            // Shaders compile on first use, and all of the effect's come from one source: a
            // mistake in terrain_tess.fx would take the whole terrain with it. Every technique
            // SetTechnique can redirect to compiles here, once (the shader cache keeps them): a
            // twin that failed later would draw nothing in place of its pass.
            auto* const program = dynamic_cast<scfa::gal::ProgramEffect*>(mEffect.get());
            for (const char* const name :
                 {"TTerrainTess",
                  "TTerrainXPTess",
                  "TTerrainGlowTess",
                  "TTerrainNormalsTess",
                  "TTerrainNormalsXPTess",
                  "TTerrainBasisTess",
                  "TTerrainBasisBiCubicTess"}) {
              if (program == nullptr || !program->TechniqueCompiles(name)) {
                throw std::runtime_error(
                  std::string("technique ") + name +
                  " of terrain_tess.fx did not compile (see the shader messages above)"
                );
              }
            }
            scfa::Logf(
              "terrain: tessellated techniques loaded (ren_TerrainTessellation %d)", ren_TerrainTessellation ? 1 : 0
            );
          } catch (const std::exception& exception) {
            scfa::Warnf("%s: %s; building it without terrain tessellation", effectFilePath, exception.what());
            mEffect.reset();
          }
        }
      }
      // Added in our engine implementation (ren_EditorMeshOutline, the map editor only): mesh.fx with the outline
      // techniques on its end. Every one is compiled here so a mistake shows at once and the meshes fall back to the
      // plain effect.
      if (!mEffect && ren_EditorMeshOutline && std::strcmp(mName.c_str(), "mesh") == 0) {
        try {
          createEffect(false, false, false, true);
          auto* const program = dynamic_cast<scfa::gal::ProgramEffect*>(mEffect.get());
          for (const char* const name :
               {"EditorOutline_HighFidelity",
                "EditorOutline_MedFidelity",
                "EditorOutline_LowFidelity",
                "EditorOutlineAlpha_HighFidelity",
                "EditorOutlineAlpha_MedFidelity",
                "EditorOutlineAlpha_LowFidelity",
                "EditorPropOver_HighFidelity",
                "EditorPropOver_MedFidelity",
                "EditorPropOver_LowFidelity",
                "EditorOutlineAlphaSway_HighFidelity",
                "EditorOutlineAlphaSway_MedFidelity",
                "EditorOutlineAlphaSway_LowFidelity",
                "EditorPropOverSway_HighFidelity",
                "EditorPropOverSway_MedFidelity",
                "EditorPropOverSway_LowFidelity",
                "EditorMeshTerrain",
                "EditorMeshTerrainAlpha",
                "EditorMeshTerrainSun",
                "EditorMeshTerrainSunAlpha",
                "EditorMeshTerrainBoth",
                "EditorMeshTerrainAlphaBoth",
                "EditorMeshTerrainSunBoth",
                "EditorMeshTerrainSunAlphaBoth",
                "EditorMeshSky",
                "EditorMeshSkyAdd",
                "EditorMeshFill"}) {
            if (program == nullptr || !program->TechniqueCompiles(name)) {
              throw std::runtime_error(
                std::string("technique ") + name + " did not compile (see the shader messages above)"
              );
            }
          }
          scfa::Logf("mesh: the editor's outline techniques loaded");
        } catch (const std::exception& exception) {
          scfa::Warnf("%s: %s; building it without the editor's outline", effectFilePath, exception.what());
          mEffect.reset();
        }
      }
      // Added in our engine implementation: water2.fx is patched as it is read, on the Direct3D 10 dialect backends
      // (docs/graphics/WATER_SIMULATION.md): the wave simulation (ripples that bend the normal, the projected grid,
      // foam; WaterSimulation.cpp), the filtered reflection / refraction lookups (Water Quality, WaterEffectPatch.cpp)
      // and what the water shows of the scene around it (screen-space reflections, real-depth thickness, caustics,
      // sheen and the sun shadow; WaterReflectionPatch.cpp, docs/graphics/WATER_REFLECTIONS.md), after the light patch
      // of Dynamic Lights (docs/graphics/DYNAMIC_LIGHTS.md). They chain, each continues from the text of the one
      // before; a source a patch does not recognise is left without it. A patched source the backend compiler rejects
      // falls back to the shipped effect. The cache name carries a tag per patch applied, so every combination compiles
      // to its own cached effect.
      if (
        !mEffect && deviceContext != nullptr && effectByteCount > 0U && std::strcmp(mName.c_str(), "water2") == 0 &&
        scfa::gal::UsesD3D10EffectDialect(deviceContext->mDeviceType)
      ) {
        const bool wantsSim = water::SimWanted();
        // The options are applied after this first build: the frame rebuilds the effect when they don't match. A
        // background compile of the lights' live switch builds a copy that is thrown away: it records nothing.
        if (!lights::OnWarmupThread()) {
          water::SetSimPatchBuilt(wantsSim);
          if (!wantsSim) {
            water::SetOceanPatched(false, false); // the ocean needs the simulation's patch
          }
        }
        const bool wantsFilter = water::EffectPatchWanted(deviceContext->mDeviceType);
        // Dynamic Lights: the water is lit by the light field (glints, scatter). First of the chain: the light patch
        // anchors on lines the other three leave alone, and their anchors are untouched by it.
        const bool wantsLit =
          CFG_GetArgOption("/dynlights", 0U, nullptr) || lights::LightsWanted(deviceContext->mDeviceType);
        const bool wantsReflect = water::ReflectionPatchWanted(deviceContext->mDeviceType);
        // Rivers (docs/modding/RIVERS.md): the vertex shaders keep a river mesh's heights, the pixel shader scrolls
        // the normals along the flow of a river. A no-op while no river is on the map (a branch on a constant).
        const bool wantsRivers = water::RiverPatchWanted();
        // Banks (docs/graphics/WATER_SIMULATION.md): the cut-out mask of a lake or a river is the depth test alone. A
        // no-op at run time while no body's mask is drawn (a branch on a constant).
        const bool wantsBanks = water::BankPatchWanted();
        if (wantsSim || wantsFilter || wantsLit || wantsReflect || wantsRivers || wantsBanks) {
          const scfa::MemBuffer<char> unpatchedBuffer = mergedBuffer;
          std::string text(effectSourceBuffer.GetPtr(0U, 0U), effectByteCount);
          std::string tags;
          if (wantsLit) {
            std::string lit = text;
            const lights::EffectPatchResult patch = lights::PatchWaterEffect(lit);
            if (patch.patched) {
              text = std::move(lit);
              tags += ".waterl3";
              scfa::Logf("DynLights: %s patched, the water is lit by the light field", effectBaseName.c_str());
            } else {
              scfa::Warnf("DynLights: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (wantsSim) {
            std::string simmed = text;
            const water::SimPatchResult patch = water::PatchWaterSimulation(simmed);
            if (patch.patched) {
              text = std::move(simmed);
              tags += ".watersim2";
              scfa::Logf("Water: %s patched, the water follows the wave simulation", effectBaseName.c_str());
            } else {
              scfa::Warnf(
                "Water: %s not patched with the wave simulation: %s", effectBaseName.c_str(), patch.error.c_str()
              );
            }
            // the ocean (ren_WaterOcean, WaterOcean.h) continues from the simulation's patch
            const bool wantsOcean = water::OceanWanted(deviceContext->mDeviceType);
            bool oceanPatched = false;
            if (wantsOcean && patch.patched) {
              std::string oceaned = text;
              const water::SimPatchResult ocean = water::PatchWaterOcean(oceaned);
              if (ocean.patched) {
                text = std::move(oceaned);
                tags += ".ocean1";
                oceanPatched = true;
                scfa::Logf("Water: %s patched with the ocean", effectBaseName.c_str());
              } else {
                scfa::Warnf("Water: %s not patched with the ocean: %s", effectBaseName.c_str(), ocean.error.c_str());
              }
            }
            if (!lights::OnWarmupThread()) {
              water::SetOceanPatched(wantsOcean, oceanPatched);
            }
          }
          if (wantsRivers) {
            std::string rivered = text;
            const water::RiverPatchResult patch = water::PatchWaterRivers(rivered);
            if (patch.patched) {
              text = std::move(rivered);
              tags += ".waterriv2";
              scfa::Logf("Water: %s patched, the rivers slope and flow", effectBaseName.c_str());
            } else {
              scfa::Warnf("Water: %s not patched for rivers: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (wantsBanks) {
            std::string banked = text;
            const water::BankPatchResult patch = water::PatchWaterBanks(banked);
            if (patch.patched) {
              text = std::move(banked);
              tags += ".waterbank1";
              scfa::Logf("Water: %s patched, the banks of lakes and rivers are cut per pixel", effectBaseName.c_str());
            } else {
              scfa::Warnf("Water: %s not patched for the banks: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (wantsFilter) {
            std::string filtered = text;
            const water::EffectPatchResult patch = water::PatchWaterEffect(filtered);
            if (patch.patched) {
              text = std::move(filtered);
              tags += ".waterq1";
              scfa::Logf(
                "Water: %s patched with the filtered reflection and refraction lookups", effectBaseName.c_str()
              );
            } else {
              scfa::Warnf("Water: %s not patched: %s", effectBaseName.c_str(), patch.error.c_str());
            }
          }
          if (wantsReflect) {
            std::string reflected = text;
            const water::ReflectionPatchResult patch = water::PatchWaterReflections(reflected);
            if (patch.patched) {
              text = std::move(reflected);
              tags += ".waterssr10";
              scfa::Logf(
                "Water: %s patched, the water reflects and shades the scene around it", effectBaseName.c_str()
              );
            } else {
              scfa::Warnf(
                "Water: %s not patched with the scene reflections: %s", effectBaseName.c_str(), patch.error.c_str()
              );
            }
          }
          if (!tags.empty()) {
            mergedBuffer = scfa::AllocMemBuffer(compatByteCount + text.size());
            if (compatByteCount > 0U) {
              std::copy_n(compatStateBuffer.GetPtr(0U, 0U), compatByteCount, mergedBuffer.GetPtr(0U, 0U));
            }
            std::copy_n(text.data(), text.size(), mergedBuffer.GetPtr(compatByteCount, 0U));
            waterVariant = tags;
            try {
              createEffect(false);
            } catch (const std::exception& exception) {
              scfa::Warnf("%s: %s; building it without the water patches", effectFilePath, exception.what());
              mEffect.reset();
              waterVariant.clear();
              mergedBuffer = unpatchedBuffer;
            }
          }
        }
      }
      // D3DX compiles the whole effect up front. Keep FAF's passes and add a separate SM3 technique, so
      // ren_WaterDetail 0 pays for exactly the original shaders. FindNextValidTechnique also checks the device.
      if (!mEffect && d3d9Water) {
        waterDetail = WaterDetailSource(deviceContext, waitHandleSet);
        if (waterDetail.Size() > 0U) {
          try {
            waterDetailText.assign(waterDetail.GetPtr(0U, 0U), waterDetail.Size());
            waterMerged = AppendSource(mergedBuffer, waterDetailText.data(), waterDetailText.size());
            createEffect(false, false, false, false, true);
            fa::vector<fa::string> techniques{};
            EnumerateValidTechniques(techniques);
            if (std::none_of(techniques.begin(), techniques.end(), [](const fa::string& name) {
              return std::strcmp(name.c_str(), "TWaterDetail") == 0;
            })) {
              throw std::runtime_error("TWaterDetail is unavailable on this device");
            }
            scfa::Logf("water: Direct3D 9 detailed water loaded (ren_WaterDetail %d)", ren_WaterDetail ? 1 : 0);
          } catch (const std::exception& exception) {
            scfa::Warnf("%s: %s; building it without detailed water", effectFilePath, exception.what());
            mEffect.reset();
          }
        }
      }
      // Added in our engine implementation (ren_WaterDetail): water2.fx with water_hd.fx on its end, on Direct3D 12
      // and Vulkan, whatever the switch says as the effect loads, so it can change live. FAF's high-fidelity water
      // pass is pointed at water_hd.fx's WaterHdSelectPS, which draws FAF's HighFidelityPS or the detailed water by
      // the `WaterHdEnabled` parameter (HighFidelityWater sets it from the switch on each draw). It stays FAF's own
      // technique: drawing the water through a second technique of the same effect read the refraction copy as black
      // on both Direct3D 12 and Vulkan. If anything here fails, the water is FAF's. The patches above (if any) are in
      // mergedBuffer: the routing goes on top of them.
      if (!d3d9Water && (!mEffect || !waterVariant.empty()) && std::strcmp(mName.c_str(), "water2") == 0) {
        waterDetail = WaterDetailSource(deviceContext, waitHandleSet);
        if (waterDetail.Size() > 0U) {
          try {
            waterDetailText.assign(waterDetail.GetPtr(0U, 0U), waterDetail.Size());
            // The detailed water is drawn by WaterHdPS, not by the HighFidelityPS the wave simulation patched: where
            // water2.fx has the simulation, WaterHdPS gets the same ripples, foam and owner clip.
            if (waterVariant.find(".watersim2") != std::string::npos) {
              const water::SimPatchResult patch = water::PatchWaterDetail(waterDetailText);
              if (patch.patched) {
                scfa::Logf("Water: water_hd.fx patched, the detailed water follows the wave simulation");
                if (waterVariant.find(".ocean1") != std::string::npos) {
                  const water::SimPatchResult ocean = water::PatchWaterDetailOcean(waterDetailText);
                  if (ocean.patched) {
                    scfa::Logf("Water: water_hd.fx patched with the ocean");
                  } else {
                    scfa::Warnf("Water: water_hd.fx not patched with the ocean: %s", ocean.error.c_str());
                  }
                }
              } else {
                scfa::Warnf("Water: water_hd.fx not patched with the wave simulation: %s", patch.error.c_str());
              }
            }
            // Water Quality: where water2.fx got the filter functions, the detailed water takes its reflection,
            // refraction and shoreline through them too (its own lookups would ignore the option).
            if (waterVariant.find(".waterq1") != std::string::npos) {
              const water::EffectPatchResult patch = water::PatchWaterDetailQuality(waterDetailText);
              if (patch.patched) {
                scfa::Logf("Water: water_hd.fx patched, the detailed water follows Water Quality");
              } else {
                scfa::Warnf("Water: water_hd.fx not patched for Water Quality: %s", patch.error.c_str());
              }
            }
            // The detailed water draws the edge of a lake or a river from the cut-out mask where the banks are cut per
            // pixel, not from the baked depth of the water map (a staircase of 2 x 2 unit blocks).
            if (waterVariant.contains(".waterbank1")) {
              const water::BankPatchResult patch = water::PatchWaterDetailBanks(waterDetailText);
              if (patch.patched) {
                scfa::Logf("Water: water_hd.fx patched, the detailed water follows the banks");
              } else {
                scfa::Warnf("Water: water_hd.fx not patched for the banks: %s", patch.error.c_str());
              }
            }
            // What the water shows of the scene: the detailed water takes the reflections and the shade too.
            if (waterVariant.contains(".waterssr10")) {
              const water::ReflectionPatchResult patch = water::PatchWaterDetailReflections(waterDetailText);
              if (patch.patched) {
                scfa::Logf("Water: water_hd.fx patched, the detailed water reflects the scene around it");
              } else {
                scfa::Warnf("Water: water_hd.fx not patched with the scene reflections: %s", patch.error.c_str());
              }
            }
            // Rivers: the detailed water flows along them too.
            if (waterVariant.contains(".waterriv2")) {
              const water::RiverPatchResult patch = water::PatchWaterDetailRivers(waterDetailText);
              if (patch.patched) {
                scfa::Logf("Water: water_hd.fx patched, the detailed water flows along the rivers");
              } else {
                scfa::Warnf("Water: water_hd.fx not patched for rivers: %s", patch.error.c_str());
              }
            }
            std::string merged(mergedBuffer.GetPtr(0U, 0U), mergedBuffer.Size());
            constexpr std::string_view kFafPass = "compile ps_2_a HighFidelityPS(";
            constexpr std::string_view kRoutedPass = "compile ps_2_a WaterHdSelectPS(";
            const std::size_t at = merged.find(kFafPass);
            if (at == std::string::npos || merged.find(kFafPass, at + 1U) != std::string::npos) {
              throw std::runtime_error("water2.fx has no single high-fidelity pass to route through water_hd.fx");
            }
            merged.replace(at, kFafPass.size(), kRoutedPass);
            scfa::MemBuffer<char> routed = scfa::AllocMemBuffer(merged.size());
            std::memcpy(routed.data(), merged.data(), merged.size());
            const auto buildDetail = [&] {
              waterMerged = AppendSource(routed, waterDetailText.data(), waterDetailText.size());
              createEffect(false, false, false, false, true);
              auto* const program = dynamic_cast<scfa::gal::ProgramEffect*>(mEffect.get());
              if (program == nullptr || !program->TechniqueCompiles("Water_HighFidelity")) {
                throw std::runtime_error(
                  "Water_HighFidelity with water_hd.fx did not compile (see the shader messages above)"
                );
              }
            };
            try {
              buildDetail();
            } catch (const std::exception& exception) {
              const std::string plain(waterDetail.GetPtr(0U, 0U), waterDetail.Size());
              if (waterDetailText == plain) {
                throw;
              }
              scfa::Warnf("%s: %s; building it with water_hd.fx as it is", effectFilePath, exception.what());
              mEffect.reset();
              waterDetailText = plain;
              buildDetail();
            }
            scfa::Logf("water: detailed water loaded (ren_WaterDetail %d)", ren_WaterDetail ? 1 : 0);
          } catch (const std::exception& exception) {
            scfa::Warnf("%s: %s; building it without detailed water", effectFilePath, exception.what());
            mEffect.reset();
          }
        }
      }
      if (!mEffect) {
        // Each retry leaves out as little as it can: a part that fails takes no other with it.
        const EffectAdditions wanted = built;
        const std::vector<EffectAdditions> fallbacks = EffectAdditionFallbacks(wanted);
        for (std::size_t next = 0U; !mEffect; ++next) {
          try {
            createEffect(false);
          } catch (const std::exception& exception) {
            if (next == fallbacks.size()) {
              throw;
            }
            mEffect.reset();
            const EffectAdditions& less = fallbacks[next];
            const auto dropped = [](const bool had, const bool has, const char* const what) {
              return had && !has ? what : "";
            };
            scfa::Warnf(
              "%s: %s; building it without%s%s%s%s%s%s%s",
              effectFilePath,
              exception.what(),
              dropped(wanted.lowResolution, less.lowResolution, " [low-resolution and soft particles]"),
              dropped(wanted.vertices, less.vertices, " [particles as plain vertices]"),
              dropped(wanted.cover, less.cover, " [effects that cover bright ground]"),
              dropped(wanted.merge, less.merge, " [particle buckets in one draw]"),
              dropped(wanted.trim, less.trim, " [particles as polygons]"),
              dropped(wanted.ramp, less.ramp, " [ramp colours read once a corner]"),
              dropped(wanted.coarse, less.coarse, " [soft particles shaded in blocks of pixels]")
            );
            assembleAdditions(less);
          }
        }
      }

      // Added in our engine implementation (ren_GroundSlopeRelief): a pass that doesn't compile would leave the ground
      // without normals, so it is compiled here, once.
      if (frameEffect) {
        auto* const program = dynamic_cast<scfa::gal::ProgramEffect*>(mEffect.get());
        if (slopePass && program != nullptr && !program->TechniqueCompiles(groundslope::kTechnique)) {
          slopePass = false;
          scfa::Warnf("Ground slopes: %s of %s did not compile", groundslope::kTechnique, effectFilePath);
        }
        groundslope::SetBuilt(slopePass);
      }

      // Added in our engine implementation (Shadow Filtering): the filter learns whether the effect in
      // use carries the patch.
      if (shadowEffect) {
        shadowfilter::NoteEffectPatched(std::strcmp(mName.c_str(), "terrain") == 0, !shadowVariant.empty());
      }

      // Added in our engine implementation (Dynamic Lights): the lights system learns whether the effect in use
      // carries the light pass.
      if (lights::EffectForName(std::string(effectBaseName.c_str())) != lights::PatchedEffect::None) {
        lights::NoteEffectPatched(std::string(effectBaseName.c_str()), !lightVariant.empty());
      }

      mTechniques.clear();

      fa::vector<fa::string> techniqueImplementationNames{};
      EnumerateValidTechniques(techniqueImplementationNames);
      for (const fa::string& implementationName : techniqueImplementationNames) {
        fa::string abstractTechniqueName{};
        const fa::string abstractTechniqueToken("abstractTechnique", 17U);
        if (!GetImplAnnotation(&abstractTechniqueName, implementationName, abstractTechniqueToken)) {
          abstractTechniqueName.assign(implementationName, 0U, fa::string::npos);
        }

        const TechniqueSet::iterator definition = mTechniques.emplace(abstractTechniqueName).first;
        Technique::Implementation* const lanes = MutableTechnique(definition).mImplementations;
        if (HasConstructedLaneName(lanes[0]) && HasConstructedLaneName(lanes[1]) && HasConstructedLaneName(lanes[2])) {
          scfa::Warnf(
            "technique %s in effect %s is already finalized (tried to define a duplicate fidelity)",
            abstractTechniqueName.c_str(),
            mName.c_str()
          );
          continue;
        }

        if (abstractTechniqueName == implementationName) {
          Technique::Implementation implementation(abstractTechniqueName);
          lanes[0] = implementation;
          lanes[1] = implementation;
          lanes[2] = implementation;
          continue;
        }

        std::int32_t fidelityIndex = -1;
        const fa::string fidelityToken("fidelity", 8U);
        (void)GetImplAnnotation(&fidelityIndex, implementationName, fidelityToken);
        if (fidelityIndex < 0 || fidelityIndex > 2) {
          scfa::Warnf(
            "technique %s in effect %s has an incomplete definition", abstractTechniqueName.c_str(), mName.c_str()
          );
          continue;
        }

        if (HasConstructedLaneName(lanes[fidelityIndex])) {
          scfa::Warnf(
            "duplicate implementation for technique %s in effect %s", abstractTechniqueName.c_str(), mName.c_str()
          );
          continue;
        }

        Technique::Implementation implementation(implementationName);
        lanes[fidelityIndex] = implementation;
      }

      for (TechniqueSet::iterator it = mTechniques.begin(); it != mTechniques.end(); ++it) {
        MutableTechnique(it).FinalizeMissingImplementations();
      }
      if (lightingEffect) {
        // only now: a text the backend refuses leaves the effect in use, and how it lights, as they were
        lighting::SetModernLightingPatched(effectBaseName.c_str(), lightingPatched);
      }
      return true;
    } catch (const std::exception& exception) {
      scfa::Warnf("%s: %s", effectFilePath, exception.what());
      return false;
    }
  }

  /**
   * Resolves one exact fidelity-definition node for the supplied technique.
   */
  CD3DEffect::TechniqueSet::iterator CD3DEffect::GetFidelityDefinitions(
    const Technique& technique
  )
  {
    return mTechniques.find(technique);
  }

  bool CD3DEffect::HasTechnique(
    const char* const techniqueName
  )
  {
    const fa::string name(techniqueName, std::char_traits<char>::length(techniqueName));
    return GetFidelityDefinitions(Technique(name)) != mTechniques.end();
  }

  /**
   * Queries the current effect for valid techniques and appends their names.
   */
  void CD3DEffect::EnumerateValidTechniques(
    fa::vector<fa::string>& outTechniqueNames
  )
  {
    fa::vector<std::shared_ptr<scfa::gal::EffectTechnique>> techniques{};
    mEffect->GetTechniques(techniques);

    for (const std::shared_ptr<scfa::gal::EffectTechnique>& technique : techniques) {
      outTechniqueNames.push_back(*technique->GetName());
    }
  }

  /**
   * Selects one technique on the backing gal effect, preferring the current
   * fidelity implementation lane when present.
   */
  void CD3DEffect::SetTechnique(
    const char* techniqueName
  )
  {
    // Added in our engine implementation (ren_TerrainTessellation): a terrain technique with
    // a tessellated twin "<name>Tess" (terrain_tess.fx, Direct3D 12 and Vulkan) draws
    // through the twin.
    fa::string tessellatedName{};
    if (ren_TerrainTessellation && std::strcmp(mName.c_str(), "terrain") == 0) {
      tessellatedName.assign(techniqueName, std::char_traits<char>::length(techniqueName));
      tessellatedName.append("Tess", 4U);
      if (GetFidelityDefinitions(Technique(tessellatedName)) != mTechniques.end()) {
        techniqueName = tessellatedName.c_str();
      }
    }

    // Changed in our engine implementation (ren_TechniqueMemo): a technique this effect selected before is
    // found without building the search key or a new gal technique.
    const std::int32_t memoFidelity = ResolveGraphicsFidelityIndex();
    if (ren_TechniqueMemo && mEffect != nullptr) {
      TechniqueMemoTable& table = GetTechniqueMemoTable();
      const std::lock_guard<std::mutex> lock(table.mutex);
      const auto found = table.effects.find(this);
      if (
        found != table.effects.end() && found->second.galEffect == mEffect.get() &&
        found->second.fidelity == memoFidelity
      ) {
        for (const auto& [name, technique] : found->second.techniques) {
          if (name == techniqueName) {
            mCurrentTechnique = technique;
            return;
          }
        }
      }
    }

    const fa::string lookupName(techniqueName, std::char_traits<char>::length(techniqueName));
    const Technique lookupTechnique(lookupName);
    const TechniqueSet::iterator definition = GetFidelityDefinitions(lookupTechnique);

    auto selectAndWarnInvalid = [&]() {
      mCurrentTechnique = mEffect->GetTechnique(techniqueName);
      scfa::Debugf("technique %s in effect %s has a bad fidelity definition", techniqueName, mName.c_str());
    };

    if (definition == mTechniques.end()) {
      selectAndWarnInvalid();
      return;
    }

    const std::int32_t fidelityIndex = ResolveGraphicsFidelityIndex();
    Technique::Implementation* const lanes = MutableTechnique(definition).mImplementations;
    Technique::Implementation& selectedLane = lanes[fidelityIndex];
    if (!HasConstructedLaneName(selectedLane)) {
      selectAndWarnInvalid();
      return;
    }

    mCurrentTechnique = mEffect->GetTechnique(selectedLane.mName.c_str());

    if (ren_TechniqueMemo && mEffect != nullptr && mCurrentTechnique != nullptr) {
      TechniqueMemoTable& table = GetTechniqueMemoTable();
      EffectTechniqueMemo stale;
      const std::lock_guard<std::mutex> lock(table.mutex);
      EffectTechniqueMemo& memo = table.effects[this];
      if (memo.galEffect != mEffect.get() || memo.fidelity != memoFidelity) {
        stale = std::move(memo);
        memo = EffectTechniqueMemo{};
        memo.galEffect = mEffect.get();
        memo.fidelity = memoFidelity;
      }
      if (memo.techniques.size() < EffectTechniqueMemo::kTechniques) {
        memo.techniques.emplace_back(techniqueName, mCurrentTechnique);
      }
    }
  }

  /**
   * Reads one integer annotation from one implementation technique lane.
   */
  bool CD3DEffect::GetImplAnnotation(
    std::int32_t* const outValue,
    const fa::string& implementationName,
    const fa::string& annotationName
  )
  {
    const std::shared_ptr<scfa::gal::EffectTechnique> technique = mEffect->GetTechnique(implementationName.c_str());
    if (!technique) {
      return false;
    }
    return technique->GetAnnotationInt(outValue, annotationName);
  }

  /**
   * Returns one integer annotation for the selected technique/fidelity lane,
   * resolving from implementation annotation when cache is missing.
   */
  std::int32_t CD3DEffect::GetIntegerAnnotation(
    const fa::string& techniqueName,
    const fa::string& annotationName,
    const std::int32_t defaultValue
  )
  {
    (void)defaultValue;
    std::int32_t resolvedValue = 0;

    if (!mEffect) {
      scfa::Warnf("tried to fetch annotation from invalid effect");
      return resolvedValue;
    }

    const Technique lookupTechnique(techniqueName);
    const TechniqueSet::iterator definition = GetFidelityDefinitions(lookupTechnique);
    if (definition == mTechniques.end()) {
      scfa::Warnf("tried to fetch annotation from unknown technique %s", techniqueName.c_str());
      return resolvedValue;
    }

    const std::int32_t fidelityIndex = ResolveGraphicsFidelityIndex();
    Technique::Implementation& lane = MutableTechnique(definition).mImplementations[fidelityIndex];
    if (!lane.TryGetIntegerAnnotation(annotationName, &resolvedValue)) {
      (void)GetImplAnnotation(&resolvedValue, lane.mName, annotationName);
      lane.mIntegerAnnotations[annotationName] = resolvedValue;
    }

    return resolvedValue;
  }

  /**
   * Reads one string annotation from one implementation technique lane.
   */
  bool CD3DEffect::GetImplAnnotation(
    fa::string* const outValue,
    const fa::string& implementationName,
    const fa::string& annotationName
  )
  {
    const std::shared_ptr<scfa::gal::EffectTechnique> technique = mEffect->GetTechnique(implementationName.c_str());
    if (!technique) {
      return false;
    }
    return technique->GetAnnotationString(outValue, annotationName);
  }

  /**
   * Returns one string annotation for the selected technique/fidelity lane,
   * resolving from implementation annotation when cache is missing.
   */
  fa::string CD3DEffect::GetStringAnnotation(
    const fa::string& techniqueName,
    const fa::string& annotationName,
    const fa::string& defaultValue
  )
  {
    fa::string resolvedValue{};
    resolvedValue.assign(defaultValue, 0U, fa::string::npos);

    if (!mEffect) {
      scfa::Warnf("tried to fetch annotation from invalid effect");
      return resolvedValue;
    }

    const Technique lookupTechnique(techniqueName);
    const TechniqueSet::iterator definition = GetFidelityDefinitions(lookupTechnique);
    if (definition == mTechniques.end()) {
      scfa::Warnf("tried to fetch annotation from unknown technique %s", techniqueName.c_str());
      return resolvedValue;
    }

    const std::int32_t fidelityIndex = ResolveGraphicsFidelityIndex();
    Technique::Implementation& lane = MutableTechnique(definition).mImplementations[fidelityIndex];
    if (!lane.TryGetStringAnnotation(annotationName, &resolvedValue)) {
      (void)GetImplAnnotation(&resolvedValue, lane.mName, annotationName);
      lane.mStringAnnotations[annotationName] = resolvedValue;
    }

    return resolvedValue;
  }

  /**
   * Returns a new reference to the gal effect.
   */
  std::shared_ptr<scfa::gal::Effect> CD3DEffect::GetBaseEffect()
  {
    return mEffect;
  }

  /**
   * Resolves one effect variable by name and binds one texture handle (or
   * clears the slot when texture is null).
   */
  void CD3DEffect::SetTexture(
    const char* const variableName,
    std::shared_ptr<ID3DTextureSheet> texture
  )
  {
    const std::shared_ptr<scfa::gal::EffectVariable> variable = mEffect->GetVariable(variableName);

    if (texture) {
      ID3DTextureSheet::TextureHandle textureHandle{};
      texture->GetTexture(textureHandle);
      variable->SetTexture(textureHandle);
      return;
    }

    variable->SetTexture(ID3DTextureSheet::TextureHandle{});
  }
} // namespace moho
