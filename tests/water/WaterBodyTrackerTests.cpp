// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The body tracker of the water simulation (src/moho/terrain/water/HullDisplacement.h): a body that stays at the pose
// its bins were worked out from is only kept (Hold), one that moved goes through Update and emits the change. Pure C++.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

#include <gtest/gtest.h>

#include "moho/terrain/water/WaterSourceMask.h"
#include "moho/terrain/water/HullDisplacement.h"
#include "moho/terrain/water/HullFoot.h"
#include "moho/terrain/water/WaterlineGrid.h"

TEST(
  WaterBodyTracker,
  UsesACrossingHullOnlyWhenTheDistantMeshEndsAtTheWaterline
)
{
  using moho::water::MissingHullDraft;
  EXPECT_TRUE(MissingHullDraft(0.0f, -1.5f, 13.0f));
  EXPECT_TRUE(MissingHullDraft(-6.1e-8f, -1.5f, 13.0f)); // UEF frigate
  EXPECT_TRUE(MissingHullDraft(6.1e-8f, -1.5f, 13.0f));
  EXPECT_FALSE(MissingHullDraft(-0.01f, -1.5f, 13.0f));
  EXPECT_FALSE(MissingHullDraft(0.4f, -1.5f, 13.0f));
  EXPECT_FALSE(MissingHullDraft(0.0f, 0.0f, 13.0f));
  EXPECT_FALSE(MissingHullDraft(0.0f, -1.5f, -0.2f));
}

namespace
{
  void Check(
    const bool condition,
    const char* const what
  )
  {
    EXPECT_TRUE(condition) << what;
  }

  moho::water::BodyPose PoseAt(
    const float x,
    const void* const shape
  )
  {
    moho::water::BodyPose pose;
    pose.values[0] = x;
    pose.values[7] = pose.values[8] = pose.values[9] = 1.0f;
    pose.shape = shape;
    return pose;
  }
} // namespace

TEST(
  WaterBodyTracker,
  WeightsTheWaterlineByTheBeamInWorldUnits
)
{
  using namespace moho::water;
  HullFoot hull;
  hull.nx = 4;
  hull.nz = 12;
  hull.cellX = 0.75f;
  hull.cellZ = 1.0f;
  const float layer = WakeLayer(hull, 1.0f, 1.0f);
  EXPECT_NEAR(layer, 0.24f, 1e-6f);
  EXPECT_FLOAT_EQ(WakeLayer(hull, 0.25f, 1.0f), 0.18f);
  EXPECT_FLOAT_EQ(WakeLayer(hull, 2.0f, 1.0f), 0.32f);
  EXPECT_FLOAT_EQ(WakeLayer(hull, 2.0f, 0.25f), layer);
  EXPECT_FLOAT_EQ(WakeDraft(0.0f, layer), 0.0f);
  EXPECT_GT(WakeDraft(0.1f, layer), 0.1f);
  EXPECT_FLOAT_EQ(WakeDraft(layer, layer), layer);
  EXPECT_GT(WakeDraft(1.0f, layer), WakeDraft(0.5f, layer));
  EXPECT_LT(WakeDraft(1.0f, layer), 2.0f * layer);
}

TEST(
  WaterBodyTracker,
  BroadHullsEaseTheWashWithoutChangingTheBow
)
{
  using namespace moho::water;
  HullFoot hull;
  hull.nx = 4;
  hull.nz = 12;
  const float narrow = WakeWashFoam(hull, 0.5f, 1.0f);
  const float broad = WakeWashFoam(hull, 1.0f, 1.0f);
  EXPECT_FLOAT_EQ(narrow, kBodyWashFoam);
  EXPECT_GT(broad, kBodyBowFoam);
  EXPECT_LT(broad, WakeWashFoam(hull, 0.75f, 1.0f));
  EXPECT_FLOAT_EQ(broad, WakeWashFoam(hull, 2.0f, 1.0f));
  EXPECT_FLOAT_EQ(BodyFoam(0.0f, broad), 0.0f);
  EXPECT_FLOAT_EQ(BodyFoam(0.5f, broad), 0.5f * kBodyBowFoam);
  EXPECT_FLOAT_EQ(BodyFoam(-0.5f, narrow), 0.5f * kBodyWashFoam);
  EXPECT_LT(BodyFoam(-0.5f, broad), BodyFoam(-0.5f, narrow));
  EXPECT_FLOAT_EQ(BodyFoam(-0.5f, broad), BodyFoam(-0.125f, broad) + BodyFoam(-0.375f, broad));
}

TEST(
  WaterBodyTracker,
  AShipOpensTheWakeAtItsShouldersWithoutDoublingTheSternTrail
)
{
  using namespace moho::water;
  HullFoot hull;
  hull.nx = 4;
  hull.nz = 12;
  const float wash = WakeWashFoam(hull, 1.f, 1.f);
  const auto still = HullWakeResponse(hull, 1.f, 1.f, 0.f, 0.f);
  const auto slow = HullWakeResponse(hull, 1.f, 1.f, 1.f, 0.f);
  const auto fast = HullWakeResponse(hull, 1.f, 1.f, 5.f, 0.f);
  const auto turned = HullWakeResponse(hull, 1.f, 1.f, 0.f, -5.f);
  const auto longShip = HullWakeResponse(hull, 1.f, 2.f, 5.f, 0.f);
  EXPECT_FLOAT_EQ(still.push, 1.f);
  EXPECT_FLOAT_EQ(still.Foam(0.f, 0.f, -1.f), wash);
  EXPECT_FLOAT_EQ(still.Foam(0.f, 0.f, 1.f), kBodyBowFoam);
  EXPECT_FLOAT_EQ(still.Offset(2.f, 1.f), 0.f);
  EXPECT_FLOAT_EQ(fast.Offset(2.f, 0.f), 0.f);
  EXPECT_GT(fast.Offset(2.f, 1.f), slow.Offset(2.f, 1.f));
  EXPECT_FLOAT_EQ(fast.Offset(2.f, 1.f), -fast.Offset(2.f, -1.f));
  EXPECT_FLOAT_EQ(fast.Offset(2.f, 1.f), turned.Offset(1.f, -2.f));
  EXPECT_LE(fast.Offset(2.f, 4.f), kBodyRadius);
  EXPECT_GT(fast.Foam(2.f, 1.f, 1.f), fast.Foam(2.f, 0.f, 1.f));
  const auto narrow = HullWakeResponse(hull, 0.25f, 1.f, 5.f, 0.f);
  EXPECT_LT(narrow.Offset(2.f, 0.75f), 0.f);
  EXPECT_GE(narrow.Offset(2.f, 0.75f), -narrow.reach);
  EXPECT_FLOAT_EQ(narrow.Offset(2.f, -0.5f), 0.f);
  EXPECT_GT(narrow.Contact(4.f, 0.f, 1.f), fast.Contact(4.f, 0.f, 1.f));
  EXPECT_FLOAT_EQ(fast.Contact(-4.f, 0.f, 1.f), 0.f);
  EXPECT_FLOAT_EQ(fast.Contact(4.f, 0.f, -1.f), 0.f);
  EXPECT_FLOAT_EQ(still.Contact(4.f, 0.f, 1.f), 0.f);
  EXPECT_GT(fast.Contact(4.f, 1.f, 1.f), slow.Contact(4.f, 1.f, 1.f));
  EXPECT_FLOAT_EQ(fast.Contact(4.f, 1.f, 1.f), turned.Contact(1.f, -4.f, 1.f));
  EXPECT_FLOAT_EQ(fast.Contact(4.f, 1.f, 1.f), 2.f * fast.Contact(4.f, 1.f, 0.5f));
  EXPECT_FLOAT_EQ(narrow.push, fast.push);
  EXPECT_LT(slow.push, fast.push);
  EXPECT_LT(longShip.push, fast.push);
  EXPECT_LT(slow.Foam(4.f, 0.f, 1.f), fast.Foam(4.f, 0.f, 1.f));
  EXPECT_LT(fast.Foam(-4.f, 0.f, -1.f), fast.Foam(-4.f, 2.f, -1.f));
  EXPECT_LE(fast.Foam(-4.f, 2.f, -1.f), wash);
  EXPECT_FLOAT_EQ(fast.Foam(-4.f, 2.f, -1.f), turned.Foam(2.f, 4.f, -1.f));
  EXPECT_FLOAT_EQ(fast.Foam(-4.f, -2.f, -1.f), fast.Foam(-4.f, 2.f, -1.f));
  EXPECT_FLOAT_EQ(fast.Foam(0.f, 0.f, 0.f), 0.f);
  // A deferred water step carries the sum of the missed volume changes.
  EXPECT_FLOAT_EQ(fast.Foam(-2.f, 1.f, -1.f), 2.f * fast.Foam(-2.f, 1.f, -0.5f));
}

TEST(
  WaterBodyTracker,
  TheTwoSidesOfAWakeStillBalance
)
{
  using namespace moho::water;
  HullFoot hull;
  hull.nx = hull.nz = 1;
  hull.has[0] = true;
  hull.bottom[0] = -0.8f;
  hull.top[0] = 0.2f;
  const auto rotate = [](float x, float y, float z, float& wx, float& wy, float& wz) {
    wx = x;
    wy = y;
    wz = z;
  };
  BodyTracker tracker;
  std::vector<BodyBin> bins;
  std::vector<float> changes;
  const auto sample = [&](float x, float y) {
    bins.clear();
    BodyBins(hull, x, y, 0.f, 1.f, 1.f, 1.f, 0.f, rotate, bins);
    tracker.BeginFrame();
    tracker.Update(&hull, bins, [&](float, float, float d) {
      changes.push_back(d);
    });
    tracker.EndFrame();
  };
  sample(0.f, 0.f);
  sample(1.f, 0.f);
  const float draft = WakeDraft(0.8f, WakeLayer(hull, 1.f, 1.f));
  ASSERT_EQ(changes.size(), 2U);
  EXPECT_FLOAT_EQ(changes[0], -draft);
  EXPECT_FLOAT_EQ(changes[1], draft);
  sample(1.f, 0.f);
  EXPECT_EQ(changes.size(), 2U);
  sample(1.f, 2.f);
  EXPECT_TRUE(bins.empty());
}

TEST(
  WaterBodyTracker,
  HoldsAStillBodyAndUpdatesAMovedOne
)
{
  using moho::water::BodyBin;
  using moho::water::BodyTracker;
  int shapeA = 0;
  int shapeB = 0;
  int body = 0;
  BodyTracker tracker;
  int emitted = 0;
  const auto emit = [&](const float, const float, const float) {
    ++emitted;
  };

  tracker.BeginFrame();
  Check(!tracker.Hold(&body, PoseAt(1.0f, &shapeA)), "a body never seen is not held");
  std::vector<BodyBin> bins = {{0, 0, 1.0f}, {1, 0, 2.0f}};
  tracker.Update(&body, bins, emit);
  tracker.Remember(&body, PoseAt(1.0f, &shapeA));
  Check(emitted == 0, "the first update of a body emits nothing");
  tracker.EndFrame();
  Check(tracker.Size() == 1, "the body is tracked");

  tracker.BeginFrame();
  Check(tracker.Hold(&body, PoseAt(1.0f, &shapeA)), "the same pose is held");
  tracker.EndFrame();
  Check(tracker.Size() == 1, "a held body is kept by EndFrame");

  tracker.BeginFrame();
  Check(!tracker.Hold(&body, PoseAt(1.5f, &shapeA)), "another position is not held");
  Check(!tracker.Hold(&body, PoseAt(1.0f, &shapeB)), "another shape is not held");
  bins = {{0, 0, 1.0f}, {1, 0, 3.0f}, {2, 0, 0.5f}};
  tracker.Update(&body, bins, emit);
  Check(emitted == 2, "the moved body emits the two bins that changed");
  Check(!tracker.Hold(&body, PoseAt(1.5f, &shapeA)), "after an Update the old pose does not hold until Remember");
  tracker.Remember(&body, PoseAt(1.5f, &shapeA));
  tracker.EndFrame();

  tracker.BeginFrame();
  Check(tracker.Hold(&body, PoseAt(1.5f, &shapeA)), "the new pose is held");
  tracker.EndFrame();

  tracker.BeginFrame();
  tracker.EndFrame();
  Check(tracker.Size() == 0, "a body that is neither held nor updated is forgotten");

  tracker.BeginFrame();
  Check(!tracker.Hold(&body, PoseAt(1.5f, &shapeA)), "a forgotten body is not held");
}

TEST(
  WaterBodyTracker,
  WorksABodyOutWhenItMoves
)
{
  using moho::water::BodyBin;
  using moho::water::BodyTracker;
  int shapeA = 0;
  int shapeB = 0;
  int body = 0;
  BodyTracker tracker;
  int emitted = 0;
  float sum = 0.0f;
  const auto emit = [&](const float, const float, const float delta) {
    ++emitted;
    sum += delta;
  };

  tracker.BeginFrame();
  EXPECT_TRUE(tracker.SeeFirst(&body, PoseAt(1.0f, &shapeA)));
  tracker.EndFrame();
  EXPECT_EQ(tracker.Size(), 1U);

  tracker.BeginFrame();
  EXPECT_TRUE(tracker.Hold(&body, PoseAt(1.0f, &shapeA))) << "seen and still: held";
  tracker.EndFrame();

  // It moves: the bins of before are worked out first and emit nothing, the change from them is emitted.
  tracker.BeginFrame();
  EXPECT_FALSE(tracker.Hold(&body, PoseAt(2.0f, &shapeA)));
  EXPECT_FALSE(tracker.SeeFirst(&body, PoseAt(2.0f, &shapeA)));
  ASSERT_NE(tracker.EarlierPose(&body), nullptr);
  EXPECT_EQ(tracker.EarlierPose(&body)->values[0], 1.0f);
  std::vector<BodyBin> bins = {{0, 0, 1.0f}, {1, 0, 2.0f}};
  tracker.Update(&body, bins, emit, true);
  EXPECT_EQ(emitted, 0);
  EXPECT_EQ(tracker.EarlierPose(&body), nullptr);
  bins = {{1, 0, 2.0f}, {2, 0, 1.0f}};
  tracker.Update(&body, bins, emit);
  tracker.Remember(&body, PoseAt(2.0f, &shapeA));
  EXPECT_EQ(emitted, 2) << "the bin it left and the bin it entered";
  EXPECT_FLOAT_EQ(sum, 0.0f);
  tracker.EndFrame();

  // It moves on: the bins are known, nothing to work out twice.
  tracker.BeginFrame();
  EXPECT_FALSE(tracker.SeeFirst(&body, PoseAt(3.0f, &shapeA)));
  EXPECT_EQ(tracker.EarlierPose(&body), nullptr);

  // Another level of detail: seen anew, nothing is emitted for it.
  EXPECT_TRUE(tracker.SeeFirst(&body, PoseAt(3.0f, &shapeB)));
  ASSERT_NE(tracker.EarlierPose(&body), nullptr);
  EXPECT_EQ(emitted, 2);
}

TEST(
  WaterBodyTracker,
  DefersBothEndsOfAMoveAndKeepsTheLastDisplacedPose
)
{
  using namespace moho::water;
  BodyTracker tracker;
  int ship = 0;
  int hull = 0;
  std::vector<BodyBin> bins{{0, 0, 3.0f}};
  std::vector<float> changes;
  const auto emit = [&](float, float, float delta) {
    changes.push_back(delta);
  };
  tracker.BeginFrame();
  tracker.Update(&ship, bins, emit);
  tracker.Remember(&ship, PoseAt(0.0f, &hull));
  tracker.EndFrame();

  tracker.BeginFrame();
  EXPECT_FALSE(tracker.SeeFirst(&ship, PoseAt(1.0f, &hull)));
  bins = {{1, 0, 3.0f}};
  EXPECT_FALSE(tracker.Update(&ship, bins, emit, false, false, 1U));
  EXPECT_TRUE(changes.empty());
  tracker.EndFrame();

  tracker.BeginFrame();
  EXPECT_FALSE(tracker.SeeFirst(&ship, PoseAt(2.0f, &hull)));
  tracker.EndFrame(); // render frame without a water step

  tracker.BeginFrame();
  EXPECT_FALSE(tracker.Hold(&ship, PoseAt(3.0f, &hull)));
  bins = {{3, 0, 3.0f}};
  EXPECT_TRUE(tracker.Update(&ship, bins, emit, false, false, 2U));
  EXPECT_EQ(changes, (std::vector<float>{-3.0f, 3.0f}));
}

TEST(
  WaterBodyTracker,
  CompactFootprintEmitsTheSameChangesInRowOrder
)
{
  using moho::water::BodyBin;
  const auto move = [](const bool grid) {
    moho::water::BodyTracker tracker;
    std::vector<BodyBin> bins;
    std::vector<BodyBin> changes;
    int body = 0;
    for (int step = 0; step < 3; ++step) {
      tracker.BeginFrame();
      bins.clear();
      for (int i = 127; i >= 0; --i) {
        bins.push_back({i % 8 - 5 + step, i / 32 - 1, 0.125f * static_cast<float>(i % 5)});
      }
      tracker.Update(&body, bins, [&](const float x, const float z, const float delta) {
        changes.push_back({static_cast<int>(x - 0.5f), static_cast<int>(z - 0.5f), delta});
      }, step == 0, grid);
      tracker.EndFrame();
    }
    return changes;
  };
  const auto sorted = move(false);
  const auto grid = move(true);
  ASSERT_FALSE(sorted.empty());
  ASSERT_EQ(grid.size(), sorted.size());
  for (std::size_t i = 0; i < grid.size(); ++i) {
    EXPECT_EQ(grid[i].ix, sorted[i].ix);
    EXPECT_EQ(grid[i].iz, sorted[i].iz);
    EXPECT_FLOAT_EQ(grid[i].volume, sorted[i].volume);
  }
}

TEST(
  WaterBodyTracker,
  ResumesWithTheFirstDeferredHullAfterReordering
)
{
  using namespace moho::water;
  int ids[4]{};
  BodyMoves moves;
  const auto add = [&](int i) {
    moves.Add({&ids[i], nullptr, {}, 0.f, 0.f});
  };
  std::vector<const void*> seen;
  const auto take = [&](const BodyMove& move) {
    seen.push_back(move.id);
    return seen.size() <= 2U;
  };
  moves.BeginFrame();
  add(0);
  add(1);
  add(2);
  add(3);
  moves.TakeStep(take);
  EXPECT_EQ(seen, (std::vector<const void*>{ids, ids + 1, ids + 2}));
  seen.clear();
  moves.BeginFrame();
  add(3);
  add(1);
  add(0);
  add(2);
  moves.TakeStep(take);
  EXPECT_EQ(seen, (std::vector<const void*>{ids + 2, ids + 3, ids}));
  seen.clear();
  moves.BeginFrame();
  add(1);
  add(3);
  moves.TakeStep(take); // the waiting hull has left the view
  EXPECT_EQ(seen, (std::vector<const void*>{ids + 1, ids + 3}));

  moves.BeginFrame();
  add(0);
  add(1);
  seen.clear();
  moves.TakeStep([&](const BodyMove& move) {
    seen.push_back(move.id);
    return move.id != ids;
  });
  EXPECT_EQ(seen, (std::vector<const void*>{ids, ids + 1}));
}

TEST(
  WaterBodyTracker,
  AlternatingBatchesCannotStarveTheLastHull
)
{
  using namespace moho::water;
  int ids[4]{};
  int counts[4]{};
  BodyMoves moves;
  for (int frame = 0; frame < 8; ++frame) {
    moves.BeginFrame();
    for (int i = 0; i < 4; ++i) {
      const int k = (frame % 2 != 0 && i % 2 == 0) ? 2 - i : i;
      moves.Add({ids + k, nullptr, {}, 0.f, 0.f});
    }
    int room = 2;
    moves.TakeStep([&](const BodyMove& move) {
      if (room-- <= 0) {
        return false;
      }
      ++counts[static_cast<const int*>(move.id) - ids];
      return true;
    });
  }
  for (int count : counts) {
    EXPECT_EQ(count, 4);
  }
}

TEST(
  WaterBodyTracker,
  CountsOnlyChangedBinsWhenSpaceIsTight
)
{
  using namespace moho::water;
  BodyTracker tracker;
  std::vector<BodyBin> bins;
  int body = 0;
  std::vector<float> changes;
  const auto emit = [&](float, float, float v) {
    changes.push_back(v);
  };
  for (int i = 0; i < 2100; ++i) {
    bins.push_back({i, 0, 1.f});
  }
  tracker.BeginFrame();
  tracker.Update(&body, bins, emit);
  tracker.EndFrame();
  tracker.BeginFrame();
  bins.front().volume = 0.5f;
  bins.back().volume = 1.5f;
  EXPECT_FALSE(tracker.Update(&body, bins, emit, false, true, 1U));
  EXPECT_TRUE(changes.empty());
  EXPECT_TRUE(tracker.Update(&body, bins, emit, false, true, 2U));
  EXPECT_EQ(changes, (std::vector<float>{-0.5f, 0.5f}));
}

TEST(
  WaterBodyTracker,
  SourceBatchesSpanSeamsWithoutLeakingBetweenWords
)
{
  moho::water::WaterSourceMask mask;
  mask.Add(255, 64.f, 64.f, 0.9f);
  mask.Add(256, 70.f, 10.f, 1.f);
  mask.Add(4095, 514.f, 513.f, 40.f);
  EXPECT_EQ(mask.words[0], 0x00030001U);
  EXPECT_EQ(mask.words[4], 0x00010001U);
  EXPECT_EQ(mask.words[31], 0x80000000U);
  EXPECT_EQ(mask.words[1], 0U);
  EXPECT_EQ(mask.words[30], 0U);
}

TEST(
  WaterBodyTracker,
  GridBoundsAndFallback
)
{
  using moho::water::BodyBin;
  using moho::water::MergeBodyGrid;
  using Bounds = std::numeric_limits<std::int32_t>;
  std::vector<BodyBin> bins;
  std::vector<BodyBin> merged;
  EXPECT_FALSE(MergeBodyGrid(bins, merged));
  bins.assign(32, {-2, -3, 0.25f});
  bins.back() = {13, 12, 1.0f};
  EXPECT_FALSE(MergeBodyGrid(bins, merged)) << "sparse";
  bins.resize(256, {-2, -3, 0.25f});
  ASSERT_TRUE(MergeBodyGrid(bins, merged));
  ASSERT_EQ(merged.size(), 2U);
  EXPECT_FLOAT_EQ(merged[0].volume, 63.75f);
  EXPECT_FLOAT_EQ(merged[1].volume, 1.0f);
  merged.clear();
  bins.back() = {14, 12, 1.0f};
  EXPECT_FALSE(MergeBodyGrid(bins, merged));
  bins.front() = {Bounds::min(), Bounds::min(), 1.0f};
  bins.back() = {Bounds::max(), Bounds::max(), 1.0f};
  EXPECT_FALSE(MergeBodyGrid(bins, merged));
  EXPECT_TRUE(merged.empty());
}

TEST(
  WaterBodyTracker,
  AFirstMoveThatWaitsForRoomIsAppliedOnceFromThePoseItCameInAt
)
{
  using namespace moho::water;
  BodyTracker tracker;
  int ship = 0;
  int hull = 0;
  std::vector<float> changes;
  const auto emit = [&](float, float, float delta) {
    changes.push_back(delta);
  };
  // It comes into view: the pose is kept, nothing is worked out or emitted.
  tracker.BeginFrame();
  EXPECT_TRUE(tracker.SeeFirst(&ship, PoseAt(0.0f, &hull)));
  tracker.EndFrame();
  // Its first move, as the feed's Displace does it: the bins of the pose it came in at, then the change, which finds
  // no room.
  tracker.BeginFrame();
  EXPECT_FALSE(tracker.SeeFirst(&ship, PoseAt(1.0f, &hull)));
  const BodyPose* const earlier = tracker.EarlierPose(&ship);
  ASSERT_NE(earlier, nullptr);
  const BodyPose was = *earlier;
  std::vector<BodyBin> bins{{0, 0, 3.0f}};
  tracker.Update(&ship, bins, [](float, float, float) {}, true);
  tracker.Remember(&ship, was);
  bins = {{1, 0, 3.0f}};
  EXPECT_FALSE(tracker.Update(&ship, bins, emit, false, false, 1U));
  EXPECT_TRUE(changes.empty());
  tracker.EndFrame();
  // The next water step: no second first pose, and the whole move from where it came in, once.
  tracker.BeginFrame();
  EXPECT_FALSE(tracker.SeeFirst(&ship, PoseAt(2.0f, &hull)));
  EXPECT_EQ(tracker.EarlierPose(&ship), nullptr);
  bins = {{2, 0, 3.0f}};
  EXPECT_TRUE(tracker.Update(&ship, bins, emit, false, false, 2U));
  EXPECT_EQ(changes, (std::vector<float>{-3.0f, 3.0f}));
}

TEST(
  WaterlineGrid,
  ACloseFormationCanUseAllRowsWithoutAliasingTheFirstOne
)
{
  using namespace moho::water;
  std::vector<WetBow> ships;
  for (int z = 0; z < 8; ++z) {
    for (int x = 0; x < 12; ++x) {
      ships.push_back(
        {(x - 5.5f) * 4.f,
         (z - 3.5f) * 5.f,
         0.f,
         1.f,
         2.f,
         0.1f,
         0.2f,
         0.3f,
         0.6f,
         0.f,
         0.f,
         6.f,
         0.3f,
         0.25f,
         0.1f,
         1.f}
      );
    }
  }
  WaterlineGrid grid;
  grid.Build(ships, 0.f, 0.f);
  ASSERT_EQ(grid.used, 96U);
  std::array<bool, WaterlineGrid::kCapacity> seen{};
  for (const float cell : grid.cells) {
    unsigned keys = static_cast<unsigned>(cell) & 0x1fffffU;
    for (int i = 0; keys; ++i, keys >>= 7U) {
      ASSERT_LT(i, 3);
      const unsigned index = (keys & 127U) - 1U;
      ASSERT_LT(index, grid.used);
      seen[index] = true;
    }
  }
  EXPECT_EQ(std::count(seen.begin(), seen.end(), true), 96);
}

TEST(
  WaterlineGrid,
  FullTileKeepsTheClosestHullsAndDoesNotWrap
)
{
  using namespace moho::water;
  WetBow bow{3.f, 4.f, 0.f, 1.f, 1.f, 0.25f, 0.5f, 0.5f, 0.f, 0.f, 0.f, 5.f, 0.5f, 0.5f, 0.25f, 1.f};
  std::vector<WetBow> ships;
  for (int i = 13; i > 0; --i) {
    bow.x = 3.f + 0.1f * i;
    ships.push_back(bow);
  }
  WaterlineGrid grid;
  grid.Build(ships, 0.f, 0.f);
  ASSERT_EQ(grid.used, 12U);
  // The thirteenth hull straddles both seams at (3.75, 3.75).
  // Each of the four cells rejects it and keeps the twelve closer hulls.
  EXPECT_EQ(grid.overflow, 4U);
  const unsigned mid = WaterlineGrid::kAcross / 2;
  for (unsigned z = mid; z <= mid + 1; ++z) {
    for (unsigned x = mid; x <= mid + 1; ++x) {
      const unsigned slot = WaterlineGrid::kLists * (z * WaterlineGrid::kAcross + x);
      EXPECT_LT(grid.cells[slot + 3], WaterlineGrid::kSplit);
      for (unsigned list = 0; list < WaterlineGrid::kLists; ++list) {
        unsigned keys = static_cast<unsigned>(grid.cells[slot + list]);
        for (unsigned i = 3; i > 0; --i, keys >>= 7U)
          EXPECT_EQ(keys & 127U, 3U * list + i);
      }
    }
  }
  EXPECT_FLOAT_EQ(grid.rows[0], 3.1f);
  EXPECT_FLOAT_EQ(grid.rows[11 * 12], 4.2f);
  EXPECT_FLOAT_EQ(grid.rows[6], 128.f * 65536.f + 255.f * 256.f + 255.f);
}

TEST(
  WaterlineGrid,
  KeepsContactAcrossASeamAndSkipsUnrelatedHulls
)
{
  using namespace moho::water;
  WetBow a{0.4f, 1.f, 0.f, 1.f, 2.f, 0.2f, 0.3f, 0.4f, 0.f, 0.f, 0.f, 1.f, 0.4f, 0.3f, 0.2f, 1.f};
  WetBow b = a;
  b.x = 7.1f;
  std::vector<WetBow> boats{b, a};
  WaterlineGrid grid;
  grid.Build(boats, 0.f, 0.f);
  ASSERT_EQ(grid.used, 2U);
  // Both bows straddle the seam at z=0. The left one also straddles x=0.
  // A 7.5 unit cell made the shader visit both at every point between them.
  const auto firstList = [&](float x, float z) {
    const auto ix = static_cast<unsigned>((x - grid.left) * 2.f / WaterlineGrid::kSpan);
    const auto iz = static_cast<unsigned>((z - grid.top) * 2.f / WaterlineGrid::kSpan);
    const unsigned slot = WaterlineGrid::kLists * ((iz / 2) * WaterlineGrid::kAcross + ix / 2);
    EXPECT_GE(grid.cells[slot + 3], WaterlineGrid::kSplit);
    const unsigned q = 2 * (iz % 2) + ix % 2;
    return grid.cells[slot + q] - (q == 3 ? WaterlineGrid::kSplit : 0.f);
  };
  EXPECT_FLOAT_EQ(firstList(-0.1f, 0.1f), 1.f);
  EXPECT_FLOAT_EQ(firstList(0.1f, -0.1f), 1.f);
  EXPECT_FLOAT_EQ(firstList(7.1f, 0.1f), 2.f);
  EXPECT_FLOAT_EQ(firstList(7.1f, -0.1f), 2.f);
}

TEST(
  WaterlineGrid,
  UsesOnlyTheHullsInEachQuarterOfASparseCell
)
{
  using namespace moho::water;
  WetBow bow{-1.5f, 1.6f, 0.f, 1.f, 1.f, 0.1f, 0.2f, 0.3f, 0.f, 0.f, 0.f, 5.f, 0.3f, 0.2f, 0.1f, 1.f};
  std::vector<WetBow> ships{bow};
  bow.x = 5.25f;
  ships.push_back(bow);
  WaterlineGrid grid;
  grid.Build(ships, 0.f, 0.f);
  ASSERT_EQ(grid.used, 2U);
  const unsigned slot = WaterlineGrid::kLists * (WaterlineGrid::kAcross + 1) * (WaterlineGrid::kAcross / 2);
  EXPECT_FLOAT_EQ(grid.cells[slot], 1.f);
  EXPECT_FLOAT_EQ(grid.cells[slot + 1], 2.f);
  EXPECT_FLOAT_EQ(grid.cells[slot + 2], 1.f);
  EXPECT_FLOAT_EQ(grid.cells[slot + 3], WaterlineGrid::kSplit + 2.f);
}
