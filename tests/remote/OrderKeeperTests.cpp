// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #721): the orders a carried player gives while its host dies, from its game
// to the game's stream (src/remote/client/OrderKeeper.h).

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "remote/client/OrderKeeper.h"

namespace
{
  using scfa::remote::client::COrderKeeper;

  /**
   * The player's game: gives orders 1, 2, 3..., and sends what the keeper lets go over a link that is up or not.
   */
  struct SPlayer
  {
    COrderKeeper keeper;
    std::vector<int> sent; // over the session there is
    bool up = true;
    int next = 1;
    double now = 0.0;
    std::uint64_t beat = 1;

    void Send()
    {
      while (const COrderKeeper::Frame* const frame = keeper.NextToSend()) {
        if (!up) {
          return;
        }
        sent.push_back(frame->front());
        keeper.OnSent();
      }
    }

    void Give(
      const int orders = 1
    )
    {
      for (int order = 0; order < orders; ++order) {
        keeper.Add({static_cast<std::uint8_t>(next++)});
        Send();
      }
    }

    COrderKeeper::SChange Session(
      const std::uint32_t session
    )
    {
      sent.clear();
      const COrderKeeper::SChange change = keeper.OnSession(session);
      Send();
      return change;
    }

    COrderKeeper::SChange OrdersIn(
      const std::uint64_t count
    )
    {
      const COrderKeeper::SChange change = keeper.OnOrdersIn(count);
      Send();
      return change;
    }

    COrderKeeper::SChange Views(
      const int views,
      const double apart = 0.1
    )
    {
      COrderKeeper::SChange all;
      for (int view = 0; view < views; ++view) {
        now += apart;
        const COrderKeeper::SChange change = keeper.OnView(beat++, now);
        all.in += change.in;
        all.lost += change.lost;
        all.again += change.again;
        Send();
      }
      return all;
    }

    void Answer(
      const int orders = 1
    )
    {
      for (int order = 0; order < orders; ++order) {
        keeper.OnAnswered(beat);
      }
    }
  };

  using Orders = std::vector<int>;

  TEST(
    OrderKeeper,
    TheNewHostGetsWhatTheOldOneDidNotPutIn
  )
  {
    SPlayer player;
    player.Views(1);
    player.OrdersIn(0);
    player.Give(4);
    EXPECT_EQ(player.sent, (Orders{1, 2, 3, 4})) << "orders go at once while there is a host";
    player.Answer(3);

    player.up = false;
    player.Give(2);
    player.Session(1);
    player.up = true;
    player.Give(1);
    EXPECT_TRUE(player.sent.empty()) << "nothing goes to the new host before it says what is in";
    EXPECT_TRUE(player.keeper.Waiting());

    // The old host answered three, and only two of them got to the other PCs before it died.
    const COrderKeeper::SChange change = player.OrdersIn(2);
    EXPECT_EQ(player.sent, (Orders{3, 4, 5, 6, 7})) << "each order that is not in goes once, in the order given";
    EXPECT_EQ(change.again, 1u) << "order 3 is answered a second time";
    EXPECT_EQ(change.in, 0u);
    EXPECT_EQ(change.lost, 0u);
    EXPECT_EQ(player.keeper.Stats().resent, 2u);
    EXPECT_EQ(player.keeper.Unanswered(), 5u);
    EXPECT_EQ(player.keeper.Next(), 7u) << "and they keep their numbers";
  }

  /**
   * A new window after a crash, in a game that has 40 orders of its player already. Its own go at once, each once, and
   * the count of the old window's takes none of them away, whether it comes before the first of them or after.
   */
  TEST(
    OrderKeeper,
    ANewWindowsOrdersGoOnWhereTheOldOnesEnded
  )
  {
    for (const bool toldFirst : {true, false}) {
      SCOPED_TRACE(::testing::Message() << "told first " << toldFirst);
      SPlayer window;
      window.beat = 900;
      window.Views(1);
      if (toldFirst) {
        window.OrdersIn(40);
      }
      window.Give(3);
      EXPECT_EQ(window.sent, (Orders{1, 2, 3}));
      if (!toldFirst) {
        window.OrdersIn(40);
      }
      EXPECT_EQ(window.sent, (Orders{1, 2, 3})) << "none goes twice";
      EXPECT_EQ(window.keeper.Unanswered(), 3u) << "and none counts as one of the old window's";
      window.Answer(3);
      window.Give(1);
      EXPECT_EQ(window.sent, (Orders{1, 2, 3, 4}));
    }
    // Its host dies with the last order: told first, the window knows which of its own are in.
    SPlayer window;
    window.beat = 900;
    window.Views(1);
    window.OrdersIn(40);
    window.Give(4);
    window.Answer(2);
    window.Session(1);
    EXPECT_TRUE(window.sent.empty());
    window.OrdersIn(43);
    EXPECT_EQ(window.sent, (Orders{4}));
  }

  TEST(
    OrderKeeper,
    AnOrderThatWentInWithoutAnAnswerDoesNotGoAgain
  )
  {
    SPlayer player;
    player.Views(1);
    player.OrdersIn(0);
    player.Give(3);
    player.Answer(1);
    player.Session(1);
    const COrderKeeper::SChange change = player.OrdersIn(3);
    EXPECT_TRUE(player.sent.empty());
    EXPECT_EQ(change.in, 2u) << "two are in the game that nobody will answer";
    EXPECT_EQ(player.keeper.Stats().alreadyIn, 2u);
    player.Give();
    EXPECT_EQ(player.sent, (Orders{4}));
  }

  TEST(
    OrderKeeper,
    ASecondChangeOfHostWorksAsTheFirst
  )
  {
    SPlayer player;
    player.Views(1);
    player.OrdersIn(0);
    player.Give(3);
    player.Session(1);
    player.OrdersIn(1);
    EXPECT_EQ(player.sent, (Orders{2, 3}));
    player.Answer(2);
    player.Give(2);
    player.Session(2);
    player.OrdersIn(3);
    EXPECT_EQ(player.sent, (Orders{4, 5}));

    // A host that is gone before it said anything changes nothing for the one after it.
    player.Give();
    player.Session(3);
    player.Give();
    player.Session(4);
    player.OrdersIn(5);
    EXPECT_EQ(player.sent, (Orders{6, 7}));
    EXPECT_EQ(player.keeper.Next(), 7u);
  }

  TEST(
    OrderKeeper,
    WithoutACountOrdersGoAsTheyAlwaysDid
  )
  {
    SPlayer player;
    player.Views(1);
    player.Give(3);
    player.Answer(1);
    const COrderKeeper::SChange change = player.Session(1);
    EXPECT_EQ(change.lost, 2u) << "what was on its way is given up, not sent a second time";
    EXPECT_FALSE(player.keeper.Waiting()) << "a server that never said a count isn't waited for";
    player.Give();
    EXPECT_EQ(player.sent, (Orders{4}));
  }

  /**
   * The interface gives its first orders as soon as it has loaded, while the game may still wait for other players.
   */
  TEST(
    OrderKeeper,
    OrdersGivenBeforeTheGameBeginsOutliveTheirHost
  )
  {
    SPlayer player;
    player.beat = 0;
    player.Views(1);
    player.Give(2);
    EXPECT_EQ(player.sent, (Orders{1, 2}));
    EXPECT_EQ(player.Session(1).lost, 0u) << "the host went before it could say a count";
    player.Give(1);
    EXPECT_TRUE(player.sent.empty());
    const COrderKeeper::SChange change = player.OrdersIn(0);
    EXPECT_EQ(change.lost, 0u);
    EXPECT_EQ(player.sent, (Orders{1, 2, 3}));
    EXPECT_EQ(player.keeper.Stats().resent, 2u);

    // The host may have begun the game before it went, which this player hasn't seen: then the count says so.
    SPlayer begun;
    begun.beat = 0;
    begun.Views(1);
    begun.Give(2);
    begun.Session(1);
    EXPECT_EQ(begun.OrdersIn(2).in, 2u);
    EXPECT_TRUE(begun.sent.empty());

    // A server that says no count: as later in the game, what was on its way is given up, and orders go on.
    SPlayer server;
    server.beat = 0;
    server.Views(1);
    server.Give(2);
    server.Session(1);
    server.Give(1);
    EXPECT_EQ(server.Views(40).lost, 2u);
    EXPECT_EQ(server.sent, (Orders{3}));
  }

  TEST(
    OrderKeeper,
    AHostThatNeverSaysIsWaitedForThreeSecondsOfViews
  )
  {
    SPlayer player;
    player.Views(1);
    player.OrdersIn(0);
    player.Give(2);
    player.Session(1);
    player.Give(1);
    player.Views(200, 0.0);
    EXPECT_TRUE(player.keeper.Waiting()) << "views that come all at once are no time";
    player.Views(1, 60.0);
    EXPECT_TRUE(player.keeper.Waiting()) << "nor is a stop of the game";
    const COrderKeeper::SChange change = player.Views(40);
    EXPECT_FALSE(player.keeper.Waiting());
    EXPECT_EQ(change.lost, 2u);
    EXPECT_EQ(player.sent, (Orders{3})) << "what was held goes then";
    EXPECT_EQ(player.keeper.Stats().waitsGivenUp, 1u);

    // The next host does say: what the one before it had is not known by number, so it isn't sent again.
    player.Session(2);
    EXPECT_TRUE(player.keeper.Waiting());
    player.Give();
    player.OrdersIn(2);
    EXPECT_EQ(player.sent, (Orders{4}));
    EXPECT_EQ(player.keeper.Next(), 3u);
  }

  TEST(
    OrderKeeper,
    AGameThatCameLateTakesTheHostsNumber
  )
  {
    SPlayer player;
    player.beat = 900;
    player.Views(1);
    player.OrdersIn(57);
    player.Give(2);
    EXPECT_EQ(player.keeper.Next(), 59u);
    player.Session(1);
    player.OrdersIn(58);
    EXPECT_EQ(player.sent, (Orders{2}));

    // One that gave orders before it was told can't number them, and gives them up when the host goes.
    SPlayer early;
    early.beat = 900;
    early.Views(1);
    early.Give(1);
    early.OrdersIn(57);
    early.Session(1);
    early.Give(1);
    early.OrdersIn(58);
    EXPECT_EQ(early.sent, (Orders{2}));
    EXPECT_EQ(early.keeper.Next(), 59u);
  }

  TEST(
    OrderKeeper,
    AnOrderTheLinkDoesNotTakeGoesLater
  )
  {
    SPlayer player;
    player.Views(1);
    player.up = false;
    player.Give(2);
    EXPECT_TRUE(player.sent.empty());
    player.up = true;
    player.Send();
    EXPECT_EQ(player.sent, (Orders{1, 2}));
  }

  TEST(
    OrderKeeper,
    OrdersAnsweredLongAgoAreNotKept
  )
  {
    SPlayer player;
    player.Views(1);
    player.OrdersIn(0);
    player.Give(50);
    player.Answer(49);
    player.Views(static_cast<int>(COrderKeeper::kBeatsKept) + 5);
    EXPECT_EQ(player.keeper.Kept(), 1u) << "only the one with no answer";
    player.Session(1);
    player.OrdersIn(49);
    EXPECT_EQ(player.sent, (Orders{50}));
  }

  TEST(
    OrderKeeper,
    ALateLobbyLinkIsStillTheGamesFirst
  )
  {
    SPlayer player;
    player.keeper.StartIn(3);
    player.Session(3);
    player.Views(1);
    player.Give(2);
    player.OrdersIn(0);
    player.Session(4);
    player.OrdersIn(1);
    EXPECT_EQ(player.sent, (Orders{2})) << "orders given from the game's start have the game's numbers";
  }
} // namespace
