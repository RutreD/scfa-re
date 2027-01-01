// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Where a building may be placed over another unit (USERUNIT_CanBeBuiltAt, src/moho/unit/core/UserUnitCore.cpp): the
// check behind the build preview, the click, templates, dragged lines, dragged orders and the touch controls. And what
// becomes of the order given there: over a dying structure this client holds it until the place is free
// (UserUnit::HoldOrder, SendHeldOrders). A session with a flat map and units of its own, with no window, no simulation
// and no game files.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/command/CommandIssueHelper.h"
#include "moho/command/CommandManager.h"
#include "moho/command/SSTICommandConstantData.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/containers/BVSet.h"
#include "moho/misc/Stats.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/CNetClient.h"
#include "moho/net/EClientMsg.h"
#include "moho/net/INetConnection.h"
#include "moho/net/NetConVars.h"
#include "moho/net/PeerFeatures.h"
#include "moho/resource/CSimResources.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SSTIArmyConstantData.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/UserArmy.h"
#include "moho/sim/WldSessionInfo.h"
#include "moho/sim/WldSessionState.h"
#include "moho/terrain/CWldTerrainRes.h"
#include "moho/ui/BuildSnap.h"
#include "moho/ui/CUIManager.h"
#include "moho/unit/core/UserUnit.h"

namespace
{
  using namespace moho;
  using Vec3 = moho::math::Vector3f;
  using Entities = BVSet<EntId, EntIdUniverse>;

  /**
   * An order the simulation got.
   */
  struct SSent
  {
    std::vector<std::uint32_t> mUnits;
    SSTICommandIssueData mOrder;
    bool mClearsQueue;
  };

  /**
   * The driver of a game whose clients are `mClients`. It writes down the orders and the ones taken back.
   */
  class CClientsDriver final : public ISTIDriver
  {
  public:
    std::unique_ptr<CClientManagerImpl> mClients;
    std::vector<SSent> mSent;
    std::vector<CmdId> mTakenBack;

    CmdId IssueCommand(
      const Entities& units,
      const SSTICommandIssueData& order,
      const bool clearsQueue
    ) override
    {
      std::vector<std::uint32_t> ids;
      units.ForEachValue([&ids](const std::uint32_t id) {
        ids.push_back(id);
      });
      mSent.push_back({std::move(ids), order, clearsQueue});
      return 1;
    }

    CmdId DecreaseCommandCount(
      const CmdId order,
      int
    ) override
    {
      mTakenBack.push_back(order);
      return 1;
    }

    CClientManagerImpl* GetClientManager() override
    {
      return mClients.get();
    }

    // clang-format off
    void DisconnectClients() override {}
    void ShutDown() override {}
    void NoOp() override {}
    void Dispatch() override {}
    void IncrementOutstandingRequests() override {}
    void DecrementOutstandingRequestsAndSignal() override {}
    bool HasSyncData() override { return false; }
    void GetSyncData(SSyncData*& data) override { data = nullptr; }
    HANDLE GetSyncDataAvailableEvent() override { return {}; }
    double GetSimSpeed() override { return 1.0; }
    void SetArmyIndex(int) override {}
    void SetGeomCams(const fa::vector<GeomCamera3>&) override {}
    void SetSyncFilterMaskA(const SSyncFilterMaskBlock&) override {}
    void SetSyncFilterMaskB(const SSyncFilterMaskBlock&) override {}
    void SetSyncFilterOptionFlag(bool) override {}
    void RequestPause(std::int32_t*) override {}
    void Resume(std::int32_t*) override {}
    CmdId SingleStep() override { return 0; }
    CmdId CreateUnit(std::uint32_t, const RResId&, const SCoordsVec2&, float) override { return 0; }
    CmdId CreateProp(const char*, const Vec3&) override { return 0; }
    CmdId DestroyEntity(EntId) override { return 0; }
    CmdId WarpEntity(EntId, const VTransform&) override { return 0; }
    CmdId ProcessInfoPair(EntId, scfa::StrArg, scfa::StrArg) override { return 0; }
    CmdId IssueFactoryCommand(const Entities&, const SSTICommandIssueData&, bool) override { return 0; }
    CmdId IncreaseCommandCount(CmdId, int) override { return 0; }
    CmdId SetCommandTarget(CmdId, const SSTITarget&) override { return 0; }
    CmdId SetCommandType(CmdId, EUnitCommandType) override { return 0; }
    CmdId SetCommandCells(CmdId, const scfa::core::FastVector<SOCellPos>&, const Vec3&) override { return 0; }
    CmdId RemoveCommandFromUnitQueue(CmdId, EntId) override { return 0; }
    CmdId ExecuteLuaInSim(const char*, const LuaPlus::LuaObject&) override { return 0; }
    CmdId LuaSimCallback(const char*, const LuaPlus::LuaObject&, const Entities&) override { return 0; }
    CmdId ExecuteDebugCommand(const char*, const Vec3&, std::uint32_t, const Entities&) override { return 0; }
    Sim* ProcessEvents() override { return nullptr; }
    void ReleaseInterlockRef() override {}
    void RequestSaveGame(ISaveRequest*) override {}
    void DrawNetworkStats(CD3DPrimBatcher*, float, float, float, float) override {}
    // clang-format on
  };

  /**
   * The link to another player, who hears nothing: the tests put what that one says into `CPeerFeatures` themselves.
   */
  class CDeafLink final : public INetConnection
  {
  public:
    // clang-format off
    u_long GetAddr() override { return 0; }
    u_short GetPort() override { return 0; }
    float GetPing() override { return 0.0f; }
    float GetTime() override { return 0.0f; }
    void Write(NetDataSpan*) override {}
    void Close() override {}
    fa::string ToString() override { return "deaf"; }
    void ScheduleDestroy() override {}
    // clang-format on
  };

  CClientsDriver* sDriver = nullptr;

  constexpr std::int32_t kMapSize = 128;
  /**
   * Where the building goes, and the one that stands there.
   */
  constexpr SCoordsVec2 kPlace{64.0f, 64.0f};

  class BuildPlacement : public ::testing::Test
  {
  protected:
    /**
     * Outlives the clients of `mDriver`, which unlink from it.
     */
    CDeafLink mLink;
    CClientsDriver mDriver;
    SessionSimDriverHook mGameDriver{sSessionSimDriver};
    std::unique_ptr<CWldSession> mSession;
    std::unique_ptr<RUnitBlueprint> mStructure;
    std::unique_ptr<RUnitBlueprint> mTank;
    std::uint32_t mNextId{1};

    void SetUp() override
    {
      sDriver = &mDriver;
      sSessionSimDriver = [] -> ISTIDriver* {
        return sDriver;
      };
      PlayAlone();

      fa::auto_ptr<LuaPlus::LuaState> state(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE));
      fa::auto_ptr<RRuleGameRules> rules;
      fa::auto_ptr<CWldMap> map(new CWldMap{});
      map->mTerrainRes = new CWldTerrainRes{};
      map->mTerrainRes->mMap = new STIMap(kMapSize, kMapSize);
      SWldSessionInfo info{};
      mSession = std::make_unique<CWldSession>(state, rules, map, info);
      mSession->mSimResources = std::make_shared<CSimResources>();

      mStructure = NewBlueprint("structure", RULEUMT_None);
      mTank = NewBlueprint("tank", RULEUMT_Land);
    }

    void TearDown() override
    {
      ui_QueueOverDying = false;
      ui_QueueOverReclaim = false;
      ui_TransportPreOrders = false;
      net_PeerFeatures = 0;
      mSession.reset();
      sSessionSimDriver = mGameDriver;
      sDriver = nullptr;
    }

    [[nodiscard]] static std::unique_ptr<RUnitBlueprint> NewBlueprint(
      const char* const name,
      const ERuleBPUnitMovementType motion
    )
    {
      RResId id{};
      id.name = name;
      auto blueprint = std::make_unique<RUnitBlueprint>(nullptr, id);
      blueprint->mFootprint.mSizeX = 4;
      blueprint->mFootprint.mSizeZ = 4;
      blueprint->mFootprint.mOccupancyCaps = static_cast<EOccupancyCaps>(LAYER_Land);
      blueprint->Physics.SkirtSizeX = 4.0f;
      blueprint->Physics.SkirtSizeZ = 4.0f;
      blueprint->Physics.MotionType = motion;
      blueprint->Physics.BuildOnLayerCapsMask = LAYER_Land;
      return blueprint;
    }

    void PlayAlone()
    {
      mDriver.mClients.reset(CLIENT_CreateClientManager(1, nullptr, 0, true));
      mDriver.mClients->CreateLocalClient("local", 0, 1, 0);
    }

    /**
     * With a player who announces nothing, as one on FAF's own exe.
     */
    void PlayWithARetailPlayer()
    {
      mDriver.mClients.reset(CLIENT_CreateClientManager(2, nullptr, 0, true));
      mDriver.mClients->CreateLocalClient("local", 0, 1, 0);
      mDriver.mClients->CreateNullClient("retail", 1, 2, 1);
    }

    /**
     * With a player who announces `feature` alone; this client announces all it has.
     */
    void PlayWithAPlayerWhoHas(
      const EPeerFeature feature
    )
    {
      mDriver.mClients.reset(CLIENT_CreateClientManager(2, nullptr, 0, true));
      CClientManagerImpl& clients = *mDriver.mClients;
      clients.CreateLocalClient("local", 0, 1, 0);
      auto* const other = static_cast<CNetClient*>(clients.CreateNetClient("other", 1, 2, 1, &mLink));
      net_PeerFeatures = 1;
      clients.mPeerFeatures->Announce(clients);

      CMessage message(EClientMsg::CLIMSG_PeerFeatures);
      CMessageStream stream(message);
      WritePeerAnnouncement(stream, PeerFeatureBit(feature));
      clients.mPeerFeatures->Receive(clients, *other, message);
    }

    /**
     * A server game's client manager has no lockstep clients.
     */
    void PlayOnAServer()
    {
      mDriver.mClients.reset(CLIENT_CreateClientManager(0, nullptr, 0, false));
    }

    /**
     * A unit in sight, alive and finished; the session owns it.
     */
    UserUnit& Put(
      const RUnitBlueprint& blueprint,
      const SCoordsVec2 at
    )
    {
      SCreateUnitParams params{};
      params.mEntityId = mNextId++;
      params.mBlueprint = &blueprint;
      auto* const unit = new UserUnit(mSession.get(), params);
      const Vec3 pos{at.x, 0.0f, at.z};
      unit->mVariableData.mCurTransform.pos_ = pos;
      unit->mSpatialDbEntry.UpdateBounds({{pos.x - 2.0f, -1.0f, pos.z - 2.0f}, {pos.x + 2.0f, 4.0f, pos.z + 2.0f}});
      unit->mIntelStateFlags = 0x08u;
      mSession->AddEntity(unit);
      return *unit;
    }

    static void Kill(
      UserUnit& unit
    )
    {
      unit.mVariableData.mIsDead = 1u;
    }

    static void Unfinish(
      UserUnit& unit
    )
    {
      unit.mVariableData.mIsBeingBuilt = 1u;
    }

    [[nodiscard]] bool CanBuildAt(
      const SCoordsVec2 place = kPlace
    )
    {
      SOccupationResult occupation{};
      return USERUNIT_CanBeBuiltAt(*mSession, mStructure.get(), place, false, &occupation, nullptr);
    }
  };
} // namespace

// The original's check: every structure in sight whose skirt overlaps, a dead one too.
TEST_F(
  BuildPlacement,
  ADyingStructureBlocksItsPlaceWithTheSwitchOff
)
{
  EXPECT_TRUE(CanBuildAt());
  UserUnit& structure = Put(*mStructure, kPlace);
  EXPECT_FALSE(CanBuildAt());
  Kill(structure);
  EXPECT_FALSE(CanBuildAt());
  // Its neighbour's switch is another matter.
  ui_QueueOverReclaim = true;
  EXPECT_FALSE(CanBuildAt());
}

TEST_F(
  BuildPlacement,
  ADyingStructureLeavesItsPlaceWithTheSwitchOnAndALivingOneDoesNot
)
{
  ui_QueueOverDying = true;
  UserUnit& structure = Put(*mStructure, kPlace);
  EXPECT_FALSE(CanBuildAt());
  Kill(structure);
  EXPECT_TRUE(CanBuildAt());
  // One corner of it is enough for the check, dead or alive.
  EXPECT_TRUE(CanBuildAt({kPlace.x + 3.0f, kPlace.z + 3.0f}));

  // Beside the dying one stands another: only where that one isn't.
  Put(*mStructure, {kPlace.x + 4.0f, kPlace.z});
  EXPECT_TRUE(CanBuildAt());
  EXPECT_FALSE(CanBuildAt({kPlace.x + 1.0f, kPlace.z}));
}

/**
 * Only in a lockstep game whose every player announces it, so nobody on FAF's own exe is at a disadvantage.
 */
TEST_F(
  BuildPlacement,
  ADyingStructureLeavesItsPlaceOnlyWhereEveryPlayerHasTheFeature
)
{
  ui_QueueOverDying = true;
  Kill(Put(*mStructure, kPlace));
  EXPECT_TRUE(CanBuildAt());
  PlayWithARetailPlayer();
  EXPECT_FALSE(CanBuildAt());
  PlayOnAServer();
  EXPECT_FALSE(CanBuildAt());
  mDriver.mClients.reset();
  EXPECT_FALSE(CanBuildAt());
  PlayAlone();
  EXPECT_TRUE(CanBuildAt());

  // A build that has Queue Over Reclaim but not this yet announces only that one.
  PlayWithAPlayerWhoHas(EPeerFeature::QueueOverReclaim);
  EXPECT_FALSE(CanBuildAt());
  PlayWithAPlayerWhoHas(EPeerFeature::QueueOverDying);
  EXPECT_TRUE(CanBuildAt());
}

TEST_F(
  BuildPlacement,
  AnUnfinishedUnitBlocksUntilItDies
)
{
  ui_QueueOverDying = true;
  UserUnit& structure = Put(*mStructure, kPlace);
  Unfinish(structure);
  EXPECT_FALSE(CanBuildAt());
  Kill(structure);
  EXPECT_TRUE(CanBuildAt());

  // A finished mobile unit never blocks (it steps aside); one still being built does.
  UserUnit& tank = Put(*mTank, kPlace);
  EXPECT_TRUE(CanBuildAt());
  Unfinish(tank);
  EXPECT_FALSE(CanBuildAt());
  Kill(tank);
  EXPECT_TRUE(CanBuildAt());
}

/**
 * As in the original, dead or alive: nothing beside the place, and nothing the player doesn't see now (a structure
 * remembered under the fog of war), blocks it.
 */
TEST_F(
  BuildPlacement,
  AStructureBesideThePlaceOrOutOfSightNeverBlocks
)
{
  UserUnit& beside = Put(*mStructure, {kPlace.x + 4.0f, kPlace.z});
  UserUnit& remembered = Put(*mStructure, kPlace);
  remembered.mIntelStateFlags = 0x10u;
  for (const bool on : {false, true}) {
    ui_QueueOverDying = on;
    EXPECT_TRUE(CanBuildAt());
  }
  Kill(beside);
  Kill(remembered);
  for (const bool on : {false, true}) {
    ui_QueueOverDying = on;
    EXPECT_TRUE(CanBuildAt());
  }
}

/**
 * The place of a dying structure is free for one order: a building already queued there blocks the next.
 */
TEST_F(
  BuildPlacement,
  ABuildingAlreadyQueuedOverADyingStructureBlocksTheNext
)
{
  ui_QueueOverDying = true;
  Kill(Put(*mStructure, kPlace));
  EXPECT_TRUE(CanBuildAt());

  SSTICommandConstantData order{};
  order.cmd = 1;
  order.blueprint = mStructure.get();
  UserCommandIssueHelper* const queued = FindOrCreateCommandIssueHelper(*mSession->mCommandManager, order, 0, 0);
  ASSERT_NE(queued, nullptr);
  queued->mVariableData.mCmdType = EUnitCommandType::UNITCOMMAND_BuildMobile;
  queued->mVariableData.mTarget1.mType = EAiTargetType::AITARGET_Ground;
  queued->mVariableData.mTarget1.mPos = {kPlace.x, 0.0f, kPlace.z};
  EXPECT_FALSE(CanBuildAt());
  EXPECT_FALSE(CanBuildAt({kPlace.x + 3.0f, kPlace.z}));
  EXPECT_TRUE(CanBuildAt({kPlace.x + 4.0f, kPlace.z}));
}

namespace
{
  /**
   * Snap Blocked Buildings (`ui_SnapBlockedBuildings`): the structure stands at `kPlace`, 4 by 4 cells, and a second
   * one is placed near it.
   */
  class SnapBlockedBuildings : public BuildPlacement
  {
  protected:
    void SetUp() override
    {
      BuildPlacement::SetUp();
      ui_SnapBlockedBuildings = true;
      // Neither gives the other anything.
      LuaPlus::LuaObject blueprints;
      blueprints.AssignNewTable(mSession->mState, 0, 0);
      mSession->mState->GetGlobals().SetObject("__blueprints", blueprints);
      for (RUnitBlueprint* const blueprint : {mStructure.get(), mTank.get()}) {
        blueprint->mBlueprintOrdinal = blueprint == mStructure.get() ? 1 : 2;
        LuaPlus::LuaObject fields;
        fields.AssignNewTable(mSession->mState, 0, 0);
        blueprints.SetObject(blueprint->mBlueprintOrdinal, fields);
      }
    }

    void TearDown() override
    {
      ui_SnapBlockedBuildings = false;
      BuildPlacement::TearDown();
    }

    /**
     * Where the structure goes with the cursor there: `{0, 0}` where the cursor stays the one who says.
     */
    [[nodiscard]] SCoordsVec2 Goes(
      const float x,
      const float z
    )
    {
      const std::optional<Vec3> place = build_snap::PlaceFor(*mSession, *mStructure, {x, 0.0f, z}, false);
      return place ? SCoordsVec2{place->x, place->z} : SCoordsVec2{0.0f, 0.0f};
    }

    /**
     * Gives what it is beside cheaper upkeep, and has some itself.
     */
    void MakeGenerator(
      const RUnitBlueprint& blueprint
    )
    {
      for (const RUnitBlueprint* const each : {mStructure.get(), mTank.get()}) {
        LuaPlus::LuaObject economy;
        economy.AssignNewTable(mSession->mState, 0, 0);
        economy.SetNumber("MaintenanceConsumptionPerSecondEnergy", 1.0f);
        LuaPlus::LuaObject fields = each->GetLuaBlueprint(mSession->mState);
        fields.SetObject("Economy", economy);
      }
      LuaPlus::LuaObject fields = blueprint.GetLuaBlueprint(mSession->mState);
      fields.SetString("Adjacency", "T1PowerGeneratorAdjacencyBuffs");
    }

    [[nodiscard]] std::vector<build_snap::Neighbour> Near(
      const RUnitBlueprint& building
    )
    {
      std::vector<build_snap::Neighbour> neighbours;
      USERUNIT_CollectBuildNeighbours(*mSession, building, {50.0f, 50.0f, 78.0f, 78.0f}, neighbours);
      return neighbours;
    }

    /**
     * An order for the structure that the simulation has.
     */
    void Queue(
      const SCoordsVec2 at
    )
    {
      SSTICommandConstantData order{};
      order.cmd = 1;
      order.blueprint = mStructure.get();
      UserCommandIssueHelper* const queued = FindOrCreateCommandIssueHelper(*mSession->mCommandManager, order, 0, 0);
      ASSERT_NE(queued, nullptr);
      queued->mVariableData.mCmdType = EUnitCommandType::UNITCOMMAND_BuildMobile;
      queued->mVariableData.mTarget1.mType = EAiTargetType::AITARGET_Ground;
      queued->mVariableData.mTarget1.mPos = {at.x, 0.0f, at.z};
    }
  };

  constexpr SCoordsVec2 kUnchanged{0.0f, 0.0f};

  void ExpectAt(
    const SCoordsVec2 place,
    const SCoordsVec2 expected
  )
  {
    EXPECT_EQ(place.x, expected.x);
    EXPECT_EQ(place.z, expected.z);
  }
} // namespace

TEST_F(
  SnapBlockedBuildings,
  ABlockedPlaceGivesWayToTheOneBesideItOnTheCursorsSide
)
{
  Put(*mStructure, kPlace);
  ExpectAt(Goes(kPlace.x + 1.3f, kPlace.z), {kPlace.x + 4.0f, kPlace.z});
  ExpectAt(Goes(kPlace.x - 1.3f, kPlace.z + 0.2f), {kPlace.x - 4.0f, kPlace.z});
  ExpectAt(Goes(kPlace.x + 0.2f, kPlace.z + 3.0f), {kPlace.x, kPlace.z + 4.0f});
}

TEST_F(
  SnapBlockedBuildings,
  AFreePlaceStaysUnderTheCursorAndSoDoesAnyWithTheSwitchOff
)
{
  Put(*mStructure, kPlace);
  ExpectAt(Goes(kPlace.x + 5.0f, kPlace.z), kUnchanged);
  ExpectAt(Goes(kPlace.x + 4.0f, kPlace.z + 1.0f), kUnchanged);
  ui_SnapBlockedBuildings = false;
  ExpectAt(Goes(kPlace.x + 1.3f, kPlace.z), kUnchanged);
}

/**
 * The first of these is what a row of clicks on one structure does: each queued building takes its place.
 */
TEST_F(
  SnapBlockedBuildings,
  AQueuedBuildingIsInTheWayAndANeighbourLikeAStandingOne
)
{
  Put(*mStructure, kPlace);
  Queue({kPlace.x + 4.0f, kPlace.z});
  const SCoordsVec2 next = Goes(kPlace.x + 1.3f, kPlace.z + 0.4f);
  ExpectAt(next, {kPlace.x, kPlace.z + 4.0f});
  ExpectAt(Goes(kPlace.x + 5.6f, kPlace.z), {kPlace.x + 8.0f, kPlace.z});
}

TEST_F(
  SnapBlockedBuildings,
  WhatThePlayerDoesNotSeeIsNotGivenAway
)
{
  Put(*mStructure, kPlace).mIntelStateFlags = 0u;
  ExpectAt(Goes(kPlace.x + 1.3f, kPlace.z), kUnchanged);
}

/**
 * The edge of the map, 2 cells wide, takes no building: with only that in the way the building stays where it is, and
 * a neighbour's place there is not offered.
 */
TEST_F(
  SnapBlockedBuildings,
  TheMapsEdgeIsNoNeighbour
)
{
  ExpectAt(Goes(1.0f, 64.0f), kUnchanged);
  Put(*mStructure, {5.0f, 64.0f});
  const SCoordsVec2 place = Goes(3.0f, 64.0f);
  EXPECT_NE(place.x, 1.0f);
  EXPECT_NE(place.x, 0.0f);
}

/**
 * Nearer places beside the one in the way, which gives nothing, and one beside the generator further off.
 */
TEST_F(
  SnapBlockedBuildings,
  ANeighbourThatGainsComesFirst
)
{
  MakeGenerator(*mTank);
  Put(*mStructure, kPlace);
  ExpectAt(Goes(kPlace.x + 1.3f, kPlace.z), {kPlace.x + 4.0f, kPlace.z});
  mTank->Physics.MotionType = RULEUMT_None;
  Put(*mTank, {kPlace.x + 4.0f, kPlace.z + 8.0f});
  ExpectAt(Goes(kPlace.x + 1.3f, kPlace.z + 1.0f), {kPlace.x + 4.0f, kPlace.z + 4.0f});
}

TEST_F(
  SnapBlockedBuildings,
  OnlyStructuresOfThePlayerGain
)
{
  MakeGenerator(*mStructure);
  UserUnit& standing = Put(*mStructure, kPlace);
  EXPECT_TRUE(Near(*mStructure).at(0).gains);

  EXPECT_FALSE(Near(*mTank).at(0).gains) << "an experimental, which moves";
  Kill(standing);
  EXPECT_FALSE(Near(*mStructure).at(0).gains) << "a wreck to be";
  standing.mVariableData.mIsDead = 0u;
  int other = 0;
  standing.mArmy = reinterpret_cast<UserArmy*>(&other); // only compared
  EXPECT_FALSE(Near(*mStructure).at(0).gains) << "an ally's";
  standing.mArmy = nullptr;
}

/**
 * A building that is begun is a unit and still an order: it counts once.
 */
TEST_F(
  SnapBlockedBuildings,
  ABuildingThatIsBegunCountsOnce
)
{
  Unfinish(Put(*mStructure, kPlace));
  Queue(kPlace);
  EXPECT_EQ(Near(*mStructure).size(), 1u);
}

/**
 * With Queue Over Dying Structures a dead one is in nobody's way: the building leaves the living one only.
 */
TEST_F(
  SnapBlockedBuildings,
  WhatAnotherSwitchLetsABuildingOverIsNoNeighbour
)
{
  Kill(Put(*mStructure, kPlace));
  Put(*mStructure, {kPlace.x + 6.0f, kPlace.z});
  ui_QueueOverDying = true;
  ExpectAt(Goes(kPlace.x + 2.6f, kPlace.z), {kPlace.x + 2.0f, kPlace.z});
  ui_QueueOverDying = false;
  EXPECT_NE(Goes(kPlace.x + 2.6f, kPlace.z).x, kPlace.x + 2.0f);
}

namespace
{
  using Order = EUnitCommandType;
  using Ids = std::vector<std::uint32_t>;

  constexpr std::int32_t kNoDrag = -1;
  /**
   * Where an engineer can build on `kPlace`: 5 of build distance, 1 of its own size and 4 of the building's.
   */
  constexpr float kReach = 10.0f;
  constexpr SCoordsVec2 kNear{kPlace.x + 8.0f, kPlace.z};
  constexpr SCoordsVec2 kFar{kPlace.x + 40.0f, kPlace.z};
  /**
   * A place beside the first, and free ground.
   */
  constexpr SCoordsVec2 kPlace2{64.0f, 80.0f};
  constexpr SCoordsVec2 kFree{64.0f, 40.0f};

  /**
   * A game with the switch on, engineers of the player's and dying structures.
   */
  class HeldOrders : public BuildPlacement
  {
  protected:
    std::unique_ptr<RUnitBlueprint> mEngineer;
    CUIManager mUi;
    CUIManager* mGameUi{g_UIManager};

    void SetUp() override
    {
      BuildPlacement::SetUp();
      mEngineer = NewBlueprint("engineer", RULEUMT_Land);
      mEngineer->mFootprint.mSizeX = 1;
      mEngineer->mFootprint.mSizeZ = 1;
      mEngineer->Economy.MaxBuildDistance = 5.0f;
      for (int army = 0; army < 2; ++army) {
        mSession->userArmies.push_back(new UserArmy(mSession.get(), SSTIArmyConstantData{}));
      }
      mSession->FocusArmy = 0;
      ui_QueueOverDying = true;
    }

    void TearDown() override
    {
      g_UIManager = mGameUi;
      BuildPlacement::TearDown();
    }

    [[nodiscard]] UserUnit& PutEngineer(
      const SCoordsVec2 at
    )
    {
      UserUnit& unit = Put(*mEngineer, at);
      unit.mArmy = mSession->userArmies[0];
      return unit;
    }

    [[nodiscard]] UserUnit& PutBody(
      const SCoordsVec2 at
    )
    {
      UserUnit& unit = Put(*mStructure, at);
      Kill(unit);
      return unit;
    }

    /**
     * The simulation deletes a unit.
     */
    void Remove(
      UserUnit& unit
    )
    {
      mSession->RemoveEntity(&unit);
      delete &unit;
    }

    static void Give(
      const std::initializer_list<UserUnit*> units,
      const SSTICommandIssueData& order,
      const bool shift
    )
    {
      scfa::fastvector<UserUnit*> selection{};
      for (UserUnit* const unit : units) {
        selection.push_back(unit);
      }
      (void)ISSUE_Command(selection, order, !shift);
    }

    [[nodiscard]] static SSTICommandIssueData At(
      const Order type,
      const SCoordsVec2 place
    )
    {
      SSTICommandIssueData order(type);
      order.mTarget.mType = EAiTargetType::AITARGET_Ground;
      order.mTarget.mEnt = 0xF0000000u;
      order.mTarget.mPos = {place.x, 0.0f, place.z};
      return order;
    }

    [[nodiscard]] SSTICommandIssueData BuildAt(
      const SCoordsVec2 place
    ) const
    {
      SSTICommandIssueData order = At(Order::UNITCOMMAND_BuildMobile, place);
      order.mBlueprint = mStructure.get();
      return order;
    }

    [[nodiscard]] static SSTICommandIssueData On(
      const Order type,
      const UserUnit& target
    )
    {
      SSTICommandIssueData order(type);
      order.mTarget.mType = EAiTargetType::AITARGET_Entity;
      order.mTarget.mEntityId = static_cast<std::uint32_t>(target.mParams.mEntityId);
      return order;
    }

    void Beats(
      const int count = 1,
      const CmdId dragged = kNoDrag
    )
    {
      for (int beat = 0; beat < count; ++beat) {
        ++mSession->mGameTick;
        UserUnit::SendHeldOrders(*mSession, dragged);
      }
    }

    /**
     * The simulation is through with the unit's orders.
     */
    static void Finish(
      UserUnit& unit
    )
    {
      while (UserCommandIssueHelper* const order = GetUserUnitManagerLastQueuedHelper(unit.GetCommandQueue())) {
        delete order;
      }
    }

    [[nodiscard]] static Ids IdsOf(
      const std::initializer_list<const UserUnit*> units
    )
    {
      Ids ids;
      for (const UserUnit* const unit : units) {
        ids.push_back(unit->mParams.mEntityId);
      }
      return ids;
    }

    [[nodiscard]] std::vector<Order> SentTypes() const
    {
      std::vector<Order> types;
      for (const SSent& sent : mDriver.mSent) {
        types.push_back(sent.mOrder.mCommandType);
      }
      return types;
    }

    void ExpectBuild(
      const SSent& sent,
      const SCoordsVec2 place,
      const std::initializer_list<const UserUnit*> units
    ) const
    {
      EXPECT_EQ(sent.mOrder.mCommandType, Order::UNITCOMMAND_BuildMobile);
      EXPECT_EQ(sent.mOrder.mBlueprint, mStructure.get());
      EXPECT_FLOAT_EQ(sent.mOrder.mTarget.mPos.x, place.x);
      EXPECT_FLOAT_EQ(sent.mOrder.mTarget.mPos.z, place.z);
      EXPECT_EQ(sent.mUnits, IdsOf(units));
    }
  };
} // namespace

TEST_F(
  HeldOrders,
  ABuildingOverADyingStructureIsSentOnceWhenTheBodyIsGone
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, BuildAt(kPlace), false);
  Beats(50);
  EXPECT_TRUE(mDriver.mSent.empty());
  EXPECT_TRUE(engineer.HoldsOrders());

  Remove(body);
  Beats(50);
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  ExpectBuild(mDriver.mSent[0], kPlace, {&engineer});
  EXPECT_FALSE(engineer.HoldsOrders());
}

/**
 * Without the feature an order goes out as ever, and nothing else with it.
 */
TEST_F(
  HeldOrders,
  NothingWaitsWithoutTheFeature
)
{
  UserUnit& engineer = PutEngineer(kFar);
  (void)PutBody(kPlace);
  const auto goesOutAtOnce = [&] {
    mDriver.mSent.clear();
    Give({&engineer}, BuildAt(kPlace), false);
    Beats();
    ASSERT_EQ(mDriver.mSent.size(), 1u);
    ExpectBuild(mDriver.mSent[0], kPlace, {&engineer});
    EXPECT_TRUE(mDriver.mSent[0].mClearsQueue);
    EXPECT_FALSE(engineer.HoldsOrders());
  };
  ui_QueueOverDying = false;
  goesOutAtOnce();
  ui_QueueOverDying = true;
  PlayWithARetailPlayer();
  goesOutAtOnce();
  PlayAlone();
  // Someone who watches a replay orders nothing; the client must not begin to of its own.
  mSession->IsReplay = true;
  goesOutAtOnce();
}

TEST_F(
  HeldOrders,
  AnEngineerFarAwayWalksToTheEdgeOfItsBuildRangeMeanwhile
)
{
  UserUnit& engineer = PutEngineer(kFar);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, At(Order::UNITCOMMAND_Move, kFree), false);
  Give({&engineer}, BuildAt(kPlace), false);
  ASSERT_EQ(mDriver.mSent.size(), 2u);
  const SSent walk = mDriver.mSent[1];
  EXPECT_EQ(walk.mOrder.mCommandType, Order::UNITCOMMAND_Move);
  EXPECT_TRUE(walk.mClearsQueue) << "the click replaced the queue";
  EXPECT_FLOAT_EQ(walk.mOrder.mTarget.mPos.x, kPlace.x + kReach - 1.0f);
  EXPECT_FLOAT_EQ(walk.mOrder.mTarget.mPos.z, kPlace.z);

  // It arrives, or can't get there: it is not sent again.
  Beats(5);
  Finish(engineer);
  Beats(5);
  EXPECT_EQ(mDriver.mSent.size(), 2u);
  Remove(body);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 3u);
  ExpectBuild(mDriver.mSent[2], kPlace, {&engineer});
  EXPECT_TRUE(mDriver.mTakenBack.empty());
}

TEST_F(
  HeldOrders,
  AGroupWalksToTheSideOfItsNearestEngineer
)
{
  UserUnit& first = PutEngineer(kFar);
  UserUnit& nearest = PutEngineer({kPlace.x - 20.0f, kPlace.z});
  UserUnit& last = PutEngineer({kPlace.x, kPlace.z + 30.0f});
  (void)PutBody(kPlace);
  Give({&first, &nearest, &last}, BuildAt(kPlace), false);
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  EXPECT_EQ(mDriver.mSent[0].mUnits, IdsOf({&first, &nearest, &last}));
  EXPECT_FLOAT_EQ(mDriver.mSent[0].mOrder.mTarget.mPos.x, kPlace.x - kReach + 1.0f);
  EXPECT_FLOAT_EQ(mDriver.mSent[0].mOrder.mTarget.mPos.z, kPlace.z);
}

TEST_F(
  HeldOrders,
  TheWalkEndsWhenThePlaceIsFree
)
{
  UserUnit& engineer = PutEngineer(kFar);
  UserUnit& other = PutEngineer({kFar.x, kFar.z + 2.0f});
  UserUnit& body = PutBody(kPlace);
  Give({&engineer, &other}, BuildAt(kPlace), false);
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  EXPECT_EQ(mDriver.mSent[0].mUnits, IdsOf({&engineer, &other}));
  Remove(body);
  Beats();
  EXPECT_EQ(mDriver.mTakenBack, std::vector<CmdId>{mDriver.mSent[0].mOrder.nextCommandId});
  ASSERT_EQ(mDriver.mSent.size(), 2u);
  ExpectBuild(mDriver.mSent[1], kPlace, {&engineer, &other});
}

TEST_F(
  HeldOrders,
  AnEngineerInRangeStopsWhatItWasDoing
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, At(Order::UNITCOMMAND_Move, kFree), false);
  Give({&engineer}, BuildAt(kPlace), false);
  Remove(body);
  Beats();
  ASSERT_EQ(
    SentTypes(), (std::vector{Order::UNITCOMMAND_Move, Order::UNITCOMMAND_Stop, Order::UNITCOMMAND_BuildMobile})
  );
  EXPECT_TRUE(mDriver.mSent[1].mClearsQueue);
  EXPECT_FALSE(mDriver.mSent[2].mClearsQueue);
}

TEST_F(
  HeldOrders,
  WithShiftTheQueueStaysInFrontOfIt
)
{
  UserUnit& engineer = PutEngineer(kFar);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, At(Order::UNITCOMMAND_Move, kFree), false);
  Give({&engineer}, BuildAt(kPlace), true);
  Beats(5);
  EXPECT_EQ(mDriver.mSent.size(), 1u);
  // Through with its queue, it has time to walk there.
  Finish(engineer);
  Beats(5);
  ASSERT_EQ(mDriver.mSent.size(), 2u);
  EXPECT_EQ(mDriver.mSent[1].mOrder.mCommandType, Order::UNITCOMMAND_Move);
  EXPECT_FLOAT_EQ(mDriver.mSent[1].mOrder.mTarget.mPos.x, kPlace.x + kReach - 1.0f);
  Remove(body);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 3u);
  ExpectBuild(mDriver.mSent[2], kPlace, {&engineer});
  EXPECT_FALSE(mDriver.mSent[2].mClearsQueue);
}

/**
 * A template or a dragged line is a run of orders, the first without Shift perhaps, the others behind it.
 */
TEST_F(
  HeldOrders,
  WhatComesAfterItWaitsBehindItAndNothingIsLost
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  UserUnit& body2 = PutBody(kPlace2);
  Give({&engineer}, BuildAt(kPlace), false);
  Give({&engineer}, BuildAt(kFree), true);
  Give({&engineer}, BuildAt(kPlace2), true);
  Give({&engineer}, At(Order::UNITCOMMAND_Move, kFree), true);
  EXPECT_EQ(engineer.GetTransportPreOrders().size(), 4u);
  Remove(body2);
  Beats(5);
  EXPECT_TRUE(mDriver.mSent.empty()) << "the first one's place is still taken";
  UserUnit& body3 = PutBody(kPlace2);
  Remove(body);
  Beats(5);
  ASSERT_EQ(mDriver.mSent.size(), 2u);
  ExpectBuild(mDriver.mSent[0], kPlace, {&engineer});
  ExpectBuild(mDriver.mSent[1], kFree, {&engineer});
  Remove(body3);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 4u);
  ExpectBuild(mDriver.mSent[2], kPlace2, {&engineer});
  EXPECT_EQ(mDriver.mSent[3].mOrder.mCommandType, Order::UNITCOMMAND_Move);
}

TEST_F(
  HeldOrders,
  StopOrAnOrderWithoutShiftDropsIt
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, BuildAt(kPlace), false);
  Give({&engineer}, SSTICommandIssueData(Order::UNITCOMMAND_Stop), true); // Shift changes nothing about a Stop
  EXPECT_FALSE(engineer.HoldsOrders());
  Give({&engineer}, BuildAt(kPlace), false);
  Give({&engineer}, At(Order::UNITCOMMAND_Move, kFree), true);
  Give({&engineer}, At(Order::UNITCOMMAND_Patrol, kFree), false);
  EXPECT_FALSE(engineer.HoldsOrders());
  Remove(body);
  Beats(5);
  EXPECT_EQ(SentTypes(), (std::vector{Order::UNITCOMMAND_Stop, Order::UNITCOMMAND_Stop, Order::UNITCOMMAND_Patrol}));
}

TEST_F(
  HeldOrders,
  AGroupGetsOneOrderTogether
)
{
  UserUnit& first = PutEngineer(kNear);
  UserUnit& second = PutEngineer({kNear.x, kNear.z + 2.0f});
  UserUnit& third = PutEngineer({kNear.x, kNear.z - 2.0f});
  UserUnit& body = PutBody(kPlace);
  // One of them has another held order before the common one, near enough as well.
  constexpr SCoordsVec2 besideIt{kNear.x + 8.0f, kNear.z};
  UserUnit& body2 = PutBody(besideIt);
  Give({&first}, BuildAt(besideIt), true);
  Give({&first, &second, &third}, BuildAt(kPlace), true);
  Remove(body);
  Beats(5);
  EXPECT_TRUE(mDriver.mSent.empty());
  Remove(body2);
  Beats(2);
  ASSERT_EQ(mDriver.mSent.size(), 2u);
  ExpectBuild(mDriver.mSent[0], besideIt, {&first});
  ExpectBuild(mDriver.mSent[1], kPlace, {&first, &second, &third});
}

/**
 * One of them had another place to wait for first. The common order has waited since it was given all the same.
 */
TEST_F(
  HeldOrders,
  AGroupWaitsNoLongerThanItsFirstEngineer
)
{
  UserUnit& late = PutEngineer(kNear);
  UserUnit& first = PutEngineer(kNear);
  (void)PutBody(kPlace);
  (void)PutBody(kPlace2);
  Give({&late}, BuildAt(kPlace2), true);
  Give({&late, &first}, BuildAt(kPlace), true);
  Beats(299);
  EXPECT_EQ(SentTypes(), std::vector{Order::UNITCOMMAND_Move}) << "to the farther place alone";
  Beats(2);
  ASSERT_EQ(mDriver.mSent.size(), 3u);
  ExpectBuild(mDriver.mSent[1], kPlace2, {&late});
  ExpectBuild(mDriver.mSent[2], kPlace, {&late, &first});
}

TEST_F(
  HeldOrders,
  UnitsThatHoldNothingGetAnOrderWithShiftAtOnce
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& tank = PutEngineer(kFar);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, BuildAt(kPlace), false);
  Give({&engineer, &tank}, At(Order::UNITCOMMAND_Move, kFree), true);
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  EXPECT_EQ(mDriver.mSent[0].mUnits, IdsOf({&tank}));
  // Deleting what waits can't be mistaken for deleting what the tank does.
  const auto held = engineer.GetTransportPreOrders();
  ASSERT_EQ(held.size(), 2u);
  EXPECT_NE(held[1].nextCommandId, mDriver.mSent[0].mOrder.nextCommandId);
  EXPECT_GT(held[1].nextCommandId, 0);
  Remove(body);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 3u);
  ExpectBuild(mDriver.mSent[1], kPlace, {&engineer});
  EXPECT_EQ(mDriver.mSent[2].mUnits, IdsOf({&engineer}));
}

TEST_F(
  HeldOrders,
  NothingIsSentForAUnitThePlayerCanNoLongerOrder
)
{
  UserUnit& dead = PutEngineer(kNear);
  UserUnit& gone = PutEngineer(kNear);
  UserUnit& loaded = PutEngineer(kNear);
  UserUnit& givenAway = PutEngineer(kNear);
  UserUnit& stays = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  Give({&dead, &gone, &loaded, &givenAway, &stays}, BuildAt(kPlace), false);
  Kill(dead);
  Remove(gone);
  loaded.mVariableData.mAttachmentParentRef = 500u;
  givenAway.mArmy = mSession->userArmies[1];
  Beats();
  EXPECT_FALSE(dead.HoldsOrders());
  EXPECT_FALSE(loaded.HoldsOrders());
  EXPECT_FALSE(givenAway.HoldsOrders());
  Remove(body);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  ExpectBuild(mDriver.mSent[0], kPlace, {&stays});

  // The player looks at the game as another army, or as nobody.
  UserUnit& body2 = PutBody(kPlace);
  Give({&stays}, BuildAt(kPlace), true);
  EXPECT_TRUE(stays.HoldsOrders());
  mSession->FocusArmy = -1;
  Remove(body2);
  Beats();
  EXPECT_FALSE(stays.HoldsOrders());
  EXPECT_EQ(mDriver.mSent.size(), 1u);
}

/**
 * The simulation would drop what it is told; that is as it was.
 */
TEST_F(
  HeldOrders,
  AUnitThatTakesNoOrdersAtTheClickHoldsNone
)
{
  UserUnit& loaded = PutEngineer(kNear);
  loaded.mVariableData.mAttachmentParentRef = 500u;
  UserUnit& foreign = PutEngineer(kNear);
  foreign.mArmy = mSession->userArmies[1];
  (void)PutBody(kPlace);
  Give({&loaded, &foreign}, BuildAt(kPlace), false);
  EXPECT_FALSE(loaded.HoldsOrders());
  EXPECT_FALSE(foreign.HoldsOrders());
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  ExpectBuild(mDriver.mSent[0], kPlace, {&loaded, &foreign});
}

/**
 * The interface's button for idle engineers.
 */
TEST_F(
  HeldOrders,
  AnEngineerIsNotIdleWhileItHoldsAnOrder
)
{
  UserUnit& engineer = PutEngineer(kNear);
  engineer.mIsEngineer = true;
  (void)PutBody(kPlace);
  std::int32_t tick = 0;
  const auto idleEngineers = [&] {
    engineer.Tick(++tick);
    return mSession->userArmies[0]->GetIdleEngineers().Size();
  };
  EXPECT_EQ(idleEngineers(), 1u);
  Give({&engineer}, BuildAt(kPlace), false);
  EXPECT_EQ(idleEngineers(), 0u);
  EXPECT_TRUE(engineer.DropLastHeldOrder());
  EXPECT_EQ(idleEngineers(), 1u);
}

/**
 * It is held for one reason alone, and not for ever. When that ends the order goes out, and the simulation decides.
 */
TEST_F(
  HeldOrders,
  ItGoesOutWhenThereIsNothingLeftToWaitFor
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  const auto waitsUntil = [&](const auto& change) {
    mDriver.mSent.clear();
    Give({&engineer}, BuildAt(kPlace), true);
    Beats(5);
    EXPECT_TRUE(mDriver.mSent.empty());
    change();
    Beats();
    ASSERT_EQ(mDriver.mSent.size(), 1u);
    ExpectBuild(mDriver.mSent[0], kPlace, {&engineer});
    EXPECT_FALSE(engineer.HoldsOrders());
  };
  {
    SCOPED_TRACE("the body leaves the sight");
    waitsUntil([&] {
      body.mIntelStateFlags = 0x10u;
    });
    body.mIntelStateFlags = 0x08u;
  }
  {
    SCOPED_TRACE("the simulation let go of the body, the screen has not yet");
    waitsUntil([&] {
      body.mMarkedForDeletion = 1u;
    });
    body.mMarkedForDeletion = 0u;
  }
  {
    SCOPED_TRACE("the body never goes");
    waitsUntil([&] {
      Beats(294);
      EXPECT_TRUE(mDriver.mSent.empty());
    });
  }
}

/**
 * What the player saw accepted is not lost when the switch goes off meanwhile, or the feature does.
 */
TEST_F(
  HeldOrders,
  ItStillWaitsWhenTheFeatureEndsMeanwhile
)
{
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& other = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  UserUnit& body2 = PutBody(kPlace2);
  Give({&engineer}, BuildAt(kPlace), false);
  ui_QueueOverDying = false;
  Beats(5);
  EXPECT_TRUE(mDriver.mSent.empty());
  ui_QueueOverDying = true;
  PlayWithARetailPlayer();
  Beats(5);
  EXPECT_TRUE(mDriver.mSent.empty());

  // New orders are as they were without it, but for those behind the held one.
  Give({&other}, BuildAt(kPlace2), false);
  Give({&engineer}, BuildAt(kPlace2), true);
  EXPECT_FALSE(other.HoldsOrders());
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  EXPECT_EQ(mDriver.mSent[0].mUnits, IdsOf({&other}));
  // Its building shows as one that can be built, but the place is taken for any other, a carried engineer's too.
  const auto canStay = [&](const std::int32_t id) {
    SOccupationResult occupation{};
    return USERUNIT_CanBeBuiltAt(*mSession, mStructure.get(), kPlace, false, &occupation, nullptr, id, id);
  };
  ui_QueueOverDying = false;
  const std::int32_t id = engineer.GetTransportPreOrders().at(0).nextCommandId;
  EXPECT_TRUE(canStay(id));
  EXPECT_FALSE(canStay(id + 100));

  Remove(body);
  Remove(body2);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 3u);
  ExpectBuild(mDriver.mSent[1], kPlace, {&engineer});
  ExpectBuild(mDriver.mSent[2], kPlace2, {&engineer});
}

TEST_F(
  HeldOrders,
  ADeletedOneIsNotSentAndTheWalkEnds
)
{
  UserUnit& engineer = PutEngineer(kFar);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, BuildAt(kPlace), false);
  Give({&engineer}, BuildAt(kFree), true);
  const auto held = engineer.GetTransportPreOrders();
  ASSERT_EQ(held.size(), 2u);
  EXPECT_TRUE(UserUnit::RemoveTransportPreOrderById(held[1].nextCommandId));
  EXPECT_TRUE(UserUnit::RemoveTransportPreOrderById(held[0].nextCommandId));
  EXPECT_FALSE(engineer.HoldsOrders());
  Beats();
  EXPECT_EQ(mDriver.mTakenBack, std::vector<CmdId>{mDriver.mSent[0].mOrder.nextCommandId});
  Remove(body);
  Beats(5);
  EXPECT_EQ(mDriver.mSent.size(), 1u) << "the walk alone";
  EXPECT_FALSE(UserUnit::HasAnyTransportPreOrders());
}

TEST_F(
  HeldOrders,
  ADraggedOneGoesWhereItIsDropped
)
{
  UserUnit& engineer = PutEngineer(kFar);
  (void)PutBody(kPlace);
  (void)PutBody(kPlace2);
  Give({&engineer}, BuildAt(kPlace), false);
  const std::int32_t id = engineer.GetTransportPreOrders().at(0).nextCommandId;
  // Over free ground on the way, with the button still down.
  EXPECT_TRUE(UserUnit::UpdateTransportPreOrderPositionById(id, {kFree.x, 0.0f, kFree.z}));
  Beats(5, id);
  EXPECT_EQ(mDriver.mSent.size(), 1u);
  // Dropped on another dying structure: it waits there, and the engineer turns.
  EXPECT_TRUE(UserUnit::UpdateTransportPreOrderPositionById(id, {kPlace2.x, 0.0f, kPlace2.z}));
  Beats(5);
  EXPECT_EQ(mDriver.mTakenBack.size(), 1u);
  EXPECT_TRUE(engineer.HoldsOrders());
  // And on free ground after all.
  EXPECT_TRUE(UserUnit::UpdateTransportPreOrderPositionById(id, {kFree.x, 0.0f, kFree.z}));
  Beats();
  EXPECT_FALSE(engineer.HoldsOrders());
  ExpectBuild(mDriver.mSent.back(), kFree, {&engineer});
}

/**
 * The simulation has it already and would drop it there, so it can't be dragged onto a dying structure.
 */
TEST_F(
  HeldOrders,
  AnOrderTheSimulationHasIsNotDraggedOntoADyingStructure
)
{
  UserUnit& engineer = PutEngineer(kFar);
  (void)PutBody(kPlace);
  Give({&engineer}, BuildAt(kFree), false);
  const UserCommandIssueHelper* const order = GetUserUnitManagerLastQueuedHelper(engineer.GetCommandQueue());
  ASSERT_NE(order, nullptr);
  SOccupationResult occupation{};
  EXPECT_FALSE(USERUNIT_CanBeBuiltAt(*mSession, mStructure.get(), kPlace, false, &occupation, order));
  EXPECT_TRUE(USERUNIT_CanBeBuiltAt(*mSession, mStructure.get(), kPlace2, false, &occupation, order));
  EXPECT_TRUE(CanBuildAt());
}

TEST_F(
  HeldOrders,
  ItsPlaceIsTakenForTheNextBuilding
)
{
  UserUnit& engineer = PutEngineer(kNear);
  (void)PutBody(kPlace);
  EXPECT_TRUE(CanBuildAt());
  Give({&engineer}, BuildAt(kPlace), false);
  EXPECT_FALSE(CanBuildAt());
  EXPECT_TRUE(CanBuildAt({kPlace.x + 4.0f, kPlace.z}));
}

/**
 * Queue Over Reclaim (`ui_QueueOverReclaim`) for what waits behind a held order.
 */
TEST_F(
  HeldOrders,
  AReclaimThatWaitsFreesThePlaceOfItsStructure
)
{
  ui_QueueOverReclaim = true;
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  UserUnit& structure = Put(*mStructure, kPlace2);
  UserUnit& another = Put(*mStructure, kFree);
  Give({&engineer}, BuildAt(kPlace), false);
  Give({&engineer}, On(Order::UNITCOMMAND_Repair, another), true);
  EXPECT_FALSE(CanBuildAt(kPlace2));
  Give({&engineer}, On(Order::UNITCOMMAND_Reclaim, structure), true);
  EXPECT_TRUE(CanBuildAt(kPlace2));
  EXPECT_FALSE(CanBuildAt(kFree));
  Give({&engineer}, BuildAt(kPlace2), true);
  Remove(body);
  Beats();
  EXPECT_EQ(
    SentTypes(),
    (std::vector{
      Order::UNITCOMMAND_BuildMobile,
      Order::UNITCOMMAND_Repair,
      Order::UNITCOMMAND_Reclaim,
      Order::UNITCOMMAND_BuildMobile
    })
  );
}

/**
 * A drag that aims an attack anew takes the last order back each time.
 */
TEST_F(
  HeldOrders,
  TakingBackTheLastOrderTakesTheHeldOne
)
{
  UserUnit& engineer = PutEngineer(kNear);
  (void)PutBody(kPlace);
  Give({&engineer}, At(Order::UNITCOMMAND_Move, kFree), false);
  Give({&engineer}, BuildAt(kPlace), true);
  Give({&engineer}, At(Order::UNITCOMMAND_Attack, kFree), true);
  scfa::fastvector<UserUnit*> units{};
  units.push_back(&engineer);
  ISSUE_RemoveLastCommand(units);
  ASSERT_EQ(engineer.GetTransportPreOrders().size(), 1u);
  EXPECT_EQ(engineer.GetTransportPreOrders()[0].mCommandType, Order::UNITCOMMAND_BuildMobile);
  EXPECT_NE(GetUserUnitManagerLastQueuedHelper(engineer.GetCommandQueue()), nullptr);
}

/**
 * Kept with the transport pre-orders, but another matter than their switch, and never sent as cargo's.
 */
TEST_F(
  HeldOrders,
  ItStaysHeldWhateverTheTransportPreOrdersDo
)
{
  UserUnit& engineer = PutEngineer(kNear);
  (void)PutBody(kPlace);
  for (const bool on : {false, true}) {
    ui_TransportPreOrders = on;
    Give({&engineer}, BuildAt(kPlace), false);
    const std::int32_t id = engineer.GetTransportPreOrders().at(0).nextCommandId;
    engineer.Tick(1);
    engineer.DispatchDisembarkedPreOrders();
    Beats();
    ASSERT_TRUE(engineer.HoldsOrders());
    EXPECT_EQ(engineer.GetTransportPreOrders()[0].nextCommandId, id) << "sent and held anew";
    EXPECT_TRUE(engineer.HasTransportPreOrders());
    EXPECT_TRUE(UserUnit::HasAnyTransportPreOrders());
    EXPECT_TRUE(mDriver.mSent.empty());
  }

  // Cargo's orders go when their switch does; the held one stays.
  UserUnit& cargo = PutEngineer(kFar);
  cargo.QueueTransportPreOrder(At(Order::UNITCOMMAND_Move, kFree), false);
  EXPECT_EQ(UserUnit::GetAllTransportPreOrders().size(), 2u);
  ui_TransportPreOrders = false;
  engineer.Tick(2);
  EXPECT_EQ(UserUnit::GetAllTransportPreOrders().size(), 1u);
  EXPECT_TRUE(engineer.HoldsOrders());
}

/**
 * What it was told on board goes out when it is set down, and finds the body still there.
 */
TEST_F(
  HeldOrders,
  AnEngineerThatATransportSetsDownWaitsToo
)
{
  ui_TransportPreOrders = true;
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  engineer.QueueTransportPreOrder(BuildAt(kPlace), false);
  engineer.QueueTransportPreOrder(At(Order::UNITCOMMAND_Move, kFree), false);
  EXPECT_FALSE(engineer.HoldsOrders());
  engineer.DispatchDisembarkedPreOrders();
  Beats(5);
  EXPECT_TRUE(engineer.HoldsOrders());
  EXPECT_TRUE(mDriver.mSent.empty());
  Remove(body);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 2u);
  ExpectBuild(mDriver.mSent[0], kPlace, {&engineer});
  EXPECT_EQ(mDriver.mSent[1].mOrder.mCommandType, Order::UNITCOMMAND_Move);
}

/**
 * It is on the ground, but its orders from on board still wait for the others of its squad.
 */
TEST_F(
  HeldOrders,
  WithoutShiftItReplacesWhatTheTransportsCargoWasTold
)
{
  ui_TransportPreOrders = true;
  UserUnit& engineer = PutEngineer(kNear);
  UserUnit& body = PutBody(kPlace);
  engineer.QueueTransportPreOrder(At(Order::UNITCOMMAND_Move, kFree), false);
  Give({&engineer}, BuildAt(kPlace), false);
  EXPECT_EQ(engineer.GetTransportPreOrders().size(), 1u);
  Remove(body);
  Beats();
  ASSERT_EQ(mDriver.mSent.size(), 1u);
  ExpectBuild(mDriver.mSent[0], kPlace, {&engineer});
}

/**
 * The next game, or a loaded one, hands out the same unit ids again.
 */
TEST_F(
  HeldOrders,
  NothingIsHeldPastTheSession
)
{
  (void)PutBody(kPlace);
  UserUnit& engineer = PutEngineer(kNear);
  Give({&engineer}, BuildAt(kPlace), false);
  EXPECT_TRUE(UserUnit::HasAnyTransportPreOrders());
  mSession.reset();
  EXPECT_FALSE(UserUnit::HasAnyTransportPreOrders());
  EXPECT_TRUE(UserUnit::GetAllTransportPreOrders().empty());
}

TEST_F(
  HeldOrders,
  TheInterfaceIsToldOfItOnce
)
{
  mUi.mLuaState = mSession->mState;
  g_UIManager = &mUi;
  ASSERT_TRUE(SCR_LuaDoString(
    "told = {} function import() return { OnCommandIssued = function(command) table.insert(told, command) end } end",
    mSession->mState
  ));
  UserUnit& engineer = PutEngineer(kFar);
  UserUnit& body = PutBody(kPlace);
  Give({&engineer}, BuildAt(kPlace), false);
  Remove(body);
  Beats(5);
  EXPECT_EQ(mDriver.mSent.size(), 2u);
  EXPECT_TRUE(
    SCR_LuaDoString("assert(table.getn(told) == 1 and told[1].CommandType == 'BuildMobile')", mSession->mState)
  );
}
