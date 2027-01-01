// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of the post-process shaders (src/moho/render/SmaaShader.h, PostShader.h, FxaaShader.h): the real shaders
// run on a software Direct3D 11 device (WARP) over synthetic images whose answer is known. SMAA leaves flat areas and
// straight edges exactly as they are and moves the staircase of a slanted edge much closer to the exact pixel coverage
// of the line it was drawn from; the sharpening of ren_Sharpen leaves flat areas and full-contrast edges alone and adds
// contrast to soft edges; the grade leaves grey alone and lifts the saturation of dull colours more than that of strong
// ones; FXAA leaves flat areas alone and smooths a staircase. The grass shaders (GrassCoverShader.h) compile, every
// entry point.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/FxaaShader.h"
#include "moho/terrain/StratumMaskRange.h"
#include "moho/render/AtmosphereShader.h"
#include "moho/render/HdrShader.h"
#include "moho/render/SkySimShader.h"
#include "moho/render/WideBloomShader.h"
#include "moho/render/GrassCoverShader.h"
#include "moho/render/GroundPlantsShader.h"
#include "moho/render/GroundStonesShader.h"
#include "moho/render/GroundPatchShader.h"
#include "moho/render/HitMarkOverlaps.h"
#include "moho/render/HitMarks.h"
#include "moho/render/HitMarksShader.h"
#include "moho/render/ShieldRipplesShader.h"
#include "moho/render/SunDiscShader.h"
#include "moho/render/UnitWetShader.h"
#include "moho/render/WreckGroundShader.h"
#include "moho/render/PostShader.h"
#include "moho/render/SmaaShader.h"

using Microsoft::WRL::ComPtr;

namespace
{
  void Check(
    const bool condition,
    const char* const what
  )
  {
    EXPECT_TRUE(condition) << what;
  }

  constexpr int kWidth = 96;
  constexpr int kHeight = 64;

  using Image = std::vector<float>; // one luma value per pixel, replicated to grey

  struct Runner
  {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> edges, weights, blend, post, fxaa;
    ComPtr<ID3D11VertexShader> postVertexShader, fxaaVertexShader;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11BlendState> opaque;

    bool Init()
    {
      D3D_FEATURE_LEVEL level{};
      if (
        FAILED(D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, &level, &context
        ))
      ) {
        std::printf("no WARP device\n");
        return false;
      }
      const auto compile = [&](
                             const char* const source,
                             const std::size_t bytes,
                             const char* const entry,
                             const char* const profile,
                             ComPtr<ID3DBlob>& code
                           ) {
        ComPtr<ID3DBlob> errors;
        const HRESULT result =
          D3DCompile(source, bytes, "post", nullptr, nullptr, entry, profile, 0U, 0U, &code, &errors);
        if (FAILED(result)) {
          std::printf(
            "compile %s failed: %s\n", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?"
          );
        }
        return SUCCEEDED(result);
      };
      const char* const smaa = moho::kSmaaShaderSource;
      const std::size_t smaaBytes = sizeof(moho::kSmaaShaderSource) - 1U;
      ComPtr<ID3DBlob> blobs[8];
      if (
        !compile(smaa, smaaBytes, "SmaaVS", "vs_5_0", blobs[0]) ||
        !compile(smaa, smaaBytes, "SmaaEdgePS", "ps_5_0", blobs[1]) ||
        !compile(smaa, smaaBytes, "SmaaWeightsPS", "ps_5_0", blobs[2]) ||
        !compile(smaa, smaaBytes, "SmaaBlendPS", "ps_5_0", blobs[3]) ||
        !compile(moho::kPostShaderSource, sizeof(moho::kPostShaderSource) - 1U, "PostVS", "vs_5_0", blobs[4]) ||
        !compile(moho::kPostShaderSource, sizeof(moho::kPostShaderSource) - 1U, "PostPS", "ps_5_0", blobs[5]) ||
        !compile(moho::kFxaaShaderSource, sizeof(moho::kFxaaShaderSource) - 1U, "FxaaVS", "vs_5_0", blobs[6]) ||
        !compile(moho::kFxaaShaderSource, sizeof(moho::kFxaaShaderSource) - 1U, "FxaaPS", "ps_5_0", blobs[7])
      ) {
        return false;
      }
      device->CreateVertexShader(blobs[0]->GetBufferPointer(), blobs[0]->GetBufferSize(), nullptr, &vertexShader);
      device->CreateVertexShader(blobs[4]->GetBufferPointer(), blobs[4]->GetBufferSize(), nullptr, &postVertexShader);
      device->CreateVertexShader(blobs[6]->GetBufferPointer(), blobs[6]->GetBufferSize(), nullptr, &fxaaVertexShader);
      const auto pixel = [&](const int i, ComPtr<ID3D11PixelShader>& out) {
        device->CreatePixelShader(blobs[i]->GetBufferPointer(), blobs[i]->GetBufferSize(), nullptr, &out);
      };
      pixel(1, edges);
      pixel(2, weights);
      pixel(3, blend);
      pixel(5, post);
      pixel(7, fxaa);
      D3D11_BUFFER_DESC constantsDesc{};
      constantsDesc.ByteWidth = 32;
      constantsDesc.Usage = D3D11_USAGE_DEFAULT;
      constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      device->CreateBuffer(&constantsDesc, nullptr, &constants);
      D3D11_SAMPLER_DESC samplerDesc{};
      samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
      samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
      samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
      device->CreateSamplerState(&samplerDesc, &sampler);
      D3D11_RASTERIZER_DESC rasterDesc{};
      rasterDesc.FillMode = D3D11_FILL_SOLID;
      rasterDesc.CullMode = D3D11_CULL_NONE;
      device->CreateRasterizerState(&rasterDesc, &raster);
      D3D11_BLEND_DESC blendDesc{};
      blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
      device->CreateBlendState(&blendDesc, &opaque);
      return true;
    }

    struct Target
    {
      ComPtr<ID3D11Texture2D> texture;
      ComPtr<ID3D11RenderTargetView> rtv;
      ComPtr<ID3D11ShaderResourceView> srv;
    };

    Target MakeTarget(
      const std::uint8_t* const initial
    )
    {
      Target target;
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = kWidth;
      desc.Height = kHeight;
      desc.MipLevels = 1;
      desc.ArraySize = 1;
      desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      desc.SampleDesc.Count = 1;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
      const D3D11_SUBRESOURCE_DATA data{initial, kWidth * 4, 0};
      device->CreateTexture2D(&desc, initial != nullptr ? &data : nullptr, &target.texture);
      device->CreateRenderTargetView(target.texture.Get(), nullptr, &target.rtv);
      device->CreateShaderResourceView(target.texture.Get(), nullptr, &target.srv);
      return target;
    }

    void Draw(
      ID3D11PixelShader* const shader,
      Target& output,
      ID3D11ShaderResourceView* const first,
      ID3D11ShaderResourceView* const second,
      ID3D11VertexShader* const vertex = nullptr,
      const bool useConstants = false
    )
    {
      ID3D11ShaderResourceView* views[6] = {nullptr, nullptr, nullptr, nullptr, first, second};
      context->PSSetShaderResources(0, 6, views);
      ID3D11RenderTargetView* rtv = output.rtv.Get();
      context->OMSetRenderTargets(1, &rtv, nullptr);
      context->OMSetBlendState(opaque.Get(), nullptr, 0xFFFFFFFFU);
      context->RSSetState(raster.Get());
      const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f};
      context->RSSetViewports(1, &viewport);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(vertex != nullptr ? vertex : vertexShader.Get(), nullptr, 0);
      if (useConstants) {
        ID3D11Buffer* buffer = constants.Get();
        context->PSSetConstantBuffers(0, 1, &buffer);
      }
      context->PSSetShader(shader, nullptr, 0);
      ID3D11SamplerState* s = sampler.Get();
      context->PSSetSamplers(0, 1, &s);
      context->Draw(3, 0);
      ID3D11ShaderResourceView* none[6] = {};
      context->PSSetShaderResources(0, 6, none);
      ID3D11RenderTargetView* noTarget = nullptr;
      context->OMSetRenderTargets(1, &noTarget, nullptr);
    }

    std::vector<std::uint8_t> Read(
      Target& target
    )
    {
      D3D11_TEXTURE2D_DESC desc{};
      target.texture->GetDesc(&desc);
      desc.Usage = D3D11_USAGE_STAGING;
      desc.BindFlags = 0;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> staging;
      device->CreateTexture2D(&desc, nullptr, &staging);
      context->CopyResource(staging.Get(), target.texture.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      std::vector<std::uint8_t> bytes(kWidth * kHeight * 4);
      if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        for (int y = 0; y < kHeight; ++y) {
          std::copy_n(
            static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch,
            kWidth * 4,
            bytes.begin() + y * kWidth * 4
          );
        }
        context->Unmap(staging.Get(), 0);
      }
      return bytes;
    }

    static std::vector<std::uint8_t> ToBytes(
      const Image& image
    )
    {
      std::vector<std::uint8_t> bytes(kWidth * kHeight * 4);
      for (int i = 0; i < kWidth * kHeight; ++i) {
        const auto v = static_cast<std::uint8_t>(std::lround(std::clamp(image[i], 0.0f, 1.0f) * 255.0f));
        bytes[i * 4 + 0] = bytes[i * 4 + 1] = bytes[i * 4 + 2] = v;
        bytes[i * 4 + 3] = 255;
      }
      return bytes;
    }

    static Image ToImage(
      const std::vector<std::uint8_t>& bytes
    )
    {
      Image image(kWidth * kHeight);
      for (int i = 0; i < kWidth * kHeight; ++i) {
        image[i] = (bytes[i * 4] + bytes[i * 4 + 1] + bytes[i * 4 + 2]) / (3.0f * 255.0f);
      }
      return image;
    }

    Image Smaa(
      const Image& input
    )
    {
      const std::vector<std::uint8_t> bytes = ToBytes(input);
      Target source = MakeTarget(bytes.data());
      Target edgeTarget = MakeTarget(nullptr);
      Target weightTarget = MakeTarget(nullptr);
      Target out = MakeTarget(bytes.data());
      Draw(edges.Get(), edgeTarget, source.srv.Get(), nullptr);
      Draw(weights.Get(), weightTarget, edgeTarget.srv.Get(), nullptr);
      Draw(blend.Get(), out, source.srv.Get(), weightTarget.srv.Get());
      return ToImage(Read(out));
    }

    /**
     * PostPS over a grey image: sharpening 0..1 (negative: off), vibrance, contrast, film colour (0: off). Alpha is
     * not written by the program.
     */
    std::vector<std::uint8_t> PostBytes(
      const std::vector<std::uint8_t>& bytes,
      const float sharpen,
      const float vibrance,
      const float contrast,
      const float film = 0.0f
    )
    {
      Target source = MakeTarget(bytes.data());
      Target out = MakeTarget(bytes.data());
      const float values[8] = {
        1.0f / kWidth,
        1.0f / kHeight,
        static_cast<float>(kWidth),
        static_cast<float>(kHeight),
        sharpen,
        vibrance,
        contrast,
        film
      };
      context->UpdateSubresource(constants.Get(), 0, nullptr, values, 0, 0);
      Draw(post.Get(), out, source.srv.Get(), nullptr, postVertexShader.Get(), true);
      return Read(out);
    }

    Image Sharpen(
      const Image& input,
      const float amount
    )
    {
      return ToImage(PostBytes(ToBytes(input), amount, 0.0f, 0.0f));
    }

    Image Fxaa(
      const Image& input
    )
    {
      const std::vector<std::uint8_t> bytes = ToBytes(input);
      Target source = MakeTarget(bytes.data());
      Target out = MakeTarget(bytes.data());
      const float values[8] = {
        1.0f / kWidth, 1.0f / kHeight, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 0.0f, 0.0f, 0.0f
      };
      context->UpdateSubresource(constants.Get(), 0, nullptr, values, 0, 0);
      Draw(fxaa.Get(), out, source.srv.Get(), nullptr, fxaaVertexShader.Get(), true);
      return ToImage(Read(out));
    }
  };

  constexpr float kDark = 0.1f;
  constexpr float kLight = 0.9f;

  /**
   * A half-plane: light where y > slope * x + offset (pixel coordinates, y down). Returns the aliased image and the
   * exact coverage image.
   */
  void SlantedEdge(
    const float slope,
    const float offset,
    Image& aliased,
    Image& exact
  )
  {
    aliased.assign(kWidth * kHeight, kDark);
    exact.assign(kWidth * kHeight, kDark);
    constexpr int kSub = 16;
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        aliased[y * kWidth + x] = (y + 0.5f > slope * (x + 0.5f) + offset) ? kLight : kDark;
        int inside = 0;
        for (int sy = 0; sy < kSub; ++sy) {
          for (int sx = 0; sx < kSub; ++sx) {
            const float px = x + (sx + 0.5f) / kSub;
            const float py = y + (sy + 0.5f) / kSub;
            inside += py > slope * px + offset ? 1 : 0;
          }
        }
        exact[y * kWidth + x] = kDark + (kLight - kDark) * static_cast<float>(inside) / (kSub * kSub);
      }
    }
  }

  /**
   * Mean absolute error against the exact image over the pixels within `band` rows of the line (away from the image
   * border).
   */
  double BandError(
    const Image& image,
    const Image& exact,
    const float slope,
    const float offset,
    const float band
  )
  {
    double sum = 0.0;
    int count = 0;
    for (int y = 6; y < kHeight - 6; ++y) {
      for (int x = 8; x < kWidth - 8; ++x) {
        const float lineY = slope * (x + 0.5f) + offset;
        if (std::fabs((y + 0.5f) - lineY) <= band) {
          sum += std::fabs(image[y * kWidth + x] - exact[y * kWidth + x]);
          ++count;
        }
      }
    }
    return count > 0 ? sum / count : 0.0;
  }

  double MaxDifference(
    const Image& a,
    const Image& b
  )
  {
    double worst = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
      worst = std::max(worst, static_cast<double>(std::fabs(a[i] - b[i])));
    }
    return worst;
  }

  Image Filled(
    const std::function<float(int, int)>& value
  )
  {
    Image image(kWidth * kHeight);
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        image[y * kWidth + x] = value(x, y);
      }
    }
    return image;
  }
} // namespace

class PostProcessShaders : public ::testing::Test
{
protected:
  void SetUp() override
  {
    if (!runner.Init()) {
      GTEST_SKIP() << "no software Direct3D 11 device";
    }
  }

  Runner runner;
};

TEST_F(
  PostProcessShaders,
  SmaaKeepsWhatIsAlreadyClean
)
{
  // ---- SMAA: what must not change
  // ------------------------------------------------------------------------------------------------------
  {
    const Image flat = Filled([](int, int) {
      return 0.4f;
    });
    Check(MaxDifference(runner.Smaa(flat), flat) < 0.003, "SMAA leaves a flat image alone");

    const Image vertical = Filled([](int x, int) {
      return x < 40 ? kDark : kLight;
    });
    Check(MaxDifference(runner.Smaa(vertical), vertical) < 0.003, "SMAA leaves a straight vertical edge alone");
    const Image horizontal = Filled([](int, int y) {
      return y < 30 ? kDark : kLight;
    });
    Check(MaxDifference(runner.Smaa(horizontal), horizontal) < 0.003, "SMAA leaves a straight horizontal edge alone");

    // A box much longer than the search (16 pixels each way): the middle of its sides is out of reach of the corners
    // and stays sharp. Near a corner SMAA rounds the edge, as the reference implementation does.
    const Image box = Filled([](int x, int y) {
      return (x >= 12 && x < 84 && y >= 4 && y < 60) ? kLight : kDark;
    });
    const Image boxOut = runner.Smaa(box);
    double sideDifference = 0.0;
    for (int y = 4 + 17; y < 60 - 17; ++y) {
      for (int x : {11, 12, 83, 84}) {
        sideDifference =
          std::max(sideDifference, static_cast<double>(std::fabs(boxOut[y * kWidth + x] - box[y * kWidth + x])));
      }
    }
    for (int x = 12 + 17; x < 84 - 17; ++x) {
      for (int y : {3, 4, 59, 60}) {
        sideDifference =
          std::max(sideDifference, static_cast<double>(std::fabs(boxOut[y * kWidth + x] - box[y * kWidth + x])));
      }
    }
    Check(sideDifference < 0.003, "SMAA keeps the long sides of a box sharp");
    // The corner pixel is blended with its neighbours, not left alone and not replaced.
    const float corner = boxOut[4 * kWidth + 12];
    Check(corner > kLight - 0.45f && corner < kLight - 0.01f, "SMAA rounds the corner of a box a little");
    // Along the top edge the blend dies away smoothly from the corner: no step where the search gives up 16 pixels out.
    double worstStep = 0.0;
    for (int x = 12; x < 48; ++x) {
      worstStep =
        std::max(worstStep, static_cast<double>(std::fabs(boxOut[4 * kWidth + x + 1] - boxOut[4 * kWidth + x])));
    }
    std::printf("box top edge: worst step between neighbouring pixels near a corner %.3f\n", worstStep);
    Check(worstStep < 0.06, "SMAA's blend along a long edge fades out without a step");
  }
}

TEST_F(
  PostProcessShaders,
  SmaaMovesSlantedEdgesCloserToTheExactCoverage
)
{
  // ---- SMAA: slanted edges get closer to the exact coverage
  // -----------------------------------------------------------------------------
  const float slopes[] = {0.0625f, 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, -0.25f, -1.0f};
  for (const float slope : slopes) {
    // The staircase of a slanted line depends on where the line sits in the pixel grid; average over nine positions.
    double before = 0.0;
    double after = 0.0;
    float lo = 1.0f;
    float hi = 0.0f;
    const float band = 2.5f * std::max(1.0f, std::fabs(slope));
    for (int k = 1; k <= 9; ++k) {
      const float offset = (slope >= 0.0f ? 14.0f : 40.0f) + 0.1f * static_cast<float>(k);
      Image aliased, exact;
      SlantedEdge(slope, offset, aliased, exact);
      const Image filtered = runner.Smaa(aliased);
      before += BandError(aliased, exact, slope, offset, band) / 9.0;
      after += BandError(filtered, exact, slope, offset, band) / 9.0;
      lo = std::min(lo, *std::min_element(filtered.begin(), filtered.end()));
      hi = std::max(hi, *std::max_element(filtered.begin(), filtered.end()));
    }
    std::printf(
      "slope %+.4f: mean error in the band %.4f aliased, %.4f SMAA (%.0f %% of it)\n",
      slope,
      before,
      after,
      100.0 * after / before
    );
    char what[96];
    std::snprintf(what, sizeof(what), "SMAA moves a slope %.4f edge closer to the exact coverage", slope);
    Check(after < 0.8 * before, what);
    Check(lo > kDark - 0.01f && hi < kLight + 0.01f, "SMAA output stays between the two colours");
  }
}

TEST_F(
  PostProcessShaders,
  SharpeningLeavesFlatAreasAndHardEdgesAlone
)
{
  const Image flat = Filled([](int, int) {
    return 0.4f;
  });
  Check(MaxDifference(runner.Sharpen(flat, 1.0f), flat) < 0.003, "sharpening leaves a flat image alone");

  const Image hard = Filled([](int x, int) {
    return x < 40 ? 0.0f : 1.0f;
  });
  Check(MaxDifference(runner.Sharpen(hard, 1.0f), hard) < 0.003, "sharpening does not touch a full-contrast edge");

  // A negative strength is off: the image comes back as it went in.
  const Image soft = Filled([](int x, int) {
    return std::clamp(0.3f + (x - 40) * 0.08f, 0.3f, 0.7f);
  });
  Check(MaxDifference(runner.Sharpen(soft, -1.0f), soft) < 0.003, "a negative strength leaves a soft edge alone");
}

TEST_F(
  PostProcessShaders,
  SharpeningHardlyDeepensGrain
)
{
  const Image grain = Filled([](int x, int y) {
    std::uint32_t h = (static_cast<std::uint32_t>(x) * 73856093U) ^ (static_cast<std::uint32_t>(y) * 19349663U);
    h ^= h >> 13U;
    h *= 0x5bd1e995U;
    h ^= h >> 15U;
    return 0.25f + 0.2f * static_cast<float>(h & 0xFFU) / 255.0f;
  });
  const Image sharp = runner.Sharpen(grain, 1.0f);
  const auto roughness = [](const Image& image) {
    double sum = 0.0;
    for (std::size_t i = 1U; i < image.size(); ++i) {
      sum += std::abs(image[i] - image[i - 1U]);
    }
    return sum;
  };
  std::printf("sharpened grain: %.2f times as rough\n", roughness(sharp) / roughness(grain));
  Check(roughness(sharp) < roughness(grain) * 1.4, "grain grows by less than 40 % at full strength");
}

TEST_F(
  PostProcessShaders,
  SharpeningAddsContrastToSoftEdgesMoreWithMoreStrength
)
{
  const Image soft = Filled([](int x, int) {
    return std::clamp(0.3f + (x - 40) * 0.08f, 0.3f, 0.7f);
  });
  const Image low = runner.Sharpen(soft, 0.25f);
  const Image high = runner.Sharpen(soft, 1.0f);
  // At the foot of the ramp the value dips below the original, at its head it rises above.
  const float foot = soft[30 * kWidth + 40];
  const float head = soft[30 * kWidth + 45];
  Check(
    low[30 * kWidth + 40] < foot - 0.003f && high[30 * kWidth + 40] < low[30 * kWidth + 40],
    "sharpening deepens the foot of a soft edge (more strength, more)"
  );
  Check(
    low[30 * kWidth + 45] > head + 0.003f && high[30 * kWidth + 45] > low[30 * kWidth + 45],
    "sharpening raises the head of a soft edge (more strength, more)"
  );
  Check(
    *std::min_element(high.begin(), high.end()) >= 0.0f && *std::max_element(high.begin(), high.end()) <= 1.0f,
    "sharpened values stay in range"
  );
}

TEST_F(
  PostProcessShaders,
  GradeLeavesGreyAloneAndLiftsDullColoursMoreThanStrongOnes
)
{
  const auto pixels = [](const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
    std::vector<std::uint8_t> bytes(kWidth * kHeight * 4);
    for (int i = 0; i < kWidth * kHeight; ++i) {
      bytes[i * 4 + 0] = r;
      bytes[i * 4 + 1] = g;
      bytes[i * 4 + 2] = b;
      bytes[i * 4 + 3] = 255;
    }
    return bytes;
  };
  const auto saturation = [](const std::vector<std::uint8_t>& bytes) {
    const int i = (30 * kWidth + 40) * 4;
    return static_cast<float>(
      std::max({bytes[i], bytes[i + 1], bytes[i + 2]}) - std::min({bytes[i], bytes[i + 1], bytes[i + 2]})
    );
  };
  // Vibrance only: grey stays grey; a dull colour gains saturation; a strong one gains less.
  const std::vector<std::uint8_t> grey = runner.PostBytes(pixels(120, 120, 120), -1.0f, 0.5f, 0.0f);
  Check(saturation(grey) <= 1.0f, "the grade leaves grey alone");
  const std::vector<std::uint8_t> dullIn = pixels(120, 100, 100);
  const std::vector<std::uint8_t> strongIn = pixels(220, 40, 40);
  // The gain in proportion to the saturation the colour had.
  const float dullGain = saturation(runner.PostBytes(dullIn, -1.0f, 0.5f, 0.0f)) / saturation(dullIn) - 1.0f;
  const float strongGain = saturation(runner.PostBytes(strongIn, -1.0f, 0.5f, 0.0f)) / saturation(strongIn) - 1.0f;
  std::printf(
    "vibrance: dull colour %+.0f %%, strong colour %+.0f %% of its saturation\n", 100.0f * dullGain, 100.0f * strongGain
  );
  Check(dullGain > 0.2f, "the grade lifts the saturation of a dull colour");
  Check(strongGain < dullGain * 0.5f, "the grade lifts a strong colour less than a dull one");
  // Both off: the image is untouched.
  const std::vector<std::uint8_t> same = runner.PostBytes(dullIn, -1.0f, 0.0f, 0.0f);
  Check(
    same[(30 * kWidth + 40) * 4] == 120 && same[(30 * kWidth + 40) * 4 + 1] == 100,
    "no sharpening and no grade return the input"
  );
}

/**
 * The film grade (ren_Grade 2: vibrance -0.25, colour 0.85) calms colour, dull colours most, and lifts dark tones a
 * little while pure black (the map's edge, the shroud) stays black.
 */
TEST_F(
  PostProcessShaders,
  FilmGradeCalmsDullColoursMoreThanTeamColours
)
{
  const auto pixels = [](const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
    std::vector<std::uint8_t> bytes(kWidth * kHeight * 4);
    for (int i = 0; i < kWidth * kHeight; ++i) {
      bytes[i * 4 + 0] = r;
      bytes[i * 4 + 1] = g;
      bytes[i * 4 + 2] = b;
      bytes[i * 4 + 3] = 255;
    }
    return bytes;
  };
  const int at = (30 * kWidth + 40) * 4;
  const auto saturation = [at](const std::vector<std::uint8_t>& bytes) {
    return static_cast<float>(
      std::max({bytes[at], bytes[at + 1], bytes[at + 2]}) - std::min({bytes[at], bytes[at + 1], bytes[at + 2]})
    );
  };
  const auto film = [&](const std::vector<std::uint8_t>& in) {
    return runner.PostBytes(in, -1.0f, -0.25f, 0.0f, 0.85f);
  };
  const std::vector<std::uint8_t> grey = film(pixels(120, 120, 120));
  Check(saturation(grey) <= 1.0f, "the film grade leaves grey grey");
  const std::vector<std::uint8_t> black = film(pixels(0, 0, 0));
  Check(black[at] == 0 && black[at + 1] == 0 && black[at + 2] == 0, "the film grade leaves pure black black");
  const std::vector<std::uint8_t> dark = film(pixels(12, 12, 12));
  Check(dark[at] >= 14 && dark[at] <= 18, "the film grade lifts dark tones a little");
  const std::vector<std::uint8_t> dullIn = pixels(110, 120, 80);
  const std::vector<std::uint8_t> strongIn = pixels(220, 40, 40);
  const float dullKept = saturation(film(dullIn)) / saturation(dullIn);
  const float strongKept = saturation(film(strongIn)) / saturation(strongIn);
  std::printf(
    "film grade: dull colour keeps %.0f %%, strong colour %.0f %% of its saturation\n",
    100.0f * dullKept,
    100.0f * strongKept
  );
  Check(dullKept < 0.75f, "the film grade calms a dull colour");
  Check(strongKept > dullKept, "a strong colour keeps more of its colour than a dull one");
  Check(strongKept > 0.6f, "team colours stay recognisable");
  // At the High preset's constants (sharpening 0.5, contrast 0.15; a flat image, so sharpening adds nothing).
  const auto high = [&](const std::vector<std::uint8_t>& in) {
    return runner.PostBytes(in, 0.5f, -0.25f, 0.15f, 0.85f);
  };
  const float dullHigh = saturation(high(dullIn)) / saturation(dullIn);
  const float strongHigh = saturation(high(strongIn)) / saturation(strongIn);
  const std::vector<std::uint8_t> blackHigh = high(pixels(0, 0, 0));
  const std::vector<std::uint8_t> darkHigh = high(pixels(12, 12, 12));
  std::printf(
    "film grade at High: dull keeps %.0f %%, strong %.0f %%, black %d, dark 12 -> %d\n",
    100.0f * dullHigh,
    100.0f * strongHigh,
    blackHigh[at],
    darkHigh[at]
  );
  Check(strongHigh > dullHigh && strongHigh > 0.6f, "at High's constants team colours keep more than dull ones");
  Check(blackHigh[at] == 0, "at High's constants pure black stays black");
  Check(darkHigh[at] >= 12 && darkHigh[at] <= 18, "at High's constants dark tones keep about their level");
}

TEST_F(
  PostProcessShaders,
  FxaaLeavesFlatAreasAndSmoothsAStaircase
)
{
  const Image flat = Filled([](int, int) {
    return 0.4f;
  });
  Check(MaxDifference(runner.Fxaa(flat), flat) < 0.003, "FXAA leaves a flat image alone");

  double before = 0.0;
  double after = 0.0;
  for (int k = 1; k <= 5; ++k) {
    const float offset = 14.0f + 0.15f * static_cast<float>(k);
    Image aliased, exact;
    SlantedEdge(0.25f, offset, aliased, exact);
    const Image filtered = runner.Fxaa(aliased);
    before += BandError(aliased, exact, 0.25f, offset, 2.5f);
    after += BandError(filtered, exact, 0.25f, offset, 2.5f);
  }
  std::printf("FXAA: mean error in the band %.4f aliased, %.4f filtered\n", before / 5.0, after / 5.0);
  Check(after < 0.9 * before, "FXAA moves a slanted edge closer to the exact coverage");
}

/**
 * The HDR pass (its exposure meter included), the bloom's halvings and the sky's cloud shadows compile at every entry
 * point, as the grass does below: a compile error would only show as a pass that silently stays off.
 */
TEST(
  HdrBloomSkyShaders,
  EveryEntryCompiles
)
{
  struct Entry
  {
    const char* source;
    std::size_t bytes;
    const char* name;
    const char* profile;
  };
  const Entry entries[] = {
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "HdrVS", "vs_5_0"},
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "HdrPS", "ps_5_0"},
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "HdrMaskPS", "ps_5_0"},
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "HdrMaskAddPS", "ps_5_0"},
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "HdrClampPS", "ps_5_0"},
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "HdrRecutPS", "ps_5_0"},
    {moho::kHdrShaderSource, sizeof(moho::kHdrShaderSource) - 1U, "ExposureCS", "cs_5_0"},
    {moho::kWideBloomShaderSource, sizeof(moho::kWideBloomShaderSource) - 1U, "WideVS", "vs_5_0"},
    {moho::kWideBloomShaderSource, sizeof(moho::kWideBloomShaderSource) - 1U, "DownPS", "ps_5_0"},
    {moho::kWideBloomShaderSource, sizeof(moho::kWideBloomShaderSource) - 1U, "DownHdrPS", "ps_5_0"},
    {moho::kWideBloomShaderSource, sizeof(moho::kWideBloomShaderSource) - 1U, "UpPS", "ps_5_0"},
    {moho::kWideBloomShaderSource, sizeof(moho::kWideBloomShaderSource) - 1U, "RoomPS", "ps_5_0"},
    {moho::kSkySimShaderSource, sizeof(moho::kSkySimShaderSource) - 1U, "CloudShadowCS", "cs_5_0"},
    {moho::kSkySimShaderSource, sizeof(moho::kSkySimShaderSource) - 1U, "CloudsHalfCS", "cs_5_0"},
    {moho::kSkySimShaderSource, sizeof(moho::kSkySimShaderSource) - 1U, "NoiseCellsCS", "cs_5_0"},
    {moho::kSkySimShaderSource, sizeof(moho::kSkySimShaderSource) - 1U, "CloudShadowPS", "ps_5_0"},
    {moho::kSkySimShaderSource, sizeof(moho::kSkySimShaderSource) - 1U, "SkyPS", "ps_5_0"},
    {moho::kSkySimShaderSource, sizeof(moho::kSkySimShaderSource) - 1U, "HorizonCS", "cs_5_0"},
    {moho::kSunDiscShaderSource, sizeof(moho::kSunDiscShaderSource) - 1U, "DiscVS", "vs_5_0"},
    {moho::kSunDiscShaderSource, sizeof(moho::kSunDiscShaderSource) - 1U, "DiscPS", "ps_5_0"},
    {moho::kSunDiscShaderSource, sizeof(moho::kSunDiscShaderSource) - 1U, "SunShareCS", "cs_5_0"},
    {moho::kSunDiscShaderSource, sizeof(moho::kSunDiscShaderSource) - 1U, "HaloVS", "vs_5_0"},
    {moho::kSunDiscShaderSource, sizeof(moho::kSunDiscShaderSource) - 1U, "HaloPS", "ps_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "AtmosphereCS", "cs_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "SunBoundsCS", "cs_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "AtmospherePackedTilesCS", "cs_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "FroxelCS", "cs_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "FroxelIntegrateCS", "cs_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "FroxelApplyCS", "cs_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "AtmosphereCompositePS", "ps_5_0"},
    {moho::kAtmosphereShaderSource, sizeof(moho::kAtmosphereShaderSource) - 1U, "AtmosphereGlowPS", "ps_5_0"},
  };
  for (const Entry& entry : entries) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT result = D3DCompile(
      entry.source, entry.bytes, entry.name, nullptr, nullptr, entry.name, entry.profile, 0U, 0U, &code, &errors
    );
    EXPECT_TRUE(SUCCEEDED(result)) << entry.name << ": "
                                   << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
  }
}

/**
 * The masks as each terrain shader reads them: the original and half-range shaders through saturate(2m - 1), the 1xx
 * and 2xx ones with the eighth stratum as roughness, not a layer.
 */
TEST(
  StratumMaskRange,
  FollowsTheTerrainShaders
)
{
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("TTerrain"), 0xFF);
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("TTerrainXP"), 0xFF);
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("Terrain301"), 0xFF);
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("Terrain250B"), 0x7F);
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("Terrain050"), 0xFF);
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("Terrain200"), 0);
  EXPECT_EQ(moho::TERRAIN_RemappedStrata("terrainpbr"), 0);
  EXPECT_TRUE(moho::TERRAIN_EighthStratumIsLayer("TTerrainXP"));
  EXPECT_TRUE(moho::TERRAIN_EighthStratumIsLayer("Terrain301"));
  EXPECT_TRUE(moho::TERRAIN_EighthStratumIsLayer("Terrain050"));
  EXPECT_FALSE(moho::TERRAIN_EighthStratumIsLayer("Terrain250B"));
  EXPECT_FALSE(moho::TERRAIN_EighthStratumIsLayer("terrain101"));
  // the two original shaders draw four strata: the grass must not read what their maps hold in the second mask
  EXPECT_FALSE(moho::TERRAIN_BlendsSecondMask("TTerrain"));
  EXPECT_FALSE(moho::TERRAIN_BlendsSecondMask("TTerrainGlow"));
  EXPECT_TRUE(moho::TERRAIN_BlendsSecondMask("TTerrainXP"));
  EXPECT_TRUE(moho::TERRAIN_BlendsSecondMask("Terrain301"));
}

/**
 * Grass grows where the map's layers are grass, not where the lit colour looks green: a shadow or a light takes none
 * away. Layers without a texture count for nothing, and snow over a grass layer keeps it bare. Rock layers lay pebbles
 * unless the ground looks green.
 */
TEST(
  GrassCoverShader,
  PlacesByTheLayerMasks
)
{
  const std::string_view source(moho::kGrassCoverShaderSource);
  for (const std::string_view need :
       {"Strata.x > 0.5 ? GrassWhite(colour) : GrassLikeness(colour)",
        "Strata.x > 0.5 ? GrassMaterialUnder(xz, ground, stony, sand, snow) : ground",
        "Strata.x > 0.5 ? GrassMaterial(xz, colour, stony, sand, snowLayer) : GrassLikeness(colour)",
        "if (grass > 1.5) {",
        // white ground counts as snow only where snow can lie: a bright light on a meadow takes no grass away
        "saturate(known * (1.0 - white))",
        "return Layers[2].w * GrassSnowLikeness(colour);",
        // a layer without a texture counts for nothing: the lit colour (a light on the ground) never decides
        "if (grass < 0.0) {",
        "stony += weight * (stones >= 4.0 ? stones - 4.0 : stones);",
        "left *= 1.0 - masks[i];",
        "saturate(masks[s] * 2.0 - 1.0)",
        "masks[7] = 0.0;",
        "Layers[2].z > 0.5 ? GrassMaskAt(StratumMaskB, uv) : float4(0.0, 0.0, 0.0, 0.0)",
        "Texture2D<float4> StratumMaskB : register(t8);"}) {
    EXPECT_NE(source.find(need), std::string_view::npos) << need;
  }
}

/**
 * Added in our engine implementation: a stone's or a plant's shadow is a flat quad over ground that is not flat. Held
 * only centimetres off it, parts of it sink into the ground, and which parts changes as the camera moves: it blinks.
 */
TEST(
  GroundStonesShader,
  HoldsItsShadowOffTheGround
)
{
  const std::string_view stones(moho::kGroundStonesShaderSource);
  EXPECT_NE(
    stones.find("normalize(Eye.xyz - ground) * (0.10 + 0.0075 * length(Eye.xyz - ground))"), std::string_view::npos
  );
  // the plants lay theirs through the same function
  const std::string_view plants(moho::kGroundPlantsShaderSource);
  EXPECT_NE(plants.find("return StoneShadowOf(vertex, plant,"), std::string_view::npos);
}

/**
 * Added in our engine implementation: snow whitens the ground, and a stone must neither move nor change its size with
 * it, so nothing that places one may read the ground's colour or the snow on it (`cover` is only its look).
 */
TEST(
  GrassCoverShader,
  StonesLieWhereTheMapPutsThem
)
{
  const std::string_view source(moho::kGrassCoverShaderSource);
  const std::size_t chance = source.find("const float stoneChance =");
  const std::size_t chanceEnd = source.find("const float beside", chance);
  const std::size_t stone = source.find("const float larger = GrassHash", chanceEnd);
  const std::size_t stoneEnd = source.find("} else if (pick < grassChance)", stone);
  ASSERT_NE(stoneEnd, std::string_view::npos);
  for (const std::string_view part :
       {source.substr(chance, chanceEnd - chance), source.substr(stone, stoneEnd - stone)}) {
    for (const std::string_view weather : {"colour", "cover", "lit", "grassy"}) {
      EXPECT_EQ(part.find(weather), std::string_view::npos) << weather << " in: " << part;
    }
  }
}

/**
 * Added in our engine implementation: the shaders of what is laid on the ground compile (ren_WreckGround,
 * ren_HitMarks, ren_UnitWet), and those of units that come out of the water.
 */
TEST(
  GroundPatchShaders,
  EveryEntryCompiles
)
{
  const std::string wreck = std::string(moho::kGroundPatchShaderSource) + moho::kWreckGroundShaderSource;
  const std::string marks = moho::HitMarksSource(moho::HitMarkShaders::Plain);
  const std::string marksOwnerFirst = moho::HitMarksSource(moho::HitMarkShaders::OwnerFirst);
  const std::string marksDepthInTheDraw = moho::HitMarksSource(moho::HitMarkShaders::DepthInTheDraw);
  const std::string marksInBlocks = moho::HitMarksSource(moho::HitMarkShaders::InBlocks);
  const std::string wet = std::string(moho::kGroundPatchShaderSource) + moho::kUnitWetShaderSource;
  const std::string damp = std::string(moho::kGroundPatchShaderSource) + moho::kUnitWetGroundShaderSource;
  struct Entry
  {
    const std::string& source;
    const char* name;
    const char* profile;
  };
  for (const auto& [source, name, profile] :
       {Entry{wreck, "ScorchVS", "vs_5_0"},
        Entry{wreck, "ScorchPS", "ps_5_0"},
        Entry{wreck, "EmberPS", "ps_5_0"},
        Entry{wreck, "PieceVS", "vs_5_0"},
        Entry{wreck, "PiecePS", "ps_5_0"},
        Entry{marks, "MarkVS", "vs_5_0"},
        Entry{marks, "MarkPS", "ps_5_0"},
        Entry{marks, "MarkDepthCS", "cs_5_0"},
        Entry{marksOwnerFirst, "MarkVS", "vs_5_0"},
        Entry{marksOwnerFirst, "MarkPS", "ps_5_0"},
        Entry{marksOwnerFirst, "MarkDepthCS", "cs_5_0"},
        Entry{marksDepthInTheDraw, "MarkVS", "vs_5_0"},
        Entry{marksDepthInTheDraw, "MarkPS", "ps_5_0"},
        Entry{marksDepthInTheDraw, "MarkGroundCS", "cs_5_0"},
        Entry{marksInBlocks, "MarkVS", "vs_5_0"},
        Entry{marksInBlocks, "MarkPS", "ps_5_0"},
        Entry{wet, "WetKeepCS", "cs_5_0"},
        Entry{wet, "WetVS", "vs_5_0"},
        Entry{wet, "WetPS", "ps_5_0"},
        Entry{wet, "DropVS", "vs_5_0"},
        Entry{wet, "DropPS", "ps_5_0"},
        Entry{damp, "DampVS", "vs_5_0"},
        Entry{damp, "DampPS", "ps_5_0"}}) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT result =
      D3DCompile(source.data(), source.size(), "ground", nullptr, nullptr, name, profile, 0U, 0U, &code, &errors);
    EXPECT_TRUE(SUCCEEDED(result)) << name << ": "
                                   << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
  }
}

/**
 * Added in our engine implementation: the shaders of the waves on shield domes compile (ren_ShieldRipples).
 */
TEST(
  ShieldRippleShaders,
  EveryEntryCompiles
)
{
  const std::string_view source = moho::kShieldRipplesShaderSource;
  for (const auto& [name, profile] : {std::pair{"RippleVS", "vs_5_0"}, std::pair{"RipplePS", "ps_5_0"}}) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT result =
      D3DCompile(source.data(), source.size(), "shield", nullptr, nullptr, name, profile, 0U, 0U, &code, &errors);
    EXPECT_TRUE(SUCCEEDED(result)) << name << ": "
                                   << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
  }
}

/**
 * Added in our engine implementation: every entry point of ren_Grass's shaders compiles (the engine builds them with
 * DXC for Direct3D 12 and Vulkan; this compiler catches the same mistakes in the shared HLSL).
 */
TEST(
  GrassCoverShader,
  EveryEntryCompiles
)
{
  struct Entry
  {
    const char* name;
    const char* profile;
  };
  const Entry entries[] = {
    {"GrassClearCS", "cs_5_0"},
    {"GrassCullCS", "cs_5_0"},
    {"GrassDecalMaskCS", "cs_5_0"},
    {"GrassVS", "vs_5_0"},
    {"GrassPS", "ps_5_0"},
    {"GrassCarpetGroundCS", "cs_5_0"},
    {"GrassCarpetCS", "cs_5_0"},
    {"GrassCarpetTilesCS", "cs_5_0"},
    {"GrassCarpetVS", "vs_5_0"},
    {"GrassCarpetTilesVS", "vs_5_0"},
    {"GrassCarpetPS", "ps_5_0"},
    {"StoneVS", "vs_5_0"},
    {"StoneNearVS", "vs_5_0"},
    {"StonePS", "ps_5_0"},
    {"StoneShadowVS", "vs_5_0"},
    {"StoneShadowNearVS", "vs_5_0"},
    {"StoneShadowPS", "ps_5_0"},
    {"PlantLeavesVS", "vs_5_0"},
    {"PlantStalksVS", "vs_5_0"},
    {"PlantPS", "ps_5_0"},
    {"PlantLeavesShadowVS", "vs_5_0"},
    {"PlantStalksShadowVS", "vs_5_0"},
    {"PlantShadowPS", "ps_5_0"},
  };
  // the stones' and plants' shaders follow the grass's in one source, as GrassCover builds them
  const std::string source =
    std::string(moho::kGrassCoverShaderSource) + moho::kGroundStonesShaderSource + moho::kGroundPlantsShaderSource;
  for (const Entry& entry : entries) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    const HRESULT result = D3DCompile(
      source.c_str(), source.size(), "grass", nullptr, nullptr, entry.name, entry.profile, 0U, 0U, &code, &errors
    );
    EXPECT_TRUE(SUCCEEDED(result)) << entry.name << ": "
                                   << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
  }
}

/**
 * A crater lies in the middle of the scorch the game laid, which is stored by a corner of its turned square.
 */
TEST(
  HitMarks,
  LieInTheMiddleOfTheScorch
)
{
  const std::array<float, 2> plain = moho::DecalMiddle(10.0f, 20.0f, 4.0f, 6.0f, 0.0f);
  EXPECT_FLOAT_EQ(plain[0], 12.0f);
  EXPECT_FLOAT_EQ(plain[1], 23.0f);
  // a quarter turn carries the square's first side along z and its second against x
  const std::array<float, 2> turned = moho::DecalMiddle(10.0f, 20.0f, 4.0f, 6.0f, 1.57079633f);
  EXPECT_NEAR(turned[0], 7.0f, 1.0e-4f);
  EXPECT_NEAR(turned[1], 22.0f, 1.0e-4f);
  // a nuke's scorch, sixty across: its corner is some forty-two from where the missile fell
  const std::array<float, 2> wide = moho::DecalMiddle(0.0f, 0.0f, 60.0f, 60.0f, 0.7f);
  EXPECT_NEAR(std::hypot(wide[0], wide[1]), 42.4264f, 1.0e-3f);
}

/**
 * Falling snow covers a mark on the ground as it covers the ground, so such a mark isn't thinned; a hit on lying snow
 * shows at once and is buried by the snow that falls after it.
 */
TEST(
  HitMarks,
  SnowCoversThemAsItFalls
)
{
  EXPECT_FALSE(moho::HitMarkOnSnow(0.0f));
  EXPECT_FALSE(moho::HitMarkOnSnow(0.2f)); // too little to lie anywhere
  EXPECT_TRUE(moho::HitMarkOnSnow(1.0f));
  EXPECT_FLOAT_EQ(moho::HitMarkThroughSnow(1.0f, 0.0f, 5000.0f), 1.0f);
  EXPECT_FLOAT_EQ(moho::HitMarkThroughSnow(1.0f, 1.0f, 0.0f), 1.0f);
  EXPECT_NEAR(moho::HitMarkThroughSnow(1.0f, 1.0f, 900.0f), 0.15f, 1.0e-6f);
  EXPECT_FLOAT_EQ(moho::HitMarkThroughSnow(0.4f, 0.4f, 0.0f), 1.0f);
  EXPECT_LT(moho::HitMarkThroughSnow(0.7f, 0.4f, 0.0f), 0.5f);
  EXPECT_FLOAT_EQ(moho::HitMarkThroughSnow(0.95f, 0.4f, 0.0f), 0.0f);
}

/**
 * A shell digs as wide as it burns; a nuke's scorch, sixty across, leaves a crater no wider than a large bomb's and
 * burnt ground with no crater that keeps inside the scorch the game would have laid.
 */
TEST(
  HitMarks,
  LargeBlastsDigSmallAndBurnWide
)
{
  const moho::HitMarkSize shell = moho::HitMarkSizeOf(3.0f, false);
  EXPECT_FLOAT_EQ(shell.crater, 0.75f);
  EXPECT_FLOAT_EQ(shell.burnt, 0.0f);
  const moho::HitMarkSize nuke = moho::HitMarkSizeOf(60.0f, false);
  EXPECT_FLOAT_EQ(nuke.crater, 4.5f);
  EXPECT_GT(nuke.burnt, 15.0f);
  EXPECT_LE(nuke.burnt * 1.6f, 30.0f + 1.0e-3f); // the soot's reach against half the scorch
  const moho::HitMarkSize commander = moho::HitMarkSizeOf(20.0f, true);
  EXPECT_NEAR(commander.crater, 2.78f, 1.0e-3f);
  EXPECT_FLOAT_EQ(commander.burnt, 6.25f);
  // the shader tells burnt ground with no crater by its depth, and draws it with soot alone
  const std::string marks = moho::kHitMarksShaderSource;
  EXPECT_NE(marks.find("if (pit <= 0.0) {"), std::string::npos);
}

namespace
{
  /**
   * The marks' own shaders over ground of one colour, level unless `uneven`, seen from straight above, with the blend
   * the engine draws them with. The ground's colour and the depth are what MarkDepthCS would have copied.
   */
  struct MarkedGround
  {
    static constexpr int kPixels = 160;
    static constexpr float kAcross = 40.0f; // world units
    using Colour = std::array<float, 3>;

    struct Mark
    {
      float at[2];
      float radius;
      float pit;
      float burn;
      float strength;
      float seed;
      float list;
      float low;
      float high;
      float listed;
      float onBurnt;
    };

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> pixelShader;
    moho::HitMarkShaders shaders = moho::HitMarkShaders::Plain;
    int left = 0;        // where in the target the view begins, as the second half of a split screen does
    bool uneven = false; // hills of a world unit
    bool onSnow = false; // the marks lie on snow, with a unit two world units tall standing there (InUnit)
    float packed = 0.0f; // which pixel of a block of 2x2 its colour is of (snowblocks::Packed)

    /**
     * The pixels of the view that show the unit; its sides cut through blocks of 2x2.
     */
    static constexpr bool InUnit(
      const int x,
      const int y
    )
    {
      return x >= 61 && x < 84 && y >= 50 && y < 93;
    }

    /**
     * `blocks`: each pixel gets what a colour for its block of 2x2 gives it, as a card that shades so does.
     */
    bool Init(
      const moho::HitMarkShaders built = moho::HitMarkShaders::Plain,
      const bool blocks = false
    )
    {
      shaders = built;
      if (
        FAILED(D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, nullptr, &context
        ))
      ) {
        return false;
      }
      std::string source = moho::HitMarksSource(shaders);
      if (blocks) {
        source += R"hlsl(
float4 BlocksPS(MarkVertex input) : SV_Target
{
    const uint2 place = uint2(input.position.xy) & 1u;
    input.position.xy = float2(uint2(input.position.xy) - place) + 1.0; // the middle of the block
    uint covers;
    const float4 colour = MarkPS(input, covers);
    if ((covers & CoverOfBlock(place)) == 0u) {
        discard;
    }
    return colour;
}
)hlsl";
      }
      const char* const pixelEntry = blocks ? "BlocksPS" : "MarkPS";
      ComPtr<ID3DBlob> vertex;
      ComPtr<ID3DBlob> pixel;
      return SUCCEEDED(D3DCompile(
               source.data(), source.size(), "marks", nullptr, nullptr, "MarkVS", "vs_5_0", 0U, 0U, &vertex, nullptr
             )) &&
        SUCCEEDED(D3DCompile(
          source.data(), source.size(), "marks", nullptr, nullptr, pixelEntry, "ps_5_0", 0U, 0U, &pixel, nullptr
        )) &&
        SUCCEEDED(
               device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vertexShader)
        ) &&
        SUCCEEDED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &pixelShader));
    }

    /**
     * A large blast's burnt ground, as HitMarks::Add makes it, at the middle of the view plus `x`, `z`.
     */
    static Mark Wide(
      const float x,
      const float z,
      const float seed
    )
    {
      return {{x, z}, 6.25f, 0.0f, 1.0f, 1.0f, seed, 0.0f, -2.0f, 2.0f, 0.0f, 0.0f};
    }

    template <class Value>
    ComPtr<ID3D11ShaderResourceView> Upload(
      const std::vector<Value>& values
    )
    {
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = static_cast<UINT>(values.size() * sizeof(Value));
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      desc.StructureByteStride = sizeof(Value);
      const D3D11_SUBRESOURCE_DATA data{values.data(), 0U, 0U};
      ComPtr<ID3D11Buffer> buffer;
      ComPtr<ID3D11ShaderResourceView> view;
      device->CreateBuffer(&desc, &data, &buffer);
      device->CreateShaderResourceView(buffer.Get(), nullptr, &view);
      return view;
    }

    /**
     * The ground after `marks` are drawn on it: `ground` left of the middle, `right` right of it. The marks that meet
     * are listed by the engine's own search, twelve at most each.
     */
    std::vector<Colour> Draw(
      std::vector<Mark> marks,
      const Colour& ground,
      const Colour& right
    )
    {
      const std::size_t drawn = marks.size();
      std::vector<moho::HitMarkDisc> discs;
      std::vector<std::int32_t> placeOf;
      for (const Mark& mark : marks) {
        discs.push_back({mark.at[0], mark.at[1], mark.radius, mark.radius * moho::kHitMarkReach, mark.pit <= 0.0f});
        placeOf.push_back(static_cast<std::int32_t>(placeOf.size()));
      }
      std::vector<std::uint32_t> starts;
      std::vector<std::uint32_t> listed;
      moho::HitMarkOverlaps(discs, 32U, starts, listed);
      for (std::size_t i = 0U; i < drawn; ++i) {
        std::array<float, 12> entry{};
        const std::size_t kept = moho::HitMarkNeighboursInView(
          listed.data() + starts[i], listed.data() + starts[i + 1U], placeOf, entry.size(), entry.data()
        );
        if (kept > 0U) {
          marks[i].list = static_cast<float>(marks.size());
          marks[i].listed = static_cast<float>(kept);
          marks.push_back(std::bit_cast<Mark>(entry));
        }
      }

      constexpr float kHigh = 100.0f; // the eye over the ground; the depth runs from it to as far under the ground
      constexpr auto kSide = static_cast<float>(kPixels);
      const float constants[] = {
        // world to clip, rows
        2.0f / kAcross,
        0.0f,
        0.0f,
        0.0f, //
        0.0f,
        0.0f,
        -0.5f / kHigh,
        0.0f, //
        0.0f,
        -2.0f / kAcross,
        0.0f,
        0.0f, //
        0.0f,
        0.0f,
        0.5f,
        1.0f, //
        // clip to world less the eye, rows
        0.5f * kAcross,
        0.0f,
        0.0f,
        0.0f, //
        0.0f,
        0.0f,
        -0.5f * kAcross,
        0.0f, //
        0.0f,
        -2.0f * kHigh,
        0.0f,
        0.0f, //
        0.0f,
        0.0f,
        0.0f,
        1.0f, //
        static_cast<float>(left),
        0.0f,
        kSide,
        kSide, // the view
        0.0f,
        kHigh,
        0.0f,
        kHigh * kSide / kAcross, // the eye
        1.0f,
        1.0f,
        1.0f,
        packed, // no heightfield: only marks on snow read it, and find all of it at 0
        0.5f,
        0.7f,
        0.5f,
        0.0f, // the sun
        onSnow ? 1.0f : 0.0f,
        0.0f,
        0.5f,
        1.0f, // on the ground or on snow, the depth of a bowl, the ground's colour
      };
      D3D11_BUFFER_DESC constantDesc{};
      constantDesc.ByteWidth = sizeof(constants);
      constantDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      const D3D11_SUBRESOURCE_DATA constantData{constants, 0U, 0U};
      ComPtr<ID3D11Buffer> constantBuffer;
      device->CreateBuffer(&constantDesc, &constantData, &constantBuffer);

      const int across = left + kPixels; // of the targets
      const bool depthInDraw =
        shaders == moho::HitMarkShaders::DepthInTheDraw || shaders == moho::HitMarkShaders::InBlocks;
      std::vector<float> shown(static_cast<std::size_t>(across * kPixels), 1.0f);
      std::vector<std::uint32_t> depth;
      for (int i = 0; i < kPixels * kPixels; ++i) {
        const auto x = static_cast<float>(i % kPixels);
        const auto y = static_cast<float>(i / kPixels);
        const float ground = uneven ? 0.5f + 0.005f * std::sin(0.11f * x) * std::cos(0.07f * y) : 0.5f;
        const float here = onSnow && InUnit(i % kPixels, i / kPixels) ? 0.49f : ground;
        shown[static_cast<std::size_t>(i / kPixels * across + left + i % kPixels)] = here;
        if (!depthInDraw) {
          depth.push_back(std::bit_cast<std::uint32_t>(here));
        }
      }
      const auto packed = [](const Colour& colour) {
        std::uint32_t bits = 0U;
        for (int channel = 0; channel < 3; ++channel) {
          bits |= static_cast<std::uint32_t>(std::sqrt(colour[channel] / 4.0f) * 1023.0f + 0.5f) << (10 * channel);
        }
        return bits;
      };
      for (int block = 0; block < (kPixels / 8) * (kPixels / 8); ++block) {
        depth.push_back(packed(block % (kPixels / 8) < kPixels / 16 ? ground : right));
      }
      const ComPtr<ID3D11ShaderResourceView> depthView = Upload(depth);
      const ComPtr<ID3D11ShaderResourceView> markView = Upload(marks);

      std::vector<std::array<float, 4>> pixels;
      for (int i = 0; i < across * kPixels; ++i) {
        const Colour& under = i % across - left < kPixels / 2 ? ground : right;
        pixels.push_back({under[0], under[1], under[2], 1.0f});
      }
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = static_cast<UINT>(across);
      desc.Height = kPixels;
      desc.MipLevels = 1U;
      desc.ArraySize = 1U;
      desc.SampleDesc.Count = 1U;
      desc.Format = DXGI_FORMAT_R32_FLOAT;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      const D3D11_SUBRESOURCE_DATA shownData{shown.data(), static_cast<UINT>(across * sizeof(float)), 0U};
      ComPtr<ID3D11Texture2D> shownDepth;
      ComPtr<ID3D11ShaderResourceView> shownDepthView;
      device->CreateTexture2D(&desc, &shownData, &shownDepth);
      device->CreateShaderResourceView(shownDepth.Get(), nullptr, &shownDepthView);
      desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
      desc.SampleDesc.Count = 1U;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      const D3D11_SUBRESOURCE_DATA pixelData{pixels.data(), static_cast<UINT>(across * sizeof(pixels[0])), 0U};
      ComPtr<ID3D11Texture2D> texture;
      ComPtr<ID3D11RenderTargetView> target;
      device->CreateTexture2D(&desc, &pixelData, &texture);
      device->CreateRenderTargetView(texture.Get(), nullptr, &target);

      D3D11_BLEND_DESC blendDesc{};
      D3D11_RENDER_TARGET_BLEND_DESC& blend = blendDesc.RenderTarget[0];
      blend.BlendEnable = TRUE;
      blend.SrcBlend = D3D11_BLEND_DEST_COLOR; // GpuBlend::MultiplyDouble
      blend.DestBlend = D3D11_BLEND_SRC_COLOR;
      blend.BlendOp = D3D11_BLEND_OP_ADD;
      blend.SrcBlendAlpha = D3D11_BLEND_ZERO;
      blend.DestBlendAlpha = D3D11_BLEND_ONE;
      blend.BlendOpAlpha = D3D11_BLEND_OP_ADD;
      blend.RenderTargetWriteMask = 0x07U;
      ComPtr<ID3D11BlendState> blendState;
      device->CreateBlendState(&blendDesc, &blendState);
      D3D11_RASTERIZER_DESC rasterDesc{};
      rasterDesc.FillMode = D3D11_FILL_SOLID;
      rasterDesc.CullMode = D3D11_CULL_NONE;
      ComPtr<ID3D11RasterizerState> raster;
      device->CreateRasterizerState(&rasterDesc, &raster);

      const D3D11_VIEWPORT viewport{static_cast<float>(left), 0.0f, kSide, kSide, 0.0f, 1.0f};
      ID3D11RenderTargetView* const targets[] = {target.Get()};
      ID3D11Buffer* const constantBuffers[] = {constantBuffer.Get()};
      ID3D11ShaderResourceView* const views[] = {depthView.Get(), nullptr, markView.Get()};
      context->OMSetRenderTargets(1U, targets, nullptr);
      context->OMSetBlendState(blendState.Get(), nullptr, 0xFFFFFFFFU);
      context->RSSetState(raster.Get());
      context->RSSetViewports(1U, &viewport);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(vertexShader.Get(), nullptr, 0U);
      context->PSSetShader(pixelShader.Get(), nullptr, 0U);
      context->VSSetConstantBuffers(0U, 1U, constantBuffers);
      context->PSSetConstantBuffers(0U, 1U, constantBuffers);
      context->VSSetShaderResources(0U, 3U, views);
      context->PSSetShaderResources(0U, 3U, views);
      ID3D11ShaderResourceView* const boundDepth = depthInDraw ? shownDepthView.Get() : nullptr;
      context->PSSetShaderResources(6U, 1U, &boundDepth);
      context->DrawInstanced(36U, static_cast<UINT>(drawn), 0U, 0U);

      desc.Usage = D3D11_USAGE_STAGING;
      desc.BindFlags = 0U;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> staging;
      device->CreateTexture2D(&desc, nullptr, &staging);
      context->CopyResource(staging.Get(), texture.Get());
      std::vector<Colour> result;
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (SUCCEEDED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        for (int y = 0; y < kPixels; ++y) {
          const auto* const row =
            reinterpret_cast<const float*>(static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch);
          for (int x = left; x < across; ++x) {
            result.push_back({row[4 * x], row[4 * x + 1], row[4 * x + 2]});
          }
        }
        context->Unmap(staging.Get(), 0U);
      }
      return result;
    }
  };

  constexpr MarkedGround::Colour kGrassGround = {0.10f, 0.16f, 0.02f}; // little blue, as on Open Palms
} // namespace

// Added in our engine implementation: large blasts on one spot share one coat of soot. Three on the same place leave
// the ground as one does, not three times as dark.
TEST(
  HitMarkShaders,
  BlastsOnOneSpotShareTheirSoot
)
{
  MarkedGround ground;
  ASSERT_TRUE(ground.Init());
  const MarkedGround::Mark blast = MarkedGround::Wide(0.0f, 0.0f, 0.37f);
  const std::vector<MarkedGround::Colour> once = ground.Draw({blast}, kGrassGround, kGrassGround);
  const std::vector<MarkedGround::Colour> thrice = ground.Draw({blast, blast, blast}, kGrassGround, kGrassGround);
  ASSERT_EQ(once.size(), static_cast<std::size_t>(MarkedGround::kPixels * MarkedGround::kPixels));
  ASSERT_EQ(thrice.size(), once.size());
  std::size_t burnt = 0U;
  float furthest = 0.0f;
  for (std::size_t i = 0U; i < once.size(); ++i) {
    burnt += once[i][1] < 0.7f * kGrassGround[1] ? 1U : 0U;
    for (int channel = 0; channel < 3; ++channel) {
      furthest = std::max(furthest, std::abs(thrice[i][channel] - once[i][channel]) / kGrassGround[channel]);
    }
  }
  EXPECT_GT(burnt, 1000U) << "the blast burns the ground";
  EXPECT_LT(furthest, 0.02f) << "of the ground's own colour";
}

/**
 * Added in our engine implementation: soot only takes light away. Where large blasts overlap on grass, which has
 * little blue, no channel gets brighter than the ground was, and the grass doesn't turn blue: three blasts, and
 * sixteen, where some have more neighbours than the twelve a mark can list.
 */
TEST(
  HitMarkShaders,
  OverlappingBlastsLeaveGrassNoBluer
)
{
  MarkedGround ground;
  ASSERT_TRUE(ground.Init());
  const std::vector<MarkedGround::Mark> few = {
    MarkedGround::Wide(-3.0f, 2.0f, 0.11f),
    MarkedGround::Wide(3.0f, 2.0f, 0.52f),
    MarkedGround::Wide(0.0f, -3.5f, 0.83f)
  };
  std::vector<MarkedGround::Mark> many;
  for (int i = 0; i < 16; ++i) {
    many.push_back(
      MarkedGround::Wide(
        3.5f * (static_cast<float>(i % 4) - 1.5f),
        3.5f * (static_cast<float>(i / 4) - 1.5f),
        static_cast<float>(i) / 16.0f
      )
    );
  }
  for (const std::vector<MarkedGround::Mark>& marks : {few, many}) {
    const std::vector<MarkedGround::Colour> marked = ground.Draw(marks, kGrassGround, kGrassGround);
    ASSERT_FALSE(marked.empty());
    float brightest = 0.0f;
    std::size_t bluer = 0U;
    for (const MarkedGround::Colour& pixel : marked) {
      for (int channel = 0; channel < 3; ++channel) {
        brightest = std::max(brightest, pixel[channel] / kGrassGround[channel]);
      }
      bluer += pixel[2] > pixel[1] ? 1U : 0U;
    }
    EXPECT_LT(brightest, 1.05f) << "of the ground's own colour, " << marks.size() << " blasts";
    EXPECT_EQ(bluer, 0U) << "pixels with more blue than green, " << marks.size() << " blasts";
  }
}

namespace
{
  /**
   * Craters of all ages dug into one another, one in five hardly there any more, and wide burnt ground under some.
   */
  std::vector<MarkedGround::Mark> ShelledField()
  {
    std::mt19937 random(20261230U);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<MarkedGround::Mark> field = {
      MarkedGround::Wide(-9.0f, 6.0f, 0.11f), MarkedGround::Wide(-4.0f, 9.0f, 0.52f)
    };
    for (int i = 0; i < 60; ++i) {
      MarkedGround::Mark crater{};
      crater.at[0] = 34.0f * (unit(random) - 0.5f);
      crater.at[1] = 34.0f * (unit(random) - 0.5f);
      crater.radius = 0.5f + 2.5f * unit(random);
      crater.pit = i % 7 == 0 ? 0.2f : 1.0f;
      crater.burn = 0.2f + 0.6f * unit(random);
      crater.strength = i % 5 == 0 ? 0.2f + 0.3f * unit(random) : 1.0f;
      crater.seed = unit(random);
      crater.low = -3.0f;
      crater.high = 3.0f;
      crater.onBurnt = i % 6 == 0 ? unit(random) : 0.0f;
      field.push_back(crater);
    }
    return field;
  }

  /**
   * Runs one compute program of the marks on `run`'s device; what it wrote into its buffer of `values`.
   */
  std::vector<std::uint32_t> Compute(
    MarkedGround& run,
    const std::string& source,
    const char* const entry,
    const std::vector<float>& constants,
    const std::vector<std::pair<UINT, ID3D11ShaderResourceView*>>& reads,
    const UINT values,
    const UINT groupsX,
    const UINT groupsY
  )
  {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    if (
      FAILED(
        D3DCompile(source.data(), source.size(), "marks", nullptr, nullptr, entry, "cs_5_0", 0U, 0U, &code, &errors)
      )
    ) {
      ADD_FAILURE() << entry << ": " << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
      return {};
    }
    ComPtr<ID3D11ComputeShader> shader;
    run.device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(constants.size() * sizeof(float));
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA data{constants.data(), 0U, 0U};
    ComPtr<ID3D11Buffer> constantBuffer;
    run.device->CreateBuffer(&desc, &data, &constantBuffer);
    desc.ByteWidth = values * 4U;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = 4U;
    ComPtr<ID3D11Buffer> written;
    ComPtr<ID3D11UnorderedAccessView> view;
    run.device->CreateBuffer(&desc, nullptr, &written);
    run.device->CreateUnorderedAccessView(written.Get(), nullptr, &view);
    ID3D11Buffer* const constantBuffers[] = {constantBuffer.Get()};
    ID3D11UnorderedAccessView* const views[] = {view.Get()};
    run.context->CSSetShader(shader.Get(), nullptr, 0U);
    run.context->CSSetConstantBuffers(0U, 1U, constantBuffers);
    run.context->CSSetUnorderedAccessViews(0U, 1U, views, nullptr);
    for (const auto& [slot, read] : reads) {
      run.context->CSSetShaderResources(slot, 1U, &read);
    }
    run.context->Dispatch(groupsX, groupsY, 1U);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0U;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging;
    run.device->CreateBuffer(&desc, nullptr, &staging);
    run.context->CopyResource(staging.Get(), written.Get());
    std::vector<std::uint32_t> result;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(run.context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
      const auto* const first = static_cast<const std::uint32_t*>(mapped.pData);
      result.assign(first, first + values);
      run.context->Unmap(staging.Get(), 0U);
    }
    return result;
  }
} // namespace

// Added in our engine implementation (ren_HitMarksLean): a shelled field looks the same to the last bit whether another
// crater's pixels are given up first or not, and whether the depth comes from a copy or from the depth target itself,
// also where the view begins inside the target.
TEST(
  HitMarkShaders,
  LessWorkDrawsTheSamePicture
)
{
  const std::vector<MarkedGround::Mark> field = ShelledField();
  constexpr MarkedGround::Colour kSand = {0.5f, 0.41f, 0.26f};
  for (const int left : {0, 37}) {
    SCOPED_TRACE(left);
    std::vector<MarkedGround::Colour> plain;
    for (const auto shaders :
         {moho::HitMarkShaders::Plain,
          moho::HitMarkShaders::OwnerFirst,
          moho::HitMarkShaders::DepthInTheDraw,
          moho::HitMarkShaders::InBlocks}) { // no block here: each colour is for one pixel
      MarkedGround ground;
      ASSERT_TRUE(ground.Init(shaders));
      ground.left = left;
      ground.uneven = true;
      const std::vector<MarkedGround::Colour> drawn = ground.Draw(field, kGrassGround, kSand);
      ASSERT_EQ(drawn.size(), static_cast<std::size_t>(MarkedGround::kPixels * MarkedGround::kPixels));
      if (plain.empty()) {
        plain = drawn;
        std::size_t marked = 0U;
        for (std::size_t i = 0U; i < drawn.size(); ++i) {
          const bool onGrass = i % MarkedGround::kPixels < MarkedGround::kPixels / 2;
          marked += drawn[i] != (onGrass ? kGrassGround : kSand) ? 1U : 0U;
        }
        EXPECT_GT(marked, drawn.size() / 2U) << "the field covers most of the view";
        continue;
      }
      std::size_t other = 0U;
      for (std::size_t i = 0U; i < drawn.size(); ++i) {
        other += drawn[i] != plain[i] ? 1U : 0U;
      }
      EXPECT_EQ(other, 0U) << "pixels, shaders " << static_cast<int>(shaders);
    }
  }
}

/**
 * Added in our engine implementation (ren_HitMarksRate): a colour for a block of 2x2 pixels is the one the pixel in
 * turn gets when every pixel is worked out. A unit's pixels get none, and the ground beside it in the same block still
 * gets its mark: that of one of the block's pixels of ground.
 */
TEST(
  HitMarkShaders,
  ABlockTakesThePixelInTurnAndLeavesUnitsOut
)
{
  constexpr int kPixels = MarkedGround::kPixels;
  const std::vector<MarkedGround::Mark> field = ShelledField();
  constexpr MarkedGround::Colour kSnow = {0.80f, 0.82f, 0.86f};
  const auto alike = [](const MarkedGround::Colour& a, const MarkedGround::Colour& b) {
    return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 1.0e-4f;
  };
  for (const bool onSnow : {false, true}) {
    for (const int left : {0, 37}) { // blocks begin at even pixels of the target, not of the view
      MarkedGround every;
      ASSERT_TRUE(every.Init(moho::HitMarkShaders::DepthInTheDraw));
      every.left = left;
      every.onSnow = onSnow;
      const std::vector<MarkedGround::Colour> single = every.Draw(field, kSnow, kSnow);
      ASSERT_EQ(single.size(), static_cast<std::size_t>(kPixels * kPixels));
      MarkedGround coarse;
      ASSERT_TRUE(coarse.Init(moho::HitMarkShaders::InBlocks, true));
      coarse.left = left;
      coarse.onSnow = onSnow;
      std::size_t besideUnit = 0U;
      for (std::uint32_t frame = 0U; frame < 4U; ++frame) {
        SCOPED_TRACE(std::to_string(onSnow) + " " + std::to_string(left) + " " + std::to_string(frame));
        const moho::snowblocks::Place place = moho::snowblocks::PlaceOf(frame);
        coarse.packed = moho::snowblocks::Packed(place);
        const std::vector<MarkedGround::Colour> blocks = coarse.Draw(field, kSnow, kSnow);
        ASSERT_EQ(blocks.size(), single.size());
        std::size_t wrong = 0U;
        std::size_t outside = 0U;
        std::size_t marked = 0U;
        for (int y = 0; y < kPixels; ++y) {
          for (int x = 0; x < kPixels; ++x) {
            const MarkedGround::Colour& got = blocks[static_cast<std::size_t>(y * kPixels + x)];
            if (onSnow && MarkedGround::InUnit(x, y)) {
              wrong += got != kSnow ? 1U : 0U;
              continue;
            }
            marked += got != kSnow ? 1U : 0U;
            const int blockX = (left + x) / 2 * 2 - left;
            const int blockY = y / 2 * 2;
            const auto at = [&](const int acrossBlock, const int downBlock) {
              return std::pair{
                std::clamp(blockX + acrossBlock, 0, kPixels - 1), std::clamp(blockY + downBlock, 0, kPixels - 1)
              };
            };
            const auto [turnX, turnY] = at(static_cast<int>(place.x), static_cast<int>(place.y));
            if (!onSnow || !MarkedGround::InUnit(turnX, turnY)) {
              if (!alike(got, single[static_cast<std::size_t>(turnY * kPixels + turnX)])) {
                // The anti-aliasing takes the pixel in turn alone. The others may lie past the box a mark is drawn by.
                (x == turnX && y == turnY ? wrong : outside) += 1U;
              }
              continue;
            }
            ++besideUnit;
            bool one = false;
            for (int each = 0; each < 4; ++each) {
              const auto [otherX, otherY] = at(each % 2, each / 2);
              one = one ||
                (!MarkedGround::InUnit(otherX, otherY) &&
                 alike(got, single[static_cast<std::size_t>(otherY * kPixels + otherX)]));
            }
            wrong += one ? 0U : 1U;
          }
        }
        EXPECT_EQ(wrong, 0U) << "pixels";
        EXPECT_LT(outside, blocks.size() / 100U) << "a line of pixels at the edges of the marks";
        EXPECT_GT(marked, blocks.size() / 2U) << "the field covers most of the view";
      }
      EXPECT_EQ(besideUnit > 0U, onSnow) << "a unit's edge cuts a block in one of the four frames";
    }
  }
}

/**
 * Added in our engine implementation (ren_HitMarksRate): the marks follow the snow they lie on, or the ground under it,
 * and only in a frame whose anti-aliasing knows of the blocks.
 */
TEST(
  HitMarks,
  ShadedAsCoarselyAsWhatTheyLieOn
)
{
  using enum moho::HitMarkShading;
  EXPECT_EQ(moho::HitMarkShadingOf(1, true, true, true), InBlocks);
  EXPECT_EQ(moho::HitMarkShadingOf(1, true, true, false), EveryPixel); // the snow shaded every pixel
  EXPECT_EQ(moho::HitMarkShadingOf(1, false, true, true), AsTheGround);
  EXPECT_EQ(moho::HitMarkShadingOf(1, false, true, false), AsTheGround);
  EXPECT_EQ(moho::HitMarkShadingOf(1, false, false, false), EveryPixel);
  EXPECT_EQ(moho::HitMarkShadingOf(0, true, true, true), EveryPixel);
  EXPECT_EQ(moho::HitMarkShadingOf(0, false, true, true), EveryPixel);
}

/**
 * Added in our engine implementation (ren_HitMarksLean): the pass with a thread per block keeps the same colours of the
 * ground as the one that copies the depth too, bit for bit, in views whose last blocks are cut and that begin anywhere.
 */
TEST(
  HitMarkShaders,
  AThreadPerBlockKeepsTheSameGround
)
{
  MarkedGround run;
  ASSERT_TRUE(run.Init());
  constexpr UINT kAcross = 96U;
  constexpr UINT kDown = 64U;
  std::mt19937 random(7U);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  std::vector<std::array<float, 4>> colours(kAcross * kDown);
  for (std::array<float, 4>& colour : colours) {
    const float bright = unit(random) < 0.1f ? 9.0f : 1.0f; // some past what a block keeps
    colour = {bright * unit(random), bright * unit(random), bright * unit(random), 1.0f};
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = kAcross;
  desc.Height = kDown;
  desc.MipLevels = 1U;
  desc.ArraySize = 1U;
  desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
  desc.SampleDesc.Count = 1U;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  const D3D11_SUBRESOURCE_DATA data{colours.data(), kAcross * sizeof(colours[0]), 0U};
  ComPtr<ID3D11Texture2D> texture;
  ComPtr<ID3D11ShaderResourceView> frame;
  run.device->CreateTexture2D(&desc, &data, &texture);
  run.device->CreateShaderResourceView(texture.Get(), nullptr, &frame);
  for (const std::array<UINT, 4>& view :
       {std::array<UINT, 4>{0U, 0U, 64U, 48U},
        std::array<UINT, 4>{5U, 3U, 61U, 43U},
        std::array<UINT, 4>{47U, 0U, 49U, 64U}}) {
    SCOPED_TRACE(view[2]);
    std::vector<float> constants(52U, 0.0f); // HitMarksConstants
    for (std::size_t i = 0U; i < 4U; ++i) {
      constants[32U + i] = static_cast<float>(view[i]);
    }
    constants[51] = 1.0f;
    const UINT pixels = view[2] * view[3];
    const UINT blocksAcross = (view[2] + 7U) / 8U;
    const UINT blocksDown = (view[3] + 7U) / 8U;
    const UINT blocks = blocksAcross * blocksDown;
    const auto plain = moho::HitMarkShaders::Plain;
    const std::vector<std::uint32_t> perPixel = Compute(
      run,
      moho::HitMarksSource(plain),
      moho::HitMarksFillEntry(plain),
      constants,
      {{4U, frame.Get()}},
      pixels + blocks,
      blocksAcross,
      blocksDown
    );
    const auto direct = moho::HitMarkShaders::DepthInTheDraw;
    const std::vector<std::uint32_t> perBlock = Compute(
      run,
      moho::HitMarksSource(direct),
      moho::HitMarksFillEntry(direct),
      constants,
      {{4U, frame.Get()}},
      blocks,
      (blocksAcross + 7U) / 8U,
      (blocksDown + 7U) / 8U
    );
    ASSERT_EQ(perPixel.size(), static_cast<std::size_t>(pixels + blocks));
    ASSERT_EQ(perBlock.size(), static_cast<std::size_t>(blocks));
    for (UINT block = 0U; block < blocks; ++block) {
      EXPECT_NE(perBlock[block], 0U) << "block " << block;
      EXPECT_EQ(perBlock[block], perPixel[pixels + block]) << "block " << block;
    }
  }
}

/**
 * Added in our engine implementation (ren_HitMarksLean): a pixel given up from the distances alone is one the whole
 * formula gives up too, for the rims' own noise and for the most any two rims could differ.
 */
TEST(
  HitMarkShaders,
  APixelGivenUpFirstWouldNotBeDrawn
)
{
  MarkedGround run;
  ASSERT_TRUE(run.Init());
  // MarkPS's part of a neighbour, as in its loop: 1 surely the other's, 2 skipped there, then this mark's share
  const std::string source = moho::HitMarksSource(moho::HitMarkShaders::OwnerFirst) + R"hlsl(
StructuredBuffer<float4> Cases : register(t7);
float Share(float mine, float theirs, float2 fading, float2 away)
{
    const float deep = DeepIn(away.x, mine, fading.x);
    if (DeepIn(away.y, 0.8, fading.y) > deep + JOIN) {
        return 2.0;
    }
    return smoothstep(-SEAM, SEAM, DeepIn(away.y, theirs, fading.y) - deep);
}
[numthreads(64, 1, 1)]
void CasesCS(uint3 id : SV_DispatchThreadID)
{
    const float4 a = Cases[id.x * 3];     // how far off both marks are, how much of them shows
    const float4 b = Cases[id.x * 3 + 1]; // radii, seeds
    const float4 c = Cases[id.x * 3 + 2]; // the turns of the ways from them, pixels a world unit
    const float mine = Wobble(float2(cos(c.x), sin(c.x)), b.x, b.z, c.z);
    const float theirs = Wobble(float2(cos(c.y), sin(c.y)), b.y, b.w, c.z);
    DepthOut[id.x * 5] = SurelyTheirs(DeepIn(a.x, RIM_LEAST, a.z), a.y, a.w) ? 1 : 0;
    DepthOut[id.x * 5 + 1] = asuint(Share(mine, theirs, a.zw, a.xy));
    DepthOut[id.x * 5 + 2] = asuint(Share(0.81, 1.19, a.zw, a.xy));
    DepthOut[id.x * 5 + 3] = asuint(mine);
    DepthOut[id.x * 5 + 4] = asuint(theirs);
}
)hlsl";
  constexpr UINT kCases = 32768U;
  std::mt19937 random(41U);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  std::vector<std::array<float, 4>> cases;
  for (UINT i = 0U; i < kCases; ++i) {
    const auto shows = [&] {
      return unit(random) < 0.5f ? 1.0f : unit(random);
    };
    cases.push_back({2.0f * unit(random), 2.4f * unit(random), shows(), shows()});
    cases.push_back({0.12f + 8.0f * unit(random), 0.12f + 8.0f * unit(random), unit(random), unit(random)});
    cases.push_back({6.2832f * unit(random), 6.2832f * unit(random), 60.0f * unit(random), 0.0f});
  }
  const ComPtr<ID3D11ShaderResourceView> view = run.Upload(cases);
  const std::vector<std::uint32_t> result =
    Compute(run, source, "CasesCS", std::vector<float>(52U, 0.0f), {{7U, view.Get()}}, 5U * kCases, kCases / 64U, 1U);
  ASSERT_EQ(result.size(), static_cast<std::size_t>(5U * kCases));
  UINT givenUp = 0U;
  UINT notGivenUp = 0U;
  UINT wrong = 0U;
  float least = 1.0f;
  float most = 1.0f;
  for (UINT i = 0U; i < kCases; ++i) {
    const float share = std::bit_cast<float>(result[5U * i + 1U]);
    const float worst = std::bit_cast<float>(result[5U * i + 2U]);
    if (result[5U * i] != 0U) {
      ++givenUp;
      wrong += share >= 0.004f || worst >= 0.004f ? 1U : 0U; // what MarkPS leaves undrawn
    } else {
      notGivenUp += share < 0.004f ? 1U : 0U;
    }
    for (const UINT rim : {3U, 4U}) {
      least = std::min(least, std::bit_cast<float>(result[5U * i + rim]));
      most = std::max(most, std::bit_cast<float>(result[5U * i + rim]));
    }
  }
  EXPECT_EQ(wrong, 0U) << "given up, though the whole formula draws them";
  EXPECT_GT(givenUp, 5000U);
  EXPECT_LT(notGivenUp, givenUp) << "most pixels of another crater are given up first";
  EXPECT_GE(least, 0.81f - 1.0e-6f);
  EXPECT_LE(most, 1.19f + 1.0e-6f);
  EXPECT_LT(least, 0.9f) << "the rims reach near both bounds";
  EXPECT_GT(most, 1.1f);
}
