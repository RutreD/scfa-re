// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_LightFieldLean: the light field worked out by the tiles of a plan (FieldTilesCS, FieldTilesVS) next
// to the one worked out whole (FieldCS, FieldVS), frame after frame, on a software Direct3D 11 device (WARP). What
// the shaders read of the two atlases has to be the same.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <DirectXPackedVector.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/lights/LightFieldPlan.h"
#include "moho/render/lights/LightFieldShader.h"
#include "moho/render/lights/LightWaterLevels.h"

using Microsoft::WRL::ComPtr;

namespace
{
  using namespace moho::lights;

  constexpr std::uint32_t kCells = 128U; // of the field, per side, where a test names no other size
  constexpr std::uint32_t kTiles = kCells / kFieldTileCells;
  constexpr std::uint32_t kSamples = 257U;                // of the map, per side
  constexpr std::uint32_t kBlocks = (kSamples - 1U) / 2U; // of water, per side
  constexpr std::uint32_t kMostLights = 512U;
  constexpr std::uint32_t kMostCasters = 64U;
  constexpr std::uint32_t kWorkWords = 1U << 17U;
  constexpr float kSea = 28.0f;

  /**
   * cbuffer FieldConstants, as LightField.cpp fills it.
   */
  struct Constants
  {
    float origin[4]{};
    float dims[4]{0.0f, kFieldLayers, kSamples, kSamples};
    float layerH[4]{};
    float map[4]{};
    float absorb[4]{0.25f, 0.06f, 0.03f, 0.0f};
    float sun[4]{0.742f, 0.515f, 0.429f, 1.0f};
    float misc[4]{};
    float hist[4]{};
    float water[4]{};
  };
  static_assert(sizeof(Constants) == 144);

  enum class Water
  {
    None,
    Sea,
    Bodies,
  };

  /**
   * What one frame has in it; the window's origin in tiles.
   */
  struct Frame
  {
    int tileX = 4;
    int tileZ = 4;
    std::vector<float> lights;
    std::vector<float> casters;
    SunWork sun = SunWork::Keep;
    const FieldView* view = nullptr;
  };

  struct Buffer
  {
    ComPtr<ID3D11Buffer> data;
    ComPtr<ID3D11ShaderResourceView> read;
    ComPtr<ID3D11UnorderedAccessView> write;
  };

  struct Atlas
  {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
  };

  using Texel = std::array<float, 4>;

  struct Difference
  {
    float light = 0.0f;  // the most a cell's light differs by, as a share of it
    float height = 0.0f; // world units
    float sun = 0.0f;
    double shadow = 0.0; // the mean over the lit cells
    std::uint32_t groups = 0;
    std::uint32_t litCells = 0;
  };

  class Fields
  {
  public:
    Fields(
      const Water water,
      const float cellSize,
      const int lean,
      const float pixelShift = 0.5f,
      const std::uint32_t cells = kCells
    )
      : mWater(water)
      , mCellSize(cellSize)
      , mLean(lean)
      , mShift(pixelShift)
      , mCells(cells)
      , mWidth(cells * kFieldLayers)
      , mHeight(cells * 3U)
    {
      const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
      mReady = SUCCEEDED(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, &level, 1U, D3D11_SDK_VERSION, &mDevice, nullptr, &mContext
      ));
      EXPECT_TRUE(mReady);
      if (!mReady) {
        return;
      }
      const bool levels = water == Water::Bodies;
      const std::string whole = FieldSource(levels);
      const std::string tiles = FieldTilesSource(levels, kFieldWorkItems);
      const std::string copy = FieldTilesCopySource(kFieldWorkItems);
      mWhole = Compute(whole, "FieldCS");
      mTiles = Compute(tiles, "FieldTilesCS");
      mWholeVertex = Vertex(whole, "FieldVS");
      mTilesVertex = Vertex(copy, "FieldTilesVS");
      mPixel = Pixel(whole, "FieldCopyPS");

      std::vector<std::uint32_t> heights((static_cast<std::size_t>(kSamples) * kSamples + 1U) / 2U, 0U);
      for (std::uint32_t z = 0; z < kSamples; ++z) {
        for (std::uint32_t x = 0; x < kSamples; ++x) {
          const float height =
            30.0f + 9.0f * std::sin(static_cast<float>(x) * 0.07f) + 6.0f * std::cos(static_cast<float>(z) * 0.09f);
          const std::size_t index = static_cast<std::size_t>(z) * kSamples + x;
          heights[index / 2U] |= static_cast<std::uint32_t>(height * 128.0f) << ((index & 1U) * 16U);
        }
      }
      mBounds.Build(heights, kSamples, kSamples);
      mLevelOffset = static_cast<std::uint32_t>(heights.size());
      if (levels) {
        // a lake in the west, a higher one in the east, dry land between
        const std::vector<std::uint32_t> words =
          BuildWaterLevelWords(nullptr, [](const void*, const std::int32_t x, std::int32_t) {
          return x < 110 ? 27.0f : x > 150 ? 33.0f : kNoWaterLevel;
        }, kBlocks, kBlocks);
        heights.insert(heights.end(), words.begin(), words.end());
      }
      mHeights = Structured(4U, static_cast<std::uint32_t>(heights.size()), false, heights.data());
      mLights = Structured(16U, kMostLights * 3U, false, nullptr);
      mCasters = Structured(16U, kMostCasters * 4U, false, nullptr);
      mWork = Structured(4U, kWorkWords, false, nullptr);
      mWholeField = Structured(16U, mCells * mCells * kFieldLayers * 3U, true, nullptr);
      mTilesField = Structured(16U, mCells * mCells * kFieldLayers * 3U, true, nullptr);
      for (Buffer* const vis : {&mVisibility[0], &mVisibility[1], &mTilesVisibility}) {
        *vis = Structured(4U, mCells * mCells * (kFieldLayers + 2U), true, nullptr);
      }
      D3D11_BUFFER_DESC constants{};
      constants.ByteWidth = sizeof(Constants);
      constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      EXPECT_TRUE(SUCCEEDED(mDevice->CreateBuffer(&constants, nullptr, &mConstants)));
      for (Atlas* const atlas : {&mWholeAtlas, &mTilesAtlas}) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = mWidth;
        desc.Height = mHeight;
        desc.MipLevels = 1U;
        desc.ArraySize = 1U;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1U;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        EXPECT_TRUE(SUCCEEDED(mDevice->CreateTexture2D(&desc, nullptr, &atlas->texture)));
        EXPECT_TRUE(SUCCEEDED(mDevice->CreateRenderTargetView(atlas->texture.Get(), nullptr, &atlas->target)));
        // what no tile was drawn into would show in the comparison
        const float stale[4] = {77.0f, 77.0f, 77.0f, 77.0f};
        mContext->ClearRenderTargetView(atlas->target.Get(), stale);
      }
      D3D11_RASTERIZER_DESC raster{};
      raster.FillMode = D3D11_FILL_SOLID;
      raster.CullMode = D3D11_CULL_NONE;
      raster.DepthClipEnable = TRUE;
      EXPECT_TRUE(SUCCEEDED(mDevice->CreateRasterizerState(&raster, &mRaster)));
    }

    [[nodiscard]] bool Ready() const
    {
      return mReady && mWhole != nullptr && mTiles != nullptr && mWholeVertex != nullptr && mTilesVertex != nullptr &&
        mPixel != nullptr;
    }

    /**
     * Works the frame out in both ways; returns by how much the two atlases differ where the view reads them.
     */
    [[nodiscard]] Difference Play(
      const Frame& frame
    )
    {
      const float tileSize = mCellSize * static_cast<float>(kFieldTileCells);
      Constants constants;
      constants.dims[0] = static_cast<float>(mCells);
      constants.origin[0] = static_cast<float>(frame.tileX) * tileSize;
      constants.origin[1] = static_cast<float>(frame.tileZ) * tileSize;
      constants.origin[2] = mCellSize;
      constants.origin[3] = static_cast<float>(frame.lights.size() / 12U);
      constants.map[2] = kSea;
      constants.map[3] = mWater != Water::None ? 1.0f : 0.0f;
      constants.misc[0] = static_cast<float>(++mFrame);
      constants.misc[1] = static_cast<float>(frame.casters.size() / 16U);
      constants.misc[2] = kFieldFramesStill;
      constants.misc[3] = frame.casters.empty() ? 0.0f : 1.0f;
      constants.water[0] = static_cast<float>(mLevelOffset);
      constants.water[1] = kBlocks;
      constants.water[2] = kBlocks;
      Upload(mLights, frame.lights.data(), frame.lights.size() * sizeof(float));
      Upload(mCasters, frame.casters.data(), frame.casters.size() * sizeof(float));

      // the whole field, with the visibility in two buffers in turn
      constants.hist[0] = static_cast<float>((frame.tileX - mLastX) * static_cast<int>(kFieldTileCells));
      constants.hist[1] = static_cast<float>((frame.tileZ - mLastZ) * static_cast<int>(kFieldTileCells));
      constants.hist[2] = mFrame > 1U ? 1.0f : 0.0f;
      constants.hist[3] = static_cast<float>(frame.sun);
      mLastX = frame.tileX;
      mLastZ = frame.tileZ;
      const std::uint32_t now = mFrame & 1U;
      Dispatch(
        mWhole.Get(),
        constants,
        mVisibility[now ^ 1U].read.Get(),
        mWholeField,
        mVisibility[now],
        mCells / kFieldTileCells,
        mCells / kFieldTileCells,
        kFieldLayers
      );
      Draw(mWholeVertex.Get(), mWholeField, nullptr, mWholeAtlas, 3U, 1U);

      // and by the tiles of the plan
      FieldPlanInput in;
      in.window = {constants.origin[0], constants.origin[1], mCellSize, mCells};
      in.lights = frame.lights;
      in.casters = frame.casters;
      in.heights = &mBounds;
      in.waterLow = mWater == Water::Sea ? kSea : kNoWaterLevel;
      in.waterHigh = mWater == Water::Sea ? kSea : mWater == Water::Bodies ? 33.0f : kNoWaterLevel;
      in.view = frame.view;
      in.viewLow = 0.0f;
      in.frame = mFrame;
      in.sun = frame.sun;
      in.sunOn = true;
      in.shadows = !frame.casters.empty();
      in.lean = mLean;
      Difference difference;
      difference.groups = mPlan.Make(in);
      EXPECT_LE(mPlan.Words().size(), kWorkWords);
      if (difference.groups != 0U) {
        Upload(mWork, mPlan.Words().data(), mPlan.Words().size_bytes());
        constants.hist[0] = static_cast<float>(mPlan.HomeX());
        constants.hist[1] = static_cast<float>(mPlan.HomeZ());
        constants.hist[2] = 0.0f;
        constants.hist[3] = 0.0f;
        Dispatch(mTiles.Get(), constants, mWork.read.Get(), mTilesField, mTilesVisibility, difference.groups, 1U, 1U);
        Draw(mTilesVertex.Get(), mTilesField, mWork.read.Get(), mTilesAtlas, 18U, difference.groups);
      }
      Compare(in, difference);
      return difference;
    }

  private:
    [[nodiscard]] ComPtr<ID3DBlob> Compile(
      const std::string& source,
      const char* const entry,
      const char* const profile
    )
    {
      static std::map<std::string, ComPtr<ID3DBlob>> compiledBefore;
      ComPtr<ID3DBlob>& code = compiledBefore[entry + source];
      if (code != nullptr) {
        return code;
      }
      ComPtr<ID3DBlob> errors;
      const HRESULT compiled =
        D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, entry, profile, 0U, 0U, &code, &errors);
      EXPECT_TRUE(SUCCEEDED(compiled)) << entry << ": "
                                       << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
      return code;
    }

    [[nodiscard]] ComPtr<ID3D11ComputeShader> Compute(
      const std::string& source,
      const char* const entry
    )
    {
      ComPtr<ID3D11ComputeShader> shader;
      if (const ComPtr<ID3DBlob> code = Compile(source, entry, "cs_5_0")) {
        (void)mDevice->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
      }
      return shader;
    }

    [[nodiscard]] ComPtr<ID3D11VertexShader> Vertex(
      const std::string& source,
      const char* const entry
    )
    {
      ComPtr<ID3D11VertexShader> shader;
      if (const ComPtr<ID3DBlob> code = Compile(source, entry, "vs_5_0")) {
        (void)mDevice->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
      }
      return shader;
    }

    [[nodiscard]] ComPtr<ID3D11PixelShader> Pixel(
      const std::string& source,
      const char* const entry
    )
    {
      ComPtr<ID3D11PixelShader> shader;
      if (const ComPtr<ID3DBlob> code = Compile(source, entry, "ps_5_0")) {
        (void)mDevice->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
      }
      return shader;
    }

    [[nodiscard]] Buffer Structured(
      const std::uint32_t stride,
      const std::uint32_t count,
      const bool written,
      const void* const data
    )
    {
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = stride * count;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | (written ? D3D11_BIND_UNORDERED_ACCESS : 0U);
      desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      desc.StructureByteStride = stride;
      const D3D11_SUBRESOURCE_DATA initial{data, 0U, 0U};
      Buffer buffer;
      EXPECT_TRUE(SUCCEEDED(mDevice->CreateBuffer(&desc, data != nullptr ? &initial : nullptr, &buffer.data)));
      EXPECT_TRUE(SUCCEEDED(mDevice->CreateShaderResourceView(buffer.data.Get(), nullptr, &buffer.read)));
      if (written) {
        EXPECT_TRUE(SUCCEEDED(mDevice->CreateUnorderedAccessView(buffer.data.Get(), nullptr, &buffer.write)));
      }
      return buffer;
    }

    void Upload(
      const Buffer& buffer,
      const void* const data,
      const std::size_t bytes
    )
    {
      if (bytes != 0U) {
        const D3D11_BOX box{0U, 0U, 0U, static_cast<UINT>(bytes), 1U, 1U};
        mContext->UpdateSubresource(buffer.data.Get(), 0U, &box, data, 0U, 0U);
      }
    }

    void Dispatch(
      ID3D11ComputeShader* const shader,
      const Constants& constants,
      ID3D11ShaderResourceView* const last,
      const Buffer& field,
      const Buffer& visibility,
      const std::uint32_t x,
      const std::uint32_t y,
      const std::uint32_t z
    )
    {
      mContext->UpdateSubresource(mConstants.Get(), 0U, nullptr, &constants, 0U, 0U);
      ID3D11ShaderResourceView* const reads[4] = {mLights.read.Get(), mHeights.read.Get(), mCasters.read.Get(), last};
      ID3D11UnorderedAccessView* const writes[2] = {field.write.Get(), visibility.write.Get()};
      mContext->CSSetShader(shader, nullptr, 0U);
      mContext->CSSetConstantBuffers(0U, 1U, mConstants.GetAddressOf());
      mContext->CSSetUnorderedAccessViews(0U, 2U, writes, nullptr);
      mContext->CSSetShaderResources(0U, 4U, reads);
      mContext->Dispatch(x, y, z);
      ID3D11ShaderResourceView* const noReads[4]{};
      ID3D11UnorderedAccessView* const noWrites[2]{};
      mContext->CSSetShaderResources(0U, 4U, noReads);
      mContext->CSSetUnorderedAccessViews(0U, 2U, noWrites, nullptr);
    }

    void Draw(
      ID3D11VertexShader* const vertex,
      const Buffer& field,
      ID3D11ShaderResourceView* const work,
      const Atlas& atlas,
      const std::uint32_t vertices,
      const std::uint32_t instances
    )
    {
      const D3D11_VIEWPORT viewport{
        mShift, mShift, static_cast<float>(mWidth), static_cast<float>(mHeight), 0.0f, 1.0f
      };
      ID3D11ShaderResourceView* const reads[2] = {field.read.Get(), work};
      mContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      mContext->IASetInputLayout(nullptr);
      mContext->RSSetState(mRaster.Get());
      mContext->RSSetViewports(1U, &viewport);
      mContext->OMSetRenderTargets(1U, atlas.target.GetAddressOf(), nullptr);
      mContext->VSSetShader(vertex, nullptr, 0U);
      mContext->VSSetConstantBuffers(0U, 1U, mConstants.GetAddressOf());
      mContext->VSSetShaderResources(0U, 2U, reads);
      mContext->PSSetShader(mPixel.Get(), nullptr, 0U);
      mContext->PSSetConstantBuffers(0U, 1U, mConstants.GetAddressOf());
      mContext->PSSetShaderResources(0U, 2U, reads);
      mContext->DrawInstanced(vertices, instances, 0U, 0U);
      ID3D11ShaderResourceView* const none[2]{};
      mContext->VSSetShaderResources(0U, 2U, none);
      mContext->PSSetShaderResources(0U, 2U, none);
      mContext->OMSetRenderTargets(0U, nullptr, nullptr);
    }

    [[nodiscard]] std::vector<Texel> Texels(
      const Atlas& atlas
    )
    {
      D3D11_TEXTURE2D_DESC desc{};
      atlas.texture->GetDesc(&desc);
      desc.BindFlags = 0U;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> copy;
      std::vector<Texel> texels(static_cast<std::size_t>(mWidth) * mHeight);
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (FAILED(mDevice->CreateTexture2D(&desc, nullptr, &copy))) {
        ADD_FAILURE() << "no copy of the atlas";
        return texels;
      }
      mContext->CopyResource(copy.Get(), atlas.texture.Get());
      if (FAILED(mContext->Map(copy.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        ADD_FAILURE() << "the atlas can't be read";
        return texels;
      }
      for (std::uint32_t y = 0; y < mHeight; ++y) {
        const auto* const row = reinterpret_cast<const DirectX::PackedVector::HALF*>(
          static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch
        );
        for (std::uint32_t x = 0; x < mWidth; ++x) {
          for (std::uint32_t channel = 0; channel < 4U; ++channel) {
            texels[static_cast<std::size_t>(y) * mWidth + x][channel] =
              DirectX::PackedVector::XMConvertHalfToFloat(row[x * 4U + channel]);
          }
        }
      }
      mContext->Unmap(copy.Get(), 0U);
      return texels;
    }

    void Compare(
      const FieldPlanInput& in,
      Difference& difference
    )
    {
      const std::vector<Texel> whole = Texels(mWholeAtlas);
      const std::vector<Texel> tiles = Texels(mTilesAtlas);
      FieldTileRows shown;
      shown.fill(~std::uint64_t{0});
      if (in.view != nullptr) {
        shown = FieldTilesInView(*in.view, in.window, in.viewLow, in.window.cellSize);
      }
      const auto apart = [](const float a, const float b) {
        return std::isfinite(a) && std::isfinite(b) ? std::fabs(a - b) : 1.0e9f;
      };
      // A light that is about to be too weak to count may be left out by one of the two programs.
      constexpr float kFaintest = 0.006f;
      const auto lightApart = [&](const float a, const float b, const float scale) {
        return std::max(apart(a, b) - kFaintest, 0.0f) / scale;
      };
      double sumWhole = 0.0;
      double sumTiles = 0.0;
      for (std::uint32_t layer = 0; layer < kFieldLayers; ++layer) {
        for (std::uint32_t z = 0; z < mCells; ++z) {
          for (std::uint32_t x = 0; x < mCells; ++x) {
            if ((shown[z / kFieldTileCells] >> (x / kFieldTileCells) & 1U) == 0U) {
              continue;
            }
            const auto at = [&](const std::uint32_t part) {
              return static_cast<std::size_t>(part * mCells + z) * mWidth + layer * mCells + x;
            };
            const Texel& light = whole[at(0U)];
            const Texel& way = whole[at(1U)];
            // the share of the light all of it was summed from: a direction's parts cancel out
            const float scale = std::max({light[0], light[1], light[2], way[3], 0.02f});
            for (std::uint32_t channel = 0; channel < 4U; ++channel) {
              if (channel < 3U) {
                difference.light =
                  std::max(difference.light, lightApart(light[channel], tiles[at(0U)][channel], scale));
              }
              difference.light = std::max(difference.light, lightApart(way[channel], tiles[at(1U)][channel], scale));
            }
            difference.height = std::max(difference.height, apart(light[3], tiles[at(0U)][3]));
            if (layer < 2U) {
              difference.sun = std::max(difference.sun, apart(whole[at(2U)][0], tiles[at(2U)][0]));
              difference.height = std::max(difference.height, apart(whole[at(2U)][1], tiles[at(2U)][1]));
            }
            sumWhole += way[3];
            sumTiles += tiles[at(1U)][3];
            difference.litCells += way[3] > 0.0f ? 1U : 0U;
          }
        }
      }
      difference.shadow = sumWhole > 0.0 ? std::fabs(sumTiles - sumWhole) / sumWhole : std::fabs(sumTiles);
    }

    Water mWater;
    float mCellSize;
    int mLean;
    float mShift;
    std::uint32_t mCells;
    std::uint32_t mWidth; // of the atlas, in texels
    std::uint32_t mHeight;
    bool mReady = false;
    ComPtr<ID3D11Device> mDevice;
    ComPtr<ID3D11DeviceContext> mContext;
    ComPtr<ID3D11ComputeShader> mWhole;
    ComPtr<ID3D11ComputeShader> mTiles;
    ComPtr<ID3D11VertexShader> mWholeVertex;
    ComPtr<ID3D11VertexShader> mTilesVertex;
    ComPtr<ID3D11PixelShader> mPixel;
    ComPtr<ID3D11RasterizerState> mRaster;
    ComPtr<ID3D11Buffer> mConstants;
    Buffer mLights, mHeights, mCasters, mWork, mWholeField, mTilesField, mVisibility[2], mTilesVisibility;
    Atlas mWholeAtlas, mTilesAtlas;
    HeightBounds mBounds;
    FieldPlan mPlan;
    std::uint32_t mLevelOffset = 0U;
    std::uint32_t mFrame = 0U;
    int mLastX = 0;
    int mLastZ = 0;
  };

  /**
   * Lights of every kind over the hills, some under the water.
   */
  [[nodiscard]] std::vector<float> Lights(
    const int count,
    const std::uint32_t seed
  )
  {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> place(20.0f, 170.0f);
    std::uniform_real_distribution<float> height(18.0f, 75.0f);
    std::uniform_real_distribution<float> radius(0.4f, 14.0f);
    std::uniform_real_distribution<float> colour(0.1f, 2.0f);
    std::vector<float> lights;
    for (int light = 0; light < count; ++light) {
      const float at[3] = {place(random), height(random), place(random)};
      const float reach = radius(random);
      const bool spot = light % 5 == 1;
      const bool beam = light % 5 == 2;
      lights.insert(lights.end(), {at[0], at[1], at[2], spot ? -2.0f * reach : reach});
      lights.insert(lights.end(), {colour(random), colour(random), colour(random), 0.0f});
      if (spot) {
        lights.insert(lights.end(), {0.0f, -1.0f, 0.0f, 0.7f});
      } else {
        lights.insert(lights.end(), {at[0] + (beam ? 9.0f : 0.0f), at[1], at[2] - (beam ? 5.0f : 0.0f), 0.0f});
      }
    }
    return lights;
  }

  /**
   * One light near the middle of the window, over the ground or water.
   */
  [[nodiscard]] std::vector<float> OneLight(
    const float x
  )
  {
    return {x, 35.0f, 100.0f, 12.0f, 1.0f, 0.8f, 0.5f, 0.0f, x, 35.0f, 100.0f, 0.0f};
  }

  [[nodiscard]] std::vector<float> Casters(
    const int count
  )
  {
    std::mt19937 random(23U);
    std::uniform_real_distribution<float> place(30.0f, 160.0f);
    std::vector<float> casters;
    for (int caster = 0; caster < count; ++caster) {
      casters.insert(casters.end(), {place(random), 32.0f, place(random), 0.0f, 2.0f, 0.0f, 0.0f, 0.25f});
      casters.insert(casters.end(), {0.0f, 1.5f, 0.0f, 1.0f / 2.25f, 0.0f, 0.0f, 3.0f, 1.0f / 9.0f});
    }
    return casters;
  }

  /**
   * The last bits of a half float, and of the sums, whose order may differ.
   */
  void ExpectSame(
    const Difference& difference
  )
  {
    EXPECT_LT(difference.light, 0.004f);
    EXPECT_LE(difference.height, 1.0f / 32.0f);
    EXPECT_LT(difference.sun, 0.002f);
  }

  /**
   * A battle's worth of changes: dark, one light, many, a window that moves, a sun that moves, dark again.
   */
  [[nodiscard]] std::vector<Frame> Changes()
  {
    std::vector<Frame> frames;
    frames.push_back({.sun = SunWork::March});
    frames.push_back({});
    frames.push_back({.lights = OneLight(96.0f)});
    frames.push_back({.lights = Lights(200, 2U)});
    frames.push_back({.tileX = 5, .tileZ = 3, .lights = Lights(200, 3U)});
    frames.push_back({.tileX = 5, .tileZ = 3, .lights = Lights(40, 4U), .sun = SunWork::Refresh});
    frames.push_back({.tileX = 5, .tileZ = 3, .sun = SunWork::Refresh});
    frames.push_back({.tileX = 5, .tileZ = 3});
    frames.push_back({.tileX = 2, .tileZ = 6});
    frames.push_back({.tileX = 2, .tileZ = 6, .lights = OneLight(80.0f), .sun = SunWork::March});
    return frames;
  }

  TEST(
    LightFieldLean,
    TheTilesHoldWhatTheWholeFieldHolds
  )
  {
    for (const Water water : {Water::None, Water::Sea, Water::Bodies}) {
      for (const int lean : {kFieldLeanTiles, kFieldLeanLists, kFieldLeanHeights}) {
        Fields fields(water, 1.0f, lean);
        ASSERT_TRUE(fields.Ready());
        int number = 0;
        for (const Frame& frame : Changes()) {
          SCOPED_TRACE(
            "water " + std::to_string(static_cast<int>(water)) + ", step " + std::to_string(lean) + ", frame " +
            std::to_string(number)
          );
          const Difference difference = fields.Play(frame);
          ExpectSame(difference);
          EXPECT_EQ(difference.litCells != 0U, !frame.lights.empty());
          if (number == 1 || number == 7) {
            EXPECT_EQ(difference.groups, 0U) << "nothing changed";
          }
          ++number;
        }
      }
    }
  }

  TEST(
    LightFieldLean,
    LargeCellsAndEitherPixelCentre
  )
  {
    for (const float shift : {0.0f, 0.5f}) {
      Fields fields(Water::Sea, 2.0f, kFieldLeanHeights, shift);
      ASSERT_TRUE(fields.Ready());
      for (Frame frame : Changes()) {
        frame.tileX -= 4;
        frame.tileZ -= 4;
        ExpectSame(fields.Play(frame));
      }
    }
  }

  TEST(
    LightFieldLean,
    TheSizesOfTheOtherLevels
  )
  {
    // 48 tiles a side is no power of two: a tile's place in the memory wraps round at it. Part of the window lies off
    // the map in the first frames.
    for (const std::uint32_t cells : {256U, 384U}) {
      SCOPED_TRACE(cells);
      Fields fields(Water::Sea, 0.5f, kFieldLeanHeights, 0.5f, cells);
      ASSERT_TRUE(fields.Ready());
      const std::vector<Frame> frames{
        {.tileX = -3, .tileZ = -2, .lights = Lights(200, 2U), .sun = SunWork::March},
        {.tileX = -3, .tileZ = -2, .lights = OneLight(80.0f), .sun = SunWork::Refresh},
        {.tileX = 2, .tileZ = -4, .lights = Lights(200, 3U)},
        {.tileX = 2, .tileZ = -4},
        {.tileX = 1, .tileZ = 5, .lights = Lights(40, 4U)}
      };
      for (const Frame& frame : frames) {
        const Difference difference = fields.Play(frame);
        ExpectSame(difference);
        EXPECT_EQ(difference.litCells != 0U, !frame.lights.empty());
      }
    }
  }

  TEST(
    LightFieldLean,
    OneLightCastsTheSameShadow
  )
  {
    // one light to choose from: whichever way it is listed, the same rays are followed
    for (const int lean : {kFieldLeanTiles, kFieldLeanHeights}) {
      Fields fields(Water::Sea, 1.0f, lean);
      ASSERT_TRUE(fields.Ready());
      Frame frame;
      frame.casters = Casters(30);
      for (int number = 0; number < 12; ++number) {
        SCOPED_TRACE(number);
        frame.sun = number == 0 ? SunWork::March : SunWork::Keep;
        frame.lights.clear();
        if (number != 5) { // a flash that goes out for a frame
          frame.lights = {100.0f, 44.0f, 100.0f, 40.0f, 1.0f, 0.8f, 0.5f, 0.0f, 100.0f, 44.0f, 100.0f, 0.0f};
        }
        frame.tileX = number < 8 ? 4 : 5; // the history moves with the window
        ExpectSame(fields.Play(frame));
      }
    }
  }

  TEST(
    LightFieldLean,
    ManyLightsKeepTheirShadowsOnTheWhole
  )
  {
    // which of many lights a ray goes to depends on their order in the tile's list, which no device promises
    Fields fields(Water::None, 1.0f, kFieldLeanHeights);
    ASSERT_TRUE(fields.Ready());
    Frame frame;
    frame.casters = Casters(60);
    frame.lights = Lights(300, 9U);
    frame.sun = SunWork::March;
    Difference difference;
    for (int number = 0; number < 20; ++number) {
      difference = fields.Play(frame);
      frame.sun = SunWork::Keep;
    }
    EXPECT_GT(difference.litCells, 1000U);
    EXPECT_LT(difference.shadow, 0.01);
  }

  TEST(
    LightFieldLean,
    TheViewReadsTheSameFieldAsItMoves
  )
  {
    for (const int lean : {kFieldLeanView, kFieldLeanRest}) {
      SCOPED_TRACE(lean);
      Fields fields(Water::Sea, 1.0f, lean);
      ASSERT_TRUE(fields.Ready());
      std::uint32_t groups = 0;
      for (int number = 0; number < 14; ++number) {
        SCOPED_TRACE(number);
        // a camera that looks straight down and runs along the diagonal
        FieldView view;
        const float x = 70.0f + 6.0f * static_cast<float>(number);
        const float z = 80.0f + 4.0f * static_cast<float>(number);
        const float corners[4][2] = {{-0.4f, -0.25f}, {0.4f, -0.25f}, {0.4f, 0.25f}, {-0.4f, 0.25f}};
        for (int ray = 0; ray < 4; ++ray) {
          const float length = std::sqrt(1.0f + corners[ray][0] * corners[ray][0] + corners[ray][1] * corners[ray][1]);
          const float dir[3] = {corners[ray][0] / length, -1.0f / length, corners[ray][1] / length};
          const float pos[3] = {x, 90.0f, z};
          std::copy_n(dir, 3, view.dir[ray]);
          std::copy_n(pos, 3, view.pos[ray]);
        }
        Frame frame;
        frame.sun = number == 0 ? SunWork::March : SunWork::Keep;
        frame.lights = Lights(number % 5 == 4 ? 0 : 150, static_cast<std::uint32_t>(number / 3));
        frame.tileX = 4 + number / 6;
        frame.view = &view;
        const Difference difference = fields.Play(frame);
        ExpectSame(difference);
        groups += difference.groups;
      }
      EXPECT_LT(groups, 14U * kTiles * kTiles * kFieldLayers * 3U / 4U);
    }
  }

  TEST(
    LightFieldLean,
    TilesRestWhileNothingNearChanges
  )
  {
    Fields fields(Water::Sea, 1.0f, kFieldLeanRest);
    ASSERT_TRUE(fields.Ready());
    Frame frame;
    frame.casters = Casters(30);
    frame.lights = {100.0f, 44.0f, 100.0f, 40.0f, 1.0f, 0.8f, 0.5f, 0.0f, 100.0f, 44.0f, 100.0f, 0.0f};
    frame.sun = SunWork::March;
    const std::uint32_t whole = fields.Play(frame).groups;
    frame.sun = SunWork::Keep;
    const Difference second = fields.Play(frame);
    ExpectSame(second);
    EXPECT_GT(second.groups, 0U);
    Difference difference;
    std::uint32_t often = 0U;
    for (int number = 2; number < kFieldRunsToRest + 2; ++number) {
      difference = fields.Play(frame);
      often = std::max(often, difference.groups);
    }
    EXPECT_LT(often, whole) << "half of the lit tiles at most";
    EXPECT_EQ(fields.Play(frame).groups, 0U);
    EXPECT_LT(difference.light, 0.02f);
    EXPECT_LT(difference.shadow, 0.01);
    // the light goes elsewhere: what it left and what it reaches now are right in the same frame
    frame.lights[0] = frame.lights[8] = 130.0f;
    difference = fields.Play(frame);
    EXPECT_GT(difference.groups, 0U);
    EXPECT_LT(difference.light, 0.02f);
  }

  TEST(
    LightFieldLean,
    ALightThatPulsesLeavesItsNeighboursAsTheyWere
  )
  {
    Fields fields(Water::Sea, 1.0f, kFieldLeanRest);
    ASSERT_TRUE(fields.Ready());
    Frame frame;
    frame.casters = Casters(30);
    // two still lights, and one between them that beats and overlaps the first
    frame.lights = {100.0f, 44.0f, 100.0f, 14.0f, 1.0f, 0.8f, 0.5f, 0.0f, 100.0f, 44.0f, 100.0f, 0.0f,
                    118.0f, 44.0f, 100.0f, 6.0f,  0.4f, 0.8f, 1.0f, 0.0f, 118.0f, 44.0f, 100.0f, 0.0f,
                    138.0f, 44.0f, 104.0f, 9.0f,  1.0f, 1.0f, 1.0f, 0.0f, 138.0f, 44.0f, 104.0f, 0.0f};
    frame.sun = SunWork::March;
    const std::uint32_t whole = fields.Play(frame).groups;
    frame.sun = SunWork::Keep;
    Difference difference;
    for (int number = 1; number < kFieldRunsToRest + 40; ++number) {
      frame.lights[15] = 5.0f + 0.5f * static_cast<float>(number % 8);
      frame.lights[16] = 0.2f + 0.1f * static_cast<float>(number % 5);
      difference = fields.Play(frame);
      EXPECT_LT(difference.light, 0.02f) << number;
    }
    EXPECT_GT(difference.groups, 0U);
    EXPECT_LT(difference.groups, whole / 2U);
    EXPECT_LT(difference.shadow, 0.02);
  }
} // namespace
