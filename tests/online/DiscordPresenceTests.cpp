// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The launcher's Discord status (src/online/DiscordPresence.h, issue #561): the frames and commands it writes, the
// join secret FAF's Java client also reads, and whole sessions with a stand-in Discord app on a local pipe or socket
// (src/platform/LocalSocket.h).

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "online/DiscordPresence.h"
#include "online/Json.h"
#include "platform/LocalSocket.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

namespace
{
  using scfa::online::DiscordActivity;
  using scfa::online::DiscordPresence;
  using scfa::online::JsonNode;
  using namespace std::chrono_literals;

  JsonNode Parse(
    const std::string& text
  )
  {
    auto parsed = scfa::online::ParseJson(text);
    EXPECT_TRUE(parsed.has_value()) << text;
    return parsed ? *parsed : JsonNode{};
  }

  /**
   * A local address no other test run uses.
   */
  std::string TestAddress()
  {
    static std::atomic<int> counter{0};
    const std::string name =
      "scfa-discord-test-" + std::to_string(platform::process::CurrentProcessId()) + "-" + std::to_string(++counter);
#if SCFA_PLATFORM_WINDOWS
    return "\\\\?\\pipe\\" + name;
#else
    return "/tmp/" + name;
#endif
  }

  struct Frame
  {
    std::uint32_t opcode = 0;
    std::string body;
    JsonNode json;
  };

  /**
   * The Discord app's side: takes the client's connection, reads its frames, answers.
   */
  class FakeDiscord
  {
  public:
    explicit FakeDiscord(
      std::string address
    )
      : address_(std::move(address))
    {
      auto listener = platform::local::Listen(address_);
      EXPECT_TRUE(listener.has_value()) << (listener ? "" : listener.error());
      if (listener) {
        listener_ = std::move(*listener);
      }
    }

    [[nodiscard]] const std::string& Address() const
    {
      return address_;
    }

    bool Accept(
      const std::chrono::milliseconds wait = 5s
    )
    {
      buffer_.clear();
      auto client = listener_->Accept(wait);
      if (!client || !*client) {
        return false;
      }
      stream_ = std::move(*client);
      return true;
    }

    void Drop()
    {
      stream_.reset();
    }

    std::optional<Frame> Read(
      const std::chrono::milliseconds wait = 5s
    )
    {
      const auto until = std::chrono::steady_clock::now() + wait;
      for (;;) {
        if (buffer_.size() >= 8) {
          const auto u32 = [this](const std::size_t at) {
            std::uint32_t value = 0;
            for (int i = 3; i >= 0; --i) {
              value = (value << 8) | static_cast<unsigned char>(buffer_[at + static_cast<std::size_t>(i)]);
            }
            return value;
          };
          const std::uint32_t length = u32(4);
          if (buffer_.size() >= 8 + length) {
            Frame frame;
            frame.opcode = u32(0);
            frame.body = buffer_.substr(8, length);
            buffer_.erase(0, 8 + length);
            if (auto parsed = scfa::online::ParseJson(frame.body)) {
              frame.json = *parsed;
            }
            return frame;
          }
        }
        if (std::chrono::steady_clock::now() >= until || !stream_) {
          return std::nullopt;
        }
        char chunk[4096];
        const auto got = stream_->Read(chunk, sizeof(chunk), 50ms);
        if (!got) {
          return std::nullopt;
        }
        buffer_.append(chunk, *got);
      }
    }

    /**
     * The next frame whose cmd is `cmd`, skipping others.
     */
    std::optional<Frame> ReadCommand(
      const std::string& cmd,
      const std::chrono::milliseconds wait = 5s
    )
    {
      const auto until = std::chrono::steady_clock::now() + wait;
      while (std::chrono::steady_clock::now() < until) {
        auto frame =
          Read(std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()));
        if (!frame) {
          return std::nullopt;
        }
        if (frame->json.String("cmd") == cmd) {
          return frame;
        }
      }
      return std::nullopt;
    }

    void Send(
      const std::uint32_t opcode,
      const std::string& json
    )
    {
      const std::string frame = scfa::online::DiscordFrame(opcode, json);
      ASSERT_TRUE(stream_->Write(frame.data(), frame.size()).has_value());
    }

    /**
     * Bytes as they are, e.g. a frame header that lies about its length.
     */
    void SendRaw(
      const std::string& bytes
    )
    {
      ASSERT_TRUE(stream_->Write(bytes.data(), bytes.size()).has_value());
    }

    void SendReady()
    {
      Send(
        1,
        R"({"cmd":"DISPATCH","evt":"READY","data":{"v":1,"user":{"id":"7","username":"tester","global_name":"Tester"}}})"
      );
    }

    /**
     * Reads the handshake and answers READY.
     */
    void Greet(
      const std::string& applicationId
    )
    {
      ASSERT_TRUE(Accept());
      const auto hello = Read();
      ASSERT_TRUE(hello.has_value());
      EXPECT_EQ(hello->opcode, 0u);
      EXPECT_EQ(hello->json.String("v"), "1");
      EXPECT_EQ(hello->json.String("client_id"), applicationId);
      SendReady();
    }

  private:
    std::string address_;
    std::unique_ptr<platform::local::Listener> listener_;
    std::unique_ptr<platform::local::Stream> stream_;
    std::string buffer_;
  };

  template <typename Predicate>
  bool WaitUntil(
    Predicate predicate,
    const std::chrono::milliseconds wait = 5s
  )
  {
    const auto until = std::chrono::steady_clock::now() + wait;
    while (std::chrono::steady_clock::now() < until) {
      if (predicate()) {
        return true;
      }
      std::this_thread::sleep_for(10ms);
    }
    return predicate();
  }

  DiscordActivity SampleActivity()
  {
    DiscordActivity activity;
    activity.state = "Hosting";
    activity.details = "faf | Friday night 4v4";
    activity.startTime = 1765400000;
    activity.largeImage = "faf_logo_big";
    activity.smallImage = "faf_logo_small";
    activity.partyId = "21345678";
    activity.partySize = 3;
    activity.partyMax = 8;
    activity.joinSecret = scfa::online::DiscordJoinSecret("21345678");
    return activity;
  }
} // namespace

TEST(
  DiscordPresence,
  FrameIsOpcodeLengthThenBody
)
{
  const std::string frame = scfa::online::DiscordFrame(1, "{}");
  ASSERT_EQ(frame.size(), 10u);
  EXPECT_EQ(frame, std::string("\x01\x00\x00\x00\x02\x00\x00\x00{}", 10));
  const std::string longer = scfa::online::DiscordFrame(3, std::string(0x0102, 'x'));
  EXPECT_EQ(longer.substr(0, 8), std::string("\x03\x00\x00\x00\x02\x01\x00\x00", 8));
}

TEST(
  DiscordPresence,
  ActivityCommandHasDiscordsFields
)
{
  const JsonNode command = Parse(scfa::online::DiscordActivityCommand(SampleActivity(), 4242, "9"));
  EXPECT_EQ(command.String("cmd"), "SET_ACTIVITY");
  EXPECT_EQ(command.String("nonce"), "9");
  const JsonNode* const args = command.Get("args");
  ASSERT_NE(args, nullptr);
  EXPECT_EQ(args->String("pid"), "4242");
  const JsonNode* const activity = args->Get("activity");
  ASSERT_NE(activity, nullptr);
  EXPECT_EQ(activity->String("state"), "Hosting");
  EXPECT_EQ(activity->String("details"), "faf | Friday night 4v4");
  ASSERT_NE(activity->Get("timestamps"), nullptr);
  EXPECT_EQ(activity->Get("timestamps")->String("start"), "1765400000");
  ASSERT_NE(activity->Get("assets"), nullptr);
  EXPECT_EQ(activity->Get("assets")->String("large_image"), "faf_logo_big");
  EXPECT_EQ(activity->Get("assets")->String("small_image"), "faf_logo_small");
  EXPECT_EQ(activity->Get("assets")->Get("large_text"), nullptr);
  const JsonNode* const party = activity->Get("party");
  ASSERT_NE(party, nullptr);
  EXPECT_EQ(party->String("id"), "21345678");
  const JsonNode* const size = party->Get("size");
  ASSERT_NE(size, nullptr);
  ASSERT_EQ(size->items.size(), 2u);
  EXPECT_EQ(size->items[0].text, "3");
  EXPECT_EQ(size->items[1].text, "8");
  ASSERT_NE(activity->Get("secrets"), nullptr);
  EXPECT_EQ(activity->Get("secrets")->String("join"), R"({"gameId":21345678})");
  ASSERT_NE(activity->Get("instance"), nullptr);
  EXPECT_FALSE(activity->Bool("instance"));
}

TEST(
  DiscordPresence,
  ClearingSendsOnlyThePid
)
{
  const JsonNode command = Parse(scfa::online::DiscordActivityCommand(std::nullopt, 17, "1"));
  const JsonNode* const args = command.Get("args");
  ASSERT_NE(args, nullptr);
  EXPECT_EQ(args->String("pid"), "17");
  EXPECT_EQ(args->Get("activity"), nullptr);
}

TEST(
  DiscordPresence,
  ActivityKeepsWithinDiscordsLimits
)
{
  DiscordActivity activity;
  activity.state = "x";                                          // under 2 characters: left out
  activity.details = std::string(126, 'a') + "\xC3\xA9\xC3\xA9"; // 130 bytes; cut back to a whole character
  activity.partySize = 9;                                        // no party id: no party at all
  activity.partyMax = 8;
  activity.joinSecret = "s";
  JsonNode command = Parse(scfa::online::DiscordActivityCommand(activity, 1, "1"));
  const JsonNode* body = command.Get("args")->Get("activity");
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(body->Get("state"), nullptr);
  EXPECT_EQ(body->String("details"), std::string(126, 'a') + "\xC3\xA9");
  EXPECT_EQ(body->Get("party"), nullptr);
  EXPECT_EQ(body->Get("secrets"), nullptr); // Discord refuses a join secret without a party
  EXPECT_EQ(body->Get("timestamps"), nullptr);

  activity.partyId = "5";
  command = Parse(scfa::online::DiscordActivityCommand(activity, 1, "1"));
  body = command.Get("args")->Get("activity");
  const JsonNode* const size = body->Get("party")->Get("size");
  ASSERT_NE(size, nullptr);
  EXPECT_EQ(size->items[0].text, "8"); // never more players than seats
  EXPECT_EQ(size->items[1].text, "8");
}

TEST(
  DiscordPresence,
  JoinSecretIsTheJavaClients
)
{
  EXPECT_EQ(scfa::online::DiscordJoinSecret("123"), R"({"gameId":123})");
  EXPECT_EQ(scfa::online::DiscordJoinSecret(""), "");
  EXPECT_EQ(scfa::online::DiscordJoinSecret("12a"), "");
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId":123})"), std::optional<std::string>("123"));
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId": 22000111 })"), std::optional<std::string>("22000111"));
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId":"123"})"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId":-4})"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId":1.5})"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame("{}"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame("not json"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId":{"id":123}})"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame(R"({"gameId":[123]})"), std::nullopt);
  EXPECT_EQ(scfa::online::DiscordJoinGame("[123]"), std::nullopt);
}

TEST(
  DiscordPresence,
  WhatAnotherProgramOnThePipeSendsCantHurt
)
{
  // Anything on this computer can open discord-ipc-N: lies about a frame's length, frames that aren't JSON and a flood
  // of Join clicks end in a new connection or are dropped, never in a big allocation or a long queue.
  FakeDiscord discord(TestAddress());
  DiscordPresence presence("1234", {discord.Address()});
  presence.SetAcceptJoins(true);
  presence.Start();
  discord.Greet("1234");
  ASSERT_TRUE(WaitUntil([&] {
    return presence.GetState() == DiscordPresence::State::Connected;
  }));

  // A header claiming 256 MB: the client hangs up and comes back.
  discord.SendRaw(std::string("\x01\x00\x00\x00\x00\x00\x00\x10", 8));
  discord.Greet("1234");

  // A frame that isn't JSON: the same.
  discord.Send(1, "this is not json");
  discord.Greet("1234");

  // A join request without a user: nobody to answer.
  discord.Send(1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN_REQUEST","data":{}})");
  EXPECT_FALSE(discord.ReadCommand("SEND_ACTIVITY_JOIN_INVITE", 500ms).has_value());

  // 50 Join clicks at once: 8 are kept until the game takes them. The ping after them is answered once all 50 were
  // read, as frames are handled in order.
  for (int i = 0; i < 50; ++i) {
    discord.Send(1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN","data":{"secret":"{\"gameId\":5}"}})");
  }
  discord.Send(3, R"({"after":"clicks"})");
  bool ponged = false;
  for (int i = 0; i < 10 && !ponged; ++i) {
    const auto frame = discord.Read();
    ASSERT_TRUE(frame.has_value());
    ponged = frame->opcode == 4u;
  }
  ASSERT_TRUE(ponged);
  EXPECT_EQ(presence.TakeJoinSecrets().size(), 8u);
  EXPECT_EQ(presence.GetState(), DiscordPresence::State::Connected);
  presence.Stop();
}

TEST(
  DiscordPresence,
  DefaultAddressesAreDiscordsTen
)
{
  const auto addresses = scfa::online::DiscordAddresses();
  ASSERT_GE(addresses.size(), 10u);
#if SCFA_PLATFORM_WINDOWS
  EXPECT_EQ(addresses.front(), "\\\\?\\pipe\\discord-ipc-0");
  EXPECT_EQ(addresses[9], "\\\\?\\pipe\\discord-ipc-9");
#else
  EXPECT_TRUE(addresses.front().ends_with("/discord-ipc-0")) << addresses.front();
  EXPECT_TRUE(addresses[9].ends_with("/discord-ipc-9")) << addresses[9];
#endif
}

TEST(
  DiscordPresence,
  WholeSessionWithAStandInDiscord
)
{
  FakeDiscord discord(TestAddress());
  DiscordPresence presence("1234", {discord.Address()});
  presence.SetActivity(SampleActivity());
  presence.Start();
  discord.Greet("1234");

  // The activity first, at once after READY.
  auto set = discord.ReadCommand("SET_ACTIVITY");
  ASSERT_TRUE(set.has_value());
  EXPECT_EQ(set->json.Get("args")->String("pid"), std::to_string(platform::process::CurrentProcessId()));
  EXPECT_EQ(set->json.Get("args")->Get("activity")->String("details"), "faf | Friday night 4v4");
  EXPECT_TRUE(WaitUntil([&] {
    return presence.GetState() == DiscordPresence::State::Connected;
  }));
  EXPECT_EQ(presence.UserName(), "Tester");

  // Joins on: both join events are asked for.
  presence.SetAcceptJoins(true);
  auto first = discord.ReadCommand("SUBSCRIBE");
  auto second = discord.ReadCommand("SUBSCRIBE");
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(first->json.String("evt"), "ACTIVITY_JOIN");
  EXPECT_EQ(second->json.String("evt"), "ACTIVITY_JOIN_REQUEST");

  // A friend clicked Join: the secret comes out once.
  discord.Send(1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN","data":{"secret":"{\"gameId\":21345678}"}})");
  std::vector<std::string> joins;
  EXPECT_TRUE(WaitUntil([&] {
    for (auto& secret : presence.TakeJoinSecrets()) {
      joins.push_back(secret);
    }
    return !joins.empty();
  }));
  ASSERT_EQ(joins.size(), 1u);
  EXPECT_EQ(scfa::online::DiscordJoinGame(joins[0]), std::optional<std::string>("21345678"));
  EXPECT_TRUE(presence.TakeJoinSecrets().empty());

  // A friend asked to join: let in.
  discord.Send(
    1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN_REQUEST","data":{"user":{"id":"99","username":"friend"}}})"
  );
  auto invite = discord.ReadCommand("SEND_ACTIVITY_JOIN_INVITE");
  ASSERT_TRUE(invite.has_value());
  EXPECT_EQ(invite->json.Get("args")->String("user_id"), "99");

  // Ping is answered with the same body.
  discord.Send(3, R"({"ping":1})");
  auto pong = discord.Read();
  ASSERT_TRUE(pong.has_value());
  EXPECT_EQ(pong->opcode, 4u);
  EXPECT_EQ(pong->body, R"({"ping":1})");

  // A changed activity goes out (after the 4 s gap between updates).
  DiscordActivity playing = SampleActivity();
  playing.state = "Playing";
  playing.joinSecret.clear();
  presence.SetActivity(playing);
  auto update = discord.ReadCommand("SET_ACTIVITY", 8s);
  ASSERT_TRUE(update.has_value());
  EXPECT_EQ(update->json.Get("args")->Get("activity")->String("state"), "Playing");
  EXPECT_EQ(update->json.Get("args")->Get("activity")->Get("secrets"), nullptr);

  // Stopping clears what the player shows.
  std::thread stopper([&] {
    presence.Stop();
  });
  auto cleared = discord.ReadCommand("SET_ACTIVITY", 8s);
  stopper.join();
  ASSERT_TRUE(cleared.has_value());
  EXPECT_EQ(cleared->json.Get("args")->Get("activity"), nullptr);
  EXPECT_EQ(presence.GetState(), DiscordPresence::State::Off);
}

TEST(
  DiscordPresence,
  ChangesWaitForDiscordsGapAndOnlyTheLatestGoesOut
)
{
  // Discord takes 5 activity updates in 20 s: after one went out, the next waits 4 s, and changes made meanwhile go
  // out as one, the latest.
  FakeDiscord discord(TestAddress());
  DiscordPresence presence("1234", {discord.Address()});
  presence.SetActivity(SampleActivity());
  presence.Start();
  discord.Greet("1234");
  auto first = discord.ReadCommand("SET_ACTIVITY");
  ASSERT_TRUE(first.has_value());
  const auto firstAt = std::chrono::steady_clock::now();

  DiscordActivity waiting = SampleActivity();
  waiting.state = "Waiting";
  presence.SetActivity(waiting);
  DiscordActivity playing = SampleActivity();
  playing.state = "Playing";
  presence.SetActivity(playing);

  EXPECT_FALSE(discord.ReadCommand("SET_ACTIVITY", 2500ms).has_value());
  auto next = discord.ReadCommand("SET_ACTIVITY", 6s);
  ASSERT_TRUE(next.has_value());
  EXPECT_GE(std::chrono::steady_clock::now() - firstAt, 3500ms);
  EXPECT_EQ(next->json.Get("args")->Get("activity")->String("state"), "Playing");
  presence.Stop();
}

TEST(
  DiscordPresence,
  JoinsOffTurnsAsksDownAndDropsClicks
)
{
  FakeDiscord discord(TestAddress());
  DiscordPresence presence("1234", {discord.Address()});
  presence.SetAcceptJoins(false);
  presence.Start();
  discord.Greet("1234");
  ASSERT_TRUE(WaitUntil([&] {
    return presence.GetState() == DiscordPresence::State::Connected;
  }));

  discord.Send(1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN_REQUEST","data":{"user":{"id":"5","username":"x"}}})");
  auto refused = discord.ReadCommand("CLOSE_ACTIVITY_JOIN_REQUEST");
  ASSERT_TRUE(refused.has_value());
  EXPECT_EQ(refused->json.Get("args")->String("user_id"), "5");

  discord.Send(1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN","data":{"secret":"{\"gameId\":1}"}})");
  std::this_thread::sleep_for(300ms);
  EXPECT_TRUE(presence.TakeJoinSecrets().empty());
  presence.Stop();
}

TEST(
  DiscordPresence,
  ComesBackAfterDiscordRestartsAndShowsTheGameAgain
)
{
  FakeDiscord discord(TestAddress());
  DiscordPresence presence("1234", {discord.Address()});
  presence.SetActivity(SampleActivity());
  presence.Start();
  discord.Greet("1234");
  ASSERT_TRUE(discord.ReadCommand("SET_ACTIVITY").has_value());

  // Discord quits: the connection drops, and the client tries again on its own.
  discord.Drop();
  EXPECT_TRUE(WaitUntil([&] {
    return presence.GetState() == DiscordPresence::State::Looking;
  }));
  discord.Greet("1234");
  auto again = discord.ReadCommand("SET_ACTIVITY");
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(again->json.Get("args")->Get("activity")->String("state"), "Hosting");
  presence.Stop();
}

TEST(
  DiscordPresence,
  CloseFromDiscordEndsTheConnection
)
{
  FakeDiscord discord(TestAddress());
  DiscordPresence presence("1234", {discord.Address()});
  presence.Start();
  discord.Greet("1234");
  ASSERT_TRUE(WaitUntil([&] {
    return presence.GetState() == DiscordPresence::State::Connected;
  }));
  discord.Send(2, R"({"code":4000,"message":"Invalid Client ID"})");
  EXPECT_TRUE(WaitUntil([&] {
    return presence.GetState() == DiscordPresence::State::Looking;
  }));
  presence.Stop();
}

TEST(
  DiscordPresence,
  NoDiscordCostsNothingAndStopsAtOnce
)
{
  DiscordPresence presence("1234", {TestAddress()});
  presence.SetActivity(SampleActivity());
  presence.Start();
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(presence.GetState(), DiscordPresence::State::Looking);
  const auto before = std::chrono::steady_clock::now();
  presence.Stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, 1s);
  EXPECT_EQ(presence.GetState(), DiscordPresence::State::Off);
}

TEST(
  LocalSocket,
  StreamCarriesBytesBothWaysAndSeesTheCloseOfTheOtherSide
)
{
  const std::string address = TestAddress();
  auto listener = platform::local::Listen(address);
  ASSERT_TRUE(listener.has_value()) << listener.error();
  auto client = platform::local::Connect(address);
  ASSERT_TRUE(client.has_value()) << client.error();
  auto server = (*listener)->Accept(2s);
  ASSERT_TRUE(server.has_value()) << server.error();
  ASSERT_TRUE(*server);

  char buffer[64] = {};
  auto nothing = (*client)->Read(buffer, sizeof(buffer), 50ms);
  ASSERT_TRUE(nothing.has_value());
  EXPECT_EQ(*nothing, 0u);

  ASSERT_TRUE((*client)->Write("hello", 5).has_value());
  auto got = (*server)->Read(buffer, sizeof(buffer), 2s);
  ASSERT_TRUE(got.has_value()) << got.error();
  EXPECT_EQ(std::string(buffer, *got), "hello");

  ASSERT_TRUE((*server)->Write("back", 4).has_value());
  got = (*client)->Read(buffer, sizeof(buffer), 2s);
  ASSERT_TRUE(got.has_value()) << got.error();
  EXPECT_EQ(std::string(buffer, *got), "back");

  server->reset();
  auto closed = (*client)->Read(buffer, sizeof(buffer), 2s);
  EXPECT_FALSE(closed.has_value());
}

TEST(
  LocalSocket,
  WriteGivesUpWhenTheOtherSideStopsReading
)
{
  // A peer that accepts and never reads: the pipe or socket fills, and Write fails after about 2 s instead of holding
  // the caller (the Discord worker, which the game's main thread joins when it stops).
  const std::string address = TestAddress();
  auto listener = platform::local::Listen(address);
  ASSERT_TRUE(listener.has_value()) << listener.error();
  auto client = platform::local::Connect(address);
  ASSERT_TRUE(client.has_value()) << client.error();
  auto server = (*listener)->Accept(2s);
  ASSERT_TRUE(server.has_value()) << server.error();
  ASSERT_TRUE(*server);

  const std::string chunk(64 * 1024, 'x');
  const auto start = std::chrono::steady_clock::now();
  bool failed = false;
  for (int i = 0; i < 1024 && !failed; ++i) { // 64 MB at most, far past any pipe or socket buffer
    failed = !(*client)->Write(chunk.data(), chunk.size()).has_value();
  }
  const auto took = std::chrono::steady_clock::now() - start;
  EXPECT_TRUE(failed);
  EXPECT_LT(took, 10s);
}

TEST(
  LocalSocket,
  ConnectToNothingFails
)
{
  EXPECT_FALSE(platform::local::Connect(TestAddress()).has_value());
}
