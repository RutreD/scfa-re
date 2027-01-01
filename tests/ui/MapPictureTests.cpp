// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sharp pictures of maps (src/moho/render/mappicture): a side for every size a picture is shown at, the stored
// picture's colours with the map's own cliffs, pictures that hide their ground left alone, and the threads that make
// them.

#include "moho/render/mappicture/MapPainter.h"
#include "moho/render/mappicture/MapPictureFile.h"
#include "moho/render/mappicture/MapPictureSharpen.h"
#include "moho/render/mappicture/MapPictureWork.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
  using namespace moho::mappicture;

  constexpr int kStored = 256;

  /**
   * A map 512 wide: hills, and a cliff on a slant that a stored pixel (two units) can't show whole.
   */
  std::vector<std::uint16_t> HillsAndACliff(
    const int width,
    const int depth
  )
  {
    std::vector<std::uint16_t> heights;
    for (int z = 0; z <= depth; ++z) {
      for (int x = 0; x <= width; ++x) {
        const float hills = 6.0f * std::sin(static_cast<float>(x) * 0.05f) * std::cos(static_cast<float>(z) * 0.04f);
        const float cliff = 3 * x + z > 900 ? 25.0f : 0.0f;
        heights.push_back(static_cast<std::uint16_t>((20.0f + hills + cliff) * 128.0f));
      }
    }
    return heights;
  }

  /**
   * Its picture as an author would store it: painted from the ground, in colours of its own.
   */
  std::vector<std::uint32_t> StoredFor(
    const std::vector<std::uint16_t>& heights,
    const int width,
    const int depth
  )
  {
    PaintOptions options;
    options.side = kStored;
    options.sun = true;
    options.groundColour = [](float, float, float (&rgb)[3]) {
      rgb[0] = 180.0f;
      rgb[1] = 120.0f;
      rgb[2] = 60.0f;
      return true;
    };
    return Paint({width + 1, depth + 1, heights}, static_cast<float>(width), static_cast<float>(depth), options);
  }

  class Writer
  {
  public:
    template <typename T>
    Writer& Put(
      const T value,
      const int times = 1
    )
    {
      for (int i = 0; i < times; ++i) {
        const auto* const bytes = reinterpret_cast<const char*>(&value);
        out.insert(out.end(), bytes, bytes + sizeof(T));
      }
      return *this;
    }
    Writer& Text(
      const std::string_view text
    )
    {
      out.insert(out.end(), text.begin(), text.end());
      out.push_back('\0');
      return *this;
    }
    Writer& Sized(
      const std::vector<char>& bytes
    )
    {
      Put(static_cast<std::uint32_t>(bytes.size()));
      out.insert(out.end(), bytes.begin(), bytes.end());
      return *this;
    }
    std::vector<char> out;
  };

  std::vector<char> Dds(
    const std::vector<std::uint32_t>& pixels,
    const int width,
    const int height
  )
  {
    Writer dds;
    dds.Put(std::uint32_t{0x20534444u}).Put(std::uint32_t{124u}).Put(std::uint32_t{0x1007u});
    dds.Put(height).Put(width).Put(width * 4).Put(0, 13);
    dds.Put(std::uint32_t{32u}).Put(std::uint32_t{0x41u}).Put(std::uint32_t{0u}).Put(std::uint32_t{32u});
    dds.Put(std::uint32_t{0x00FF0000u}).Put(std::uint32_t{0x0000FF00u}).Put(std::uint32_t{0x000000FFu});
    dds.Put(std::uint32_t{0xFF000000u}).Put(std::uint32_t{0x1000u}).Put(0, 4);
    for (const std::uint32_t pixel : pixels) {
      dds.Put(pixel);
    }
    return dds.out;
  }

  /**
   * A `.scmap` of the newest layout with one ground layer.
   */
  std::vector<char> MapFile(
    const std::vector<std::uint16_t>& heights,
    const int width,
    const int depth,
    const std::vector<std::uint32_t>& stored
  )
  {
    Writer map;
    map.Put(std::uint32_t{0x1A70614Du}).Put(std::uint32_t{2u}).Put(std::uint32_t{0xBEEFFEEDu}).Put(std::uint32_t{2u});
    map.Put(static_cast<float>(width)).Put(static_cast<float>(depth)).Put(std::uint16_t{0}).Put(0);
    map.Sized(Dds(stored, kStored, kStored));
    map.Put(std::uint32_t{0x38u}).Put(width).Put(depth).Put(1.0f / 128.0f);
    for (const std::uint16_t height : heights) {
      map.Put(height);
    }
    map.Put(std::uint8_t{0}).Text("TTerrain").Text("background").Text("sky").Put(1).Text("<default>").Text("cube");
    map.Put(1.0f).Put(-0.5f).Put(0.75f).Put(-0.5f).Put(0.45f, 3).Put(1.0f, 3).Put(0.0f, 13);
    map.Put(std::uint8_t{0}).Put(0.0f).Put(0.0f, 2);
    map.Put(0.0f, 20).Text("").Text("").Put(0.0f, 4);
    for (int wave = 0; wave < 4; ++wave) {
      map.Put(0.0f, 2).Text("");
    }
    map.Put(0).Put(0, 6); // no wave generators; the minimap's colours
    for (int texture = 0; texture < 19; ++texture) {
      map.Text(texture == 0 ? "/ground.dds" : "").Put(4.0f);
    }
    map.Put(0, 2).Put(0).Put(0).Put(width).Put(depth).Put(0); // no decals, no groups, no normal map
    const std::vector<std::uint32_t> empty(16, 0u);
    map.Sized(Dds(empty, 4, 4)).Sized(Dds(empty, 4, 4));
    return map.out;
  }

  std::vector<char> HillsFile(
    const int width = 512,
    const int depth = 512
  )
  {
    const std::vector<std::uint16_t> heights = HillsAndACliff(width, depth);
    return MapFile(heights, width, depth, StoredFor(heights, width, depth));
  }

  GroundColour::Colours Grey()
  {
    GroundColour::Colours colours;
    colours.fill({128.0f, 128.0f, 128.0f});
    return colours;
  }

  bool InOnePart(
    const int count,
    const std::function<void(int, int)>& part
  )
  {
    part(0, count);
    return true;
  }

  int Red(
    const std::uint32_t pixel
  )
  {
    return static_cast<int>(pixel >> 16 & 0xFFu);
  }

  bool Ends(
    const std::shared_ptr<Order>& order
  )
  {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (order->state.load(std::memory_order_acquire) == Order::State::Waiting) {
      if (std::chrono::steady_clock::now() > until) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }

  /**
   * Issue #1428: at every size the picture has at least as many pixels as it covers, and not more than twice as many
   * each way, which the display would skip between.
   */
  TEST(
    MapPicture,
    MapPictureHasThePixelsItCovers
  )
  {
    for (int covered = 1; covered <= kStored; ++covered) {
      EXPECT_EQ(SideFor(kStored, static_cast<float>(covered)), 0) << covered << ": the stored one is enough";
    }
    for (int covered = kStored + 1; covered <= kMostSide; ++covered) {
      const int side = SideFor(kStored, static_cast<float>(covered));
      ASSERT_GE(side, covered);
      ASSERT_LE(side, 2 * covered);
      ASSERT_EQ(side % kStored, 0);
    }
    EXPECT_EQ(SideFor(kStored, 7680.0f), kMostSide);
    EXPECT_EQ(SideFor(0, 1000.0f), 0);
    EXPECT_EQ(SideFor(kStored, std::nanf("")), 0);
  }

  TEST(
    MapPicture,
    ASharpPictureKeepsTheColoursAndShowsTheCliff
  )
  {
    MapPictureFile file;
    ASSERT_TRUE(ReadMapPictureFile(HillsFile(), file));
    ASSERT_EQ(file.stored.width, kStored);
    ASSERT_EQ(file.layers[0], "/ground.dds");
    std::vector<std::uint32_t> sharp;
    constexpr int kTimes = 4;
    constexpr int kSide = kStored * kTimes;
    ASSERT_TRUE(Sharpen(file, Grey(), kSide, InOnePart, sharp));
    ASSERT_EQ(sharp.size(), static_cast<std::size_t>(kSide) * kSide);
    double off = 0.0;
    for (int y = 0; y < kStored; ++y) {
      for (int x = 0; x < kStored; ++x) {
        int sum = 0;
        for (int dy = 0; dy < kTimes; ++dy) {
          for (int dx = 0; dx < kTimes; ++dx) {
            sum += Red(sharp[static_cast<std::size_t>(y * kTimes + dy) * kSide + x * kTimes + dx]);
          }
        }
        off += std::abs(
          static_cast<double>(sum) / (kTimes * kTimes) -
          Red(file.stored.pixels[static_cast<std::size_t>(y) * kStored + x])
        );
      }
    }
    EXPECT_LT(off / (kStored * kStored), 3.0) << "from afar it is the stored picture";
    // Across the cliff along one row: a stretched picture spreads its edge over the pixels of two stored ones.
    const auto steepest = [&](const auto& pixel) {
      int most = 0;
      for (int x = 1; x < kSide; ++x) {
        most = std::max(most, std::abs(pixel(x) - pixel(x - 1)));
      }
      return most;
    };
    const int row = 500;
    const int stretched = steepest([&](const int x) {
      const float at = std::clamp((static_cast<float>(x) + 0.5f) / kTimes - 0.5f, 0.0f, kStored - 1.0f);
      const int before = std::min(static_cast<int>(at), kStored - 2);
      const auto stored = [&](const int i) {
        return static_cast<float>(Red(file.stored.pixels[static_cast<std::size_t>(row / kTimes) * kStored + i]));
      };
      return static_cast<int>(
        stored(before) + (stored(before + 1) - stored(before)) * (at - static_cast<float>(before))
      );
    });
    const int made = steepest([&](const int x) {
      return Red(sharp[static_cast<std::size_t>(row) * kSide + x]);
    });
    EXPECT_GT(made, stretched * 3 / 2) << "stretched " << stretched << ", made " << made;
  }

  TEST(
    MapPicture,
    AnOblongMapStaysInItsBand
  )
  {
    MapPictureFile file;
    ASSERT_TRUE(ReadMapPictureFile(HillsFile(512, 256), file));
    std::vector<std::uint32_t> sharp;
    ASSERT_TRUE(Sharpen(file, Grey(), 1024, InOnePart, sharp));
    for (const int y : {0, 100, 250, 773, 900, 1023}) {
      EXPECT_EQ(sharp[static_cast<std::size_t>(y) * 1024 + 512] & 0xFFFFFFu, 0u) << "black beside the map, row " << y;
    }
    EXPECT_NE(sharp[512u * 1024 + 512] & 0xFFFFFFu, 0u);
  }

  /**
   * A generated map can hide its ground until the match: its stored picture is empty, and a painted one would tell.
   */
  TEST(
    MapPicture,
    APictureThatShowsSomethingElseStaysAsItIs
  )
  {
    const std::vector<std::uint16_t> heights = HillsAndACliff(512, 512);
    const std::vector<std::uint32_t> black(static_cast<std::size_t>(kStored) * kStored, 0xFF000000u);
    std::vector<std::uint32_t> words = black;
    for (int y = 0; y < kStored; ++y) {
      for (int x = 0; x < kStored; ++x) {
        if ((x / 9 + y / 13) % 3 == 0) {
          words[static_cast<std::size_t>(y) * kStored + x] = 0xFFFFFFFFu;
        }
      }
    }
    for (const auto& stored : {black, words}) {
      MapPictureFile file;
      ASSERT_TRUE(ReadMapPictureFile(MapFile(heights, 512, 512, stored), file));
      std::vector<std::uint32_t> sharp;
      EXPECT_FALSE(Sharpen(file, Grey(), 1024, InOnePart, sharp));
    }
  }

  TEST(
    MapPicture,
    AFileCutShortIsRefused
  )
  {
    const std::vector<char> whole = HillsFile();
    MapPictureFile file;
    ASSERT_TRUE(ReadMapPictureFile(whole, file));
    for (std::size_t size = 0; size < whole.size(); size += size < 400 ? 1 : 9973) {
      MapPictureFile cut;
      ASSERT_FALSE(ReadMapPictureFile({whole.data(), size}, cut)) << size << " of " << whole.size();
    }
    // The part behind the heights byte by byte: there are the counts and names.
    for (std::size_t left = 1; left < 1200; ++left) {
      MapPictureFile cut;
      ASSERT_FALSE(ReadMapPictureFile({whole.data(), whole.size() - left}, cut)) << left << " missing";
    }
  }

  TEST(
    MapPicture,
    AnyNumberOfThreadsMakesTheSamePicture
  )
  {
    const std::vector<char> bytes = HillsFile();
    std::vector<std::vector<std::uint32_t>> made;
    for (const unsigned threads : {1u, 3u, 8u}) {
      Workshop shop([&](const std::string& path, std::vector<char>& out) {
        out = path == "/hills.scmap" ? bytes : std::vector<char>();
        return !out.empty();
      }, threads);
      const std::shared_ptr<Order> order = shop.Ask("/hills.scmap", 1024);
      const std::shared_ptr<Order> missing = shop.Ask("/none.scmap", 1024);
      ASSERT_TRUE(Ends(order));
      ASSERT_TRUE(Ends(missing));
      ASSERT_EQ(order->state, Order::State::Ready);
      EXPECT_EQ(missing->state, Order::State::Failed); // and is asked for again the next time
      made.push_back(order->pixels);
    }
    EXPECT_TRUE(made[0] == made[1]);
    EXPECT_TRUE(made[0] == made[2]);
  }

  TEST(
    MapPicture,
    TheNewestIsMadeFirstAndALetGoOneNever
  )
  {
    std::mutex lock;
    std::condition_variable changed;
    std::vector<std::string> read;
    bool open = false;
    Workshop shop([&](const std::string& path, std::vector<char>&) {
      std::unique_lock<std::mutex> guard(lock);
      read.push_back(path);
      changed.notify_all();
      changed.wait(guard, [&] {
        return open;
      });
      return false;
    }, 2);
    const std::shared_ptr<Order> first = shop.Ask("first", 512);
    {
      std::unique_lock<std::mutex> guard(lock);
      ASSERT_TRUE(changed.wait_for(guard, std::chrono::seconds(60), [&] {
        return !read.empty();
      }));
    }
    const std::shared_ptr<Order> second = shop.Ask("second", 512);
    std::shared_ptr<Order> gone = shop.Ask("gone", 512);
    const std::shared_ptr<Order> newest = shop.Ask("newest", 512);
    gone.reset();
    {
      const std::lock_guard<std::mutex> guard(lock);
      open = true;
    }
    changed.notify_all();
    ASSERT_TRUE(Ends(first));
    ASSERT_TRUE(Ends(second));
    ASSERT_TRUE(Ends(newest));
    EXPECT_EQ(read, (std::vector<std::string>{"first", "newest", "second"}));
    // Its thread has ended with the last one; another order starts it again.
    const std::shared_ptr<Order> later = shop.Ask("later", 512);
    EXPECT_TRUE(Ends(later));
  }

  TEST(
    MapPicture,
    StoppingGivesUpTheOneBeingMadeAndTheWaitingOnes
  )
  {
    const std::vector<char> bytes = HillsFile();
    std::atomic<int> reads = 0;
    Workshop shop([&](const std::string&, std::vector<char>& out) {
      ++reads;
      out = bytes;
      return true;
    }, 2);
    const std::shared_ptr<Order> making = shop.Ask("a", kMostSide);
    const std::shared_ptr<Order> waiting = shop.Ask("b", kMostSide);
    while (reads == 0) {
      std::this_thread::yield();
    }
    shop.Stop();
    EXPECT_FALSE(making->state == Order::State::Ready && waiting->state == Order::State::Ready);
    const int before = reads;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(reads, before) << "no thread is left";
    const std::shared_ptr<Order> again = shop.Ask("a", 512);
    ASSERT_TRUE(Ends(again));
    EXPECT_EQ(again->state, Order::State::Ready);
  }
} // namespace
