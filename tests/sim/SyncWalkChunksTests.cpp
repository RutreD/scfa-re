// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sync walk in chunks (sim_SyncWalkChunks, src/moho/sim/SyncWalkChunks.cpp) and the array beside the dirty list it
// reads (sim_DirtyEntityOrder), on real units without a game: the packet has the one-by-one walk's records in its
// order.

#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

#include <algorithm>
#include <cstddef>
#include <memory>
#include <new>
#include <sstream>
#include <vector>

#include <gtest/gtest.h>

#include "moho/animation/CAniActor.h"
#include "moho/entity/EVisibilityModeTypeInfo.h"
#include "moho/entity/Prop.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/SyncWalkChunks.h"
#include "moho/sim/UnitUpdateFill.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/ReadArchive.h"

namespace
{
  /**
   * A unit in no game, constructed as a load does it.
   */
  std::unique_ptr<moho::Unit> LoneUnit()
  {
    const auto noSim = std::make_shared<std::istringstream>("0"); // the null pointer's marker
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(noSim));
    scfa::SerConstructResult result;
    moho::Unit::MemberConstruct(*archive, 0, scfa::RRef{}, result);
    return std::unique_ptr<moho::Unit>(static_cast<moho::Unit*>(result.mInfo.object));
  }

  /**
   * What a client reads of one record.
   */
  struct SSeen
  {
    moho::EntId id;
    float a; // health or fuel ratio
    float b; // position or shield ratio
    int flag;

    friend bool operator==(const SSeen&, const SSeen&) = default;
  };

  struct SLanes
  {
    std::vector<SSeen> unitShort;
    std::vector<SSeen> unitWhole;
    std::vector<SSeen> entityShort;
    std::vector<SSeen> entityWhole;

    explicit SLanes(
      const moho::SSyncData& packet
    )
    {
      for (const auto& r : packet.mUnitHotUpdates) {
        unitShort.push_back({r.mEntityId, r.mData.mFuelRatio, r.mData.mShieldRatio, r.mReconFlags});
      }
      for (const auto& r : packet.mUnitUpdates) {
        unitWhole.push_back({r.mEntityId, r.mVariableData.mFuelRatio, r.mVariableData.mShieldRatio, r.mReconFlags});
      }
      for (const auto& r : packet.mEntityHotUpdates) {
        entityShort.push_back({r.mEntityId, r.mData.mHealth, r.mData.mCurTransform.pos_.x, r.mData.mRequestRefreshUI});
      }
      for (const auto& r : packet.mEntityUpdates) {
        entityWhole.push_back(
          {r.mEntityId,
           r.mVariableData.mHealth,
           r.mVariableData.mCurTransform.pos_.x,
           r.mVariableData.mRequestRefreshUI}
        );
      }
    }
  };

  /**
   * What the walk without chunks does for one unit (Sim::Sync).
   */
  void WalkOne(
    moho::Unit& unit,
    moho::SSyncData& packet
  )
  {
    if (unit.mInterfaceCreated == 0u) {
      unit.Sync(&packet); // the reference for a unit the client doesn't have
      return;
    }
    moho::SSyncWalkResult result;
    unit.RefreshSyncBlock();
    unit.PrepareSyncWalk(result);
    if (result.mKind == moho::SSyncWalkResult::EKind::Serial) {
      unit.Entity::Sync(&packet);
      return;
    }
    ASSERT_EQ(result.mKind, moho::SSyncWalkResult::EKind::Records);
    if (result.mUnitHot && result.mEntityHot) {
      moho::QueueEntityHotUpdate(&packet, result.mEntityId, *result.mEntityData, result.mRequestRefreshUI);
      moho::QueueUnitHotUpdate(&packet, result.mEntityId, unit.VarDat());
    } else if (result.mUnitHot) {
      ASSERT_TRUE(moho::QueueSyncWalkEntityRecord(&packet, result));
      moho::QueueUnitHotUpdate(&packet, result.mEntityId, unit.VarDat());
      unit.mEntityColdSent = 1u;
    } else {
      ASSERT_TRUE(moho::QueueSyncWalkRecords(&packet, result));
      unit.mSyncColdSent = 1u;
      unit.mEntityColdSent = 1u;
    }
  }

  class SyncWalkChunks : public ::testing::Test
  {
  protected:
    static constexpr std::size_t kUnits = 700u;

    SyncWalkChunks()
    {
      new (&mSim->mCoordEntities) decltype(mSim->mCoordEntities)();
      new (&mSim->mDirtyOrder) decltype(mSim->mDirtyOrder)();
      mKeptHandles = moho::POSE_KeepClientHandles();
      moho::POSE_SetKeepClientHandles(false); // these units have no animation actor
      mSim->mSyncFilter.focusArmy = -1;       // an observer: every unit is visible
      moho::sim_Workers = 3;
      for (std::size_t i = 0; i < kUnits; ++i) {
        mUnits.push_back(LoneUnit());
        moho::Unit& unit = *mUnits.back();
        unit.SimulationRef = mSim;
        unit.id_ = static_cast<moho::EntId>(1000u + i);
        unit.mVarDat.mHealth = static_cast<float>(i) + 0.5f;
        unit.mVarDat.mCurTransform.pos_.x = static_cast<float>(i) * 3.0f;
        unit.VarDat().mFuelRatio = static_cast<float>(i) * 0.25f;
        unit.VarDat().mShieldRatio = -static_cast<float>(i);
      }
    }

    ~SyncWalkChunks() override
    {
      for (const std::unique_ptr<moho::Unit>& unit : mUnits) {
        unit->UnlinkDirty();
        unit->SimulationRef = nullptr;
      }
      mUnits.clear();
      using Order = decltype(mSim->mDirtyOrder);
      mSim->mDirtyOrder.~Order();
      moho::sim_Workers = 0;
      moho::POSE_SetKeepClientHandles(mKeptHandles);
    }

    /**
     * The same mix of units each time: short and whole records, units synced one by one, and units that publish
     * nothing; some moved to the list's end, some gone from it.
     */
    void Arrange()
    {
      for (std::size_t i = 0; i < kUnits; ++i) {
        moho::Unit& unit = *mUnits[i];
        unit.UnlinkDirty();
        unit.NeedSyncGameData = false;
        unit.mInterfaceCreated = 1u;
        unit.mOnDestroyDispatched = 0u;
        unit.mQueueRelinkBlocked = i % 11u == 3u ? 0u : 1u; // 0: synced one by one, then leaves the list
        unit.mSyncColdSent = i % 5u == 1u ? 0u : 1u;        // 0: whole unit and entity records
        unit.mEntityColdSent = i % 7u == 2u ? 0u : 1u;      // 0: short unit, whole entity record
        unit.mVarDat.mRequestRefreshUI = i % 3u == 0u ? 1u : 0u;
        if (i % 13u == 5u) {
          unit.mOnDestroyDispatched = 1u; // publishes nothing
          unit.mInterfaceCreated = 0u;
        }
      }
      for (std::size_t i = 0; i < kUnits; ++i) {
        mUnits[(i * 37u) % kUnits]->LinkDirty(*mSim);
      }
      for (std::size_t i = 0; i < kUnits; i += 9u) {
        mUnits[i]->LinkDirty(*mSim); // to the end
      }
      for (std::size_t i = 4u; i < kUnits; i += 17u) {
        mUnits[i]->UnlinkDirty();
      }
    }

    [[nodiscard]] std::vector<moho::Entity*> List() const
    {
      std::vector<moho::Entity*> entities;
      for (moho::Entity* const entity : mSim->mCoordEntities.owners()) {
        entities.push_back(entity);
      }
      return entities;
    }

    [[nodiscard]] std::vector<moho::Entity*> Array() const
    {
      std::vector<moho::Entity*> entities;
      for (moho::Entity* const entity : mSim->mDirtyOrder.Entries()) {
        if (entity != nullptr) {
          entities.push_back(entity);
        }
      }
      return entities;
    }

    struct SimStorage
    {
      alignas(moho::Sim) std::byte bytes[sizeof(moho::Sim)]{};
    };
    std::unique_ptr<SimStorage> mSimStorage = std::make_unique<SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    std::vector<std::unique_ptr<moho::Unit>> mUnits;
    bool mKeptHandles = false;
  };
} // namespace

TEST_F(
  SyncWalkChunks,
  TheArrayKeepsTheListsOrder
)
{
  Arrange();
  ASSERT_LT(List().size(), mSim->mDirtyOrder.Entries().size()) << "the array has gaps to skip";
  EXPECT_EQ(Array(), List());
  EXPECT_EQ(mSim->mDirtyOrder.Count(), List().size());

  const std::span<moho::Entity* const> entries = mSim->mDirtyOrder.Compact();
  ASSERT_EQ(entries.size(), List().size());
  for (std::size_t i = 0; i < entries.size(); ++i) {
    entries[i]->mDirtyPlace = static_cast<std::uint32_t>(i + 1u); // the coordinate pass does this
  }
  EXPECT_EQ(Array(), List());

  // A unit that dies leaves both.
  mUnits[20].reset();
  mUnits.erase(mUnits.begin() + 20);
  mUnits[30]->LinkDirty(*mSim);
  EXPECT_EQ(Array(), List());
  EXPECT_EQ(Array().back(), mUnits[30].get());
}

TEST_F(
  SyncWalkChunks,
  ThePacketIsTheOneByOneWalks
)
{
  moho::SetSyncUnitDeltaForPacket(true);
  moho::SetSyncEntityDeltaForPacket(true);

  Arrange();
  moho::SSyncData oneByOne;
  const std::vector<moho::Entity*> before = List();
  {
    moho::CUnitUpdateFills fills(&oneByOne);
    oneByOne.mUnitUpdates.reserve(before.size());
    oneByOne.mEntityUpdates.reserve(before.size());
    for (moho::Entity* const entity : before) {
      WalkOne(*entity->IsUnit(), oneByOne);
    }
    fills.Finish();
  }
  const std::vector<moho::Entity*> listAfter = List();

  Arrange();
  ASSERT_EQ(List(), before);
  moho::SSyncData chunks;
  {
    moho::CUnitUpdateFills fills(&chunks);
    ASSERT_TRUE(fills.Active());
    ASSERT_TRUE(moho::PrepareSyncChunks(*mSim));
    EXPECT_EQ(moho::PlaceSyncChunks(chunks, fills), static_cast<std::int32_t>(before.size()));
    fills.Finish();
  }

  const SLanes expected(oneByOne);
  const SLanes got(chunks);
  EXPECT_FALSE(expected.unitShort.empty());
  EXPECT_FALSE(expected.unitWhole.empty());
  EXPECT_GT(expected.entityWhole.size(), expected.unitWhole.size()) << "short unit records with whole entity records";
  EXPECT_TRUE(got.unitShort == expected.unitShort);
  EXPECT_TRUE(got.unitWhole == expected.unitWhole);
  EXPECT_TRUE(got.entityShort == expected.entityShort);
  EXPECT_TRUE(got.entityWhole == expected.entityWhole);
  EXPECT_EQ(List(), listAfter);
  EXPECT_EQ(Array(), listAfter);
  for (moho::Entity* const entity : listAfter) {
    EXPECT_EQ(entity->mVarDat.mRequestRefreshUI, 0u);
    if (entity->mOnDestroyDispatched == 0u) {
      EXPECT_EQ(entity->mEntityColdSent, 1u);
      EXPECT_EQ(entity->IsUnit()->mSyncColdSent, 1u);
    }
  }

  moho::SetSyncUnitDeltaForPacket(false);
  moho::SetSyncEntityDeltaForPacket(false);
}

/**
 * sim_SkipUnreadSync: nobody reads the records, and the dirty list ends as after the ordinary walk.
 */
TEST_F(
  SyncWalkChunks,
  WithoutRecordsTheSameEntitiesLeaveTheList
)
{
  std::vector<std::unique_ptr<moho::Prop>> props;
  for (int i = 0; i < 40; ++i) {
    props.push_back(std::make_unique<moho::Prop>(static_cast<moho::Sim*>(nullptr)));
    props.back()->SimulationRef = mSim;
    props.back()->id_ = static_cast<moho::EntId>(5000 + i);
  }
  const auto arrangeAll = [&] {
    Arrange();
    for (std::size_t i = 0; i < props.size(); ++i) {
      moho::Prop& prop = *props[i];
      prop.mInterfaceCreated = 0u;
      prop.mOnDestroyDispatched = i % 5u == 0u ? 1u : 0u;
      prop.mVarDat.mLastTransform = prop.mVarDat.mCurTransform;
      if (i % 3u == 0u) {
        prop.mVarDat.mCurTransform.pos_.y += 1.0f; // still falling
      } else if (i % 3u == 1u) {
        prop.mVarDat.mCurTransform.orient_.x += 1.0f; // still turning
      }
      prop.LinkDirty(*mSim);
    }
  };

  arrangeAll();
  const std::vector<moho::Entity*> before = List();
  moho::SSyncData packet;
  for (moho::Entity* const entity : before) {
    entity->Sync(&packet);
  }
  const std::vector<moho::Entity*> expected = List();
  ASSERT_LT(expected.size(), before.size()) << "some leave";
  ASSERT_NE(std::ranges::find(expected, props[0].get()), expected.end()) << "a moving prop stays";
  ASSERT_EQ(std::ranges::find(expected, props[2].get()), expected.end()) << "a prop at rest leaves";

  arrangeAll();
  ASSERT_EQ(List(), before);
  EXPECT_EQ(moho::SettleDirtyEntities(*mSim), static_cast<std::int32_t>(before.size()));
  EXPECT_EQ(List(), expected);
  EXPECT_EQ(Array(), expected);

  for (const std::unique_ptr<moho::Prop>& prop : props) {
    prop->UnlinkDirty();
    prop->SimulationRef = nullptr;
  }
}

TEST_F(
  SyncWalkChunks,
  AHiddenUnitTheClientDoesNotHaveIsDoneByTheWorkers
)
{
  struct SArmyStorage
  {
    alignas(moho::CArmyImpl) std::byte bytes[sizeof(moho::CArmyImpl)]{};
  };
  struct SQueueStorage
  {
    alignas(moho::CUnitCommandQueue) std::byte bytes[sizeof(moho::CUnitCommandQueue)]{};
  };
  const auto armyStorage = std::make_unique<SArmyStorage>();
  const auto queueStorage = std::make_unique<SQueueStorage>();
  moho::CArmyImpl* const army = reinterpret_cast<moho::CArmyImpl*>(armyStorage->bytes);
  moho::CUnitCommandQueue* const queue = reinterpret_cast<moho::CUnitCommandQueue*>(queueStorage->bytes);
  army->mConstDat.mArmyIndex = 1;
  queue->mNeedsRefresh = true;

  Arrange();
  for (const std::unique_ptr<moho::Unit>& unit : mUnits) {
    unit->ArmyRef = army;
    unit->mInterfaceCreated = 0u;
    unit->mOnDestroyDispatched = 0u;
    unit->mQueueRelinkBlocked = 1u;
    unit->mVarDat.mRequestRefreshUI = 1u;
  }
  moho::Unit& withQueue = *mUnits[0];
  withQueue.CommandQueue = queue;
  const std::vector<moho::Entity*> list = List();

  const auto walk = [this](moho::SSyncData& packet) {
    moho::CUnitUpdateFills fills(&packet);
    ASSERT_TRUE(moho::PrepareSyncChunks(*mSim));
    (void)moho::PlaceSyncChunks(packet, fills);
    fills.Finish();
  };

  mSim->mSyncFilter.focusArmy = 0; // another army looks on
  moho::SSyncWalkResult result;
  withQueue.PrepareSyncWalk(result);
  EXPECT_EQ(result.mKind, moho::SSyncWalkResult::EKind::Nothing);
  withQueue.mVarDat.mRequestRefreshUI = 1u;
  moho::SSyncData hidden;
  walk(hidden);
  EXPECT_TRUE(hidden.mNewUnits.empty());
  EXPECT_TRUE(hidden.mUnitUpdates.empty());
  EXPECT_TRUE(hidden.mUnitHotUpdates.empty());
  EXPECT_TRUE(hidden.mEntityUpdates.empty());
  EXPECT_TRUE(hidden.mEntityHotUpdates.empty());
  EXPECT_TRUE(hidden.mDeleteIds.empty());
  EXPECT_EQ(List(), list);
  for (const std::unique_ptr<moho::Unit>& unit : mUnits) {
    EXPECT_EQ(unit->mInterfaceCreated, 0u);
    if (!unit->ListIsSingleton()) {
      EXPECT_EQ(unit->mVarDat.mRequestRefreshUI, 0u);
    }
  }
  EXPECT_TRUE(queue->mNeedsRefresh) << "the queue's flag waits for the unit's first record";

  mSim->mSyncFilter.focusArmy = 1; // its own army
  moho::SSyncData seen;
  walk(seen);
  EXPECT_EQ(seen.mNewUnits.size(), list.size());
  ASSERT_EQ(seen.mUnitUpdates.size(), list.size());
  EXPECT_EQ(seen.mEntityUpdates.size(), list.size());
  EXPECT_FALSE(queue->mNeedsRefresh);
  for (std::size_t i = 0; i < list.size(); ++i) {
    EXPECT_EQ(seen.mUnitUpdates[i].mEntityId, list[i]->id_);
    EXPECT_EQ(seen.mUnitUpdates[i].mVariableData.mDidRefresh, list[i] == &withQueue);
  }

  for (const std::unique_ptr<moho::Unit>& unit : mUnits) {
    unit->CommandQueue = nullptr;
    unit->ArmyRef = nullptr;
  }
}

/**
 * sim_SyncWalkWide: units with entities attached and other entities (projectiles, shields, script entities) go through
 * the workers too, with the packet, the list and the marks that their own `Sync` leaves.
 */
TEST_F(
  SyncWalkChunks,
  AttachedAndOtherEntitiesGiveTheSamePacketFromTheWorkers
)
{
  struct SArmyStorage
  {
    alignas(moho::CArmyImpl) std::byte bytes[sizeof(moho::CArmyImpl)]{};
  };
  const auto armyStorage = std::make_unique<SArmyStorage>();
  moho::CArmyImpl* const army = reinterpret_cast<moho::CArmyImpl*>(armyStorage->bytes);

  constexpr std::size_t kOthers = 500u;
  std::vector<std::unique_ptr<moho::Entity>> others;
  for (std::size_t i = 0; i < kOthers; ++i) {
    others.push_back(std::make_unique<moho::Entity>(nullptr, moho::ENTITYTYPE_Entity));
    others.back()->SimulationRef = mSim;
    others.back()->id_ = static_cast<moho::EntId>(9000u + i);
    others.back()->mVarDat.mHealth = static_cast<float>(i) * 0.5f;
  }

  const auto attach = [&](moho::Entity& parent, const std::size_t children, const std::size_t oldIds) {
    parent.mAttachedEntities.clear();
    for (std::size_t c = 0; c < children; ++c) {
      parent.mAttachedEntities.push_back(c == 1u ? nullptr : others[(parent.id_ + c) % kOthers].get());
    }
    parent.mVarDat.mAuxValueVector.resize(oldIds, moho::SSTIEntityAttachInfo{77});
    parent.ClearTaskHint(moho::Entity::kHintChildren);
    if (children + oldIds != 0u) {
      parent.SetTaskHint(moho::Entity::kHintChildren);
    }
  };
  const auto arrangeAll = [&] {
    Arrange();
    for (std::size_t i = 0; i < kUnits; ++i) {
      attach(*mUnits[i], i % 4u == 0u ? i % 3u + 1u : 0u, i % 6u == 0u ? 2u : 0u);
    }
    for (std::size_t i = 0; i < kOthers; ++i) {
      moho::Entity& other = *others[i];
      other.UnlinkDirty();
      other.mInterfaceCreated = i % 9u == 4u ? 0u : 1u;     // 0: the client has none yet
      other.mOnDestroyDispatched = i % 14u == 6u ? 1u : 0u; // with and without an entity at the client
      other.mQueueRelinkBlocked = i % 4u == 0u ? 1u : 0u;   // 1: stays in the list, as projectiles do
      other.mEntityColdSent = i % 5u == 2u ? 0u : 1u;       // 0: a whole record
      other.mVarDat.mRequestRefreshUI = i % 3u == 1u ? 1u : 0u;
      other.ArmyRef = i % 7u == 3u ? army : nullptr;
      other.mVizToFocusPlayer = moho::VIZMODE_Never; // hidden, when it has an army
      attach(other, i % 10u == 0u ? 2u : 0u, i % 15u == 0u ? 1u : 0u);
      if (i % 2u == 0u) {
        other.LinkDirty(*mSim);
      }
    }
    for (std::size_t i = 0; i < kUnits; i += 2u) {
      mUnits[i]->LinkDirty(*mSim); // behind some of the others
    }
    for (std::size_t i = 1; i < kOthers; i += 2u) {
      others[i]->LinkDirty(*mSim);
    }
  };

  /**
   * Everything a walk leaves.
   */
  struct SLeft
  {
    std::vector<SSeen> records;
    std::vector<std::vector<std::int32_t>> ids;
    std::vector<moho::EntId> parents;
    std::vector<moho::EntId> deleted;
    std::vector<moho::EntId> created;
    std::vector<moho::Entity*> list;
    std::vector<int> marks;

    bool operator==(const SLeft&) const = default;
  };
  const auto walk = [&](const bool wide, const bool delta) {
    moho::sim_SyncWalkWide = wide;
    moho::SetSyncUnitDeltaForPacket(delta);
    moho::SetSyncEntityDeltaForPacket(delta);
    arrangeAll();
    const auto listed = static_cast<std::int32_t>(List().size());
    moho::SSyncData packet;
    {
      moho::CUnitUpdateFills fills(&packet);
      EXPECT_TRUE(moho::PrepareSyncChunks(*mSim));
      EXPECT_EQ(moho::PlaceSyncChunks(packet, fills), listed);
      fills.Finish();
    }
    const SLanes lanes(packet);
    SLeft left;
    for (const auto* const lane : {&lanes.unitShort, &lanes.unitWhole, &lanes.entityShort, &lanes.entityWhole}) {
      EXPECT_FALSE(lane->empty() && delta);
      left.records.insert(left.records.end(), lane->begin(), lane->end());
      left.records.push_back({}); // the lane's end
    }
    for (const auto& record : packet.mEntityUpdates) {
      std::vector<std::int32_t>& ids = left.ids.emplace_back();
      for (const moho::SSTIEntityAttachInfo& info : record.mVariableData.mAuxValueVector) {
        ids.push_back(info.mAttachedEntityId);
      }
      left.parents.push_back(record.mVariableData.mAttachmentParentRef);
    }
    left.deleted.assign(packet.mDeleteIds.begin(), packet.mDeleteIds.end());
    for (const auto& created : packet.mNewEntities) {
      left.created.push_back(created.mEntityId);
    }
    left.list = List();
    EXPECT_EQ(Array(), left.list);
    const auto note = [&left](const moho::Entity& entity) {
      left.marks.insert(
        left.marks.end(),
        {entity.mEntityColdSent,
         entity.mInterfaceCreated,
         entity.mVarDat.mRequestRefreshUI,
         entity.mVarDat.mVisibilityHidden,
         entity.mShootersHint & moho::Entity::kHintChildren}
      );
    };
    for (const auto& unit : mUnits) {
      note(*unit);
      left.marks.push_back(unit->mSyncColdSent);
    }
    for (const auto& other : others) {
      note(*other);
    }
    return left;
  };

  for (const bool delta : {true, false}) {
    SCOPED_TRACE(delta ? "short records" : "whole records only");
    const SLeft expected = walk(false, delta);
    const SLeft got = walk(true, delta);
    EXPECT_FALSE(expected.deleted.empty());
    EXPECT_FALSE(expected.created.empty());
    EXPECT_TRUE(got.records == expected.records);
    EXPECT_EQ(got.ids, expected.ids);
    EXPECT_EQ(got.parents, expected.parents);
    EXPECT_EQ(got.deleted, expected.deleted);
    EXPECT_EQ(got.created, expected.created);
    EXPECT_EQ(got.list, expected.list);
    EXPECT_EQ(got.marks, expected.marks);
  }

  moho::SetSyncUnitDeltaForPacket(false);
  moho::SetSyncEntityDeltaForPacket(false);
  for (const auto& unit : mUnits) {
    unit->mAttachedEntities.clear();
  }
  for (const auto& other : others) {
    other->mAttachedEntities.clear();
    other->UnlinkDirty();
    other->ArmyRef = nullptr;
    other->SimulationRef = nullptr;
  }
}

/**
 * Records are left out only when the program said that nobody reads them, and not while a check compares them.
 */
TEST(
  SyncRecords,
  AreWrittenUnlessNobodyReadsThem
)
{
  EXPECT_TRUE(moho::SYNC_WritesRecords()) << "the game and the server never say anything";
  moho::SYNC_SetRecordsRead(false);
  EXPECT_FALSE(moho::SYNC_WritesRecords());
  for (bool* const kept : {&moho::sim_SyncWalkCheck, &moho::sim_SyncUnitDeltaCheck}) {
    *kept = true;
    EXPECT_TRUE(moho::SYNC_WritesRecords());
    *kept = false;
  }
  moho::sim_SkipUnreadSync = false;
  EXPECT_TRUE(moho::SYNC_WritesRecords());
  moho::sim_SkipUnreadSync = true;
  moho::SYNC_SetRecordsRead(true);
}

#endif
