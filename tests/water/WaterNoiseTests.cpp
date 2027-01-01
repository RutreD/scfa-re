// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The noise of WaterShaderCommon.h and ExactNoise.h, run on a software Direct3D 11 device (WARP) and compiled in more
// than one way: every compilation has to give the very same numbers, or the water and the snow jump when a driver
// compiles its shaders anew. And the waves of the sea that WaterWaves.h draws from a seed.

#include "platform/PlatformDefines.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/ExactNoise.h"
#include "moho/terrain/water/WaterShaderCommon.h"
#include "moho/terrain/water/WaterWaves.h"

namespace
{
  using moho::water::WaveTable;

  TEST(
    WaterWaves,
    EverySeedHasASeaOfItsOwn
  )
  {
    const WaveTable one = moho::water::MakeWaveTable(503.0f);
    const WaveTable again = moho::water::MakeWaveTable(503.0f);
    const WaveTable other = moho::water::MakeWaveTable(504.0f);
    EXPECT_EQ(std::memcmp(&one, &again, sizeof(one)), 0);
    EXPECT_NE(std::memcmp(&one, &other, sizeof(one)), 0);
    EXPECT_FLOAT_EQ(one.wind[0], std::cos(moho::water::WindAngle(503.0f)));
  }

  TEST(
    WaterWaves,
    WavesAreOfTheSizesOfASea
  )
  {
    for (int seed = 1; seed < 998; ++seed) {
      const WaveTable table = moho::water::MakeWaveTable(static_cast<float>(seed));
      for (int i = 0; i < WaveTable::kShoreWaves; ++i) {
        const float* const wave = table.shoreWaves[i];
        const float k = std::hypot(wave[0], wave[1]);
        const float length = 6.2832f / k;
        EXPECT_GE(length, 7.99f);
        EXPECT_LE(length, 60.01f);
        EXPECT_NEAR(wave[2] * wave[2], 3.2f * k, 1.0e-4f); // a wave of deep water
        EXPECT_GT(table.shoreHeights[i], 0.01f);
        EXPECT_LT(table.shoreHeights[i], 0.16f);
        // within 1.6 radians of the wind
        EXPECT_GT((wave[0] * table.wind[0] + wave[1] * table.wind[1]) / k, std::cos(1.61f));
      }
      for (const auto& wave : table.swellWaves) {
        EXPECT_NEAR(std::hypot(wave[0], wave[1]), 1.0f, 1.0e-5f);
        EXPECT_GT(wave[0] * table.wind[0] + wave[1] * table.wind[1], std::cos(0.76f));
      }
    }
  }
} // namespace

#if SCFA_PLATFORM_WINDOWS
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace
{
  constexpr unsigned kSide = 128U;

  /**
   * the cells: some near the middle of the map, some thousands away on either side
   */
  constexpr char kRun[] = R"HLSL(
RWStructuredBuffer<float4> Out : register(u0);
[numthreads(128, 1, 1)] void Main(uint3 id : SV_DispatchThreadID)
{
    const float2 at = float2(id.x, id.y) - 64.0 + ((id.x & 1u) != 0u ? float2(39000.0, -7000.0) : 0.0);
    Out[id.y * 128u + id.x] = ScfaNoiseCorners(at);
}
)HLSL";

  /**
   * What the shader has to give for one corner, in whole numbers proper.
   */
  [[nodiscard]] float Expected(
    const long long x,
    const long long y
  )
  {
    const auto whole = [](const long long v) {
      return ((v % 887) + 887) % 887;
    };
    const long long a = whole(whole(x) * whole(x));
    const long long cube = whole(a * whole(x));
    const long long h = whole(cube + whole(13 * y));
    return (static_cast<float>(whole(h * h + cube)) + 0.5f) / 887.0f;
  }

  /**
   * The shared header's numbers: a square's corners in the first half, then a cube's lower and upper ones.
   */
  constexpr char kRunShared[] = R"HLSL(
RWStructuredBuffer<float4> Out : register(u0);
[numthreads(128, 1, 1)]
void Main(uint3 id : SV_DispatchThreadID)
{
    const float2 at = float2(id.x, id.y) - 64.0 + ((id.x & 1u) != 0u ? float2(39000.0, -7000.0) : 0.0);
    float4 low, high;
    ExactCorners3(float3(at, 5.0 * id.y - 300.0), low, high);
    Out[id.y * 128u + id.x] = id.y < 43u ? ExactCorners(at) : id.y < 86u ? low : high;
}
)HLSL";

  /**
   * The same for a corner of a cube.
   */
  [[nodiscard]] float Expected3(
    const long long x,
    const long long y,
    const long long z
  )
  {
    const auto whole = [](const long long v) {
      return ((v % 887) + 887) % 887;
    };
    const long long cube = whole(whole(whole(x) * whole(x)) * whole(x));
    const long long flat = whole(cube + whole(13 * y));
    const long long h = whole(whole(flat * flat + cube) + whole(13 * z));
    return (static_cast<float>(whole(h * h + cube)) + 0.5f) / 887.0f;
  }

  [[nodiscard]] std::vector<std::array<float, 4>> Corners(
    const std::string& source,
    const UINT flags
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
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT compiled =
      D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, "Main", "cs_5_0", flags, 0U, &code, &errors);
    EXPECT_TRUE(SUCCEEDED(compiled)) << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
    ComPtr<ID3D11ComputeShader> shader;
    if (
      FAILED(compiled) ||
      FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))
    ) {
      return {};
    }
    std::vector<std::array<float, 4>> values(kSide * kSide);
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(values.size() * sizeof(values[0]));
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(values[0]);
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
    context->Dispatch(1U, kSide, 1U);
    context->CopyResource(read.Get(), buffer.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(read.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
      ADD_FAILURE() << "the result can't be read";
      return {};
    }
    std::memcpy(values.data(), mapped.pData, values.size() * sizeof(values[0]));
    context->Unmap(read.Get(), 0U);
    return values;
  }

  constexpr UINT kWays[] =
    {0U, D3DCOMPILE_SKIP_OPTIMIZATION, D3DCOMPILE_OPTIMIZATION_LEVEL3, D3DCOMPILE_IEEE_STRICTNESS};

  constexpr char kRunTriangle[] = R"HLSL(
RWStructuredBuffer<float4> Out : register(u0);
[numthreads(128, 1, 1)]
void Main(uint3 id : SV_DispatchThreadID)
{
    const float2 at = float2(id.x, id.y) - 64.0 + ((id.x & 1u) != 0u ? float2(39000.0, -7000.0) : 0.0);
    Out[id.y * 128u + id.x] = float4(ScfaTriangleCorners(at, float2(1, 0)), ScfaTriangleCorners(at, float2(0, 1)).y);
}
)HLSL";

  TEST(
    WaterNoise,
    EveryCompilationGivesTheSameTriangles
  )
  {
    const auto expected = [](const long long x, const long long y) {
      const long long t = (((x + 48 * y) % 887) + 887) % 887;
      return (static_cast<float>(t * t % 887 * t % 887) + 0.5f) / 887.0f;
    };
    for (const UINT way : kWays) {
      const std::vector<std::array<float, 4>> values =
        Corners(std::string(moho::water::kWaterNoiseHlsl) + kRunTriangle, way);
      ASSERT_EQ(values.size(), kSide * kSide);
      for (unsigned i = 0U; i < values.size(); ++i) {
        const long long x = static_cast<long long>(i % kSide) - 64 + ((i & 1U) != 0U ? 39000 : 0);
        const long long y = static_cast<long long>(i / kSide) - 64 - ((i & 1U) != 0U ? 7000 : 0);
        ASSERT_NEAR(values[i][0], expected(x, y), 1.0e-6f) << x << ", " << y << ", way " << way;
        ASSERT_NEAR(values[i][1], expected(x + 1, y), 1.0e-6f) << x << ", " << y << ", way " << way;
        ASSERT_NEAR(values[i][2], expected(x + 1, y + 1), 1.0e-6f) << x << ", " << y << ", way " << way;
        ASSERT_NEAR(values[i][3], expected(x, y + 1), 1.0e-6f) << x << ", " << y << ", way " << way;
      }
    }
  }

  TEST(
    WaterNoise,
    EveryCompilationGivesTheSameNumbers
  )
  {
    for (const UINT way : kWays) {
      const std::vector<std::array<float, 4>> values = Corners(std::string(moho::water::kWaterNoiseHlsl) + kRun, way);
      ASSERT_EQ(values.size(), kSide * kSide);
      std::array<int, 16> count{};
      for (unsigned i = 0U; i < values.size(); ++i) {
        const long long x = static_cast<long long>(i % kSide) - 64 + ((i & 1U) != 0U ? 39000 : 0);
        const long long y = static_cast<long long>(i / kSide) - 64 - ((i & 1U) != 0U ? 7000 : 0);
        ASSERT_NEAR(values[i][0], Expected(x, y), 1.0e-6f) << x << ", " << y << ", way " << way;
        ASSERT_NEAR(values[i][1], Expected(x + 1, y), 1.0e-6f) << x << ", " << y << ", way " << way;
        ASSERT_NEAR(values[i][2], Expected(x, y + 1), 1.0e-6f) << x << ", " << y << ", way " << way;
        ASSERT_NEAR(values[i][3], Expected(x + 1, y + 1), 1.0e-6f) << x << ", " << y << ", way " << way;
        ++count[static_cast<std::size_t>(values[i][0] * 16.0f)];
      }
      const auto [least, most] = std::minmax_element(count.begin(), count.end());
      EXPECT_GT(*least, 850); // 1024 each on average
      EXPECT_LT(*most, 1200);
    }
  }

  TEST(
    ExactNoise,
    EveryCompilationGivesTheSameNumbers
  )
  {
    for (const UINT way : kWays) {
      const std::vector<std::array<float, 4>> values = Corners(std::string(SCFA_EXACT_NOISE_HLSL) + kRunShared, way);
      ASSERT_EQ(values.size(), kSide * kSide);
      for (unsigned i = 0U; i < values.size(); ++i) {
        const long long row = static_cast<long long>(i / kSide);
        const long long x = static_cast<long long>(i % kSide) - 64 + ((i & 1U) != 0U ? 39000 : 0);
        const long long y = row - 64 - ((i & 1U) != 0U ? 7000 : 0);
        const long long z = 5 * row - 300 + (row < 86 ? 0 : 1);
        for (int corner = 0; corner < 4; ++corner) {
          const long long cx = x + (corner & 1);
          const long long cy = y + (corner >> 1);
          ASSERT_NEAR(values[i][corner], row < 43 ? Expected(cx, cy) : Expected3(cx, cy, z), 1.0e-6f)
            << cx << ", " << cy << ", " << z << ", way " << way;
        }
      }
    }
  }

  /**
   * Numbers that change slowly from cell to cell along an axis show as streaks.
   */
  TEST(
    ExactNoise,
    NoStreaksAlongAnAxis
  )
  {
    for (const bool alongY : {false, true}) {
      int longest = 0;
      for (int line = 0; line < 887; ++line) {
        int run = 0;
        for (int i = 0; i < 887; ++i) {
          const float here = alongY ? Expected(line, i) : Expected(i, line);
          const float next = alongY ? Expected(line, i + 1) : Expected(i + 1, line);
          run = std::fabs(next - here) < 0.05f ? run + 1 : 0;
          longest = run > longest ? run : longest;
        }
      }
      EXPECT_LT(longest, 7) << (alongY ? "along y" : "along x");
    }
  }
} // namespace
#endif
