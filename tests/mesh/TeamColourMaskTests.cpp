// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <vector>

#include <gtest/gtest.h>

#include "moho/mesh/TeamColourMask.h"

namespace
{
  using moho::teamcolour::Mask;
  using moho::teamcolour::ReadMask;
  using moho::teamcolour::MaskTexture;
  using moho::teamcolour::ShaderMaskTexture;

  using Block = std::array<std::uint8_t, 16>;

  void Put(
    std::vector<std::byte>& file,
    const std::size_t at,
    const std::uint32_t value
  )
  {
    std::memcpy(file.data() + at, &value, sizeof(value));
  }

  [[nodiscard]] std::vector<std::byte> Header(
    const std::uint32_t width,
    const std::uint32_t height,
    const char* const format
  )
  {
    std::vector<std::byte> file(128U);
    std::memcpy(file.data(), "DDS ", 4U);
    Put(file, 12U, height);
    Put(file, 16U, width);
    if (format != nullptr) {
      std::memcpy(file.data() + 84U, format, 4U);
    }
    return file;
  }

  [[nodiscard]] std::vector<std::byte> Blocks(
    const std::uint32_t width,
    const std::uint32_t height,
    const char* const format,
    const std::initializer_list<Block> blocks
  )
  {
    std::vector<std::byte> file = Header(width, height, format);
    for (const Block& block : blocks) {
      const auto bytes = std::as_bytes(std::span(block));
      file.insert(file.end(), bytes.begin(), bytes.end());
    }
    return file;
  }

  /**
   * The colour half is painted in every block, so a test fails if it is taken for alpha.
   */
  constexpr Block kNoAlpha{0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255};

  [[nodiscard]] Block Interpolated(
    const std::uint8_t first,
    const std::uint8_t second,
    const unsigned pick
  )
  {
    Block block = kNoAlpha;
    block[0] = first;
    block[1] = second;
    std::uint64_t picks = 0U;
    for (unsigned pixel = 0U; pixel < 16U; ++pixel) {
      picks |= static_cast<std::uint64_t>(pick) << (3U * pixel);
    }
    for (unsigned index = 0U; index < 6U; ++index) {
      block[2U + index] = static_cast<std::uint8_t>(picks >> (8U * index));
    }
    return block;
  }

  TEST(
    TeamColourMask,
    ExplicitAlpha
  )
  {
    Block onePixel = kNoAlpha;
    onePixel[7] = 0x10;
    EXPECT_EQ(ReadMask(Blocks(8, 4, "DXT3", {kNoAlpha, kNoAlpha})), Mask::Empty);
    EXPECT_EQ(ReadMask(Blocks(8, 4, "DXT3", {kNoAlpha, onePixel})), Mask::Painted);
    EXPECT_EQ(ReadMask(Blocks(8, 4, "DXT2", {kNoAlpha, onePixel})), Mask::Painted);
  }

  TEST(
    TeamColourMask,
    SmallerPicturesAreNotRead
  )
  {
    Block onePixel = kNoAlpha;
    onePixel[0] = 0xFF;
    EXPECT_EQ(ReadMask(Blocks(4, 4, "DXT3", {kNoAlpha, onePixel})), Mask::Empty);
  }

  TEST(
    TeamColourMask,
    InterpolatedAlpha
  )
  {
    const auto mask = [](const std::uint8_t first, const std::uint8_t second, const unsigned pick) {
      return ReadMask(Blocks(4, 4, "DXT5", {Interpolated(first, second, pick)}));
    };
    for (unsigned pick = 0U; pick < 7U; ++pick) {
      EXPECT_EQ(mask(0, 0, pick), Mask::Empty) << pick;
    }
    EXPECT_EQ(mask(0, 0, 7), Mask::Painted); // pick 7 of a six-value block is full alpha
    EXPECT_EQ(mask(0, 255, 0), Mask::Empty);
    EXPECT_EQ(mask(0, 255, 1), Mask::Painted);
    EXPECT_EQ(mask(0, 255, 2), Mask::Painted);
    EXPECT_EQ(mask(0, 255, 6), Mask::Empty);
    EXPECT_EQ(mask(255, 0, 0), Mask::Painted);
    EXPECT_EQ(mask(255, 0, 1), Mask::Empty);
    EXPECT_EQ(mask(255, 0, 6), Mask::Painted); // an eight-value block has no fixed picks
    EXPECT_EQ(mask(255, 0, 7), Mask::Painted);
  }

  TEST(
    TeamColourMask,
    PlainColour
  )
  {
    std::vector<std::byte> file = Header(2, 1, nullptr);
    Put(file, 88U, 32U);
    Put(file, 104U, 0xFF000000U);
    file.resize(136U, std::byte{0xFF});
    file[131] = std::byte{0};
    file[135] = std::byte{0};
    EXPECT_EQ(ReadMask(file), Mask::Empty);
    file[135] = std::byte{1};
    EXPECT_EQ(ReadMask(file), Mask::Painted);
    Put(file, 104U, 0U); // no alpha channel
    EXPECT_EQ(ReadMask(file), Mask::Unknown);
  }

  TEST(
    TeamColourMask,
    FilesItCannotRead
  )
  {
    EXPECT_EQ(ReadMask({}), Mask::Unknown);
    EXPECT_EQ(ReadMask(std::vector<std::byte>(300U)), Mask::Unknown);
    EXPECT_EQ(ReadMask(Blocks(4, 4, "DXT1", {kNoAlpha})), Mask::Unknown);
    EXPECT_EQ(ReadMask(Blocks(8, 8, "DXT3", {kNoAlpha})), Mask::Unknown); // cut short
    EXPECT_EQ(ReadMask(Blocks(0, 4, "DXT3", {kNoAlpha})), Mask::Unknown);
    EXPECT_EQ(ReadMask(Blocks(0xFFFFFFFFU, 0xFFFFFFFFU, "DXT5", {kNoAlpha})), Mask::Unknown);
  }

  TEST(
    TeamColourMask,
    Shaders
  )
  {
    for (const char* const shader :
         {"Unit",
          "Insect",
          "Aeon",
          "AeonCZAR",
          "AeonNavy",
          "UEFNavy",
          "CybranNavy",
          "UEFBuild",
          "CybranBuild",
          "AeonBuild",
          "AeonBuildNoAnimation"}) {
      EXPECT_EQ(ShaderMaskTexture(shader), MaskTexture::SpecTeam) << shader;
    }
    EXPECT_EQ(ShaderMaskTexture("Seraphim"), MaskTexture::Albedo);
    EXPECT_EQ(ShaderMaskTexture("SeraphimNavy"), MaskTexture::Albedo);
    EXPECT_EQ(ShaderMaskTexture("SeraphimBuild"), MaskTexture::Albedo);
    // Trees, rocks, wrecks and effects keep their far models.
    for (const char* const shader :
         {"", "Wreckage", "NormalMappedAlpha", "NormalMappedTerrain", "Metal", "UEFBuildCube", "AeonBuildPuddle"}) {
      EXPECT_EQ(ShaderMaskTexture(shader), MaskTexture::None) << shader;
    }
  }
} // namespace
