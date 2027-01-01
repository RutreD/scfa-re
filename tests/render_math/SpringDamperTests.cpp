// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <numbers>

#include "moho/render/camera/SpringDamper.h"

namespace
{
  constexpr float kPi = std::numbers::pi_v<float>;
  constexpr float kRevertHalfLife = 0.08f;
  constexpr float kRevertSnapAngle = 0.005f;

  struct SpringState
  {
    float position = 0.0f;
    float velocity = 0.0f;
  };

  SpringState RunAtFps(
    const float startPosition,
    const float target,
    const float halfLife,
    const float durationSeconds,
    const int fps
  )
  {
    SpringState state{startPosition, 0.0f};
    const float dt = 1.0f / static_cast<float>(fps);
    const int steps = static_cast<int>(std::lround(durationSeconds * static_cast<float>(fps)));
    for (int i = 0; i < steps; ++i) {
      moho::StepCriticallyDampedSpring(state.position, state.velocity, target, halfLife, dt);
    }
    return state;
  }

  float TimeToRevert(
    const float startHeading,
    const int fps
  )
  {
    float heading = startHeading;
    float velocity = 0.0f;
    const float target = (heading <= 0.0f) ? -kPi : kPi;
    const float dt = 1.0f / static_cast<float>(fps);
    for (int step = 1; step <= fps * 5; ++step) {
      moho::StepCriticallyDampedSpring(heading, velocity, target, kRevertHalfLife, dt);
      if (std::fabs(heading - target) < kRevertSnapAngle) {
        return static_cast<float>(step) * dt;
      }
    }
    return -1.0f;
  }
} // namespace

TEST(
  SpringDamper,
  MatchesAcrossFrameRates
)
{
  // Closed-form solution should match tightly across 30, 60, 120, and 240 FPS over 0.20 s.
  const SpringState ref240 = RunAtFps(0.5f, kPi, kRevertHalfLife, 0.20f, 240);
  for (const int fps : {30, 60, 120}) {
    const SpringState state = RunAtFps(0.5f, kPi, kRevertHalfLife, 0.20f, fps);
    EXPECT_NEAR(state.position, ref240.position, 1e-4f) << "fps=" << fps;
    EXPECT_NEAR(state.velocity, ref240.velocity, 1e-3f) << "fps=" << fps;
  }
}

TEST(
  SpringDamper,
  RevertSettleTimeIsFrameRateIndependent
)
{
  // Full 180-degree revert from 0 toward -pi should settle in ~0.5 s at every FPS,
  // instead of 4x faster at 240 FPS and 2x slower at 30 FPS.
  const float t30 = TimeToRevert(0.0f, 30);
  const float t60 = TimeToRevert(0.0f, 60);
  const float t120 = TimeToRevert(0.0f, 120);
  const float t240 = TimeToRevert(0.0f, 240);

  ASSERT_GT(t30, 0.0f);
  ASSERT_GT(t60, 0.0f);
  ASSERT_GT(t120, 0.0f);
  ASSERT_GT(t240, 0.0f);

  EXPECT_NEAR(t30, t240, 0.05f);
  EXPECT_NEAR(t60, t240, 0.03f);
  EXPECT_NEAR(t120, t240, 0.02f);
}

TEST(
  SpringDamper,
  ApproachesMonotonicallyWithoutOvershoot
)
{
  for (const float start : {0.0f, -0.5f, 0.5f, 4.0f}) {
    float position = start;
    float velocity = 0.0f;
    const float target = (start <= 0.0f) ? -kPi : kPi;
    float prevDist = std::fabs(target - position);
    for (int i = 0; i < 60; ++i) {
      moho::StepCriticallyDampedSpring(position, velocity, target, kRevertHalfLife, 1.0f / 60.0f);
      const float dist = std::fabs(target - position);
      EXPECT_LE(dist, prevDist + 1e-6f) << "start=" << start << " step=" << i;
      if (target >= start) {
        EXPECT_LE(position, target + 1e-5f);
      } else {
        EXPECT_GE(position, target - 1e-5f);
      }
      prevDist = dist;
    }
    EXPECT_LT(prevDist, kRevertSnapAngle) << "start=" << start;
  }
}

TEST(
  SpringDamper,
  HandlesEdgeCasesAndLargeStalls
)
{
  float position = 1.25f;
  float velocity = 0.5f;
  moho::StepCriticallyDampedSpring(position, velocity, kPi, kRevertHalfLife, 0.0f);
  EXPECT_FLOAT_EQ(position, 1.25f);
  EXPECT_FLOAT_EQ(velocity, 0.5f);

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();

  moho::StepCriticallyDampedSpring(position, velocity, kPi, kRevertHalfLife, -0.016f);
  EXPECT_FLOAT_EQ(position, 1.25f);
  EXPECT_FLOAT_EQ(velocity, 0.5f);

  moho::StepCriticallyDampedSpring(position, velocity, kPi, kRevertHalfLife, nan);
  EXPECT_FLOAT_EQ(position, 1.25f);
  EXPECT_FLOAT_EQ(velocity, 0.5f);

  moho::StepCriticallyDampedSpring(position, velocity, kPi, kRevertHalfLife, inf);
  EXPECT_FLOAT_EQ(position, 1.25f);
  EXPECT_FLOAT_EQ(velocity, 0.5f);

  moho::StepCriticallyDampedSpring(position, velocity, kPi, nan, 1.0f / 60.0f);
  EXPECT_FLOAT_EQ(position, 1.25f);
  EXPECT_FLOAT_EQ(velocity, 0.5f);

  moho::StepCriticallyDampedSpring(position, velocity, kPi, inf, 1.0f / 60.0f);
  EXPECT_FLOAT_EQ(position, 1.25f);
  EXPECT_FLOAT_EQ(velocity, 0.5f);

  moho::StepCriticallyDampedSpring(position, velocity, kPi, 0.0f, 1.0f / 60.0f);
  EXPECT_FLOAT_EQ(position, kPi);
  EXPECT_FLOAT_EQ(velocity, 0.0f);

  position = 1.25f;
  velocity = 0.5f;
  moho::StepCriticallyDampedSpring(position, velocity, kPi, -0.1f, 1.0f / 60.0f);
  EXPECT_FLOAT_EQ(position, kPi);
  EXPECT_FLOAT_EQ(velocity, 0.0f);

  position = -2.0f;
  velocity = 3.0f;
  moho::StepCriticallyDampedSpring(position, velocity, kPi, kRevertHalfLife, 10.0f);
  EXPECT_TRUE(std::isfinite(position));
  EXPECT_TRUE(std::isfinite(velocity));
  EXPECT_NEAR(position, kPi, 1e-6f);
  EXPECT_NEAR(velocity, 0.0f, 1e-6f);
}

TEST(
  SpringDamper,
  RetargetingPreservesVelocityContinuity
)
{
  float position = 0.0f;
  float velocity = 0.0f;
  const float dt = 1.0f / 60.0f;
  for (int i = 0; i < 6; ++i) {
    moho::StepCriticallyDampedSpring(position, velocity, kPi, kRevertHalfLife, dt);
  }
  const float velocityBeforeRetarget = velocity;
  ASSERT_GT(velocityBeforeRetarget, 0.0f);

  // Immediately reversing the target decelerates from the current velocity rather than teleporting.
  moho::StepCriticallyDampedSpring(position, velocity, 0.0f, kRevertHalfLife, dt);
  EXPECT_TRUE(std::isfinite(position));
  EXPECT_TRUE(std::isfinite(velocity));
  EXPECT_LT(velocity, velocityBeforeRetarget);
  EXPECT_GT(position, 0.0f);
}
