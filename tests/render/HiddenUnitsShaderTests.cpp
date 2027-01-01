// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of the ren_HiddenUnits shader (src/moho/render/HiddenUnitsShader.h): the real HLSL runs on a software
// Direct3D 11 device (WARP) with the state the pass gives its program (depth test "greater", no depth write, alpha
// blending, colour only), over a small frame whose ground and units are placed by hand.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/HiddenUnitsShader.h"

using Microsoft::WRL::ComPtr;

namespace
{
  constexpr int kSize = 32;
  constexpr float kNear = 1.0f;
  constexpr float kFar = 1000.0f;
  constexpr float kZScale = kFar / (kFar - kNear);
  constexpr float kZOffset = -kNear * kFar / (kFar - kNear);
  constexpr float kBackground = 0.5f;
  constexpr float kBackgroundAlpha = 0.25f;

  [[nodiscard]] float ClipZ(
    const float viewZ
  )
  {
    return viewZ * kZScale + kZOffset;
  }

  [[nodiscard]] float DeviceDepth(
    const float viewZ
  )
  {
    return ClipZ(viewZ) / viewZ;
  }

  struct Pixel
  {
    float r, g, b, a;
  };

  /**
   * The view depth of the nearest unit on each pixel; 0 where there is none.
   */
  using Units = std::vector<float>;

  void PutUnit(
    Units& units,
    const int left,
    const int top,
    const int right,
    const int bottom,
    const float viewZ
  )
  {
    for (int y = top; y <= bottom; ++y) {
      for (int x = left; x <= right; ++x) {
        units[static_cast<std::size_t>(y * kSize + x)] = viewZ;
      }
    }
  }

  struct Runner
  {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> pixelShader;
    bool ready = false;

    Runner()
    {
      D3D_FEATURE_LEVEL level{};
      if (
        FAILED(D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, &level, &context
        ))
      ) {
        std::printf("no WARP device\n");
        return;
      }
      const auto compile = [](const char* const entry, const char* const profile, ComPtr<ID3DBlob>& code) {
        ComPtr<ID3DBlob> errors;
        const HRESULT result = D3DCompile(
          moho::kHiddenUnitsShaderSource,
          sizeof(moho::kHiddenUnitsShaderSource) - 1U,
          "hidden",
          nullptr,
          nullptr,
          entry,
          profile,
          0U,
          0U,
          &code,
          &errors
        );
        if (FAILED(result)) {
          std::printf(
            "compile %s failed: %s\n", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?"
          );
        }
        return SUCCEEDED(result);
      };
      ComPtr<ID3DBlob> vertexCode;
      ComPtr<ID3DBlob> pixelCode;
      if (!compile("HiddenVS", "vs_5_0", vertexCode) || !compile("HiddenPS", "ps_5_0", pixelCode)) {
        return;
      }
      device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), nullptr, &vertexShader);
      device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(), nullptr, &pixelShader);
      ready = vertexShader != nullptr && pixelShader != nullptr;
    }

    /**
     * Draws the pass over a grey frame whose depth holds ground at `groundZ` everywhere. With `groundHeight` at 0
     * or more the map's ground is that high everywhere, and a pixel's place in the world is (x, y, depth) of the
     * view: left and up of the middle are the positive x and y.
     */
    [[nodiscard]] std::vector<Pixel> Draw(
      const Units& units,
      const float groundZ,
      const int level,
      const float bias,
      const float groundHeight = -1.0f
    )
    {
      std::vector<float> unitTexels(static_cast<std::size_t>(kSize * kSize), 0.0f);
      for (std::size_t i = 0; i < units.size(); ++i) {
        unitTexels[i] = units[i] > 0.0f ? ClipZ(units[i]) : 0.0f;
      }
      D3D11_TEXTURE2D_DESC unitDesc{};
      unitDesc.Width = kSize;
      unitDesc.Height = kSize;
      unitDesc.MipLevels = 1;
      unitDesc.ArraySize = 1;
      unitDesc.Format = DXGI_FORMAT_R32_FLOAT;
      unitDesc.SampleDesc.Count = 1;
      unitDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA unitData{};
      unitData.pSysMem = unitTexels.data();
      unitData.SysMemPitch = kSize * sizeof(float);
      ComPtr<ID3D11Texture2D> unitTexture;
      ComPtr<ID3D11ShaderResourceView> unitView;
      device->CreateTexture2D(&unitDesc, &unitData, &unitTexture);
      device->CreateShaderResourceView(unitTexture.Get(), nullptr, &unitView);

      D3D11_TEXTURE2D_DESC frameDesc = unitDesc;
      frameDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
      frameDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
      ComPtr<ID3D11Texture2D> frame;
      ComPtr<ID3D11RenderTargetView> frameView;
      device->CreateTexture2D(&frameDesc, nullptr, &frame);
      device->CreateRenderTargetView(frame.Get(), nullptr, &frameView);

      D3D11_TEXTURE2D_DESC depthDesc = unitDesc;
      depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
      depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
      ComPtr<ID3D11Texture2D> depth;
      ComPtr<ID3D11DepthStencilView> depthView;
      device->CreateTexture2D(&depthDesc, nullptr, &depth);
      device->CreateDepthStencilView(depth.Get(), nullptr, &depthView);

      moho::HiddenUnitsConstants constants =
        moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, level, bias, 0, 0, kSize, kSize);
      ComPtr<ID3D11Buffer> heights;
      ComPtr<ID3D11ShaderResourceView> heightsView;
      if (groundHeight >= 0.0f) {
        // clip (x, y, z, w) to (x, y, w, 1): the view's own axes as the world
        const float toWorld[16] = {
          1.0f,
          0.0f,
          0.0f,
          0.0f,
          0.0f,
          1.0f,
          0.0f,
          0.0f,
          0.0f,
          0.0f,
          0.0f,
          1.0f / kZOffset,
          0.0f,
          0.0f,
          1.0f,
          -kZScale / kZOffset,
        };
        const float eye[3] = {0.0f, 0.0f, 0.0f};
        moho::SetHiddenUnitsGround(constants, toWorld, eye, 2, 2, 1);
        const std::uint32_t raw = static_cast<std::uint32_t>(groundHeight * 128.0f);
        const std::uint32_t samples[2] = {raw | (raw << 16U), raw | (raw << 16U)};
        D3D11_BUFFER_DESC heightsDesc{};
        heightsDesc.ByteWidth = sizeof(samples);
        heightsDesc.Usage = D3D11_USAGE_DEFAULT;
        heightsDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        heightsDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        heightsDesc.StructureByteStride = sizeof(std::uint32_t);
        D3D11_SUBRESOURCE_DATA heightsData{};
        heightsData.pSysMem = samples;
        device->CreateBuffer(&heightsDesc, &heightsData, &heights);
        device->CreateShaderResourceView(heights.Get(), nullptr, &heightsView);
      }
      D3D11_BUFFER_DESC bufferDesc{};
      bufferDesc.ByteWidth = sizeof(constants);
      bufferDesc.Usage = D3D11_USAGE_DEFAULT;
      bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA bufferData{};
      bufferData.pSysMem = &constants;
      ComPtr<ID3D11Buffer> buffer;
      device->CreateBuffer(&bufferDesc, &bufferData, &buffer);

      // The state HiddenUnits.cpp asks of its program.
      D3D11_DEPTH_STENCIL_DESC depthState{};
      depthState.DepthEnable = TRUE;
      depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
      depthState.DepthFunc = D3D11_COMPARISON_GREATER;
      ComPtr<ID3D11DepthStencilState> depthStencil;
      device->CreateDepthStencilState(&depthState, &depthStencil);
      D3D11_BLEND_DESC blendDesc{};
      blendDesc.RenderTarget[0].BlendEnable = TRUE;
      blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
      blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
      blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
      blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
      blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
      blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
      blendDesc.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
      ComPtr<ID3D11BlendState> blend;
      device->CreateBlendState(&blendDesc, &blend);
      D3D11_RASTERIZER_DESC rasterDesc{};
      rasterDesc.FillMode = D3D11_FILL_SOLID;
      rasterDesc.CullMode = D3D11_CULL_NONE;
      rasterDesc.DepthClipEnable = TRUE;
      ComPtr<ID3D11RasterizerState> raster;
      device->CreateRasterizerState(&rasterDesc, &raster);

      const float background[4] = {kBackground, kBackground, kBackground, kBackgroundAlpha};
      context->ClearRenderTargetView(frameView.Get(), background);
      context->ClearDepthStencilView(depthView.Get(), D3D11_CLEAR_DEPTH, DeviceDepth(groundZ), 0U);
      context->OMSetRenderTargets(1, frameView.GetAddressOf(), depthView.Get());
      context->OMSetDepthStencilState(depthStencil.Get(), 0U);
      context->OMSetBlendState(blend.Get(), nullptr, 0xFFFFFFFFU);
      context->RSSetState(raster.Get());
      const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f};
      context->RSSetViewports(1, &viewport);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->IASetInputLayout(nullptr);
      context->VSSetShader(vertexShader.Get(), nullptr, 0U);
      context->PSSetShader(pixelShader.Get(), nullptr, 0U);
      context->PSSetConstantBuffers(0, 1, buffer.GetAddressOf());
      context->PSSetShaderResources(1, 1, heightsView.GetAddressOf()); // t1, as GpuBindings::readBuffers[1]
      context->PSSetShaderResources(4, 1, unitView.GetAddressOf());    // t4, as GpuBindings::targets[0]
      context->Draw(3, 0);

      D3D11_TEXTURE2D_DESC readDesc = frameDesc;
      readDesc.Usage = D3D11_USAGE_STAGING;
      readDesc.BindFlags = 0U;
      readDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> read;
      device->CreateTexture2D(&readDesc, nullptr, &read);
      context->CopyResource(read.Get(), frame.Get());
      std::vector<Pixel> pixels(static_cast<std::size_t>(kSize * kSize));
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (SUCCEEDED(context->Map(read.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        for (int y = 0; y < kSize; ++y) {
          const auto* const row =
            reinterpret_cast<const Pixel*>(static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch);
          for (int x = 0; x < kSize; ++x) {
            pixels[static_cast<std::size_t>(y * kSize + x)] = row[x];
          }
        }
        context->Unmap(read.Get(), 0U);
      }
      return pixels;
    }
  };

  enum class Drawn
  {
    Nothing,
    Fill,
    Line,
    Soft, // the second pixel in from the rim
    Other,
  };

  /**
   * What the pass drew on a pixel at level 2, from the blend of the grey frame with the fill or the line.
   */
  [[nodiscard]] Drawn Classify(
    const Pixel& pixel
  )
  {
    const moho::HiddenUnitsConstants constants =
      moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 2, 1.0f, 0, 0, kSize, kSize);
    const auto blended = [&](const float colour[4], const float alpha) {
      return std::abs(pixel.r - (colour[0] * alpha + kBackground * (1.0f - alpha))) < 0.01f &&
        std::abs(pixel.g - (colour[1] * alpha + kBackground * (1.0f - alpha))) < 0.01f &&
        std::abs(pixel.b - (colour[2] * alpha + kBackground * (1.0f - alpha))) < 0.01f;
    };
    if (std::abs(pixel.r - kBackground) < 0.001f && std::abs(pixel.g - kBackground) < 0.001f) {
      return Drawn::Nothing;
    }
    if (blended(constants.fill, constants.look[1])) {
      return Drawn::Fill;
    }
    if (blended(constants.line, constants.look[2])) {
      return Drawn::Line;
    }
    const float keep = constants.line[3];
    const float soft[4] = {
      std::lerp(constants.fill[0], constants.line[0], keep),
      std::lerp(constants.fill[1], constants.line[1], keep),
      std::lerp(constants.fill[2], constants.line[2], keep),
      0.0f,
    };
    if (blended(soft, std::lerp(constants.look[1], constants.look[2], keep))) {
      return Drawn::Soft;
    }
    return Drawn::Other;
  }

  [[nodiscard]] Drawn At(
    const std::vector<Pixel>& pixels,
    const int x,
    const int y
  )
  {
    return Classify(pixels[static_cast<std::size_t>(y * kSize + x)]);
  }
} // namespace

// A unit behind the ground gets a line round its shape and the fill inside; one in front of it is left alone.
TEST(
  HiddenUnitsShader,
  AUnitBehindTheGroundIsOutlinedAndFilled
)
{
  Runner runner;
  if (!runner.ready) {
    GTEST_SKIP() << "no software Direct3D 11 device";
  }
  Units units(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(units, 4, 4, 13, 13, 150.0f);  // behind the ground at 100
  PutUnit(units, 18, 18, 27, 27, 60.0f); // in front of it
  const std::vector<Pixel> pixels = runner.Draw(units, 100.0f, 2, 1.0f);

  for (int y = 0; y < kSize; ++y) {
    for (int x = 0; x < kSize; ++x) {
      const bool inside = x >= 4 && x <= 13 && y >= 4 && y <= 13;
      const bool rim = inside && (x == 4 || x == 13 || y == 4 || y == 13);
      const bool second = inside && !rim && (x == 5 || x == 12 || y == 5 || y == 12);
      const Drawn expected = rim ? Drawn::Line : (second ? Drawn::Soft : (inside ? Drawn::Fill : Drawn::Nothing));
      EXPECT_EQ(At(pixels, x, y), expected) << "pixel " << x << "," << y;
    }
  }
  // the bloom pass reads the frame's alpha: the pass leaves it alone
  EXPECT_FLOAT_EQ(pixels[static_cast<std::size_t>(8 * kSize + 8)].a, kBackgroundAlpha);
}

/**
 * The outline level draws the line alone.
 */
TEST(
  HiddenUnitsShader,
  TheOutlineLevelDrawsNoFill
)
{
  Runner runner;
  if (!runner.ready) {
    GTEST_SKIP() << "no software Direct3D 11 device";
  }
  Units units(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(units, 4, 4, 13, 13, 150.0f);
  const std::vector<Pixel> pixels = runner.Draw(units, 100.0f, 1, 1.0f);
  EXPECT_EQ(At(pixels, 4, 8), Drawn::Line);
  EXPECT_EQ(At(pixels, 8, 8), Drawn::Nothing);
  // the second pixel in is the line's colour, fainter
  const moho::HiddenUnitsConstants constants =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 1, 1.0f, 0, 0, kSize, kSize);
  const float alpha = constants.look[2] * constants.line[3];
  EXPECT_NEAR(
    pixels[static_cast<std::size_t>(8 * kSize + 5)].r, constants.line[0] * alpha + kBackground * (1.0f - alpha), 0.01f
  );
}

/**
 * A part of a unit under the ground of its own place (a foundation on a slope) is not behind a hill: it is left out,
 * and the rest of the unit is drawn.
 */
TEST(
  HiddenUnitsShader,
  APartUnderItsOwnGroundIsLeftOut
)
{
  Runner runner;
  if (!runner.ready) {
    GTEST_SKIP() << "no software Direct3D 11 device";
  }
  Units units(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(units, 4, 4, 13, 13, 150.0f);
  // The ground is 50 high everywhere; at depth 150 the rows from 11 down lie under it.
  const std::vector<Pixel> pixels = runner.Draw(units, 100.0f, 2, 1.0f, 50.0f);
  EXPECT_EQ(At(pixels, 8, 4), Drawn::Line);
  EXPECT_EQ(At(pixels, 8, 5), Drawn::Soft);
  EXPECT_EQ(At(pixels, 8, 7), Drawn::Fill);
  EXPECT_EQ(At(pixels, 8, 10), Drawn::Fill);
  EXPECT_EQ(At(pixels, 8, 11), Drawn::Nothing);
  EXPECT_EQ(At(pixels, 8, 13), Drawn::Nothing);
  EXPECT_EQ(At(pixels, 4, 12), Drawn::Nothing);
  // ground far below the whole unit takes nothing away
  const std::vector<Pixel> above = runner.Draw(units, 100.0f, 2, 1.0f, 0.0f);
  EXPECT_EQ(At(above, 8, 13), Drawn::Line);
  EXPECT_EQ(At(above, 8, 10), Drawn::Fill);
}

/**
 * A unit whose foundation reaches into the ground is not behind it: the margin keeps it out, and a unit farther
 * behind than the margin is drawn.
 */
TEST(
  HiddenUnitsShader,
  AUnitJustUnderTheSurfaceIsNotHidden
)
{
  Runner runner;
  if (!runner.ready) {
    GTEST_SKIP() << "no software Direct3D 11 device";
  }
  Units units(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(units, 4, 4, 13, 13, 100.8f);   // 0.8 behind: inside the margin of 1 + 0.4 %
  PutUnit(units, 18, 18, 27, 27, 104.0f); // 4 behind
  const std::vector<Pixel> pixels = runner.Draw(units, 100.0f, 2, 1.0f);
  EXPECT_EQ(At(pixels, 8, 8), Drawn::Nothing);
  EXPECT_EQ(At(pixels, 4, 8), Drawn::Nothing);
  EXPECT_EQ(At(pixels, 22, 22), Drawn::Fill);
  EXPECT_EQ(At(pixels, 18, 22), Drawn::Line);
}

/**
 * Where two hidden units overlap, the nearer one keeps its outline against the farther one; a unit that goes on
 * above the ground's edge has no line there.
 */
TEST(
  HiddenUnitsShader,
  ANearerUnitIsOutlinedAgainstAFartherOne
)
{
  Runner runner;
  if (!runner.ready) {
    GTEST_SKIP() << "no software Direct3D 11 device";
  }
  Units units(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(units, 4, 4, 27, 27, 400.0f);   // the farther unit
  PutUnit(units, 10, 10, 19, 19, 150.0f); // the nearer one, in front of its middle
  const std::vector<Pixel> pixels = runner.Draw(units, 100.0f, 2, 1.0f);
  EXPECT_EQ(At(pixels, 10, 14), Drawn::Line); // the nearer unit's rim
  EXPECT_EQ(At(pixels, 14, 14), Drawn::Fill);
  EXPECT_EQ(At(pixels, 9, 14), Drawn::Fill); // the farther unit beside it: no line of its own there
  EXPECT_EQ(At(pixels, 4, 14), Drawn::Line); // its rim against the empty ground

  // The same unit, half of it above a ridge: the ground is in front of the lower rows only. Drawn as two frames,
  // since a frame here has one ground depth: with the ground behind the unit nothing is drawn at all.
  Units ridge(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(ridge, 4, 4, 27, 27, 150.0f);
  const std::vector<Pixel> above = runner.Draw(ridge, 900.0f, 2, 1.0f);
  EXPECT_EQ(At(above, 4, 14), Drawn::Nothing);
  EXPECT_EQ(At(above, 14, 14), Drawn::Nothing);
}

/**
 * The view's own edge is no outline: a unit cut by it has no line along it.
 */
TEST(
  HiddenUnitsShader,
  TheViewsEdgeIsNoOutline
)
{
  Runner runner;
  if (!runner.ready) {
    GTEST_SKIP() << "no software Direct3D 11 device";
  }
  Units units(static_cast<std::size_t>(kSize * kSize), 0.0f);
  PutUnit(units, 0, 0, 9, 9, 150.0f);
  const std::vector<Pixel> pixels = runner.Draw(units, 100.0f, 2, 1.0f);
  EXPECT_EQ(At(pixels, 0, 0), Drawn::Fill);
  EXPECT_EQ(At(pixels, 0, 5), Drawn::Fill);
  EXPECT_EQ(At(pixels, 9, 5), Drawn::Line);
}
