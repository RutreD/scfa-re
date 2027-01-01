// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a server game tells each player of the sounds and names in it (src/remote/wire/SessionTables.h): those their own
// views name, before the view that does, and nothing of the rest. The server's views (src/server/ServerViews.h) and its
// network run as in a game, each player is a client on the loopback address that reads the messages as a game's client
// does. The sim is made by hand: armies, entities that carry a sound and a strategic underlay, decals and sound
// requests; the views read nothing else of it here.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "../sim/NoRules.h"
#include "moho/audio/CSndParams.h"
#include "moho/audio/HSound.h"
#include "moho/audio/SAudioRequest.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EVisibilityModeTypeInfo.h"
#include "moho/render/CDecalBuffer.h"
#include "moho/render/CDecalHandle.h"
#include "moho/resource/CSimResources.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/STIMap.h"
#include "remote/FrameWindow.h"
#include "remote/Seat.h"
#include "remote/UnderlayPaths.h"
#include "remote/ViewLanes.h"
#include "remote/client/ServerViewClient.h"
#include "remote/client/StartOnce.h"
#include "remote/client/ViewMerge.h"
#include "remote/net/GameLinks.h"
#include "remote/wire/DecalSoundLanes.h"
#include "remote/wire/EntityFrame.h"
#include "remote/wire/OrdinalTable.h"
#include "remote/wire/SessionTables.h"
#include "server/ServerNet.h"
#include "server/ServerViews.h"

namespace
{
  using namespace scfa::remote;
  using scfa::server::CServerNet;
  using scfa::server::CServerViews;
  using scfa::server::SServerNetConfig;

  constexpr float kMapSize = 256.0f;
  constexpr std::int32_t kFirstUid = 1000;

  [[nodiscard]] std::uint64_t NowUs()
  {
    return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()
    );
  }

  /**
   * Storage for an object the views only read some fields of: those are set here, the rest stays zero.
   */
  template <class T>
  class TBareObject
  {
  public:
    [[nodiscard]] T& operator*() noexcept
    {
      return *reinterpret_cast<T*>(mBytes);
    }
    [[nodiscard]] T* operator->() noexcept
    {
      return &**this;
    }

  private:
    alignas(T) std::byte mBytes[sizeof(T)]{};
  };

  /**
   * An entity that names a sound and an underlay, which its army and that army's allies see.
   */
  class CTestEntity final : public moho::Entity
  {
  public:
    CTestEntity(
      const std::uint32_t id,
      moho::CArmyImpl& army,
      const std::string& sound,
      const std::string& underlay
    )
      : Entity(nullptr, 0u)
      , mSound(fa::string("Bank"), fa::string(sound.c_str()), nullptr, nullptr, {})
    {
      id_ = static_cast<moho::EntId>(id);
      ArmyRef = &army;
      mVizToEnemies = moho::VIZMODE_Never;
      mVizToNeutrals = moho::VIZMODE_Never;
      mVarDat.mAmbientSound = &mSound;
      SetUnderlayPath(id, underlay);
    }

  private:
    moho::CSndParams mSound;
  };

  class CTestSeat final : public ISeat
  {
  public:
    [[nodiscard]] bool ReceiveCommand(
      moho::CMessage&,
      std::int32_t*
    ) override
    {
      return false;
    }
    void MarkLoaded() override {}
    void LeaveGame() override {}
    [[nodiscard]] std::int32_t SeatIndex() const override
    {
      return -1;
    }
    [[nodiscard]] std::vector<std::uint8_t> SeatSources() const override
    {
      return {};
    }
  };

  /**
   * A player's game: what the server's messages made of it.
   */
  class CPlayer
  {
  public:
    CPlayer(
      const std::size_t army,
      const net::SEndpoint& server
    )
      : mArmy(static_cast<std::int32_t>(army))
      , mLink(kFirstUid + mArmy, net::MakeToken("token"), server)
      , mCodec(MakeViewCodec(kMapSize, kMapSize))
    {
      EXPECT_TRUE(mLink.Open().has_value());
    }

    /**
     * Takes what comes until the view of `beat`; false after ten seconds, and from then on at once.
     */
    [[nodiscard]] bool WaitFor(
      const std::uint32_t beat
    )
    {
      const std::uint64_t deadline = NowUs() + 10'000'000u;
      while (!mGaveUp && mBeat < beat) {
        Pump();
        mGaveUp = NowUs() > deadline;
      }
      return mBeat == beat;
    }

    void Pump()
    {
      mLink.Pump(NowUs());
      std::vector<std::uint8_t> message;
      while (mLink.TakeReliable(message)) {
        Take(message);
      }
      mLink.Wait(1);
    }

    /**
     * A new link, as after a lost one; the player keeps what it was told, as a game's client does.
     */
    void Reconnect()
    {
      mLink.Reconnect();
    }

    /**
     * The game's own view client takes the messages too, the first beat's view as the game's driver does.
     */
    void HoldInTheGame()
    {
      client::SServerGameInfo info;
      info.mapSizeX = kMapSize;
      info.mapSizeZ = kMapSize;
      info.army = mArmy;
      mGame = std::make_unique<client::CServerViewClient>(mRules, info);
    }

    /**
     * What the game holds of its tables and entities: every sound, name and deposit, and each entity's two.
     */
    [[nodiscard]] std::vector<std::string> HeldInTheGame() const
    {
      const wire::CSessionTableReaders& tables = mGame->Tables();
      std::vector<std::string> held;
      for (std::uint32_t id = 0; id < tables.Sounds().Size(); ++id) {
        held.push_back(std::to_string(id) + " sound " + Sound(id, tables));
      }
      for (std::uint32_t id = 0; id < tables.Names().Size(); ++id) {
        held.push_back(std::to_string(id) + " name " + Name(id, tables));
      }
      held.push_back(std::to_string(tables.Deposits().size()) + " deposits");
      if (const wire::SViewFrame* const shown = mGame->Shown(); shown != nullptr) {
        for (const wire::SEntityRecord& record : shown->entities) {
          held.push_back(
            std::to_string(record.id & 0xFFu) + ": " + Sound(record.appearance.ambientSound, tables) + "|" +
            Name(record.appearance.underlay, tables)
          );
        }
      }
      return held;
    }

    /**
     * What the player holds of entity `id`: "sound|underlay", or "none".
     */
    [[nodiscard]] std::string Shown(
      const std::uint32_t id
    ) const
    {
      const auto found = std::ranges::find(mShown.entities, id, &wire::SEntityRecord::id);
      return found == mShown.entities.end()
        ? "none"
        : Sound(found->appearance.ambientSound, *mTables) + "|" + Name(found->appearance.underlay, *mTables);
    }

    /**
     * Every sound's cue and every name this player was ever sent, once per time it was sent, in order.
     */
    std::vector<std::string> mTold;
    std::vector<std::string> mDecals; // the textures of every decal added
    std::vector<std::string> mHeard;  // the cue of every one-shot and every loop started
    std::size_t mDeposits = 0;
    std::uint32_t mResets = 0;
    std::uint32_t mChecks = 0;     // `ViewCheck`s compared
    std::uint32_t mWhole = 0;      // whole views
    std::uint32_t mBeat = 0;       // the last view's
    std::int32_t mStood = -1;      // the beats the game has stood, as that view said it
    std::int32_t mWholeStood = -1; // the same of the last whole view, and its beat
    std::uint32_t mWholeBeat = 0;
    std::uint32_t mTableMessages = 0;
    std::uint32_t mViews = 0;      // every view that came
    std::size_t mGameRequests = 0; // the sounds that the game's packets asked for

  private:
    [[nodiscard]] static std::string Name(
      const std::uint32_t id,
      const wire::CSessionTableReaders& tables
    )
    {
      if (id == wire::COrdinalTable::kNone) {
        return {};
      }
      const std::string* const name = tables.Names().Find(id);
      return name != nullptr ? *name : "<not told>";
    }
    [[nodiscard]] static std::string Sound(
      const std::uint32_t id,
      const wire::CSessionTableReaders& tables
    )
    {
      if (id == wire::COrdinalTable::kNone) {
        return {};
      }
      const wire::SSoundEntry* const sound = tables.Sounds().Find(id);
      return sound != nullptr ? sound->cue : "<not told>";
    }

    void Take(
      const std::vector<std::uint8_t>& message
    )
    {
      switch (static_cast<net::ESeatMessage>(message.at(0))) {
      case net::ESeatMessage::SessionTables:
        TakeTables(message);
        break;
      case net::ESeatMessage::View:
        TakeView(message);
        break;
      case net::ESeatMessage::ViewCheck:
        TakeCheck(message);
        break;
      default:
        break;
      }
    }

    void TakeTables(
      const std::vector<std::uint8_t>& message
    )
    {
      client::STablesMessage tables;
      ASSERT_TRUE(client::ReadTablesMessage(message, tables));
      if (mGame) {
        ASSERT_TRUE(mGame->ApplyTables(tables));
      }
      if (tables.reset) {
        ++mResets;
        mTables = std::make_unique<wire::CSessionTableReaders>();
        return;
      }
      ++mTableMessages;
      const std::uint32_t sounds = mTables->Sounds().Size();
      const std::uint32_t names = mTables->Names().Size();
      wire::BitReader reader(tables.record);
      ASSERT_TRUE(mTables->Read(reader));
      for (std::uint32_t id = sounds; id < mTables->Sounds().Size(); ++id) {
        mTold.push_back(Sound(id, *mTables));
      }
      for (std::uint32_t id = names; id < mTables->Names().Size(); ++id) {
        mTold.push_back(Name(id, *mTables));
      }
      mDeposits = mTables->Deposits().size();
    }

    void TakeView(
      const std::vector<std::uint8_t>& message
    )
    {
      client::SViewMessage view;
      ASSERT_TRUE(client::ReadViewMessage(message, view));
      ++mViews;
      if (mGame && mStart.TakesView(view.beat)) {
        moho::SSyncData packet;
        packet.mCurBeat = static_cast<std::int32_t>(view.beat);
        packet.mCurTick = packet.mCurBeat;
        ASSERT_TRUE(mGame->Apply(view, packet));
        mGameRequests += packet.mAudioRequests.size();
      }
      if (wire::PeekFrameBaseline(view.own) == wire::kNoBaseline) {
        ++mWhole;
        mWholeStood = view.stood;
        mWholeBeat = view.beat;
      }
      ASSERT_TRUE(mOwnFrames.Decode(view.own, mCodec, mOwn));
      mTeam = {};
      if (!view.team.empty()) {
        ASSERT_TRUE(mTeamFrames.Decode(view.team, mCodec, mTeam));
      }
      std::uint64_t leftOut = 0;
      client::CViewFrameMerger::Merge(mOwn, view.team.empty() ? nullptr : &mTeam, mArmy, mShown, leftOut);
      wire::SDecalLane decals;
      ASSERT_TRUE(wire::DecodeDecalLane(view.decals, decals));
      for (const wire::SDecalRecord& decal : decals.added) {
        mDecals.push_back(
          Name(decal.texture1, *mTables) + "|" + Name(decal.texture2, *mTables) + "|" + Name(decal.type, *mTables)
        );
      }
      wire::SSoundLane sounds;
      ASSERT_TRUE(wire::DecodeSoundLane(view.sounds, sounds));
      for (const wire::SOneShotSound& sound : sounds.oneShots) {
        mHeard.push_back(Sound(sound.sound, *mTables));
      }
      for (const wire::SLoopStart& loop : sounds.loopStarts) {
        mHeard.push_back(Sound(loop.sound, *mTables));
      }
      mBeat = view.beat;
      mStood = view.stood;
    }

    /**
     * The server's hashes of what the player should hold now.
     */
    void TakeCheck(
      const std::vector<std::uint8_t>& message
    )
    {
      const auto hash = [](const wire::SViewFrame& frame) {
        std::uint64_t sum = 0;
        for (const wire::SEntityRecord& record : frame.entities) {
          sum += wire::HashRecord(record);
        }
        return sum;
      };
      std::uint64_t expected[2]{};
      ASSERT_GT(message.size(), sizeof(expected));
      std::memcpy(expected, message.data() + message.size() - sizeof(expected), sizeof(expected));
      EXPECT_EQ(expected[0], hash(mOwn)) << "the own frame at beat " << mBeat;
      EXPECT_EQ(expected[1], hash(mTeam)) << "the team's frame at beat " << mBeat;
      ++mChecks;
    }

    std::int32_t mArmy;
    bool mGaveUp = false;
    net::CClientLink mLink;
    wire::SFrameCodec mCodec;
    std::unique_ptr<wire::CSessionTableReaders> mTables = std::make_unique<wire::CSessionTableReaders>();
    CClientFrameWindow mOwnFrames;
    CClientFrameWindow mTeamFrames;
    wire::SViewFrame mOwn;
    wire::SViewFrame mTeam;
    wire::SViewFrame mShown;
    scfa::tests::NoRules mRules;
    client::CStartOnce mStart;
    std::unique_ptr<client::CServerViewClient> mGame; // null: not held in one
  };

  /**
   * A server and its views over a sim it doesn't own, or (`host`) a simulating player's program with its players.
   */
  class CServer
  {
  public:
    CServer(
      const std::size_t armies,
      const bool teams,
      const bool host = false
    )
      : mNet(Config(host))
    {
      std::map<std::size_t, std::int32_t> players;
      for (std::size_t army = 0; army < armies; ++army) {
        const std::int32_t uid = kFirstUid + static_cast<std::int32_t>(army);
        mNet.AddSeat(uid, "player", "token", mSeat);
        players[army] = uid;
      }
      if (host) {
        mNet.PrepareRecovery();
      }
      EXPECT_TRUE(mNet.Start().has_value());
      auto& rules = *reinterpret_cast<moho::RRuleGameRules*>(&mRules);
      mViews = std::make_unique<CServerViews>(mContent, rules, kMapSize, kMapSize, mNet, players, 2u, teams);
    }
    ~CServer()
    {
      mViews.reset();
      mNet.Stop();
    }
    CServer(const CServer&) = delete;
    CServer& operator=(const CServer&) = delete;

    [[nodiscard]] CServerViews& Views() noexcept
    {
      return *mViews;
    }
    [[nodiscard]] std::unique_ptr<CPlayer> Join(
      const std::size_t army
    ) const
    {
      return std::make_unique<CPlayer>(army, mNet.Local());
    }

  private:
    [[nodiscard]] static SServerNetConfig Config(
      const bool host
    )
    {
      SServerNetConfig config;
      config.listen = net::SEndpoint(0x7F000001u, 0u); // the loopback address, a port of the system's choice
      if (host) {
        config.joinSeconds = 1.0e9;
        config.reconnectSeconds = 1.0e9;
        config.resumeBeats = 100u;
      }
      return config;
    }

    wire::SContentTables mContent;
    std::uint64_t mRules = 0; // never read: the views only pass the rules on with commands
    CTestSeat mSeat;
    CServerNet mNet;
    std::unique_ptr<CServerViews> mViews;
  };

  class ServerViews : public ::testing::Test
  {
  protected:
    /**
     * Armies that are enemies, but for the pairs in `allies`.
     */
    void StartArmies(
      const std::size_t armies,
      const std::initializer_list<std::pair<std::size_t, std::size_t>> allies = {}
    )
    {
      for (std::size_t army = 0; army < armies; ++army) {
        mArmies.push_back(std::make_unique<moho::CArmyImpl>());
        mArmies.back()->mConstDat.mArmyIndex = static_cast<std::int32_t>(army);
        for (std::size_t other = 0; other < armies; ++other) {
          if (other != army) {
            mArmies.back()->mVarDat.mEnemies.Add(static_cast<unsigned int>(other));
          }
        }
        mSim->mArmiesList.push_back(mArmies.back().get());
        mPacket.mArmyUpdates.push_back(moho::SSTIArmyVariableData{});
      }
      for (const auto& [a, b] : allies) {
        SetAllied(a, b, true);
      }
      mSim->mAdvancedThisTick = true;
      mSim->mPausedByCommandSource = -1;
    }

    void SetAllied(
      const std::size_t a,
      const std::size_t b,
      const bool allied
    )
    {
      for (const auto& [army, other] : {std::pair(a, b), std::pair(b, a)}) {
        auto& data = mArmies[army]->mVarDat;
        const auto bit = static_cast<unsigned int>(other);
        if (allied) {
          (void)data.mEnemies.Remove(bit);
          data.mAllies.Add(bit);
        } else {
          (void)data.mAllies.Remove(bit);
          data.mEnemies.Add(bit);
        }
      }
    }

    /**
     * `army`'s entity `id`, synced with the next beat; its sound's cue is `name`, its underlay "/`name`.dds".
     */
    CTestEntity& Spawn(
      const std::size_t army,
      const std::uint32_t id,
      const std::string& name
    )
    {
      mEntities.push_back(std::make_unique<CTestEntity>(kOther | id, *mArmies[army], name, "/" + name + ".dds"));
      mChanged.push_back(mEntities.back().get());
      return *mEntities.back();
    }
    /**
     * Whether its army's enemies see `entity`, from the next beat on.
     */
    void ShowToEnemies(
      CTestEntity& entity,
      const bool shown
    )
    {
      entity.mVizToEnemies = shown ? moho::VIZMODE_Always : moho::VIZMODE_Never;
      mChanged.push_back(&entity);
    }

    /**
     * `entity` leaves the sim with the next beat.
     */
    void Destroy(
      CTestEntity& entity
    )
    {
      entity.mOnDestroyDispatched = 1u;
      mChanged.push_back(&entity);
    }

    /**
     * The sim asks for a sound in the next beat: `sound` for a one-shot, its handle `loop` for a loop.
     */
    void Request(
      const moho::EAudioRequestType type,
      moho::CSndParams* const sound,
      moho::HSound* const loop
    )
    {
      moho::SAudioRequest request{};
      request.params = sound;
      request.sound = loop;
      request.requestType = type;
      mPacket.mAudioRequests.PushBack(request);
    }

    /**
     * One beat of the sim, given to these servers' views; the sim's tick stands while `Pause` holds.
     */
    void Beat(
      const std::initializer_list<CServer*> servers
    )
    {
      ++mSim->mCurBeat;
      if (mSim->mAdvancedThisTick) {
        ++mSim->mCurTick;
      }
      mPacket.mCurBeat = static_cast<std::int32_t>(mSim->mCurBeat);
      mPacket.mCurTick = static_cast<std::int32_t>(mSim->mCurTick);
      for (CServer* const server : servers) {
        for (CTestEntity* const entity : mChanged) {
          server->Views().OnEntityWillSync(*entity);
          server->Views().OnEntitySynced(*entity);
        }
        server->Views().OnSyncWalkDone(*mSim, mPacket);
        (void)server->Views().FinishViews();
      }
      mChanged.clear();
      mPacket.mAudioRequests.ResetStorageToInline();
    }

    /**
     * From the next beat on the game stands, paused by command source 0, or goes on.
     */
    void Pause(
      const bool paused
    )
    {
      mSim->mPausedByCommandSource = paused ? 0 : -1;
      mSim->mAdvancedThisTick = !paused;
    }

    /**
     * That beat's view, at each player.
     */
    void Arrive(
      const std::initializer_list<CPlayer*> players
    )
    {
      for (CPlayer* const player : players) {
        ASSERT_TRUE(player->WaitFor(mSim->mCurBeat)) << "beat " << mSim->mCurBeat << ", got " << player->mBeat;
      }
    }

    static constexpr std::uint32_t kOther = 0x40000000u; // the id family of an entity that is nothing special

    TBareObject<moho::Sim> mSim;
    std::vector<std::unique_ptr<moho::CArmyImpl>> mArmies;
    std::vector<std::unique_ptr<CTestEntity>> mEntities;
    std::vector<CTestEntity*> mChanged;
    moho::SSyncData mPacket{};
  };

  using Strings = std::vector<std::string>;
} // namespace

TEST_F(
  ServerViews,
  APlayerIsToldOnlyWhatTheirOwnViewNames
)
{
  StartArmies(2);
  CServer server(2, false);
  const auto a = server.Join(0);
  const auto b = server.Join(1);
  Spawn(0, 1, "secret");
  Spawn(1, 2, "own");
  for (int beat = 0; beat < 9; ++beat) {
    Beat({&server});
    Arrive({a.get(), b.get()});
  }
  EXPECT_EQ(a->mTold, (Strings{"secret", "/secret.dds"}));
  EXPECT_EQ(b->mTold, (Strings{"own", "/own.dds"}));
  EXPECT_EQ(a->Shown(kOther | 1u), "secret|/secret.dds");
  EXPECT_EQ(b->Shown(kOther | 1u), "none");
  EXPECT_EQ(b->Shown(kOther | 2u), "own|/own.dds");
  EXPECT_GE(b->mChecks, 1u);
}

TEST_F(
  ServerViews,
  ANameComesWithTheViewThatFirstNeedsItAndOnce
)
{
  StartArmies(2);
  CServer server(2, false);
  const auto b = server.Join(1);
  Spawn(1, 2, "own");
  CTestEntity& enemy = Spawn(0, 1, "seen");
  Spawn(0, 3, "never");
  Beat({&server});
  Arrive({b.get()});
  EXPECT_EQ(b->mTold, (Strings{"own", "/own.dds"}));

  ShowToEnemies(enemy, true);
  Beat({&server});
  Arrive({b.get()});
  EXPECT_EQ(b->Shown(kOther | 1u), "seen|/seen.dds");
  EXPECT_EQ(b->mTold, (Strings{"own", "/own.dds", "seen", "/seen.dds"}));

  // Out of sight and in again, and another entity with the same names: nothing to tell.
  ShowToEnemies(enemy, false);
  Beat({&server});
  Spawn(1, 4, "seen");
  ShowToEnemies(enemy, true);
  Beat({&server});
  Arrive({b.get()});
  EXPECT_EQ(b->Shown(kOther | 1u), "seen|/seen.dds");
  EXPECT_EQ(b->Shown(kOther | 4u), "seen|/seen.dds");
  EXPECT_EQ(b->mTold, (Strings{"own", "/own.dds", "seen", "/seen.dds"}));
  EXPECT_EQ(b->mTableMessages, 2u);
}

TEST_F(
  ServerViews,
  AlliesAreToldWhatTheirTeamSees
)
{
  StartArmies(3, {{0, 1}});
  CServer server(3, true);
  const auto a = server.Join(0);
  const auto ally = server.Join(1);
  const auto enemy = server.Join(2);
  Spawn(0, 1, "first");
  Spawn(2, 2, "enemys");
  for (int beat = 0; beat < 9; ++beat) {
    if (beat == 4) {
      Spawn(1, 3, "second");
    }
    Beat({&server});
    Arrive({a.get(), ally.get(), enemy.get()});
  }
  for (const CPlayer* const player : {a.get(), ally.get()}) {
    EXPECT_EQ(player->mTold, (Strings{"first", "/first.dds", "second", "/second.dds"}));
    EXPECT_EQ(player->Shown(kOther | 1u), "first|/first.dds");
    EXPECT_EQ(player->Shown(kOther | 3u), "second|/second.dds");
    EXPECT_GE(player->mChecks, 1u);
  }
  EXPECT_EQ(enemy->mTold, (Strings{"enemys", "/enemys.dds"}));
}

TEST_F(
  ServerViews,
  APlayerWhoLeavesTheTeamIsToldNothingMoreOfIt
)
{
  StartArmies(3, {{0, 1}, {1, 2}, {0, 2}});
  CServer server(3, true);
  const auto stays = server.Join(0);
  const auto stays2 = server.Join(1);
  const auto leaves = server.Join(2);
  Spawn(0, 1, "before");
  Beat({&server});
  Arrive({stays.get(), stays2.get(), leaves.get()});
  EXPECT_EQ(leaves->mTold, (Strings{"before", "/before.dds"}));

  SetAllied(0, 2, false);
  SetAllied(1, 2, false);
  Beat({&server});
  Spawn(0, 2, "after");
  for (int beat = 0; beat < 8; ++beat) {
    Beat({&server});
  }
  Arrive({stays.get(), stays2.get(), leaves.get()});
  EXPECT_EQ(leaves->mTold, (Strings{"before", "/before.dds"}));
  for (const CPlayer* const player : {stays.get(), stays2.get()}) {
    EXPECT_EQ(player->mTold, (Strings{"before", "/before.dds", "after", "/after.dds"}));
    EXPECT_EQ(player->Shown(kOther | 2u), "after|/after.dds");
  }
}

TEST_F(
  ServerViews,
  ASpectatorIsToldEverythingAndTheirOldTeamNoneOfIt
)
{
  StartArmies(3, {{0, 1}});
  CServer server(3, true);
  server.Views().EnableObserverViews();
  const auto ally = server.Join(0);
  const auto defeated = server.Join(1);
  const auto enemy = server.Join(2);
  CTestEntity& hidden = Spawn(2, 2, "hidden");
  Beat({&server});
  CTestEntity& team = Spawn(0, 1, "team");
  Beat({&server});
  Arrive({ally.get(), defeated.get(), enemy.get()});
  EXPECT_EQ(defeated->mTold, (Strings{"team", "/team.dds"}));

  ASSERT_TRUE(server.Views().WatchEverything(1));
  mChanged = {&hidden, &team}; // the walk of a beat that syncs every entity (`RequestEveryEntity`)
  Beat({&server});
  Arrive({defeated.get()});
  EXPECT_EQ(defeated->Shown(kOther | 1u), "team|/team.dds");
  EXPECT_EQ(defeated->Shown(kOther | 2u), "hidden|/hidden.dds");
  Spawn(2, 3, "later");
  for (int beat = 0; beat < 9; ++beat) {
    Beat({&server});
    Arrive({ally.get(), defeated.get(), enemy.get()});
  }
  EXPECT_EQ(defeated->Shown(kOther | 3u), "later|/later.dds");
  EXPECT_EQ(defeated->mTold, (Strings{"team", "/team.dds", "hidden", "/hidden.dds", "later", "/later.dds"}));
  EXPECT_EQ(ally->mTold, (Strings{"team", "/team.dds"}));
  EXPECT_GE(defeated->mChecks, 2u);
}

TEST_F(
  ServerViews,
  AReturningPlayerAndALateOneGetTheirOwnTablesWhole
)
{
  StartArmies(2);
  CServer server(2, false);
  const auto b = server.Join(1);
  Spawn(0, 1, "secret");
  Spawn(1, 2, "own");
  Beat({&server});
  Arrive({b.get()});

  b->Reconnect();
  Spawn(1, 3, "meanwhile");
  while (b->mResets == 0u && mSim->mCurBeat < 200u) {
    Beat({&server});
    for (int i = 0; i < 20; ++i) {
      b->Pump();
    }
  }
  ASSERT_EQ(b->mResets, 1u);
  Spawn(1, 4, "afterwards");
  Beat({&server});
  Arrive({b.get()});
  EXPECT_EQ(b->mWhole, 2u);
  EXPECT_EQ(b->Shown(kOther | 2u), "own|/own.dds");
  EXPECT_EQ(b->Shown(kOther | 3u), "meanwhile|/meanwhile.dds");
  EXPECT_EQ(b->Shown(kOther | 4u), "afterwards|/afterwards.dds");
  EXPECT_EQ(b->Shown(kOther | 1u), "none");
  EXPECT_EQ(std::ranges::find(b->mTold, "secret"), b->mTold.end());

  // Its first link comes long after the first beat.
  const auto late = server.Join(0);
  Arrive({late.get()});
  EXPECT_EQ(late->mTold, (Strings{"secret", "/secret.dds"}));
  EXPECT_EQ(late->Shown(kOther | 1u), "secret|/secret.dds");
}

/**
 * Issue #720: a player whose link broke while the game waits for its players gets the game's start a second time.
 */
TEST_F(
  ServerViews,
  AGamesStartThatComesTwiceLeavesWhatItLeftOnce
)
{
  StartArmies(1);
  mSim->mSimResources = std::make_shared<moho::CSimResources>();
  moho::ResourceDeposit& deposit = mSim->mSimResources->deposits_.emplace_back();
  deposit.footprintRect = {10, 10, 12, 12};
  CServer host(1, false, true);
  const auto player = host.Join(0);
  player->HoldInTheGame();
  moho::CSndParams shot(fa::string("Bank"), fa::string("Shot"), nullptr, nullptr, {});
  Request(moho::EAudioRequestType::EntitySound, &shot, nullptr);
  Spawn(0, 1, "own");
  Spawn(0, 2, "second");
  Beat({&host});
  Arrive({player.get()});
  const Strings once = player->HeldInTheGame();
  EXPECT_EQ(once.size(), 8u) << ::testing::PrintToString(once);
  EXPECT_EQ(player->mGameRequests, 1u);

  player->Reconnect();
  const std::uint64_t giveUp = NowUs() + 10'000'000u;
  while (player->mViews < 2u && NowUs() < giveUp) {
    player->Pump();
  }
  ASSERT_EQ(player->mViews, 2u);
  EXPECT_EQ(player->HeldInTheGame(), once);
  EXPECT_EQ(player->mGameRequests, 1u) << "the first beat's sounds are heard once";

  // And the beats go on from it, with names that are new.
  Spawn(0, 3, "later");
  Beat({&host});
  Arrive({player.get()});
  const Strings held = player->HeldInTheGame();
  EXPECT_NE(std::ranges::find(held, "3: later|/later.dds"), held.end()) << ::testing::PrintToString(held);
  EXPECT_NE(std::ranges::find(held, "1: own|/own.dds"), held.end()) << ::testing::PrintToString(held);
}

TEST_F(
  ServerViews,
  DecalsAndSoundsAreToldToThoseWhoSeeAndHearThem
)
{
  StartArmies(2);
  // Army 1 sees no cell of the map.
  moho::STIMap map(64u, 64u);
  mArmies[1]->mConstDat.mVisionReconGrid = std::make_shared<moho::CIntelGrid>(&map, 2u);
  moho::CDecalBuffer decals;
  mSim->mDecalBuffer = &decals;
  CServer server(2, false);
  const auto a = server.Join(0);
  const auto b = server.Join(1);

  moho::CDecalHandle decal;
  decal.mInfo.mObj = 7;
  decal.mInfo.mTexName1 = "/scorch.dds";
  decal.mInfo.mTexName2 = "/scorch_n.dds";
  decal.mInfo.mType = "Albedo";
  decal.mArmyVisibilityFlags = 1u;
  decal.mListNode.ListLinkBefore(&decals.mHandleListHead);
  moho::CSndParams shot(fa::string("Bank"), fa::string("Shot"), nullptr, nullptr, {});
  Request(moho::EAudioRequestType::EntitySound, &shot, nullptr);
  Beat({&server});
  Arrive({a.get(), b.get()});
  EXPECT_EQ(a->mDecals, (Strings{"/scorch.dds|/scorch_n.dds|Albedo"}));
  EXPECT_EQ(a->mHeard, (Strings{"Shot"}));
  EXPECT_EQ(a->mTold, (Strings{"Shot", "/scorch.dds", "/scorch_n.dds", "Albedo"}));
  EXPECT_TRUE(b->mTold.empty());

  // The sim's loops have no place: every player hears them.
  moho::CSndParams hum(fa::string("Bank"), fa::string("Hum"), nullptr, nullptr, {});
  auto* const loop = new moho::HSound(&hum);
  Request(moho::EAudioRequestType::StartLoop, nullptr, loop);
  decal.mArmyVisibilityFlags = 3u;
  Beat({&server});
  Arrive({a.get(), b.get()});
  EXPECT_EQ(b->mHeard, (Strings{"Hum"}));
  EXPECT_EQ(b->mDecals, a->mDecals);
  EXPECT_EQ(b->mTold, (Strings{"Hum", "/scorch.dds", "/scorch_n.dds", "Albedo"}));
  (void)loop->Destroy(1u);
  decal.mListNode.ListUnlink();
}

TEST_F(
  ServerViews,
  TwoHostsOfAGameNumberAPlayersNamesAlike
)
{
  // A carried player goes from one host's views to another's without a whole view (issue #721), so both must give its
  // names the same numbers, also when one of them sent it a view whole on a beat with new names.
  StartArmies(1);
  CServer first(1, false);
  CServer second(1, false);
  const auto one = first.Join(0);
  const auto other = second.Join(0);
  CTestEntity& old = Spawn(0, 9, "old");
  CTestEntity* last = &Spawn(0, 10, "first");
  Beat({&first, &second});
  Arrive({one.get(), other.get()});
  one->Reconnect();
  const auto sound = [](const std::string& cue) {
    return std::make_unique<moho::CSndParams>(
      fa::string("Bank"), fa::string(cue.c_str()), nullptr, nullptr, std::weak_ptr<moho::AudioEngine>()
    );
  };
  std::vector<std::unique_ptr<moho::CSndParams>> sounds;
  auto* const loop = new moho::HSound(nullptr);
  std::uint32_t id = 11;
  // The sounds go whole the beat after the view did.
  for (int beatsAfter = 0; beatsAfter < 2 && mSim->mCurBeat < 200u; beatsAfter += one->mWhole == 2u ? 1 : 0) {
    // New names in a changed record and in a new one after it, which a whole view has the other way round, and one
    // record less. New sounds in a loop that is over within the beat, which a whole lane doesn't have, and a one-shot.
    const std::string beat = std::to_string(id);
    loop->mLoopOwnerContext = sounds.emplace_back(sound("loop" + beat)).get();
    Request(moho::EAudioRequestType::StartLoop, nullptr, loop);
    Request(moho::EAudioRequestType::StopLoop, nullptr, loop);
    Request(moho::EAudioRequestType::EntitySound, sounds.emplace_back(sound("shot" + beat)).get(), nullptr);
    SetUnderlayPath(kOther | 9u, "/changed" + beat + ".dds");
    mChanged.push_back(&old);
    Destroy(*last);
    last = &Spawn(0, id++, "new" + beat);
    Beat({&first, &second});
    for (int i = 0; i < 20; ++i) {
      one->Pump();
      other->Pump();
    }
  }
  Arrive({one.get(), other.get()});
  ASSERT_EQ(one->mWhole, 2u);
  EXPECT_EQ(other->mWhole, 1u);
  EXPECT_EQ(
    Strings(one->mTold.end() - static_cast<std::ptrdiff_t>(other->mTold.size()), one->mTold.end()), other->mTold
  );
  (void)loop->Destroy(1u);
}

TEST_F(
  ServerViews,
  APlayerWhoseViewStartsLaterHasEveryDepositAndTheirNames
)
{
  StartArmies(2);
  mSim->mSimResources = std::make_shared<moho::CSimResources>();
  CServer server(2, false);
  server.Views().SleepArmy(1);
  const auto awake = server.Join(0);
  const auto later = server.Join(1);
  const auto deposit = [this](const int x) {
    moho::ResourceDeposit& added = mSim->mSimResources->deposits_.emplace_back();
    added.footprintRect = {x, x, x + 2, x + 2};
  };
  deposit(10);
  Spawn(0, 1, "secret");
  CTestEntity& own = Spawn(1, 2, "own");
  Beat({&server});
  deposit(20);
  Beat({&server});
  Arrive({awake.get()});
  EXPECT_EQ(awake->mDeposits, 2u);

  server.Views().WakeArmy(1);
  mChanged.push_back(&own);
  Beat({&server});
  Arrive({awake.get(), later.get()});
  EXPECT_EQ(later->mDeposits, 2u);
  EXPECT_EQ(later->mTold, (Strings{"own", "/own.dds"}));
  EXPECT_EQ(later->Shown(kOther | 2u), "own|/own.dds");
}

TEST_F(
  ServerViews,
  AViewSaysHowManyBeatsTheGameStoodAlsoToAPlayerWhoReturns
)
{
  StartArmies(1);
  CServer server(1, false);
  const auto a = server.Join(0);
  const auto beats = [&](const int count) {
    for (int beat = 0; beat < count; ++beat) {
      Beat({&server});
      Arrive({a.get()});
    }
  };
  // Beats until the player who lost the link has a whole view again.
  const auto comeBack = [&] {
    const std::uint32_t whole = a->mWhole;
    a->Reconnect();
    while (a->mWhole == whole && mSim->mCurBeat < 400u) {
      Beat({&server});
      for (int i = 0; i < 20; ++i) {
        a->Pump();
      }
    }
    ASSERT_GT(a->mWhole, whole);
  };

  beats(3);
  EXPECT_EQ(a->mStood, -1) << "a game that never stood has nothing to say";
  Pause(true);
  beats(4);
  EXPECT_EQ(a->mStood, 4);

  // The link is lost in the pause: the first whole view has the count of its own beat.
  comeBack();
  EXPECT_EQ(a->mWholeStood, static_cast<std::int32_t>(a->mWholeBeat) - 3);
  Pause(false);
  beats(2);
  EXPECT_EQ(a->mStood, -1) << "a running beat repeats nothing";

  // And after it: the count stands, and the view of a running beat says it when it is whole.
  const auto stood = static_cast<std::int32_t>(mSim->mCurBeat - mSim->mCurTick);
  comeBack();
  EXPECT_EQ(a->mWholeStood, stood);
}

/**
 * A simulating player's program checks the players it carries every 2 beats while they hold few records, their team's
 * included, and every 8 beats when they hold more. `CPlayer` compares each hash with the frames it holds.
 */
TEST_F(
  ServerViews,
  APlayerWithALargeViewIsCheckedLessOften
)
{
  constexpr std::size_t kMost = kMostRecordsCheckedOften;
  StartArmies(3, {{0, 1}});
  CServer server(3, true, true);
  server.Views().CheckEvery(kCarriedCheckEveryBeats);
  const auto a = server.Join(0);
  const auto ally = server.Join(1);
  const auto enemy = server.Join(2);
  const auto checksIn8Beats = [&](CPlayer& player) {
    const std::uint32_t before = player.mChecks;
    for (int beat = 0; beat < 8; ++beat) {
      Beat({&server});
      Arrive({a.get(), ally.get(), enemy.get()});
    }
    return player.mChecks - before;
  };
  const auto held = [&](const std::size_t army) {
    const std::size_t team = server.Views().TeamSlotOf(army);
    return server.Views().HeldCount(static_cast<std::int32_t>(army)) +
      server.Views().HeldCount(static_cast<std::int32_t>(team));
  };
  Spawn(0, 1, "first");
  Spawn(2, 2, "theirs");
  Beat({&server});          // from here on eight beats end on an odd one, whose view comes after the last check
  (void)checksIn8Beats(*a); // the first views, which carry a check each
  EXPECT_EQ(checksIn8Beats(*a), 4u);

  std::uint32_t id = 10;
  while (mEntities.size() < kMost) {
    Spawn(id % 2u, id, "many");
    ++id;
  }
  ASSERT_EQ(checksIn8Beats(*a), 4u);
  EXPECT_LE(held(0), kMost);
  while (held(0) < kMost) {
    Spawn(0, id++, "many");
    (void)checksIn8Beats(*a);
  }
  ASSERT_EQ(held(0), kMost);
  EXPECT_EQ(checksIn8Beats(*a), 4u);

  CTestEntity& last = Spawn(0, id++, "many");
  (void)checksIn8Beats(*a);
  ASSERT_EQ(held(0), kMost + 1u);
  EXPECT_EQ(checksIn8Beats(*a), 1u);
  EXPECT_EQ(checksIn8Beats(*ally), 1u);
  EXPECT_EQ(checksIn8Beats(*enemy), 4u) << "whose view is small";
  // The next one checks as often again.
  Destroy(last);
  (void)checksIn8Beats(*a);
  EXPECT_EQ(checksIn8Beats(*a), 4u);
}

/**
 * A player's game opens the Connectivity dialog once another player was silent for more than 5000 ms. The server's game
 * waits for nobody, so a seat kept for a player who lost the link must never open it, however long it is kept.
 */
TEST(
  RosterTest,
  ASeatKeptForAPlayerNeverOpensTheOthersConnectivityDialog
)
{
  EXPECT_EQ(scfa::server::QuietToldToOthersMs(0u), 0.0f);
  EXPECT_EQ(scfa::server::QuietToldToOthersMs(3'200'000u), 3200.0f) << "the network panel shows a stall";
  EXPECT_EQ(scfa::server::QuietToldToOthersMs(5'001'000u), 5000.0f);
  EXPECT_EQ(scfa::server::QuietToldToOthersMs(300'000'000u), 5000.0f);
}
