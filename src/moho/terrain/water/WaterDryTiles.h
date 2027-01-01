// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace moho::water
{
  /**
   * Added in our engine implementation: which 8 x 8 cell tiles of the wave simulation's window a step can leave out. A
   * tile that is land all over holds the same value in every step, so once both state buffers have it, it stays there.
   * The picture made of a buffer is nothing where the land has land around it, so those tiles stay as they are too.
   */
  class WaterDryTiles
  {
  public:
    static constexpr int kSide = 128; // tiles across the window
    static constexpr int kUnits = 4;  // world units across a tile

    /**
     * One bit a tile of the wrapped window, as SimCS reads them: row by row, four words to a row.
     */
    using Bits = std::array<std::uint32_t, kSide * kSide / 32>;

    /**
     * Forgets what the buffers hold: they are new, or something wrote them in another way.
     */
    void Reset()
    {
      mTiles.fill(Tile{});
      mSettled = false;
      mLand = {};
      mPlain = {};
    }

    /**
     * Whether `bits` names every tile.
     */
    [[nodiscard]] static bool All(
      const Bits& bits
    )
    {
      return std::all_of(bits.begin(), bits.end(), [](const std::uint32_t word) {
        return word == ~0U;
      });
    }

    /**
     * Whether buffer `source` holds land and nothing else.
     */
    [[nodiscard]] bool AllLand(
      const std::uint32_t source
    ) const
    {
      return All(mLand[source & 1U]);
    }

    /**
     * The tiles a picture made of buffer `source`, laid out as it is, leaves out: land with land on all four sides
     * (each texel reads its neighbours) that the picture shows already. It counts the others as drawn.
     */
    [[nodiscard]] Bits Picture(
      const std::uint32_t source
    )
    {
      const Bits& land = mLand[source & 1U];
      Bits skip{};
      constexpr int kWords = kSide / 32;
      for (int row = 0; row < kSide; ++row) {
        const std::uint32_t* const own = &land[static_cast<std::size_t>(row * kWords)];
        const std::uint32_t* const above = &land[static_cast<std::size_t>((row + kSide - 1) % kSide * kWords)];
        const std::uint32_t* const below = &land[static_cast<std::size_t>((row + 1) % kSide * kWords)];
        for (int word = 0; word < kWords; ++word) {
          const std::uint32_t before = (own[word] << 1U) | (own[(word + kWords - 1) % kWords] >> 31U);
          const std::uint32_t after = (own[word] >> 1U) | (own[(word + 1) % kWords] << 31U);
          const std::uint32_t plain = own[word] & above[word] & below[word] & before & after;
          std::uint32_t& shown = mPlain[static_cast<std::size_t>(row * kWords + word)];
          skip[static_cast<std::size_t>(row * kWords + word)] = plain & shown;
          shown = plain;
        }
      }
      return skip;
    }

    /**
     * The picture was drawn in another way.
     */
    void ResetPicture()
    {
      mPlain = {};
    }

    /**
     * Looks every tile up again: the heights or the water level changed.
     */
    template <class RawAt>
    void Rebuild(
      const RawAt& rawAt,
      const int width,
      const int height,
      const float level
    )
    {
      mSettled = false;
      for (Tile& tile : mTiles) {
        const bool dry = tile.known && IsDry(rawAt, width, height, level, tile.x, tile.z);
        if (dry != tile.dry) {
          tile.dry = dry;
          tile.held = 0U;
        }
      }
    }

    /**
     * The tiles a step that writes buffer `target` (0 or 1) leaves out, for a window whose first tile is `originX`,
     * `originZ` (in tiles of the world); it counts the others as written. `fresh` says `rawAt` gives the heights the
     * GPU has; without it the tiles that come in now are only written.
     */
    template <class RawAt>
    [[nodiscard]] Bits Step(
      const RawAt& rawAt,
      const int width,
      const int height,
      const float level,
      const int originX,
      const int originZ,
      const std::uint32_t target,
      const bool fresh
    )
    {
      if (mSettled && originX == mOriginX && originZ == mOriginZ) {
        return mSkip; // every step at this place leaves the same tiles out
      }
      mOriginX = originX;
      mOriginZ = originZ;
      mSettled = true;
      mSkip = {};
      mLand = {};
      const auto held = static_cast<std::uint8_t>(1U << (target & 1U));
      for (int row = 0; row < kSide; ++row) {
        const int z = originZ + Wrapped(row - originZ);
        for (int column = 0; column < kSide; ++column) {
          const int x = originX + Wrapped(column - originX);
          const int at = row * kSide + column;
          Tile& tile = mTiles[static_cast<std::size_t>(at)];
          if (!tile.known || tile.x != x || tile.z != z) {
            tile = Tile{x, z, fresh, fresh && IsDry(rawAt, width, height, level, x, z), 0U};
          }
          if (tile.dry && (tile.held & held) != 0U) {
            mSkip[static_cast<std::size_t>(at / 32)] |= 1U << (at % 32);
          }
          mSettled = mSettled && tile.known && (!tile.dry || tile.held == 3U);
          tile.held |= held;
          for (std::uint32_t buffer = 0U; tile.dry && buffer < 2U; ++buffer) {
            mLand[buffer][static_cast<std::size_t>(at / 32)] |= ((tile.held >> buffer) & 1U) << (at % 32);
          }
        }
      }
      return mSkip;
    }

  private:
    struct Tile
    {
      int x = 0;
      int z = 0;
      bool known = false;
      bool dry = false;
      std::uint8_t held = 0U; // the buffers that hold it, a bit each
    };

    [[nodiscard]] static constexpr int Wrapped(
      const int tile
    )
    {
      return ((tile % kSide) + kSide) % kSide;
    }

    /**
     * Whether all height samples the cells of a tile lie between are above the water, by more than the shader's
     * blending can lose.
     */
    template <class RawAt>
    [[nodiscard]] static bool IsDry(
      const RawAt& rawAt,
      const int width,
      const int height,
      const float level,
      const int x,
      const int z
    )
    {
      for (int j = 0; j <= kUnits; ++j) {
        const int row = std::clamp(z * kUnits + j, 0, height - 1);
        for (int i = 0; i <= kUnits; ++i) {
          if (static_cast<float>(rawAt(std::clamp(x * kUnits + i, 0, width - 1), row)) <= level + 1.0f) {
            return false;
          }
        }
      }
      return true;
    }

    std::array<Tile, static_cast<std::size_t>(kSide) * kSide> mTiles{};
    Bits mSkip{};
    std::array<Bits, 2> mLand{}; // what each buffer holds since the last step: the tiles that are land all over
    Bits mPlain{};               // the tiles of the picture that show nothing
    int mOriginX = 0;
    int mOriginZ = 0;
    bool mSettled = false; // both buffers hold all dry tiles of the window
  };
} // namespace moho::water
