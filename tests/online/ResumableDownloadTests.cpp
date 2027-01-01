// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's downloads after the network fails (src/update/ResumableDownload.h): a server on 127.0.0.1 that
// breaks connections off, answers 503, refuses, ignores a Range request or sends another part; a name that doesn't
// resolve; and a port where nothing listens for a while.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "update/ResumableDownload.h"
#include "online/link/LinkSocket.h"
#include "platform/Http.h"

namespace
{
  namespace net = scfa::online::link;

  /**
   * How the server answers one connection.
   */
  struct Answer
  {
    enum class Kind
    {
      Serve,      ///< the file, or the rest a Range asks for (206)
      Whole,      ///< the whole file with 200, whatever the request asked
      CutAfter,   ///< as Serve, but the connection closes after `bytes` of the body
      Status,     ///< an empty answer with `status`
      Hang,       ///< closes without an answer
      WrongRange, ///< a 206 that starts at byte 0 whatever the request asked
    };
    Kind kind = Kind::Serve;
    std::size_t bytes = 0;
    int status = 200;
  };

  /**
   * Answers one connection after another as `answers` says (the last one for every connection past them).
   */
  class FileServer
  {
  public:
    FileServer(
      std::string file,
      std::vector<Answer> answers,
      const std::uint16_t port = 0
    )
      : mFile(std::move(file))
      , mAnswers(std::move(answers))
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", port);
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        for (std::size_t index = 0;; ++index) {
          net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
          if (client == net::kInvalidSocket || mStopping.load()) {
            net::CloseSocket(client);
            return;
          }
          net::NoSigPipe(client);
          Handle(client, mAnswers[std::min(index, mAnswers.size() - 1)]);
          net::CloseSocket(client);
        }
      });
    }

    ~FileServer()
    {
      // A connection of its own ends the wait in accept: closing the listener doesn't on Linux.
      mStopping = true;
      if (mListener != net::kInvalidSocket) {
        net::SocketHandle wake = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const sockaddr_in address = net::MakeAddress("127.0.0.1", mPort);
        (void)::connect(wake, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
        if (mThread.joinable()) {
          mThread.join();
        }
        net::CloseSocket(wake);
      }
      net::CloseSocket(mListener);
      if (mThread.joinable()) {
        mThread.join();
      }
    }

    [[nodiscard]] bool Listening() const
    {
      return mListener != net::kInvalidSocket;
    }

    [[nodiscard]] std::string Url() const
    {
      return "http://127.0.0.1:" + std::to_string(mPort) + "/maps/test_map.v0001.zip";
    }

    /**
     * The Range header of each request, "" for one without.
     */
    [[nodiscard]] std::vector<std::string> Ranges()
    {
      std::lock_guard<std::mutex> guard(mLock);
      return mRanges;
    }

  private:
    void Handle(
      const net::SocketHandle client,
      const Answer& answer
    )
    {
      std::string request;
      char c = 0;
      while (request.find("\r\n\r\n") == std::string::npos && ::recv(client, &c, 1, 0) == 1) {
        request += c;
      }
      std::string range;
      std::size_t from = 0;
      if (const std::size_t at = request.find("Range: bytes="); at != std::string::npos) {
        range = request.substr(at + 13, request.find("\r\n", at) - at - 13);
        from = static_cast<std::size_t>(std::stoull(range));
      }
      {
        std::lock_guard<std::mutex> guard(mLock);
        mRanges.push_back(range);
      }
      const auto send = [&](const std::string& text) {
        (void)net::SendAll(client, text.data(), text.size());
      };
      switch (answer.kind) {
      case Answer::Kind::Hang:
        return;
      case Answer::Kind::Status:
        send("HTTP/1.1 " + std::to_string(answer.status) + " X\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        return;
      case Answer::Kind::Whole:
        send("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(mFile.size()) + "\r\nConnection: close\r\n\r\n");
        send(mFile);
        return;
      case Answer::Kind::WrongRange:
        send(
          "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 0-" + std::to_string(mFile.size() - 1) + "/" +
          std::to_string(mFile.size()) + "\r\nContent-Length: " + std::to_string(mFile.size()) +
          "\r\nConnection: close\r\n\r\n"
        );
        send(mFile);
        return;
      case Answer::Kind::Serve:
      case Answer::Kind::CutAfter: {
        const std::string rest = mFile.substr(std::min(from, mFile.size()));
        if (from > 0) {
          send(
            "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + std::to_string(from) + "-" +
            std::to_string(mFile.size() - 1) + "/" + std::to_string(mFile.size()) +
            "\r\nContent-Length: " + std::to_string(rest.size()) + "\r\nConnection: close\r\n\r\n"
          );
        } else {
          send("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(rest.size()) + "\r\nConnection: close\r\n\r\n");
        }
        send(answer.kind == Answer::Kind::CutAfter ? rest.substr(0, answer.bytes) : rest);
        if (answer.kind == Answer::Kind::CutAfter) {
          std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the bytes reach the client before the close
        }
        return;
      }
      }
    }

    std::string mFile;
    std::vector<Answer> mAnswers;
    std::mutex mLock;
    std::vector<std::string> mRanges;
    net::SocketHandle mListener = net::kInvalidSocket;
    std::uint16_t mPort = 0;
    std::atomic<bool> mStopping{false};
    std::thread mThread;
  };

  std::string TestFile(
    const std::size_t size
  )
  {
    std::string file(size, '\0');
    std::uint32_t state = 12345;
    for (char& c : file) {
      state = state * 1664525u + 1013904223u;
      c = static_cast<char>(state >> 24);
    }
    return file;
  }

  std::string ReadFile(
    const std::filesystem::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  void WriteFile(
    const std::filesystem::path& path,
    const std::string& bytes
  )
  {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << bytes;
  }

  /**
   * A part file of its own for each test, with what the watch was told.
   */
  struct Fixture
  {
    std::filesystem::path part;
    std::atomic<std::uint64_t> received{0};
    std::atomic<std::uint64_t> total{0};
    std::atomic<bool> stop{false};
    std::mutex lock;
    std::vector<std::string> waits; ///< each wait's why ("" once bytes came again)
    moho::DownloadWatch watch;
    moho::DownloadPolicy quick;

    explicit Fixture(
      const std::string& name
    )
    {
      part = std::filesystem::temp_directory_path() / "scfa_resumable_download_tests" / (name + ".part");
      moho::DOWNLOAD_DropPart(part);
      watch.received = &received;
      watch.total = &total;
      watch.stop = &stop;
      watch.waiting = [this](const std::string& why, std::chrono::steady_clock::time_point) {
        std::lock_guard<std::mutex> guard(lock);
        waits.push_back(why);
      };
      quick.firstWait = std::chrono::milliseconds(50);
      quick.longestWait = std::chrono::milliseconds(200);
      quick.idleTimeoutMs = 3000;
    }

    ~Fixture()
    {
      moho::DOWNLOAD_DropPart(part);
    }

    std::expected<void, std::string> Run(
      const std::string& url,
      const std::string& identity = "md5 test"
    )
    {
      platform::http::Call call;
      call.url = url;
      return moho::DOWNLOAD_ToPart(call, part, identity, watch, quick);
    }
  };
} // namespace

TEST(
  ResumableDownload,
  AConnectionThatBreaksOffGoesOnFromWhereItStopped
)
{
  const std::string file = TestFile(300000);
  FileServer server(file, {{Answer::Kind::CutAfter, 100000}, {Answer::Kind::CutAfter, 50000}, {Answer::Kind::Serve}});
  ASSERT_TRUE(server.Listening());
  Fixture fixture("cut");
  const auto got = fixture.Run(server.Url());
  ASSERT_TRUE(got) << got.error();
  EXPECT_TRUE(ReadFile(fixture.part) == file);
  // Each try asked only for the rest.
  EXPECT_EQ(server.Ranges(), (std::vector<std::string>{"", "100000-", "150000-"}));
  EXPECT_EQ(fixture.received.load(), file.size());
  EXPECT_EQ(fixture.total.load(), file.size());
  ASSERT_EQ(fixture.waits.size(), 4u); // a wait after each break, and "going on" once bytes came again
  EXPECT_FALSE(fixture.waits[0].empty());
  EXPECT_TRUE(fixture.waits[1].empty());
}

TEST(
  ResumableDownload,
  ABusyServerOrAnAnswerThatNeverCameIsTriedAgain
)
{
  const std::string file = TestFile(20000);
  FileServer server(file, {{Answer::Kind::Status, 0, 503}, {Answer::Kind::Hang}, {Answer::Kind::Serve}});
  ASSERT_TRUE(server.Listening());
  Fixture fixture("busy");
  const auto got = fixture.Run(server.Url());
  ASSERT_TRUE(got) << got.error();
  EXPECT_TRUE(ReadFile(fixture.part) == file);
  ASSERT_GE(fixture.waits.size(), 1u);
  EXPECT_NE(fixture.waits[0].find("503"), std::string::npos) << fixture.waits[0];
}

TEST(
  ResumableDownload,
  ANameThatDoesntResolveIsTriedAgainAndThePartStays
)
{
  Fixture fixture("dns");
  WriteFile(fixture.part, "what came before");
  WriteFile(std::filesystem::path(fixture.part.string() + ".id"), "md5 test");
  fixture.quick.quietTries = 3;
  // RFC 6761: no name under .invalid resolves.
  const auto got = fixture.Run("http://scfa-resumable-download-test.invalid/maps/x.zip");
  ASSERT_FALSE(got);
  EXPECT_NE(got.error().find("gave up after 3 tries"), std::string::npos) << got.error();
  ASSERT_EQ(fixture.waits.size(), 2u); // between the three tries
  const std::string& why = fixture.waits[0];
  EXPECT_TRUE(why.find("DNS") != std::string::npos || why.find("can't find") != std::string::npos) << why;
  EXPECT_EQ(ReadFile(fixture.part), "what came before");
}

TEST(
  ResumableDownload,
  APortWithNothingListeningIsTriedUntilItAnswers
)
{
  const std::string file = TestFile(40000);
  std::uint16_t port = 0;
  {
    (void)net::SocketsInit();
    net::SocketHandle probe = net::ListenTcp("127.0.0.1", 0);
    port = net::LocalPort(probe);
    net::CloseSocket(probe);
  }
  Fixture fixture("refused");
  fixture.quick.quietTries = 30;
  std::expected<void, std::string> got = std::unexpected(std::string("not run"));
  std::thread download([&] {
    got = fixture.Run("http://127.0.0.1:" + std::to_string(port) + "/maps/test_map.v0001.zip");
  });
  // The port opens once the download has been refused and waits to try again. Not after a fixed time: on Windows a
  // connection to a closed local port is refused only after its SYN was tried again for about 2 s, so a download
  // started 1.5 s before the port opened got through on its first try and never waited.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  bool waited = false;
  while (!waited && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::lock_guard<std::mutex> guard(fixture.lock);
    waited = !fixture.waits.empty();
  }
  FileServer server(file, {{Answer::Kind::Serve}}, port);
  ASSERT_TRUE(server.Listening());
  download.join();
  ASSERT_TRUE(got) << got.error();
  EXPECT_TRUE(ReadFile(fixture.part) == file);
  EXPECT_TRUE(waited) << "the download never waited for the closed port";
}

TEST(
  ResumableDownload,
  AServerThatIgnoresTheRangeStartsThePartOver
)
{
  const std::string file = TestFile(30000);
  FileServer server(file, {{Answer::Kind::Whole}});
  ASSERT_TRUE(server.Listening());
  Fixture fixture("whole");
  WriteFile(fixture.part, std::string(1000, 'x'));
  WriteFile(std::filesystem::path(fixture.part.string() + ".id"), "md5 test");
  const auto got = fixture.Run(server.Url());
  ASSERT_TRUE(got) << got.error();
  EXPECT_TRUE(ReadFile(fixture.part) == file);
  EXPECT_EQ(server.Ranges(), (std::vector<std::string>{"1000-"}));
}

TEST(
  ResumableDownload,
  AnotherPartThanAskedForStartsOver
)
{
  const std::string file = TestFile(30000);
  FileServer server(file, {{Answer::Kind::WrongRange}, {Answer::Kind::Serve}});
  ASSERT_TRUE(server.Listening());
  Fixture fixture("wrongrange");
  WriteFile(fixture.part, file.substr(0, 5000));
  WriteFile(std::filesystem::path(fixture.part.string() + ".id"), "md5 test");
  const auto got = fixture.Run(server.Url());
  ASSERT_TRUE(got) << got.error();
  EXPECT_TRUE(ReadFile(fixture.part) == file);
  EXPECT_EQ(server.Ranges(), (std::vector<std::string>{"5000-", ""}));
}

TEST(
  ResumableDownload,
  APartOfAnotherFileIsNoStart
)
{
  const std::string file = TestFile(30000);
  FileServer server(file, {{Answer::Kind::Serve}});
  ASSERT_TRUE(server.Listening());
  Fixture fixture("identity");
  WriteFile(fixture.part, std::string(7000, 'y'));
  WriteFile(std::filesystem::path(fixture.part.string() + ".id"), "md5 an-older-version");
  const auto got = fixture.Run(server.Url(), "md5 this-version");
  ASSERT_TRUE(got) << got.error();
  EXPECT_TRUE(ReadFile(fixture.part) == file);
  EXPECT_EQ(server.Ranges(), (std::vector<std::string>{""}));
}

TEST(
  ResumableDownload,
  ARefusalEndsAtOnceAndKeepsThePart
)
{
  FileServer server(TestFile(100), {{Answer::Kind::Status, 0, 403}});
  ASSERT_TRUE(server.Listening());
  Fixture fixture("refusal");
  WriteFile(fixture.part, "kept");
  WriteFile(std::filesystem::path(fixture.part.string() + ".id"), "md5 test");
  const auto got = fixture.Run(server.Url());
  ASSERT_FALSE(got);
  EXPECT_EQ(got.error(), "the server answered HTTP 403");
  EXPECT_TRUE(fixture.waits.empty());
  EXPECT_EQ(ReadFile(fixture.part), "kept");
}

TEST(
  ResumableDownload,
  StopEndsAWaitForTheNetwork
)
{
  Fixture fixture("stop");
  fixture.quick.firstWait = std::chrono::milliseconds(60000);
  fixture.quick.longestWait = std::chrono::milliseconds(60000);
  std::expected<void, std::string> got;
  const auto started = std::chrono::steady_clock::now();
  std::thread download([&] {
    got = fixture.Run("http://scfa-resumable-download-test.invalid/maps/x.zip");
  });
  while (true) {
    {
      std::lock_guard<std::mutex> guard(fixture.lock);
      if (!fixture.waits.empty()) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  fixture.stop = true;
  download.join();
  ASSERT_FALSE(got);
  EXPECT_EQ(got.error(), "stopped");
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(30));
}

TEST(
  ResumableDownload,
  AStreamThatEndsBeforeItsLengthIsBrokenOffNotEnded
)
{
  const std::string file = TestFile(300000);
  FileServer server(file, {{Answer::Kind::CutAfter, 50000}});
  ASSERT_TRUE(server.Listening());
  platform::http::Stream stream;
  platform::http::Call call;
  call.url = server.Url();
  const auto status = stream.Open(call);
  ASSERT_TRUE(status) << status.error();
  EXPECT_EQ(stream.Header("Content-Length"), "300000");
  std::size_t got = 0;
  for (;;) {
    const auto piece = stream.Read();
    if (!piece) {
      break; // what the platform must say: the answer broke off
    }
    ASSERT_FALSE(piece->empty()) << "a body cut at " << got << " of 300000 bytes read as complete";
    got += piece->size();
  }
  EXPECT_LE(got, 50000u);
}
