// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, server mode (docs/servers/CLIENT_SERVER.md "Own units on the client"): the walk
// clip of an own unit shown ahead of the data (src/remote/client/WalkPhase.h). Its legs start with it on the screen,
// ease into the data's step without a jump, stop when it stops, and give the bones back to the data once both agree.

#include <cmath>
#include <vector>

#include <gtest/gtest.h>

#include "remote/client/WalkPhase.h"

namespace
{
  using scfa::remote::client::CWalkPhase;

  constexpr float kTimePerDistance = 0.5f; // a clip rate of 1 over a MaxSpeed of 2
  constexpr float kStep = 0.2f;            // a tick's walk at full speed

  /**
   * The data walking `step` per tick from `startTick` on; its clip time at `tick`.
   */
  [[nodiscard]] float DataTime(
    const int tick,
    const int startTick
  )
  {
    return tick < startTick ? 0.0f : static_cast<float>(tick - startTick + 1) * kStep * kTimePerDistance;
  }

  TEST(
    WalkPhase,
    AStandingUnitWithStandingDataLeavesTheBonesAlone
  )
  {
    CWalkPhase phase;
    CWalkPhase::SShift shift;
    EXPECT_FALSE(phase.Step({0.0f, false, 0.0f, kTimePerDistance}, shift));
    EXPECT_FALSE(phase.Active());
  }

  TEST(
    WalkPhase,
    TheLegsStartWithTheUnitBeforeTheDataWalks
  )
  {
    CWalkPhase phase;
    CWalkPhase::SShift shift;
    ASSERT_TRUE(phase.Step({kStep, false, 0.0f, kTimePerDistance}, shift));
    EXPECT_LT(shift.fromTime, 0.0f); // the data's bones hold no walk to take off
    EXPECT_FLOAT_EQ(shift.toTime, kStep * kTimePerDistance);
    ASSERT_TRUE(phase.Step({kStep, false, 0.0f, kTimePerDistance}, shift));
    EXPECT_FLOAT_EQ(shift.toTime, 2.0f * kStep * kTimePerDistance);
  }

  TEST(
    WalkPhase,
    TheLegsEaseIntoTheDataWithoutGoingBackAndThenLetGo
  )
  {
    // The screen leads the data by three ticks: the unit walks on the screen from tick 0, in the data from tick 3.
    CWalkPhase phase;
    CWalkPhase::SShift shift;
    float shown = 0.0f;
    bool released = false;
    for (int tick = 0; tick < 40; ++tick) {
      const bool dataWalking = tick >= 3;
      const float data = DataTime(tick, 3);
      if (!phase.Step({kStep, dataWalking, data, kTimePerDistance}, shift)) {
        released = tick >= 3;
        break;
      }
      EXPECT_GE(shift.toTime, shown) << "tick " << tick; // never backwards
      EXPECT_LE(shift.toTime - shown, kStep * kTimePerDistance * CWalkPhase::kEaseFastest + 1.0e-6f);
      if (tick > 0) {
        EXPECT_GE(shift.toTime - shown, kStep * kTimePerDistance * CWalkPhase::kEaseSlowest - 1.0e-6f);
      }
      EXPECT_EQ(shift.fromTime >= 0.0f, dataWalking);
      shown = shift.toTime;
    }
    EXPECT_TRUE(released);
    EXPECT_FALSE(phase.Active());
  }

  TEST(
    WalkPhase,
    TheLegsStopWhenTheUnitStopsAheadOfTheData
  )
  {
    CWalkPhase phase;
    CWalkPhase::SShift shift;
    // Walking in step with the data: nothing to do.
    EXPECT_FALSE(phase.Step({kStep, true, 1.0f, kTimePerDistance}, shift));
    // Stopped on the screen; the data walks two ticks more.
    ASSERT_TRUE(phase.Step({0.0f, true, 1.1f, kTimePerDistance}, shift));
    EXPECT_FLOAT_EQ(shift.fromTime, 1.1f);
    EXPECT_FLOAT_EQ(shift.toTime, 1.1f);
    ASSERT_TRUE(phase.Step({0.0f, true, 1.2f, kTimePerDistance}, shift));
    EXPECT_FLOAT_EQ(shift.fromTime, 1.2f);
    EXPECT_FLOAT_EQ(shift.toTime, 1.1f); // held where it stopped
    // The data stops too: its standing bones show.
    EXPECT_FALSE(phase.Step({0.0f, false, 0.0f, kTimePerDistance}, shift));
    EXPECT_FALSE(phase.Active());
  }

  TEST(
    WalkPhase,
    AnOrderAfterAStopEasesBackIn
  )
  {
    CWalkPhase phase;
    CWalkPhase::SShift shift;
    ASSERT_TRUE(phase.Step({0.0f, true, 1.0f, kTimePerDistance}, shift));
    // Moving again on the screen while the data's clip runs on ahead of the held legs: they run fast to catch up.
    ASSERT_TRUE(phase.Step({kStep, true, 1.3f, kTimePerDistance}, shift));
    EXPECT_FLOAT_EQ(shift.toTime, 1.0f + kStep * kTimePerDistance * CWalkPhase::kEaseFastest);
    float last = shift.toTime;
    int ticks = 0;
    float data = 1.3f;
    while (phase.Step({kStep, true, data, kTimePerDistance}, shift) && ticks < 40) {
      EXPECT_GE(shift.toTime, last);
      last = shift.toTime;
      data += kStep * kTimePerDistance;
      ++ticks;
    }
    EXPECT_LT(ticks, 40);
    EXPECT_FALSE(phase.Active());
  }

  TEST(
    WalkPhase,
    APauseHoldsTheLegsAndTheyWalkOnFromThere
  )
  {
    // In step with the data, then the game stands for ten ticks: the unit is held on the screen and the data's clip
    // stands mid-stride (its time kept, as the driver keeps it through beats without game time). The legs stay where
    // they are. The game goes on: the led unit moves two ticks before the data's bones do, and the legs walk on from
    // where they stood, never back and never by more than a tick's pace.
    CWalkPhase phase;
    CWalkPhase::SShift shift;
    const float pace = kStep * kTimePerDistance;
    float data = 0.0f;
    for (int tick = 0; tick < 5; ++tick) {
      data += pace;
      EXPECT_FALSE(phase.Step({kStep, true, data, kTimePerDistance}, shift));
    }
    for (int tick = 0; tick < 10; ++tick) {
      if (phase.Step({0.0f, true, data, kTimePerDistance}, shift)) {
        EXPECT_FLOAT_EQ(shift.fromTime, data);
        EXPECT_FLOAT_EQ(shift.toTime, data); // the bones as the data has them
      }
    }
    float last = data;
    for (int tick = 0; tick < 2; ++tick) {
      ASSERT_TRUE(phase.Step({kStep, true, data, kTimePerDistance}, shift));
      EXPECT_FLOAT_EQ(shift.fromTime, data);
      EXPECT_GT(shift.toTime, last);
      EXPECT_LE(shift.toTime, last + pace + 1e-6f);
      last = shift.toTime;
    }
    int ticks = 0;
    for (;;) {
      data += pace;
      if (!phase.Step({kStep, true, data, kTimePerDistance}, shift) || ++ticks >= 40) {
        break;
      }
      EXPECT_GE(shift.toTime, last);
      EXPECT_LE(shift.toTime, last + pace * CWalkPhase::kEaseFastest + 1e-6f);
      last = shift.toTime;
    }
    EXPECT_LT(ticks, 40);
    EXPECT_FALSE(phase.Active()); // in step again: the data's bones show as they are
  }
} // namespace
