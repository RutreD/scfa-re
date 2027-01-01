// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: which shields a damage asks, and in which order (SIM_DoDamage). The script of a
// shield can take shields out of the list and add new ones while the damage goes through it.

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "legacy/containers/List.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/entity/Shield.h"
#include "moho/sim/CDamage.h"
#include "moho/sim/Sim.h"

namespace
{
  /**
   * What the script of a shield does when a damage asks it.
   */
  struct Script
  {
    std::string name;
    std::function<float()> answer;
  };

  std::vector<std::string> gAsked;

  int OnGetDamageAbsorption(
    lua_State* const L
  )
  {
    const auto& script = *static_cast<const Script*>(lua_touserdata(L, lua_upvalueindex(1)));
    gAsked.push_back(script.name);
    lua_pushnumber(L, script.answer());
    return 1;
  }

  class ShieldDamage : public ::testing::Test
  {
  protected:
    struct Made
    {
      std::unique_ptr<moho::Shield> shield;
      std::unique_ptr<Script> script;
    };

    ShieldDamage()
    {
      mSim->mLuaState = &mState;
      std::construct_at(&mSim->mShields);
      gAsked.clear();
      mDamage = std::make_unique<moho::CDamage>(mSim);
      mDamage->mMethod = moho::CDamage_AREA_EFFECT;
      mDamage->mOrigin = {0.0f, 0.0f, 0.0f};
      mDamage->mRadius = 2.0f;
      mDamage->mAmount = 100.0f;
    }

    ~ShieldDamage() override
    {
      mDamage.reset(); // before the script state their objects live in
      mMade.clear();
      std::destroy_at(&mSim->mShields);
    }

    /**
     * A shield of radius 5 with its middle at `x`, in no list yet.
     */
    moho::Shield* Make(
      const std::string& name,
      const float x,
      std::function<float()> answer
    )
    {
      Made made{std::make_unique<moho::Shield>(nullptr), std::make_unique<Script>(name, std::move(answer))};
      made.shield->CollisionExtents = new moho::CColPrimitive<moho::math::Sphere3f>({x, 0.0f, 0.0f}, 5.0f);
      LuaPlus::LuaObject object;
      object.AssignNewTable(&mState, 0, 1);
      made.shield->SetLuaObject(object);
      lua_State* const L = mState.GetCState();
      made.shield->mLuaObj.PushStack(L);
      lua_pushstring(L, "OnGetDamageAbsorption");
      lua_pushlightuserdata(L, made.script.get());
      lua_pushcclosure(L, &OnGetDamageAbsorption, 1);
      lua_settable(L, -3);
      lua_settop(L, 0);
      mMade.push_back(std::move(made));
      return mMade.back().shield.get();
    }

    /**
     * The same, in the sim's list.
     */
    moho::Shield* Add(
      const std::string& name,
      const float x,
      std::function<float()> answer
    )
    {
      moho::Shield* const shield = Make(name, x, std::move(answer));
      mSim->mShields.push_back(shield);
      return shield;
    }

    /**
     * The shields that take a part of the damage, in order.
     */
    std::vector<moho::Shield*> Hit()
    {
      fa::list<moho::SShieldDamageEntry> absorbing;
      moho::SIM_DoDamage(mSim, absorbing, *mDamage);
      std::vector<moho::Shield*> shields;
      for (const moho::SShieldDamageEntry& entry : absorbing) {
        shields.push_back(entry.shield);
      }
      return shields;
    }

    static constexpr float kReached = 6.0f; // from outside: the damage has radius 2, the shield 5
    static constexpr float kFar = 50.0f;

    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    std::unique_ptr<scfa::tests::SimStorage> mSimStorage = std::make_unique<scfa::tests::SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    std::unique_ptr<moho::CDamage> mDamage;
    std::vector<Made> mMade;
  };

  using Names = std::vector<std::string>;

  float All()
  {
    return 100.0f;
  }

  float Nothing()
  {
    return 0.0f;
  }

  TEST_F(
    ShieldDamage,
    OnlyShieldsReachedFromOutsideAreAskedInTheOrderOfTheList
  )
  {
    Add("far", kFar, &All);
    Add("around it", 0.0f, &All);
    moho::Shield* const first = Add("first", kReached, &All);
    Add("far too", -kFar, &All);
    moho::Shield* const second = Add("second", -kReached, &All);
    EXPECT_EQ(Hit(), (std::vector<moho::Shield*>{first, second}));
    EXPECT_EQ(gAsked, (Names{"first", "second"}));
  }

  TEST_F(
    ShieldDamage,
    AShieldThatTakesNothingDoesNotEndTheWalk
  )
  {
    Add("refuses", kReached, &Nothing);
    moho::Shield* const takes = Add("takes", -kReached, &All);
    EXPECT_EQ(Hit(), std::vector<moho::Shield*>{takes});
    EXPECT_EQ(gAsked, (Names{"refuses", "takes"}));
  }

  TEST_F(
    ShieldDamage,
    ShieldsThatAScriptTakesOutOfTheListAreStillAsked
  )
  {
    Add("far", kFar, &All);
    Add("empties the list", kReached, [this] {
      mSim->mShields.clear();
      return 0.0f;
    });
    moho::Shield* const next = Add("next", -kReached, &All);
    moho::Shield* const last = Add("last", kReached, &All);
    EXPECT_EQ(Hit(), (std::vector<moho::Shield*>{next, last}));
    EXPECT_EQ(gAsked, (Names{"empties the list", "next", "last"}));
  }

  TEST_F(
    ShieldDamage,
    AShieldThatAScriptAddsIsNotAskedByThisDamage
  )
  {
    moho::Shield* const added = Make("added", -kReached, &All);
    moho::Shield* const adds = Add("adds one", kReached, [this, added] {
      if (mSim->mShields.back() != added) {
        mSim->mShields.push_back(added);
      }
      return 100.0f;
    });
    EXPECT_EQ(Hit(), std::vector<moho::Shield*>{adds});
    EXPECT_EQ(Hit(), (std::vector<moho::Shield*>{adds, added})) << "the next damage asks both";
    EXPECT_EQ(gAsked, (Names{"adds one", "adds one", "added"}));
  }

  TEST_F(
    ShieldDamage,
    MoreShieldsThanTheWalkHasRoomForAreAllAsked
  )
  {
    constexpr std::size_t kMany = 200;
    for (std::size_t i = 0; i < kMany; ++i) {
      Add(std::to_string(i), kReached, &All);
    }
    EXPECT_EQ(Hit().size(), kMany);
    ASSERT_EQ(gAsked.size(), kMany);
    for (std::size_t i = 0; i < kMany; ++i) {
      EXPECT_EQ(gAsked[i], std::to_string(i));
    }
  }

  TEST_F(
    ShieldDamage,
    ARingReachesAShieldWithItsOuterRadiusOnly
  )
  {
    moho::Shield* const shield = Add("ring", 10.0f, &All);
    mDamage->mMaxRadius = 8.0f;
    EXPECT_TRUE(Hit().empty()) << "an area damage has no outer radius";
    mDamage->mMethod = moho::CDamage_RING_EFFECT;
    EXPECT_EQ(Hit(), std::vector<moho::Shield*>{shield});
  }
} // namespace
