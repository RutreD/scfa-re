// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Whether a new formation counts as the one a unit still remembers: only when the sim's own order says so, never
// because of the memory it got or of the thread that freed something else.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <sstream>
#include <thread>
#include <typeinfo>
#include <vector>

#include <gtest/gtest.h>

#include "LoneUnit.h"
#include "legacy/containers/Map.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/animation/CAniPose.h"
#include "moho/containers/BVIntSet.h"
#include "moho/entity/EntityDb.h"
#include "moho/render/CDecalBuffer.h"
#include "moho/render/CDecalHandle.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/IdPool.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SyncWalkChunks.h"
#include "moho/sim/STIMap.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/FastVectorEntIdReflection.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"

namespace
{
  std::shared_ptr<std::FILE> TemporaryFile()
  {
    return std::shared_ptr<std::FILE>(std::tmpfile(), [](std::FILE* const f) {
      if (f != nullptr) {
        std::fclose(f);
      }
    });
  }
} // namespace

#if SCFA_ARCH_64BIT
namespace
{
  using moho::SimBlockLane;

  class BlockLane : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::tIsSimThread = true;
      SimBlockLane::SetFreeNumbers({});
    }

    void TearDown() override
    {
      SimBlockLane::SetFreeNumbers({});
      moho::tIsSimThread = false;
    }

    /**
     * A formation's memory and number, without the game its constructor needs.
     */
    [[nodiscard]] static moho::CFormationInstance* NewFormation()
    {
      void* const memory = moho::CAiFormationInstance::operator new(sizeof(moho::CAiFormationInstance));
      return static_cast<moho::CFormationInstance*>(static_cast<moho::CAiFormationInstance*>(memory));
    }

    static void Free(
      moho::CFormationInstance* const formation
    )
    {
      moho::CAiFormationInstance::operator delete(
        static_cast<moho::CAiFormationInstance*>(formation), sizeof(moho::CAiFormationInstance)
      );
    }

    /**
     * What `UpdateInfoCache` keeps of the unit's formation.
     */
    static void Remember(
      moho::Unit& unit,
      moho::CFormationInstance* const formation
    )
    {
      unit.mInfoCache.mFormationLayer = formation;
      unit.mInfoCache.mFormationNumber = SimBlockLane::NumberOf(formation);
    }

    /**
     * `from`'s cache as a keyframe holds it, loaded into `to`; the pointers are found afterwards, as in a load.
     */
    static void SaveAndLoad(
      const moho::Unit& from,
      moho::Unit& to
    )
    {
      const std::shared_ptr<std::FILE> file(std::tmpfile(), [](std::FILE* const f) {
        if (f != nullptr) {
          std::fclose(f);
        }
      });
      ASSERT_NE(file, nullptr);
      moho::gSimExactArchive.store(true);
      {
        const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
        from.mInfoCache.MemberSerialize(archive.get(), 1, scfa::RRef{});
        archive->Close();
      }
      std::rewind(file.get());
      {
        const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
        to.mInfoCache.MemberDeserialize(archive.get(), 1, scfa::RRef{});
      }
      moho::gSimExactArchive.store(false);
    }

    /**
     * An 11-bone pose's array, freed on another thread as a worker or the client does, or on this one.
     */
    static void MakeAndFreePoseArray(
      const bool onSimThread
    )
    {
      moho::CAniPoseBoneArray bones{};
      bones.resize(moho::CAniPoseBoneArray::kBinaryLaneBones, moho::CAniPoseBone{});
      if (onSimThread) {
        bones.FreeHeapBones();
      } else {
        std::thread([&bones] {
          bones.FreeHeapBones();
        }).join();
      }
    }

    std::unique_ptr<moho::Unit> mEarlier = scfa::tests::LoneUnit();
    std::unique_ptr<moho::Unit> mLater = scfa::tests::LoneUnit();
  };

  /**
   * An order's running task, which keeps the order's formation as the attack, patrol and formation move tasks do.
   */
  class FormationTask final : public moho::CCommandTask
  {
  public:
    FormationTask(
      moho::CCommandTask* const parent,
      moho::CFormationInstance* const formation,
      SimBlockLane::Number& atItsEnd
    )
      : CCommandTask(parent)
      , mFormation(formation)
      , mAtItsEnd(atItsEnd)
    {}

    ~FormationTask() override
    {
      mAtItsEnd = SimBlockLane::NumberOf(mFormation);
    }

    int Execute() override
    {
      return 1;
    }

  private:
    moho::CFormationInstance* mFormation;
    SimBlockLane::Number& mAtItsEnd;
  };
} // namespace

TEST_F(
  BlockLane,
  TheNextFormationCountsAsTheOneFreedLast
)
{
  moho::CFormationInstance* const first = NewFormation();
  Remember(*mEarlier, first);
  EXPECT_TRUE(mEarlier->mInfoCache.FormationIsAlive());
  Free(first);
  EXPECT_FALSE(mEarlier->mInfoCache.FormationIsAlive());

  moho::CFormationInstance* const next = NewFormation();
  Remember(*mLater, next);
  EXPECT_TRUE(mEarlier->IsSameFormationLayerWith(mLater.get()));

  moho::CFormationInstance* const other = NewFormation();
  Remember(*mLater, other);
  EXPECT_FALSE(mEarlier->IsSameFormationLayerWith(mLater.get()));
  Free(other);
  Free(next);
}

/**
 * When the game is saved, a new formation has the freed one's number, in other memory. The loaded unit counts as in the
 * same formation, as before, but must not follow it.
 */
TEST_F(
  BlockLane,
  AUnitRemembersAFreedFormationThroughAKeyframe
)
{
  moho::CFormationInstance* const first = NewFormation();
  moho::CFormationInstance* const second = NewFormation();
  Remember(*mEarlier, first);
  const SimBlockLane::Number number = mEarlier->mInfoCache.FormationKey();
  Free(first);
  Free(second);
  SimBlockLane::Skip(); // an 11-bone pose takes the second's number
  moho::CFormationInstance* const holder = NewFormation();
  ASSERT_EQ(SimBlockLane::NumberOf(holder), number);
  ASSERT_NE(holder, first);
  Remember(*mLater, holder);
  EXPECT_TRUE(mEarlier->IsSameFormationLayerWith(mLater.get()));
  EXPECT_FALSE(mEarlier->mInfoCache.FormationIsAlive());

  const std::unique_ptr<moho::Unit> loaded = scfa::tests::LoneUnit();
  const std::unique_ptr<moho::Unit> loadedLater = scfa::tests::LoneUnit();
  SaveAndLoad(*mEarlier, *loaded);
  SaveAndLoad(*mLater, *loadedLater);
  moho::SIM_NoteKeyframeBlock(number, holder); // as the formation's own load does
  moho::SIM_ResolveKeyframeFormationPointers();

  EXPECT_EQ(loaded->mInfoCache.FormationKey(), number);
  EXPECT_TRUE(loaded->mInfoCache.HasFormation());
  EXPECT_FALSE(loaded->mInfoCache.FormationIsAlive());
  EXPECT_TRUE(loaded->IsSameFormationLayerWith(loadedLater.get()));
  EXPECT_EQ(loadedLater->mInfoCache.mFormationLayer, holder);
  EXPECT_TRUE(loadedLater->mInfoCache.FormationIsAlive());

  Free(holder);
  moho::CFormationInstance* const next = NewFormation();
  Remember(*loadedLater, next);
  EXPECT_TRUE(loaded->IsSameFormationLayerWith(loadedLater.get())) << "the next formation takes the number";
  Free(next);
}

/**
 * The pose takes the freed formation's place in the list. Where and by whom its memory is freed changes nothing.
 */
TEST_F(
  BlockLane,
  APoseFreedOnAnyThreadLeavesTheNextFormationNew
)
{
  for (const bool onSimThread : {true, false}) {
    for (int round = 0; round < 64; ++round) {
      moho::CFormationInstance* const first = NewFormation();
      Remember(*mEarlier, first);
      Free(first);
      MakeAndFreePoseArray(onSimThread);
      moho::CFormationInstance* const next = NewFormation();
      Remember(*mLater, next);
      EXPECT_FALSE(mEarlier->IsSameFormationLayerWith(mLater.get())) << "round " << round << ", " << onSimThread;
      Free(next);
      MakeAndFreePoseArray(onSimThread); // the next round starts with an empty list too
    }
  }
}

TEST_F(
  BlockLane,
  OtherThreadsNeverTouchTheList
)
{
  SimBlockLane::Return(7u);
  std::thread([] {
    EXPECT_NE(SimBlockLane::Take(), 7u);
    SimBlockLane::Skip();
    SimBlockLane::Return(8u);
  }).join();
  EXPECT_EQ(SimBlockLane::FreeNumbers(), std::vector<SimBlockLane::Number>{7u});
}

TEST_F(
  BlockLane,
  NewNumbersStartAfterTheSavedOnes
)
{
  const SimBlockLane::Number saved = SimBlockLane::Take() + 1'000u;
  SimBlockLane::SetFreeNumbers({3u, saved});
  EXPECT_EQ(SimBlockLane::Take(), saved);
  EXPECT_EQ(SimBlockLane::Take(), 3u);
  EXPECT_GT(SimBlockLane::Take(), saved);
}

TEST_F(
  BlockLane,
  HeldStorageKeepsItsNumberThroughAKeyframe
)
{
  const std::byte storage[2]{};
  SimBlockLane::SetFreeNumbers({5u, 6u});
  SimBlockLane::NoteStorageAllocated(&storage[0], 800u);
  ASSERT_EQ(SimBlockLane::HeldNumbers().size(), 1u);
  EXPECT_EQ(SimBlockLane::HeldNumbers().front().number, 6u);
  const std::vector<SimBlockLane::HeldNumber> saved = SimBlockLane::HeldNumbers();

  // The load: the list is set, the storage is made again while the list stands still, and then gets its number.
  SimBlockLane::SetFreeNumbers({5u});
  moho::gSimKeyframeRestoring.store(true);
  SimBlockLane::NoteStorageAllocated(&storage[1], 800u);
  moho::gSimKeyframeRestoring.store(false);
  SimBlockLane::AdoptHeldNumbers(saved);
  EXPECT_EQ(SimBlockLane::FreeNumbers(), std::vector<SimBlockLane::Number>{5u});

  SimBlockLane::NoteStorageFreed(&storage[1]);
  EXPECT_EQ(SimBlockLane::Take(), 6u);
}

/**
 * A load leaves numbers without storage, and empty lists free null: the running game has nothing for that.
 */
TEST_F(
  BlockLane,
  AnEmptyListGivesBackNoNumberAfterALoad
)
{
  SimBlockLane::SetFreeNumbers({7u, 8u});
  SimBlockLane::AdoptHeldNumbers({SimBlockLane::HeldNumber{nullptr, 864u, 9u}});
  {
    scfa::core::FastVector<unsigned int> ids;
  }
  EXPECT_EQ(SimBlockLane::FreeNumbers(), (std::vector<SimBlockLane::Number>{7u, 8u}));
}

/**
 * A pool of ids gives numbers back and takes them when a set of its ring or of its free ids grows or goes. A save
 * changes none of that, and the loaded pool does it in the same steps with the same numbers.
 */
TEST_F(
  BlockLane,
  IdSetsKeepTheirRoomAndNumbersThroughASave
)
{
  SimBlockLane::SetFreeNumbers({1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u});
  // Words of a set whose highest id is `words * 32 - 1`; 193 to 224 words hold a number.
  const auto release = [](moho::IdPool& pool, const unsigned int words) {
    (void)pool.QueueReleasedLowId(0u);
    (void)pool.QueueReleasedLowId(words * 32u - 1u);
  };
  // As the entity database keeps them, one for each kind and army.
  fa::map<std::uint32_t, moho::IdPool> pools;
  scfa::RType* const poolsType = scfa::LookupRType(typeid(std::map<unsigned int, moho::IdPool>));
  moho::IdPool& pool = pools[3u];
  pool.mNextLowId = 100'000;
  release(pool, 200u);
  pool.Update();
  release(pool, 210u);
  pool.Update();
  release(pool, 100u);
  // The free ids: room for 215 words, and 195 of them used.
  pool.mReleasedLows.mWords.Resize(215u, ~0u);
  pool.mReleasedLows.mWords.Resize(195u, ~0u);
  const std::vector<SimBlockLane::Number> list = SimBlockLane::FreeNumbers();
  ASSERT_EQ(list.size(), 6u);

  const std::shared_ptr<std::FILE> file = TemporaryFile();
  ASSERT_NE(file, nullptr);
  moho::gSimExactArchive.store(true);
  {
    const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
    archive->Write(poolsType, &pools, scfa::RRef{});
    archive->Close();
  }
  moho::gSimExactArchive.store(false);
  EXPECT_EQ(SimBlockLane::FreeNumbers(), list) << "the save changed the running game";

  // 120 steps with what each does to the list; the sets grow, move to the free ids and go.
  const auto play = [&](moho::IdPool& played) {
    std::vector<std::vector<SimBlockLane::Number>> lists;
    for (unsigned int step = 0; step < 120u; ++step) {
      release(played, step % 7u == 0u ? 205u : 20u);
      if (step == 3u) {
        played.mReleasedLows.mWords.Resize(212u, ~0u); // within the room it had
      } else if (step == 5u) {
        played.mReleasedLows.mWords.Resize(220u, ~0u);
      }
      played.Update();
      lists.push_back(SimBlockLane::FreeNumbers());
    }
    return lists;
  };
  const auto running = play(pool);

  SimBlockLane::SetFreeNumbers(list);
  fa::map<std::uint32_t, moho::IdPool> loaded;
  std::rewind(file.get());
  moho::gSimExactArchive.store(true);
  moho::gSimKeyframeRestoring.store(true);
  {
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
    archive->Read(poolsType, &loaded, scfa::RRef{});
  }
  moho::gSimKeyframeRestoring.store(false);
  moho::gSimExactArchive.store(false);
  SimBlockLane::AdoptHeldNumbers({});
  EXPECT_EQ(SimBlockLane::HeldNumbers().size(), 3u);
  const auto continued = play(loaded[3u]);
  for (std::size_t step = 0; step < running.size(); ++step) {
    // A number that was never used before can have another name in the loaded game.
    ASSERT_EQ(continued[step].size(), running[step].size()) << "step " << step;
    for (std::size_t i = 0; i < running[step].size(); ++i) {
      if (running[step][i] <= 9u || continued[step][i] <= 9u) {
        EXPECT_EQ(continued[step][i], running[step][i]) << "step " << step << ", place " << i;
      }
    }
  }
}

/**
 * The decals of a step take the same number in every player's game, whatever that player sees, and in a loaded game,
 * which sends its client every decal again.
 */
TEST_F(
  BlockLane,
  NewDecalsTakeTheSameNumbersForEveryPlayerAndAfterALoad
)
{
  const auto storage = std::make_unique<scfa::tests::SimStorage>();
  auto* const sim = reinterpret_cast<moho::Sim*>(storage->bytes);
  moho::CArmyImpl player;
  moho::CArmyImpl civilian;
  civilian.mConstDat.mIsCivilian = 1u;
  sim->mArmiesList.push_back(&player);
  sim->mArmiesList.push_back(&civilian);

  const auto saveAndLoad = [](std::unique_ptr<moho::CDecalHandle>& decal) {
    const std::shared_ptr<std::FILE> file = TemporaryFile();
    ASSERT_NE(file, nullptr);
    const std::unique_ptr<scfa::WriteArchive> out(scfa::CreateBinaryWriteArchive(file));
    decal->MemberSerialize(out.get());
    out->Close();
    std::rewind(file.get());
    decal->mListNode.ListUnlink();
    decal = std::make_unique<moho::CDecalHandle>();
    const std::unique_ptr<scfa::ReadArchive> in(scfa::CreateBinaryReadArchive(file));
    decal->MemberDeserialize(in.get());
  };

  // `counts[i]` decals are made in tick 10 + i, and every other one before the tick moves on from the last. The walk
  // skips the odd ticks. The game is saved and loaded before the walk of `loaded`, after some of the decals are made.
  const auto play = [&](const std::vector<std::size_t>& counts, const std::int32_t focus, const std::size_t loaded) {
    SimBlockLane::SetFreeNumbers({1u, 2u, 3u, 4u, 5u});
    sim->mSyncFilter.focusArmy = focus;
    std::vector<std::unique_ptr<moho::CDecalHandle>> decals;
    moho::CDecalBuffer buffer(sim);
    std::vector<std::vector<SimBlockLane::Number>> lists;
    for (std::size_t i = 0; i < counts.size(); ++i) {
      for (std::size_t n = 0; n < counts[i]; ++n) {
        sim->mCurTick = static_cast<std::uint32_t>(n % 2u == 0u ? 9u + i : 10u + i);
        decals.push_back(std::make_unique<moho::CDecalHandle>());
        moho::CDecalHandle& decal = *decals.back();
        decal.mCreatedAtTick = sim->mCurTick;
        decal.mArmyVisibilityFlags = 1u;
        decal.mListNode.ListLinkBefore(&buffer.mHandleListHead);
        buffer.NoteNewDecal(decal);
      }
      if (i == loaded) {
        moho::gSimExactArchive.store(true);
        for (std::unique_ptr<moho::CDecalHandle>& decal : decals) {
          saveAndLoad(decal);
          decal->mListNode.ListLinkBefore(&buffer.mHandleListHead);
        }
        moho::gSimExactArchive.store(false);
        buffer.mActiveValid = false;
      }
      sim->mCurTick = static_cast<std::uint32_t>(10u + i);
      buffer.CleanupTick();
      buffer.CleanupTick(); // a paused beat: the tick stands still
      fa::vector<moho::SDecalInfo> shown;
      fa::vector<std::uint32_t> hidden;
      buffer.SwapVectors(&shown, &hidden);
      lists.push_back(SimBlockLane::FreeNumbers());
    }
    for (const std::unique_ptr<moho::CDecalHandle>& decal : decals) {
      decal->mListNode.ListUnlink();
    }
    return lists;
  };

  const std::vector<std::size_t> counts{8u, 0u, 5u, 2u, 1u, 3u, 3u, 0u, 4u, 0u, 7u};
  const auto running = play(counts, -1, counts.size());
  // 5 decals in tick 12, and 6 in the walk of tick 16, take one each; 8 and 7 give it back; 4 and 3 take none.
  const std::vector<std::size_t> left{5u, 5u, 4u, 4u, 4u, 4u, 3u, 3u, 3u, 3u, 3u};
  for (std::size_t i = 0; i < counts.size(); ++i) {
    EXPECT_EQ(running[i].size(), left[i]) << "tick " << 10u + i;
  }
  for (std::size_t loaded = 1u; loaded < counts.size(); ++loaded) {
    EXPECT_EQ(play(counts, -1, loaded), running) << "loaded in tick " << 10u + loaded;
  }
  EXPECT_EQ(play(counts, 0, counts.size()), running) << "the player's own view";
  EXPECT_EQ(play(counts, 1, counts.size()), running) << "a view that shows none of them";
#if SCFA_ARCH_64BIT // sim_SkipUnreadSync
  moho::SYNC_SetRecordsRead(false);
  EXPECT_EQ(play(counts, -1, counts.size()), running) << "a program that reads no packet";
  for (std::size_t loaded = 1u; loaded < counts.size(); ++loaded) {
    EXPECT_EQ(play(counts, -1, loaded), running) << "the same program, loaded in tick " << 10u + loaded;
  }
  moho::SYNC_SetRecordsRead(true);
#endif
  sim->mArmiesList = {};
}

/**
 * sim_DecalGates and sim_DecalSettledSkip leave out visits that change nothing: every decal has the flags, and is shown
 * and hidden in the steps, that a visit to each in every step gives.
 */
TEST_F(
  BlockLane,
  DecalsLeftOutOfTheWalkAreAsAFullWalkLeavesThem
)
{
  const auto storage = std::make_unique<scfa::tests::SimStorage>();
  auto* const sim = reinterpret_cast<moho::Sim*>(storage->bytes);
  moho::STIMap map(257u, 257u);
  LuaPlus::LuaState script{LuaPlus::LuaState::LIB_BASE}; // each decal has an object in it
  sim->mMapData = &map;
  sim->mLuaState = &script;
  std::array<moho::CArmyImpl, 5> armies;
  std::array<std::unique_ptr<moho::CAiReconDBImpl>, 5> recon;
  for (std::size_t i = 0; i < armies.size(); ++i) {
    armies[i].Simulation = sim;
    armies[i].mConstDat.mArmyIndex = static_cast<std::int32_t>(i);
    armies[i].mConstDat.mIsCivilian = i == 4u ? 1u : 0u;
    sim->mArmiesList.push_back(&armies[i]);
  }

  using Seen = std::vector<std::uint32_t>;
  std::vector<std::vector<SimBlockLane::Number>> numbers; // the free ones after each step of the last `play`
  const auto play = [&](const bool settled, const bool gates) {
    moho::sim_DecalSettledSkip = settled;
    moho::sim_DecalGates = gates;
    std::vector<SimBlockLane::Number> plenty(1000u); // once none is left, new ones differ from play to play
    std::iota(plenty.begin(), plenty.end(), 1u);
    SimBlockLane::SetFreeNumbers(std::move(plenty));
    numbers.clear();
    std::mt19937 random(7);
    for (std::size_t i = 0; i < armies.size(); ++i) {
      armies[i].mVarDat.mAllies = {};
      (void)armies[i].mVarDat.mAllies.Add(static_cast<unsigned int>(i));
      recon[i] = std::make_unique<moho::CAiReconDBImpl>(&armies[i], true);
      armies[i].AiReconDb = recon[i].get();
    }
    sim->mCurTick = 100u;
    sim->mSyncFilter.focusArmy = 0;
    std::vector<Seen> seen;
    std::vector<moho::CDecalHandle*> decals;
    moho::CDecalBuffer buffer(sim);
    for (int step = 0; step < 700; ++step) {
      ++sim->mCurTick;
      const auto made = random() % 8u; // more than 4 new decals in a walk take a number
      for (std::uint32_t n = 0; n < made; ++n) {
        moho::SDecalInfo info;
        info.mPos = {static_cast<float>(random() % 250u), 10.0f, static_cast<float>(random() % 250u)};
        info.mSize = {4.0f, 1.0f, 4.0f};
        info.mArmy = random() % 6u; // 5: no army
        info.mIsSplat = static_cast<std::uint8_t>(random() % 2u);
        info.mStartTick = random() % 3u == 0u ? sim->mCurTick + 5u + random() % 40u : 0u;
        decals.push_back(buffer.CreateHandle(info));
      }
      if (!decals.empty() && random() % 3u == 0u) {
        const std::size_t gone = random() % decals.size();
        if (decals[gone]->mInfo.mStartTick == 0u) { // the buffer ends the others itself
          buffer.DestroyHandle(decals[gone]);
          decals.erase(decals.begin() + static_cast<std::ptrdiff_t>(gone));
        }
      }
      if (random() % 4u == 0u) { // someone looks somewhere, for good
        const moho::math::Vector3f place{
          static_cast<float>(random() % 250u), 10.0f, static_cast<float>(random() % 250u)
        };
        recon[random() % 5u]->mVisionGrid->AddCircle(place, 6u);
      }
      if (random() % 40u == 0u) {
        (void)armies[random() % 5u].mVarDat.mAllies.Add(random() % 5u);
      }
      if (random() % 60u == 0u) {
        sim->mSyncFilter.focusArmy = static_cast<std::int32_t>(random() % 6u) - 1;
      }
      buffer.CleanupTick();
      numbers.push_back(SimBlockLane::FreeNumbers());
      fa::vector<moho::SDecalInfo> shown;
      fa::vector<std::uint32_t> hidden;
      buffer.SwapVectors(&shown, &hidden);
      Seen& now = seen.emplace_back();
      for (const moho::SDecalInfo& decal : shown) {
        now.push_back(decal.mObj);
      }
      now.push_back(~0u);
      now.insert(now.end(), hidden.begin(), hidden.end());
      now.push_back(~0u);
      decals.clear(); // the buffer deleted those whose time was over: take the ones it has
      for (auto* node = buffer.mHandleListHead.mNext; node != &buffer.mHandleListHead; node = node->mNext) {
        moho::CDecalHandle* const decal = moho::CDecalHandle::FromListNode(node);
        decals.push_back(decal);
        now.push_back(decal->mInfo.mObj);
        now.push_back(decal->mArmyVisibilityFlags);
        now.push_back(decal->mVisibleInFocus);
      }
    }
    return seen;
  };
  const std::vector<Seen> full = play(false, false);
  const auto fullNumbers = numbers;
  std::size_t shown = 0u;
  for (const Seen& now : full) {
    shown += now.front() != ~0u ? 1u : 0u;
  }
  EXPECT_GT(shown, 100u) << "steps that show a decal";
  EXPECT_TRUE(play(true, false) == full);
  EXPECT_TRUE(play(true, true) == full);
  EXPECT_TRUE(numbers == fullNumbers) << "the walk that leaves visits out";
#if SCFA_ARCH_64BIT // sim_SkipUnreadSync: the same decals live in the same steps, and nothing is shown or hidden
  moho::SYNC_SetRecordsRead(false);
  const std::vector<Seen> unread = play(true, true);
  EXPECT_NE(fullNumbers.front(), fullNumbers.back()) << "new decals take numbers in this game";
  EXPECT_TRUE(numbers == fullNumbers) << "the program that reads no packet";
  EXPECT_FALSE(numbers.back().empty());
  moho::SYNC_SetRecordsRead(true);
  ASSERT_EQ(unread.size(), full.size());
  for (std::size_t step = 0u; step < full.size(); ++step) {
    const Seen& now = unread[step];
    ASSERT_GE(now.size(), 2u);
    EXPECT_TRUE(now[0] == ~0u && now[1] == ~0u) << "step " << step;
    const Seen& read = full[step];
    const auto shownEnd = std::find(read.begin(), read.end(), ~0u);
    auto left = std::find(shownEnd + 1, read.end(), ~0u) + 1;
    ASSERT_EQ(read.end() - left, now.end() - (now.begin() + 2)) << "step " << step;
    for (std::size_t i = 2u; i < now.size(); i += 3u, left += 3) {
      EXPECT_EQ(now[i], *left) << "step " << step;
    }
  }
#endif
  moho::sim_DecalSettledSkip = true;
  moho::sim_DecalGates = true;
  for (moho::CArmyImpl& army : armies) {
    army.AiReconDb = nullptr;
    army.Simulation = nullptr;
  }
  sim->mArmiesList = {};
  sim->mLuaState = nullptr;
  sim->mMapData = nullptr;
}

#if SCFA_ARCH_64BIT
/**
 * sim_IdleEntitySets: a set that counts as empty is not among those Purge clears, and joins them before it is filled.
 */
TEST_F(
  BlockLane,
  AnIdleEntitySetJoinsThePurgedOnesBeforeItIsFilled
)
{
  const auto count = [](const auto& ring) {
    std::size_t sets = 0u;
    for (const auto* node = ring.mNext; node != &ring; node = node->mNext) {
      ++sets;
    }
    return sets;
  };
  moho::EntityDB entities;
  {
    moho::EntitySetTemplate<moho::Unit> filled, idle, plain;
    entities.RegisterEntitySet(filled);
    entities.RegisterIdleEntitySet(idle);
    EXPECT_EQ(count(entities.mRegisteredEntitySets), 1u);
    EXPECT_EQ(count(entities.mIdleEntitySets), 1u);
    entities.RegisterEntitySet(idle);
    EXPECT_EQ(count(entities.mRegisteredEntitySets), 2u);
    EXPECT_EQ(count(entities.mIdleEntitySets), 0u);
    moho::sim_IdleEntitySets = false;
    entities.RegisterIdleEntitySet(plain);
    moho::sim_IdleEntitySets = true;
    EXPECT_EQ(count(entities.mRegisteredEntitySets), 3u);
  }
  EXPECT_EQ(count(entities.mRegisteredEntitySets), 0u) << "a set leaves its ring when it dies";
}
#endif

/**
 * The tasks keep no reference to the formation: the unit's queue must end them before the order frees it.
 */
TEST_F(
  BlockLane,
  AnOrdersTasksEndBeforeItsFormationIsFreed
)
{
  using Queue = moho::CUnitCommandQueue;
  void (*const ways[])(Queue&) = {
    [](Queue& queue) {
    queue.RemoveFirstCommandFromQueue();
  },
    [](Queue& queue) {
    (void)queue.RemoveCommandFromQueue(0u);
  },
    [](Queue& queue) {
    queue.ClearCommandQueue();
  },
  };
  // An order's destructor needs a game: these stay, where a leak check still sees them.
  static std::vector<moho::CUnitCommand*> sOrders;

  const auto storage = std::make_unique<scfa::tests::SimStorage>();
  auto* const sim = reinterpret_cast<moho::Sim*>(storage->bytes);
  moho::CAiFormationDBImpl formations;
  sim->mFormationDB = &formations;
  moho::RUnitBlueprint blueprint{nullptr, moho::RResId{}};
  mEarlier->BluePrint = &blueprint;

  for (const auto way : ways) {
    moho::CTaskStage stage;
    Queue queue(mEarlier.get());
    moho::IAiCommandDispatchImpl dispatch;
    dispatch.mUnit = mEarlier.get();
    (void)moho::CTask::CreateTaskThread(&dispatch, &stage, false);
    queue.AddListener(&dispatch);

    scfa::SerConstructResult made;
    const std::unique_ptr<scfa::ReadArchive> none(
      scfa::CreateTextReadArchive(std::make_shared<std::istringstream>("0"))
    );
    moho::CUnitCommand::MemberConstruct(*none, 0, scfa::RRef{}, made);
    moho::CUnitCommand* const order = sOrders.emplace_back(static_cast<moho::CUnitCommand*>(made.mInfo.object));
    order->AddUnit(mEarlier.get(), queue.mCommandVec, -1);
    ASSERT_EQ(queue.mCommandVec.size(), 1u);

    auto* const formation = new moho::CAiFormationInstance();
    formation->mSim = sim;
    formation->AddReference();
    formation->mUnits.push_back(moho::WeakPtr<moho::IUnit>(mEarlier.get()));
    order->mFormationInstance = formation;
    const SimBlockLane::Number number = SimBlockLane::NumberOf(formation);
    ASSERT_NE(number, 0u);

    SimBlockLane::Number atItsEnd = 0u;
    new FormationTask(&dispatch, formation, atItsEnd);
    way(queue);

    EXPECT_EQ(atItsEnd, number) << "the task ended after its formation, or not at all";
    EXPECT_EQ(SimBlockLane::NumberOf(formation), 0u) << "its last unit left";
    EXPECT_EQ(order->mFormationInstance, nullptr);
    EXPECT_TRUE(queue.mCommandVec.empty());
  }
  mEarlier->BluePrint = nullptr;
}
/**
 * The unit ids of an order are no set of ids: their storage takes no number in the running game, nor in a loaded one.
 */
TEST_F(
  BlockLane,
  TheUnitsOfAnOrderHoldNoNumberAfterALoad
)
{
  SimBlockLane::SetFreeNumbers({1u, 2u, 3u});
  scfa::core::FastVectorN<moho::EntId, 2> units;
  units.resize(200u, 7);
  scfa::RType* const type = scfa::RTypeOf<scfa::fastvector<moho::EntId>>();
  const auto file = TemporaryFile();
  ASSERT_NE(file, nullptr);
  {
    const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
    archive->Write(type, &units, scfa::RRef{});
    archive->Close();
  }
  std::rewind(file.get());
  const std::size_t held = SimBlockLane::HeldNumbers().size();
  scfa::core::FastVectorN<moho::EntId, 2> loaded;
  {
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
    archive->Read(type, &loaded, scfa::RRef{});
  }
  ASSERT_EQ(loaded.size(), 200u);
  EXPECT_EQ(loaded[199], 7);
  EXPECT_EQ(SimBlockLane::HeldNumbers().size(), held);
  EXPECT_EQ(SimBlockLane::FreeNumbers(), (std::vector<SimBlockLane::Number>{1u, 2u, 3u}));
}
#endif

/**
 * A 32-bit player can load what a 64-bit one saved: both write the room and the number, and the words follow.
 */
TEST(
  IdSetArchive,
  HasTheSameBytesInEveryBuild
)
{
  const auto write = [](const std::shared_ptr<std::FILE>& to, const moho::BVIntSet& set, const bool exact) {
    moho::gSimExactArchive.store(exact);
    const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(to));
    set.MemberSerialize(archive.get());
    archive->Close();
    moho::gSimExactArchive.store(false);
    return std::ftell(to.get());
  };
  moho::BVIntSet set;
  set.mWords.Resize(200u, 0u);
  set.mWords.Resize(150u, 0u);
  set.mWords.start_[149] = 5u;

  const auto plain = TemporaryFile();
  const auto exact = TemporaryFile();
  ASSERT_TRUE(plain != nullptr && exact != nullptr);
  constexpr long kRoomAndNumber = 4 + 8;
  EXPECT_EQ(write(exact, set, true), write(plain, set, false) + kRoomAndNumber);
  std::uint32_t room = 0u;
  std::uint64_t number = 1u;
  constexpr long kRoomAt = 4; // behind the first word's index
  std::fseek(exact.get(), kRoomAt, SEEK_SET);
  ASSERT_EQ(std::fread(&room, sizeof(room), 1u, exact.get()), 1u);
  ASSERT_EQ(std::fread(&number, sizeof(number), 1u, exact.get()), 1u);
  EXPECT_EQ(room, set.mWords.Capacity());
  EXPECT_EQ(number, 0u) << "storage of another thread than the sim's has none";

  // As a 64-bit game writes it when the storage holds a number.
  number = 7u;
  std::fseek(exact.get(), kRoomAt + 4, SEEK_SET);
  ASSERT_EQ(std::fwrite(&number, sizeof(number), 1u, exact.get()), 1u);
  std::rewind(exact.get());
  moho::BVIntSet loaded;
  moho::gSimExactArchive.store(true);
  {
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(exact));
    loaded.MemberDeserialize(archive.get());
  }
  moho::gSimExactArchive.store(false);
  EXPECT_EQ(loaded.mWords.Capacity(), set.mWords.Capacity());
  ASSERT_EQ(loaded.mWords.size(), 150u);
  EXPECT_EQ(loaded.mWords.start_[149], 5u);
}

TEST(
  DecalArchive,
  KeepsWhetherADecalWasWalkedOver
)
{
  for (const bool exact : {false, true}) {
    for (const bool walked : {false, true}) {
      moho::CDecalHandle saved;
      saved.mWalked = walked;
      saved.mCreatedAtTick = 77u;
      const auto file = TemporaryFile();
      ASSERT_NE(file, nullptr);
      moho::gSimExactArchive.store(exact);
      {
        const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
        saved.MemberSerialize(archive.get());
        archive->Close();
      }
      std::rewind(file.get());
      moho::CDecalHandle loaded;
      {
        const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
        loaded.MemberDeserialize(archive.get());
      }
      moho::gSimExactArchive.store(false);
      EXPECT_EQ(loaded.mCreatedAtTick, 77u);
      EXPECT_EQ(loaded.mWalked, walked || !exact) << "an older save's decals count as walked over";
    }
  }
}
