// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "gtest/gtest.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"

namespace
{
  /**
   * Sits in front of the stub's IUnit part, as UserUnit's own members do, so the IUnit part is not at
   * offset 0 and the stub is not a Unit. The words are no valid pointer, so reading one as Unit's fails.
   */
  struct PrimaryPadBase
  {
    virtual ~PrimaryPadBase() = default;
    std::array<std::uintptr_t, 32> poison{};

    PrimaryPadBase()
    {
      poison.fill(static_cast<std::uintptr_t>(0x3E9DB22Full));
    }
  };

  class NonZeroOffsetIUnitStub final : public PrimaryPadBase, public moho::IUnit
  {
  public:
    NonZeroOffsetIUnitStub(
      const moho::EntId entityId,
      const moho::RUnitBlueprint* const blueprint,
      LuaPlus::LuaState* const luaState,
      const moho::math::Vector3f& position,
      const bool mobile
    )
      : mEntityId(entityId)
      , mBlueprint(blueprint)
      , mLuaState(luaState)
      , mPosition(position)
      , mTransform(position, moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f))
      , mMobile(mobile)
    {}

    moho::Unit const* IsUnit() const override
    {
      return nullptr;
    }
    moho::Unit* IsUnit() override
    {
      return nullptr;
    }
    moho::UserUnit const* IsUserUnit() const override
    {
      return nullptr;
    }
    moho::UserUnit* IsUserUnit() override
    {
      return nullptr;
    }
    moho::EntId GetEntityId() const override
    {
      return mEntityId;
    }
    moho::math::Vector3f const& GetPosition() const override
    {
      return mPosition;
    }
    moho::VTransform const& GetTransform() const override
    {
      return mTransform;
    }
    moho::RUnitBlueprint const* GetBlueprint() const override
    {
      return mBlueprint;
    }
    LuaPlus::LuaObject GetLuaObject() override
    {
      LuaPlus::LuaObject obj;
      obj.AssignNewTable(mLuaState, 0, 0);
      return obj;
    }
    float CalcTransportLoadFactor() const override
    {
      return 1.0f;
    }
    bool IsDead() const override
    {
      return mDead;
    }
    bool DestroyQueued() const override
    {
      return false;
    }
    bool IsMobile() const override
    {
      return mMobile;
    }
    bool IsBeingBuilt() const override
    {
      return false;
    }
    bool IsNavigatorIdle() const override
    {
      return true;
    }
    bool IsUnitState(
      moho::EUnitState
    ) const override
    {
      return false;
    }
    moho::UnitAttributes& GetAttributes() override
    {
      return mAttributes;
    }
    moho::UnitAttributes const& GetAttributes() const override
    {
      return mAttributes;
    }
    moho::StatItem* GetStat(
      scfa::StrArg,
      std::string const&
    ) override
    {
      return nullptr;
    }
    moho::StatItem* GetStat(
      scfa::StrArg,
      float const&
    ) override
    {
      return nullptr;
    }
    moho::StatItem* GetStat(
      scfa::StrArg,
      int const&
    ) override
    {
      return nullptr;
    }
    moho::StatItem* GetStat(
      scfa::StrArg
    ) override
    {
      return nullptr;
    }

    moho::EntId mEntityId{};
    const moho::RUnitBlueprint* mBlueprint{nullptr};
    LuaPlus::LuaState* mLuaState{nullptr};
    moho::math::Vector3f mPosition{};
    moho::VTransform mTransform{};
    moho::UnitAttributes mAttributes{};
    bool mMobile{true};
    bool mDead{false};
  };

  int DummyImport(
    lua_State* const L
  )
  {
    lua_newtable(L);
    return 1;
  }
} // namespace

TEST(
  FormationInstanceIUnitTests,
  DispatchesThroughIUnitWhenNotUnit
)
{
  LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
  lua_register(state.GetCState(), "import", &DummyImport);

  moho::RUnitBlueprint groundBp(nullptr, moho::RResId{});
  groundBp.Physics.MotionType = moho::RULEUMT_Land;
  groundBp.mFootprint.mSizeX = 1;
  groundBp.mFootprint.mSizeZ = 1;

  moho::RUnitBlueprint airBp(nullptr, moho::RResId{});
  airBp.Physics.MotionType = moho::RULEUMT_Air;
  airBp.mFootprint.mSizeX = 2;
  airBp.mFootprint.mSizeZ = 2;

  NonZeroOffsetIUnitStub groundStub(
    static_cast<moho::EntId>(0x1001u), &groundBp, &state, moho::math::Vector3f{10.0f, 0.0f, 20.0f}, true
  );
  NonZeroOffsetIUnitStub airStub(
    static_cast<moho::EntId>(0x1002u), &airBp, &state, moho::math::Vector3f{14.0f, 5.0f, 22.0f}, true
  );

  moho::IUnit* const groundIUnit = &groundStub;
  moho::IUnit* const airIUnit = &airStub;
  ASSERT_NE(static_cast<const void*>(groundIUnit), static_cast<const void*>(&groundStub));

  std::unique_ptr<moho::CFormationInstance> formation(moho::CFormationInstance::Create(nullptr, &state, [] {
    scfa::fastvector_n<moho::WeakPtr<moho::IUnit>, 4> emptyUnits{};
    return emptyUnits;
  }(), "TestFormation", moho::SCoordsVec2{30.0f, 40.0f}, moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f)));
  ASSERT_NE(formation, nullptr);
  formation->mCommandType = moho::EUnitCommandType::UNITCOMMAND_FormMove;

  EXPECT_EQ(formation->GetLayer(groundIUnit), 0);
  EXPECT_EQ(formation->GetLayer(airIUnit), 1);

  formation->AddUnit(groundIUnit);
  formation->AddUnit(airIUnit);
  EXPECT_EQ(formation->UnitCount(), 2);
  EXPECT_TRUE(formation->Contains(groundIUnit, true));
  EXPECT_TRUE(formation->Contains(airIUnit, true));

  formation->UpdateFormation();

  moho::SCoordsVec2 pos{};
  formation->GetFormationPosition(&pos, groundIUnit, nullptr);
  EXPECT_FLOAT_EQ(pos.x, groundStub.GetPosition().x);
  EXPECT_FLOAT_EQ(pos.z, groundStub.GetPosition().z);

  moho::SOCellPos cell{};
  formation->GetAdjustedFormationPosition(&cell, groundIUnit, nullptr);

  moho::SCoordsVec2 offsetPos{};
  formation->GetOffsetPosition(&offsetPos, groundIUnit, nullptr);

  moho::math::Vector3f targetPos{};
  formation->GetTargetPosition(&targetPos, groundIUnit, nullptr);

  moho::math::Vector3f forwardVec{};
  formation->GetForwardVector(&forwardVec, groundIUnit);

  EXPECT_TRUE(formation->IsInFormation(groundIUnit));
  EXPECT_EQ(formation->GetPriority(groundIUnit, nullptr), 1);
  EXPECT_EQ(formation->GetLeader(groundIUnit, nullptr), nullptr);

  float speedScale = 0.0f;
  EXPECT_FLOAT_EQ(formation->CalcFormationSpeed(groundIUnit, &speedScale, nullptr), 0.0f);

  groundStub.mDead = true;
  EXPECT_TRUE(formation->RemoveDeadUnits(airIUnit));
  EXPECT_EQ(formation->UnitCount(), 1);

  formation->RemoveUnit(airIUnit);
  EXPECT_EQ(formation->UnitCount(), 0);
}

/**
 * Dragging to turn a formation preview calls SetOrientation every frame (CFormation::UpdateOrientation),
 * and the next GetFormationPosition from the preview drawing rebuilds the plan from the UI's units.
 */
TEST(
  FormationInstanceIUnitTests,
  RebuildsAfterTurnAndScaleWhenNotUnit
)
{
  LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
  lua_register(state.GetCState(), "import", &DummyImport);

  moho::RUnitBlueprint groundBp(nullptr, moho::RResId{});
  groundBp.Physics.MotionType = moho::RULEUMT_Land;
  groundBp.mFootprint.mSizeX = 1;
  groundBp.mFootprint.mSizeZ = 1;

  NonZeroOffsetIUnitStub first(
    static_cast<moho::EntId>(0x2001u), &groundBp, &state, moho::math::Vector3f{10.0f, 0.0f, 20.0f}, true
  );
  NonZeroOffsetIUnitStub second(
    static_cast<moho::EntId>(0x2002u), &groundBp, &state, moho::math::Vector3f{12.0f, 0.0f, 20.0f}, true
  );

  scfa::fastvector_n<moho::WeakPtr<moho::IUnit>, 4> units{};
  units.push_back(moho::WeakPtr<moho::IUnit>(&first));
  units.push_back(moho::WeakPtr<moho::IUnit>(&second));
  std::unique_ptr<moho::IFormationInstance> formation(
    moho::CFormationInstance::Create(
      nullptr,
      &state,
      units,
      "TestFormation",
      moho::SCoordsVec2{30.0f, 40.0f},
      moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f)
    )
  );
  ASSERT_NE(formation, nullptr);
  EXPECT_EQ(formation->UnitCount(), 2);

  moho::SCoordsVec2 pos{};
  for (int frame = 0; frame < 4; ++frame) {
    const float angle = 0.3f * static_cast<float>(frame + 1);
    formation->SetOrientation(moho::math::Quaternionf(std::cos(angle), 0.0f, std::sin(angle), 0.0f));
    formation->SetScale(1.0f + 0.25f * static_cast<float>(frame));
    EXPECT_TRUE(formation->Contains(&first, true));
    formation->GetFormationPosition(&pos, &first, nullptr);
    formation->GetFormationPosition(&pos, &second, nullptr);
  }
  EXPECT_EQ(formation->UnitCount(), 2);

  // A unit that dies during the drag is dropped by the next rebuild.
  second.mDead = true;
  formation->SetOrientation(moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  formation->GetFormationPosition(&pos, &first, nullptr);
  EXPECT_EQ(formation->UnitCount(), 1);
  EXPECT_FALSE(formation->Contains(&second, true));
}

#if SCFA_ARCH_64BIT
/**
 * sim_FormationIndex: the flat table answers every key it holds and none it does not, across growth.
 */
TEST(
  FormationInstanceIUnitTests,
  FlatIndexFindsWhatItHolds
)
{
  moho::FormationFlatIndex<moho::EntId, int> index;
  index.Reset(1u);
  for (int i = 0; i < 1000; ++i) {
    bool inserted = false;
    index.Insert(static_cast<moho::EntId>(i * 7919 + 3), inserted) = i;
    EXPECT_TRUE(inserted);
  }
  for (int i = 0; i < 1000; ++i) {
    const int* const value = index.Find(static_cast<moho::EntId>(i * 7919 + 3));
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, i);
    EXPECT_EQ(index.Find(static_cast<moho::EntId>(i * 7919 + 4)), nullptr);
  }
  bool inserted = true;
  EXPECT_EQ(index.Insert(static_cast<moho::EntId>(3), inserted), 0);
  EXPECT_FALSE(inserted);
}

/**
 * sim_FormationIndex: with the unit-list index (40 units, and a few) Contains answers what the scan of mUnits answers,
 * through removals, a re-add, a dead unit pruned by AddUnit, a destroyed unit and a unit outside the formation.
 */
TEST(
  FormationInstanceIUnitTests,
  LinkIndexAnswersAsTheScan
)
{
  LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
  lua_register(state.GetCState(), "import", &DummyImport);

  moho::RUnitBlueprint groundBp(nullptr, moho::RResId{});
  groundBp.Physics.MotionType = moho::RULEUMT_Land;
  groundBp.mFootprint.mSizeX = 1;
  groundBp.mFootprint.mSizeZ = 1;

  const auto run = [&](const bool indexed, const int count) {
    const bool saved = moho::sim_FormationIndex;
    moho::sim_FormationIndex = indexed;
    std::vector<std::unique_ptr<NonZeroOffsetIUnitStub>> stubs;
    scfa::fastvector_n<moho::WeakPtr<moho::IUnit>, 4> units{};
    for (int i = 0; i <= count; ++i) {
      stubs.push_back(
        std::make_unique<NonZeroOffsetIUnitStub>(
          static_cast<moho::EntId>(0x3000 + i),
          &groundBp,
          &state,
          moho::math::Vector3f{10.0f + static_cast<float>(i), 0.0f, 20.0f},
          true
        )
      );
      if (i < count) {
        units.push_back(moho::WeakPtr<moho::IUnit>(stubs.back().get()));
      }
    }
    std::unique_ptr<moho::CFormationInstance> formation(
      moho::CFormationInstance::Create(
        nullptr,
        &state,
        units,
        "TestFormation",
        moho::SCoordsVec2{30.0f, 40.0f},
        moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f)
      )
    );
    std::vector<int> answers;
    const auto ask = [&] {
      for (const auto& stub : stubs) {
        answers.push_back(stub != nullptr && formation->Contains(stub.get(), true) ? 1 : 0);
      }
      answers.push_back(-1);
    };
    ask();
    formation->RemoveUnit(stubs[5].get());
    formation->RemoveUnit(stubs[count - 1].get());
    ask();
    formation->AddUnit(stubs[5].get());
    formation->AddUnit(stubs[count].get());
    ask();
    stubs[7]->mDead = true;
    formation->AddUnit(stubs[count - 1].get()); // prunes the dead unit first
    ask();
    stubs[8].reset(); // its weak link drops to null
    ask();
    moho::sim_FormationIndex = saved;
    return answers;
  };
  for (const int count : {40, 15, 10}) {
    EXPECT_EQ(run(true, count), run(false, count)) << count << " units";
  }
}
#endif
