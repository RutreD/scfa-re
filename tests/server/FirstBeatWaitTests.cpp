// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A simulating player's program holds the first beat until the players it serves have loaded (#720). They get the
// game's start from it over a real link, as no beat comes that could bring them a view while the game waits.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "headless/FirstBeatWait.h"
#include "remote/ContentCheck.h"
#include "remote/Seat.h"
#include "remote/SpeedLimit.h"
#include "remote/client/SaidToHost.h"
#include "remote/client/StartOnce.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "server/ServerNet.h"

namespace
{
  using namespace std::chrono_literals;
  using scfa::headless::AbsenceCounts;
  using scfa::headless::FirstBeatWaitsFor;
  using scfa::remote::net::ESeatMessage;
  using scfa::server::CServerNet;

  constexpr std::int32_t kUid = 7;

  class CTestSeat final : public scfa::remote::ISeat
  {
  public:
    [[nodiscard]] bool ReceiveCommand(
      moho::CMessage&,
      std::int32_t*
    ) override
    {
      return false;
    }
    void MarkLoaded() override
    {
      ++mMarkedLoaded;
    }
    void LeaveGame() override {}
    [[nodiscard]] std::int32_t SeatIndex() const override
    {
      return -1;
    }
    [[nodiscard]] std::vector<std::uint8_t> SeatSources() const override
    {
      return {};
    }

    std::atomic<int> mMarkedLoaded{0};
  };

  class FirstBeatWait : public testing::Test
  {
  protected:
    void SetUp() override
    {
      scfa::server::SServerNetConfig config;
      config.listen = scfa::remote::net::SEndpoint(0x7F000001u, 0u); // the loopback address, any free port
      config.joinSeconds = 1.0e9;
      config.reconnectSeconds = 1.0e9;
      config.resumeBeats = 100u;
      mNet = std::make_unique<CServerNet>(config);
      mNet->AddSeat(kUid, "carried", "token", mSeat);
      mNet->PrepareRecovery(); // as a program that serves carried players starts
      ASSERT_TRUE(mNet->Start().has_value());
      Queue({ESeatMessage::LaunchInfo, ESeatMessage::GameInfo});
    }

    void TearDown() override
    {
      mNet->Stop();
    }

    /**
     * Messages of beat `beat`, each its kind and the beat.
     */
    void Queue(
      const std::vector<ESeatMessage>& kinds,
      const std::uint8_t beat = 0u
    )
    {
      for (const ESeatMessage kind : kinds) {
        mNet->QueueView(kUid, {static_cast<std::uint8_t>(kind), beat, 0u});
      }
    }

    /**
     * The player's link, once it is up, starts with what its game had said on the one before (`ServerConnect`).
     */
    void SayAgain(
      const scfa::remote::client::CSaidToHost& said
    )
    {
      for (const std::vector<std::uint8_t>& message : said.Messages()) {
        ASSERT_TRUE(mLink->SendReliable(message.data(), message.size()));
      }
    }

    [[nodiscard]] static std::uint64_t NowUs()
    {
      return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count()
      );
    }

    void Connect()
    {
      mLink =
        std::make_unique<scfa::remote::net::CClientLink>(kUid, scfa::remote::net::MakeToken("token"), mNet->Local());
      ASSERT_TRUE(mLink->Open().has_value());
      ASSERT_TRUE(Linked());
    }

    [[nodiscard]] bool Linked()
    {
      return Until([this] {
        return mLink->State() == scfa::remote::net::CClientLink::EState::Connected;
      });
    }

    void Say(
      const ESeatMessage kind
    )
    {
      const auto message = static_cast<std::uint8_t>(kind);
      ASSERT_TRUE(mLink->SendReliable(&message, 1u));
    }

    /**
     * Pumps the link, keeping what came, until `done`; false after five seconds.
     */
    template <typename TDone>
    [[nodiscard]] bool Until(
      TDone&& done
    )
    {
      const auto giveUp = std::chrono::steady_clock::now() + 5s;
      while (!done()) {
        if (std::chrono::steady_clock::now() > giveUp) {
          return false;
        }
        Pump();
      }
      return true;
    }

    void Pump()
    {
      if (!mLink) {
        std::this_thread::sleep_for(1ms);
        return;
      }
      mLink->Pump(NowUs());
      std::vector<std::uint8_t> message;
      while (mLink->TakeReliable(message)) {
        const auto kind = static_cast<ESeatMessage>(message.at(0));
        if (kind != ESeatMessage::Roster) {
          mCame.push_back(kind);
        }
      }
      mLink->Wait(1);
    }

    void PumpFor(
      const std::chrono::milliseconds time
    )
    {
      const auto end = std::chrono::steady_clock::now() + time;
      while (std::chrono::steady_clock::now() < end) {
        Pump();
      }
    }

    /**
     * The seat as the program's main thread reads it, once `mark` holds for it.
     */
    template <typename TMark>
    [[nodiscard]] std::optional<CServerNet::SSeatState> SeatWhen(
      TMark&& mark
    )
    {
      std::optional<CServerNet::SSeatState> seen;
      const bool came = Until([&] {
        const std::vector<CServerNet::SSeatState> seats = mNet->Seats();
        seen = seats.empty() ? std::nullopt : std::optional(seats.front());
        return seen && mark(*seen);
      });
      return came ? seen : std::nullopt;
    }

    const std::vector<ESeatMessage> kFirstView{ESeatMessage::SessionTables, ESeatMessage::View, ESeatMessage::LuaSync};
    const std::vector<ESeatMessage> kStart{
      ESeatMessage::LaunchInfo,
      ESeatMessage::GameInfo,
      ESeatMessage::SessionTables, // the reset
      ESeatMessage::SessionTables,
      ESeatMessage::View,
      ESeatMessage::LuaSync
    };

    CTestSeat mSeat;
    std::unique_ptr<CServerNet> mNet;
    std::unique_ptr<scfa::remote::net::CClientLink> mLink;
    std::vector<ESeatMessage> mCame; // rosters left out
  };

  /**
   * The seats begin as players who were in the game and are away: that must not pass for having loaded here.
   */
  TEST_F(
    FirstBeatWait,
    WaitsForAPlayerUntilItSaysHereThatItHasLoaded
  )
  {
    const auto any = [](const CServerNet::SSeatState&) {
      return true;
    };
    std::optional<CServerNet::SSeatState> seat = SeatWhen(any);
    ASSERT_TRUE(seat);
    EXPECT_TRUE(FirstBeatWaitsFor(*seat)) << "it hasn't come yet";
    ASSERT_NO_FATAL_FAILURE(Connect());
    seat = SeatWhen([](const CServerNet::SSeatState& state) {
      return !state.lost;
    });
    ASSERT_TRUE(seat);
    EXPECT_TRUE(FirstBeatWaitsFor(*seat)) << "it is here and loads";
    seat->lost = true;
    EXPECT_TRUE(FirstBeatWaitsFor(*seat)) << "its link is lost while it loads";
    seat->gone = true;
    EXPECT_FALSE(FirstBeatWaitsFor(*seat)) << "it has left";
    ASSERT_NO_FATAL_FAILURE(Say(ESeatMessage::Loaded));
    EXPECT_TRUE(SeatWhen([](const CServerNet::SSeatState& state) {
      return !FirstBeatWaitsFor(state);
    }));
  }

  /**
   * Issue #1478: the server's status said 100 ms, which its channel starts from, or 0 for a seat without a link.
   */
  TEST_F(
    FirstBeatWait,
    ASeatsPingIsUnknownUntilItsLinkAnswers
  )
  {
    const std::optional<CServerNet::SSeatState> away = SeatWhen([](const CServerNet::SSeatState&) {
      return true;
    });
    ASSERT_TRUE(away);
    EXPECT_FALSE(away->pingMs) << "nobody took it yet";
    ASSERT_NO_FATAL_FAILURE(Connect());
    const std::optional<CServerNet::SSeatState> here = SeatWhen([](const CServerNet::SSeatState& state) {
      return state.pingMs.has_value();
    });
    ASSERT_TRUE(here);
    EXPECT_LT(*here->pingMs, 100u) << "this PC's own address answers faster than the guess";
  }

  /**
   * A PC that loads may come late, or hang so long that its link times out: only the wait's own limit ends that. The
   * game can begin before it has loaded, when the simulating player that waited for it went away.
   */
  TEST_F(
    FirstBeatWait,
    NoPlayerIsAbsentWhileItsGameMayStillLoad
  )
  {
    CServerNet::SSeatState seat;
    EXPECT_FALSE(AbsenceCounts(seat, -1, false));
    EXPECT_FALSE(AbsenceCounts(seat, 0, false));
    EXPECT_FALSE(AbsenceCounts(seat, 0, true)) << "the wait ends with the first beat";
    EXPECT_FALSE(AbsenceCounts(seat, 1, false)) << "it hasn't said here that it has loaded";
    EXPECT_TRUE(AbsenceCounts(seat, 1, true));
    seat.saysLoaded = true;
    EXPECT_FALSE(AbsenceCounts(seat, 0, false));
    EXPECT_TRUE(AbsenceCounts(seat, 1, false));
    seat.saysLoaded = false;
    seat.gone = true;
    EXPECT_FALSE(AbsenceCounts(seat, 0, false));
    EXPECT_TRUE(AbsenceCounts(seat, 1, false)) << "it has left";
  }

  /**
   * The game loaded for a host that then went away: the other one waits for it too and must hear of it.
   */
  TEST_F(
    FirstBeatWait,
    TheNextHostHearsThatThePlayerHasLoaded
  )
  {
    scfa::server::SServerNetConfig config;
    config.listen = scfa::remote::net::SEndpoint(0x7F000001u, 0u);
    config.joinSeconds = 1.0e9;
    config.reconnectSeconds = 1.0e9;
    config.resumeBeats = 100u;
    CTestSeat otherSeat;
    CServerNet other(config);
    other.AddSeat(kUid, "carried", "token", otherSeat);
    other.PrepareRecovery();
    ASSERT_TRUE(other.Start().has_value());

    scfa::remote::client::CSaidToHost said;
    ASSERT_NO_FATAL_FAILURE(Connect());
    const std::vector<std::vector<std::uint8_t>> says{
      scfa::remote::EncodeContentReport({1u, 2u}),
      scfa::remote::EncodeModReport({}),
      {static_cast<std::uint8_t>(ESeatMessage::Cameras), 0u},
      {static_cast<std::uint8_t>(ESeatMessage::Loaded)},
      scfa::remote::EncodeSpeedLimit(3),
      scfa::remote::EncodeSpeedLimit(-2),
    };
    for (const std::vector<std::uint8_t>& message : says) {
      said.Note(message);
      ASSERT_TRUE(mLink->SendReliable(message.data(), message.size()));
    }
    EXPECT_EQ(said.Messages(), (std::vector<std::vector<std::uint8_t>>{says[0], says[1], says[3], says[5]}))
      << "the last of each kind, and not what goes out often";
    ASSERT_TRUE(SeatWhen([](const CServerNet::SSeatState& state) {
      return !FirstBeatWaitsFor(state);
    }));

    mLink->SetReconnectWindow(60'000'000u);
    mLink->MoveTo(other.Local(), NowUs());
    ASSERT_TRUE(Linked());
    ASSERT_NO_FATAL_FAILURE(SayAgain(said));
    EXPECT_TRUE(Until([&] {
      const std::vector<CServerNet::SSeatState> seats = other.Seats();
      return !seats.empty() && !FirstBeatWaitsFor(seats.front());
    }));
    for (const ESeatMessage kind : kFirstView) { // a host counts the speed of those who play from its views
      other.QueueView(kUid, {static_cast<std::uint8_t>(kind), 0u, 0u});
    }
    EXPECT_TRUE(Until([&] {
      const auto slowest = other.SlowestSpeedLimit();
      return slowest && slowest->first == -2;
    }));
    other.Stop();
  }

  /**
   * A game server hears it again after a lost link: nothing happens twice, and its verdict stands.
   */
  TEST_F(
    FirstBeatWait,
    AGameServerTakesARepeatedReportWithoutEffect
  )
  {
    scfa::server::SServerNetConfig config;
    config.listen = scfa::remote::net::SEndpoint(0x7F000001u, 0u);
    CTestSeat seat;
    mNet->Stop();
    mNet = std::make_unique<CServerNet>(config);
    mNet->AddSeat(kUid, "player", "token", seat);
    ASSERT_TRUE(mNet->Start().has_value());
    const scfa::remote::SContentReport content{1u, 2u};
    mNet->SetContentCheck(scfa::remote::EContentCheck::Refuse, content);
    ASSERT_NO_FATAL_FAILURE(Connect());
    scfa::remote::client::CSaidToHost said;
    said.Note(scfa::remote::EncodeContentReport(content));
    said.Note(std::vector<std::uint8_t>{static_cast<std::uint8_t>(ESeatMessage::Loaded)});
    ASSERT_NO_FATAL_FAILURE(SayAgain(said));
    ASSERT_TRUE(SeatWhen([](const CServerNet::SSeatState& state) {
      return state.saysLoaded && state.content == "same";
    }));
    (void)mNet->TakeNews();

    mLink->Reconnect();
    ASSERT_TRUE(Linked());
    ASSERT_NO_FATAL_FAILURE(SayAgain(said));
    // After them, to know that they have come.
    const std::vector<std::uint8_t> speed = scfa::remote::EncodeSpeedLimit(3);
    ASSERT_TRUE(mLink->SendReliable(speed.data(), speed.size()));
    ASSERT_TRUE(Until([this] {
      return mNet->SlowestSpeedLimit().has_value();
    }));
    const std::vector<CServerNet::SSeatState> seats = mNet->Seats();
    ASSERT_EQ(seats.size(), 1u);
    EXPECT_FALSE(seats.front().gone);
    EXPECT_TRUE(seats.front().loaded);
    EXPECT_EQ(seats.front().content, "same");
    EXPECT_EQ(seat.mMarkedLoaded.load(), 1);
    for (const std::string& line : mNet->TakeNews()) {
      EXPECT_EQ(line.find("has loaded the game"), std::string::npos) << line;
      EXPECT_EQ(line.find("game content"), std::string::npos) << line;
    }
    mNet->Stop(); // before the seat goes
  }

  /**
   * The start given again is taken once; a later beat counts whenever it comes, also twice (a server set back).
   */
  TEST_F(
    FirstBeatWait,
    TheGamesStartIsTakenOnce
  )
  {
    scfa::remote::client::CStartOnce start;
    EXPECT_TRUE(start.TakesView(0u));
    EXPECT_FALSE(start.TakesView(0u)) << "its link broke before the beat's Lua came";
    EXPECT_TRUE(start.TakesLua(0u));
    EXPECT_FALSE(start.TakesView(0u));
    EXPECT_FALSE(start.TakesLua(0u));
    EXPECT_TRUE(start.TakesView(1u));
    EXPECT_TRUE(start.TakesLua(1u));
    EXPECT_TRUE(start.TakesView(1u));
    EXPECT_TRUE(start.TakesView(0u));

    scfa::remote::client::CStartOnce wrong;
    EXPECT_TRUE(wrong.TakesView(0u));
    wrong.TakeAgain();
    EXPECT_TRUE(wrong.TakesView(0u)) << "it was asked for again, as what is held isn't what the host sent";
  }

  /**
   * A player that plays from another host and only checks this one's views loads for that host.
   */
  TEST_F(
    FirstBeatWait,
    DoesNotWaitForAPlayerWhoOnlyTakesTheChecks
  )
  {
    ASSERT_NO_FATAL_FAILURE(Connect());
    ASSERT_NO_FATAL_FAILURE(Say(ESeatMessage::WatchViews));
    EXPECT_TRUE(SeatWhen([](const CServerNet::SSeatState& state) {
      return !FirstBeatWaitsFor(state);
    }));
  }

  TEST_F(
    FirstBeatWait,
    APlayerWhoComesWhileTheGameWaitsGetsItFromItsStart
  )
  {
    Queue(kFirstView);
    PumpFor(100ms);
    ASSERT_NO_FATAL_FAILURE(Connect());
    ASSERT_TRUE(Until([this] {
      return mCame.size() >= kStart.size();
    }));
    EXPECT_EQ(mCame, kStart);
    // The views of the beats after it go on from there.
    mNet->NoteBeat(1);
    Queue({ESeatMessage::View}, 1u);
    EXPECT_TRUE(Until([this] {
      return mCame.size() > kStart.size();
    }));
    EXPECT_EQ(mCame.back(), ESeatMessage::View);
    EXPECT_TRUE(mNet->TakeReturned().empty()) << "no whole view is asked for";
  }

  /**
   * The player's PC is the faster one: the program's own simulation still loads.
   */
  TEST_F(
    FirstBeatWait,
    APlayerWhoComesBeforeTheFirstViewIsBuiltGetsItThen
  )
  {
    ASSERT_NO_FATAL_FAILURE(Connect());
    PumpFor(900ms); // past the half second in which it may say what it holds
    EXPECT_TRUE(mCame.empty());
    Queue(kFirstView);
    EXPECT_TRUE(Until([this] {
      return mCame.size() >= kStart.size();
    }));
    EXPECT_EQ(mCame, kStart);
    EXPECT_TRUE(mNet->TakeReturned().empty());
  }

  TEST_F(
    FirstBeatWait,
    APlayerWhoComesAgainWhileTheGameWaitsGetsItsStartAgain
  )
  {
    Queue(kFirstView);
    ASSERT_NO_FATAL_FAILURE(Connect());
    ASSERT_TRUE(Until([this] {
      return mCame.size() >= kStart.size();
    }));
    mCame.clear();
    mLink->Reconnect();
    ASSERT_TRUE(Linked());
    EXPECT_TRUE(Until([this] {
      return mCame.size() >= kStart.size();
    }));
    EXPECT_EQ(mCame, kStart);
  }

  /**
   * The first beat goes out while the player who just came may still say what it holds.
   */
  TEST_F(
    FirstBeatWait,
    APlayerWhoComesJustBeforeTheFirstBeatGetsAWholeView
  )
  {
    Queue(kFirstView);
    PumpFor(100ms);
    ASSERT_NO_FATAL_FAILURE(Connect());
    Queue({ESeatMessage::View}, 1u);
    mNet->NoteBeat(1);
    std::vector<std::int32_t> returned;
    EXPECT_TRUE(Until([&] {
      returned = mNet->TakeReturned();
      return !returned.empty();
    }));
    EXPECT_EQ(returned, std::vector<std::int32_t>{kUid});
    EXPECT_TRUE(mCame.empty());
  }

  /**
   * Once the game runs, a player who comes gets a whole view of the next beat, as before.
   */
  TEST_F(
    FirstBeatWait,
    APlayerWhoComesToARunningGameGetsAWholeView
  )
  {
    Queue(kFirstView);
    PumpFor(100ms);
    mNet->NoteBeat(1);
    ASSERT_NO_FATAL_FAILURE(Connect());
    std::vector<std::int32_t> returned;
    EXPECT_TRUE(Until([&] {
      returned = mNet->TakeReturned();
      return !returned.empty();
    }));
    EXPECT_EQ(returned, std::vector<std::int32_t>{kUid});
    EXPECT_TRUE(mCame.empty());
  }
} // namespace
