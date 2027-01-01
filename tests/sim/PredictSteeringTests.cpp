// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, server mode: the client's own copy of the steering rule
// (src/remote/client/PredictSteering.h) against the simulation's (CAiPathSpline::Generate). Both start from the same
// place, heading, speed and target and must take a unit the same way for as long as the client predicts it.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <ostream>
#include <random>

#include <gtest/gtest.h>

#include "moho/ai/CAiPathSpline.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "remote/client/PredictMotion.h"
#include "LoneUnit.h"

namespace
{
  using moho::math::Vector3f;
  using scfa::remote::client::ESteering;
  using scfa::remote::client::SPredictMotion;
  using scfa::remote::client::SSteering;
  using scfa::remote::client::SSteerTarget;

  constexpr float kPi = std::numbers::pi_v<float>;
  constexpr float kBeat = 0.1f;
  constexpr int kBeats = 12; // longer than the client ever predicts (`net_ClientPredictMaxLead` is 8)

  /**
   * A unit kind's steering, as its blueprint's `Physics` gives it.
   */
  struct SKind
  {
    const char* name;
    moho::ERuleBPUnitMovementType type;
    float speed;
    float reverse;
    float acceleration;
    float brake;
    float steer;
    float turnRate;
    float facingRate;
    float radius;
    float backUp;
    bool onSpot = false;
    float onSpotBelow = 0.5f;
    float speedMult = 1.0f;   // as a buff sets it
    float otherMult = 1.0f;   // its acceleration's and its turn's: a buff sets all three alike
    float layerChange = 0.0f; // `LayerChangeOffsetHeight`; set, the map is a beach that falls to the east
  };

  void PrintTo(
    const SKind& kind,
    std::ostream* const out
  )
  {
    *out << kind.name;
  }

  /**
   * `kind` with its speed, and its acceleration and turn, taken times something.
   */
  [[nodiscard]] constexpr SKind Changed(
    SKind kind,
    const char* const name,
    const float speedMult,
    const float otherMult
  )
  {
    kind.name = name;
    kind.speedMult = speedMult;
    kind.otherMult = otherMult;
    return kind;
  }

  /**
   * `kind` as a ship that walks ashore.
   */
  [[nodiscard]] constexpr SKind Wading(
    SKind kind,
    const float layerChange
  )
  {
    kind.layerChange = layerChange;
    return kind;
  }

  constexpr SKind kKinds[] = {
    {"HoverTank", moho::RULEUMT_Hover, 3.0f, 3.0f, 3.0f, 15.0f, 3.0f, 310.0f, 120.0f, 1.2f, 6.0f},
    {"HoverFlak", moho::RULEUMT_Hover, 3.7f, 3.7f, 3.7f, 3.7f, 10.0f, 90.0f, 120.0f, 5.0f, 8.0f},
    {"Tank", moho::RULEUMT_Land, 3.4f, 3.4f, 3.4f, 3.4f, 10.0f, 90.0f, 0.0f, 0.0f, 6.0f},
    {"Artillery", moho::RULEUMT_Land, 2.8f, 2.8f, 2.8f, 2.8f, 10.0f, 90.0f, 0.0f, 2.0f, 6.0f},
    {"BotNeverBacksUp", moho::RULEUMT_Land, 4.2f, 0.0f, 4.2f, 4.2f, 7.0f, 50.0f, 0.0f, 1.0f, -1.0f},
    {"BotTurnsOnTheSpot", moho::RULEUMT_Land, 3.7f, 3.7f, 3.6f, 3.6f, 10.0f, 80.0f, 0.0f, 2.0f, -1.0f, true},
    {"Commander", moho::RULEUMT_Amphibious, 1.7f, 0.0f, 1.7f, 0.0f, 12.0f, 90.0f, 0.0f, 10.0f, -1.0f},
    {"SlowerBackwards", moho::RULEUMT_Amphibious, 2.5f, 1.25f, 2.5f, 0.0f, 0.0f, 25.0f, 0.0f, 5.0f, 0.0f},
    {"HeavyAssault", moho::RULEUMT_Amphibious, 1.75f, 1.75f, 1.75f, 1.75f, 1000.0f, 30.0f, 0.0f, 0.0f, 30.0f},
    {"Frigate", moho::RULEUMT_Water, 6.0f, 6.0f, 6.0f, 6.0f, 5.0f, 60.0f, 0.0f, 10.0f, 5.0f},
    {"Battleship", moho::RULEUMT_Water, 2.75f, 2.75f, 2.75f, 2.75f, 5.0f, 27.5f, 0.0f, 25.0f, 10.0f},
    {"Submarine", moho::RULEUMT_SurfacingSub, 6.0f, 6.0f, 6.0f, 6.0f, 5.0f, 80.0f, 0.0f, 5.0f, 5.0f},
    {"WideTurns", moho::RULEUMT_SurfacingSub, 3.0f, 3.0f, 2.0f, 2.0f, 5.0f, 10.0f, 0.0f, 20.0f, 10.0f},
    Changed(
      {"Tank", moho::RULEUMT_Land, 3.4f, 3.4f, 3.4f, 3.4f, 10.0f, 90.0f, 0.0f, 0.0f, 6.0f},
      "SlowedTank",
      0.6f,
      1.0f
    ),
    Changed(
      {"Bot", moho::RULEUMT_Land, 3.7f, 3.7f, 3.6f, 3.6f, 10.0f, 80.0f, 0.0f, 2.0f, -1.0f, true},
      "SlowedBotTurnsOnTheSpot",
      0.8f,
      1.0f
    ),
    Changed(
      {"Commander", moho::RULEUMT_Amphibious, 1.7f, 0.0f, 1.7f, 0.0f, 12.0f, 90.0f, 0.0f, 10.0f, -1.0f},
      "SlowedCommander",
      0.8f,
      1.0f
    ),
    Changed(
      {"Backwards", moho::RULEUMT_Amphibious, 2.5f, 1.25f, 2.5f, 0.0f, 0.0f, 25.0f, 0.0f, 5.0f, 0.0f},
      "SlowedSlowerBackwards",
      0.4f,
      1.0f
    ),
    Changed(
      {"HoverTank", moho::RULEUMT_Hover, 3.0f, 3.0f, 3.0f, 15.0f, 3.0f, 310.0f, 120.0f, 1.2f, 6.0f},
      "FasterHoverTank",
      1.3f,
      1.0f
    ),
    Changed(
      {"Tank", moho::RULEUMT_Land, 3.4f, 3.4f, 3.4f, 3.4f, 10.0f, 90.0f, 0.0f, 0.0f, 6.0f},
      "BuffedDownTank",
      0.6f,
      0.6f
    ),
    Changed(
      {"Commander", moho::RULEUMT_Amphibious, 1.7f, 0.0f, 1.7f, 0.0f, 12.0f, 90.0f, 0.0f, 10.0f, -1.0f},
      "BuffedDownCommander",
      0.75f,
      0.75f
    ),
    Changed(
      {"HoverTank", moho::RULEUMT_Hover, 3.0f, 3.0f, 3.0f, 15.0f, 3.0f, 310.0f, 120.0f, 1.2f, 6.0f},
      "BuffedDownHoverTank",
      0.5f,
      0.5f
    ),
    Changed(
      {"Tank", moho::RULEUMT_Land, 3.4f, 3.4f, 3.4f, 3.4f, 10.0f, 90.0f, 0.0f, 0.0f, 6.0f},
      "BuffedUpTank",
      1.4f,
      1.4f
    ),
    Wading(
      {"WalkingShip", moho::RULEUMT_AmphibiousFloating, 5.0f, 5.0f, 5.0f, 5.0f, 5.0f, 50.0f, 0.0f, 15.0f, 5.0f},
      -1.0f
    ),
    Wading(
      {"WalkingSub", moho::RULEUMT_AmphibiousFloating, 2.5f, 2.0f, 2.5f, 2.5f, 5.0f, 90.0f, 0.0f, 2.0f, 5.0f},
      -0.6f
    ),
  };

  [[nodiscard]] float AngleBetween(
    const float a,
    const float b
  )
  {
    return std::abs(std::remainder(a - b, 2.0f * kPi));
  }

  class PredictSteering : public ::testing::TestWithParam<SKind>
  {
  protected:
    PredictSteering()
    {
      mSim->mMapData = &mMap;
      mSim->mRngState = &mRandom;
      mGrid = std::make_unique<moho::COGrid>(mSim);
      mSim->mOGrid = mGrid.get();
      const SKind& kind = GetParam();
      moho::RUnitBlueprintPhysics& physics = mBlueprint.Physics;
      physics.MotionType = kind.type;
      physics.MaxSpeed = kind.speed;
      physics.MaxSpeedReverse = kind.reverse;
      physics.MaxAcceleration = kind.acceleration;
      physics.MaxBrake = kind.brake;
      physics.MaxSteerForce = kind.steer;
      physics.TurnRate = kind.turnRate;
      physics.TurnFacingRate = kind.facingRate;
      physics.TurnRadius = kind.radius;
      physics.BackUpDistance = kind.backUp;
      physics.RotateOnSpot = kind.onSpot ? 1u : 0u;
      physics.RotateOnSpotThreshold = kind.onSpotBelow;
      physics.LayerChangeOffsetHeight = kind.layerChange;
      mBlueprint.mSizeX = mBlueprint.mSizeY = mBlueprint.mSizeZ = 1.0f;
      mBlueprint.mFootprint.mSizeX = mBlueprint.mFootprint.mSizeZ = 1u;
      mBlueprint.mFootprint.mOccupancyCaps = moho::EOccupancyCaps::OC_LAND; // the empty map has room for every kind
      if (kind.layerChange < 0.0f) {
        mBlueprint.mFootprint.mOccupancyCaps = static_cast<moho::EOccupancyCaps>(0x09); // land and water
        SetBeach();
      }
      mUnit->SimulationRef = mSim;
      mUnit->BluePrint = &mBlueprint;
      mUnit->UnitMotion = &mUnitMotion;
      mUnit->GetAttributes().moveSpeedMult = kind.speedMult;
      mUnit->GetAttributes().accelerationMult = kind.otherMult;
      mUnit->GetAttributes().turnMult = kind.otherMult;
      mUnit->mInfoCache.mFormationTopSpeed = kind.speed * kind.speedMult; // as the unit's formation update sets it
      mUnitMotion.mUnit = mUnit.get();
    }

    ~PredictSteering() override
    {
      mUnit->UnitMotion = nullptr;
      mUnit->SimulationRef = nullptr;
    }

    /**
     * Water over a beach that is dry to the west and 10 deep to the east, the unit's place in the shallows.
     */
    void SetBeach()
    {
      moho::CHeightField& field = *mMap.GetHeightField();
      for (int z = 0; z < field.height; ++z) {
        for (int x = 0; x < field.width; ++x) {
          field.data[z * field.width + x] = static_cast<std::uint16_t>(std::clamp(3200 - 32 * (x - 120), 1280, 6400));
        }
      }
      mMap.SetWaterEnabledRaw(1u);
      mMap.SetWaterElevation(25.0f);
    }

    /**
     * The unit in the middle of the map, pointing along `yaw` and moving `forward` along it (world units a beat).
     */
    void Place(
      const float yaw,
      const float forward
    )
    {
      moho::VTransform& at = mUnit->mVarDat.mCurTransform;
      at.pos_ = kStart;
      at.orient_ = {std::cos(yaw * 0.5f), 0.0f, std::sin(yaw * 0.5f), 0.0f};
      mUnit->mVarDat.mLastTransform = at;
      mUnitMotion.mVelocity = {std::sin(yaw) * forward, 0.0f, std::cos(yaw) * forward};
    }

    /**
     * Both rules from the same starts; `walled`: with the map's border a few units off, so there isn't always room.
     */
    void GoesTheSameWay(bool walled);

    static constexpr Vector3f kStart{128.0f, 0.0f, 128.0f};
    std::unique_ptr<scfa::tests::SimStorage> mSimStorage = std::make_unique<scfa::tests::SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    moho::STIMap mMap{257u, 257u};
    moho::CRandomStream mRandom{1u};
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    std::unique_ptr<moho::COGrid> mGrid;
    std::unique_ptr<moho::Unit> mUnit = scfa::tests::LoneUnit();
    moho::CUnitMotion mUnitMotion;
  };
} // namespace

void PredictSteering::GoesTheSameWay(
  const bool walled
)
{
  // The client reads the kind as the game does. The unit is free to be shown ahead: not attached, built, alive.
  moho::SSTIEntityVariableData data{};
  data.mAttachmentParentRef = moho::ToRaw(moho::EEntityIdSentinel::Invalid);
  const SPredictMotion motion = scfa::remote::client::PredictMotionOf(
    &mBlueprint,
    true,
    data,
    {.speed = GetParam().speedMult, .acceleration = GetParam().otherMult, .turn = GetParam().otherMult}
  );
  ASSERT_TRUE(motion.steered);

  std::mt19937 random{721u};
  std::mt19937 borders{1175u}; // its own, so the starts are the same with a border and without
  const auto between = [&random](const float low, const float high) {
    return low + (high - low) * static_cast<float>(random() >> 8u) / static_cast<float>(1u << 24u);
  };
  float worstPlace = 0.0f;
  float worstFacing = 0.0f;
  int backedUp = 0;
  int stopped = 0;
  int unsure = 0;
  int compared = 0;
  int wrong = 0;
  int waded = 0;
  for (int at = 0; at < 400; ++at) {
    const float yaw = between(-kPi, kPi);
    const float bearing = between(-kPi, kPi);
    const float distance = between(1.5f, 40.0f);
    // A quarter each: standing, driving at full speed, at any speed, backing up.
    const float full = motion.maxSpeed * kBeat;
    const float forward = at % 4 == 0 ? 0.0f
      : at % 4 == 1                   ? full
      : at % 4 == 2                   ? between(0.0f, full)
                                      : -between(0.0f, motion.maxSpeedReverse * kBeat);
    Place(yaw, forward);
    const float border = kStart.x + (walled ? static_cast<float>(1u + borders() % 9u) : 100.0f);
    mMap.mPlayableRect.x1 = static_cast<std::int32_t>(border);
    float nearest = 1.0f; // the border and the places asked about: how near they came
    const Vector3f goal{kStart.x + std::sin(bearing) * distance, 0.0f, kStart.z + std::cos(bearing) * distance};
    moho::CAiPathSpline spline;
    spline.Generate(mUnit.get(), goal, 0, true);

    SSteering steering;
    steering.vx = mUnitMotion.mVelocity.x;
    steering.vz = mUnitMotion.mVelocity.z;
    steering.body = yaw;
    float x = kStart.x;
    float z = kStart.z;
    const auto target = [&] {
      SSteerTarget to{goal.x - x, goal.z - z, std::hypot(goal.x - x, goal.z - z)};
      to.wading = scfa::remote::client::WadingShare(
        motion, mMap.GetWaterElevationAt(x, z) - mMap.GetHeightField()->GetElevation(x, z)
      );
      waded += to.wading < 1.0f ? 1 : 0;
      return to;
    };
    scfa::remote::client::StartSteering(steering, motion, kBeat, target());
    backedUp += steering.state != ESteering::Drive ? 1 : 0;

    moho::math::Vector2f body{std::sin(yaw), -std::cos(yaw)}; // the simulation's plane is (x, -z)
    const int beats = std::min<int>(kBeats, static_cast<int>(spline.mNodeCount));
    for (int beat = 0; beat < beats; ++beat) {
      const moho::CPathPoint& node = spline.nodes[static_cast<std::size_t>(beat)];
      // The body goes the way of the path; a hovercraft's turns to it at its own rate, as its motion turns it.
      if (motion.facesSlowly) {
        const moho::math::Vector2f was = body;
        (void)moho::RotateDirectionTowardTargetLimited(
          &body, motion.turnFacingDegrees * (kPi / 180.0f) * kBeat, was.x, was.y, node.mDirection.x, -node.mDirection.z
        );
      } else {
        body = {node.mDirection.x, -node.mDirection.z};
      }
      const ESteering before = steering.state;
      scfa::remote::client::StepSteering(steering, motion, kBeat, target(), [&](const float dx, float) {
        nearest = std::min(nearest, std::abs(x + dx - border));
        return x + dx <= border;
      });
      stopped += before == ESteering::Drive && steering.state == ESteering::StopForward ? 1 : 0;
      x += steering.vx;
      z += steering.vz;
      const float off = std::hypot(node.mPosition.x - x, node.mPosition.z - z);
      // Within a quarter of a unit of the target the bearing to it, and the beat it rolls out from, turn on hundredths
      // of a unit.
      const float left = std::hypot(goal.x - x, goal.z - z);
      const float mostOff = left < 0.25f ? 0.1f : 0.03f;
      if (off > mostOff && nearest < 0.01f) {
        ++unsure; // right on the border: whether there is room turns on the last digits
        break;
      }
      const float facingOff =
        left < 0.25f ? 0.0f : AngleBetween(steering.body, std::atan2(body.x, -body.y)) * (180.0f / kPi);
      EXPECT_LE(off, mostOff) << "case " << at << " beat " << beat << ": yaw " << yaw << " bearing " << bearing
                              << " distance " << distance << " moving " << forward << " state "
                              << static_cast<int>(steering.state) << " the simulation's "
                              << static_cast<int>(node.mState);
      EXPECT_LE(facingOff, 1.0f) << "case " << at << " beat " << beat << ": yaw " << yaw << " bearing " << bearing
                                 << " distance " << distance << " moving " << forward;
      worstPlace = std::max(worstPlace, off);
      worstFacing = std::max(worstFacing, facingOff);
      ++compared;
      if (off > mostOff || facingOff > 1.0f) {
        ++wrong;
        break;
      }
    }
    if (wrong >= 5) {
      break; // enough to see what is wrong
    }
  }
  RecordProperty("beats", compared);
  RecordProperty("waded", waded);
  EXPECT_EQ(waded > 200, GetParam().layerChange < 0.0f);
  RecordProperty("stopped", stopped);
  RecordProperty("unsure", unsure);
  RecordProperty("worst_place", std::to_string(worstPlace));
  RecordProperty("worst_facing", std::to_string(worstFacing));
  EXPECT_GT(compared, 400 * kBeats / 2);
  if (walled) {
    EXPECT_GT(stopped, 0) << "the cases have to hold units without room to turn";
    EXPECT_LE(unsure, 4);
  } else {
    EXPECT_EQ(stopped, 0);
  }
  if (motion.maxSpeedReverse > 0.0f && !motion.rotatesOnSpot) {
    EXPECT_GT(backedUp, 40) << "the cases have to hold units that back up";
  }
}

TEST_P(
  PredictSteering,
  GoesWhereTheSimulationGoes
)
{
  GoesTheSameWay(false);
}

TEST_P(
  PredictSteering,
  StopsForWantOfRoomAsTheSimulationDoes
)
{
  GoesTheSameWay(true);
}

INSTANTIATE_TEST_SUITE_P(
  Kinds,
  PredictSteering,
  ::testing::ValuesIn(kKinds),
  [](const ::testing::TestParamInfo<SKind>& info) {
    return std::string{info.param.name};
  }
);

#endif
