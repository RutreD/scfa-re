// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A stream that keeps its connection for the next request (platform/Http.h, Call::keepConnection): the parts of Forged
// Alliance's files come this way from Steam's servers, thousands in a row.

#include <gtest/gtest.h>

#include <atomic>
#include <expected>
#include <mutex>
#include <string>
#include <thread>

#include "online/link/LinkSocket.h"
#include "platform/Http.h"
#include "platform/PlatformDefines.h"

namespace
{
  namespace net = scfa::online::link;

  /**
   * What the server does on each connection.
   */
  struct Habit
  {
    int answers = 1000;     ///< closes the connection after this many, without a word before
    bool chunked = false;   ///< sends the body in chunks, without its length
    int cutConnection = -1; ///< on this connection the first body breaks off halfway
    bool deaf = false;      ///< closes the connection only when the request after the last answer is there
  };

  /**
   * Answers each request with its own path, over as many requests a connection as the client sends.
   */
  class KeepingServer
  {
  public:
    explicit KeepingServer(
      const Habit habit
    )
      : mHabit(habit)
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        for (;;) {
          net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
          if (client == net::kInvalidSocket || mStopping.load()) {
            net::CloseSocket(client);
            return;
          }
          net::NoSigPipe(client);
          {
            const std::lock_guard<std::mutex> guard(mLock);
            mClient = client;
            if (mStopping) {
              ::shutdown(client, 2);
            }
          }
          const int number = connections++;
          bool stays = true;
          for (int i = 0; i < mHabit.answers && stays; ++i) {
            stays = Answer(client, number == mHabit.cutConnection);
          }
          if (mHabit.deaf && stays) {
            (void)Request(client);
          }
          const std::lock_guard<std::mutex> guard(mLock);
          mClient = net::kInvalidSocket;
          net::CloseSocket(client);
        }
      });
    }

    ~KeepingServer()
    {
      {
        // Windows keeps a finished connection open for the program's next stream, which the thread would wait out.
        const std::lock_guard<std::mutex> guard(mLock);
        mStopping = true;
        if (mClient != net::kInvalidSocket) {
          ::shutdown(mClient, 2);
        }
      }
      // A connection of its own ends the wait in accept: closing the listener doesn't on Linux.
      net::SocketHandle wake = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      const sockaddr_in address = net::MakeAddress("127.0.0.1", mPort);
      (void)::connect(wake, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
      mThread.join();
      net::CloseSocket(wake);
      net::CloseSocket(mListener);
    }

    KeepingServer(const KeepingServer&) = delete;
    KeepingServer& operator=(const KeepingServer&) = delete;

    [[nodiscard]] std::string Url() const
    {
      return "http://127.0.0.1:" + std::to_string(mPort);
    }

    std::atomic<int> connections{0};

  private:
    /**
     * The next request up to its empty line; empty when the client closed.
     */
    [[nodiscard]] static std::string Request(
      const net::SocketHandle client
    )
    {
      std::string head;
      char c = 0;
      while (!head.ends_with("\r\n\r\n")) {
        if (::recv(client, &c, 1, 0) != 1) {
          return {};
        }
        head += c;
      }
      return head;
    }

    /**
     * Whether the connection stays for another request.
     */
    [[nodiscard]] bool Answer(
      const net::SocketHandle client,
      const bool cut
    ) const
    {
      const std::string head = Request(client);
      if (head.empty()) {
        return false;
      }
      const std::size_t from = head.find(' ') + 1;
      const std::string path = head.substr(from, head.find(' ', from) - from);
      std::string text = "HTTP/1.1 200 OK\r\n";
      if (mHabit.chunked) {
        text += "Transfer-Encoding: chunked\r\n\r\n1\r\n" + path.substr(0, 1) + "\r\n";
        text += std::to_string(path.size() - 1) + "\r\n" + path.substr(1) + "\r\n0\r\n\r\n";
      } else {
        text += "Content-Length: " + std::to_string(path.size()) + "\r\n\r\n";
        text += cut ? path.substr(0, path.size() / 2) : path;
      }
      (void)net::SendAll(client, text.data(), text.size());
      return !cut;
    }

    Habit mHabit;
    net::SocketHandle mListener = net::kInvalidSocket;
    std::uint16_t mPort = 0;
    std::atomic<bool> mStopping{false};
    std::mutex mLock;
    net::SocketHandle mClient = net::kInvalidSocket; ///< the connection being served, under mLock
    std::thread mThread;
  };

  /**
   * The whole answer of `url`.
   */
  std::expected<std::string, std::string> Get(
    platform::http::Stream& stream,
    const std::string& url,
    const bool keep = true
  )
  {
    platform::http::Call call;
    call.url = url;
    call.idleTimeoutMs = 10000;
    call.keepConnection = keep;
    if (const auto status = stream.Open(call); !status) {
      return std::unexpected(status.error());
    }
    std::string body;
    for (;;) {
      auto more = stream.Read();
      if (!more || more->empty()) {
        return more ? std::expected<std::string, std::string>(body) : more;
      }
      body += *more;
    }
  }
} // namespace

TEST(
  HttpKeep,
  OneConnectionCarriesManyRequests
)
{
  for (const bool chunked : {false, true}) {
    KeepingServer server({.chunked = chunked});
    platform::http::Stream stream;
    for (const char* const path : {"/one", "/two", "/three", "/four"}) {
      const auto body = Get(stream, server.Url() + path);
      ASSERT_TRUE(body) << body.error();
      EXPECT_EQ(*body, path);
    }
    EXPECT_EQ(server.connections.load(), 1) << chunked;
  }
}

TEST(
  HttpKeep,
  OnlyWhenAsked
)
{
  KeepingServer server({});
  platform::http::Stream stream;
  for (const char* const path : {"/one", "/two", "/three"}) {
    const auto body = Get(stream, server.Url() + path, false);
    ASSERT_TRUE(body) << body.error();
    EXPECT_EQ(*body, path);
  }
#if SCFA_PLATFORM_POSIX // Windows keeps connections by itself, for all streams of the program
  EXPECT_EQ(server.connections.load(), 3);
#endif
}

/**
 * A server may close a connection nobody uses at any time: the next request finds out, and goes over a new one.
 */
TEST(
  HttpKeep,
  AClosedConnectionIsReplaced
)
{
  KeepingServer server({.answers = 2});
  platform::http::Stream stream;
  for (const char* const path : {"/one", "/two", "/three", "/four", "/five"}) {
    const auto body = Get(stream, server.Url() + path);
    ASSERT_TRUE(body) << path << ": " << body.error();
    EXPECT_EQ(*body, path);
  }
  EXPECT_EQ(server.connections.load(), 3);
}

/**
 * The server's goodbye and the next request cross on the way: the request got no answer, and goes out again.
 */
TEST(
  HttpKeep,
  ARequestThatMetAClosingConnectionGoesOutAgain
)
{
  KeepingServer server({.answers = 2, .deaf = true});
  platform::http::Stream stream;
  for (const char* const path : {"/one", "/two", "/three", "/four", "/five"}) {
    const auto body = Get(stream, server.Url() + path);
    ASSERT_TRUE(body) << path << ": " << body.error();
    EXPECT_EQ(*body, path);
  }
  EXPECT_EQ(server.connections.load(), 3);
}

/**
 * Once: a server that never answers is an error, not a loop.
 */
TEST(
  HttpKeep,
  AServerThatNeverAnswersIsAnError
)
{
  KeepingServer server({.answers = 0, .deaf = true});
  platform::http::Stream stream;
  EXPECT_FALSE(Get(stream, server.Url() + "/one"));
  EXPECT_LE(server.connections.load(), 4); // Windows itself tries a request again too
}

/**
 * The rest of an answer that broke off, or was left unread, never ends up in the next one.
 */
TEST(
  HttpKeep,
  NothingOfTheLastAnswerIsLeft
)
{
  KeepingServer server({.cutConnection = 0});
  platform::http::Stream stream;
  EXPECT_FALSE(Get(stream, server.Url() + "/cut-off"));
  auto body = Get(stream, server.Url() + "/whole");
  ASSERT_TRUE(body) << body.error();
  EXPECT_EQ(*body, "/whole");

  platform::http::Call call;
  call.url = server.Url() + "/unread";
  call.keepConnection = true;
  ASSERT_TRUE(stream.Open(call));
  body = Get(stream, server.Url() + "/next");
  ASSERT_TRUE(body) << body.error();
  EXPECT_EQ(*body, "/next");
}

TEST(
  HttpKeep,
  AnotherServerGetsItsOwn
)
{
  KeepingServer first({});
  KeepingServer second({});
  platform::http::Stream stream;
  for (KeepingServer* const server : {&first, &second, &first}) {
    const auto body = Get(stream, server->Url() + "/file");
    ASSERT_TRUE(body) << body.error();
    EXPECT_EQ(*body, "/file");
  }
#if SCFA_PLATFORM_POSIX // Windows still has the first one's
  EXPECT_EQ(first.connections.load(), 2);
#endif
  EXPECT_EQ(second.connections.load(), 1);
}
