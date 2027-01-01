// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the raster cache's bookkeeping (moho/ui/UiRasterCache.h).

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "moho/ui/UiRasterCache.h"

namespace
{
  using moho::UiRasterCache;

  /**
   * One frame of the interface: each key looked up, queued when asked, then the pass between frames.
   */
  std::vector<bool> Frame(
    UiRasterCache& cache,
    const std::vector<std::string>& keys,
    const int w,
    const int h,
    bool* startedOver = nullptr
  )
  {
    std::vector<bool> hits;
    for (std::size_t i = 0; i < keys.size(); ++i) {
      UiRasterCache::Slot slot;
      bool queue = false;
      hits.push_back(cache.Find(keys[i], w, h, slot, queue));
      if (queue) {
        cache.QueueDraw(keys[i], static_cast<std::uint32_t>(i));
      }
    }
    bool over = false;
    (void)cache.Place(over);
    if (startedOver != nullptr) {
      *startedOver = over;
    }
    cache.Drawn();
    return hits;
  }

  TEST(
    UiRasterCache,
    APieceSeenTwiceIsDrawnIntoTheTextureAndReadAfter
  )
  {
    UiRasterCache cache;
    EXPECT_FALSE(Frame(cache, {"plate"}, 100, 40)[0]); // first sight: drawn directly
    EXPECT_FALSE(Frame(cache, {"plate"}, 100, 40)[0]); // the same again: queued, drawn into the texture after
    EXPECT_TRUE(Frame(cache, {"plate"}, 100, 40)[0]);  // read from the texture
    UiRasterCache::Slot slot;
    bool queue = true;
    ASSERT_TRUE(cache.Find("plate", 100, 40, slot, queue));
    EXPECT_FALSE(queue);
    EXPECT_EQ(slot.w, 100);
    EXPECT_EQ(slot.h, 40);
    EXPECT_GE(slot.x, 1); // the texture's first column and row stay clear
    EXPECT_GE(slot.y, 1);
  }

  TEST(
    UiRasterCache,
    APieceThatChangesEveryFrameIsNeverQueued
  )
  {
    UiRasterCache cache;
    for (int frame = 0; frame < 20; ++frame) {
      UiRasterCache::Slot slot;
      bool queue = true;
      EXPECT_FALSE(cache.Find("glow " + std::to_string(frame), 64, 64, slot, queue));
      EXPECT_FALSE(queue);
      bool over = false;
      EXPECT_TRUE(cache.Place(over).empty());
      cache.Drawn();
    }
  }

  TEST(
    UiRasterCache,
    PiecesNeverOverlapAndKeepAGap
  )
  {
    UiRasterCache cache;
    std::vector<std::string> keys;
    for (int i = 0; i < 200; ++i) {
      keys.push_back("piece " + std::to_string(i));
    }
    for (int frame = 0; frame < 3; ++frame) {
      (void)Frame(cache, keys, 37 + 0, 21);
    }
    std::vector<UiRasterCache::Slot> slots;
    for (const std::string& key : keys) {
      UiRasterCache::Slot slot;
      bool queue = false;
      ASSERT_TRUE(cache.Find(key, 37, 21, slot, queue)) << key;
      EXPECT_LE(slot.x + slot.w, UiRasterCache::kSize);
      EXPECT_LE(slot.y + slot.h, UiRasterCache::kSize);
      slots.push_back(slot);
    }
    for (std::size_t a = 0; a < slots.size(); ++a) {
      for (std::size_t b = a + 1; b < slots.size(); ++b) {
        // grown by the one-texel gap, two pieces still don't touch
        const bool apart = slots[a].x + slots[a].w + 1 <= slots[b].x || slots[b].x + slots[b].w + 1 <= slots[a].x ||
          slots[a].y + slots[a].h + 1 <= slots[b].y || slots[b].y + slots[b].h + 1 <= slots[a].y;
        EXPECT_TRUE(apart) << a << " and " << b;
      }
    }
  }

  TEST(
    UiRasterCache,
    AFullTextureStartsOverAndPlacesTheNewPiecesFirst
  )
  {
    UiRasterCache cache;
    // 300 x 300 pieces, each seen two frames running, until one doesn't fit: 6 rows of 6 do
    int placed = 0;
    bool over = false;
    while (!over && placed < 100) {
      const std::string key = "piece " + std::to_string(placed);
      (void)Frame(cache, {key}, 300, 300);
      (void)Frame(cache, {key}, 300, 300, &over);
      ++placed;
    }
    ASSERT_TRUE(over);
    EXPECT_EQ(placed, 37);
    EXPECT_TRUE(Frame(cache, {"piece 36"}, 300, 300)[0]); // the newest is placed first after starting over
    EXPECT_FALSE(Frame(cache, {"piece 0"}, 300, 300)[0]); // the rest are drawn directly until placed again
  }

  TEST(
    UiRasterCache,
    PiecesThatCannotFitTogetherStopBeingQueued
  )
  {
    UiRasterCache cache;
    cache.SetGrow(false);
    // 40 pieces of 300 x 300 seen every frame: more than fit, so the texture starts over and over at first
    std::vector<std::string> keys;
    for (int i = 0; i < 40; ++i) {
      keys.push_back("big " + std::to_string(i));
    }
    int startOvers = 0;
    for (int frame = 0; frame < 300; ++frame) {
      bool over = false;
      (void)Frame(cache, keys, 300, 300, &over);
      startOvers += over ? 1 : 0;
    }
    // once full again so soon, it keeps what it holds instead of drawing them into it every frame
    EXPECT_EQ(startOvers, 1);
    int hits = 0;
    for (const bool hit : Frame(cache, keys, 300, 300)) {
      hits += hit ? 1 : 0;
    }
    EXPECT_GE(hits, 30); // what fitted is still read from the texture
  }

  TEST(
    UiRasterCache,
    PiecesPastTheLimitsAreAlwaysDrawnDirectly
  )
  {
    UiRasterCache cache;
    for (int frame = 0; frame < 4; ++frame) {
      EXPECT_FALSE(Frame(cache, {"wide"}, UiRasterCache::kMaxSide + 1, 8)[0]);
      EXPECT_FALSE(Frame(cache, {"big"}, 600, 600)[0]);
    }
    EXPECT_EQ(cache.Size(), 0u);
  }

  TEST(
    UiRasterCache,
    AWideThinPieceFitsAsLongAsItsAreaDoes
  )
  {
    // a border strip along a window 1422 pixels wide
    EXPECT_TRUE(UiRasterCache::FitsIn(UiRasterCache::kSize, 1422, 30));
    EXPECT_FALSE(UiRasterCache::FitsIn(UiRasterCache::kSize, 1422, 200)); // too many pixels
    EXPECT_FALSE(UiRasterCache::FitsIn(UiRasterCache::kSize, 0, 30));
    // the grown texture keeps a window's whole frame
    EXPECT_TRUE(UiRasterCache::FitsIn(UiRasterCache::kLargeSize, 948, 688));
    EXPECT_FALSE(UiRasterCache::FitsIn(UiRasterCache::kSize, 948, 688));
    UiRasterCache cache;
    for (int frame = 0; frame < 2; ++frame) {
      (void)Frame(cache, {"strip"}, 1422, 30);
    }
    EXPECT_TRUE(Frame(cache, {"strip"}, 1422, 30)[0]);
  }

  /**
   * 40 pieces of 300 x 300 seen every frame, more than fit: the texture starts over, fills again and rests.
   */
  UiRasterCache Thrashed(
    const bool placeWhileResting
  )
  {
    UiRasterCache cache;
    cache.SetGrow(false);
    cache.SetPlaceWhileResting(placeWhileResting);
    std::vector<std::string> keys;
    for (int i = 0; i < 40; ++i) {
      keys.push_back("big " + std::to_string(i));
    }
    for (int frame = 0; frame < 10; ++frame) {
      (void)Frame(cache, keys, 300, 300);
    }
    EXPECT_TRUE(cache.Resting());
    return cache;
  }

  TEST(
    UiRasterCache,
    ARestingTextureStillPlacesNewPiecesWhereItHasRoom
  )
  {
    // 6 rows of 6 big pieces leave a band at the bottom that a 100 x 40 piece fits in
    UiRasterCache cache = Thrashed(true);
    for (int frame = 0; frame < 2; ++frame) {
      (void)Frame(cache, {"late"}, 100, 40);
    }
    EXPECT_TRUE(Frame(cache, {"late"}, 100, 40)[0]);
    EXPECT_TRUE(cache.Resting());

    // switched off, nothing new is queued until the rest ends
    UiRasterCache waiting = Thrashed(false);
    for (int frame = 0; frame < 3; ++frame) {
      EXPECT_FALSE(Frame(waiting, {"late"}, 100, 40)[0]);
    }
  }

  TEST(
    UiRasterCache,
    PiecesThatDontFitGrowTheTextureOnce
  )
  {
    UiRasterCache cache;
    ASSERT_EQ(cache.Side(), UiRasterCache::kSize);
    // 40 pieces of 300 x 300 seen every frame: 36 fit the first texture, all of them the larger one
    std::vector<std::string> keys;
    for (int i = 0; i < 40; ++i) {
      keys.push_back("big " + std::to_string(i));
    }
    for (int frame = 0; frame < 10; ++frame) {
      (void)Frame(cache, keys, 300, 300);
    }
    EXPECT_EQ(cache.Side(), UiRasterCache::kLargeSize);
    EXPECT_FALSE(cache.Resting());
    int hits = 0;
    for (const bool hit : Frame(cache, keys, 300, 300)) {
      hits += hit ? 1 : 0;
    }
    EXPECT_EQ(hits, 40);
    UiRasterCache::Slot slot;
    bool queue = false;
    for (const std::string& key : keys) {
      ASSERT_TRUE(cache.Find(key, 300, 300, slot, queue));
      EXPECT_LE(slot.x + slot.w, UiRasterCache::kLargeSize);
      EXPECT_LE(slot.y + slot.h, UiRasterCache::kLargeSize);
    }
  }

  /**
   * A piece read from the texture, and its ticket.
   */
  UiRasterCache::Ticket Ready(
    UiRasterCache& cache,
    const std::string& key
  )
  {
    for (int frame = 0; frame < 3; ++frame) {
      (void)Frame(cache, {key}, 100, 40);
    }
    UiRasterCache::Slot slot;
    bool queue = false;
    UiRasterCache::Ticket ticket;
    EXPECT_TRUE(cache.Find(key, 100, 40, slot, queue, &ticket));
    EXPECT_NE(ticket.serial, 0u);
    return ticket;
  }

  TEST(
    UiRasterCache,
    ATouchedTicketKeepsItsPieceAsAFindWould
  )
  {
    UiRasterCache cache;
    const UiRasterCache::Ticket ticket = Ready(cache, "plate");
    // touched only, for longer than an unseen piece is kept
    for (int frame = 0; frame < static_cast<int>(UiRasterCache::kForget) + 100; ++frame) {
      ASSERT_TRUE(cache.Touch(ticket)) << frame;
      (void)Frame(cache, {}, 0, 0);
    }
    EXPECT_TRUE(Frame(cache, {"plate"}, 100, 40)[0]);
  }

  TEST(
    UiRasterCache,
    ATicketEndsWhenItsPieceIsForgottenMovedOrCleared
  )
  {
    {
      UiRasterCache cache;
      const UiRasterCache::Ticket ticket = Ready(cache, "plate");
      for (int frame = 0; frame < static_cast<int>(UiRasterCache::kForget) + 100; ++frame) {
        (void)Frame(cache, {"other"}, 100, 40);
      }
      EXPECT_FALSE(cache.Touch(ticket)); // forgotten
    }
    {
      UiRasterCache cache;
      const UiRasterCache::Ticket ticket = Ready(cache, "plate");
      cache.Clear();
      EXPECT_FALSE(cache.Touch(ticket));
    }
    {
      // 300 x 300 pieces until the texture starts over: the first piece's ticket ends with it
      UiRasterCache cache;
      (void)Frame(cache, {"piece 0"}, 300, 300);
      (void)Frame(cache, {"piece 0"}, 300, 300);
      UiRasterCache::Slot slot;
      bool queue = false;
      UiRasterCache::Ticket ticket;
      ASSERT_TRUE(cache.Find("piece 0", 300, 300, slot, queue, &ticket));
      bool over = false;
      for (int placed = 1; !over && placed < 100; ++placed) {
        const std::string key = "piece " + std::to_string(placed);
        (void)Frame(cache, {key}, 300, 300);
        (void)Frame(cache, {key}, 300, 300, &over);
      }
      ASSERT_TRUE(over);
      EXPECT_FALSE(cache.Touch(ticket));
    }
  }

  TEST(
    UiRasterCache,
    ForgettingOnePieceLeavesAnotherPiecesTicketAndTheEpoch
  )
  {
    for (const bool moves : {false, true}) {
      UiRasterCache cache;
      cache.SetForgetMovesEpoch(moves);
      const UiRasterCache::Ticket gone = Ready(cache, "gone");
      const UiRasterCache::Ticket plate = Ready(cache, "plate");
      const std::uint32_t epoch = cache.Epoch();
      ASSERT_EQ(cache.Size(), 2u);
      // "plate" is touched every frame, "gone" never again
      bool held = true;
      for (int frame = 0; frame < static_cast<int>(UiRasterCache::kForget) + 100; ++frame) {
        held = cache.Touch(plate) && held;
        (void)Frame(cache, {}, 0, 0);
      }
      EXPECT_EQ(cache.Size(), 1u) << moves;
      EXPECT_FALSE(cache.Touch(gone)) << moves;
      // the switch's old way ends every ticket with the forgotten piece; the default ends only that piece's
      EXPECT_EQ(held, !moves);
      EXPECT_EQ(cache.Touch(plate), !moves);
      EXPECT_EQ(cache.Epoch() == epoch, !moves);
      // either way the piece itself is still in the texture
      EXPECT_TRUE(Frame(cache, {"plate"}, 100, 40)[0]) << moves;
    }
  }

  TEST(
    UiRasterCache,
    AForgottenPiecesTicketNeverReadsThePieceThatTookItsPlace
  )
  {
    UiRasterCache cache;
    const UiRasterCache::Ticket old = Ready(cache, "old");
    for (int frame = 0; frame < static_cast<int>(UiRasterCache::kForget) + 100; ++frame) {
      (void)Frame(cache, {}, 0, 0);
    }
    ASSERT_EQ(cache.Size(), 0u);
    // the next piece is kept where the forgotten one was
    const UiRasterCache::Ticket next = Ready(cache, "next");
    EXPECT_EQ(next.handle, old.handle);
    EXPECT_NE(next.serial, old.serial);
    EXPECT_TRUE(cache.Touch(next));
    EXPECT_FALSE(cache.Touch(old));
    UiRasterCache::Ticket none;
    EXPECT_FALSE(cache.Touch(none));
    UiRasterCache::Ticket far = next;
    far.handle = 100000u;
    EXPECT_FALSE(cache.Touch(far));
  }

  TEST(
    UiRasterCache,
    ATicketNeverWorksInACacheMadeLater
  )
  {
    UiRasterCache::Ticket ticket;
    {
      UiRasterCache first;
      ticket = Ready(first, "plate");
    }
    UiRasterCache second; // a new device makes the cache anew
    (void)Ready(second, "plate");
    EXPECT_FALSE(second.Touch(ticket));
  }
} // namespace
