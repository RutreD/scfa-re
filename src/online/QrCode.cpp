// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see QrCode.h.
#include "online/QrCode.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>

namespace
{
  /**
   * A version's blocks at level M: error correction codewords per block, then each group's blocks and their data.
   */
  struct Blocks
  {
    int ecPerBlock;
    int blocks1;
    int data1;
    int blocks2;
    int data2;

    [[nodiscard]] int DataCodewords() const
    {
      return blocks1 * data1 + blocks2 * data2;
    }
  };

  /**
   * ISO/IEC 18004 table 9, level M, by version.
   */
  constexpr std::array<Blocks, 10> kLevelM = {{
    {0, 0, 0, 0, 0},
    {10, 1, 16, 0, 0},
    {16, 1, 28, 0, 0},
    {26, 1, 44, 0, 0},
    {18, 2, 32, 0, 0},
    {24, 2, 43, 0, 0},
    {16, 4, 27, 0, 0},
    {18, 4, 31, 0, 0},
    {22, 2, 38, 2, 39},
    {22, 3, 36, 2, 37},
  }};
  constexpr int kMaxVersion = 9;
  /**
   * Annex E: the alignment patterns' centres on each axis, version / 7 + 2 of them from version 2 on.
   */
  constexpr std::array<std::array<int, 3>, 10> kAlignment = {{
    {},
    {},
    {6, 18},
    {6, 22},
    {6, 26},
    {6, 30},
    {6, 34},
    {6, 22, 38},
    {6, 24, 42},
    {6, 26, 46},
  }};

  struct Grid
  {
    int size;
    std::vector<std::uint8_t> dark;
    /**
     * The finders, timing, alignment, format and version modules: no data goes there and no mask touches them.
     */
    std::vector<std::uint8_t> function;

    [[nodiscard]] std::size_t At(
      const int x,
      const int y
    ) const
    {
      return static_cast<std::size_t>(y) * size + x;
    }

    void Set(
      const int x,
      const int y,
      const bool on
    )
    {
      dark[At(x, y)] = on ? 1 : 0;
      function[At(x, y)] = 1;
    }
  };

  bool Bit(
    const long value,
    const int index
  )
  {
    return ((value >> index) & 1) != 0;
  }

  void DrawFinder(
    Grid& grid,
    const int cx,
    const int cy
  )
  {
    // The 7x7 pattern with its light separator, cut where it meets the code's edge.
    for (int dy = -4; dy <= 4; ++dy) {
      for (int dx = -4; dx <= 4; ++dx) {
        const int x = cx + dx;
        const int y = cy + dy;
        if (x >= 0 && x < grid.size && y >= 0 && y < grid.size) {
          const int ring = std::max(std::abs(dx), std::abs(dy));
          grid.Set(x, y, ring != 2 && ring != 4);
        }
      }
    }
  }

  void DrawAlignment(
    Grid& grid,
    const int cx,
    const int cy
  )
  {
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        grid.Set(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
      }
    }
  }

  /**
   * Level M (format bits 00) and `mask`, with their BCH code, in both copies; and the module that is always dark.
   */
  void DrawFormat(
    Grid& grid,
    const int mask
  )
  {
    const int data = mask;
    int remainder = data;
    for (int i = 0; i < 10; ++i) {
      remainder = (remainder << 1) ^ ((remainder >> 9) * 0x537);
    }
    const int bits = (data << 10 | remainder) ^ 0x5412;
    const int n = grid.size;
    for (int i = 0; i <= 5; ++i) {
      grid.Set(8, i, Bit(bits, i));
    }
    grid.Set(8, 7, Bit(bits, 6));
    grid.Set(8, 8, Bit(bits, 7));
    grid.Set(7, 8, Bit(bits, 8));
    for (int i = 9; i < 15; ++i) {
      grid.Set(14 - i, 8, Bit(bits, i));
    }
    for (int i = 0; i < 8; ++i) {
      grid.Set(n - 1 - i, 8, Bit(bits, i));
    }
    for (int i = 8; i < 15; ++i) {
      grid.Set(8, n - 15 + i, Bit(bits, i));
    }
    grid.Set(8, n - 8, true);
  }

  /**
   * From version 7 on: the version with its BCH code, in both corners beside the finders.
   */
  void DrawVersion(
    Grid& grid,
    const int version
  )
  {
    if (version < 7) {
      return;
    }
    int remainder = version;
    for (int i = 0; i < 12; ++i) {
      remainder = (remainder << 1) ^ ((remainder >> 11) * 0x1F25);
    }
    const long bits = static_cast<long>(version) << 12 | remainder;
    for (int i = 0; i < 18; ++i) {
      const int a = grid.size - 11 + i % 3;
      const int b = i / 3;
      grid.Set(a, b, Bit(bits, i));
      grid.Set(b, a, Bit(bits, i));
    }
  }

  void DrawFunctionPatterns(
    Grid& grid,
    const int version
  )
  {
    for (int i = 0; i < grid.size; ++i) {
      grid.Set(6, i, i % 2 == 0);
      grid.Set(i, 6, i % 2 == 0);
    }
    DrawFinder(grid, 3, 3);
    DrawFinder(grid, grid.size - 4, 3);
    DrawFinder(grid, 3, grid.size - 4);
    if (version >= 2) {
      const int count = version / 7 + 2;
      const auto& centres = kAlignment[static_cast<std::size_t>(version)];
      for (int i = 0; i < count; ++i) {
        for (int j = 0; j < count; ++j) {
          // Not on the three finders.
          if ((i == 0 && j == 0) || (i == 0 && j == count - 1) || (i == count - 1 && j == 0)) {
            continue;
          }
          DrawAlignment(grid, centres[static_cast<std::size_t>(i)], centres[static_cast<std::size_t>(j)]);
        }
      }
    }
    DrawFormat(grid, 0); // keeps the format's modules for the mask chosen later
    DrawVersion(grid, version);
  }

  /**
   * In GF(256) with the standard's polynomial x^8 + x^4 + x^3 + x^2 + 1.
   */
  std::uint8_t Multiply(
    const std::uint8_t x,
    const std::uint8_t y
  )
  {
    int z = 0;
    for (int i = 7; i >= 0; --i) {
      z = (z << 1) ^ ((z >> 7) * 0x11D);
      z ^= ((y >> i) & 1) * x;
    }
    return static_cast<std::uint8_t>(z);
  }

  /**
   * The Reed-Solomon generator polynomial of `degree`, its leading 1 left out, highest power first.
   */
  std::vector<std::uint8_t> Divisor(
    const int degree
  )
  {
    std::vector<std::uint8_t> result(static_cast<std::size_t>(degree));
    result.back() = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
      for (std::size_t j = 0; j < result.size(); ++j) {
        result[j] = Multiply(result[j], root);
        if (j + 1 < result.size()) {
          result[j] ^= result[j + 1];
        }
      }
      root = Multiply(root, 0x02);
    }
    return result;
  }

  /**
   * The error correction codewords of a block.
   */
  std::vector<std::uint8_t> Remainder(
    const std::vector<std::uint8_t>& data,
    const std::vector<std::uint8_t>& divisor
  )
  {
    std::vector<std::uint8_t> result(divisor.size());
    for (const std::uint8_t byte : data) {
      const auto factor = static_cast<std::uint8_t>(byte ^ result.front());
      result.erase(result.begin());
      result.push_back(0);
      for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] ^= Multiply(divisor[i], factor);
      }
    }
    return result;
  }

  /**
   * Byte mode's indicator and count, the text, the terminator and the pad codewords up to the version's data.
   */
  std::vector<std::uint8_t> DataCodewords(
    const std::string_view text,
    const Blocks& blocks
  )
  {
    const int capacityBits = blocks.DataCodewords() * 8;
    std::vector<std::uint8_t> bytes;
    int used = 0;
    const auto put = [&](const unsigned value, const int count) {
      for (int i = count - 1; i >= 0; --i) {
        if (used % 8 == 0) {
          bytes.push_back(0);
        }
        bytes.back() = static_cast<std::uint8_t>(bytes.back() | ((value >> i) & 1) << (7 - used % 8));
        ++used;
      }
    };
    put(0b0100, 4);
    put(static_cast<unsigned>(text.size()), 8); // 8 bits up to version 9
    for (const char c : text) {
      put(static_cast<unsigned char>(c), 8);
    }
    put(0, std::min(4, capacityBits - used));
    put(0, (8 - used % 8) % 8);
    for (std::uint8_t pad = 0xEC; static_cast<int>(bytes.size()) < blocks.DataCodewords(); pad ^= 0xEC ^ 0x11) {
      bytes.push_back(pad);
    }
    return bytes;
  }

  /**
   * The data split into the version's blocks, each with its error correction, interleaved as the code holds them.
   */
  std::vector<std::uint8_t> Interleaved(
    const std::vector<std::uint8_t>& data,
    const Blocks& blocks
  )
  {
    const std::vector<std::uint8_t> divisor = Divisor(blocks.ecPerBlock);
    std::vector<std::vector<std::uint8_t>> dataBlocks;
    std::vector<std::vector<std::uint8_t>> ecBlocks;
    std::size_t offset = 0;
    for (int b = 0; b < blocks.blocks1 + blocks.blocks2; ++b) {
      const auto length = static_cast<std::size_t>(b < blocks.blocks1 ? blocks.data1 : blocks.data2);
      dataBlocks.emplace_back(
        data.begin() + static_cast<std::ptrdiff_t>(offset), data.begin() + static_cast<std::ptrdiff_t>(offset + length)
      );
      ecBlocks.push_back(Remainder(dataBlocks.back(), divisor));
      offset += length;
    }
    std::vector<std::uint8_t> out;
    const auto longest = static_cast<std::size_t>(std::max(blocks.data1, blocks.data2));
    for (std::size_t i = 0; i < longest; ++i) {
      for (const auto& block : dataBlocks) {
        if (i < block.size()) {
          out.push_back(block[i]);
        }
      }
    }
    for (std::size_t i = 0; i < static_cast<std::size_t>(blocks.ecPerBlock); ++i) {
      for (const auto& block : ecBlocks) {
        out.push_back(block[i]);
      }
    }
    return out;
  }

  /**
   * The codewords' bits in the standard's zigzag: two columns at a time from the right, up and down in turn.
   */
  void DrawCodewords(
    Grid& grid,
    const std::vector<std::uint8_t>& codewords
  )
  {
    const int n = grid.size;
    std::size_t bit = 0;
    for (int right = n - 1; right >= 1; right -= 2) {
      if (right == 6) {
        right = 5; // the vertical timing pattern
      }
      for (int step = 0; step < n; ++step) {
        for (int j = 0; j < 2; ++j) {
          const int x = right - j;
          const bool upward = ((right + 1) & 2) == 0;
          const int y = upward ? n - 1 - step : step;
          // The remainder bits after the last codeword stay light.
          if (grid.function[grid.At(x, y)] == 0 && bit < codewords.size() * 8) {
            grid.dark[grid.At(x, y)] = (codewords[bit >> 3] >> (7 - (bit & 7))) & 1;
            ++bit;
          }
        }
      }
    }
  }

  bool Masked(
    const int mask,
    const int x,
    const int y
  )
  {
    switch (mask) {
    case 0:
      return (x + y) % 2 == 0;
    case 1:
      return y % 2 == 0;
    case 2:
      return x % 3 == 0;
    case 3:
      return (x + y) % 3 == 0;
    case 4:
      return (x / 3 + y / 2) % 2 == 0;
    case 5:
      return x * y % 2 + x * y % 3 == 0;
    case 6:
      return (x * y % 2 + x * y % 3) % 2 == 0;
    default:
      return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
  }

  /**
   * Flips the data modules `mask` covers; a second call undoes the first.
   */
  void ApplyMask(
    Grid& grid,
    const int mask
  )
  {
    for (int y = 0; y < grid.size; ++y) {
      for (int x = 0; x < grid.size; ++x) {
        if (grid.function[grid.At(x, y)] == 0 && Masked(mask, x, y)) {
          grid.dark[grid.At(x, y)] ^= 1;
        }
      }
    }
  }

  /**
   * The standard's penalty (section 7.8.3): long runs, 2x2 blocks, finder-like patterns, and dark share.
   */
  long Penalty(
    const Grid& grid
  )
  {
    const int n = grid.size;
    long penalty = 0;
    for (int line = 0; line < n; ++line) {
      for (int axis = 0; axis < 2; ++axis) {
        // Outside the code counts as light, as the quiet zone around it is.
        const auto at = [&](const int i) {
          if (i < 0 || i >= n) {
            return false;
          }
          return grid.dark[axis == 0 ? grid.At(i, line) : grid.At(line, i)] != 0;
        };
        int run = 1;
        for (int i = 1; i <= n; ++i) {
          if (i < n && at(i) == at(i - 1)) {
            ++run;
            continue;
          }
          if (run >= 5) {
            penalty += 3 + (run - 5);
          }
          run = 1;
        }
        // Dark, light, three dark, light, dark, with four light modules after it or before it.
        constexpr std::array<bool, 11> kAfter = {
          true, false, true, true, true, false, true, false, false, false, false
        };
        constexpr std::array<bool, 11> kBefore = {
          false, false, false, false, true, false, true, true, true, false, true
        };
        for (int start = -4; start < n; ++start) {
          bool after = true;
          bool before = true;
          for (int k = 0; k < 11; ++k) {
            const bool module = at(start + k);
            after = after && module == kAfter[static_cast<std::size_t>(k)];
            before = before && module == kBefore[static_cast<std::size_t>(k)];
          }
          penalty += (after ? 40 : 0) + (before ? 40 : 0);
        }
      }
    }
    long darkCount = 0;
    for (int y = 0; y < n; ++y) {
      for (int x = 0; x < n; ++x) {
        const std::uint8_t module = grid.dark[grid.At(x, y)];
        darkCount += module;
        if (
          x + 1 < n && y + 1 < n && module == grid.dark[grid.At(x + 1, y)] && module == grid.dark[grid.At(x, y + 1)] &&
          module == grid.dark[grid.At(x + 1, y + 1)]
        ) {
          penalty += 3;
        }
      }
    }
    // 10 for each 5 % the dark share is off a half, after the first.
    const long total = static_cast<long>(n) * n;
    penalty += ((std::abs(darkCount * 20 - total * 10) + total - 1) / total - 1) * 10;
    return penalty;
  }
} // namespace

std::expected<scfa::online::QrCode, std::string> scfa::online::EncodeQr(
  const std::string_view text,
  const int mask
)
{
  if (mask < -1 || mask > 7) {
    return std::unexpected("the mask " + std::to_string(mask) + " isn't one of 0 to 7");
  }
  int version = 1;
  // Byte mode's 4-bit indicator and 8-bit count before the text.
  while (version <= kMaxVersion &&
         12 + 8 * text.size() >
           static_cast<std::size_t>(kLevelM[static_cast<std::size_t>(version)].DataCodewords()) * 8) {
    ++version;
  }
  if (version > kMaxVersion) {
    return std::unexpected(
      std::to_string(text.size()) + " bytes don't fit a QR code (" + std::to_string(kQrMaxBytes) + " at most)"
    );
  }
  const Blocks& blocks = kLevelM[static_cast<std::size_t>(version)];
  const int size = 17 + 4 * version;
  Grid grid{
    size,
    std::vector<std::uint8_t>(static_cast<std::size_t>(size) * size),
    std::vector<std::uint8_t>(static_cast<std::size_t>(size) * size)
  };
  DrawFunctionPatterns(grid, version);
  DrawCodewords(grid, Interleaved(DataCodewords(text, blocks), blocks));
  int chosen = mask;
  if (chosen < 0) {
    long best = std::numeric_limits<long>::max();
    for (int candidate = 0; candidate < 8; ++candidate) {
      ApplyMask(grid, candidate);
      DrawFormat(grid, candidate);
      const long penalty = Penalty(grid);
      if (penalty < best) {
        best = penalty;
        chosen = candidate;
      }
      ApplyMask(grid, candidate);
    }
  }
  ApplyMask(grid, chosen);
  DrawFormat(grid, chosen);
  return QrCode{size, version, chosen, std::move(grid.dark)};
}
