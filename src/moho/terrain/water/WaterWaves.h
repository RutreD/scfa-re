// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>

/**
 * Added in our engine implementation.
 *
 * The waves of the sea, drawn from a seed: headings, lengths, phases and heights. They are drawn here, once, and go to
 * the wave programs as constants (WaterSimulation.cpp, and the headless lab in tools/watersimlab). Drawn in the shader
 * they came from a hash that depends on how the driver rounds, so a program compiled anew showed another sea, and
 * every pixel drew all of them again.
 */
namespace moho::water
{
  /**
   * A random number, 0 to 1, for a place that is a multiple of 0.1.
   */
  inline float WaterHash(
    const float x,
    const float y
  )
  {
    std::uint32_t a = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(x * 10.0f + 0.5f)));
    std::uint32_t b = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(y * 10.0f + 0.5f)));
    a = a * 1664525U + 1013904223U;
    b = b * 1664525U + 1013904223U;
    a += b * 1664525U;
    b += a * 1664525U;
    a ^= a >> 16U;
    b ^= b >> 16U;
    a += b * 1664525U;
    b += a * 1664525U;
    b ^= b >> 16U;
    return static_cast<float>(b >> 8U) * (1.0f / 16777216.0f);
  }

  /**
   * The angle the wind blows along, for the sea of a seed.
   */
  inline float WindAngle(
    const float seed
  )
  {
    return 6.2832f * WaterHash(seed, 91.7f);
  }

  /**
   * As the wave programs' constants hold it.
   */
  struct WaveTable
  {
    static constexpr int kShoreWaves = 10;
    static constexpr int kSwellWaves = 6;

    float wind[4];                    // its direction x, z
    float shoreWaves[kShoreWaves][4]; // direction x, z times the wave number, angular speed, phase
    float shoreHeights[12];           // of each of them
    float swellWaves[kSwellWaves][4]; // direction x, z, angular speed, phase
  };
  static_assert(sizeof(WaveTable) == 20U * 16U); // the constant block of the shaders

  // the wave lengths of the swell, as kOceanLength of the shader has them
  constexpr float kSwellLengths[WaveTable::kSwellWaves] = {58.0f, 37.0f, 24.0f, 16.0f, 10.5f, 7.0f};

  /**
   * The highest the swell gets at full size: each wave 0.020 of its length, its sets up to 1.7 and its crest 1.12.
   */
  constexpr float SwellHeight()
  {
    float height = 0.0f;
    for (const float length : kSwellLengths) {
      height += 0.020f * length * 1.7f * 1.12f;
    }
    return height;
  }

  inline WaveTable MakeWaveTable(
    const float seed
  )
  {
    constexpr float kTurn = 6.2832f;
    constexpr float kDeepWater = 3.2f; // the angular speed squared per wave number: about 3.5 units a second at 24
    WaveTable table{};
    const float wind = WindAngle(seed);
    table.wind[0] = std::cos(wind);
    table.wind[1] = std::sin(wind);
    for (int i = 0; i < WaveTable::kShoreWaves; ++i) {
      const auto n = static_cast<float>(i);
      const float heading = wind + (WaterHash(seed + 13.1f, n * 5.3f + 1.0f) - 0.5f) * 3.2f;
      const float drawn = WaterHash(seed + 29.9f, n * 7.1f + 2.0f);
      const float length = 8.0f + 52.0f * drawn * drawn; // many short waves, a few long ones
      const float k = kTurn / length;
      table.shoreWaves[i][0] = k * std::cos(heading);
      table.shoreWaves[i][1] = k * std::sin(heading);
      table.shoreWaves[i][2] = std::sqrt(kDeepWater * k);
      table.shoreWaves[i][3] = kTurn * WaterHash(seed + 41.3f, n * 3.9f + 3.0f);
      table.shoreHeights[i] =
        0.052f * std::pow(length / 24.0f, 0.8f) * (0.55f + 0.9f * WaterHash(seed + 53.7f, n * 2.3f + 4.0f));
    }
    for (int i = 0; i < WaveTable::kSwellWaves; ++i) {
      const auto n = static_cast<float>(i);
      const float heading = wind + (WaterHash(seed + 5.1f, n * 3.7f + 1.0f) - 0.5f) * 1.5f;
      table.swellWaves[i][0] = std::cos(heading);
      table.swellWaves[i][1] = std::sin(heading);
      table.swellWaves[i][2] = std::sqrt(kDeepWater * kTurn / kSwellLengths[i]);
      table.swellWaves[i][3] = kTurn * WaterHash(seed + 9.9f, n * 5.3f + 2.0f);
    }
    return table;
  }
} // namespace moho::water
