// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sun's highlight on the ground (ModernLightingPatch.cpp), run on a software Direct3D 11 device (WARP) from the
// text the patch writes: ground the map calls dull must not shine under a low sun, ground it calls smooth still does.

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/lighting/ModernLightingPatch.h"

using Microsoft::WRL::ComPtr;

namespace
{
  /**
   * The places the patch looks for in terrain.fx, and nothing else.
   */
  constexpr char kTerrain[] = R"HLSL(
float3 SunDirection, SunColor, SunAmbience, ShadowFillColor; float LightingMultiplier;
static float4 SpecularColor;
// calculate the lit pixels
float4 CalculateLighting(float3 inNormal, float3 worldTerrain, float3 viewDirection, float3 inAlbedo, float specAmount, float shadow, float ambientOcclusion)
{
    float4 color = 0; float3 light = 1;
    light = LightingMultiplier * light + ShadowFillColor * ( 1 - light );
    color.rgb = light * inAlbedo;
    return color;
}
struct VS_OUTPUT { float3 mViewDirection; float4 mTexWT; };
float3 PBR(VS_OUTPUT inV, float3 albedo, float3 n, float roughness, float waterDepth) {
    float3 v = normalize(-inV.mViewDirection);
    float facingSpecular = 0.04, shadow = 1, ambientOcclusion = 1;
    float3 F0 = float3(facingSpecular, facingSpecular, facingSpecular);
    float3 color = 0;
    return color;
}
)HLSL";

  /**
   * Level ground, the eye looking towards the sun: x the sun's height and y the view's (degrees), z the shine of
   * the ground's texture, w the map's.
   */
  constexpr char kRun[] = R"HLSL(
static const float4 Cases[6] = {
    float4(15, 25, 0, 0.31), float4(8, 8, 0, 0.31), float4(15, 25, 1, 0.31), float4(8, 8, 1, 0.31), float4(45, 45, 1, 0.31),
    float4(8, 8, 1, 0)
};
RWStructuredBuffer<float> Out : register(u0);
[numthreads(6, 1, 1)] void Main(uint3 id : SV_DispatchThreadID)
{
    const float4 c = Cases[id.x];
    SpecularColor = c.w;
    const float shine = ScfaGroundShine(c.z);
    const float2 a = radians(c.xy);
    Out[id.x] = ScfaSunResponse(0, 0.04 * shine, shine, ScfaGroundRoughness(shine), 1, float3(0, 1, 0),
        float3(-cos(a.y), sin(a.y), 0), float3(cos(a.x), sin(a.x), 0)).x;
}
)HLSL";

  /**
   * A pixel of ground two units wide whose normals stay as they are, lean together, lean apart, lean together seen from
   * the other side of the screen, and lean together as far as they can; then the second one with the effect off.
   */
  constexpr char kCreaseRun[] = R"HLSL(
static const float4 Cases[6] = {
    float4(0, 1, 1, 0), float4(-0.02, 1, 1, 0), float4(0.1, 1, 1, 0), float4(-0.02, -1, 1, 0), float4(-9, 1, 1, 0),
    float4(-0.02, 1, 0, 0)
};
RWStructuredBuffer<float> Out : register(u0);
[numthreads(6, 1, 1)] void Main(uint3 id : SV_DispatchThreadID)
{
    const float4 c = Cases[id.x];
    Out[id.x] = ScfaCreaseSky(float2(2 * c.y, 0), float2(0, 2), float2(c.x * c.y, 0), float2(0, c.x), c.z);
}
)HLSL";

  /**
   * What `run` writes for its six cases: with kRun, what the highlight adds to the ground's own colour as a share of
   * the sun's light; with kCreaseRun, the share of the sky's light that is left.
   */
  [[nodiscard]] std::vector<float> RunCases(
    const std::string& terrain,
    const char* const run
  )
  {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    if (
      FAILED(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, &level, 1U, D3D11_SDK_VERSION, &device, nullptr, &context
      ))
    ) {
      ADD_FAILURE() << "no software device";
      return {};
    }
    const std::string source = terrain + run;
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT compiled =
      D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, "Main", "cs_5_0", 0U, 0U, &code, &errors);
    EXPECT_TRUE(SUCCEEDED(compiled)) << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
    ComPtr<ID3D11ComputeShader> shader;
    if (
      FAILED(compiled) ||
      FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))
    ) {
      return {};
    }
    std::vector<float> values(6U);
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(values.size() * sizeof(float));
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(float);
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11Buffer> read;
    ComPtr<ID3D11UnorderedAccessView> view;
    EXPECT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &buffer)));
    EXPECT_TRUE(SUCCEEDED(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &view)));
    desc.BindFlags = 0U;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &read)));
    ID3D11UnorderedAccessView* const views[] = {view.Get()};
    context->CSSetShader(shader.Get(), nullptr, 0U);
    context->CSSetUnorderedAccessViews(0U, 1U, views, nullptr);
    context->Dispatch(1U, 1U, 1U);
    context->CopyResource(read.Get(), buffer.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(read.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
      ADD_FAILURE() << "the result can't be read";
      return {};
    }
    std::memcpy(values.data(), mapped.pData, values.size() * sizeof(float));
    context->Unmap(read.Get(), 0U);
    return values;
  }

  TEST(
    GroundSheen,
    DullGroundDoesNotShineUnderALowSun
  )
  {
    std::string terrain = kTerrain;
    const moho::lighting::PatchResult patched = moho::lighting::PatchTerrainLighting(terrain);
    ASSERT_TRUE(patched.patched) << patched.error;
    const std::vector<float> shine = RunCases(terrain, kRun);
    ASSERT_EQ(shine.size(), 6U);
    // it once added 0.49 and 4.0 of the sun's light here, over sand whose own colour is 0.2
    EXPECT_LT(shine[0], 0.001f);
    EXPECT_LT(shine[1], 0.001f);
    // a smooth surface keeps a highlight, the stronger the lower the sun, and little of one from above
    EXPECT_GT(shine[2], 0.1f);
    EXPECT_GT(shine[3], 2.0f * shine[2]);
    EXPECT_LT(shine[4], 0.1f);
    // and none on a map that wants no shine on its ground
    EXPECT_LT(shine[5], 0.001f);
  }

  TEST(
    GroundSheen,
    HollowsSeeLessSkyThanRidges
  )
  {
    std::string terrain = kTerrain;
    const moho::lighting::PatchResult patched = moho::lighting::PatchTerrainLighting(terrain);
    ASSERT_TRUE(patched.patched) << patched.error;
    const std::vector<float> sky = RunCases(terrain, kCreaseRun);
    ASSERT_EQ(sky.size(), 6U);
    EXPECT_NEAR(sky[0], 1.0f, 0.0001f);
    EXPECT_NEAR(sky[1], 0.76f, 0.001f);
    EXPECT_NEAR(sky[2], 1.2f, 0.001f);
    EXPECT_NEAR(sky[3], sky[1], 0.0001f);
    EXPECT_NEAR(sky[4], 0.3f, 0.001f);
    EXPECT_NEAR(sky[5], 1.0f, 0.0001f);
  }
} // namespace
#endif
