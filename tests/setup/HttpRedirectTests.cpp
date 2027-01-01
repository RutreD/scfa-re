// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a request takes along when a server sends it on (platform/Http.h): a sign-in stays with the server it was
// meant for, on every system. And how a large body goes out.

#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "TestServer.h"
#include "platform/Http.h"
#include "platform/HttpRedirect.h"

namespace
{
  using scfa::setup::test::Request;
  using scfa::setup::test::Response;
  using scfa::setup::test::TestServer;

  constexpr char kHeaders[] =
    "Accept: application/json\r\nAuthorization: Bearer secret\r\nCookie: a=b\r\nX-Download-Key: secret\r\n";

  /**
   * The requests a server got.
   */
  struct Seen
  {
    std::mutex lock;
    std::vector<Request> requests;

    void Add(
      const Request& request
    )
    {
      const std::lock_guard<std::mutex> guard(lock);
      requests.push_back(request);
    }
  };

  /**
   * Sends everything on to `to`.
   */
  TestServer::Handler SendOn(
    const std::string& to,
    const int status
  )
  {
    return [to, status](const Request&) {
      Response answer;
      answer.status = status;
      answer.headers = "Location: " + to + "\r\n";
      return answer;
    };
  }
} // namespace

TEST(
  HttpRedirect,
  KeepsTheSignInFromAnotherServer
)
{
  for (const bool stream : {false, true}) {
    Seen seen;
    TestServer other([&](const Request& request) {
      seen.Add(request);
      return Response{200, "hello"};
    });
    TestServer first(SendOn(other.Url() + "/file", 302));
    platform::http::Call call;
    call.url = first.Url() + "/start";
    call.headers = kHeaders;
    if (stream) {
      platform::http::Stream answer;
      const auto status = answer.Open(call);
      ASSERT_TRUE(status) << status.error();
      EXPECT_EQ(*status, 200);
    } else {
      long status = 0;
      std::string body;
      const auto sent = platform::http::Request(call, status, body);
      ASSERT_TRUE(sent) << sent.error();
      EXPECT_EQ(status, 200);
      EXPECT_EQ(body, "hello");
    }
    ASSERT_EQ(seen.requests.size(), 1u) << stream;
    EXPECT_EQ(seen.requests[0].path, "/file");
    EXPECT_EQ(seen.requests[0].Header("authorization"), "") << stream;
    EXPECT_EQ(seen.requests[0].Header("cookie"), "") << stream;
    EXPECT_EQ(seen.requests[0].Header("x-download-key"), "") << stream;
    EXPECT_EQ(seen.requests[0].Header("accept"), "application/json") << stream;
  }
}

TEST(
  HttpRedirect,
  TheSameServerStillGetsIt
)
{
  Seen seen;
  TestServer server([&](const Request& request) {
    if (request.path == "/start") {
      return Response{302, "", "Location: /file\r\n"};
    }
    seen.Add(request);
    return Response{200, "hello"};
  });
  platform::http::Call call;
  call.url = server.Url() + "/start";
  call.headers = kHeaders;
  long status = 0;
  std::string body;
  const auto sent = platform::http::Request(call, status, body);
  ASSERT_TRUE(sent) << sent.error();
  EXPECT_EQ(body, "hello");
  ASSERT_EQ(seen.requests.size(), 1u);
  EXPECT_EQ(seen.requests[0].Header("authorization"), "Bearer secret");
}

/**
 * A sign-in's POST holds the refresh token: no other server gets it.
 */
TEST(
  HttpRedirect,
  ABodyNeverGoesToAnotherServer
)
{
  for (const int status : {301, 302, 307, 308}) {
    Seen seen;
    TestServer other([&](const Request& request) {
      seen.Add(request);
      return Response{200, "hello"};
    });
    TestServer first(SendOn(other.Url() + "/token", status));
    platform::http::Call call;
    call.method = "POST";
    call.url = first.Url() + "/token";
    call.headers = kHeaders;
    call.body = "refresh_token=secret";
    long answered = 0;
    std::string body;
    (void)platform::http::Request(call, answered, body);
    for (const Request& request : seen.requests) {
      EXPECT_EQ(request.body.find("secret"), std::string::npos) << status;
      EXPECT_EQ(request.Header("authorization"), "") << status;
    }
  }
}

TEST(
  HttpRedirect,
  HeadersForOtherServer
)
{
  EXPECT_EQ(platform::http::HeadersForOtherServer(kHeaders), "Accept: application/json\r\n");
  EXPECT_EQ(
    platform::http::HeadersForOtherServer("RANGE: bytes=5-\r\nauthorization: x\r\nIf-Range: \"e\""),
    "RANGE: bytes=5-\r\nIf-Range: \"e\"\r\n"
  );
  EXPECT_EQ(platform::http::HeadersForOtherServer(""), "");
}

/**
 * A caller that may give a large upload up (Call::stop, the launcher's bug report) sends the same bytes, in pieces.
 */
TEST(
  HttpBody,
  ALargeOneArrivesWholeOrIsGivenUp
)
{
  Seen seen;
  TestServer server([&](const Request& request) {
    seen.Add(request);
    return Response{201, "stored"};
  });
  platform::http::Call call;
  call.method = "POST";
  call.url = server.Url() + "/dumps";
  while (call.body.size() < (3u << 20) + 7u) {
    call.body += std::to_string(call.body.size()) + ",";
  }
  std::atomic<bool> stop{false};
  call.stop = &stop;
  long status = 0;
  std::string body;
  const auto sent = platform::http::Request(call, status, body);
  ASSERT_TRUE(sent) << sent.error();
  EXPECT_EQ(status, 201);
  EXPECT_EQ(body, "stored");
  ASSERT_EQ(seen.requests.size(), 1u);
  EXPECT_TRUE(seen.requests[0].body == call.body) << seen.requests[0].body.size() << " of " << call.body.size();

  stop = true;
  EXPECT_FALSE(platform::http::Request(call, status, body));
  EXPECT_EQ(status, 0);
}
