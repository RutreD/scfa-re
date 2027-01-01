// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the list of interface images ui_TexturePrefetch keeps between games
// (moho/render/textures/UiTexturePrefetch.h).

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "moho/render/textures/UiTexturePrefetch.h"
#include "moho/ui/UiMapPreviewCache.h"

namespace
{
  namespace prefetch = moho::ui_texture_prefetch;

  TEST(
    UiTexturePrefetch,
    ReadsItsOwnLinesInOrderAndSkipsOthers
  )
  {
    const prefetch::ImageList list = prefetch::ParseList(
      "2 /textures/ui/b.dds\r\n"
      "0 /textures/ui/a.dds\n"
      "x /textures/ui/c.dds\n"          // not a count
      "1 textures/ui/d.dds\n"           // not a mounted path
      " /textures/ui/e.dds\n"           // no count
      "12345 /textures/ui/f.dds\n"      // a count no list writes
      "4 /textures/ui/g.dds\n"          // as old as kKeepGames
      "1 /textures/ui/with space.dds\n" // spaces after the first belong to the path
      "1 /textures/ui/a.dds\n"          // a path already read
      "3 /textures/ui/h.dds"            // no line end at the end of the file
    );
    const prefetch::ImageList expected = {
      {"/textures/ui/b.dds", 2},
      {"/textures/ui/a.dds", 0},
      {"/textures/ui/with space.dds", 1},
      {"/textures/ui/h.dds", 3},
    };
    EXPECT_EQ(list, expected);
  }

  TEST(
    UiTexturePrefetch,
    PutsThisGamesImagesFirstInTheOrderItLoadedThem
  )
  {
    const prefetch::ImageList previous = prefetch::ParseList("0 /a.dds\n0 /b.dds\n1 /c.dds\n");
    EXPECT_EQ(
      prefetch::NextList(previous, {"/z.dds", "/b.dds"}, prefetch::kListLimit),
      "0 /z.dds\n0 /b.dds\n1 /a.dds\n2 /c.dds\n"
    );
  }

  TEST(
    UiTexturePrefetch,
    KeepsAnImageForKeepGamesWithoutIt
  )
  {
    std::string text = prefetch::NextList({}, {"/a.dds", "/b.dds"}, prefetch::kListLimit);
    EXPECT_EQ(text, "0 /a.dds\n0 /b.dds\n");
    // Each game without /b.dds makes it a game older, until kKeepGames games have passed.
    for (int game = 1; game < prefetch::kKeepGames; ++game) {
      text = prefetch::NextList(prefetch::ParseList(text), {"/a.dds"}, prefetch::kListLimit);
      EXPECT_EQ(text, "0 /a.dds\n" + std::to_string(game) + " /b.dds\n") << "game " << game;
    }
    text = prefetch::NextList(prefetch::ParseList(text), {"/a.dds"}, prefetch::kListLimit);
    EXPECT_EQ(text, "0 /a.dds\n");
    // Loaded again, it is new again.
    text = prefetch::NextList(prefetch::ParseList("2 /b.dds\n"), {"/b.dds"}, prefetch::kListLimit);
    EXPECT_EQ(text, "0 /b.dds\n");
  }

  TEST(
    UiTexturePrefetch,
    ReadsAtMostTheLimit
  )
  {
    std::string text;
    for (std::size_t index = 0U; index < prefetch::kListLimit + 5U; ++index) {
      text += "0 /" + std::to_string(index) + ".dds\n";
    }
    const prefetch::ImageList list = prefetch::ParseList(text);
    ASSERT_EQ(list.size(), prefetch::kListLimit);
    EXPECT_EQ(list.back().first, "/" + std::to_string(prefetch::kListLimit - 1U) + ".dds");
  }

  TEST(
    UiTexturePrefetch,
    DropsTheOldestPastTheLimit
  )
  {
    const prefetch::ImageList previous = prefetch::ParseList("2 /b.dds\n0 /a.dds\n1 /c.dds\n");
    // /d.dds new at 0, then /a.dds 1, /c.dds 2, /b.dds 3 (youngest first): a limit of 3 drops /b.dds.
    EXPECT_EQ(prefetch::NextList(previous, {"/d.dds"}, 3U), "0 /d.dds\n1 /a.dds\n2 /c.dds\n");
  }

  TEST(
    UiMapPreviewCache,
    ReturnsCachedHandleIgnoringCaseAndSlashes
  )
  {
    moho::UiMapPreviewCache<int> cache(4U);
    int owner = 0;
    auto value = std::make_shared<int>(42);
    cache.Put(&owner, "/Maps/Setons_Clutch/Setons.scmap", value);
    EXPECT_EQ(cache.Size(), 1U);
    EXPECT_EQ(cache.Find(&owner, "\\maps\\setons_clutch\\setons.scmap"), value);
    EXPECT_EQ(cache.Find(&owner, "/maps/other/other.scmap"), nullptr);
  }

  TEST(
    UiMapPreviewCache,
    AMapSavedAgainUnderItsNameHasANewPicture
  )
  {
    moho::UiMapPreviewCache<int> cache(4U);
    int owner = 0;
    auto value = std::make_shared<int>(42);
    cache.Put(&owner, moho::UiMapPreviewKey("/maps/Mine/mine.scmap", 100U, 7U), value);
    EXPECT_EQ(cache.Find(&owner, moho::UiMapPreviewKey("/maps/mine/mine.scmap", 100U, 7U)), value);
    EXPECT_EQ(cache.Find(&owner, moho::UiMapPreviewKey("/maps/mine/mine.scmap", 100U, 8U)), nullptr);
    EXPECT_EQ(cache.Find(&owner, moho::UiMapPreviewKey("/maps/mine/mine.scmap", 101U, 7U)), nullptr);
  }

  TEST(
    UiMapPreviewCache,
    EvictsLeastRecentlyUsedAndPromotesOnFind
  )
  {
    moho::UiMapPreviewCache<int> cache(2U);
    int owner = 0;
    auto a = std::make_shared<int>(1);
    auto b = std::make_shared<int>(2);
    auto c = std::make_shared<int>(3);
    cache.Put(&owner, "/maps/a.scmap", a);
    cache.Put(&owner, "/maps/b.scmap", b);
    EXPECT_EQ(cache.Find(&owner, "/maps/a.scmap"), a); // promotes a; b is now LRU
    cache.Put(&owner, "/maps/c.scmap", c);
    EXPECT_EQ(cache.Size(), 2U);
    EXPECT_EQ(cache.Find(&owner, "/maps/a.scmap"), a);
    EXPECT_EQ(cache.Find(&owner, "/maps/b.scmap"), nullptr);
    EXPECT_EQ(cache.Find(&owner, "/maps/c.scmap"), c);
  }

  TEST(
    UiMapPreviewCache,
    ALargePictureTakesThePlaceOfAsManySmallOnesAsItWeighs
  )
  {
    moho::UiMapPreviewCache<int> cache(10U);
    int owner = 0;
    const auto put = [&](const char* const path, const std::size_t bytes) {
      cache.Put(&owner, path, std::make_shared<int>(1), bytes);
    };
    put("a", 3U);
    put("b", 3U);
    put("c", 3U);
    put("large", 7U);
    EXPECT_EQ(cache.Size(), 2U);
    EXPECT_NE(cache.Find(&owner, "c"), nullptr);
    EXPECT_NE(cache.Find(&owner, "large"), nullptr);
    put("larger than all", 11U);
    EXPECT_EQ(cache.Find(&owner, "larger than all"), nullptr);
    EXPECT_EQ(cache.Size(), 2U) << "nothing leaves for a picture that doesn't fit";
    put("large", 1U); // made again, smaller
    put("d", 6U);
    EXPECT_EQ(cache.Size(), 3U);
  }

  TEST(
    UiMapPreviewCache,
    ClearsWhenOwnerTokenChangesOrCleared
  )
  {
    moho::UiMapPreviewCache<int> cache(4U);
    int ownerA = 0;
    int ownerB = 0;
    auto value = std::make_shared<int>(7);
    cache.Put(&ownerA, "/maps/a.scmap", value);
    EXPECT_EQ(cache.Find(&ownerB, "/maps/a.scmap"), nullptr);
    EXPECT_EQ(cache.Size(), 0U);
    cache.Put(&ownerB, "/maps/a.scmap", value);
    EXPECT_EQ(cache.Size(), 1U);
    cache.Clear();
    EXPECT_EQ(cache.Size(), 0U);
    EXPECT_EQ(cache.Find(&ownerB, "/maps/a.scmap"), nullptr);
  }

  TEST(
    UiMapPreviewCache,
    IgnoresEmptyPathNullOwnerAndNullValue
  )
  {
    moho::UiMapPreviewCache<int> cache(4U);
    int owner = 0;
    auto value = std::make_shared<int>(9);
    cache.Put(nullptr, "/maps/a.scmap", value);
    cache.Put(&owner, "", value);
    cache.Put(&owner, "/maps/a.scmap", nullptr);
    EXPECT_EQ(cache.Size(), 0U);
    EXPECT_EQ(cache.Find(nullptr, "/maps/a.scmap"), nullptr);
    EXPECT_EQ(cache.Find(&owner, ""), nullptr);
  }
} // namespace
