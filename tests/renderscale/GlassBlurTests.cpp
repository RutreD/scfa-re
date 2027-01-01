// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The blur behind the interface's glass (src/moho/render/GlassBlur.h): its three passes make the picture that two
// halvings and frame.fx's four blur passes make.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <gtest/gtest.h>

#include "moho/render/GlassBlur.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif

namespace
{
  using Row = std::vector<double>;

  /**
   * Numbers with no pattern, the same each run.
   */
  [[nodiscard]] Row Noise(
    const std::size_t count
  )
  {
    Row row(count);
    std::uint32_t state = 12345;
    for (double& value : row) {
      state = (state * 1664525u) + 1013904223u;
      value = static_cast<double>(state >> 8) / 16777216.0;
    }
    return row;
  }

  /**
   * A filtered read at this place, in texels (texel i has its middle at i), clamped at the ends.
   */
  [[nodiscard]] double Read(
    const Row& row,
    const double at
  )
  {
    const double place = std::clamp(at, 0.0, static_cast<double>(row.size() - 1));
    const auto left = static_cast<std::size_t>(std::floor(place));
    const std::size_t right = std::min(left + 1, row.size() - 1);
    const double part = place - static_cast<double>(left);
    return (row[left] * (1 - part)) + (row[right] * part);
  }

  /**
   * frame.fx's TBlurHorizontal along a row.
   */
  [[nodiscard]] Row FrameBlur(
    const Row& row
  )
  {
    Row blurred(row.size());
    for (std::size_t at = 0; at < row.size(); ++at) {
      for (int texel = -3; texel <= 3; ++texel) {
        blurred[at] += moho::glass::kFrameBlurWeights[static_cast<std::size_t>(std::abs(texel))] *
          Read(row, static_cast<double>(at) + texel);
      }
    }
    return blurred;
  }
} // namespace

TEST(
  GlassBlur,
  OnePassIsFrameEffectsBlurTwice
)
{
  constexpr moho::glass::Reads kReads = moho::glass::BlurReads();
  const Row row = Noise(80);
  const Row twice = FrameBlur(FrameBlur(row));
  // Away from the ends, which each pass clamps on its own.
  for (std::size_t at = 6; at + 6 < row.size(); ++at) {
    const auto place = static_cast<double>(at);
    double sum = kReads.middle * Read(row, place);
    for (std::size_t read = 0; read < kReads.offset.size(); ++read) {
      sum += kReads.weight[read] * (Read(row, place - kReads.offset[read]) + Read(row, place + kReads.offset[read]));
    }
    EXPECT_NEAR(sum, twice[at], 1e-12) << at;
  }
}

TEST(
  GlassBlur,
  FourFilteredReadsAreTwoHalvings
)
{
  const Row row = Noise(64);
  for (std::size_t at = 0; at < row.size() / 4; ++at) {
    const auto halved = [&row](const std::size_t half) {
      return (row[2 * half] + row[(2 * half) + 1]) / 2;
    };
    // The quarter's pixel lies in the middle of its four; the reads are one of the screen's pixels beside it.
    const double middle = (4 * static_cast<double>(at)) + 1.5;
    EXPECT_NEAR(
      (Read(row, middle - 1) + Read(row, middle + 1)) / 2, (halved(2 * at) + halved((2 * at) + 1)) / 2, 1e-12
    );
  }
}

/**
 * ui_GlassFromWorld: the world's own picture lies in the top left of its target, and what is beside it is no part of
 * it.
 */
TEST(
  GlassBlur,
  APartIsReadLikeAPictureOfItsOwn
)
{
  constexpr int kPart = 41;
  constexpr int kFull = 64;
  constexpr int kHead = 100;
  constexpr int kQuarter = kHead / 4;
  const Row own = Noise(kPart);
  Row target = own;
  target.resize(kFull, 1.0e6);
  // GlassQuarterPS along a row.
  const auto quarter = [](const Row& row, const moho::glass::PicturePart& part, const int pixel) {
    const double at = (pixel + 0.5) / kQuarter * part.share[0];
    const double beside = part.share[0] / kHead;
    const auto read = [&](const double place) {
      return Read(row, (std::min(place, static_cast<double>(part.last[0])) * static_cast<double>(row.size())) - 0.5);
    };
    return (read(at - beside) + read(at + beside)) / 2;
  };
  constexpr moho::glass::PicturePart kTopLeft = moho::glass::TopLeftPart(kPart, 1, kFull, 1);
  for (int pixel = 0; pixel < kQuarter; ++pixel) {
    EXPECT_NEAR(quarter(target, kTopLeft, pixel), quarter(own, {}, pixel), 1e-4) << pixel;
  }
}

#if SCFA_PLATFORM_WINDOWS
TEST(
  GlassBlur,
  TheProgramsCompile
)
{
  const auto compiles = [](const char* const entry, const char* const target) {
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    const HRESULT result = ::D3DCompile(
      moho::glass::kGlassSource,
      sizeof(moho::glass::kGlassSource) - 1,
      nullptr,
      nullptr,
      nullptr,
      entry,
      target,
      D3DCOMPILE_WARNINGS_ARE_ERRORS,
      0,
      &code,
      &errors
    );
    EXPECT_TRUE(SUCCEEDED(result)) << entry << ": "
                                   << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
  };
  compiles("GlassVS", "vs_5_0");
  compiles("GlassQuarterPS", "ps_5_0");
  compiles("GlassBlurPS", "ps_5_0");
}
#endif
