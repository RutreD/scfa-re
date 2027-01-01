// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/ShadingRate.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"
#include "moho/render/ShadingRateShader.h"
#include "moho/render/Weather.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"

namespace moho
{
  /**
   * Added in our engine implementation (ren_ShadingRate): see ShadingRate.h.
   */
  int ren_ShadingRate = 4;
  int ren_WeatherSnowRate = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_ShadingRate(
      "ren_ShadingRate",
      "Direct3D 12 with ren_Taa, on cards that can: ground that lies whole under snow, which hides all but a seventh "
      "of it, works out one colour for a block of pixels: 4 of 4x4 (the default; 2x2 where the card has no larger), 2 "
      "of 2x2, 0 every pixel its own.",
      &ren_ShadingRate
    );

    TConVar<int> gTConVar_ren_WeatherSnowRate(
      "ren_WeatherSnowRate",
      "ren_Weather snow on the ground with ren_ShadingRate at work: in its tiles the snow works out the colour of one "
      "pixel of each block of 2x2, another one each frame, and ren_Taa puts them together (default 1). 0: every "
      "pixel in every frame. Not while the world is drawn at another size than the view.",
      &ren_WeatherSnowRate
    );

    CConFunc gCConFunc_ren_ShadingRateReport(
      "ren_ShadingRateReport",
      "Logs how many tiles of the last frame ren_ShadingRate shades how coarsely.",
      +[](const fa::vector<fa::string>&) {
        ShadingRate::Get().Report();
      }
    );

    struct ShadingRateConstants
    {
      float inverseViewProjection[16];
      float viewW[4];
      float eye[4];
      float view[4];
      float drawn[4];
      float snow[4];
      std::uint32_t tiles[4];
    };
    static_assert(sizeof(ShadingRateConstants) == 160, "ShadingRateConstants matches the shader's cbuffer");

    constexpr std::uint32_t kRowWords = 64U; // a row of the result is a multiple of 256 bytes
    constexpr float kBlocksOf2 = 5.0f;       // D3D12_SHADING_RATE_2X2
    constexpr float kBlocksOf4 = 10.0f;      // D3D12_SHADING_RATE_4X4
  } // namespace

  ShadingRate& ShadingRate::Get()
  {
    static ShadingRate sShadingRate;
    return sShadingRate;
  }

  bool ShadingRate::Prepare(
    scfa::gal::Device& device,
    const std::uint32_t words
  )
  {
    if (&device != mDevice) {
      mDevice = &device;
      mRates.reset();
      scfa::gal::GpuProgramDesc desc{};
      desc.name = "ShadingRate";
      desc.source = kShadingRateShaderSource;
      desc.sourceBytes = sizeof(kShadingRateShaderSource) - 1U;
      desc.computeEntry = "ShadingRateCS";
      mProgram = device.CreateGpuProgram(desc);
    }
    if (mProgram == nullptr) {
      return false;
    }
    if (mRates == nullptr || mRates->Desc().capacity < words) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "ShadingRates";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = words;
      desc.shaderWrite = true;
      mRates = device.CreateGpuBuffer(desc);
    }
    return mRates != nullptr;
  }

  void ShadingRate::Drop()
  {
    if (mReady) {
      mReady = false;
      if (scfa::gal::Device* const device = scfa::gal::Device::GetInstance(); device == mDevice && device != nullptr) {
        device->SetShadingRates(nullptr, 0U, 0U, 0U);
      }
    }
  }

  void ShadingRate::Update(
    scfa::gal::Device& device,
    const ShadingRateFrame& frame
  )
  {
    const std::uint32_t side = device.GetShadingRateTile();
    const std::uint32_t features = device.GetGpuDrivenFeatures();
    if (
      ren_ShadingRate <= 0 || side == 0U || (features & scfa::gal::kGpuFeatureShadingRates) == 0U ||
      frame.historyDistance == nullptr || frame.viewWidth < 8 || frame.viewHeight < 8 || frame.drawnWidth < 8 ||
      frame.drawnHeight < 8
    ) {
      Drop();
      return;
    }
    const Weather::SnowedGround under = Weather::Get().GroundUnderSnow(device);
    if (under.heights == nullptr) {
      Drop();
      return;
    }
    const auto tiles = [side](const int from, const int extent) {
      return (static_cast<std::uint32_t>(std::max(from, 0) + extent) + side - 1U) / side;
    };
    const std::uint32_t tilesX = tiles(frame.drawnX, frame.drawnWidth);
    const std::uint32_t tilesY = tiles(frame.drawnY, frame.drawnHeight);
    const std::uint32_t rowWords = ((tilesX + 3U) / 4U + kRowWords - 1U) / kRowWords * kRowWords;
    if (!Prepare(device, rowWords * tilesY)) {
      Drop();
      return;
    }
    const scfa::gal::RenderProfileScope profile("ShadingRate");
    ShadingRateConstants constants{};
    std::memcpy(constants.inverseViewProjection, frame.inverseViewProjection, sizeof(constants.inverseViewProjection));
    std::copy_n(frame.viewW, 4, constants.viewW);
    std::copy_n(frame.eye, 3, constants.eye);
    const bool large = ren_ShadingRate >= 4 && (features & scfa::gal::kGpuFeatureLargeShadingRates) != 0U;
    constants.eye[3] = large ? kBlocksOf4 : kBlocksOf2;
    constants.view[0] = static_cast<float>(frame.viewWidth);
    constants.view[1] = static_cast<float>(frame.viewHeight);
    constants.view[2] = static_cast<float>(frame.viewWidth - 1);
    constants.view[3] = static_cast<float>(frame.viewHeight - 1);
    constants.drawn[0] = static_cast<float>(frame.drawnX);
    constants.drawn[1] = static_cast<float>(frame.drawnY);
    constants.drawn[2] = static_cast<float>(frame.drawnWidth);
    constants.drawn[3] = static_cast<float>(frame.drawnHeight);
    constants.snow[0] = under.water;
    constants.snow[1] = static_cast<float>(under.width);
    constants.snow[2] = static_cast<float>(under.height);
    constants.snow[3] = under.amount;
    constants.tiles[0] = tilesX;
    constants.tiles[1] = tilesY;
    constants.tiles[2] = rowWords;
    constants.tiles[3] = side;

    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = mProgram.get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.readBuffers[0] = frame.historyDistance;
    dispatch.bindings.readBuffers[1] = under.heights;
    dispatch.bindings.writeBuffers[0] = mRates.get();
    dispatch.groupsX = (rowWords + 7U) / 8U;
    dispatch.groupsY = (tilesY + 7U) / 8U;
    device.DispatchGpuProgram(dispatch);
    device.SetShadingRates(mRates.get(), tilesX, tilesY, rowWords * 4U);
    mTilesX = tilesX;
    mTilesY = tilesY;
    mRowWords = rowWords;
    const bool viewSize = frame.drawnWidth == frame.viewWidth && frame.drawnHeight == frame.viewHeight;
    mSnowBlocks = snowblocks::Wanted(ren_WeatherSnowRate, viewSize, frame.historyShare);
    mSnowPlace = snowblocks::PlaceOf(frame.number);
    mSnowDrawn = false;
    mReady = true;
  }

  void ShadingRate::Report()
  {
    if (!mReady || mDevice == nullptr || mRates == nullptr) {
      scfa::Logf("ren_ShadingRate: no ground whole under snow, off, or not on this graphics card");
      return;
    }
    std::vector<std::uint32_t> words(static_cast<std::size_t>(mRowWords) * mTilesY);
    if (!mDevice->ReadGpuBuffer(*mRates, 0U, static_cast<std::uint32_t>(words.size()), words.data())) {
      return;
    }
    std::array<std::uint32_t, 11> count{};
    for (std::uint32_t y = 0U; y < mTilesY; ++y) {
      for (std::uint32_t x = 0U; x < mTilesX; ++x) {
        const std::uint32_t rate = (words[y * mRowWords + x / 4U] >> (x % 4U * 8U)) & 0xFFU;
        ++count[std::min<std::uint32_t>(rate, 10U)];
      }
    }
    const float all = static_cast<float>(mTilesX * mTilesY) / 100.0f;
    scfa::Logf(
      "ren_ShadingRate: of %u x %u tiles %.1f %% shade every pixel, %.1f %% blocks of 2x2, %.1f %% of 4x4",
      mTilesX,
      mTilesY,
      static_cast<float>(count[0]) / all,
      static_cast<float>(count[5]) / all,
      static_cast<float>(count[10]) / all
    );
  }

  ShadingRateScope::ShadingRateScope(
    const bool pairs
  )
  {
    if (ShadingRate::Get().Ready()) {
      mDevice = scfa::gal::Device::GetInstance();
      if (mDevice != nullptr) {
        mDevice->SetCoarseShading(pairs ? scfa::gal::CoarseShading::Pairs : scfa::gal::CoarseShading::Tiles);
      }
    }
  }

  ShadingRateScope::~ShadingRateScope()
  {
    if (mDevice != nullptr) {
      mDevice->SetCoarseShading(scfa::gal::CoarseShading::Off);
    }
  }
} // namespace moho
