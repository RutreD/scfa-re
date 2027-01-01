// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's QR codes (src/online/QrCode.h): the expected matrices are those of the Python library qrcode 8.2 for
// the same bytes, version, level M and mask, which decoders read back.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "online/QrCode.h"

namespace
{
  using scfa::online::EncodeQr;
  using scfa::online::QrCode;

  std::vector<std::string> Rows(
    const QrCode& code
  )
  {
    std::vector<std::string> rows;
    for (int y = 0; y < code.size; ++y) {
      std::string row;
      for (int x = 0; x < code.size; ++x) {
        row += code.Dark(x, y) ? '#' : '.';
      }
      rows.push_back(row);
    }
    return rows;
  }

  /**
   * 'http://198.51.100.200:53318/?pin=482913': version 3, mask 2.
   */
  const std::vector<std::string> kShareUrl = {
    "#######..#..###....#..#######", "#.....#..#.#...#......#.....#", "#.###.#.#.###.#....#..#.###.#",
    "#.###.#.###..#.######.#.###.#", "#.###.#.#.#.#.#....#..#.###.#", "#.....#.####...#.##...#.....#",
    "#######.#.#.#.#.#.#.#.#######", "........#...#.##.............", "#.#####...####..###.#.#####..",
    "...##...#..#..#....#..#.#...#", ".######.##...#.#.##..#.##....", "#.####....#...###......##..#.",
    "......#..#.##..####.##.#.##..", ".#####..#.##.#.....#.##.#.#.#", "###...#####..####.#...#...#..",
    "###....##.##.#.##..#.###...#.", "#..####.......#.###.##....#..", "#....#..###.#....#.#..#.###.#",
    "#..########.#..#..#..#..###..", "#..#.....#..#.#.#.###......#.", "#.#..####.###....########.###",
    "........#..####.###.#...#####", "#######..###.#####.##.#.###..", "#.....#.#.####.#....#...#...#",
    "#.###.#.##.#..#..##.#######..", "#.###.#.#...#...##...#.#...##", "#.###.#.#.##.#.#.#....#.##.#.",
    "#.....#..#.#...#...###.##..#.", "#######.#..#...###...#...##..",
  };
  /**
   * 'http://198.51.100.200:53318/?pin=482913&name=PCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPCPC':
   * version 7, mask 5.
   */
  const std::vector<std::string> kVersion7 = {
    "#######....#......#.###...#..###....#.#######", "#.....#.##..#####.#####.##...#.###.#..#.....#",
    "#.###.#.######..#.#....#.###.#...#.#..#.###.#", "#.###.#.#.####..####.##.#..#######.##.#.###.#",
    "#.###.#..###...##.#.########.##..####.#.###.#", "#.....#..###...##.#.#...#....##..#....#.....#",
    "#######.#.#.#.#.#.#.#.#.#.#.#.#.#.#.#.#######", "........#...####.####...#..##.##..#.#........",
    "#.....#.#.#.......#######..#..##....###..###.", "...###..###.....####..#.#.#..###..###.#..#.#.",
    ".##.#.##.###..##.#...#.#.###..#...#.#.###..#.", "#.#.....#####.#..#.###.....#..####..#..#..#..",
    ".#..#.####..##....##.##....##..###.#.#..#..#.", ".#..##..#..#...#.#.##..###.#..##.#..#..##.##.",
    "##.####..#.######.##...###.#..##.###.###.#.#.", "...##..#######..#.###.##..#.#.#...#.#.#.####.",
    ".##...#..##.#....####...#....##...##.##..##..", "..........#..###..#.....##....##.#..##....#..",
    "..###.##..#..##..####...#####..##.#.#.#####.#", "###..#.#####..##.#.#....#..#..##....#..####..",
    "..############...##.######....##.#..#####.#..", ".####...##.###...##.#...#.##.###.##.#...###..",
    "#.#.#.#.##.##.#..#..#.#.##.#..#..#.##.#.#.##.", ".####...#.#..#......#...#..##.#...#.#...####.",
    "..#.#####....##.#..##########...#########..#.", "..#.#.......##.#..##.##.#...###.....#....#..#",
    ".#.#..#..####....##..#.#.##.###..##..#.#.###.", "#.#.##..###.....###.#.#.#.#.##...#....#...##.",
    "##..###....#.#..#.###..##...#..#.##..##.##..#", "#.##.#.#.#.##..#.......###..##.#.#.####...#..",
    "......#...####..#..#.##.###..##..#.#.######.#", ".#.#......#...#..##..##.#..#..###..##.#..##..",
    "#.##.##...##.##..##....####...#..#....##..#..", "###..#....#..#.###...##.####..#####.#####.###",
    "....#.#.#.#......#....#.##.#.#.#.#.....#.#.#.", ".####..###.#.#.#.##...#####...#....####..####",
    "#..##.#.#.####....########..#...#..######.###", "........###..##.#.###...###..##..#.##...###.#",
    "#######..#.#..#####.#.#.#..#.##....##.#.#.##.", "#.....#..##.#.###.###...#.....####.##...###.#",
    "#.###.#...#...##..#.#####.##..##.#########...", "#.###.#..#..#.#.#######.#....####..##..#.##.#",
    "#.###.#...#..##.#.#######..######...###.###.#", "#.....#...###.###..##..##..#..#.#..#.#.##.#..",
    "#######.######.#.#.....#####.###....#..#.#.#.",
  };
} // namespace

TEST(
  QrCode,
  ShareAddressMatchesTheReference
)
{
  const auto code = EncodeQr("http://198.51.100.200:53318/?pin=482913", 2);
  ASSERT_TRUE(code.has_value()) << code.error();
  EXPECT_EQ(code->version, 3);
  EXPECT_EQ(code->size, 29);
  EXPECT_EQ(code->mask, 2);
  EXPECT_EQ(Rows(*code), kShareUrl);
}

TEST(
  QrCode,
  VersionSevenCarriesItsVersionBlocks
)
{
  std::string text = "http://198.51.100.200:53318/?pin=482913&name=";
  for (int i = 0; i < 31; ++i) {
    text += "PC";
  }
  const auto code = EncodeQr(text, 5);
  ASSERT_TRUE(code.has_value()) << code.error();
  EXPECT_EQ(code->version, 7);
  EXPECT_EQ(Rows(*code), kVersion7);
}

TEST(
  QrCode,
  TakesTheSmallestVersionThatHoldsTheText
)
{
  // Level M's byte capacity of versions 1 to 9.
  const int capacity[] = {14, 26, 42, 62, 84, 106, 122, 152, 180};
  for (int version = 1; version <= 9; ++version) {
    const int bytes = capacity[version - 1];
    const auto full = EncodeQr(std::string(static_cast<std::size_t>(bytes), 'a'));
    ASSERT_TRUE(full.has_value()) << full.error();
    EXPECT_EQ(full->version, version) << bytes << " bytes";
    EXPECT_EQ(full->size, 17 + 4 * version);
    if (version < 9) {
      const auto over = EncodeQr(std::string(static_cast<std::size_t>(bytes) + 1, 'a'));
      ASSERT_TRUE(over.has_value()) << over.error();
      EXPECT_EQ(over->version, version + 1) << bytes + 1 << " bytes";
    }
  }
  const auto empty = EncodeQr("");
  ASSERT_TRUE(empty.has_value());
  EXPECT_EQ(empty->version, 1);
}

TEST(
  QrCode,
  RefusesWhatDoesNotFit
)
{
  EXPECT_FALSE(EncodeQr(std::string(scfa::online::kQrMaxBytes + 1, 'a')).has_value());
  EXPECT_FALSE(EncodeQr("text", 8).has_value());
  EXPECT_FALSE(EncodeQr("text", -2).has_value());
}

TEST(
  QrCode,
  TheChosenMaskIsTheCodeOfThatMask
)
{
  // The penalty picks the mask; the code is then the same as asking for it.
  const auto chosen = EncodeQr("http://198.51.100.200:53318/?pin=482913");
  ASSERT_TRUE(chosen.has_value());
  const auto asked = EncodeQr("http://198.51.100.200:53318/?pin=482913", chosen->mask);
  ASSERT_TRUE(asked.has_value());
  EXPECT_EQ(chosen->modules, asked->modules);
}
