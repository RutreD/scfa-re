// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A paused lockstep game issues a beat only for an order. In a game with carried players every order comes from a seat,
// the simulating player's own window's too, so a seat's order has to bring its beat as one given to the driver does.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "../sim/NoRules.h"
#include "headless/FirstBeatWait.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/ECmdStreamOp.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/sim/SimDriver.h"
#include "remote/CarriedSeat.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "scfa/core/streams/BinaryReader.h"
#include "server/SeatIntake.h"
#include "server/ServerNet.h"

namespace moho
{
  struct SimDriverTestAccess
  {
    /**
     * The issue thread of a game that is paused, without a sim.
     */
    static void Stand(
      CSimDriver& driver
    )
    {
      fa::mutex::scoped_lock lock(driver.mLock);
      driver.mSimBusy = true;
      driver.mSimThread = new fa::thread([&driver] {
        driver.ThreadRun();
      });
    }
  };
} // namespace moho

namespace
{
  using moho::ECmdStreamOp;
  using EKind = scfa::remote::net::ESeatMessage;
  using scfa::headless::FirstBeatWaitsFor;
  using namespace std::chrono_literals;

  constexpr std::uint32_t kOwnSource = 0u;
  constexpr std::uint32_t kCarriedSource = 1u;
  constexpr std::int32_t kCarriedUid = 7;
  constexpr std::uint32_t kOtherSource = 2u;

  /**
   * Rules that stop the sim's construction at its first use of them: the driver is left without a sim.
   */
  class StoppingRules final : public scfa::tests::NoRules
  {
  public:
    void ExportToLuaState(
      LuaPlus::LuaState*
    ) override
    {
      throw std::runtime_error("no blueprints in this test");
    }
  };

  class TestLaunch final : public moho::LaunchInfoBase
  {
  public:
    void Create(
      std::shared_ptr<void>&
    ) override
    {}
  };

  /**
   * What the sim would get: each op with the source it came under.
   */
  class CTakenOrders final : public moho::IMessageReceiver
  {
  public:
    void ReceiveMessage(
      moho::CMessage* const message,
      moho::CMessageDispatcher*
    ) override
    {
      const auto op = static_cast<ECmdStreamOp>(message->GetType().raw());
      if (op == ECmdStreamOp::CMDST_SetCommandSource) {
        moho::CMessageStream stream(*message, moho::CMessageStream::Access::kReadOnly);
        scfa::BinaryReader reader(&stream);
        std::uint8_t source = 0xFFu;
        reader.ReadExact(source);
        mSource = source;
        return;
      }
      mOrders.emplace_back(op, mSource);
    }

    [[nodiscard]] std::vector<int> SourcesOf(
      const ECmdStreamOp op
    ) const
    {
      std::vector<int> sources;
      for (const auto& [taken, source] : mOrders) {
        if (taken == op) {
          sources.push_back(source);
        }
      }
      return sources;
    }

  private:
    int mSource = -1;
    std::vector<std::pair<ECmdStreamOp, int>> mOrders;
  };

  /**
   * A paused game on a simulating player's PC: the driver's issue thread, one carried player and the player's own.
   */
  class StandingGame : public testing::Test
  {
  protected:
    void SetUp() override
    {
      auto* const manager = moho::CLIENT_CreateClientManager(mSimulating, nullptr, 0, true);
      mManager = manager;
      mManager->CreateLocalClient("Own", 0, 0, kOwnSource);
      if (mSimulating > 1u) {
        mOther = mManager->CreateNetClient("Other", 1, 1, kOtherSource, nullptr);
      }
      moho::BVIntSet carried{};
      (void)carried.Add(kCarriedSource);
      mManager->SetCarriedSources(carried);
      mManager->PushReceiver(0u, 0x32u, &mOrders);
      mLaunch->mGameRules = &mRules;
      mDriver.reset(new moho::CSimDriver(
        fa::auto_ptr<scfa::Stream>(), fa::auto_ptr<moho::CClientManagerImpl>(manager), mLaunch, kOwnSource
      ));
      const auto giveUp = std::chrono::steady_clock::now() + 10s;
      while (mDriver->DiagDriverState() != moho::EDriverState::Failed && std::chrono::steady_clock::now() < giveUp) {
        std::this_thread::sleep_for(1ms);
      }
      ASSERT_EQ(mDriver->DiagDriverState(), moho::EDriverState::Failed) << "the driver is past making its sim";
      mDriver->DecrementOutstandingRequestsAndSignal(); // as when every player is ready
      moho::SimDriverTestAccess::Stand(*mDriver);
      std::this_thread::sleep_for(kQuiet);
      ASSERT_EQ(Issued(), 0) << "a paused game issues no beats by itself";
    }

    [[nodiscard]] int Issued() const
    {
      return mDriver->DiagNextIssueBeat() - 1;
    }

    /**
     * The beats issued once there are `beats`, or after three seconds.
     */
    [[nodiscard]] int IssuedWithin3s(
      const int beats
    ) const
    {
      const auto giveUp = std::chrono::steady_clock::now() + 3s;
      while (Issued() < beats && std::chrono::steady_clock::now() < giveUp) {
        std::this_thread::sleep_for(5ms);
      }
      return Issued();
    }

    /**
     * The beats up to the last issued one reach the sim.
     */
    void PlayIssued()
    {
      for (const int issued = Issued(); mPlayed < issued;) {
        mManager->UpdateStates(++mPlayed);
      }
    }

    [[nodiscard]] bool Order(
      scfa::remote::ISeat& seat,
      const ECmdStreamOp op
    )
    {
      moho::CMessage message(op);
      return seat.ReceiveCommand(message);
    }

    /**
     * Longer than the wait for a beat after an order, and too short for the issue thread's idle turn.
     */
    static constexpr std::chrono::milliseconds kQuiet = 700ms;

    StoppingRules mRules;
    std::shared_ptr<TestLaunch> mLaunch = std::make_shared<TestLaunch>();
    CTakenOrders mOrders;
    std::uint32_t mSimulating = 1u;
    moho::CClientManagerImpl* mManager = nullptr; // the driver's
    moho::IClient* mOther = nullptr;              // the manager's
    int mPlayed = 0;
    std::unique_ptr<moho::CSimDriver> mDriver;
  };

  /**
   * The same with the network of a host of carried players, which the carried player's game is linked to.
   */
  class StandingGameWithLink : public StandingGame
  {
  protected:
    void TearDown() override
    {
      if (mNet) {
        mNet->Stop(); // it asks the driver for beats
      }
    }

    /**
     * `kept`: the beats of views kept for a player who comes back (`resumeBeats`). `starts`: the game stands at its
     * first beat, as a simulating program's does until its players have loaded.
     */
    void Join(
      const std::uint32_t kept,
      const bool asksForBeats,
      const bool starts = false
    )
    {
      scfa::server::SServerNetConfig config;
      config.listen = scfa::remote::net::SEndpoint(0x7F000001u, 0u); // the loopback address, any free port
      config.resumeBeats = kept;
      config.absencesAddUp = mAwaySeconds > 0.0;
      config.reconnectSeconds = mAwaySeconds > 0.0 ? mAwaySeconds : config.reconnectSeconds;
      config.hostUid = mHosts ? kCarriedUid : 0;
      mNet = std::make_unique<scfa::server::CServerNet>(config);
      mNet->AddSeat(kCarriedUid, "carried", "token", mSeat.emplace(*mManager, kCarriedSource));
      if (asksForBeats) {
        mNet->Intake().SetBeatRequest([this] {
          mManager->RequestBeat();
        });
      }
      if (starts) {
        mNet->PrepareRecovery();
      } else {
        mNet->NoteBeat(40); // the game has run and stands now
      }
      ASSERT_TRUE(mNet->Start().has_value());
      mLink = std::make_unique<scfa::remote::net::CClientLink>(
        kCarriedUid, scfa::remote::net::MakeToken("token"), mNet->Local()
      );
      ASSERT_TRUE(mLink->Open().has_value());
      ASSERT_TRUE(Linked());
      PumpFor(kQuiet);
      ASSERT_EQ(Issued(), 0) << "a player's first link asks for nothing: the game's start gives the views";
    }

    /**
     * The link stands within five seconds.
     */
    [[nodiscard]] bool Linked()
    {
      const auto giveUp = std::chrono::steady_clock::now() + 5s;
      while (mLink->State() != scfa::remote::net::CClientLink::EState::Connected) {
        if (std::chrono::steady_clock::now() > giveUp) {
          return false;
        }
        PumpFor(1ms);
      }
      return true;
    }

    void PumpFor(
      const std::chrono::milliseconds time
    )
    {
      const auto end = std::chrono::steady_clock::now() + time;
      do {
        mLink->Pump(
          static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
              .count()
          )
        );
        mLink->Wait(1);
      } while (std::chrono::steady_clock::now() < end);
    }

    /**
     * The player's link is lost and stands again; `held`: the beat its game says it holds the views up to.
     */
    void ComeBack(
      const std::optional<std::uint64_t> held
    )
    {
      mLink->Reconnect();
      ASSERT_TRUE(Linked());
      if (held) {
        std::vector<std::uint8_t> message;
        scfa::remote::net::ByteWriter writer(message);
        writer.Byte(static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::ResumeViews));
        writer.Varint(*held);
        writer.Varint(0u);
        writer.Varint(0u);
        ASSERT_TRUE(mLink->SendReliable(message.data(), message.size()));
      }
      PumpFor(1500ms); // past the half second in which it may say what it holds
    }

    /**
     * One message of the game's start or a view, as the server's own code queues them.
     */
    void Queue(
      const EKind kind,
      const bool fresh = false
    )
    {
      mNet->QueueView(kCarriedUid, {static_cast<std::uint8_t>(kind), 1u}, fresh);
    }

    /**
     * The player's game says that it has loaded.
     */
    void SayLoaded()
    {
      const auto loaded = static_cast<std::uint8_t>(EKind::Loaded);
      ASSERT_TRUE(mLink->SendReliable(&loaded, 1u));
      PumpFor(kQuiet);
    }

    /**
     * How the player's game got its launches and views since the last call, in order: "L" and "V".
     */
    [[nodiscard]] std::string LaunchesAndViews()
    {
      std::string kinds;
      for (std::vector<std::uint8_t> message; mLink->TakeReliable(message);) {
        if (!message.empty() && message[0] == static_cast<std::uint8_t>(EKind::LaunchInfo)) {
          kinds += 'L';
        } else if (!message.empty() && message[0] == static_cast<std::uint8_t>(EKind::View)) {
          kinds += 'V';
        }
      }
      return kinds;
    }

    double mAwaySeconds = 0.0; // how long the player may be away in all; 0: no such rule
    bool mHosts = false;       // the server runs on this player's PC and starts their new window
    std::optional<scfa::remote::CCarriedSeat> mSeat;
    std::unique_ptr<scfa::server::CServerNet> mNet;
    std::unique_ptr<scfa::remote::net::CClientLink> mLink;
  };

  /**
   * The same with a second simulating player, whose link says nothing any more.
   */
  class StandingGameOfTwo : public StandingGame
  {
  protected:
    StandingGameOfTwo()
    {
      mSimulating = 2u;
    }
  };

  TEST_F(
    StandingGame,
    AnOrderToTheDriverBringsItsBeat
  )
  {
    mDriver->Resume();
    EXPECT_EQ(IssuedWithin3s(1), 1);
  }

  TEST_F(
    StandingGame,
    ACarriedPlayersOrderBringsItsBeat
  )
  {
    scfa::remote::CCarriedSeat seat(*mManager, kCarriedSource);
    ASSERT_TRUE(Order(seat, ECmdStreamOp::CMDST_IssueCommand));
    ASSERT_TRUE(Order(seat, ECmdStreamOp::CMDST_Resume));
    EXPECT_EQ(IssuedWithin3s(1), 1);
    std::this_thread::sleep_for(kQuiet);
    EXPECT_EQ(Issued(), 1) << "one beat for both, and then the game stands again";
    PlayIssued();
    EXPECT_EQ(mOrders.SourcesOf(ECmdStreamOp::CMDST_IssueCommand), std::vector<int>{static_cast<int>(kCarriedSource)});
    EXPECT_EQ(mOrders.SourcesOf(ECmdStreamOp::CMDST_Resume), std::vector<int>{static_cast<int>(kCarriedSource)});
  }

  TEST_F(
    StandingGame,
    TheSimulatingPlayersOwnOrderBringsItsBeat
  )
  {
    scfa::remote::COwnSeat seat(*mManager, kOwnSource);
    ASSERT_TRUE(Order(seat, ECmdStreamOp::CMDST_Resume));
    EXPECT_EQ(IssuedWithin3s(1), 1);
    PlayIssued();
    EXPECT_EQ(mOrders.SourcesOf(ECmdStreamOp::CMDST_Resume), std::vector<int>{static_cast<int>(kOwnSource)});
  }

  /**
   * A carried player who came here gives its orders once it is told how many are in the game, which takes beats: its
   * order to go on would wait for ever in a game that stands.
   */
  TEST_F(
    StandingGame,
    TheCountForAPlayerWhoCameHereBringsItsBeats
  )
  {
    scfa::remote::CCarriedSeat seat(*mManager, kCarriedSource);
    ASSERT_TRUE(Order(seat, ECmdStreamOp::CMDST_IssueCommand));
    ASSERT_EQ(IssuedWithin3s(1), 1);
    PlayIssued();
    auto settling = mManager->BeginOrdersSettling();
    std::optional<std::int64_t> count;
    const auto giveUp = std::chrono::steady_clock::now() + 3s;
    while (!(count = mManager->CarriedOrdersSettled(kCarriedSource, settling)) &&
           std::chrono::steady_clock::now() < giveUp) {
      std::this_thread::sleep_for(5ms);
      PlayIssued();
    }
    EXPECT_EQ(count, std::optional<std::int64_t>{1});
    const int issued = Issued();
    EXPECT_GE(issued, 2);
    std::this_thread::sleep_for(kQuiet);
    EXPECT_LE(Issued(), issued + 1) << "then the game stands again";
  }

  /**
   * The player who paused leaves: the sim ends the pause with the player's source, and needs a beat to hear of it.
   */
  TEST_F(
    StandingGame,
    ACarriedPlayerWhoLeavesBringsABeat
  )
  {
    scfa::remote::CCarriedSeat seat(*mManager, kCarriedSource);
    seat.LeaveGame();
    EXPECT_EQ(IssuedWithin3s(1), 1);
    PlayIssued();
    EXPECT_EQ(
      mOrders.SourcesOf(ECmdStreamOp::CMDST_CommandSourceTerminated), std::vector<int>{static_cast<int>(kCarriedSource)}
    );
  }

  /**
   * A simulating player who is put out has given its last order: the beat that ends its source has to come by itself.
   */
  TEST_F(
    StandingGameOfTwo,
    ASimulatingPlayerWhoIsPutOutBringsABeat
  )
  {
    mManager->EjectWithBeat(*mOther);
    EXPECT_EQ(IssuedWithin3s(1), 1);
    std::this_thread::sleep_for(kQuiet);
    EXPECT_EQ(Issued(), 1) << "one beat, and then the game stands again";
    PlayIssued();
    EXPECT_EQ(
      mOrders.SourcesOf(ECmdStreamOp::CMDST_CommandSourceTerminated), std::vector<int>{static_cast<int>(kOtherSource)}
    );
  }

  /**
   * Putting a player out asks for nothing by itself, as in a game of peers.
   */
  TEST_F(
    StandingGameOfTwo,
    EjectAloneLeavesTheGameStanding
  )
  {
    mOther->Eject();
    std::this_thread::sleep_for(kQuiet);
    EXPECT_EQ(Issued(), 0);
  }

  /**
   * Commands from the network wait for the views of a beat to be over. A paused game has to issue that beat too.
   */
  TEST_F(
    StandingGame,
    ACommandThatWaitsForABeatBringsIt
  )
  {
    scfa::remote::CCarriedSeat seat(*mManager, kCarriedSource);
    scfa::server::CSeatIntake intake;
    intake.AddSeat(kCarriedUid, seat);
    intake.SetBeatRequest([this] {
      mManager->RequestBeat();
    });
    const std::vector<std::uint8_t> resume{static_cast<std::uint8_t>(ECmdStreamOp::CMDST_Resume), 3u, 0u};
    ASSERT_TRUE(intake.Push(kCarriedUid, resume.data(), resume.size()));
    ASSERT_EQ(IssuedWithin3s(1), 1) << "the beat at which it is taken";
    int answers = 0;
    intake.Drain(nullptr, [](std::int32_t) -> const scfa::remote::CViewIdMap* {
      return nullptr;
    }, [](std::int32_t, std::uint32_t) {
      return false;
    }, [&answers](std::int32_t, std::vector<std::uint8_t>) {
      ++answers;
    });
    EXPECT_EQ(answers, 1);
    EXPECT_EQ(IssuedWithin3s(2), 2) << "and the beat that carries it";
    std::this_thread::sleep_for(kQuiet);
    EXPECT_EQ(Issued(), 2) << "then the game stands again";
    PlayIssued();
    EXPECT_EQ(mOrders.SourcesOf(ECmdStreamOp::CMDST_Resume), std::vector<int>{static_cast<int>(kCarriedSource)});
  }

  /**
   * A player's game comes back to the host it had and holds nothing to go on from: its view goes whole, at a beat.
   */
  TEST_F(
    StandingGameWithLink,
    APlayerWhoComesBackBringsTheBeatOfItsWholeView
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(100u, true));
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid});
    EXPECT_EQ(Issued(), 1) << "one beat, and then the game stands again";
  }

  /**
   * Its game says which views it holds, and the host no longer has the next of them.
   */
  TEST_F(
    StandingGameWithLink,
    APlayerWhoseViewsTheHostNoLongerHasBringsTheBeatToo
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(100u, true));
    ASSERT_NO_FATAL_FAILURE(ComeBack(5u));
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid});
    EXPECT_EQ(Issued(), 1) << "one beat, and then the game stands again";
  }

  /**
   * On a host that keeps no views the whole view is due as soon as the link stands.
   */
  TEST_F(
    StandingGameWithLink,
    APlayerWhoComesBackToAHostThatKeepsNoViewsBringsTheBeatToo
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(0u, true));
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid});
    EXPECT_EQ(Issued(), 1) << "one beat, and then the game stands again";
  }

  /**
   * On the server program every absence takes from one total, from the last word before it to the game that plays
   * again.
   */
  TEST_F(
    StandingGameWithLink,
    AbsencesAddUpUntilTheSeatIsGone
  )
  {
    const auto left = [this] {
      return mNet->Seats().at(0).returnSeconds;
    };
    mAwaySeconds = 6.0;
    ASSERT_NO_FATAL_FAILURE(Join(0u, true));
    EXPECT_FALSE(left()) << "the lobby has no such time";
    mNet->CloseLobby();
    PumpFor(300ms);
    ASSERT_TRUE(left());
    EXPECT_NEAR(*left(), 6.0, 0.6);
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt)); // 1.5 s, in which its game loads
    const double loading = *left();
    EXPECT_LT(loading, 4.7);
    const std::uint8_t loaded = static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Loaded);
    ASSERT_TRUE(mLink->SendReliable(&loaded, 1u));
    PumpFor(200ms);
    const double playing = *left();
    PumpFor(1s);
    EXPECT_NEAR(*left(), playing, 0.6) << "it plays";
    // The second time it starts with the rest, and its game says nothing any more.
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_LT(*left(), playing - 1.0);
    std::this_thread::sleep_for(6s);
    const auto seat = mNet->Seats().at(0);
    EXPECT_TRUE(seat.gone);
    EXPECT_EQ(seat.returnSeconds, 0.0) << "gone because its time was used up";
  }

  /**
   * The server on the host's PC starts their new window itself: nobody's time runs while it loads.
   */
  TEST_F(
    StandingGameWithLink,
    TheSeatOfTheHostWhoseWindowCrashedHasNoTimeLimit
  )
  {
    mAwaySeconds = 1.0;
    mHosts = true;
    ASSERT_NO_FATAL_FAILURE(Join(0u, true));
    mNet->CloseLobby();
    PumpFor(300ms);
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    std::this_thread::sleep_for(4s); // the new window says nothing while it loads
    const auto seat = mNet->Seats().at(0);
    EXPECT_FALSE(seat.gone);
    EXPECT_FALSE(seat.returnSeconds) << "no time is told";
  }

  /**
   * The network itself issues nothing: without the request the view waits for as long as the game stands.
   */
  TEST_F(
    StandingGameWithLink,
    WithoutTheRequestTheViewWaitsWhileTheGameStands
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(100u, false));
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid});
    EXPECT_EQ(Issued(), 0);
  }

  /**
   * The game stands at its first beat until this player has loaded, and no other view comes: a new window needs the
   * launch and that beat's view again, or both wait for each other.
   */
  TEST_F(
    StandingGameWithLink,
    APlayerWhoComesBackBeforeItsGameWasLoadedGetsAllFromTheLaunchAgain
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(0u, false));
    Queue(EKind::LaunchInfo);
    PumpFor(kQuiet);
    EXPECT_EQ(LaunchesAndViews(), "L");
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "L") << "lost before the first beat";
    Queue(EKind::View, true);
    PumpFor(kQuiet);
    EXPECT_EQ(LaunchesAndViews(), "V") << "the first beat, as to any player";
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "LV") << "lost after it";
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "LV") << "and once more";
    ASSERT_NO_FATAL_FAILURE(SayLoaded());
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "") << "loaded: the whole view comes with the next beat";
  }

  /**
   * A simulating program's first beat waits for its players too. It keeps views for players who come from another host,
   * which is no way to load a game.
   */
  TEST_F(
    StandingGameWithLink,
    TheFirstBeatOfASimulatingPlayerWaitsForItsPlayersToLoad
  )
  {
    const auto waits = [this] {
      return FirstBeatWaitsFor(mNet->Seats().at(0));
    };
    ASSERT_NO_FATAL_FAILURE(Join(100u, false, true));
    ASSERT_EQ(mNet->Seats().size(), 1u);
    EXPECT_TRUE(waits());
    Queue(EKind::LaunchInfo);
    PumpFor(kQuiet);
    EXPECT_EQ(LaunchesAndViews(), "") << "its first beat isn't built yet";
    Queue(EKind::View, true);
    PumpFor(kQuiet);
    EXPECT_EQ(LaunchesAndViews(), "LV");
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "LV") << "a new window, while the game stands";
    EXPECT_TRUE(mNet->TakeReturned().empty()) << "no beat comes to make a whole view of";
    ASSERT_NO_FATAL_FAILURE(SayLoaded());
    EXPECT_FALSE(waits());
    // The window crashes while the game waits for somebody else: the new one has to load, too.
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "LV");
    EXPECT_TRUE(waits());
    ASSERT_NO_FATAL_FAILURE(SayLoaded());
    EXPECT_FALSE(waits());
    EXPECT_TRUE(mNet->TakeReturned().empty());
    mNet->NoteBeat(1);
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid}) << "the game runs: its view comes whole";
  }

  TEST_F(
    StandingGameWithLink,
    AGameThatBeginsWithoutAPlayerGivesThemAWholeViewLater
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(100u, false, true));
    Queue(EKind::LaunchInfo);
    Queue(EKind::View, true);
    PumpFor(kQuiet);
    EXPECT_EQ(LaunchesAndViews(), "LV");
    mNet->NoteBeat(1); // the wait's limit is over
    PumpFor(kQuiet);
    EXPECT_TRUE(mNet->TakeReturned().empty()) << "it has the start and goes on from there";
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid});
  }

  /**
   * The wait can end between a new window's join and the messages for it.
   */
  TEST_F(
    StandingGameWithLink,
    AGameThatBeginsAsAPlayerComesBackGivesThemAWholeView
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(100u, false, true));
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_TRUE(mNet->TakeReturned().empty()) << "it waits for the launch";
    mNet->NoteBeat(1);
    PumpFor(kQuiet);
    EXPECT_EQ(mNet->TakeReturned(), std::vector<std::int32_t>{kCarriedUid});
  }

  /**
   * Once its game was loaded the beats go on without it, and its launch comes with the whole view.
   */
  TEST_F(
    StandingGameWithLink,
    APlayerWhoComesBackToARunningGameIsLaunchedWithItsView
  )
  {
    ASSERT_NO_FATAL_FAILURE(Join(0u, false));
    Queue(EKind::LaunchInfo);
    ASSERT_NO_FATAL_FAILURE(SayLoaded());
    EXPECT_EQ(LaunchesAndViews(), "L");
    ASSERT_NO_FATAL_FAILURE(ComeBack(std::nullopt));
    EXPECT_EQ(LaunchesAndViews(), "");
    Queue(EKind::View, true);
    PumpFor(kQuiet);
    EXPECT_EQ(LaunchesAndViews(), "LV");
  }

  /**
   * As a simulating player's game ends: the driver's threads first, then the network's thread, then the driver itself.
   */
  TEST_F(
    StandingGame,
    CommandsMayComeWhileTheGameIsTakenDown
  )
  {
    scfa::remote::CCarriedSeat seat(*mManager, kCarriedSource);
    scfa::server::CSeatIntake intake;
    intake.AddSeat(kCarriedUid, seat);
    intake.SetBeatRequest([this] {
      mManager->RequestBeat();
    });
    std::atomic<bool> stop{false};
    std::atomic<int> sent{0};
    std::thread network([&] {
      const std::vector<std::uint8_t> pause{static_cast<std::uint8_t>(ECmdStreamOp::CMDST_RequestPause), 3u, 0u};
      while (!stop.load()) {
        if (!intake.Push(kCarriedUid, pause.data(), pause.size())) {
          intake.Forget(kCarriedUid);
        }
        sent.fetch_add(1);
      }
    });
    EXPECT_GE(IssuedWithin3s(1), 1);
    mDriver->ShutDown();
    const int before = sent.load();
    std::this_thread::sleep_for(50ms);
    EXPECT_GT(sent.load(), before) << "the network goes on without the driver's threads";
    stop.store(true);
    network.join();
    mDriver.reset();
  }
} // namespace
