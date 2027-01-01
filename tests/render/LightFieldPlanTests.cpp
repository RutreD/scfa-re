// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of which tiles of the light field a frame works out (LightFieldPlan.h, ren_LightFieldLean): no light that
// reaches a cell may be missing from the list its group reads, and a tile left out has to hold the right values
// already.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/lights/LightFieldPlan.h"

namespace
{
  using namespace moho::lights;

  constexpr std::uint32_t kSamples = 257U;
  constexpr std::uint32_t kCells = 128U;
  constexpr std::uint32_t kTiles = kCells / kFieldTileCells;
  constexpr std::uint32_t kAllGroups = kTiles * kTiles * kFieldLayers;

  struct Item
  {
    std::uint32_t x, z, layer;
    bool known, march, lit, turn;
  };

  [[nodiscard]] Item Read(
    const FieldPlan& plan,
    const std::uint32_t item
  )
  {
    const std::uint32_t word = plan.Words()[kFieldWorkItems + item];
    return {
      word & 63U,
      word >> 6U & 63U,
      word >> 12U & 7U,
      (word >> 15U & 1U) != 0U,
      (word >> 16U & 1U) != 0U,
      (word >> 17U & 1U) != 0U,
      (word >> 18U & 1U) != 0U
    };
  }

  /**
   * The raw heights of hills up to 60 units high, two to a word.
   */
  [[nodiscard]] std::vector<std::uint32_t> Hills()
  {
    std::vector<std::uint32_t> words((static_cast<std::size_t>(kSamples) * kSamples + 1U) / 2U, 0U);
    for (std::uint32_t z = 0; z < kSamples; ++z) {
      for (std::uint32_t x = 0; x < kSamples; ++x) {
        const float height =
          30.0f + 20.0f * std::sin(static_cast<float>(x) * 0.05f) + 10.0f * std::cos(static_cast<float>(z) * 0.11f);
        const std::size_t index = static_cast<std::size_t>(z) * kSamples + x;
        words[index / 2U] |= static_cast<std::uint32_t>(height * 128.0f) << ((index & 1U) * 16U);
      }
    }
    return words;
  }

  [[nodiscard]] float Ground(
    const std::vector<std::uint32_t>& words,
    const float x,
    const float z
  )
  {
    const auto held = [](const float at) {
      return std::clamp(at, 0.0f, static_cast<float>(kSamples) - 1.001f);
    };
    const auto left = static_cast<std::uint32_t>(held(x));
    const auto top = static_cast<std::uint32_t>(held(z));
    const float fx = held(x) - static_cast<float>(left);
    const float fz = held(z) - static_cast<float>(top);
    const auto at = [&](const std::uint32_t sx, const std::uint32_t sz) {
      const std::size_t index = static_cast<std::size_t>(sz) * kSamples + sx;
      return static_cast<float>(words[index / 2U] >> ((index & 1U) * 16U) & 0xFFFFU) / 128.0f;
    };
    return std::lerp(
      std::lerp(at(left, top), at(left + 1U, top), fx), std::lerp(at(left, top + 1U), at(left + 1U, top + 1U), fx), fz
    );
  }

  void AddLight(
    std::vector<float>& lights,
    const float x,
    const float y,
    const float z,
    const float radius
  )
  {
    lights.insert(lights.end(), {x, y, z, radius, 1.0f, 1.0f, 1.0f, 0.0f, x, y, z, 0.0f});
  }

  /**
   * Whether a light of the data gives a cell at (x, y, z) anything (not: a cell at the very edge of its reach).
   */
  [[nodiscard]] bool Reaches(
    const float* const a,
    const float x,
    const float y,
    const float z
  )
  {
    const float to[3] = {a[8] - a[0], a[9] - a[1], a[10] - a[2]};
    const float square = to[0] * to[0] + to[1] * to[1] + to[2] * to[2];
    const float t = std::clamp(
      ((x - a[0]) * to[0] + (y - a[1]) * to[1] + (z - a[2]) * to[2]) / std::max(square, 0.0001f), 0.0f, 1.0f
    );
    const float d[3] = {a[0] + to[0] * t - x, a[1] + to[1] * t - y, a[2] + to[2] * t - z};
    const float reach = std::max(a[3], 1.5f);
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < reach * reach * 0.999f;
  }

  [[nodiscard]] FieldPlanInput Still()
  {
    FieldPlanInput in;
    in.window = {64.0f, 64.0f, 1.0f, kCells};
    in.sun = SunWork::Keep;
    in.sunOn = true;
    in.lean = kFieldLeanHeights;
    return in;
  }

  /**
   * A camera over (x, z) that looks `pitch` radians below the horizon, along z when `yaw` is 0.
   */
  [[nodiscard]] FieldView Camera(
    const float x,
    const float y,
    const float z,
    const float pitch,
    const float yaw = 0.0f
  )
  {
    constexpr float kAcross = 0.6f;
    constexpr float kUp = 0.35f;
    FieldView view;
    const float corners[4][2] = {{-kAcross, kUp}, {kAcross, kUp}, {kAcross, -kUp}, {-kAcross, -kUp}};
    for (int ray = 0; ray < 4; ++ray) {
      const float right = corners[ray][0];
      const float up = corners[ray][1];
      const float ahead = std::cos(pitch) + up * std::sin(pitch);
      const float dir[3] = {
        right * std::cos(yaw) + ahead * std::sin(yaw),
        -std::sin(pitch) + up * std::cos(pitch),
        ahead * std::cos(yaw) - right * std::sin(yaw)
      };
      const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
      const float pos[3] = {x, y, z};
      for (int axis = 0; axis < 3; ++axis) {
        view.dir[ray][axis] = dir[axis] / length;
        view.pos[ray][axis] = pos[axis] + view.dir[ray][axis];
      }
    }
    return view;
  }

  TEST(
    LightFieldPlan,
    TheGroundOfARectangleLiesWithinItsBounds
  )
  {
    const std::vector<std::uint32_t> words = Hills();
    HeightBounds bounds;
    bounds.Build(words, kSamples, kSamples);
    std::mt19937 random(7U);
    std::uniform_real_distribution<float> place(-40.0f, 300.0f);
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    for (int round = 0; round < 400; ++round) {
      const float x = place(random);
      const float z = place(random);
      const float width = share(random) * (round % 2 == 0 ? 12.0f : 200.0f);
      const HeightBounds::Range range = bounds.Over(x, z, x + width, z + width);
      for (int point = 0; point < 50; ++point) {
        const float height = Ground(words, x + width * share(random), z + width * share(random));
        ASSERT_GE(height, range.low - 0.001f);
        ASSERT_LE(height, range.high + 0.001f);
      }
    }
    // and they are the bounds of a small part, not of the map
    const HeightBounds::Range part = bounds.Over(30.0f, 30.0f, 34.0f, 34.0f);
    EXPECT_LT(part.high - part.low, 25.0f);
  }

  TEST(
    LightFieldPlan,
    EveryLightThatReachesACellIsInItsList
  )
  {
    const std::vector<std::uint32_t> words = Hills();
    HeightBounds bounds;
    bounds.Build(words, kSamples, kSamples);
    std::mt19937 random(11U);
    std::uniform_real_distribution<float> place(40.0f, 216.0f);
    std::uniform_real_distribution<float> over(-5.0f, 50.0f);
    std::uniform_real_distribution<float> radius(0.5f, 30.0f);
    std::vector<float> lights;
    for (int light = 0; light < 60; ++light) {
      const float x = place(random);
      const float z = place(random);
      AddLight(lights, x, Ground(words, x, z) + over(random), z, radius(random));
      if (light % 3 == 0) { // a beam: its other end
        lights[lights.size() - 4U] = x + over(random);
        lights[lights.size() - 2U] = z - over(random);
      }
    }
    for (const int lean : {kFieldLeanTiles, kFieldLeanLists, kFieldLeanHeights}) {
      FieldPlanInput in = Still();
      in.lights = lights;
      in.heights = &bounds;
      in.waterLow = 28.0f;
      in.waterHigh = 28.0f;
      in.lean = lean;
      FieldPlan plan;
      const std::uint32_t groups = plan.Make(in);
      ASSERT_EQ(groups, kAllGroups);
      std::size_t listed = 0;
      for (std::uint32_t group = 0; group < groups; ++group) {
        const Item item = Read(plan, group);
        const std::size_t block = (static_cast<std::size_t>(item.z / 4U) * kFieldMaxBlocks + item.x / 4U) * 4U;
        const auto list = plan.Words().subspan(plan.Words()[block], plan.Words()[block + 1U]);
        listed += item.lit ? list.size() : 0U;
        for (std::uint32_t cell = 0; cell < 64U; cell += 3U) {
          const float x = in.window.originX + static_cast<float>(item.x * 8U + cell % 8U) + 0.5f;
          const float z = in.window.originZ + static_cast<float>(item.z * 8U + cell / 8U) + 0.5f;
          const float ground = Ground(words, x, z);
          const float y = (item.layer == 0U ? ground : std::max(ground, 28.0f)) + kFieldLayerHeights[item.layer];
          for (std::uint32_t light = 0; light < lights.size() / 12U; ++light) {
            if (!Reaches(&lights[light * 12U], x, y, z)) {
              continue;
            }
            ASSERT_TRUE(item.lit);
            ASSERT_TRUE(
              std::ranges::any_of(
                list,
                [&](const std::uint32_t entry) {
              return (entry & 0xFFFFU) == light && (entry >> (16U + item.layer) & 1U) != 0U;
            }
              )
            ) << "light "
              << light << ", layer " << item.layer << ", step " << lean;
          }
        }
      }
      if (lean > kFieldLeanTiles) {
        EXPECT_LT(listed, groups * std::size_t{60}) << "the lists hold every light";
      }
    }
  }

  TEST(
    LightFieldPlan,
    ACasterNearATileIsInItsList
  )
  {
    std::vector<float> lights;
    AddLight(lights, 128.0f, 5.0f, 128.0f, 90.0f);
    std::vector<float> casters;
    std::mt19937 random(3U);
    std::uniform_real_distribution<float> place(50.0f, 210.0f);
    for (int caster = 0; caster < 40; ++caster) {
      const float half = 1.0f + static_cast<float>(caster % 5);
      const float w = 1.0f / (half * half);
      casters.insert(
        casters.end(),
        {place(random), 1.0f, place(random), 0.0f, half, 0.0f, 0.0f, w, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f}
      );
    }
    FieldPlanInput in = Still();
    in.lights = lights;
    in.casters = casters;
    in.shadows = true;
    in.lean = kFieldLeanLists;
    FieldPlan plan;
    const std::uint32_t groups = plan.Make(in);
    for (std::uint32_t group = 0; group < groups; ++group) {
      const Item item = Read(plan, group);
      if (!item.lit) {
        continue;
      }
      const std::size_t block = (static_cast<std::size_t>(item.z / 4U) * kFieldMaxBlocks + item.x / 4U) * 4U;
      const auto list = plan.Words().subspan(plan.Words()[block + 2U], plan.Words()[block + 3U]);
      const float x = in.window.originX + static_cast<float>(item.x) * 8.0f;
      const float z = in.window.originZ + static_cast<float>(item.z) * 8.0f;
      for (std::uint32_t caster = 0; caster < casters.size() / 16U; ++caster) {
        const float* const c = &casters[caster * 16U];
        const float reach = std::max(c[4], 1.0f) * 1.8f + 16.0f;
        if (c[0] + reach >= x && c[0] - reach <= x + 8.0f && c[2] + reach >= z && c[2] - reach <= z + 8.0f) {
          ASSERT_NE(std::ranges::find(list, caster), list.end());
        }
      }
    }
  }

  TEST(
    LightFieldPlan,
    WhatNothingChangesIsNotWorkedOutAgain
  )
  {
    FieldPlanInput in = Still();
    FieldPlan plan;
    EXPECT_EQ(plan.Make(in), kAllGroups);
    EXPECT_TRUE(Read(plan, 0U).march) << "a tile new in the window has no sun yet";
    ++in.frame;
    EXPECT_EQ(plan.Make(in), 0U);

    std::vector<float> lights;
    AddLight(lights, 100.0f, 0.3f, 100.0f, 2.9f);
    in.lights = lights;
    ++in.frame;
    const std::uint32_t lit = plan.Make(in);
    EXPECT_GT(lit, 0U);
    EXPECT_LE(lit, 20U);
    for (std::uint32_t group = 0; group < lit; ++group) {
      EXPECT_TRUE(Read(plan, group).lit);
      EXPECT_FALSE(Read(plan, group).march);
    }
    ++in.frame;
    EXPECT_EQ(plan.Make(in), lit) << "light is worked out every frame";
    in.lights = {};
    ++in.frame;
    EXPECT_EQ(plan.Make(in), lit) << "the tiles it left turn dark";
    ++in.frame;
    EXPECT_EQ(plan.Make(in), 0U);

    in.groundChanged = true;
    ++in.frame;
    EXPECT_EQ(plan.Make(in), kTiles * kTiles * 2U) << "the two lowest layers hold heights";
    in.groundChanged = false;
    plan.Forget();
    ++in.frame;
    EXPECT_EQ(plan.Make(in), kAllGroups);
  }

  TEST(
    LightFieldPlan,
    AMovedWindowKeepsTheSunOfTheTilesItHad
  )
  {
    FieldPlanInput in = Still();
    in.window.originX = -16.0f; // some of it left of the map
    FieldPlan plan;
    EXPECT_EQ(plan.Make(in), kAllGroups);
    in.window.originX += 16.0f;
    in.window.originZ -= 8.0f;
    ++in.frame;
    const std::uint32_t groups = plan.Make(in);
    EXPECT_EQ(groups, kTiles * kTiles * 2U) << "the upper layers hold zeroes at any place";
    for (std::uint32_t group = 0; group < groups; ++group) {
      const Item item = Read(plan, group);
      EXPECT_EQ(item.march, item.x >= kTiles - 2U || item.z == 0U) << item.x << ", " << item.z;
    }
    EXPECT_EQ(plan.HomeX(), 0U);
    EXPECT_EQ(plan.HomeZ(), 56U); // 7 tiles from the map's edge
  }

  TEST(
    LightFieldPlan,
    ASunThatMovesReachesEveryTileOnceInEightFrames
  )
  {
    FieldPlanInput in = Still();
    FieldPlan plan;
    EXPECT_EQ(plan.Make(in), kAllGroups);
    in.sun = SunWork::Refresh;
    std::vector<int> marched(kTiles * kTiles * 2U, 0);
    for (int frame = 0; frame < kSunRefreshFrames; ++frame) {
      ++in.frame;
      const std::uint32_t groups = plan.Make(in);
      EXPECT_EQ(groups, kTiles * kTiles * 2U / 8U);
      for (std::uint32_t group = 0; group < groups; ++group) {
        const Item item = Read(plan, group);
        EXPECT_TRUE(item.march);
        ++marched[(item.layer * kTiles + item.z) * kTiles + item.x];
      }
    }
    EXPECT_TRUE(std::ranges::all_of(marched, [](const int times) {
      return times == 1;
    }));
    in.sun = SunWork::March;
    ++in.frame;
    EXPECT_EQ(plan.Make(in), kTiles * kTiles * 2U);
  }

  TEST(
    LightFieldPlan,
    AShadowIsForgottenWithItsLight
  )
  {
    std::vector<float> lights;
    AddLight(lights, 100.0f, 0.3f, 100.0f, 2.0f);
    const std::vector<float> caster{
      100.0f, 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f
    };
    FieldPlanInput in = Still();
    in.casters = caster;
    in.shadows = true;
    const auto known = [&](FieldPlan& plan, const bool light) {
      in.lights = light ? std::span<const float>(lights) : std::span<const float>();
      ++in.frame;
      const std::uint32_t groups = plan.Make(in);
      bool all = groups != 0U;
      for (std::uint32_t group = 0; group < groups; ++group) {
        const Item item = Read(plan, group);
        all = all && item.lit && item.known;
      }
      return all;
    };
    FieldPlan plan;
    (void)plan.Make(in);
    EXPECT_FALSE(known(plan, true));
    EXPECT_TRUE(known(plan, true));
    EXPECT_FALSE(known(plan, false));
    EXPECT_FALSE(known(plan, true));
    EXPECT_TRUE(known(plan, true));
  }

  TEST(
    LightFieldPlan,
    WhateverTheViewShowsLiesInItsTiles
  )
  {
    const FieldWindow window{0.0f, 0.0f, 1.0f, 512U};
    std::mt19937 random(5U);
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    for (const float pitch : {1.5f, 1.1f, 0.7f, 0.4f, 0.2f}) {
      const FieldView view = Camera(250.0f, 90.0f, 200.0f, pitch);
      const FieldTileRows rows = FieldTilesInView(view, window, 10.0f, 1.0f);
      const FieldTileRows wide = FieldTilesInView(view, window, 10.0f, 25.0f);
      std::uint32_t shown = 0;
      for (std::uint32_t row = 0; row < kFieldMaxTiles; ++row) {
        shown += static_cast<std::uint32_t>(std::popcount(rows[row]));
        EXPECT_EQ(rows[row] & ~wide[row], 0U);
      }
      for (int round = 0; round < 20000; ++round) {
        const float u = share(random);
        const float v = share(random);
        const float along = share(random) * 600.0f;
        float point[3];
        for (int axis = 0; axis < 3; ++axis) {
          const float top = std::lerp(view.dir[0][axis], view.dir[1][axis], u);
          const float bottom = std::lerp(view.dir[3][axis], view.dir[2][axis], u);
          point[axis] = view.pos[0][axis] + std::lerp(top, bottom, v) * along;
        }
        if (point[1] < 10.0f || !(point[0] >= 0.0f && point[0] < 512.0f && point[2] >= 0.0f && point[2] < 512.0f)) {
          continue;
        }
        const auto x = static_cast<std::uint32_t>(point[0] / 8.0f);
        const auto z = static_cast<std::uint32_t>(point[2] / 8.0f);
        ASSERT_NE(rows[z] >> x & 1U, 0U) << "pitch " << pitch << " at " << point[0] << ", " << point[2];
      }
      if (pitch > 1.0f) {
        EXPECT_LT(shown, 1000U) << "of 4096 tiles";
      }
    }
  }

  TEST(
    LightFieldPlan,
    ATileOutOfViewWaitsUntilItIsShown
  )
  {
    const std::vector<std::uint32_t> flat((static_cast<std::size_t>(kSamples) * kSamples + 1U) / 2U, 0U);
    HeightBounds bounds;
    bounds.Build(flat, kSamples, kSamples);
    std::vector<float> lights;
    AddLight(lights, 128.0f, 2.0f, 128.0f, 200.0f); // all of the window
    FieldPlanInput in = Still();
    in.lights = lights;
    in.heights = &bounds;
    in.lean = kFieldLeanView;
    FieldView view = Camera(100.0f, 40.0f, 80.0f, 1.2f);
    in.view = &view;
    FieldPlan plan;
    const std::uint32_t first = plan.Make(in);
    EXPECT_LT(first, kAllGroups);
    // each tile the view shows runs in every frame, each one round it in one frame of two
    const FieldTileRows shown = FieldTilesInView(view, in.window, 0.0f, in.window.cellSize);
    const FieldTileRows wide = FieldTilesInView(view, in.window, 0.0f, in.window.cellSize + kFieldViewMargin);
    std::vector<int> times(kAllGroups, 0);
    for (int frame = 0; frame < 2; ++frame) {
      ++in.frame;
      const std::uint32_t groups = plan.Make(in);
      for (std::uint32_t group = 0; group < groups; ++group) {
        const Item item = Read(plan, group);
        ++times[(item.layer * kTiles + item.z) * kTiles + item.x];
      }
    }
    for (std::uint32_t z = 0; z < kTiles; ++z) {
      for (std::uint32_t x = 0; x < kTiles; ++x) {
        const int expected = (shown[z] >> x & 1U) != 0U ? 2 : (wide[z] >> x & 1U) != 0U ? 1 : 0;
        for (std::uint32_t layer = 0; layer < kFieldLayers; ++layer) {
          ASSERT_EQ(times[(layer * kTiles + z) * kTiles + x], expected) << x << ", " << z << ", layer " << layer;
        }
      }
    }
    // the camera jumps: what it shows then is worked out in the very frame, sun included
    view = Camera(150.0f, 40.0f, 130.0f, 1.2f);
    ++in.frame;
    const FieldTileRows then = FieldTilesInView(view, in.window, 0.0f, in.window.cellSize);
    std::vector<bool> ran(kAllGroups, false);
    const std::uint32_t groups = plan.Make(in);
    for (std::uint32_t group = 0; group < groups; ++group) {
      const Item item = Read(plan, group);
      ran[(item.layer * kTiles + item.z) * kTiles + item.x] = true;
      if (item.layer < 2U && (wide[item.z] >> item.x & 1U) == 0U) {
        EXPECT_TRUE(item.march);
      }
    }
    for (std::uint32_t z = 0; z < kTiles; ++z) {
      for (std::uint32_t x = 0; x < kTiles; ++x) {
        if ((then[z] >> x & 1U) != 0U) {
          EXPECT_TRUE(ran[z * kTiles + x]);
        }
      }
    }
  }

  /**
   * The sizes of the field by quality level: 48 tiles a side is no power of two.
   */
  constexpr std::uint32_t kSizes[] = {256U, 384U, 512U};

  TEST(
    LightFieldPlan,
    EverySizeFindsATileWhereItLeftIt
  )
  {
    struct Place
    {
      std::int32_t x = 0;
      std::int32_t z = 0;
      [[nodiscard]] bool operator==(const Place&) const = default;
    };
    for (const std::uint32_t cells : kSizes) {
      SCOPED_TRACE(cells);
      const auto tiles = static_cast<std::int32_t>(cells / kFieldTileCells);
      const std::size_t count = static_cast<std::size_t>(tiles) * tiles;
      // where the window's first tile is; the last ones lie far off any map
      const Place path[] = {
        {0, 0},
        {-1, 2},
        {-5, -3},
        {-tiles, 1},
        {-tiles - 1, -2 * tiles - 1},
        {3, -7},
        {2, -7},
        {99999, -100000},
        {100001, -99997},
        {100001 - tiles, -99997}
      };
      FieldPlanInput in = Still();
      in.window = {0.0f, 0.0f, 0.5f, cells};
      in.lean = kFieldLeanTiles;
      FieldPlan plan;
      std::vector<Place> memory(count * 2U); // whose sun each place of the memory holds
      for (std::size_t step = 0; step < std::size(path); ++step) {
        SCOPED_TRACE(step);
        const Place at = path[step];
        in.window.originX = static_cast<float>(at.x) * 4.0f;
        in.window.originZ = static_cast<float>(at.z) * 4.0f;
        ++in.frame;
        const std::uint32_t groups = plan.Make(in);
        ASSERT_LT(plan.HomeX(), cells);
        ASSERT_LT(plan.HomeZ(), cells);
        std::vector<int> seen(count * kFieldLayers, 0);
        std::size_t marched = 0;
        for (std::uint32_t group = 0; group < groups; ++group) {
          const Item item = Read(plan, group);
          ASSERT_LT(item.x, cells / kFieldTileCells);
          ASSERT_LT(item.z, cells / kFieldTileCells);
          ASSERT_LT(item.layer, kFieldLayers);
          ++seen[(static_cast<std::size_t>(item.layer) * tiles + item.z) * tiles + item.x];
          if (item.layer >= 2U) {
            continue;
          }
          // the place as the shader finds it, for the tile's first cell and its last
          const std::uint32_t homeX = (item.x * 8U + plan.HomeX()) % cells;
          const std::uint32_t homeZ = (item.z * 8U + plan.HomeZ()) % cells;
          ASSERT_EQ((item.x * 8U + 7U + plan.HomeX()) % cells, homeX + 7U);
          ASSERT_EQ((item.z * 8U + 7U + plan.HomeZ()) % cells, homeZ + 7U);
          Place& held = memory[(static_cast<std::size_t>(item.layer) * tiles + homeZ / 8U) * tiles + homeX / 8U];
          const Place tile{at.x + static_cast<std::int32_t>(item.x), at.z + static_cast<std::int32_t>(item.z)};
          if (item.march) {
            held = tile;
            ++marched;
          } else {
            ASSERT_EQ(held, tile);
          }
        }
        for (std::size_t tile = 0; tile < seen.size(); ++tile) {
          ASSERT_EQ(seen[tile], tile < count * 2U || step == 0U ? 1 : 0) << "tile " << tile;
        }
        std::size_t kept = 0;
        if (step != 0U) {
          const std::int32_t alongX = std::max(tiles - std::abs(at.x - path[step - 1U].x), 0);
          const std::int32_t alongZ = std::max(tiles - std::abs(at.z - path[step - 1U].z), 0);
          kept = static_cast<std::size_t>(alongX) * alongZ;
        }
        EXPECT_EQ(marched, (count - kept) * 2U);
      }
    }
  }

  TEST(
    LightFieldPlan,
    EverySizeHasItsBlocks
  )
  {
    for (const std::uint32_t cells : kSizes) {
      SCOPED_TRACE(cells);
      const std::uint32_t tiles = cells / kFieldTileCells;
      FieldPlanInput in = Still();
      in.window = {-200.0f, 40.0f, 0.5f, cells};
      in.lean = kFieldLeanLists;
      // a light in the middle of a tile that reaches none of the next: tiles all over the window, and its last one
      std::vector<float> lights;
      std::vector<std::uint32_t> lightOf(static_cast<std::size_t>(tiles) * tiles, ~0U);
      std::uint32_t placed = 0;
      for (std::uint32_t index = 0; index < 32U; ++index) {
        const std::uint32_t x = index == 31U ? tiles - 1U : index * 7U % tiles;
        const std::uint32_t z = index == 31U ? tiles - 1U : (index * 11U + 3U) % tiles;
        std::uint32_t& light = lightOf[static_cast<std::size_t>(z) * tiles + x];
        if (light == ~0U) {
          light = placed++;
          AddLight(
            lights,
            in.window.originX + static_cast<float>(x) * 4.0f + 2.0f,
            1.0f,
            in.window.originZ + static_cast<float>(z) * 4.0f + 2.0f,
            1.0f
          );
        }
      }
      in.lights = lights;
      FieldPlan plan;
      const std::uint32_t groups = plan.Make(in);
      ASSERT_EQ(groups, tiles * tiles * kFieldLayers);
      std::uint32_t lit = 0;
      for (std::uint32_t group = 0; group < groups; ++group) {
        const Item item = Read(plan, group);
        const std::uint32_t light = lightOf[static_cast<std::size_t>(item.z) * tiles + item.x];
        ASSERT_EQ(item.lit, light != ~0U) << item.x << ", " << item.z;
        if (!item.lit) {
          continue;
        }
        ++lit;
        const std::size_t block = (static_cast<std::size_t>(item.z / 4U) * kFieldMaxBlocks + item.x / 4U) * 4U;
        ASSERT_LE(plan.Words()[block] + plan.Words()[block + 1U], plan.Words().size());
        const auto list = plan.Words().subspan(plan.Words()[block], plan.Words()[block + 1U]);
        ASSERT_TRUE(std::ranges::any_of(list, [&](const std::uint32_t entry) {
          return (entry & 0xFFFFU) == light;
        }));
      }
      EXPECT_EQ(lit, placed * kFieldLayers);
    }
  }

  TEST(
    LightFieldPlan,
    TwoViewsKeepWhatIsRoundEachUpToDate
  )
  {
    const std::vector<std::uint32_t> flat((static_cast<std::size_t>(kSamples) * kSamples + 1U) / 2U, 0U);
    HeightBounds bounds;
    bounds.Build(flat, kSamples, kSamples);
    std::vector<float> lights;
    AddLight(lights, 128.0f, 2.0f, 128.0f, 900.0f); // everything
    const std::vector<float> caster{
      100.0f, 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f
    };
    const FieldView views[2] = {Camera(100.0f, 40.0f, 80.0f, 1.2f), Camera(170.0f, 40.0f, 130.0f, 1.2f)};
    // how far the second view's window lies from the first's: none, a part of it, all of it
    for (const int lean : {kFieldLeanView, kFieldLeanRest}) {
      SCOPED_TRACE(lean);
      for (const float apart : {0.0f, 64.0f, 128.0f}) {
        SCOPED_TRACE(apart);
        FieldPlanInput in = Still();
        in.lights = lights;
        in.casters = caster;
        in.shadows = true;
        in.heights = &bounds;
        in.lean = lean;
        const FieldWindow windows[2] = {{64.0f, 64.0f, 1.0f, kCells}, {64.0f + apart, 64.0f, 1.0f, kCells}};
        FieldPlan plan;
        std::vector<bool> ranBefore(kAllGroups, false); // in the other view's run
        std::size_t shared = 0;
        for (int frame = 0; frame < 6; ++frame) {
          SCOPED_TRACE(frame);
          // the tiles of the first view that tested their lights, in its run or in the other view's
          std::vector<bool> tested(kAllGroups, false);
          FieldTileRows first{};
          for (int number = 0; number < 2; ++number) {
            in.window = windows[number];
            in.view = &views[number];
            ++in.frame;
            const FieldTileRows shown = FieldTilesInView(views[number], in.window, 0.0f, 1.0f);
            const FieldTileRows wide = FieldTilesInView(views[number], in.window, 0.0f, 1.0f + kFieldViewMargin);
            first = number == 0 ? wide : first;
            std::vector<bool> ran(kAllGroups, false);
            const std::uint32_t groups = plan.Make(in);
            for (std::uint32_t group = 0; group < groups; ++group) {
              const Item item = Read(plan, group);
              const std::size_t at = static_cast<std::size_t>(item.layer * kTiles + item.z) * kTiles + item.x;
              ran[at] = true;
              const float x = in.window.originX + static_cast<float>(item.x) * 8.0f;
              const std::int64_t inFirst = std::lround((x - windows[0].originX) / 8.0f);
              if (item.turn && inFirst >= 0 && inFirst < static_cast<std::int64_t>(kTiles)) {
                const std::size_t tile = static_cast<std::size_t>(item.layer * kTiles + item.z) * kTiles;
                tested[tile + static_cast<std::size_t>(inFirst)] = true;
              }
              // a tile of both windows keeps its shadow whatever the other view shows
              if (frame > 0 && x >= windows[1].originX && x < windows[0].originX + static_cast<float>(kCells)) {
                EXPECT_TRUE(item.known) << item.x << ", " << item.z << ", layer " << item.layer;
                ++shared;
              }
            }
            for (std::size_t at = 0; at < ran.size(); ++at) {
              const std::uint64_t column = std::uint64_t{1} << (at % kTiles);
              const std::size_t row = at / kTiles % kTiles;
              // each window moved since the last run, so all of what is round the view ran
              if ((shown[row] & column) != 0U || (apart > 0.0f && (wide[row] & column) != 0U)) {
                // one that rests, as both views show it and nothing changes, takes turns with the other view's run
                EXPECT_TRUE(ran[at] || (lean == kFieldLeanRest && ranBefore[at]))
                  << "view " << number << ", tile " << at;
              }
            }
            ranBefore = ran;
          }
          for (std::size_t at = 0; at < tested.size(); ++at) {
            if ((first[at / kTiles % kTiles] >> (at % kTiles) & 1U) != 0U) {
              EXPECT_TRUE(tested[at]) << "tile " << at << " of the first view never has its turn";
            }
          }
        }
        EXPECT_EQ(shared != 0U, apart < 128.0f);
      }
    }
  }

  TEST(
    LightFieldPlan,
    OnlyTheTilesALightReachesWakeUpWithIt
  )
  {
    const std::vector<std::uint32_t> words = Hills();
    HeightBounds bounds;
    bounds.Build(words, kSamples, kSamples);
    FieldPlanInput in = Still();
    in.heights = &bounds;
    in.lean = kFieldLeanRest;
    std::vector<float> lights;
    AddLight(lights, 80.0f, Ground(words, 80.0f, 80.0f) + 2.0f, 80.0f, 6.0f);
    AddLight(lights, 170.0f, Ground(words, 170.0f, 170.0f) + 2.0f, 170.0f, 6.0f); // tiles 12 to 14
    AddLight(lights, 188.0f, Ground(words, 188.0f, 188.0f) + 2.0f, 188.0f, 3.0f); // tile 15, of the same block
    const auto lit = [](const FieldPlan& plan, const std::uint32_t groups) {
      std::uint32_t count = 0;
      for (std::uint32_t group = 0; group < groups; ++group) {
        count += Read(plan, group).lit ? 1U : 0U;
      }
      return count;
    };
    FieldPlan plan;
    in.lights = lights;
    ++in.frame;
    const std::uint32_t all = lit(plan, plan.Make(in));
    ASSERT_GT(all, 0U);
    ++in.frame;
    const std::uint32_t half = lit(plan, plan.Make(in));
    ++in.frame;
    EXPECT_EQ(half + lit(plan, plan.Make(in)), all) << "each layer of a tile on its turn";
    for (int frame = 0; frame < kFieldRunsToRest; ++frame) {
      ++in.frame;
      static_cast<void>(plan.Make(in));
    }
    ++in.frame;
    EXPECT_EQ(plan.Make(in), 0U);
    // the same lights in another order are no change; one that flickers wakes the tiles it reaches
    std::rotate(lights.begin(), lights.begin() + 12, lights.end());
    in.lights = lights;
    ++in.frame;
    EXPECT_EQ(plan.Make(in), 0U);
    lights[4] = 0.5f;
    ++in.frame;
    const std::uint32_t groups = plan.Make(in);
    ASSERT_GT(groups, 0U);
    for (std::uint32_t group = 0; group < groups; ++group) {
      const Item item = Read(plan, group);
      EXPECT_TRUE(item.x >= 12U && item.x <= 14U && item.z >= 12U && item.z <= 14U) << item.x << ", " << item.z;
    }
    ++in.frame;
    in.groundChanged = true;
    EXPECT_EQ(lit(plan, plan.Make(in)), all);
  }

  TEST(
    LightFieldPlan,
    ATileThatComesBackIsWorkedOutAnew
  )
  {
    const std::vector<std::uint32_t> flat((static_cast<std::size_t>(kSamples) * kSamples + 1U) / 2U, 0U);
    HeightBounds bounds;
    bounds.Build(flat, kSamples, kSamples);
    std::vector<float> lights;
    AddLight(lights, 128.0f, 2.0f, 128.0f, 900.0f); // everything
    FieldPlanInput in = Still();
    in.lights = lights;
    in.heights = &bounds;
    in.lean = kFieldLeanRest;
    const FieldView here = Camera(80.0f, 16.0f, 70.0f, 1.2f);
    const FieldView away = Camera(175.0f, 16.0f, 170.0f, 1.2f);
    const FieldTileRows shown = FieldTilesInView(here, in.window, 0.0f, 1.0f);
    const FieldTileRows other = FieldTilesInView(away, in.window, 0.0f, 1.0f + kFieldViewMargin);
    FieldPlan plan;
    const auto runs = [&](const FieldView& view) {
      in.view = &view;
      ++in.frame;
      FieldTileRows rows{}; // the tiles whose five layers all ran
      std::array<std::uint32_t, static_cast<std::size_t>(kTiles) * kTiles> layers{};
      const std::uint32_t groups = plan.Make(in);
      for (std::uint32_t group = 0; group < groups; ++group) {
        const Item item = Read(plan, group);
        std::uint32_t& count = layers[static_cast<std::size_t>(item.z) * kTiles + item.x];
        rows[item.z] |= ++count == kFieldLayers ? std::uint64_t{1} << item.x : 0U;
      }
      return rows;
    };
    for (int frame = 0; frame < kFieldRunsToRest + 2; ++frame) { // until they rest on their turn too
      static_cast<void>(runs(here));
    }
    in.groundChanged = true; // while the view is elsewhere
    static_cast<void>(runs(away));
    in.groundChanged = false;
    const FieldTileRows back = runs(here);
    std::uint32_t tiles = 0;
    for (std::uint32_t row = 0; row < kTiles; ++row) {
      const std::uint64_t left = shown[row] & ~other[row];
      tiles += static_cast<std::uint32_t>(std::popcount(left));
      EXPECT_EQ(back[row] & left, left) << "row " << row;
    }
    EXPECT_GT(tiles, 0U);
  }

  TEST(
    LightFieldPlan,
    ALowCameraThatPansAndTurnsReadsNothingOld
  )
  {
    constexpr int kFrames = 120;
    constexpr std::uint32_t kWide = 256U;
    constexpr std::uint32_t kWideTiles = kWide / kFieldTileCells;
    constexpr std::size_t kWideGroups = static_cast<std::size_t>(kWideTiles) * kWideTiles * kFieldLayers;
    const std::vector<std::uint32_t> words = Hills();
    HeightBounds bounds;
    bounds.Build(words, kSamples, kSamples);
    struct Held // by a tile of the atlas: whose values, of which frame
    {
      std::int32_t x = 0;
      std::int32_t z = 0;
      int frame = -1;
      bool dark = false;
    };
    std::vector<Held> atlas(kWideGroups);
    std::vector<Held> suns(static_cast<std::size_t>(kWideTiles) * kWideTiles * 2U);
    std::mt19937 random(31U);
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    std::vector<std::array<float, 4>> sources;
    for (int light = 0; light < 24; ++light) {
      const float x = 20.0f + 216.0f * share(random);
      const float z = 20.0f + 216.0f * share(random);
      sources.push_back({x, Ground(words, x, z) + 12.0f * share(random), z, 3.0f + 12.0f * share(random)});
    }
    for (const int lean : {kFieldLeanView, kFieldLeanRest}) {
      SCOPED_TRACE(lean);
      std::ranges::fill(atlas, Held{});
      std::ranges::fill(suns, Held{});
      FieldPlanInput in = Still();
      in.heights = &bounds;
      in.lean = lean;
      FieldPlan plan;
      std::size_t ran = 0;
      std::size_t kept = 0;
      int changed = 0;
      int sunChanged = 0;
      std::size_t rested = 0;
      std::vector<std::vector<float>> played; // the lights of each frame
      for (int frame = 0; frame < kFrames; ++frame) {
        SCOPED_TRACE(frame);
        // round the map, turning a little faster, with a jump to its other side; then the camera stands still, and at
        // last it sways, so what is at the view's edge leaves it and comes back
        const float now = frame < 60 ? static_cast<float>(frame)
          : frame < 80               ? 60.0f
                                     : 60.0f + 0.4f * std::sin(static_cast<float>(frame - 80) * 0.7f);
        const float round = 0.07f * now + (frame >= 20 ? 3.0f : 0.0f);
        const float yaw = 0.11f * now;
        const float pitch = 0.32f + 0.08f * std::sin(now * 0.2f);
        const float x = 128.0f + 60.0f * std::cos(round);
        const float z = 128.0f + 60.0f * std::sin(round);
        const float y = 72.0f;
        const FieldView view = Camera(x, y, z, pitch, yaw);
        std::vector<float> lights; // every other one drifts, and some are out for a while
        for (std::size_t light = 0; light < sources.size(); ++light) {
          if ((static_cast<std::size_t>(frame) / 7U + light) % 3U != 0U) {
            const std::array<float, 4>& source = sources[light];
            const float drift = light % 2U != 0U ? 0.4f * static_cast<float>(frame) : 0.0f;
            AddLight(lights, source[0] + drift, source[1], source[2], source[3]);
          }
        }
        played.push_back(lights);
        in.lights = lights;
        in.view = &view;
        in.window = {
          std::floor((x + 80.0f * std::sin(yaw) - 128.0f) / 8.0f) * 8.0f,
          std::floor((z + 80.0f * std::cos(yaw) - 128.0f) / 8.0f) * 8.0f,
          1.0f,
          kWide
        };
        const float span = static_cast<float>(kWide);
        const float left = in.window.originX;
        const float top = in.window.originZ;
        in.viewLow = bounds.Over(left, top, left + span, top + span).low;
        in.sun = frame == 0 || frame == 30 ? SunWork::March : SunWork::Keep;
        in.groundChanged = frame == 45;
        changed = frame == 30 || frame == 45 ? frame : changed;
        sunChanged = frame == 30 ? frame : sunChanged;
        ++in.frame;
        const std::uint32_t groups = plan.Make(in);
        ran += groups;
        const auto firstX = static_cast<std::int32_t>(std::lround(left / 8.0f));
        const auto firstZ = static_cast<std::int32_t>(std::lround(top / 8.0f));
        for (std::uint32_t group = 0; group < groups; ++group) {
          const Item item = Read(plan, group);
          const Held tile{
            firstX + static_cast<std::int32_t>(item.x), firstZ + static_cast<std::int32_t>(item.z), frame, !item.lit
          };
          atlas[static_cast<std::size_t>(item.layer * kWideTiles + item.z) * kWideTiles + item.x] = tile;
          if (item.layer < 2U) {
            const std::uint32_t homeX = (item.x * 8U + plan.HomeX()) % kWide / 8U;
            const std::uint32_t homeZ = (item.z * 8U + plan.HomeZ()) % kWide / 8U;
            Held& sun = suns[static_cast<std::size_t>(item.layer * kWideTiles + homeZ) * kWideTiles + homeX];
            if (item.march) {
              sun = tile;
            }
            ASSERT_TRUE(sun.x == tile.x && sun.z == tile.z && sun.frame >= sunChanged) << "the sun of another tile";
          }
        }

        // the tiles that points of the view read, half a cell to each side of them
        std::vector<bool> reads(static_cast<std::size_t>(kWideTiles) * kWideTiles, false);
        for (int point = 0; point < 6000; ++point) {
          const float u = share(random);
          const float v = share(random);
          const float along = share(random) * 330.0f;
          float at[3];
          for (int axis = 0; axis < 3; ++axis) {
            const float upper = std::lerp(view.dir[0][axis], view.dir[1][axis], u);
            const float lower = std::lerp(view.dir[3][axis], view.dir[2][axis], u);
            at[axis] = view.pos[0][axis] + std::lerp(upper, lower, v) * along;
          }
          if (at[1] < Ground(words, at[0], at[2])) {
            continue;
          }
          for (const float side : {-0.5f, 0.5f}) {
            for (const float down : {-0.5f, 0.5f}) {
              const float tileX = std::floor((at[0] + side - left) / 8.0f);
              const float tileZ = std::floor((at[2] + down - top) / 8.0f);
              if (std::min(tileX, tileZ) >= 0.0f && std::max(tileX, tileZ) < static_cast<float>(kWideTiles)) {
                reads[static_cast<std::size_t>(tileZ) * kWideTiles + static_cast<std::size_t>(tileX)] = true;
              }
            }
          }
        }
        for (std::uint32_t index = 0; index < reads.size() * kFieldLayers; ++index) {
          const std::uint32_t tileX = index % kWideTiles;
          const std::uint32_t tileZ = index / kWideTiles % kWideTiles;
          const std::uint32_t layer = index / (kWideTiles * kWideTiles);
          if (!reads[static_cast<std::size_t>(tileZ) * kWideTiles + tileX]) {
            continue;
          }
          const Held& held = atlas[index];
          ASSERT_GE(held.frame, 0) << "never worked out: " << tileX << ", " << tileZ << ", layer " << layer;
          if (held.frame != frame) {
            ++kept;
            ASSERT_TRUE(held.dark || lean == kFieldLeanRest)
              << "old light in " << tileX << ", " << tileZ << ", layer " << layer;
            rested += held.dark ? 0U : 1U;
            if (layer < 2U || !held.dark) { // the upper layers hold zeroes at any place
              ASSERT_EQ(held.x, firstX + static_cast<std::int32_t>(tileX));
              ASSERT_EQ(held.z, firstZ + static_cast<std::int32_t>(tileZ));
              ASSERT_GE(held.frame, changed) << "old ground or sun";
            }
          }
          for (std::uint32_t cell = 0; (held.dark || held.frame != frame) && cell < 64U; cell += 5U) {
            const float cellX = left + static_cast<float>(tileX * 8U + cell % 8U) + 0.5f;
            const float cellZ = top + static_cast<float>(tileZ * 8U + cell / 8U) + 0.5f;
            const float cellY = Ground(words, cellX, cellZ) + kFieldLayerHeights[layer];
            // the lights the cell has now: none, or those it had when the tile was worked out
            const auto reaching = [&](const std::vector<float>& from) {
              std::vector<float> found;
              for (std::size_t light = 0; light < from.size(); light += 12U) {
                if (Reaches(&from[light], cellX, cellY, cellZ)) {
                  found.insert(found.end(), &from[light], &from[light] + 12);
                }
              }
              return found;
            };
            const std::vector<float> had =
              held.dark ? std::vector<float>() : reaching(played[static_cast<std::size_t>(held.frame)]);
            ASSERT_EQ(reaching(lights), had) << "other lights in " << tileX << ", " << tileZ << ", layer " << layer;
          }
        }
      }
      EXPECT_GT(kept, 0U);
      EXPECT_EQ(rested != 0U, lean == kFieldLeanRest);
      EXPECT_LT(ran, kWideGroups * kFrames / 2U);
    }
  }
} // namespace
