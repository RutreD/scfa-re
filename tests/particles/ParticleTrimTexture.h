// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Particle textures for the tests of the trimmed particles (src/moho/particles/ParticleTrim.h): their levels, and the
// .dds file of them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "moho/render/lights/LightTexture.h"

namespace particle_trim
{
  using moho::lights::Rgba8Image;

  [[nodiscard]] inline Rgba8Image Image(
    const std::uint32_t width,
    const std::uint32_t height
  )
  {
    Rgba8Image image;
    image.width = width;
    image.height = height;
    image.rgba.assign(std::size_t{4} * width * height, 0U);
    return image;
  }

  inline void Set(
    Rgba8Image& image,
    const std::uint32_t x,
    const std::uint32_t y,
    const std::initializer_list<int> rgba
  )
  {
    std::transform(rgba.begin(), rgba.end(), &image.rgba[(std::size_t{y} * image.width + x) * 4U], [](const int value) {
      return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
    });
  }

  /**
   * All levels of `image`, each the mean of the one before, rounded as a texture tool does.
   */
  [[nodiscard]] inline std::vector<Rgba8Image> Levels(
    Rgba8Image image
  )
  {
    std::vector<Rgba8Image> levels{std::move(image)};
    while (levels.back().width > 1U || levels.back().height > 1U) {
      const Rgba8Image& from = levels.back();
      Rgba8Image to = Image(std::max(1U, from.width / 2U), std::max(1U, from.height / 2U));
      for (std::uint32_t y = 0U; y < to.height; ++y) {
        for (std::uint32_t x = 0U; x < to.width; ++x) {
          for (std::size_t channel = 0U; channel < 4U; ++channel) {
            int sum = 2;
            for (std::uint32_t part = 0U; part < 4U; ++part) {
              const std::uint32_t column = std::min(2U * x + part % 2U, from.width - 1U);
              const std::uint32_t row = std::min(2U * y + part / 2U, from.height - 1U);
              sum += from.rgba[(std::size_t{row} * from.width + column) * 4U + channel];
            }
            to.rgba[(std::size_t{y} * to.width + x) * 4U + channel] = static_cast<std::uint8_t>(sum / 4);
          }
        }
      }
      levels.push_back(std::move(to));
    }
    return levels;
  }

  /**
   * The levels as a .dds file without compression.
   */
  [[nodiscard]] inline std::vector<std::uint8_t> DdsOf(
    const std::vector<Rgba8Image>& levels
  )
  {
    std::vector<std::uint8_t> file(128U, 0U);
    const auto put = [&file](const std::size_t at, const std::uint32_t value) {
      for (std::size_t byte = 0U; byte < 4U; ++byte) {
        file[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
      }
    };
    put(0U, 0x20534444U);
    put(4U, 124U);
    put(8U, 0x21007U);
    put(12U, levels.front().height);
    put(16U, levels.front().width);
    put(28U, static_cast<std::uint32_t>(levels.size()));
    put(76U, 32U);
    put(80U, 0x41U);
    put(88U, 32U);
    put(92U, 0x000000FFU); // red first, as the levels have it
    put(96U, 0x0000FF00U);
    put(100U, 0x00FF0000U);
    put(104U, 0xFF000000U);
    put(108U, 0x401008U);
    for (const Rgba8Image& level : levels) {
      file.insert(file.end(), level.rgba.begin(), level.rgba.end());
    }
    return file;
  }
} // namespace particle_trim
