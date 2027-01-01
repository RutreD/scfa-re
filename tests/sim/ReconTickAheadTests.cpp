// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// An army's ReconTick whose units were compared with its blips beforehand (sim_ReconTickAhead,
// src/moho/ai/ReconTickAhead.h) leaves the records, lists and checksum of the ordinary one, also when something is
// changed after the comparison: each reason to drop what was prepared has a test. Leaving out the stop that a script's
// engine call makes has to be seen by the check mode.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/ReconBlipIndex.h"
#include "moho/ai/ReconTickAhead.h"
#include "moho/entity/EntityDb.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/ReadArchive.h"

namespace
{
  constexpr std::uint32_t kFirstUnit = 0x100000u;

  /**
   * A unit or blip in no game, constructed as a load does it.
   */
  template <class T>
  [[nodiscard]] std::unique_ptr<T> Lone()
  {
    const auto noSim = std::make_shared<std::istringstream>("0"); // the null pointer's marker
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(noSim));
    scfa::SerConstructResult result;
    T::MemberConstruct(*archive, 0, scfa::RRef{}, result);
    return std::unique_ptr<T>(static_cast<T*>(result.mInfo.object));
  }

  /**
   * The army that looks. An intel event asks it for its brain, whose script would run then.
   */
  class LookingArmy final : public moho::CArmyImpl
  {
  public:
    moho::CAiBrain* GetArmyBrain() override
    {
      if (script) {
        std::exchange(script, nullptr)();
      }
      return nullptr;
    }
    std::function<void()> script;
  };

  /**
   * What a ReconTick leaves.
   */
  struct Outcome
  {
    std::string checksum;
    std::vector<std::uint32_t> flags;
    std::vector<float> healths;
    std::vector<int> dead;
    std::vector<std::size_t> listed; // the army's blips, by unit
    std::size_t entries = 0u;

    bool operator==(const Outcome&) const = default;
  };

  /**
   * Units of an enemy army, each with a blip; all of them seen, unless the looking army is put under fog: it has no
   * intel grids.
   */
  struct Scene
  {
    static constexpr std::size_t kUnits = 3u * moho::CReconTickAhead::kBlockUnits + 5u;

    Scene()
    {
      new (&sim->mContext) scfa::MD5Context();
      sim->mContext.Reset();
      new (&sim->mArmiesList) decltype(sim->mArmiesList)();
      sim->mEntityDB = &entities;
      sim->mMapData = &map;
      for (moho::CArmyImpl* const army : {static_cast<moho::CArmyImpl*>(&looking), &enemy}) {
        army->Simulation = sim;
        army->mConstDat.mArmyIndex = static_cast<std::int32_t>(sim->mArmiesList.size());
        sim->mArmiesList.push_back(army);
      }
      db = std::make_unique<moho::CAiReconDBImpl>(&looking, false);
      (void)db->mVisibleToReconCategory.mBits.Add(0u);
      for (std::size_t i = 0u; i < kUnits; ++i) {
        AddUnit(kFirstUnit + 2u * static_cast<std::uint32_t>(i), i % 3u == 0u ? standing : mobile);
        AddBlip(i);
      }
      db->ReconTick(2); // every blip holds what its unit has
      sim->mContext.Reset();
    }
    ~Scene()
    {
      moho::gReconTickAhead.StopAndWait();
      db.reset();
      for (const auto& unit : units) {
        unit->mReconBlips.clear();
        unit->UnitMotion = nullptr;
        unit->ArmyRef = nullptr;
        unit->SimulationRef = nullptr;
      }
      blips.clear();
      for (moho::CArmyImpl* const army : {static_cast<moho::CArmyImpl*>(&looking), &enemy}) {
        army->Simulation = nullptr;
      }
      using Armies = decltype(sim->mArmiesList);
      sim->mArmiesList.~Armies();
    }

    void AddUnit(
      const std::uint32_t id,
      moho::RUnitBlueprint& blueprint
    )
    {
      auto unit = Lone<moho::Unit>();
      unit->SimulationRef = sim;
      unit->BluePrint = &blueprint;
      unit->ArmyRef = &enemy;
      unit->id_ = static_cast<moho::EntId>(id);
      unit->mVarDat.mLayerMask = moho::LAYER_Land;
      unit->mVarDat.mHealth = unit->mVarDat.mMaxHealth = 100.0f;
      unit->mVarDat.mFractionComplete = 1.0f;
      if (&blueprint == &mobile) {
        unit->UnitMotion = &motion; // only asked for
      }
      entities.mFlatUnits.Insert(id, unit.get());
      units.push_back(std::move(unit));
    }

    /**
     * Unit `i`'s blip in the looking army's map; the enemy's mark on it keeps it alive.
     */
    void AddBlip(
      const std::size_t i,
      const bool known = true
    )
    {
      auto blip = Lone<moho::ReconBlip>();
      blip->id_ = static_cast<moho::EntId>(0x20000000u + i);
      blip->mCreator.ResetFromObject(units[i].get());
      blip->mDeleteWhenStale = units[i]->IsMobile() ? 1u : 0u;
      blip->mReconDat.resize(2u, moho::SPerArmyReconInfo{});
      blip->mReconDat[1].mNeedsFlush = 1u;
      units[i]->mReconBlips.push_back(blip.get());
      if (known) {
        blip->mReconDat[0].mNeedsFlush = 1u;
        (void)db->mBlipMap.insert(
          {moho::SReconKey{moho::WeakPtr<moho::Entity>(units[i].get()), static_cast<std::uint32_t>(units[i]->id_)},
           blip.get()}
        );
      }
      blips.push_back(std::move(blip));
    }

    void Prepare(
      const std::size_t from = 0u,
      const std::size_t step = 1u
    )
    {
      const std::size_t parts = moho::gReconTickAhead.Start(*db);
      ASSERT_GT(parts, 0u);
      for (std::size_t part = from; part < parts; part += step) {
        moho::gReconTickAhead.Prepare(part);
      }
    }

    [[nodiscard]] Outcome Tick()
    {
      db->ReconTick(2);
      Outcome outcome;
      outcome.checksum = sim->mContext.Digest().ToString().c_str();
      for (const auto& blip : blips) {
        const moho::SPerArmyReconInfo& record = blip->mReconDat[0];
        outcome.flags.push_back(record.mReconFlags | (record.mNeedsFlush != 0u ? 0x80000000u : 0u));
        outcome.healths.push_back(record.mHealth);
        outcome.dead.push_back(record.mMaybeDead);
      }
      for (const moho::ReconBlip* const blip : db->mBblips) {
        outcome.listed.push_back(static_cast<std::size_t>(blip->id_));
      }
      outcome.entries = db->mBlipMap.size();
      return outcome;
    }

    void Hurt(
      const std::size_t i
    )
    {
      units[i]->mVarDat.mHealth -= 7.0f;
    }

    std::unique_ptr<std::byte[]> storage = std::make_unique<std::byte[]>(sizeof(moho::Sim) + alignof(moho::Sim));
    moho::Sim* sim = reinterpret_cast<moho::Sim*>(
      (reinterpret_cast<std::uintptr_t>(storage.get()) + alignof(moho::Sim) - 1u) & ~(alignof(moho::Sim) - 1u)
    );
    moho::STIMap map{33u, 33u};
    moho::EntityDB entities;
    moho::RUnitBlueprint mobile{nullptr, moho::RResId{}};
    moho::RUnitBlueprint standing{nullptr, moho::RResId{}};
    moho::CUnitMotion motion;
    LookingArmy looking;
    moho::CArmyImpl enemy;
    std::vector<std::unique_ptr<moho::Unit>> units;
    std::vector<std::unique_ptr<moho::ReconBlip>> blips;
    std::unique_ptr<moho::CAiReconDBImpl> db;
  };

  class ReconTickAhead : public ::testing::Test
  {
  protected:
    ReconTickAhead()
    {
      moho::sim_ReconTickAhead = true;
      moho::sim_ReconTickAheadMin = 0;
      moho::gReconTickAhead.mCounts = {};
    }
    ~ReconTickAhead() override
    {
      moho::sim_ReconTickAheadMin = mUsualMin;
      moho::sim_ReconTickAheadCheck = false;
    }

    /**
     * The tick after `before` and `change`, the ordinary way.
     */
    [[nodiscard]] static Outcome Ordinary(
      const std::function<void(Scene&)>& change
    )
    {
      Scene scene;
      change(scene);
      return scene.Tick();
    }

    [[nodiscard]] static std::uint64_t Counted(
      const moho::CReconTickAhead::EKind kind
    )
    {
      return moho::gReconTickAhead.mCounts.mUnits[static_cast<std::size_t>(kind)];
    }

  private:
    int mUsualMin = moho::sim_ReconTickAheadMin;
  };

  using enum moho::CReconTickAhead::EKind;

  /**
   * Every kind of turn, in several blocks: units nobody changed, hurt ones, one that died, one with another name, one
   * not known yet, one of an own army.
   */
  void ChangeSome(
    Scene& scene
  )
  {
    for (const std::size_t i : {1u, 63u, 64u, 130u}) {
      scene.Hurt(i);
    }
    scene.units[70]->DestroyQueuedFlag = 1u;
    scene.units[72]->DestroyQueuedFlag = 1u; // a standing one: its blip stays as an orphan
    scene.blips[5]->mUnitVarDat.mCustomName.assign("old", 3u);
    scene.blips[5]->mNameCurrent = 0u;
    scene.units[80]->ArmyRef = &scene.looking;
  }

  TEST_F(
    ReconTickAhead,
    LeavesWhatTheOrdinaryTickLeaves
  )
  {
    const Outcome ordinary = Ordinary(ChangeSome);
    Scene scene;
    ChangeSome(scene);
    scene.Prepare();
    EXPECT_EQ(scene.Tick(), ordinary);
    EXPECT_EQ(scene.blips[5]->mUnitVarDat.mCustomName.size(), 0u);
    EXPECT_EQ(Counted(Refresh), 4u);
    EXPECT_EQ(Counted(Visit), 1u);
    EXPECT_EQ(Counted(Nothing), 3u);
    EXPECT_EQ(Counted(Same), Scene::kUnits - 8u);
    EXPECT_EQ(moho::gReconTickAhead.mCounts.mOrdinary, 0u);
  }

  TEST_F(
    ReconTickAhead,
    ARenamedUnitGetsItsNewNameAndEqualNamesStayPrepared
  )
  {
    const auto rename = [](Scene& scene) {
      scene.units[5]->SetCustomName("new");
      scene.blips[5]->mSyncColdSent = 1u; // the client has the old name
      scene.blips[6]->mNameCurrent = 0u;  // equal names, the flag unset
    };
    const Outcome ordinary = Ordinary(rename);
    Scene scene;
    ASSERT_EQ(scene.blips[5]->mNameCurrent, 1u);
    rename(scene);
    EXPECT_EQ(scene.blips[5]->mNameCurrent, 0u);
    scene.Prepare();
    EXPECT_EQ(scene.Tick(), ordinary);
    EXPECT_EQ(scene.blips[5]->mUnitVarDat.mCustomName.view(), "new");
    EXPECT_EQ(scene.blips[5]->mSyncColdSent, 0u);
    EXPECT_EQ(scene.blips[6]->mNameCurrent, 0u) << "its turn was taken the ordinary way";
    EXPECT_EQ(Counted(Visit), 1u);
    EXPECT_EQ(Counted(Same), Scene::kUnits - 1u);
  }

  TEST_F(
    ReconTickAhead,
    UnderFogOnlyStandingUnitsKeepTheirBlips
  )
  {
    const auto fog = [](Scene& scene) {
      scene.db->mFogOfWar = 1u;
      scene.db->mVisionGrid = std::make_shared<moho::CIntelGrid>(&scene.map, 2u);
    };
    const Outcome ordinary = Ordinary(fog);
    EXPECT_EQ(ordinary.flags[0], 0x80000000u | static_cast<std::uint32_t>(moho::RECON_LOSEver));
    EXPECT_EQ(ordinary.flags[1], 0u);
    Scene scene;
    fog(scene);
    scene.Prepare();
    EXPECT_EQ(scene.Tick(), ordinary);
  }

  TEST_F(
    ReconTickAhead,
    AStopDropsWhatWasPrepared
  )
  {
    const Outcome ordinary = Ordinary([](Scene& scene) {
      scene.Hurt(3u);
    });
    Scene scene;
    scene.Prepare();
    scene.Hurt(3u);
    moho::gReconTickAhead.Stop();
    EXPECT_EQ(scene.Tick(), ordinary);
    EXPECT_EQ(Counted(Same), 0u);
  }

  TEST_F(
    ReconTickAhead,
    AScriptInAUnitsTurnDropsTheRest
  )
  {
    // Unit 70's blip has lost its flags, so its turn tells the army's brain, whose script hurts a later unit.
    const auto arm = [](Scene& scene, const bool stops) {
      scene.blips[70]->SetReconFlags(0, 0u);
      scene.looking.script = [&scene, stops] {
        if (stops) {
          moho::gReconTickAhead.Stop(); // as the call gate does before the engine function runs
        }
        scene.Hurt(71u);
        scene.Hurt(150u);
      };
    };
    const Outcome ordinary = Ordinary([&](Scene& scene) {
      arm(scene, false);
    });
    {
      Scene scene;
      arm(scene, true);
      scene.Prepare();
      EXPECT_EQ(scene.Tick(), ordinary);
      EXPECT_EQ(Counted(Same), 70u);
      EXPECT_EQ(moho::gReconTickAhead.mCounts.mStopped, 1u);
    }
    {
      moho::sim_ReconTickAheadCheck = true;
      Scene scene;
      arm(scene, false);
      scene.Prepare();
      (void)scene.Tick();
      EXPECT_EQ(moho::gReconTickAhead.mCounts.mWrong, 2u) << "the check mode has to see a missing stop";
    }
  }

  TEST_F(
    ReconTickAhead,
    AScriptAtADeadUnitDropsTheRest
  )
  {
    // The first unit is gone; what is told about its blip lets another one die.
    const auto arm = [](Scene& scene, const bool stops) {
      scene.units[1]->DestroyQueuedFlag = 1u;
      scene.looking.script = [&scene, stops] {
        if (stops) {
          moho::gReconTickAhead.Stop();
        }
        scene.units[100]->DestroyQueuedFlag = 1u;
      };
    };
    const Outcome ordinary = Ordinary([&](Scene& scene) {
      arm(scene, false);
    });
    Scene scene;
    arm(scene, true);
    scene.Prepare();
    EXPECT_EQ(scene.Tick(), ordinary);
    EXPECT_EQ(ordinary.entries, Scene::kUnits - 2u);
  }

  TEST_F(
    ReconTickAhead,
    ANewUnitDropsTheRest
  )
  {
    const auto add = [](Scene& scene) {
      scene.AddUnit(kFirstUnit + 1u, scene.mobile); // behind the first unit
      scene.AddBlip(Scene::kUnits);
    };
    const Outcome ordinary = Ordinary(add);
    Scene scene;
    scene.Prepare();
    add(scene);
    EXPECT_EQ(scene.Tick(), ordinary);
    EXPECT_EQ(Counted(Same), 0u);
  }

  TEST_F(
    ReconTickAhead,
    PartsNobodyPreparedAreDoneTheOrdinaryWay
  )
  {
    const Outcome ordinary = Ordinary(ChangeSome);
    for (const std::size_t from : {0u, 1u}) {
      moho::gReconTickAhead.mCounts = {};
      Scene scene;
      ChangeSome(scene);
      scene.Prepare(from, 2u);
      EXPECT_EQ(scene.Tick(), ordinary);
      EXPECT_GT(Counted(Same), 0u);
      EXPECT_GT(moho::gReconTickAhead.mCounts.mOrdinary, 0u);
    }
  }

  TEST_F(
    ReconTickAhead,
    TheCheckModeFindsNothingWrong
  )
  {
    const Outcome ordinary = Ordinary(ChangeSome);
    moho::sim_ReconTickAheadCheck = true;
    Scene scene;
    ChangeSome(scene);
    scene.Prepare();
    EXPECT_EQ(scene.Tick(), ordinary);
    EXPECT_EQ(moho::gReconTickAhead.mCounts.mWrong, 0u);
  }

  /**
   * sim_ReconBlipIndex: the table finds what a map finds while blips come, change and go, also when it has to grow and
   * when ids share a place, and it is empty again after `Drop`.
   */
  TEST(
    ReconBlipIndex,
    FindsWhatAMapFinds
  )
  {
    std::mt19937 rng(3u);
    std::vector<char> places(4096u);
    const auto blip = [&](const std::size_t at) {
      return reinterpret_cast<moho::ReconBlip*>(&places[at]);
    };
    moho::ReconBlipIndex index;
    EXPECT_FALSE(index.IsBuilt());
    for (int round = 0; round < 3; ++round) {
      index.Start(static_cast<std::size_t>(round) * 300u);
      ASSERT_TRUE(index.IsBuilt());
      std::map<std::uint32_t, moho::ReconBlip*> plain;
      std::uniform_int_distribution<std::uint32_t> serial(0u, round == 0 ? 90u : 1500u);
      std::uniform_int_distribution<std::uint32_t> army(0u, 13u);
      std::uniform_int_distribution<std::size_t> place(0u, places.size() - 1u);
      std::uniform_int_distribution<int> kind(0, 9);
      const auto anyId = [&] {
        return (army(rng) << 20u) | serial(rng);
      };
      for (int step = 0; step < 60000; ++step) {
        const std::uint32_t id = anyId();
        // Fills up first, then empties, then both.
        const int remove = step < 20000 ? 1 : step < 40000 ? 8 : 5;
        if (kind(rng) < remove) {
          index.Set(id, nullptr);
          plain.erase(id);
        } else {
          moho::ReconBlip* const set = blip(place(rng));
          index.Set(id, set);
          plain[id] = set;
        }
        ASSERT_EQ(index.Count(), plain.size());
        const std::uint32_t asked = anyId();
        const auto found = plain.find(asked);
        ASSERT_EQ(index.Find(asked), found != plain.end() ? found->second : nullptr) << "step " << step;
        if (step % 5000 == 0) {
          for (const auto& [known, value] : plain) {
            ASSERT_EQ(index.Find(known), value) << "step " << step;
          }
        }
      }
      index.Drop();
      EXPECT_FALSE(index.IsBuilt());
      EXPECT_EQ(index.Count(), 0u);
    }
  }
} // namespace

#endif
