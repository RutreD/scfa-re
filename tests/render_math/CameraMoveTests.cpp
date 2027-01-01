// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// moho::CameraImpl: a move that takes time, as Lua's Camera:MoveTo and Camera:SetZoom ask for in a mission's cutscene,
// turns the camera the short way round.

#include "moho/render/camera/CameraImpl.h"

#include <cmath>
#include <memory>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "moho/entity/UserEntity.h"
#include "moho/misc/WeakSet.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/WldSessionInfo.h"

namespace
{
  constexpr float kPi = 3.14159265358979f;
  constexpr float kPitch = 1.0f;
  constexpr float kZoom = 40.0f;
  constexpr float kSeconds = 2.0f;

  class CameraMove : public ::testing::Test
  {
  protected:
    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    moho::STIMap mMap{64, 64};
    moho::CameraImpl mCamera{"WorldCamera", mMap, &mState};
    const moho::math::Vector3f mPlace{32.0f, 0.0f, 32.0f};

    /**
     * How far the move that has begun turns the camera, in radians.
     */
    [[nodiscard]] float Turn() const
    {
      return mCamera.mHeadingZoom - mCamera.mTimedMoveHeading;
    }

    /**
     * Where the camera looks at a move's last frame.
     */
    void Arrive()
    {
      mCamera.mHeading = mCamera.mHeadingZoom;
    }
  };

  TEST_F(
    CameraMove,
    ASecondMoveAcrossSouthTurnsTheShortWay
  )
  {
    // South is pi, and -pi just as well. The first move goes over it, so the heading it ends with is above pi.
    mCamera.TargetManual(mPlace, 3.0f, kPitch, kZoom, 0.0f);
    mCamera.TargetManual(mPlace, -3.0f, kPitch, kZoom, kSeconds);
    EXPECT_NEAR(Turn(), (2.0f * kPi) - 6.0f, 1e-4f);
    Arrive();
    EXPECT_GT(mCamera.mHeading, kPi);

    mCamera.TargetManual(mPlace, -2.5f, kPitch, kZoom, kSeconds);
    EXPECT_NEAR(Turn(), 0.5f, 1e-4f);
  }

  TEST_F(
    CameraMove,
    AZoomDoesNotTurnTheCamera
  )
  {
    mCamera.TargetManual(mPlace, 3.0f, kPitch, kZoom, 0.0f);
    mCamera.TargetManual(mPlace, -3.0f, kPitch, kZoom, kSeconds);
    Arrive();

    mCamera.SetZoom(2.0f * kZoom, kSeconds);
    EXPECT_NEAR(Turn(), 0.0f, 1e-4f);
  }

  TEST_F(
    CameraMove,
    NoMoveTurnsMoreThanHalfRound
  )
  {
    mCamera.TargetManual(mPlace, 0.0f, kPitch, kZoom, 0.0f);
    for (int step = 1; step <= 40; ++step) { // ever on in one direction, five times round and more
      const float heading = std::remainder(0.9f * static_cast<float>(step), 2.0f * kPi);
      mCamera.TargetManual(mPlace, heading, kPitch, kZoom, kSeconds);
      EXPECT_NEAR(Turn(), 0.9f, 1e-3f) << "move " << step;
      Arrive();
    }
  }

  /**
   * The camera of the mission Operation Trident (issue #1285).
   */
  TEST_F(
    CameraMove,
    OperationTridentsThirdMoveTurnsTheShortWay
  )
  {
    mCamera.TargetManual(mPlace, 2.76821f, kPitch, kZoom, 0.0f);
    mCamera.TargetManual(mPlace, -2.57079f, kPitch, kZoom, 4.0f);
    Arrive();
    mCamera.TargetManual(mPlace, 2.42915f, kPitch, kZoom, 3.0f);
    EXPECT_NEAR(Turn(), 2.42915f + 2.57079f - (2.0f * kPi), 1e-4f);
  }

  TEST_F(
    CameraMove,
    ARevertAfterASpinTurnsToTheNearestSouth
  )
  {
    for (const float start : {9.0f, -20.0f}) {
      mCamera.mHeading = start;
      mCamera.CameraHoldRotation();
      mCamera.CameraRevertRotation();
      for (int frame = 0; frame < 600 && mCamera.mIsRotated != 0u; ++frame) {
        mCamera.UpdateBasis(1.0f, 1.0f / 60.0f);
        if (mCamera.mIsRotated != 0u) { // the last frame names the same direction as pi
          ASSERT_LE(std::fabs(mCamera.mHeading - start), kPi + 1e-3f) << "from " << start << ", frame " << frame;
        }
      }
      EXPECT_EQ(mCamera.mIsRotated, 0u) << "from " << start;
      EXPECT_EQ(mCamera.mHeading, kPi) << "from " << start;
    }
  }

  TEST_F(
    CameraMove,
    ANoseCamUnitTurningPastTheOppositeOfTheStartDoesNotJumpTheHeading
  )
  {
    fa::auto_ptr<LuaPlus::LuaState> state(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE));
    fa::auto_ptr<moho::RRuleGameRules> rules;
    fa::auto_ptr<moho::CWldMap> map(new moho::CWldMap());
    map->mTerrainRes = moho::WLD_CreateHeadlessTerrainRes();
    moho::SWldSessionInfo info{};
    moho::CWldSession session(state, rules, map, info);
    auto* const unit = new moho::UserEntity(session, moho::SCreateEntityParams{.mEntityId = 0x2FF00001u});
    session.AddEntity(unit);
    const auto face = [unit](const float heading) {
      moho::math::Quaternionf& orient = unit->mVariableData.mCurTransform.orient_;
      orient.x = 0.0f;
      orient.y = std::sin(0.5f * heading);
      orient.z = 0.0f;
      orient.w = std::cos(0.5f * heading);
      unit->mVariableData.mLastTransform.orient_ = orient;
      unit->mLastInterpAmt = -1.0f;
    };

    mCamera.TargetManual(mPlace, 0.0f, kPitch, kZoom, 0.0f);
    moho::WeakSet<moho::UserEntity> units;
    units.Add(unit);
    face(2.9f);
    mCamera.TargetNoseCam(units, 0.0f, kZoom, kSeconds, 0.0f);
    for (int step = 1; step <= 4; ++step) { // past pi, the opposite of the start
      face(2.9f + (0.2f * static_cast<float>(step)));
      mCamera.UpdateTargets(1.0f, 0.1f);
      EXPECT_NEAR(Turn(), 2.9f + (0.2f * static_cast<float>(step)), 1e-3f) << "step " << step;
    }
  }
} // namespace
