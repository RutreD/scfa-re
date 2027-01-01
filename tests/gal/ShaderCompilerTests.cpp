// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/gal/effects/ShaderCompiler.h with the DXC next to the executable (tests/gal/CMakeLists.txt
// copies it there): the HLSL ModernHlsl generates must compile for both targets, the DXIL input
// signature and the SPIR-V interface must name the vertex shader's inputs, and the effect program
// must keep what it compiled in its cache. Containers are recognised by their published magic
// numbers: DXIL comes in a DXBC container ("DXBC"), SPIR-V starts with 0x07230203. Every test
// skips when DXC cannot be loaded.

#include <gtest/gtest.h>
#include "platform/EnvNames.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "GalTestSupport.h"
#include "scfa/gal/backends/d3d11/EffectSourceD3D11.h"
#include "scfa/gal/effects/EffectDescription.h"
#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/gal/effects/ModernHlsl.h"
#include "scfa/gal/effects/RayTracedShadows.h"
#include "scfa/gal/effects/ShadowCascades.h"
#include "scfa/gal/effects/ShaderCompiler.h"
#include "scfa/gal/effects/SpirvReflect.h"
#include "scfa/gal/upscale/Fsr3Sources.h"
#include "scfa/gal/upscale/Fsr3UpscalerShader.h"
#include "scfa/gal/upscale/MoversShader.h"
#include "moho/render/HitMarksShader.h"
#include "moho/render/StrategicIconClassifyShader.h"

using namespace scfa::gal::effects;

namespace
{
  const ShaderCompiler* Compiler()
  {
    const ShaderCompiler& compiler = ShaderCompiler::Instance();
    return compiler.Available() ? &compiler : nullptr;
  }

  std::string Unavailable()
  {
    return "DXC is not available: " + ShaderCompiler::Instance().LoadError();
  }

  bool IsDxil(
    const std::vector<std::uint8_t>& code
  )
  {
    return code.size() > 4U && std::memcmp(code.data(), "DXBC", 4U) == 0;
  }

  bool IsSpirv(
    const std::vector<std::uint8_t>& code
  )
  {
    std::uint32_t magic = 0U;
    if (code.size() < 20U) {
      return false;
    }
    std::memcpy(&magic, code.data(), sizeof(magic));
    return magic == 0x07230203U;
  }

  struct Generated
  {
    EffectDescription description;
    ModernEffect modern;
  };

  Generated Generate(
    const std::string& source
  )
  {
    Generated result;
    result.description = ParseEffect(source);
    result.modern = GenerateModernHlsl(source, result.description);
    return result;
  }

  const ShaderInput* FindInput(
    const std::vector<ShaderInput>& inputs,
    const std::string& semantic,
    const std::uint32_t index
  )
  {
    for (const ShaderInput& input : inputs) {
      if (input.semantic == semantic && input.index == index) {
        return &input;
      }
    }
    return nullptr;
  }
} // namespace

// The Windows job on GitHub sets the name, so that there the compiler can't be missing unnoticed.
#define NEEDS_COMPILER()                                                                                               \
  if (Compiler() == nullptr) {                                                                                         \
    if (std::getenv("SCFA_DXC_NEEDED") != nullptr) {                                                                   \
      FAIL() << Unavailable();                                                                                         \
    }                                                                                                                  \
    GTEST_SKIP() << Unavailable();                                                                                     \
  }                                                                                                                    \
  static_assert(true)

TEST(
  GalShaderCompiler,
  GeneratedEffectCompilesToDxilAndSpirv
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  EXPECT_EQ(compiler.Version().rfind("dxc ", 0U), 0U) << compiler.Version();
  EXPECT_TRUE(compiler.LoadError().empty());

  const Generated generated = Generate(scfa_gal_tests::kDrawEffect);
  ASSERT_EQ(generated.modern.entries.size(), 3U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    EXPECT_TRUE(IsDxil(dxil.code)) << entry.name;
    const CompiledShader spirv = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
    EXPECT_TRUE(IsSpirv(spirv.code)) << entry.name;
  }
}

/**
 * Added in our engine implementation (ren_ShadowCascades): the cascade lookups compile for both targets
 * next to ordinary samplers. HLSL converts between structs whose members match one for one, so a shadow
 * sampler type built from scfa_sampler's members made every tex2D call ambiguous (all of mesh.fx and
 * terrain.fx failed).
 */
TEST(
  GalShaderCompiler,
  ShadowCascadeLookupsCompileBesideOrdinarySamplers
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  const std::string source = std::string(ShadowCascadeDeclaration()) + R"fx(
float4x4 ShadowMatrix;
texture ShadowTexture;
texture AlbedoTexture;
sampler2D ShadowSampler = sampler_state { Texture = (ShadowTexture); };
sampler2D ShadowHorizontalBlurSampler = sampler_state { Texture = (ShadowTexture); };
sampler2D AlbedoSampler = sampler_state { Texture = (AlbedoTexture); };
struct VSOut
{
    float4 pos : POSITION;
    float4 shadow : TEXCOORD0;
    float2 uv : TEXCOORD1;
};
VSOut LitVS( float3 position : POSITION, float2 uv : TEXCOORD0 )
{
    VSOut o;
    o.pos = float4( position, 1 );
    o.shadow = mul( float4( position, 1 ), ShadowMatrix );
    o.uv = uv;
    return o;
}
float4 LitPS( VSOut i ) : COLOR0
{
    float shadow = tex2D( ShadowSampler, i.shadow.xy ).g;
    shadow *= tex2Dproj( ShadowSampler, i.shadow ).r;
    shadow *= tex2D( ShadowSampler, i.shadow ).g;
    return tex2D( AlbedoSampler, i.uv ) * shadow + tex2D( ShadowHorizontalBlurSampler, i.uv );
}
technique10 Lit
{
    pass P0
    {
        SetVertexShader( CompileShader( vs_4_0, LitVS() ) );
        SetPixelShader( CompileShader( ps_4_0, LitPS() ) );
    }
}
)fx";
  const Generated generated = Generate(source);
  ASSERT_NE(generated.modern.hlsl.find("scfa_make_shadow_sampler("), std::string::npos);
  ASSERT_EQ(generated.modern.entries.size(), 2U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    const CompiledShader spirv = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
  }
}

/**
 * Added in our engine implementation: sun shadows always come from the shadow map, so on a device that traces rays the
 * shadow lookups stay plain reads of the cascade atlas (no ray code), and the effect compiles for both targets.
 */
namespace
{
  const char* const kShadowLookupSource = R"fx(
float4x4 ShadowMatrix;
float shadowBias;
texture ShadowTexture;
sampler2D ShadowSampler = sampler_state { Texture = (ShadowTexture); };
sampler2D ShadowPCFSampler = sampler_state { Texture = (ShadowTexture); };
struct VSOut
{
    float4 pos : POSITION;
    float4 shadow : TEXCOORD0;
};
VSOut LitVS( float3 position : POSITION )
{
    VSOut o;
    o.pos = float4( position, 1 );
    o.shadow = mul( float4( position, 1 ), ShadowMatrix );
    return o;
}
float Pcf( float4 shadowCoords )
{
    float lit = 0;
    float texel = 1.0 / 1024;
    lit += ( tex2D( ShadowPCFSampler, shadowCoords.xy + float2( -texel, 0.0f ) ).r + shadowBias > shadowCoords.z ) ? 1 : 0;
    lit += ( tex2D( ShadowPCFSampler, shadowCoords.xy + float2( texel, 0.0f ) ).r + shadowBias > shadowCoords.z ) ? 1 : 0;
    return lit * 0.5;
}
float ComputeShadow( float4 vShadowCoord )
{
    vShadowCoord.xy /= vShadowCoord.w;
    return tex2D( ShadowSampler, vShadowCoord ).g;
}
float4 LitPS( VSOut i ) : COLOR0
{
    float shadow = tex2D( ShadowSampler, i.shadow.xy ).g;
    return shadow * Pcf( i.shadow ) * ComputeShadow( i.shadow ) * tex2D( ShadowSampler, i.shadow.zw ).g *
        tex2D ( ShadowSampler , i . shadow . xy ) . g * dot( tex2D( ShadowSampler, i.shadow.xy ), 1 );
}
technique10 Lit
{
    pass P0
    {
        SetVertexShader( CompileShader( vs_4_0, LitVS() ) );
        SetPixelShader( CompileShader( ps_4_0, LitPS() ) );
    }
}
)fx";
} // namespace

TEST(
  GalShaderCompiler,
  ShadowLookupsStayPlainOnARayTracingDevice
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  gRayQueryShaders = true;
  const Generated generated = Generate(std::string(ShadowCascadeDeclaration()) + kShadowLookupSource);
  gRayQueryShaders = false;
  const std::string& hlsl = generated.modern.hlsl;
  EXPECT_EQ(hlsl.find("RayQuery<"), std::string::npos) << hlsl;
  EXPECT_EQ(hlsl.find("RaytracingAccelerationStructure"), std::string::npos) << hlsl;
  EXPECT_EQ(hlsl.find("scfa_shadow_full"), std::string::npos) << hlsl;
  EXPECT_NE(hlsl.find("scfa_shadow_read"), std::string::npos) << hlsl;
  ASSERT_EQ(generated.modern.entries.size(), 2U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    const CompiledShader spirv = compiler.Compile(hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
  }
}

/**
 * Added in our engine implementation (ren_RayWaterReflections): water2.fx's sky lookup becomes a traced
 * reflection mixed over the sky, whatever its input parameter is called, and the effect compiles for both
 * targets.
 */
namespace
{
  /**
   * `withDepth`: the scene depth copy and its reader, as the water reflection patch declares them
   * (WaterReflectionPatch.cpp): the traced reflection is then checked against the depth.
   */
  std::string RayWaterSource(
    const bool withDepth
  )
  {
    std::string source(RayShadowDeclaration());
    if (withDepth) {
      source += R"fx(
float4 waterSsrParams2;
texture waterSceneDepth;
sampler2D waterSceneDepthSampler = sampler_state { Texture = (waterSceneDepth); };
float ScfaWaterSceneZ( float2 uv )
{
    return tex2Dlod( waterSceneDepthSampler, float4( uv, 0.0, 0.0 ) ).x;
}
)fx";
    }
    source += R"fx(
float3 ViewPosition;
float4x4 WorldToView;
float4x4 Projection;
float4 ViewportScaleOffset;
texture SkyMap;
samplerCUBE SkySampler = sampler_state { Texture = (SkyMap); };
texture RefractionTexture;
sampler RefractionSampler = sampler_state { Texture = (RefractionTexture); };
struct WaterOut
{
    float4 mPos : POSITION;
    float4 mScreenPos : TEXCOORD0;
    float3 mViewVec : TEXCOORD1;
};
WaterOut WaterVS( float3 position : POSITION )
{
    WaterOut o;
    float4x4 wvp = mul( WorldToView, Projection );
    o.mPos = mul( float4( position, 1 ), wvp );
    o.mScreenPos = o.mPos;
    o.mViewVec = ViewPosition - position;
    return o;
}
float4 WaterPS( WaterOut water ) : COLOR0
{
    float3 viewVector = normalize( water.mViewVec );
    float3 R = reflect( -viewVector, float3( 0, 1, 0 ) );
    float4 refracted = tex2D( RefractionSampler, water.mScreenPos.xy / water.mScreenPos.w );
    float4 skyReflection = texCUBE( SkySampler, R );
    return lerp( refracted, skyReflection, 0.3 );
}
technique10 Water
{
    pass P0
    {
        SetVertexShader( CompileShader( vs_4_0, WaterVS() ) );
        SetPixelShader( CompileShader( ps_4_0, WaterPS() ) );
    }
}
)fx";
    return source;
  }
} // namespace

TEST(
  GalShaderCompiler,
  RayTracedWaterReflectionsCompileForBothTargets
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  gRayQueryShaders = true;
  const std::string source = RayWaterSource(false);
  const Generated generated = Generate(source);
  gRayQueryShaders = false;
  const std::string& hlsl = generated.modern.hlsl;
  EXPECT_NE(hlsl.find("RayQuery<"), std::string::npos) << hlsl;
  EXPECT_EQ(hlsl.find("ScfaWaterSceneZ"), std::string::npos) << hlsl; // no scene depth declared: no depth check
  EXPECT_NE(hlsl.find("scfa_ray_water(ViewPosition - water.mViewVec, R"), std::string::npos) << hlsl;
  EXPECT_NE(hlsl.find("scfa_water_hit.z)"), std::string::npos) << hlsl;
  ASSERT_EQ(generated.modern.entries.size(), 2U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    const CompiledShader spirv = compiler.Compile(hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
  }

  // Without ray queries the sky lookup stays as it is.
  const Generated plain = Generate(source);
  EXPECT_EQ(plain.modern.hlsl.find("scfa_ray_water"), std::string::npos);
}

/**
 * Added in our engine implementation: water2.fx with the shadow map of the units on the water (the water reflection
 * patch's ShadowTexture lookup) still gets its traced reflections, beside plain shadow lookups.
 */
TEST(
  GalShaderCompiler,
  RayTracedWaterReflectionsBesideShadowLookups
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  std::string source = std::string(ShadowCascadeDeclaration()) + RayWaterSource(false);
  const std::string declarations = R"fx(
float4x4 ShadowMatrix;
texture ShadowTexture;
sampler2D ShadowSampler = sampler_state { Texture = (ShadowTexture); };
)fx";
  source.insert(source.find("float3 ViewPosition;"), declarations);
  const std::string lookup = "return lerp( refracted, skyReflection, 0.3 );";
  const std::size_t at = source.find(lookup);
  ASSERT_NE(at, std::string::npos);
  source.replace(
    at,
    lookup.size(),
    "float shade = tex2D( ShadowSampler, mul( float4( water.mViewVec, 1 ), ShadowMatrix ).xy ).g;\n"
    "    return lerp( refracted, skyReflection, 0.3 ) * shade;"
  );
  gRayQueryShaders = true;
  const Generated generated = Generate(source);
  gRayQueryShaders = false;
  const std::string& hlsl = generated.modern.hlsl;
  EXPECT_NE(hlsl.find("scfa_ray_water(ViewPosition - water.mViewVec, R"), std::string::npos) << hlsl;
  EXPECT_NE(hlsl.find("scfa_shadow_read"), std::string::npos) << hlsl;
  EXPECT_EQ(hlsl.find("scfa_shadow_full"), std::string::npos) << hlsl;
  ASSERT_EQ(generated.modern.entries.size(), 2U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    const CompiledShader spirv = compiler.Compile(hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
  }
}

/**
 * With the water reflection patch's scene depth in the effect, the traced hit is checked against it before the
 * refraction copy's colour is taken there, and the effect compiles for both targets.
 */
TEST(
  GalShaderCompiler,
  RayTracedWaterReflectionsCheckTheHitAgainstTheSceneDepth
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  gRayQueryShaders = true;
  const Generated generated = Generate(RayWaterSource(true));
  gRayQueryShaders = false;
  const std::string& hlsl = generated.modern.hlsl;
  EXPECT_NE(
    hlsl.find("scfa_water_hit.z *= 1 - saturate((abs(ScfaWaterSceneZ(scfa_water_hit.xy) - scfa_water_hit.w)"),
    std::string::npos
  ) << hlsl;
  ASSERT_EQ(generated.modern.entries.size(), 2U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    const CompiledShader spirv = compiler.Compile(hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
  }
}

/**
 * Added in our engine implementation (tessellation): the generated hull and domain entry points compile for
 * both targets with the vertex and pixel shaders of the same pass.
 */
TEST(
  GalShaderCompiler,
  TessellatedEffectCompilesToDxilAndSpirv
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  const Generated generated = Generate(scfa_gal_tests::kTessellatedEffect);
  ASSERT_EQ(generated.modern.entries.size(), 4U);
  for (const ShaderEntry& entry : generated.modern.entries) {
    const CompiledShader dxil = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
    EXPECT_TRUE(IsDxil(dxil.code)) << entry.name;
    const CompiledShader spirv = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
    EXPECT_TRUE(IsSpirv(spirv.code)) << entry.name;
  }
}

TEST(
  GalShaderCompiler,
  VertexInputsAreReflectedFromBothTargets
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  const Generated generated = Generate(scfa_gal_tests::kDrawEffect);
  const ShaderEntry& vertex = generated.modern.entries[0];
  ASSERT_EQ(vertex.stage, ShaderStage::Vertex);

  const CompiledShader dxil = compiler.Compile(generated.modern.hlsl, vertex, ShaderTarget::Dxil);
  ASSERT_TRUE(dxil.succeeded) << dxil.messages;
  const std::vector<ShaderInput> inputs = compiler.ReflectInputs(dxil.code);
  ASSERT_EQ(inputs.size(), 2U);
  const ShaderInput* const position = FindInput(inputs, "POSITION", 0U);
  ASSERT_NE(position, nullptr);
  EXPECT_EQ(position->component, ShaderInput::Component::Float);
  EXPECT_EQ(position->mask, 0x7U) << "a float3: x, y and z";
  EXPECT_FALSE(position->systemValue);
  const ShaderInput* const uv = FindInput(inputs, "TEXCOORD", 0U);
  ASSERT_NE(uv, nullptr);
  EXPECT_EQ(uv->mask, 0x3U);
  EXPECT_TRUE(compiler.ReflectInputs({}).empty());
  EXPECT_TRUE(compiler.ReflectInputs({1, 2, 3, 4}).empty()) << "not a shader";

  // -fspv-reflect records the HLSL semantics; the interface reader finds them.
  const CompiledShader spirv = compiler.Compile(generated.modern.hlsl, vertex, ShaderTarget::Spirv);
  ASSERT_TRUE(spirv.succeeded) << spirv.messages;
  const SpirvInterface interface = ReflectSpirvInterface(spirv.code);
  ASSERT_EQ(interface.inputs.size(), 2U);
  bool sawPosition = false;
  bool sawTexcoord = false;
  for (const SpirvInterfaceVariable& input : interface.inputs) {
    sawPosition = sawPosition || (input.semantic == "POSITION" && input.components == 3U);
    sawTexcoord = sawTexcoord || (input.semantic == "TEXCOORD" && input.semanticIndex == 0U && input.components == 2U);
  }
  EXPECT_TRUE(sawPosition);
  EXPECT_TRUE(sawTexcoord);
  bool sawBuiltIn = false;
  for (const SpirvInterfaceVariable& output : interface.outputs) {
    sawBuiltIn = sawBuiltIn || output.builtIn;
  }
  EXPECT_TRUE(sawBuiltIn) << "SV_Position";

  const std::vector<std::uint8_t> stripped = StripSpirvReflection(spirv.code);
  EXPECT_LT(stripped.size(), spirv.code.size());
  EXPECT_TRUE(IsSpirv(stripped));
  const std::string google = "SPV_GOOGLE";
  EXPECT_EQ(std::search(stripped.begin(), stripped.end(), google.begin(), google.end()), stripped.end());
  EXPECT_EQ(ReflectSpirvInterface(stripped).inputs.size(), 2U);
}

TEST(
  GalShaderCompiler,
  ErrorsComeBackAsMessages
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  ShaderEntry entry;
  entry.stage = ShaderStage::Pixel;
  entry.name = "Broken";
  const CompiledShader broken =
    compiler.Compile("float4 Broken() : SV_Target0 { return undefinedThing; }", entry, ShaderTarget::Dxil);
  EXPECT_FALSE(broken.succeeded);
  EXPECT_TRUE(broken.code.empty());
  EXPECT_NE(broken.messages.find("undefinedThing"), std::string::npos) << broken.messages;

  entry.name = "Missing";
  EXPECT_FALSE(compiler.Compile("float4 Other() : SV_Target0 { return 1; }", entry, ShaderTarget::Spirv).succeeded);
}

TEST(
  GalShaderCompiler,
  RawProgramsCompileWithTheirOwnProfile
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  const char* const compute =
    "RWStructuredBuffer<uint> Output : register(u0);\n"
    "[numthreads(64, 1, 1)] void Main(uint3 id : SV_DispatchThreadID) { Output[id.x] = id.x * 2; }\n";
  const CompiledShader dxil = compiler.CompileRaw(compute, "Main", L"cs_6_0", {});
  EXPECT_TRUE(dxil.succeeded) << dxil.messages;
  EXPECT_TRUE(IsDxil(dxil.code));
  const CompiledShader spirv = compiler.CompileRaw(compute, "Main", L"cs_6_0", {L"-spirv"});
  EXPECT_TRUE(spirv.succeeded) << spirv.messages;
  EXPECT_TRUE(IsSpirv(spirv.code));
  EXPECT_FALSE(compiler.CompileRaw(compute, "Main", L"cs_9_9", {}).succeeded);
}

/**
 * Added in our engine implementation (ren_GpuIconClassify): the strategic icons' compaction runs as one group of 1024
 * threads, which a phone's GPU may refuse (a Mali-G77 runs 512, Vulkan promises 128). The renderer then builds it in a
 * group of kIconCompactFewerThreads, which compiles for both targets and gives that group.
 */
TEST(
  GalShaderCompiler,
  TheIconCompactionCompilesInAGroupOfFewerThreads
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  const std::string fewer = moho::StrategicIconClassifySourceCompacting(moho::kIconCompactFewerThreads);
  for (const auto& [source, threads] :
       {std::pair<std::string, std::uint32_t>{moho::kStrategicIconClassifyShaderSource, moho::kIconCompactThreads},
        std::pair<std::string, std::uint32_t>{fewer, moho::kIconCompactFewerThreads}}) {
    SCOPED_TRACE(threads);
    const CompiledShader dxil = compiler.CompileRaw(source, "CompactIconsCS", L"cs_6_0", {});
    EXPECT_TRUE(dxil.succeeded) << dxil.messages;
    const CompiledShader spirv = compiler.CompileRaw(source, "CompactIconsCS", L"cs_6_0", {L"-spirv"});
    ASSERT_TRUE(spirv.succeeded) << spirv.messages;
    std::uint32_t size[3]{};
    ASSERT_TRUE(ReflectSpirvComputeGroupSize(spirv.code, size));
    EXPECT_EQ(size[0], threads);
    EXPECT_EQ(size[1], 1U);
    EXPECT_EQ(size[2], 1U);
  }
  EXPECT_LE(moho::kIconCompactFewerThreads, 128U) << "beyond what Vulkan promises";
}

/**
 * Added in our engine implementation (ren_HitMarksLean): the craters' shaders compile for Direct3D 12 and Vulkan each
 * way they are built. The draw reads the depth target only where it is built to.
 */
TEST(
  GalShaderCompiler,
  TheHitMarksCompileEachWay
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  // the registers as the Vulkan backend moves them to its bindings (GpuDriven.h)
  const std::vector<std::wstring> vulkan = {
    L"-HV",
    L"2018",
    L"-spirv",
    L"-fvk-use-dx-layout",
    L"-fspv-target-env=vulkan1.1",
    L"-fvk-b-shift",
    L"0",
    L"0",
    L"-fvk-t-shift",
    L"1",
    L"0",
    L"-fvk-u-shift",
    L"7",
    L"0",
    L"-fvk-s-shift",
    L"9",
    L"0"
  };
  for (const auto shaders :
       {moho::HitMarkShaders::Plain,
        moho::HitMarkShaders::OwnerFirst,
        moho::HitMarkShaders::DepthInTheDraw,
        moho::HitMarkShaders::InBlocks}) {
    const std::string source = moho::HitMarksSource(shaders);
    for (const auto& [entry, profile] :
         {std::pair<const char*, const wchar_t*>{"MarkVS", L"vs_6_0"},
          std::pair<const char*, const wchar_t*>{"MarkPS", L"ps_6_0"},
          std::pair<const char*, const wchar_t*>{moho::HitMarksFillEntry(shaders), L"cs_6_0"}}) {
      SCOPED_TRACE(std::string(entry) + " " + std::to_string(static_cast<int>(shaders)));
      const CompiledShader dxil = compiler.CompileRaw(source, entry, profile, {L"-HV", L"2018"});
      ASSERT_TRUE(dxil.succeeded) << dxil.messages;
      EXPECT_TRUE(IsDxil(dxil.code));
      const CompiledShader spirv = compiler.CompileRaw(source, entry, profile, vulkan);
      ASSERT_TRUE(spirv.succeeded) << spirv.messages;
      EXPECT_TRUE(IsSpirv(spirv.code));
      if (std::string_view(entry) != "MarkVS") {
        const bool inTheDraw =
          shaders == moho::HitMarkShaders::DepthInTheDraw || shaders == moho::HitMarkShaders::InBlocks;
        const bool reads = (compiler.ReflectTextureSlots(dxil.code) & (1ULL << 6U)) != 0U;
        EXPECT_EQ(reads, (std::string_view(entry) == "MarkPS") == inTheDraw) << "the depth target, t6";
      }
    }
  }
}

/**
 * Added in our engine implementation (ren_Upscaler): AMD's passes come as one text each, and they and our own passes
 * round them compile for Direct3D 12 and Vulkan.
 */
TEST(
  GalShaderCompiler,
  TheUpscalerOfAmdCompilesForBoth
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  // The registers as the Vulkan backend moves them to its bindings: `GpuProgramDesc::manyTextures`, then the others.
  const auto vulkan = [](const bool many) {
    std::vector<std::wstring> arguments{L"-HV", L"2018", L"-spirv", L"-fvk-use-dx-layout"};
    arguments.insert(arguments.end(), {L"-fspv-target-env=vulkan1.1", L"-fvk-b-shift", L"0", L"0"});
    arguments.insert(arguments.end(), {L"-fvk-t-shift", many ? L"2" : L"1", L"0"});
    arguments.insert(arguments.end(), {L"-fvk-u-shift", many ? L"14" : L"7", L"0"});
    arguments.insert(arguments.end(), {L"-fvk-s-shift", many ? L"23" : L"9", L"0"});
    if (many) {
      arguments.push_back(L"-fspv-use-unknown-image-format");
    }
    return arguments;
  };
  const auto compiles =
    [&](const std::string& source, const char* const entry, const wchar_t* const profile, const bool many) {
    const CompiledShader dxil = compiler.CompileRaw(source, entry, profile, {L"-HV", L"2018"});
    EXPECT_TRUE(dxil.succeeded) << dxil.messages;
    EXPECT_TRUE(IsDxil(dxil.code));
    const CompiledShader spirv = compiler.CompileRaw(source, entry, profile, vulkan(many));
    EXPECT_TRUE(spirv.succeeded) << spirv.messages;
    EXPECT_TRUE(IsSpirv(spirv.code));
  };
  EXPECT_TRUE(scfa::gal::Fsr3PassSource("rcas").empty()) << "a pass that is not kept here";
  for (const char* const pass :
       {"prepare_inputs",
        "luma_pyramid",
        "shading_change_pyramid",
        "shading_change",
        "prepare_reactivity",
        "luma_instability",
        "accumulate"}) {
    SCOPED_TRACE(pass);
    const std::string source = scfa::gal::Fsr3PassSource(pass);
    EXPECT_NE(source.find("cbuffer cbFSR3Upscaler"), std::string::npos);
    EXPECT_EQ(source.find("#include \""), std::string::npos);
    compiles(source, "CS", L"cs_6_0", true);
  }
  const std::string clear = scfa::gal::kFsr3ClearSource;
  compiles(clear, "ClearCS", L"cs_6_0", true);
  compiles("#define CLEAR_UINT 1\n" + clear, "ClearCS", L"cs_6_0", true);
  compiles(scfa::gal::kFsr3FinishSource, "FinishCS", L"cs_6_0", true);
  compiles(std::string(scfa::gal::kMoversShaderSource) + scfa::gal::kFsr3MotionSource, "MotionCS", L"cs_6_0", false);
  compiles(scfa::gal::kFsr3DrawSource, "DrawVS", L"vs_6_0", false);
  compiles(scfa::gal::kFsr3DrawSource, "DrawPS", L"ps_6_0", false);
}

TEST(
  GalShaderCompiler,
  OverrideLayerOutputCompilesEndToEnd
)
{
  NEEDS_COMPILER();
  // A D3D9-style pass (render states, a 1D ramp, an alpha test) through the whole chain the Direct3D
  // 12 and Vulkan backends run: the D3D11 override layer, the parser, the HLSL rewrite and DXC.
  const char* const preprocessed = R"fx(
float4x4 WorldViewProj;
texture RampTexture;
sampler1D RampSampler = sampler_state { Texture = <RampTexture>; };
struct VertexOut { float4 position : POSITION0; float shade : TEXCOORD0; };
VertexOut RampVS( float3 position : POSITION0, float shade : TEXCOORD0 )
{
    VertexOut result = (VertexOut)0;
    result.position = mul( float4( position, 1 ), WorldViewProj );
    result.shade = shade;
    return result;
}
float4 RampPS( VertexOut input ) : COLOR0
{
    return tex1D( RampSampler, input.shade ) * pow( input.shade, 3 );
}
technique10 Ramp
{
    pass P0
    {
        AlphaBlendEnable = true;
        SrcBlend = SrcAlpha;
        DestBlend = InvSrcAlpha;
        ZWriteEnable = false;
        CullMode = none;
        VertexShader = compile vs_4_0 RampVS();
        PixelShader = compile ps_4_0 RampPS();
    }
}
)fx";
  const char* const original =
    "technique Ramp { pass P0 { AlphaTestEnable = true; AlphaFunc = Greater; AlphaRef = 16; } }";
  const scfa::gal::d3d11::TranslatedEffectSource translated =
    scfa::gal::d3d11::TranslateEffectSource(preprocessed, true, original);
  const std::shared_ptr<EffectProgram> program =
    std::make_shared<EffectProgram>("tests/ramp.fx", translated.source, ShaderTarget::Dxil, original);
  ASSERT_EQ(program->Description().techniques.size(), 1U);
  const Pass& pass = program->Description().techniques[0].passes[0];
  ASSERT_TRUE(pass.blend.has_value());
  EXPECT_TRUE(pass.blend->enable);
  ASSERT_TRUE(pass.depthStencil.has_value());
  EXPECT_FALSE(pass.depthStencil->depthWrite);
  ASSERT_TRUE(pass.rasterizer.has_value());
  ASSERT_TRUE(pass.alphaTest.has_value());

  for (const ShaderEntry& entry : program->Modern().entries) {
    const CompiledShader dxil = Compiler()->Compile(program->Modern().hlsl, entry, ShaderTarget::Dxil);
    EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages << "\n" << program->Modern().hlsl;
    const CompiledShader spirv = Compiler()->Compile(program->Modern().hlsl, entry, ShaderTarget::Spirv);
    EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
  }
}

TEST(
  GalShaderCompiler,
  EffectProgramsCompileOnUseAndKeepACache
)
{
  NEEDS_COMPILER();
  // The cache directory is read once per process: point it at a folder of this run before the
  // first program asks for it.
  const std::filesystem::path folder =
    std::filesystem::temp_directory_path() / ("scfa_gal_tests_" + std::to_string(::GetCurrentProcessId()));
  ASSERT_EQ(_putenv_s(SCFA_ENV("SHADER_CACHE_DIR"), folder.string().c_str()), 0);
  ASSERT_EQ(ShaderCacheDirectory().rfind(folder.string(), 0U), 0U) << ShaderCacheDirectory();

  const std::shared_ptr<EffectProgram> program =
    std::make_shared<EffectProgram>("tests/draw.fx", scfa_gal_tests::kDrawEffect, ShaderTarget::Dxil);
  const CompiledEntry& vertex = program->Shader(0U);
  ASSERT_TRUE(vertex.attempted);
  ASSERT_TRUE(vertex.succeeded) << vertex.messages;
  EXPECT_TRUE(IsDxil(vertex.code));
  EXPECT_EQ(vertex.entryName, "scfa_entry_vs_0");
  EXPECT_EQ(vertex.inputs.size(), 2U) << "DXIL vertex shaders carry their input signature";
  EXPECT_EQ(&program->Shader(0U), &vertex) << "the second request returns the same entry";

  char name[32]{};
  std::snprintf(name, sizeof(name), "%016llx.dxil", static_cast<unsigned long long>(vertex.key));
  const std::filesystem::path cached = folder / name;
  ASSERT_TRUE(std::filesystem::exists(cached));
  std::ifstream file(cached, std::ios::binary);
  char magic[8]{};
  file.read(magic, sizeof(magic));
  EXPECT_EQ(std::string(magic, sizeof(magic)), "FAFSHDR1");
  file.close();

  // A second program of the same source reads the same code back.
  const std::shared_ptr<EffectProgram> again =
    std::make_shared<EffectProgram>("tests/draw.fx", scfa_gal_tests::kDrawEffect, ShaderTarget::Dxil);
  const CompiledEntry& reread = again->Shader(0U);
  EXPECT_TRUE(reread.succeeded);
  EXPECT_EQ(reread.key, vertex.key);
  EXPECT_EQ(reread.code, vertex.code);

  // Every entry, for SPIR-V too; the keys differ by target.
  const std::shared_ptr<EffectProgram> spirv =
    std::make_shared<EffectProgram>("tests/draw.fx", scfa_gal_tests::kDrawEffect, ShaderTarget::Spirv);
  // A listed pipeline waits for one (ren_PipelineList): the workers compile it, no draw has to need it.
  const std::uint32_t last = static_cast<std::uint32_t>(spirv->Modern().entries.size()) - 1U;
  ASSERT_EQ(spirv->PreparedShader(last), nullptr);
  EffectProgram::PrepareSoon(spirv, last);
  for (int waits = 0; spirv->PreparedShader(last) == nullptr && waits < 3000; ++waits) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_NE(spirv->PreparedShader(last), nullptr);
  EXPECT_TRUE(spirv->PreparedShader(last)->succeeded);

  spirv->CompileAll();
  for (std::uint32_t entry = 0U; entry < spirv->Modern().entries.size(); ++entry) {
    EXPECT_TRUE(spirv->Shader(entry).succeeded) << entry;
    EXPECT_TRUE(IsSpirv(spirv->Shader(entry).code)) << entry;
    EXPECT_TRUE(spirv->Shader(entry).inputs.empty()) << "only DXIL vertex shaders are reflected";
  }
  EXPECT_NE(spirv->Shader(0U).key, vertex.key);

  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
}

/**
 * The effect translator wraps an effect's own FixedFuncVS and FixedFuncBloomVS (frame.fx, terrain.fx) to take
 * the viewport's D3D9 pixel-centre shift back off; the wrappers compile for both targets, and the translator's
 * own FixedFuncVS emulation (cartographic.fx) compiles unwrapped beside them.
 */
TEST(
  GalShaderCompiler,
  FixedFunctionViewportShiftWrappersCompileForBothTargets
)
{
  NEEDS_COMPILER();
  const ShaderCompiler& compiler = *Compiler();
  const char* const frame = R"fx(
float framewidth;
float frameheight;
texture FrameTexture1;
sampler2D FrameSampler1 = sampler_state { Texture = (FrameTexture1); };
struct VS_IN { float4 Pos : POSITION; float2 Tex1 : TEXCOORD0; };
struct VS_OUT { float4 Pos : POSITION; float2 Tex1 : TEXCOORD0; float2 Tex2 : TEXCOORD1; };
VS_OUT FixedFuncVS( VS_IN In )
{
    VS_OUT Out = (VS_OUT)0;
    float2 position = ( In.Pos.xy + float2(0.5,0.5) ) / float2(framewidth,frameheight);
    Out.Pos = float4(2 * position.x - 1, 1 - 2 * position.y, In.Pos.z, In.Pos.w);
    Out.Tex1 = In.Tex1;
    return Out;
}
VS_OUT FixedFuncBloomVS( VS_IN In )
{
    VS_OUT Out = (VS_OUT)0;
    Out.Pos = float4(In.Pos.xy, In.Pos.z, In.Pos.w);
    Out.Tex1 = In.Tex1;
    return Out;
}
float4 AddPS( float4 Pos : POSITION, float2 Tex1 : TEXCOORD0, float2 Tex2 : TEXCOORD1 ) : COLOR
{
    return tex2D(FrameSampler1, Tex1);
}
technique10 TFrameAdd { pass P0 { VertexShader = compile vs_4_0 FixedFuncVS(); PixelShader = compile ps_4_0 AddPS(); } }
technique10 TBlurHorizontal { pass P0 { VertexShader = compile vs_4_0 FixedFuncBloomVS(); PixelShader = compile ps_4_0 AddPS(); } }
)fx";
  const char* const cartographic = R"fx(
texture StageTexture;
sampler2D StageSampler = sampler_state { Texture = (StageTexture); };
float4 StagePS( float4 Pos : POSITION, float2 Tex : TEXCOORD0 ) : COLOR
{
    return tex2D(StageSampler, Tex);
}
technique10 Terrain_Stage1 { pass P0 { VertexShader = compile vs_4_0 FixedFuncVS(); PixelShader = compile ps_4_0 StagePS(); } }
)fx";
  for (const char* const preprocessed : {frame, cartographic}) {
    const scfa::gal::d3d11::TranslatedEffectSource translated =
      scfa::gal::d3d11::TranslateEffectSource(preprocessed, true, {});
    EXPECT_EQ(translated.source.find("scfa_D3D10CentredFixedFuncVS") != std::string::npos, preprocessed == frame)
      << translated.source;
    const Generated generated = Generate(translated.source);
    ASSERT_FALSE(generated.modern.entries.empty());
    for (const ShaderEntry& entry : generated.modern.entries) {
      const CompiledShader dxil = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Dxil);
      EXPECT_TRUE(dxil.succeeded) << entry.name << ":\n" << dxil.messages;
      const CompiledShader spirv = compiler.Compile(generated.modern.hlsl, entry, ShaderTarget::Spirv);
      EXPECT_TRUE(spirv.succeeded) << entry.name << ":\n" << spirv.messages;
    }
  }
}
