// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// A launcher's handoff to the game (src/online/LauncherHandoff.h): the address and first answer it reads, and one
// whole exchange with a stand-in launcher on 127.0.0.1.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "online/LauncherHandoff.h"
#include "online/link/LinkSocket.h"

namespace
{
  namespace net = scfa::online::link;
  using scfa::online::HandoffIntent;

  scfa::online::JsonNode Parse(
    const char* const text
  )
  {
    auto parsed = scfa::online::ParseJson(text);
    EXPECT_TRUE(parsed.has_value()) << text;
    return parsed ? *parsed : scfa::online::JsonNode{};
  }

  /**
   * A stand-in launcher: listens on 127.0.0.1, takes one game, reads and writes whole lines.
   */
  class FakeLauncher
  {
  public:
    FakeLauncher()
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      port = net::LocalPort(mListener);
    }
    ~FakeLauncher()
    {
      net::CloseSocket(mGame);
      net::CloseSocket(mListener);
    }

    bool Accept()
    {
      if (net::WaitReadable(mListener, 5000) != 1) {
        return false;
      }
      mGame = ::accept(mListener, nullptr, nullptr);
      net::NoSigPipe(mGame);
      return mGame != net::kInvalidSocket;
    }

    /**
     * The next line the game sent; empty after 5 s or when it closed.
     */
    std::string Line()
    {
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < until) {
        if (const std::size_t end = mPending.find('\n'); end != std::string::npos) {
          std::string line = mPending.substr(0, end);
          mPending.erase(0, end + 1);
          return line;
        }
        if (net::WaitReadable(mGame, 100) != 1) {
          continue;
        }
        char buffer[1024];
        const int got = static_cast<int>(::recv(mGame, buffer, sizeof(buffer), 0));
        if (got <= 0) {
          return {};
        }
        mPending.append(buffer, static_cast<std::size_t>(got));
      }
      return {};
    }

    void Send(
      const std::string& line
    )
    {
      const std::string out = line + "\n";
      (void)net::SendAll(mGame, out.data(), out.size());
    }

    void Close()
    {
      net::CloseSocket(mGame);
    }

    std::uint16_t port = 0;

  private:
    net::SocketHandle mListener = net::kInvalidSocket;
    net::SocketHandle mGame = net::kInvalidSocket;
    std::string mPending;
  };
} // namespace

TEST(
  LauncherHandoff,
  TheAddressIsTheLoopbackWithAPort
)
{
  using scfa::online::ParseHandoffAddress;
  ASSERT_TRUE(ParseHandoffAddress("127.0.0.1:52114").has_value());
  EXPECT_EQ(*ParseHandoffAddress("127.0.0.1:52114"), 52114);
  EXPECT_EQ(*ParseHandoffAddress("127.0.0.1:1"), 1);
  // Never another machine: the token would leave this one.
  EXPECT_FALSE(ParseHandoffAddress("192.0.2.5:52114").has_value());
  EXPECT_FALSE(ParseHandoffAddress("localhost:52114").has_value());
  EXPECT_FALSE(ParseHandoffAddress("127.0.0.1").has_value());
  EXPECT_FALSE(ParseHandoffAddress("127.0.0.1:").has_value());
  EXPECT_FALSE(ParseHandoffAddress("127.0.0.1:0").has_value());
  EXPECT_FALSE(ParseHandoffAddress("127.0.0.1:65536").has_value());
  EXPECT_FALSE(ParseHandoffAddress("127.0.0.1:52114x").has_value());
}

TEST(
  LauncherHandoff,
  TheFirstAnswerCarriesTheTokenAndOneKindOfGame
)
{
  using scfa::online::ParseHandoffWelcome;
  const auto join =
    ParseHandoffWelcome(Parse(R"({"token":"T1","intent":{"kind":"join","game":"25001","password":"pw"}})"));
  ASSERT_TRUE(join.has_value()) << join.error();
  EXPECT_EQ(join->first, "T1");
  EXPECT_EQ(join->second.kind, HandoffIntent::Kind::Join);
  EXPECT_EQ(join->second.game, "25001");
  EXPECT_EQ(join->second.password, "pw");
  EXPECT_TRUE(join->second.files.empty());
  const auto files =
    ParseHandoffWelcome(Parse(R"({"token":"T","intent":{"kind":"join","game":"7","files":"fafbeta"}})"));
  ASSERT_TRUE(files.has_value()) << files.error();
  EXPECT_EQ(files->second.files, "fafbeta");

  const auto host = ParseHandoffWelcome(Parse(
    R"({"token":"T2","intent":{"kind":"host","title":"1v1","map":"scmp_009","mod":"faf","visibility":"friends"}})"
  ));
  ASSERT_TRUE(host.has_value()) << host.error();
  EXPECT_EQ(host->second.kind, HandoffIntent::Kind::Host);
  EXPECT_EQ(host->second.title, "1v1");
  EXPECT_EQ(host->second.map, "scmp_009");
  EXPECT_EQ(host->second.mod, "faf");
  EXPECT_EQ(host->second.visibility, "friends");
  EXPECT_FALSE(host->second.ratingMin.has_value());
  EXPECT_FALSE(host->second.enforceRating);
  const auto ranged = ParseHandoffWelcome(Parse(
    R"({"token":"T","intent":{"kind":"host","title":"x","map":"m","rating_min":800,"rating_max":1500,"enforce_rating":true}})"
  ));
  ASSERT_TRUE(ranged.has_value()) << ranged.error();
  EXPECT_EQ(ranged->second.ratingMin, 800.0);
  EXPECT_EQ(ranged->second.ratingMax, 1500.0);
  EXPECT_TRUE(ranged->second.enforceRating);

  const auto queue = ParseHandoffWelcome(Parse(R"({"token":"T3","intent":{"kind":"queue","queue":"ladder1v1"}})"));
  ASSERT_TRUE(queue.has_value()) << queue.error();
  EXPECT_EQ(queue->second.kind, HandoffIntent::Kind::Queue);
  ASSERT_EQ(queue->second.queues.size(), 1u);
  EXPECT_EQ(queue->second.queues[0], "ladder1v1");
  const auto queues =
    ParseHandoffWelcome(Parse(R"({"token":"T","intent":{"kind":"queue","queues":["ladder1v1","tmm2v2"]}})"));
  ASSERT_TRUE(queues.has_value()) << queues.error();
  ASSERT_EQ(queues->second.queues.size(), 2u);
  EXPECT_EQ(queues->second.queues[1], "tmm2v2");

  // What the game can't act on.
  for (const char* const bad : {
         R"({"intent":{"kind":"join","game":"1"}})",                   // no token
         R"({"token":"T","intent":{"kind":"join"}})",                  // no game id
         R"({"token":"T","intent":{"kind":"join","game":"12a"}})",     // not an id
         R"({"token":"T","intent":{"kind":"host","map":"scmp_009"}})", // no title
         R"({"token":"T","intent":{"kind":"host","title":"x","map":"m","visibility":"all"}})",
         R"({"token":"T","intent":{"kind":"queue"}})",                   // no queue
         R"({"token":"T","intent":{"kind":"queue","queues":[]}})",       // no queue
         R"({"token":"T","intent":{"kind":"queue","queues":["a",""]}})", // a nameless one
         R"({"token":"T","intent":{"kind":"watch","game":"1"}})",        // unknown kind
         R"({"token":"T"})",                                             // no intent
         R"({"refused":"this game was not started by the client"})",
         R"([1,2])",
       }) {
    EXPECT_FALSE(ParseHandoffWelcome(Parse(bad)).has_value()) << bad;
  }
  const auto refused = ParseHandoffWelcome(Parse(R"({"refused":"signed out"})"));
  ASSERT_FALSE(refused.has_value());
  EXPECT_NE(refused.error().find("signed out"), std::string::npos);
}

TEST(
  LauncherHandoff,
  SaysHelloWithTheNonceTakesTheGameAsksForTokensAndReports
)
{
  FakeLauncher launcher;
  ASSERT_NE(launcher.port, 0);
  std::string hello;
  std::string want;
  std::string state;
  std::atomic<bool> closed{false};
  std::thread side([&] {
    ASSERT_TRUE(launcher.Accept());
    hello = launcher.Line();
    launcher.Send(R"({"token":"FIRST","intent":{"kind":"join","game":"25001"}})");
    want = launcher.Line();
    launcher.Send(R"({"token":"SECOND"})");
    state = launcher.Line();
    while (!closed.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    launcher.Close();
  });

  scfa::online::LauncherHandoff handoff;
  const auto intent = handoff.Start(launcher.port, "n0nce", "2026.12.004", std::chrono::seconds(5));
  ASSERT_TRUE(intent.has_value()) << intent.error();
  EXPECT_EQ(intent->kind, HandoffIntent::Kind::Join);
  EXPECT_EQ(intent->game, "25001");
  EXPECT_EQ(handoff.Token(), "FIRST");
  EXPECT_TRUE(handoff.Connected());

  const auto fresh = handoff.FreshToken(std::chrono::seconds(5));
  ASSERT_TRUE(fresh.has_value()) << fresh.error();
  EXPECT_EQ(*fresh, "SECOND");
  EXPECT_EQ(handoff.Token(), "SECOND");

  handoff.Report("signed_in", "Draiget");
  closed = true;
  side.join();
  EXPECT_EQ(Parse(hello.c_str()).String("nonce"), "n0nce");
  EXPECT_EQ(Parse(hello.c_str()).String("version"), "2026.12.004");
  EXPECT_EQ(Parse(hello.c_str()).Number("hello"), 1.0);
  EXPECT_EQ(Parse(want.c_str()).String("want"), "token");
  EXPECT_EQ(Parse(state.c_str()).String("state"), "signed_in");
  EXPECT_EQ(Parse(state.c_str()).String("detail"), "Draiget");

  // The launcher went: the game sees it, and asks for nothing more.
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (handoff.Connected() && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_FALSE(handoff.Connected());
  EXPECT_FALSE(handoff.FreshToken(std::chrono::milliseconds(100)).has_value());
  handoff.Stop();
}

/**
 * The handoff that tools/handoff is tested with too (tests/samples/README.md).
 */
TEST(
  LauncherHandoff,
  TheSampleOfTheToolsIsWhatTheGameSendsAndTakes
)
{
  std::vector<std::string> fromGame;
  std::vector<std::string> fromLauncher;
  std::ifstream sample(std::string(SCFA_SAMPLES_DIR) + "/launcher-handoff.txt");
  for (std::string line; std::getline(sample, line);) {
    if (line.starts_with("> ")) {
      fromGame.push_back(line.substr(2));
    } else if (line.starts_with("< ")) {
      fromLauncher.push_back(line.substr(2));
    }
  }
  ASSERT_EQ(fromGame.size(), 3u);
  ASSERT_EQ(fromLauncher.size(), 2u);

  FakeLauncher launcher;
  ASSERT_NE(launcher.port, 0);
  std::vector<std::string> sent;
  std::thread side([&] {
    ASSERT_TRUE(launcher.Accept());
    for (const std::string& answer : fromLauncher) {
      sent.push_back(launcher.Line());
      launcher.Send(answer);
    }
    sent.push_back(launcher.Line());
  });
  scfa::online::LauncherHandoff handoff;
  const auto intent = handoff.Start(
    launcher.port,
    Parse(fromGame[0].c_str()).String("nonce"),
    Parse(fromGame[0].c_str()).String("version"),
    std::chrono::seconds(5)
  );
  const std::string first = handoff.Token();
  const auto fresh = intent ? handoff.FreshToken(std::chrono::seconds(5)) : std::unexpected(intent.error());
  handoff.Report("signed_in", "Alpha");
  if (!intent || !fresh) {
    handoff.Stop(); // the launcher's side then reads the end
  }
  side.join();
  ASSERT_TRUE(intent.has_value()) << intent.error();
  EXPECT_EQ(sent, fromGame);
  EXPECT_EQ(first, "first-token");
  EXPECT_EQ(fresh.value_or(""), "second-token");
  EXPECT_EQ(intent->kind, HandoffIntent::Kind::Host);
  EXPECT_EQ(intent->title, "1v1 no rush");
  EXPECT_EQ(intent->map, "scmp_009");
  EXPECT_EQ(intent->mod, "faf");
  EXPECT_EQ(intent->visibility, "friends");
  EXPECT_EQ(intent->password, "secret");
  EXPECT_EQ(intent->files, "fafdevelop");
}

TEST(
  LauncherHandoff,
  NoGameWithoutTheLaunchersAnswer
)
{
  {
    // Nobody listens there.
    std::uint16_t port = 0;
    {
      FakeLauncher gone;
      port = gone.port;
    }
    scfa::online::LauncherHandoff handoff;
    EXPECT_FALSE(handoff.Start(port, "n", "v", std::chrono::seconds(1)).has_value());
  }
  {
    // It refuses this game.
    FakeLauncher launcher;
    std::thread side([&] {
      ASSERT_TRUE(launcher.Accept());
      (void)launcher.Line();
      launcher.Send(R"({"refused":"the nonce doesn't match"})");
    });
    scfa::online::LauncherHandoff handoff;
    const auto intent = handoff.Start(launcher.port, "wrong", "v", std::chrono::seconds(5));
    side.join();
    ASSERT_FALSE(intent.has_value());
    EXPECT_NE(intent.error().find("the nonce doesn't match"), std::string::npos);
    EXPECT_FALSE(handoff.Connected());
  }
  {
    // It says nothing in time.
    FakeLauncher launcher;
    std::thread side([&] {
      ASSERT_TRUE(launcher.Accept());
      (void)launcher.Line();
    });
    scfa::online::LauncherHandoff handoff;
    const auto intent = handoff.Start(launcher.port, "n", "v", std::chrono::milliseconds(300));
    side.join();
    EXPECT_FALSE(intent.has_value());
  }
}
