// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/TeamColourMask.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>

/**
 * Pure bytes: a test builds this file alone.
 */
namespace moho::teamcolour
{
  namespace
  {
    constexpr std::size_t kHeaderBytes = 128U; // the magic number and the header
    constexpr std::size_t kHeightAt = 12U;
    constexpr std::size_t kWidthAt = 16U;
    constexpr std::size_t kFourCcAt = 84U;
    constexpr std::size_t kBitCountAt = 88U;
    constexpr std::size_t kAlphaBitsAt = 104U;
    constexpr std::uint32_t kLargestSide = 16384U;
    constexpr std::size_t kBlockBytes = 16U;

    [[nodiscard]] constexpr std::uint32_t FourCc(
      const char (&text)[5]
    ) noexcept
    {
      return static_cast<std::uint32_t>(text[0]) | (static_cast<std::uint32_t>(text[1]) << 8U) |
        (static_cast<std::uint32_t>(text[2]) << 16U) | (static_cast<std::uint32_t>(text[3]) << 24U);
    }

    [[nodiscard]] std::uint32_t Word(
      const std::span<const std::byte> bytes,
      const std::size_t at
    ) noexcept
    {
      std::uint32_t value = 0U;
      std::memcpy(&value, bytes.data() + at, sizeof(value));
      return value;
    }

    [[nodiscard]] bool AllZero(
      const std::span<const std::byte> bytes
    ) noexcept
    {
      return std::ranges::all_of(bytes, [](const std::byte value) {
        return value == std::byte{0};
      });
    }

    /**
     * Whether pick `pick` of a DXT5 alpha block with these two end values is 0.
     */
    [[nodiscard]] constexpr bool PickIsZero(
      const unsigned first,
      const unsigned second,
      const unsigned pick
    ) noexcept
    {
      if (pick == 0U) {
        return first == 0U;
      }
      if (pick == 1U) {
        return second == 0U;
      }
      // With the first end value not above the second, picks 6 and 7 are a fixed 0 and 255.
      if (first <= second && pick >= 6U) {
        return pick == 6U;
      }
      return first == 0U && second == 0U; // a mix of the two
    }

    /**
     * Whether a DXT5 alpha block, two end values and sixteen 3-bit picks between them, is 0 at every pixel.
     */
    [[nodiscard]] bool InterpolatedBlockEmpty(
      const std::span<const std::byte> block
    ) noexcept
    {
      const auto first = std::to_integer<unsigned>(block[0]);
      const auto second = std::to_integer<unsigned>(block[1]);
      std::uint64_t picks = 0U;
      for (std::size_t index = 0U; index < 6U; ++index) {
        picks |= std::to_integer<std::uint64_t>(block[2U + index]) << (8U * index);
      }
      for (unsigned pixel = 0U; pixel < 16U; ++pixel, picks >>= 3U) {
        if (!PickIsZero(first, second, static_cast<unsigned>(picks & 7U))) {
          return false;
        }
      }
      return true;
    }
  } // namespace

  Mask ReadMask(
    const std::span<const std::byte> dds
  ) noexcept
  {
    if (dds.size() < kHeaderBytes || Word(dds, 0U) != FourCc("DDS ")) {
      return Mask::Unknown;
    }
    const std::uint32_t height = Word(dds, kHeightAt);
    const std::uint32_t width = Word(dds, kWidthAt);
    if (width == 0U || height == 0U || width > kLargestSide || height > kLargestSide) {
      return Mask::Unknown;
    }
    const std::span<const std::byte> pixels = dds.subspan(kHeaderBytes);
    const std::uint32_t format = Word(dds, kFourCcAt);

    const bool plainAlpha = format == FourCc("DXT2") || format == FourCc("DXT3");
    if (plainAlpha || format == FourCc("DXT4") || format == FourCc("DXT5")) {
      const std::size_t blocks = static_cast<std::size_t>((width + 3U) / 4U) * ((height + 3U) / 4U);
      if (pixels.size() / kBlockBytes < blocks) {
        return Mask::Unknown;
      }
      for (std::size_t block = 0U; block < blocks; ++block) {
        const std::span<const std::byte> alpha = pixels.subspan(block * kBlockBytes, 8U);
        if (!(plainAlpha ? AllZero(alpha) : InterpolatedBlockEmpty(alpha))) {
          return Mask::Painted;
        }
      }
      return Mask::Empty;
    }

    if (format == 0U && Word(dds, kBitCountAt) == 32U && Word(dds, kAlphaBitsAt) == 0xFF000000U) {
      const std::size_t count = static_cast<std::size_t>(width) * height;
      if (pixels.size() / 4U < count) {
        return Mask::Unknown;
      }
      for (std::size_t pixel = 0U; pixel < count; ++pixel) {
        if (pixels[pixel * 4U + 3U] != std::byte{0}) {
          return Mask::Painted;
        }
      }
      return Mask::Empty;
    }
    return Mask::Unknown;
  }

  MaskTexture ShaderMaskTexture(
    const std::string_view shader
  ) noexcept
  {
    // The Build shaders draw a unit under construction with the finished unit's models and textures.
    if (shader == "Seraphim" || shader == "SeraphimNavy" || shader == "SeraphimBuild") {
      return MaskTexture::Albedo;
    }
    constexpr std::string_view kSpecTeam[]{
      "Unit",
      "Insect",
      "Aeon",
      "AeonCZAR",
      "AeonNavy",
      "UEFNavy",
      "CybranNavy",
      "UEFBuild",
      "CybranBuild",
      "AeonBuild",
      "AeonBuildNoAnimation"
    };
    return std::ranges::find(kSpecTeam, shader) != std::end(kSpecTeam) ? MaskTexture::SpecTeam : MaskTexture::None;
  }
} // namespace moho::teamcolour
