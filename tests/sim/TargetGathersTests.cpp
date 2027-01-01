// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The units around a unit that will search for targets, gathered ahead of time (sim_ParallelTargetGather) with their
// places kept in the units (sim_TargetGatherSlots), on real units and a real grid without a game.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <cstddef>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "moho/entity/EntityDb.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/core/TargetGathers.h"

namespace
{
  using Hits = scfa::core::FastVectorN<moho::CollisionResult, 10>;
  using moho::math::Vector3f;

  class TargetGathers : public ::testing::TestWithParam<bool>
  {
  protected:
    static constexpr std::size_t kUnits = 300u;
    static constexpr std::uint32_t kFirstId = 4000u;
    static constexpr float kRadius = 9.0f;

    TargetGathers()
    {
      moho::sim_Workers = 3;
      moho::sim_TargetGatherSlots = GetParam();
      new (&mSim->mCoordEntities) decltype(mSim->mCoordEntities)();
      new (&mSim->mDirtyOrder) decltype(mSim->mDirtyOrder)();
      mSim->mMapData = &mMap;
      mGrid = std::make_unique<moho::COGrid>(mSim);
      mSim->mOGrid = mGrid.get();
      mSim->mEntityDB = &mEntities;
      std::mt19937 random(7u);
      const auto place = [&random] {
        return std::uniform_real_distribution<float>(4.0f, 60.0f)(random);
      };
      for (std::size_t i = 0; i < kUnits; ++i) {
        auto unit = scfa::tests::LoneUnit();
        unit->SimulationRef = mSim;
        unit->id_ = static_cast<moho::EntId>(kFirstId + i);
        unit->mVarDat.mCurTransform.pos_ = Vector3f{place(), 0.0f, place()};
        unit->mVarDat.mLastTransform.pos_ = unit->mVarDat.mCurTransform.pos_;
        unit->mSpatialGrid = &mGrid->mEntityOccupationManager;
        unit->SetCollisionSphereShape(Vector3f::Zero(), 1.0f);
        mEntities.mFlatUnits.Insert(unit->id_, unit.get());
        mUnits.push_back(std::move(unit));
      }
      mSim->mCurTick = NextStart();
    }

    ~TargetGathers() override
    {
      for (const auto& unit : mUnits) {
        unit->SetCollisionShapeNone();
        unit->UnlinkDirty();
        unit->SimulationRef = nullptr;
      }
      mUnits.clear();
      moho::sim_TargetGatherSlots = true;
      moho::sim_Workers = 0;
    }

    /**
     * Notes left by another case must not fall on this one's steps.
     */
    [[nodiscard]] static std::uint32_t NextStart()
    {
      static std::uint32_t sStart = 0u;
      return sStart += 1000u;
    }

    void Note(
      moho::Unit& unit,
      const std::uint32_t period,
      const float radius = kRadius
    )
    {
      moho::GATHER_NoteTargets(unit, radius, mSim->mCurTick, mSim->mCurTick - period);
    }

    void Step()
    {
      ++mSim->mCurTick;
      moho::GATHER_PrepareTargets(*mSim);
    }

    [[nodiscard]] const Hits* Take(
      const moho::Unit& unit,
      const float radius = kRadius
    ) const
    {
      return moho::GATHER_TakeTargets(unit, radius, unit.GetPosition());
    }

    /**
     * Whether the prepared gather of `unit` is there and holds what a search by itself finds.
     */
    [[nodiscard]] ::testing::AssertionResult Right(
      const moho::Unit& unit
    ) const
    {
      const Hits* const prepared = Take(unit);
      if (prepared == nullptr) {
        return ::testing::AssertionFailure() << "nothing prepared for 0x" << std::hex << unit.id_;
      }
      Hits own;
      moho::EntitiesAroundPoint(own, kRadius, *mGrid, moho::ENTITYTYPE_Unit, unit.GetPosition(), 0u);
      if (own.size() != prepared->size()) {
        return ::testing::AssertionFailure() << prepared->size() << " units instead of " << own.size();
      }
      for (std::size_t i = 0; i < own.size(); ++i) {
        if (own[i].sourceEntity != (*prepared)[i].sourceEntity) {
          return ::testing::AssertionFailure() << "another unit at place " << i;
        }
      }
      return ::testing::AssertionSuccess();
    }

    std::unique_ptr<scfa::tests::SimStorage> mStorage = std::make_unique<scfa::tests::SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mStorage->bytes);
    moho::STIMap mMap{65u, 65u};
    moho::EntityDB mEntities;
    std::unique_ptr<moho::COGrid> mGrid;
    std::vector<std::unique_ptr<moho::Unit>> mUnits;
  };
} // namespace

INSTANTIATE_TEST_SUITE_P(Places, TargetGathers, ::testing::Bool(), [](const ::testing::TestParamInfo<bool>& info) {
  return info.param ? "InTheUnits" : "InATable";
});

TEST_P(
  TargetGathers,
  EachNotedUnitFindsItsOwnGather
)
{
  for (std::size_t i = 0; i < kUnits; ++i) {
    if (i % 4u != 0u) {
      Note(*mUnits[(i * 7u) % kUnits], i % 2u == 0u ? 1u : 2u);
    }
  }
  std::size_t found = 0u;
  for (std::uint32_t step = 1u; step <= 2u; ++step) {
    Step();
    for (std::size_t i = 0; i < kUnits; ++i) {
      const moho::Unit& unit = *mUnits[(i * 7u) % kUnits];
      if (i % 4u != 0u && (i % 2u == 0u ? 1u : 2u) == step) {
        ASSERT_TRUE(Right(unit)) << "step " << step << ", note " << i;
        found += Take(unit)->size() > 1u ? 1u : 0u;
      } else {
        EXPECT_EQ(Take(unit), nullptr) << "step " << step << ", note " << i;
      }
    }
  }
  EXPECT_GT(found, kUnits / 4u) << "most units have others around them";
  Step();
  EXPECT_EQ(Take(*mUnits[7]), nullptr) << "nobody noted this step";
}

TEST_P(
  TargetGathers,
  AGatherThatNoLongerFitsIsNotGiven
)
{
  for (const auto& unit : mUnits) {
    Note(*unit, 1u);
  }
  Step();
  EXPECT_TRUE(Right(*mUnits[3]));
  EXPECT_EQ(Take(*mUnits[3], kRadius + 1.0f), nullptr) << "another radius";
  Vector3f aside = mUnits[3]->GetPosition();
  aside.x += 0.5f;
  EXPECT_EQ(moho::GATHER_TakeTargets(*mUnits[3], kRadius, aside), nullptr) << "another place";
  ++moho::gUnitPlacesVersion;
  EXPECT_EQ(Take(*mUnits[3]), nullptr) << "a unit has moved";
}

TEST_P(
  TargetGathers,
  AUnitThatSearchedAgainInBetweenHasItsLastNote
)
{
  moho::Unit& unit = *mUnits[11];
  Note(*mUnits[10], 3u);
  Note(unit, 3u);
  Step();
  Note(*mUnits[12], 4u);
  Note(unit, 4u); // it searched early, and comes four steps from now
  Step();
  Step();
  EXPECT_TRUE(Right(*mUnits[10]));
  if (GetParam()) {
    EXPECT_EQ(Take(unit), nullptr) << "the older note is void";
  }
  Step();
  Step();
  EXPECT_TRUE(Right(unit));
  EXPECT_TRUE(Right(*mUnits[12]));
}

TEST_P(
  TargetGathers,
  GoneAndLoadedUnitsAreLeftOut
)
{
  for (int round = 0; round < 2; ++round) { // the second leaves the first one's gathers at the same places
    for (const auto& unit : mUnits) {
      Note(*unit, 1u);
    }
    if (round == 0) {
      Step();
      ASSERT_TRUE(Right(*mUnits[20]));
    }
  }
  // One is gone, and another stands under the id of a noted one, as after a load: it has noted nothing itself.
  mEntities.mFlatUnits.Erase(mUnits[20]->id_);
  auto loaded = scfa::tests::LoneUnit();
  loaded->SimulationRef = mSim;
  loaded->id_ = mUnits[21]->id_;
  mEntities.mFlatUnits.Erase(loaded->id_);
  mEntities.mFlatUnits.Insert(loaded->id_, loaded.get());
  Step();
  EXPECT_EQ(Take(*mUnits[20]), nullptr);
  EXPECT_EQ(Take(*mUnits[21]), nullptr);
  if (GetParam()) {
    EXPECT_EQ(Take(*loaded), nullptr);
  }
  EXPECT_TRUE(Right(*mUnits[19]));
  EXPECT_TRUE(Right(*mUnits[22]));
  loaded->SimulationRef = nullptr;
}

#endif
