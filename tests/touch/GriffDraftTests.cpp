// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #480): the touch scheme Griff's draft (src/moho/ui/GriffDraft.h): where a
// plan lands and is ordered, the ground plans take, the line from the newest plan, the move of the whole draft and its
// limit. Buildings as FAF's UEF ones: the power generator (a cell, its skirt 2 by 2 about it), the mass extractor (the
// same, on a mass deposit), the land factory (5 cells, its skirt 8 by 8), the wall (a cell, its skirt the cell).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "moho/ui/GriffDraft.h"
#include "platform/touch/Draft.h"

#include <gtest/gtest.h>

namespace
{
  using moho::griff::draft::Building;
  using moho::griff::draft::Candidate;
  using moho::griff::draft::Deposit;
  using moho::griff::draft::Draft;
  using moho::griff::draft::Place;
  using moho::griff::draft::Placed;
  using moho::griff::draft::Plan;

  Building Generator()
  {
    return Building{"ueb1101", 1, 1, -0.5f, -0.5f, 2, 2, Deposit::kNone};
  }

  Building Extractor()
  {
    return Building{"ueb1103", 1, 1, -0.5f, -0.5f, 2, 2, Deposit::kMass};
  }

  Building Factory()
  {
    return Building{"ueb0101", 5, 5, -1.5f, -1.5f, 8, 8, Deposit::kNone};
  }

  Building Wall()
  {
    return Building{"ueb5101", 1, 1, 0, 0, 1, 1, Deposit::kNone};
  }

  /**
   * FAF's own check, as the game asks it: everything free, or nothing.
   */
  bool Anywhere(
    const Building&,
    float,
    float
  )
  {
    return true;
  }

  bool Nowhere(
    const Building&,
    float,
    float
  )
  {
    return false;
  }

  void CheckPlaces(
    const std::vector<Place>& places,
    const std::vector<Place>& expected
  )
  {
    EXPECT_EQ(places.size(), expected.size());
    for (std::size_t at = 0; at < places.size() && at < expected.size(); ++at) {
      EXPECT_EQ(places[at].x, expected[at].x);
      EXPECT_EQ(places[at].z, expected[at].z);
    }
  }

  /**
   * A draft of generators with plans at these places.
   */
  Draft Generators(
    const std::vector<Place>& places
  )
  {
    Draft draft;
    draft.Pick(Generator());
    for (const Place& at : places) {
      EXPECT_TRUE(draft.PlaceAt(at.x, at.z, Anywhere) == Placed::kPlaced);
    }
    return draft;
  }
} // namespace

TEST(
  GriffDraft,
  SnapsAsFafPlacesAFootprint
)
{
  // A footprint of an odd size stands in the middle of a cell, an even one on a cell's corner.
  EXPECT_EQ(moho::griff::draft::Snap(10.3f, 1), 10.5f);
  EXPECT_EQ(moho::griff::draft::Snap(10.9f, 1), 10.5f);
  EXPECT_EQ(moho::griff::draft::Snap(10.3f, 2), 10.0f);
  EXPECT_EQ(moho::griff::draft::Snap(10.7f, 2), 11.0f);
  EXPECT_EQ(moho::griff::draft::Snap(13.2f, 5), 13.5f);
  // FAF rounds the footprint's first cell to the nearest, ties to the even one (GetFootprintRect).
  EXPECT_EQ(moho::griff::draft::Snap(11.5f, 2), 11.0f);
  EXPECT_EQ(moho::griff::draft::Snap(12.5f, 2), 13.0f);
}

TEST(
  GriffDraft,
  APlanTakesItsSkirt
)
{
  const moho::griff::draft::Rect generator = moho::griff::draft::SkirtRect(Generator(), 10.5f, 20.5f);
  EXPECT_EQ(generator.x0, 9.5f);
  EXPECT_EQ(generator.x1, 11.5f);
  EXPECT_EQ(generator.z0, 19.5f);
  EXPECT_EQ(generator.z1, 21.5f);
  const moho::griff::draft::Rect factory = moho::griff::draft::SkirtRect(Factory(), 102.5f, 52.5f);
  EXPECT_EQ(factory.x0, 98.5f);
  EXPECT_EQ(factory.x1, 106.5f);
  // Without a skirt of its own a building takes its footprint.
  const moho::griff::draft::Rect bare =
    moho::griff::draft::SkirtRect(Building{"bare", 3, 1, 0, 0, 0, 0, Deposit::kNone}, 10.5f, 10.5f);
  EXPECT_EQ(bare.x0, 9.0f);
  EXPECT_EQ(bare.x1, 12.0f);
  EXPECT_EQ(bare.z0, 10.0f);
  EXPECT_EQ(bare.z1, 11.0f);
}

TEST(
  GriffDraft,
  PlansWhoseSkirtsTouchTakeNoGroundOfEachOther
)
{
  const Draft draft = Generators({{10.5f, 10.5f}});
  EXPECT_FALSE(draft.OnPlan(Generator(), 12.5f, 10.5f));
  EXPECT_FALSE(draft.OnPlan(Generator(), 12.5f, 12.5f));
  EXPECT_TRUE(draft.OnPlan(Generator(), 11.5f, 10.5f));
  EXPECT_TRUE(draft.OnPlan(Generator(), 10.5f, 11.5f));
  // A plan's own ground is not taken from it.
  EXPECT_EQ(draft.Taken(Anywhere), (std::vector<bool>{false}));
}

TEST(
  GriffDraft,
  ATapPlacesAPlanOnFafsGrid
)
{
  Draft draft;
  EXPECT_FALSE(draft.Open());
  draft.Pick(Generator());
  EXPECT_TRUE(draft.Open());
  EXPECT_TRUE(draft.PlaceAt(10.2f, 20.9f, Anywhere) == Placed::kPlaced);
  EXPECT_EQ(draft.Plans().size(), std::size_t{1});
  EXPECT_EQ(draft.Plans()[0].x, 10.5f);
  EXPECT_EQ(draft.Plans()[0].z, 20.5f);
}

TEST(
  GriffDraft,
  RefusesGroundThatIsTaken
)
{
  Draft draft = Generators({{10.5f, 10.5f}});
  // Another plan's ground.
  EXPECT_TRUE(draft.PlaceAt(11.2f, 10.6f, Anywhere) == Placed::kTaken);
  // FAF's own check, asked at the snapped place.
  float askedX = 0;
  float askedZ = 0;
  const auto refused = [&](const Building&, const float x, const float z) {
    askedX = x;
    askedZ = z;
    return false;
  };
  EXPECT_TRUE(draft.PlaceAt(30.2f, 30.9f, refused) == Placed::kTaken);
  EXPECT_EQ(askedX, 30.5f);
  EXPECT_EQ(askedZ, 30.5f);
  EXPECT_EQ(draft.Plans().size(), std::size_t{1});
}

TEST(
  GriffDraft,
  HoldsAsManyPlansAsABuilderTakesOrders
)
{
  Draft draft;
  draft.Pick(Generator());
  for (int at = 0; at < 500; ++at) {
    EXPECT_FALSE(draft.Full());
    EXPECT_TRUE(draft.PlaceAt(10.5f + 2 * at, 10.5f, Anywhere) == Placed::kPlaced);
  }
  EXPECT_TRUE(draft.Full());
  EXPECT_TRUE(draft.PlaceAt(10.5f, 30.5f, Anywhere) == Placed::kFull);
  // Taken ground says so before the draft's limit.
  EXPECT_TRUE(draft.PlaceAt(10.5f, 10.5f, Anywhere) == Placed::kTaken);
  EXPECT_EQ(draft.Plans().size(), std::size_t{500});
}

TEST(
  GriffDraft,
  AnExtractorGoesOnTheNearestFreeDepositWithinReach
)
{
  Draft draft;
  draft.Pick(Extractor());
  // Deposits on the screen at 100, 160 and 400 pixels across; the finger at 120, reach 50.
  const std::vector<Candidate> deposits{
    {100, 300, {50.5f, 50.5f}}, {160, 300, {80.5f, 50.5f}}, {400, 300, {200.5f, 50.5f}}
  };
  EXPECT_EQ(draft.NearestFree(deposits, 120, 300, 50, Anywhere), 0);
  EXPECT_TRUE(draft.PlaceOnDeposit(deposits, 120, 300, 50, Anywhere) == Placed::kPlaced);
  EXPECT_EQ(draft.Plans().back().x, 50.5f);
  // That deposit has a plan now: the next nearest within reach.
  EXPECT_EQ(draft.NearestFree(deposits, 120, 300, 50, Anywhere), 1);
  // One FAF refuses (an extractor on it) is not free either.
  const auto onlyFar = [](const Building&, const float x, float) {
    return x > 100;
  };
  EXPECT_EQ(draft.NearestFree(deposits, 120, 300, 50, onlyFar), -1);
  EXPECT_TRUE(draft.PlaceOnDeposit(deposits, 120, 300, 50, onlyFar) == Placed::kNoFreeDeposit);
  // Beyond reach.
  EXPECT_TRUE(draft.PlaceOnDeposit(deposits, 300, 300, 50, Anywhere) == Placed::kNoFreeDeposit);
}

TEST(
  GriffDraft,
  ABoxGivesEveryFreeDepositInItAPlan
)
{
  Draft draft;
  draft.Pick(Extractor());
  EXPECT_TRUE(draft.PlaceOnDeposit({{100, 300, {50.5f, 50.5f}}}, 100, 300, 50, Anywhere) == Placed::kPlaced);
  const std::vector<Candidate> inBox{
    {100, 300, {50.5f, 50.5f}}, {160, 300, {80.5f, 50.5f}}, {220, 300, {110.5f, 50.5f}}
  };
  bool full = true;
  const auto notTheLast = [](const Building&, const float x, float) {
    return x < 100;
  };
  EXPECT_EQ(draft.PlaceOnDeposits(inBox, notTheLast, full), std::size_t{1});
  EXPECT_FALSE(full);
  EXPECT_EQ(draft.Plans().size(), std::size_t{2});
  EXPECT_EQ(draft.Plans().back().x, 80.5f);
}

TEST(
  GriffDraft,
  ABoxStopsWhenTheDraftIsFull
)
{
  Draft draft;
  draft.Pick(Generator());
  for (int at = 0; at < 499; ++at) {
    EXPECT_TRUE(draft.PlaceAt(10.5f + 2 * at, 10.5f, Anywhere) == Placed::kPlaced);
  }
  draft.Pick(Extractor());
  bool full = false;
  EXPECT_EQ(
    draft.PlaceOnDeposits({{0, 0, {300.5f, 300.5f}}, {0, 0, {310.5f, 300.5f}}}, Anywhere, full), std::size_t{1}
  );
  EXPECT_TRUE(full);
}

TEST(
  GriffDraft,
  ATapOnAPlanRemovesItAndNumbersAreNotReused
)
{
  Draft draft = Generators({{10.5f, 10.5f}, {12.5f, 10.5f}});
  const int first = draft.Plans()[0].id;
  const int second = draft.Plans()[1].id;
  EXPECT_TRUE(first != second);
  EXPECT_TRUE(draft.Remove(first));
  EXPECT_FALSE(draft.Remove(first));
  EXPECT_EQ(draft.Plans().size(), std::size_t{1});
  EXPECT_EQ(draft.Plans()[0].id, second);
  EXPECT_TRUE(draft.PlaceAt(10.5f, 10.5f, Anywhere) == Placed::kPlaced);
  EXPECT_TRUE(draft.Plans()[1].id != first);
  EXPECT_TRUE(draft.Plans()[1].id != second);
}

TEST(
  GriffDraft,
  ALineStepsByTheSkirtInEightDirections
)
{
  const Place from{10.5f, 10.5f};
  // Across, the other axis well under tan 22.5 degrees of it: 3.45 steps of 2 make 3 generators side by side.
  CheckPlaces(
    moho::griff::draft::Line(Generator(), from, {17.4f, 10.9f}), {{12.5f, 10.5f}, {14.5f, 10.5f}, {16.5f, 10.5f}}
  );
  CheckPlaces(
    moho::griff::draft::Line(Generator(), from, {4.5f, 10.5f}), {{8.5f, 10.5f}, {6.5f, 10.5f}, {4.5f, 10.5f}}
  );
  // Diagonal: both axes count.
  CheckPlaces(
    moho::griff::draft::Line(Generator(), from, {16.5f, 16.3f}), {{12.5f, 12.5f}, {14.5f, 14.5f}, {16.5f, 16.5f}}
  );
  CheckPlaces(moho::griff::draft::Line(Generator(), from, {6.5f, 14.5f}), {{8.5f, 12.5f}, {6.5f, 14.5f}});
  // Steep, the other axis under tan 22.5 degrees: straight down; just over it: diagonal.
  CheckPlaces(
    moho::griff::draft::Line(Generator(), from, {11.3f, 18.5f}),
    {{10.5f, 12.5f}, {10.5f, 14.5f}, {10.5f, 16.5f}, {10.5f, 18.5f}}
  );
  CheckPlaces(
    moho::griff::draft::Line(Generator(), from, {13.9f, 18.5f}),
    {{12.5f, 12.5f}, {14.5f, 14.5f}, {16.5f, 16.5f}, {18.5f, 18.5f}}
  );
  // Nothing before half a step.
  CheckPlaces(moho::griff::draft::Line(Generator(), from, {11.4f, 10.5f}), {});
  CheckPlaces(moho::griff::draft::Line(Generator(), from, {11.6f, 10.5f}), {{12.5f, 10.5f}});
  // A factory steps by its skirt of 8.
  CheckPlaces(moho::griff::draft::Line(Factory(), {102.5f, 52.5f}, {121, 53}), {{110.5f, 52.5f}, {118.5f, 52.5f}});
}

TEST(
  GriffDraft,
  ALineOfAnOblongBuildingCountsInItsOwnSteps
)
{
  // A skirt 8 across and 4 deep: one step each way is its diagonal.
  const Building oblong{"oblong", 6, 2, -1, -1, 8, 4, Deposit::kNone};
  CheckPlaces(moho::griff::draft::Line(oblong, {100, 100}, {108, 104}), {{108, 104}});
  CheckPlaces(moho::griff::draft::Line(oblong, {100, 100}, {100, 112}), {{100, 104}, {100, 108}, {100, 112}});
}

TEST(
  GriffDraft,
  ALineGoesFromTheNewestPlanUnlessItIsOnADeposit
)
{
  Draft draft = Generators({{10.5f, 10.5f}, {10.5f, 30.5f}});
  EXPECT_TRUE(draft.LineStart() != nullptr && draft.LineStart()->z == 30.5f);
  // Its places, each with whether it is free: one on an older plan is not.
  const auto line = draft.LineTo(10.5f, 10.5f, Anywhere);
  EXPECT_EQ(line.size(), std::size_t{10});
  EXPECT_TRUE(line.front().second);
  EXPECT_FALSE(line.back().second);
  draft.Pick(Extractor());
  EXPECT_TRUE(draft.PlaceOnDeposit({{0, 0, {50.5f, 50.5f}}}, 0, 0, 10, Anywhere) == Placed::kPlaced);
  EXPECT_TRUE(draft.LineStart() == nullptr);
  EXPECT_TRUE(draft.LineTo(70.5f, 50.5f, Anywhere).empty());
}

/**
 * LineTo asks FAF's own check (USERUNIT_CanBeBuiltAt: OCCUPY_Check, a spatial query, a walk over every queued command)
 * once per place, on each coalesced move of the finger, while the touch layer is shown at most kMaxPlans of them and
 * the lift adds at most kMaxPlans less the plans. A wall dragged 900 world units from the newest plan, as zoomed out:
 * no more than a draft holds.
 */
TEST(
  GriffDraft,
  ALineAsksNoMorePlacesThanTheDraftCouldHold
)
{
  Draft draft;
  draft.Pick(Wall());
  EXPECT_TRUE(draft.PlaceAt(10.5f, 10.5f, Anywhere) == Placed::kPlaced);
  std::size_t asked = 0;
  const auto counting = [&asked](const Building&, float, float) {
    ++asked;
    return true;
  };
  const auto line = draft.LineTo(910.5f, 10.5f, counting);
  EXPECT_EQ(line.size(), Draft::kMaxPlans);
  EXPECT_EQ(asked, Draft::kMaxPlans);
}

/**
 * The touch layer is shown the line's first kMaxPlans places; the lift must add none beyond them, also where some of
 * the shown ones are taken. Generators from 10.5 towards 1210.5: 600 places 2 apart, FAF refuses the 11 from 14.5 to
 * 34.5; the preview ends at 1010.5.
 */
TEST(
  GriffDraft,
  ALineAddsNoPlaceItsPreviewDidNotShow
)
{
  Draft draft;
  draft.Pick(Generator());
  EXPECT_TRUE(draft.PlaceAt(10.5f, 10.5f, Anywhere) == Placed::kPlaced);
  const auto refused = [](const Building&, const float x, float) {
    return !(x >= 14 && x <= 35);
  };
  const auto preview = draft.LineTo(1210.5f, 10.5f, refused);
  const std::size_t shown = preview.size() < Draft::kMaxPlans ? preview.size() : Draft::kMaxPlans;
  EXPECT_TRUE(shown > 0);
  const float lastShown = shown > 0 ? preview[shown - 1].first.x : 0;
  EXPECT_EQ(lastShown, 1010.5f);
  (void)draft.AddLine(1210.5f, 10.5f, refused);
  for (const Plan& plan : draft.Plans()) {
    EXPECT_TRUE(plan.x <= lastShown);
  }
}

/**
 * A plan is ordered where it stands. On a deposit that is where FAF's cursor snaps, the middle of the deposit's middle
 * cell, also where the deposit's middle is a cell's corner.
 */
TEST(
  GriffDraft,
  APlanIsOrderedWhereItStandsOrOnItsDepositsMiddleCell
)
{
  using moho::griff::draft::OrderPlace;
  CheckPlaces(
    {OrderPlace(Factory(), {102.5f, 52.5f}),
     OrderPlace(Building{"xsb2401", 2, 2}, {100, 50}),
     OrderPlace(Extractor(), {101.5f, 51.5f}),
     OrderPlace(Extractor(), {102, 52})},
    {{102.5f, 52.5f}, {100, 50}, {101.5f, 51.5f}, {102.5f, 52.5f}}
  );
}

TEST(
  GriffDraft,
  ALineAddsItsFreePlacesInOrderUntilTheDraftIsFull
)
{
  Draft draft = Generators({{10.5f, 10.5f}});
  const auto notAtFourteen = [](const Building&, const float x, float) {
    return x != 14.5f;
  };
  EXPECT_TRUE(draft.AddLine(18.5f, 10.5f, notAtFourteen));
  EXPECT_EQ(draft.Plans().size(), std::size_t{4});
  EXPECT_EQ(draft.Plans()[1].x, 12.5f);
  EXPECT_EQ(draft.Plans()[2].x, 16.5f);
  EXPECT_EQ(draft.Plans()[3].x, 18.5f);
  // From the newest, 496 room left: a line 600 steps long, of 500 places, fills the draft and says so.
  EXPECT_FALSE(draft.AddLine(18.5f + 1200, 10.5f, Anywhere));
  EXPECT_EQ(draft.Plans().size(), Draft::kMaxPlans);
}

TEST(
  GriffDraft,
  AMoveTakesEveryPlanButThoseOnDepositsInWholeUnits
)
{
  Draft draft = Generators({{10.5f, 10.5f}, {12.5f, 10.5f}});
  draft.Pick(Extractor());
  EXPECT_TRUE(draft.PlaceOnDeposit({{0, 0, {50.5f, 50.5f}}}, 0, 0, 10, Anywhere) == Placed::kPlaced);
  draft.MoveBegin();
  draft.MoveBy(3.4f, -1.6f);
  EXPECT_EQ(draft.Plans()[0].x, 13.5f);
  EXPECT_EQ(draft.Plans()[0].z, 8.5f);
  EXPECT_EQ(draft.Plans()[1].x, 15.5f);
  EXPECT_EQ(draft.Plans()[2].x, 50.5f);
  EXPECT_EQ(draft.Plans()[2].z, 50.5f);
  // Each move counts from where the move began.
  draft.MoveBy(1, 0);
  EXPECT_EQ(draft.Plans()[0].x, 11.5f);
  EXPECT_EQ(draft.Plans()[0].z, 10.5f);
  draft.MoveEnd();
  EXPECT_FALSE(draft.Moving());
  draft.MoveBy(5, 5);
  EXPECT_EQ(draft.Plans()[0].x, 11.5f);
}

TEST(
  GriffDraft,
  AMoveGivenUpPutsThePlansBack
)
{
  Draft draft = Generators({{10.5f, 10.5f}, {12.5f, 10.5f}});
  draft.MoveBegin();
  draft.MoveBy(7, 7);
  draft.MoveAbort();
  EXPECT_EQ(draft.Plans()[0].x, 10.5f);
  EXPECT_EQ(draft.Plans()[1].z, 10.5f);
  EXPECT_FALSE(draft.Moving());
}

TEST(
  GriffDraft,
  APlanOnAnotherOrOnRefusedGroundIsTaken
)
{
  Draft draft = Generators({{10.5f, 10.5f}, {12.5f, 10.5f}});
  EXPECT_EQ(draft.Taken(Anywhere), (std::vector<bool>{false, false}));
  EXPECT_EQ(draft.Taken(Nowhere), (std::vector<bool>{true, true}));
  // A move of the generators onto an extractor's plan, which stays: both are taken.
  draft.Pick(Extractor());
  EXPECT_TRUE(draft.PlaceOnDeposit({{0, 0, {16.5f, 10.5f}}}, 0, 0, 10, Anywhere) == Placed::kPlaced);
  draft.MoveBegin();
  draft.MoveBy(4, 0);
  EXPECT_EQ(draft.Taken(Anywhere), (std::vector<bool>{false, true, true}));
}

/**
 * FAF's check walks over every queued command, so a large draft asks it no more often than it must: once for each plan
 * whose ground no other plan takes.
 */
TEST(
  GriffDraft,
  APlanIsAskedOfTheGameOnce
)
{
  Draft draft;
  draft.Pick(Generator());
  for (int at = 0; at < 200; ++at) {
    EXPECT_TRUE(draft.PlaceAt(10.5f + 2 * at, 10.5f, Anywhere) == Placed::kPlaced);
  }
  std::size_t asked = 0;
  const auto counting = [&asked](const Building&, const float x, float) {
    ++asked;
    return x > 11;
  };
  const std::vector<bool> taken = draft.Taken(counting);
  EXPECT_EQ(asked, std::size_t{200});
  EXPECT_EQ(std::count(taken.begin(), taken.end(), true), 1);
  EXPECT_TRUE(taken[0]);
}

/**
 * The touch layer has room for what a full draft shows: its plans, a line as long as one can be, and the aim.
 */
TEST(
  GriffDraft,
  TheTouchLayerTakesAFullDraft
)
{
  EXPECT_EQ(std::size_t{platform::touch::Draft::kMostPlaces}, 2 * Draft::kMaxPlans + 1);
}

TEST(
  GriffDraft,
  OnlyWhatCanBeBuiltIsOrderedInItsOrder
)
{
  Draft draft = Generators({{10.5f, 10.5f}, {12.5f, 10.5f}, {14.5f, 10.5f}});
  draft.Pick(Extractor());
  EXPECT_TRUE(draft.PlaceOnDeposit({{0, 0, {20.5f, 10.5f}}}, 0, 0, 10, Anywhere) == Placed::kPlaced);
  draft.MoveBegin();
  draft.MoveBy(6, 0);
  draft.MoveEnd();
  // FAF refuses the middle one; the last generator now takes the extractor's ground, which comes after it.
  const auto notTheMiddle = [](const Building&, const float x, float) {
    return x != 18.5f;
  };
  const std::vector<Plan> buildable = draft.Buildable(notTheMiddle);
  EXPECT_EQ(buildable.size(), std::size_t{2});
  EXPECT_EQ(buildable[0].x, 16.5f);
  EXPECT_EQ(buildable[1].x, 20.5f);
  EXPECT_EQ(buildable[1].id, draft.Plans()[2].id);
}

TEST(
  GriffDraft,
  AnotherBuildingKeepsThePlansAndCloseEndsAll
)
{
  Draft draft = Generators({{10.5f, 10.5f}});
  draft.Pick(Factory());
  EXPECT_TRUE(draft.PlaceAt(102.2f, 52.7f, Anywhere) == Placed::kPlaced);
  EXPECT_TRUE(draft.BuildingOf(draft.Plans()[0]).id == "ueb1101");
  EXPECT_TRUE(draft.BuildingOf(draft.Plans()[1]).id == "ueb0101");
  EXPECT_EQ(draft.Plans()[1].x, 102.5f);
  // Picked again, a known building is the next plans' again.
  draft.Pick(Generator());
  EXPECT_TRUE(draft.Picked().id == "ueb1101");
  EXPECT_TRUE(draft.PlaceAt(14.5f, 10.5f, Anywhere) == Placed::kPlaced);
  EXPECT_EQ(draft.Plans()[2].building, draft.Plans()[0].building);
  draft.Close();
  EXPECT_FALSE(draft.Open());
  EXPECT_TRUE(draft.Plans().empty());
}
