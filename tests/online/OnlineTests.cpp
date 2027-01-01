// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_online (src/online, .plans/ingame-launcher WP1): JSON, URL encoding, the sealed token store, a WebSocket on
// 127.0.0.1, and FAF's sign-in against canned answers. No test reaches the network.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cctype>
#include <clocale>
#include <cmath>
#include <condition_variable>
#include <random>
#include <string_view>

#include "mbedtls/aes.h"
#include "mbedtls/base64.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/sha1.h"
#include "online/link/LinkSocket.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_POSIX
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h> // COM security, for OnlineFafUid.ReadsThisComputerAsFafUidDid
#endif

#include "online/ControlService.h"
#include "online/FafAuth.h"
#include "online/FafChat.h"
#include "online/Zip.h"
#include "online/FafServerSession.h"
#include "online/FafSocial.h"
#include "online/FafUid.h"
#include "online/FafReplay.h"
#include "online/FafVault.h"
#include "online/GameLink.h"
#include "online/LaunchArgs.h"
#include "online/ReplayRelay.h"
#include "online/Json.h"
#include "online/Url.h"
#include "platform/Http.h"
#include "platform/Process.h"
#include "platform/SecretStore.h"
#include "zlib.h"
#include "zstd.h"

namespace
{
  namespace net = scfa::online::link;

  /**
   * Opens on a thread of its own and closes until that is back. Close ends only an Open that has its connection by
   * then, and on a busy computer no pause proves that it has: one that closed too early waited for the system's limit.
   */
  template <typename Connection, typename Open>
  void CloseWhileItOpens(
    Connection& connection,
    Open open
  )
  {
    const std::future<void> opener = std::async(std::launch::async, open);
    while (opener.wait_for(std::chrono::milliseconds(300)) != std::future_status::ready) {
      connection.Close();
    }
  }

  /**
   * Shorter than the wait that Close has to end: 21 s for a connect on Windows, 30 s for an answer.
   */
  constexpr std::chrono::seconds kClosedInTime{10};

  /**
   * A server that takes connections and never answers; the caller closes it.
   */
  net::SocketHandle SilentServer()
  {
    (void)net::SocketsInit();
    return net::ListenTcp("127.0.0.1", 0);
  }

  /**
   * A connection to 127.0.0.1:<port>; receives give up after `receiveMs` (0: never).
   */
  net::SocketHandle ConnectLocal(
    const std::uint16_t port,
    const int receiveMs = 0
  )
  {
    (void)net::SocketsInit();
    net::SocketHandle socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == net::kInvalidSocket) {
      return socket;
    }
    net::NoSigPipe(socket);
    if (receiveMs > 0) {
#if SCFA_PLATFORM_WINDOWS
      const DWORD timeout = static_cast<DWORD>(receiveMs);
#else
      const timeval timeout{receiveMs / 1000, (receiveMs % 1000) * 1000};
#endif
      (void)::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    }
    const sockaddr_in address = net::MakeAddress("127.0.0.1", port);
    if (::connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
      net::CloseSocket(socket);
    }
    return socket;
  }

  bool StartsWithNoCase(
    const std::string_view text,
    const std::string_view prefix
  )
  {
    if (text.size() < prefix.size()) {
      return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(text[i])) != std::tolower(static_cast<unsigned char>(prefix[i]))) {
        return false;
      }
    }
    return true;
  }

  using scfa::online::FafAuth;
  using scfa::online::FafEndpoints;

  // --- A one-connection WebSocket server on 127.0.0.1 --------------------------------------------------------------

  std::string Base64(
    const unsigned char* data,
    std::size_t size
  )
  {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < size; i += 3) {
      const std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) |
        (i + 1 < size ? static_cast<std::uint32_t>(data[i + 1]) << 8 : 0u) | (i + 2 < size ? data[i + 2] : 0u);
      out += kTable[(n >> 18) & 63];
      out += kTable[(n >> 12) & 63];
      out += i + 1 < size ? kTable[(n >> 6) & 63] : '=';
      out += i + 2 < size ? kTable[n & 63] : '=';
    }
    return out;
  }

  std::string AcceptKey(
    const std::string& key
  )
  {
    const std::string input = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char digest[20]{};
    (void)mbedtls_sha1(reinterpret_cast<const unsigned char*>(input.data()), input.size(), digest);
    return Base64(digest, sizeof(digest));
  }

  bool ReadExactly(
    net::SocketHandle socket,
    char* out,
    int size
  )
  {
    while (size > 0) {
      const int got = ::recv(socket, out, size, 0);
      if (got <= 0) {
        return false;
      }
      out += got;
      size -= got;
    }
    return true;
  }

  /**
   * For a scripted server: the text messages to send back for one received (each a frame of its own).
   */
  using Reply = std::function<std::vector<std::string>(const std::string& received)>;

  /**
   * Accepts one client; `refuse` answers the upgrade with 403. Without `reply` it echoes every message until a close;
   * with it, it sends what `reply` returns for each text message, and keeps what it received.
   */
  class EchoServer
  {
  public:
    explicit EchoServer(
      bool refuse = false,
      Reply reply = {},
      std::string raw = {},
      bool binaryReplies = false,
      std::size_t textReplyAt = static_cast<std::size_t>(-1)
    )
      : rawAfterUpgrade(std::move(raw))
      , mRefuse(refuse)
      , mReply(std::move(reply))
      , mBinaryReplies(binaryReplies)
      , mTextReplyAt(textReplyAt)
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        Serve();
      });
    }

    ~EchoServer()
    {
      net::CloseSocket(mListener);
      {
        const std::lock_guard<std::mutex> guard(mLock);
        mEnds = true;
        if (mClient != net::kInvalidSocket) {
          ::shutdown(mClient, 2); // both ways, on every system: ends a read that waits for a client that says no more
        }
      }
      if (mThread.joinable()) {
        mThread.join();
      }
    }

    [[nodiscard]] std::string Url() const
    {
      return "ws://127.0.0.1:" + std::to_string(mPort) + "/lobby?verify=x";
    }

    std::string requestHead;
    /**
     * What the server does with a client's close frame; set it before the client connects.
     */
    enum class AtClose
    {
      Answers,
      Ignores, ///< it neither answers nor ends the connection
      Leaves,  ///< it ends the connection without an answer
    };
    std::atomic<AtClose> atClose{AtClose::Answers};
    std::atomic<bool> gotClose{false};     ///< it has read a client's close frame whole; it may not have answered yet
    std::string rawBeforeClose;            ///< bytes sent as they are before a client's close is answered
    std::atomic<std::int64_t> mayRead{-1}; ///< the bytes that it still takes; 0: it stalls, -1: all that comes

    /**
     * The system keeps only little for this server, so that the rest waits at the client. Before a client comes.
     */
    void KeepLittle()
    {
      mKeepsLittle = true;
      SetKeepsLittle(mListener); // Linux and Windows hand it on to the connection
    }

    const std::string rawAfterUpgrade; ///< bytes sent as they are right after the 101, before any echo

  private:
    void Serve()
    {
      net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
      net::NoSigPipe(client);
      if (client == net::kInvalidSocket) {
        return;
      }
      {
        const std::lock_guard<std::mutex> guard(mLock);
        mClient = client;
        if (mKeepsLittle) {
          SetKeepsLittle(client);
        }
        if (mEnds) {
          ::shutdown(mClient, 2); // the destructor was here before the client: nothing is to be waited for
        }
      }
      std::string head;
      char c = 0;
      while (head.find("\r\n\r\n") == std::string::npos && ::recv(client, &c, 1, 0) == 1) {
        head += c;
      }
      requestHead = head;
      if (mRefuse) {
        const std::string answer = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
        (void)net::SendAll(client, answer.data(), answer.size());
        CloseClient();
        return;
      }
      std::string key;
      std::string protocol;
      for (std::size_t at = 0; at < head.size();) {
        const std::size_t end = head.find("\r\n", at);
        const std::string line = head.substr(at, end - at);
        if (StartsWithNoCase(line, "Sec-WebSocket-Key:")) {
          key = line.substr(18);
          key.erase(0, key.find_first_not_of(' '));
        }
        if (StartsWithNoCase(line, "Sec-WebSocket-Protocol:")) {
          protocol = line.substr(23);
          protocol.erase(0, protocol.find_first_not_of(' '));
        }
        at = end == std::string::npos ? head.size() : end + 2;
      }
      const std::string answer = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                 "Date: Fri, 04 Dec 2026 03:16:40 GMT\r\nSec-WebSocket-Accept: " +
        AcceptKey(key) + "\r\n" + (protocol.empty() ? std::string() : "Sec-WebSocket-Protocol: " + protocol + "\r\n") +
        "\r\n";
      (void)net::SendAll(client, answer.data(), answer.size());
      if (!rawAfterUpgrade.empty()) {
        (void)net::SendAll(client, rawAfterUpgrade.data(), rawAfterUpgrade.size());
      }
      for (;;) {
        unsigned char header[2];
        if (!Read(client, reinterpret_cast<char*>(header), 2)) {
          break;
        }
        const int opcode = header[0] & 0x0F;
        std::uint64_t length = header[1] & 0x7F;
        if (length == 126) {
          unsigned char extended[2];
          if (!Read(client, reinterpret_cast<char*>(extended), 2)) {
            break;
          }
          length = (static_cast<std::uint64_t>(extended[0]) << 8) | extended[1];
        } else if (length == 127) {
          unsigned char extended[8];
          if (!Read(client, reinterpret_cast<char*>(extended), 8)) {
            break;
          }
          length = 0;
          for (const unsigned char byte : extended) {
            length = (length << 8) | byte;
          }
        }
        unsigned char mask[4]{};
        if ((header[1] & 0x80) != 0 && !Read(client, reinterpret_cast<char*>(mask), 4)) {
          break;
        }
        std::string payload(static_cast<std::size_t>(length), '\0');
        if (length > 0 && !Read(client, payload.data(), static_cast<int>(length))) {
          break;
        }
        for (std::size_t i = 0; i < payload.size(); ++i) {
          payload[i] = static_cast<char>(payload[i] ^ mask[i % 4]);
        }
        if (opcode == 0x8) {
          gotClose = true;
          if (atClose == AtClose::Ignores) {
            continue;
          }
          if (atClose == AtClose::Leaves) {
            break;
          }
          (void)net::SendAll(client, rawBeforeClose.data(), rawBeforeClose.size());
        }
        if (mReply && opcode == 0x2 && mBinaryReplies) {
          {
            std::lock_guard<std::mutex> guard(mLock);
            mReceived.push_back(payload);
          }
          const auto outs = mReply(payload);
          for (std::size_t index = 0; index < outs.size(); ++index) {
            SendFrame(client, index == mTextReplyAt ? 0x1 : 0x2, outs[index]);
          }
          continue;
        }
        if (mReply && opcode == 0x2) {
          std::lock_guard<std::mutex> guard(mLock);
          mReceivedBinary += payload;
          continue;
        }
        if (mReply && opcode == 0x1) {
          {
            std::lock_guard<std::mutex> guard(mLock);
            mReceived.push_back(payload);
          }
          for (const std::string& out : mReply(payload)) {
            SendFrame(client, 0x1, out);
          }
          continue;
        }
        SendFrame(client, opcode, payload);
        if (opcode == 0x8) {
          break;
        }
      }
      CloseClient();
    }

    static void SetKeepsLittle(
      const net::SocketHandle socket
    )
    {
      const int bytes = 8192;
      ::setsockopt(socket, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bytes), sizeof(bytes));
    }

    /**
     * ReadExactly as far as `mayRead` lets it.
     */
    bool Read(
      const net::SocketHandle client,
      char* out,
      int size
    )
    {
      while (size > 0) {
        const std::int64_t left = mayRead.load();
        if (left == 0) {
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
          const std::lock_guard<std::mutex> guard(mLock);
          if (mEnds) {
            return false;
          }
          continue;
        }
        const int piece = left < 0 ? size : static_cast<int>(std::min<std::int64_t>(size, left));
        if (!ReadExactly(client, out, piece)) {
          return false;
        }
        out += piece;
        size -= piece;
        for (std::int64_t now = mayRead.load(); now > 0 && !mayRead.compare_exchange_weak(now, now - piece);) {}
      }
      return true;
    }

    void CloseClient()
    {
      const std::lock_guard<std::mutex> guard(mLock);
      net::CloseSocket(mClient);
      mClient = net::kInvalidSocket;
    }

    static void SendFrame(
      net::SocketHandle client,
      int opcode,
      const std::string& payload
    )
    {
      std::string frame;
      frame += static_cast<char>(0x80 | opcode);
      if (payload.size() < 126) {
        frame += static_cast<char>(payload.size());
      } else {
        frame += static_cast<char>(126);
        frame += static_cast<char>((payload.size() >> 8) & 0xFF);
        frame += static_cast<char>(payload.size() & 0xFF);
      }
      frame += payload;
      (void)net::SendAll(client, frame.data(), frame.size());
    }

  public:
    [[nodiscard]] std::vector<std::string> Received()
    {
      std::lock_guard<std::mutex> guard(mLock);
      return mReceived;
    }

    /**
     * Every binary message's bytes, in order.
     */
    [[nodiscard]] std::string ReceivedBinary()
    {
      std::lock_guard<std::mutex> guard(mLock);
      return mReceivedBinary;
    }

  private:
    bool mRefuse = false;
    Reply mReply;
    bool mBinaryReplies = false; ///< binary messages answered by `reply` with binary frames (FAF's chat)
    std::size_t mTextReplyAt = static_cast<std::size_t>(-1); ///< with mBinaryReplies, this reply goes as text
    std::mutex mLock;
    std::vector<std::string> mReceived;
    std::string mReceivedBinary;
    net::SocketHandle mClient = net::kInvalidSocket; ///< while Serve has it; under mLock
    std::atomic<bool> mKeepsLittle{false};
    bool mEnds = false; ///< the destructor has begun; under mLock
    net::SocketHandle mListener = net::kInvalidSocket;
    unsigned short mPort = 0;
    std::thread mThread;
  };

  // --- Canned answers for FafAuth -----------------------------------------------------------------------------------

  /**
   * Answers each request by its URL's path and its form body; records every request it saw.
   */
  struct FakeFaf
  {
    std::mutex lock;
    std::vector<platform::http::Call> calls;
    int pendingPolls = 1;
    std::string deviceTokenError; // "" to approve after the pending polls, else the error to send
    std::string refreshAnswerToken = "A2";
    std::string refreshAnswerRefresh = "R2";
    bool refuseRefresh = false;
    long refreshStatus = 0;       ///< not 0: the refresh answers this status and an error body
    std::string refreshExpiresIn; ///< not empty: the refresh answer's expires_in
    int refreshCalls = 0;

    std::expected<void, std::string> operator()(
      const platform::http::Call& call,
      long& status,
      std::string& body
    )
    {
      std::lock_guard<std::mutex> guard(lock);
      calls.push_back(call);
      const auto path = call.url.substr(call.url.find('/', 8));
      if (path == "/oauth2/device/auth") {
        status = 200;
        body =
          R"({"device_code":"DEV","user_code":"ABCD-1234","verification_uri":"https://faf.test/verify",)"
          R"("verification_uri_complete":"https://faf.test/verify?user_code=ABCD-1234","interval":1,"expires_in":30})";
      } else if (path == "/oauth2/token" && call.body.contains("device_code")) {
        if (pendingPolls > 0) {
          --pendingPolls;
          status = 400;
          body = R"({"error":"authorization_pending"})";
        } else if (!deviceTokenError.empty()) {
          status = 400;
          body = R"({"error":")" + deviceTokenError + R"("})";
        } else {
          status = 200;
          body = R"({"access_token":"A1","refresh_token":"R1","scope":"openid offline public_profile lobby"})";
        }
      } else if (path == "/oauth2/token") {
        ++refreshCalls;
        if (refreshStatus != 0) {
          status = refreshStatus;
          body = R"({"error":"temporarily_unavailable"})";
        } else if (refuseRefresh) {
          status = 400;
          body = R"({"error":"invalid_grant"})";
        } else {
          status = 200;
          body = R"({"access_token":")" + refreshAnswerToken + R"(","refresh_token":")" + refreshAnswerRefresh +
            R"(")" + (refreshExpiresIn.empty() ? "" : R"(,"expires_in":)" + refreshExpiresIn) + "}";
        }
      } else if (path == "/me") {
        status = 200;
        body = R"({"data":{"type":"me","id":"me","attributes":{"userName":"Tester","userId":"7"}}})";
      } else {
        status = 404;
        body = "{}";
      }
      return {};
    }
  };

  FafEndpoints TestEndpoints()
  {
    FafEndpoints endpoints;
    endpoints.oauthUrl = "https://hydra.faf.test";
    endpoints.apiUrl = "https://api.faf.test";
    endpoints.clientId = "test-client";
    endpoints.scopes = "openid offline public_profile lobby";
    endpoints.tokenDescription = "scfa_online test";
    endpoints.approveWho = "the test";
    return endpoints;
  }

  std::filesystem::path TempFile(
    const char* name
  )
  {
    const auto path =
      std::filesystem::temp_directory_path() / ("scfa_online_" + std::to_string(std::random_device{}()) + "_" + name);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    return path;
  }

  std::string ReadAll(
    const std::filesystem::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  bool WaitFor(
    const FafAuth& auth,
    FafAuth::State state,
    std::chrono::seconds limit = std::chrono::seconds(15)
  )
  {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (auth.GetState() != state && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return auth.GetState() == state;
  }
} // namespace

TEST(
  OnlineJson,
  ReadsObjectsArraysAndEscapes
)
{
  const auto parsed = scfa::online::ParseJson(R"({"a": [1, 2.5, "xé"], "b": {"c": true, "d": null}})");
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->Get("a")->items.size(), 3u);
  EXPECT_EQ(parsed->Get("a")->items[2].text, "x\xC3\xA9");
  EXPECT_TRUE(parsed->Get("b")->Bool("c"));
  EXPECT_FALSE(scfa::online::ParseJson("{\"a\": 1} trailing"));
}

TEST(
  OnlineJson,
  ReadsUnicodeEscapesAsRfc8259Says
)
{
  const auto text = [](const std::string& json) {
    const auto parsed = scfa::online::ParseJson(json);
    return parsed ? parsed->text : std::string("error: ") + parsed.error();
  };
  EXPECT_EQ(text(R"("\u00e9")"), "\xC3\xA9");
  EXPECT_EQ(text(R"("\uD83D\uDE00")"), "\xF0\x9F\x98\x80"); // a surrogate pair: U+1F600
  // A high half without its low half: U+FFFD, and the escape after it is its own character.
  EXPECT_EQ(text(R"("\uD83DA")"), std::string("\xEF\xBF\xBD") + "A");
  EXPECT_EQ(text(R"("\uD83D\u0041")"), std::string("\xEF\xBF\xBD") + "A");
  EXPECT_EQ(text(R"("\uDE00")"), "\xEF\xBF\xBD"); // a low half alone
  // Exactly four hex digits: a short escape doesn't swallow the closing quote.
  EXPECT_FALSE(scfa::online::ParseJson(R"({"a":"\u12"})"));
  EXPECT_FALSE(scfa::online::ParseJson(R"("\uZZZZ")"));
}

TEST(
  OnlineJson,
  ReadsAndWritesNumbersAsRfc8259Says
)
{
  const auto parsed = scfa::online::ParseJson(R"({"a": -12.5e2, "b": 0, "c": 1e20, "d": 7})");
  ASSERT_TRUE(parsed) << parsed.error();
  EXPECT_EQ(parsed->Number("a", 0.0), -1250.0);
  EXPECT_EQ(parsed->String("d"), "7");
  EXPECT_EQ(parsed->String("c"), "1e20"); // past a long long: the digits as written
  // Past a double's range, as strtod reads them on every C++ library: a tiny number is 0, a huge one infinite.
  const auto range = scfa::online::ParseJson("[1e-400, -1e-400, 1e400, -1e400]");
  ASSERT_TRUE(range) << range.error();
  EXPECT_EQ(range->items[0].number, 0.0);
  EXPECT_EQ(range->items[1].number, 0.0);
  EXPECT_TRUE(std::isinf(range->items[2].number) && range->items[2].number > 0.0);
  EXPECT_TRUE(std::isinf(range->items[3].number) && range->items[3].number < 0.0);
  for (const char* bad : {"01", "-", "1.", ".5", "1e", "+1", "0x10", "inf", "nan", "1.5.5"}) {
    const auto number = scfa::online::ParseJson(std::string("[") + bad + "]");
    EXPECT_FALSE(number) << bad;
  }
  // Whatever the process's locale: Lua's os.setlocale can change it.
  const char* const before = std::setlocale(LC_NUMERIC, nullptr);
  const std::string saved = before != nullptr ? before : "C";
  bool comma = false;
  for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "German_Germany.1252", "de-DE"}) {
    if (std::setlocale(LC_NUMERIC, name) != nullptr) {
      comma = true;
      break;
    }
  }
  if (comma) {
    const auto local = scfa::online::ParseJson(R"({"x": 2.5})");
    const std::string written = scfa::online::ToJson(scfa::online::JsonNumber(0.25));
    const double digits = scfa::online::JsonDigits("2.5").number;
    std::setlocale(LC_NUMERIC, saved.c_str());
    ASSERT_TRUE(local) << local.error();
    EXPECT_EQ(local->Number("x", 0.0), 2.5);
    EXPECT_EQ(written, "0.25");
    EXPECT_EQ(digits, 2.5);
  } else {
    std::setlocale(LC_NUMERIC, saved.c_str());
  }
}

TEST(
  OnlineUrl,
  EncodesFormFields
)
{
  EXPECT_EQ(scfa::online::UrlEncode("a b&c=d~"), "a%20b%26c%3Dd~");
  EXPECT_EQ(
    scfa::online::FormBody({{"scope", "openid lobby"}, {"client_id", "x"}}), "scope=openid%20lobby&client_id=x"
  );
}

TEST(
  OnlineSecretStore,
  SealsAndOpensForThisUser
)
{
  const auto sealed = platform::secret::Seal("refresh-token-value", "scfa_online test");
  ASSERT_TRUE(sealed) << sealed.error();
#if SCFA_PLATFORM_WINDOWS
  EXPECT_FALSE(sealed->contains("refresh-token-value")); // DPAPI; POSIX keeps it behind file permissions
#endif
  const auto opened = platform::secret::Open(*sealed);
  ASSERT_TRUE(opened) << opened.error();
  EXPECT_EQ(*opened, "refresh-token-value");
  EXPECT_FALSE(platform::secret::Open("not a sealed blob"));
}

TEST(
  OnlineWebSocket,
  UpgradesSendsAndReceivesTheEcho
)
{
  EchoServer server;
  platform::http::WebSocket socket;
  const auto opened = socket.Open(server.Url(), "X-Test: 1\r\n", "scfa-re-client/test");
  ASSERT_TRUE(opened) << opened.error();
  EXPECT_TRUE(socket.IsOpen());
  const std::string message = "{\"command\":\"ask_session\",\"user_agent\":\"scfa-re-client\"}\n";
  ASSERT_TRUE(socket.SendText(message));
  std::string echo;
  const auto received = socket.Receive(echo);
  ASSERT_TRUE(received) << received.error();
  EXPECT_EQ(*received, platform::http::WebSocket::Received::Message);
  EXPECT_EQ(echo, message);
  // A long message: more than one WinHTTP read and a 16-bit length on the wire.
  const std::string longMessage(40000, 'x');
  ASSERT_TRUE(socket.SendText(longMessage));
  ASSERT_TRUE(socket.Receive(echo));
  EXPECT_EQ(echo.size(), longMessage.size());
  socket.Close();
  EXPECT_FALSE(socket.IsOpen());
  EXPECT_TRUE(server.requestHead.contains("GET /lobby?verify=x "));
  EXPECT_TRUE(server.requestHead.contains("X-Test: 1"));
  EXPECT_TRUE(server.requestHead.contains("scfa-re-client/test"));
}

TEST(
  OnlineWebSocket,
  ReportsARefusedUpgrade
)
{
  EchoServer server(true);
  platform::http::WebSocket socket;
  const auto opened = socket.Open(server.Url());
  ASSERT_FALSE(opened);
  EXPECT_TRUE(opened.error().contains("403")) << opened.error();
  EXPECT_FALSE(socket.IsOpen());
}

TEST(
  OnlineFafAuth,
  DeviceSignInKeepsTheTokenSealedAndResumesWithIt
)
{
  const auto tokenFile = TempFile("device.token");
  FakeFaf faf;
  {
    FafAuth auth(TestEndpoints());
    auth.SetTransport(std::ref(faf));
    auth.SetTokenFile(tokenFile);
    auth.StartLogin();
    ASSERT_TRUE(WaitFor(auth, FafAuth::State::LoggedIn)) << auth.Message();
    auth.Wait(); // the state comes before the message, as it always did in the editor
    EXPECT_TRUE(auth.TakeOpenPage());
    EXPECT_FALSE(auth.TakeOpenPage());
    EXPECT_EQ(auth.UserCode(), "ABCD-1234");
    EXPECT_EQ(auth.VerifyUrl(), "https://faf.test/verify?user_code=ABCD-1234");
    EXPECT_EQ(auth.AccessToken(), "A1");
    EXPECT_EQ(auth.UserName(), "Tester");
    EXPECT_EQ(auth.Message(), "Logged in to FAF");
  }
  {
    std::lock_guard<std::mutex> guard(faf.lock);
    ASSERT_GE(faf.calls.size(), 4u);
    EXPECT_EQ(faf.calls[0].url, "https://hydra.faf.test/oauth2/device/auth");
    EXPECT_EQ(faf.calls[0].body, "client_id=test-client&scope=openid%20offline%20public_profile%20lobby");
    EXPECT_EQ(faf.calls.back().url, "https://api.faf.test/me");
    EXPECT_TRUE(faf.calls.back().headers.contains("Authorization: Bearer A1"));
  }
  const std::string sealed = ReadAll(tokenFile);
  ASSERT_FALSE(sealed.empty());
#if SCFA_PLATFORM_WINDOWS
  EXPECT_FALSE(sealed.contains("R1")); // DPAPI
#elif SCFA_PLATFORM_POSIX
  // Owner only: on POSIX that is what keeps the token to this user (platform/SecretStore.h).
  const auto perms = std::filesystem::status(tokenFile).permissions();
  EXPECT_EQ(
    perms & (std::filesystem::perms::group_all | std::filesystem::perms::others_all), std::filesystem::perms::none
  );
#endif

  // A new program start: the kept token signs in, and the rotated one replaces it in the file.
  {
    FafAuth auth(TestEndpoints());
    auth.SetTransport(std::ref(faf));
    auth.SetTokenFile(tokenFile);
    auth.Resume();
    ASSERT_TRUE(WaitFor(auth, FafAuth::State::LoggedIn)) << auth.Message();
    EXPECT_EQ(auth.AccessToken(), "A2");
    auth.Wait();
  }
  {
    std::lock_guard<std::mutex> guard(faf.lock);
    bool sentKept = false;
    for (const auto& call : faf.calls) {
      sentKept = sentKept || call.body == "grant_type=refresh_token&refresh_token=R1&client_id=test-client";
    }
    EXPECT_TRUE(sentKept);
  }
  const auto reopened = platform::secret::Open(ReadAll(tokenFile));
  ASSERT_TRUE(reopened);
  EXPECT_EQ(*reopened, "R2");
  std::error_code ignored;
  std::filesystem::remove(tokenFile, ignored);
}

TEST(
  OnlineFafAuth,
  ARefusedTokenSignsOutAndEmptiesTheFile
)
{
  const auto tokenFile = TempFile("refused.token");
  {
    const auto sealed = platform::secret::Seal("R-dead", "scfa_online test");
    ASSERT_TRUE(sealed);
    std::ofstream(tokenFile, std::ios::binary) << *sealed;
  }
  FakeFaf faf;
  faf.refuseRefresh = true;
  FafAuth auth(TestEndpoints());
  auth.SetTransport(std::ref(faf));
  auth.SetTokenFile(tokenFile);
  auth.Resume();
  auth.Wait();
  EXPECT_EQ(auth.GetState(), FafAuth::State::LoggedOut);
  EXPECT_TRUE(auth.Message().contains("refused the kept login (invalid_grant)")) << auth.Message();
  EXPECT_TRUE(auth.AccessToken().empty());
  EXPECT_TRUE(ReadAll(tokenFile).empty());
  std::error_code ignored;
  std::filesystem::remove(tokenFile, ignored);
}

TEST(
  OnlineFafAuth,
  AServerErrorKeepsTheKeptLogin
)
{
  for (const long status : {500L, 503L, 429L}) {
    const auto tokenFile = TempFile("kept.token");
    {
      const auto sealed = platform::secret::Seal("R-kept", "scfa_online test");
      ASSERT_TRUE(sealed);
      std::ofstream(tokenFile, std::ios::binary) << *sealed;
    }
    FakeFaf faf;
    faf.refreshStatus = status;
    FafAuth auth(TestEndpoints());
    auth.SetTransport(std::ref(faf));
    auth.SetTokenFile(tokenFile);
    auth.Resume();
    auth.Wait();
    EXPECT_EQ(auth.GetState(), FafAuth::State::LoggedOut) << status;
    EXPECT_TRUE(auth.Message().contains("try again later")) << auth.Message();
    // Not signed out: the next start tries the same login again.
    const auto reopened = platform::secret::Open(ReadAll(tokenFile));
    ASSERT_TRUE(reopened) << status;
    EXPECT_EQ(*reopened, "R-kept") << status;
    std::error_code ignored;
    std::filesystem::remove(tokenFile, ignored);
  }
}

TEST(
  OnlineFafAuth,
  AFreshTokenIsRefreshedOnceNearItsEnd
)
{
  const auto tokenFile = TempFile("fresh.token");
  {
    const auto sealed = platform::secret::Seal("R1", "scfa_online test");
    ASSERT_TRUE(sealed);
    std::ofstream(tokenFile, std::ios::binary) << *sealed;
  }
  FakeFaf faf;
  faf.refreshExpiresIn = "3600";
  FafAuth auth(TestEndpoints());
  auth.SetTransport(std::ref(faf));
  auth.SetTokenFile(tokenFile);
  auth.Resume();
  ASSERT_TRUE(WaitFor(auth, FafAuth::State::LoggedIn)) << auth.Message();
  auth.Wait();
  const auto callsAfter = [&faf] {
    std::lock_guard<std::mutex> guard(faf.lock);
    return faf.refreshCalls;
  };
  const int afterSignIn = callsAfter();

  // An hour left: handed out as it is.
  const auto fresh = auth.FreshAccessToken();
  ASSERT_TRUE(fresh) << fresh.error();
  EXPECT_EQ(*fresh, "A2");
  EXPECT_EQ(callsAfter(), afterSignIn);

  // A minute left: refreshed, and by one of four callers only, as each refresh spends the refresh token.
  {
    std::lock_guard<std::mutex> guard(faf.lock);
    faf.refreshExpiresIn = "60";
  }
  ASSERT_TRUE(auth.RefreshAccess());
  {
    std::lock_guard<std::mutex> guard(faf.lock);
    faf.refreshExpiresIn = "3600";
    faf.refreshAnswerToken = "A3";
    faf.refreshAnswerRefresh = "R3";
  }
  const int beforeRace = callsAfter();
  std::vector<std::string> got(4);
  std::vector<std::thread> callers;
  for (std::size_t i = 0; i < got.size(); ++i) {
    callers.emplace_back([&auth, &got, i] {
      const auto token = auth.FreshAccessToken();
      got[i] = token ? *token : "error: " + token.error();
    });
  }
  for (std::thread& caller : callers) {
    caller.join();
  }
  for (const std::string& token : got) {
    EXPECT_EQ(token, "A3");
  }
  EXPECT_EQ(callsAfter(), beforeRace + 1);
  std::error_code ignored;
  std::filesystem::remove(tokenFile, ignored);
}

TEST(
  OnlineFafAuth,
  ARefusalOnAWorkerSignsOutAndEmptiesTheFile
)
{
  const auto tokenFile = TempFile("worker.token");
  {
    const auto sealed = platform::secret::Seal("R1", "scfa_online test");
    ASSERT_TRUE(sealed);
    std::ofstream(tokenFile, std::ios::binary) << *sealed;
  }
  FakeFaf faf;
  faf.refreshExpiresIn = "60"; // under 5 minutes: the next FreshAccessToken refreshes
  FafAuth auth(TestEndpoints());
  auth.SetTransport(std::ref(faf));
  auth.SetTokenFile(tokenFile);
  auth.Resume();
  ASSERT_TRUE(WaitFor(auth, FafAuth::State::LoggedIn)) << auth.Message();
  auth.Wait();
  {
    std::lock_guard<std::mutex> guard(faf.lock);
    faf.refuseRefresh = true;
  }
  std::expected<std::string, std::string> fresh;
  std::thread worker([&] {
    fresh = auth.FreshAccessToken();
  });
  worker.join();
  // The old token had a minute left, so the caller still gets it; the login itself is gone.
  ASSERT_TRUE(fresh) << fresh.error();
  EXPECT_EQ(*fresh, "A2");
  EXPECT_EQ(auth.GetState(), FafAuth::State::LoggedOut);
  EXPECT_TRUE(ReadAll(tokenFile).empty());
  std::error_code ignored;
  std::filesystem::remove(tokenFile, ignored);
}

TEST(
  OnlineFafAuth,
  ALogoutDuringARefreshStaysLoggedOut
)
{
  const auto tokenFile = TempFile("logout.token");
  {
    const auto sealed = platform::secret::Seal("R1", "scfa_online test");
    ASSERT_TRUE(sealed);
    std::ofstream(tokenFile, std::ios::binary) << *sealed;
  }
  FakeFaf faf;
  std::mutex gate;
  std::condition_variable opened;
  bool refreshing = false;
  bool release = true; // the sign-in's own refresh goes straight through
  FafAuth auth(TestEndpoints());
  auth.SetTransport([&](const platform::http::Call& call, long& status, std::string& body) {
    if (call.url.ends_with("/oauth2/token")) {
      std::unique_lock<std::mutex> lock(gate);
      refreshing = true;
      opened.notify_all();
      opened.wait(lock, [&] {
        return release;
      });
    }
    return faf(call, status, body);
  });
  auth.SetTokenFile(tokenFile);
  auth.Resume();
  ASSERT_TRUE(WaitFor(auth, FafAuth::State::LoggedIn)) << auth.Message();
  auth.Wait();
  {
    std::lock_guard<std::mutex> lock(gate);
    refreshing = false;
    release = false;
  }
  std::thread worker([&] {
    (void)auth.RefreshAccess();
  });
  {
    std::unique_lock<std::mutex> lock(gate);
    opened.wait(lock, [&] {
      return refreshing;
    });
  }
  auth.Logout(); // while the refresh's answer is on its way
  {
    std::lock_guard<std::mutex> lock(gate);
    release = true;
  }
  opened.notify_all();
  worker.join();
  EXPECT_TRUE(auth.AccessToken().empty());
  EXPECT_EQ(auth.GetState(), FafAuth::State::LoggedOut);
  EXPECT_TRUE(ReadAll(tokenFile).empty()); // the answer's new refresh token wasn't saved
  std::error_code ignored;
  std::filesystem::remove(tokenFile, ignored);
}

TEST(
  OnlineFafAuth,
  ADeclinedApprovalSignsOut
)
{
  FakeFaf faf;
  faf.deviceTokenError = "access_denied";
  FafAuth auth(TestEndpoints());
  auth.SetTransport(std::ref(faf));
  auth.StartLogin();
  auth.Wait();
  EXPECT_EQ(auth.GetState(), FafAuth::State::LoggedOut);
  EXPECT_EQ(auth.Message(), "The login was declined on FAF's page");
}

TEST(
  OnlineFafAuth,
  TheWaitingMessageNamesWhoIsApproved
)
{
  FakeFaf faf;
  faf.pendingPolls = 1000;
  FafAuth auth(TestEndpoints());
  auth.SetTransport(std::ref(faf));
  auth.StartLogin();
  ASSERT_TRUE(WaitFor(auth, FafAuth::State::WaitingForApproval));
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!auth.Message().starts_with("Approve") && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10)); // the state comes just before the message
  }
  EXPECT_EQ(auth.Message(), "Approve the test on FAF's page in your browser (code ABCD-1234)");
  EXPECT_GT(auth.SecondsLeft(), 0);
  auth.CancelLogin();
  auth.Wait();
  EXPECT_EQ(auth.GetState(), FafAuth::State::LoggedOut);
  EXPECT_EQ(auth.Message(), "Sign-in cancelled");
}

// --- WP2: JSON writing, helper programs, the lobby client -----------------------------------------------------------

TEST(
  OnlineJson,
  KeepsAnIdsDigitsAndWritesThemBack
)
{
  using namespace scfa::online;
  const auto parsed = ParseJson(R"({"command":"session","session":9007199254740993})");
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->Get("session")->text, "9007199254740993"); // a double would read 9007199254740992
  const std::string written = ToJson(JsonObject({
    {"session", JsonDigits(parsed->Get("session")->text)},
    {"text", JsonString("a\"b\\c\n\x01")},
    {"n", JsonNumber(1500)},
    {"x", JsonNumber(0.5)},
    {"ok", JsonBool(true)},
    {"list", JsonArray({JsonNumber(1), JsonString("s")})},
  }));
  EXPECT_EQ(
    written, R"({"session":9007199254740993,"text":"a\"b\\c\n\u0001","n":1500,"x":0.5,"ok":true,"list":[1,"s"]})"
  );
  const auto again = ParseJson(written);
  ASSERT_TRUE(again);
  EXPECT_EQ(ToJson(*again), written);
}

TEST(
  OnlinePlatformProcess,
  RunsAProgramAndReadsItsOutput
)
{
#if SCFA_PLATFORM_WINDOWS
  const char* const comspec = std::getenv("ComSpec");
  const std::string shell = comspec != nullptr ? comspec : "C:\\Windows\\System32\\cmd.exe";
  const std::vector<std::string> hello{"/c", "echo", "hello"};
  const std::vector<std::string> seven{"/c", "exit", "7"};
  const std::vector<std::string> slow{"/c", "ping", "-n", "6", "127.0.0.1"};
  const std::string missing = "C:\\no\\such\\program.exe";
#else
  const std::string shell = "/bin/sh";
  const std::vector<std::string> hello{"-c", "echo hello"};
  const std::vector<std::string> seven{"-c", "exit 7"};
  const std::vector<std::string> slow{"-c", "sleep 6; echo late"};
  const std::string missing = "/no/such/program";
#endif
  const auto echoed = platform::process::Run(shell, hello, std::chrono::seconds(20));
  ASSERT_TRUE(echoed) << echoed.error();
  EXPECT_EQ(echoed->exitCode, 0);
  EXPECT_TRUE(echoed->out.starts_with("hello")) << echoed->out;
  const auto failed = platform::process::Run(shell, seven, std::chrono::seconds(20));
  ASSERT_TRUE(failed) << failed.error();
  EXPECT_EQ(failed->exitCode, 7);
  // A timeout ends the program and what it started (ping or sleep, under the shell), so it returns soon after it.
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(platform::process::Run(shell, slow, std::chrono::milliseconds(500)));
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(3));
  EXPECT_FALSE(platform::process::Run(missing, {}, std::chrono::seconds(5)));
#if !SCFA_PLATFORM_WINDOWS
  // One that closes its outputs and goes on is held to the same time (https://github.com/Draiget/scfa-re/issues/892),
  // and has no other descriptor of them.
  const auto silent = std::chrono::steady_clock::now();
  EXPECT_FALSE(platform::process::Run(shell, {"-c", "exec 1>&- 2>&-; sleep 6"}, std::chrono::milliseconds(500)));
  EXPECT_LT(std::chrono::steady_clock::now() - silent, std::chrono::seconds(3));
  const auto late =
    platform::process::Run(shell, {"-c", "exec 1>&- 2>&-; sleep 0.2; exit 7"}, std::chrono::seconds(20));
  ASSERT_TRUE(late) << late.error();
  EXPECT_EQ(late->exitCode, 7);
#endif
}

#if SCFA_PLATFORM_LINUX // macOS runs /usr/bin/open, which would open a real browser
/**
 * FAF's sign-in page on Linux: xdg-open from the first absolute PATH folder that holds it as a program, never from the
 * working folder or a folder of that name; its exit code is the answer, and one still running (it runs the browser
 * itself) has taken the page and is left running.
 */
TEST(
  OnlinePlatformProcess,
  OpensAPageWithTheXdgOpenAShellWouldFind
)
{
  namespace fs = std::filesystem;
  std::string made = (fs::temp_directory_path() / "scfa-online-opener-XXXXXX").string();
  ASSERT_NE(::mkdtemp(made.data()), nullptr);
  const fs::path root = fs::absolute(made); // before the test changes the working folder
  // PATH, the working folder and the folder come back however the test ends.
  struct Restore
  {
    std::optional<std::string> path;
    fs::path folder;
    fs::path root;
    ~Restore()
    {
      std::error_code ignored;
      fs::current_path(folder, ignored);
      if (path) {
        ::setenv("PATH", path->c_str(), 1);
      } else {
        ::unsetenv("PATH");
      }
      fs::remove_all(root, ignored);
    }
  };
  const char* const path = std::getenv("PATH");
  const Restore restore{path != nullptr ? std::optional<std::string>(path) : std::nullopt, fs::current_path(), root};
  std::error_code ignored;
  const auto opener = [&](const std::string& folder, const std::string& body) {
    fs::create_directories(root / folder);
    std::ofstream(root / folder / "xdg-open") << "#!/bin/sh\n" << body << "\n";
    fs::permissions(root / folder / "xdg-open", fs::perms::owner_all);
  };
  const auto firstLine = [](const fs::path& file) {
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    return line;
  };
  const fs::path opened = root / "opened.txt";
  const fs::path local = root / "local.txt";
  opener("found", "echo \"$1\" > ../opened.txt");
  opener("cwd", "echo cwd > ../local.txt");
  opener("fails", "exit 4");
  opener("browser", "/bin/sleep 9; echo \"$1\" > ../opened.txt");
  // Read before the redirect: the shell runs its last command in its own process, redirect and all.
  opener(
    "streams",
    "a=$(/bin/readlink /proc/$$/fd/0); b=$(/bin/readlink /proc/$$/fd/1); c=$(/bin/readlink /proc/$$/fd/2); "
    "printf '%s\\n' \"$a\" \"$b\" \"$c\" > ../streams.txt"
  );
  fs::create_directories(root / "decoy" / "xdg-open");
  fs::current_path(root / "cwd");
  const auto open = [](const std::string& searched) {
    ::setenv("PATH", searched.c_str(), 1);
    return platform::process::OpenInBrowser("https://faf.test/device");
  };

  const auto found = open((root / "decoy").string() + "::.:" + (root / "found").string());
  EXPECT_TRUE(found) << (found ? "" : found.error());
  EXPECT_EQ(firstLine(opened), "https://faf.test/device");
  EXPECT_FALSE(fs::exists(local)); // the working folder's, through "" or "."

  // The opener gets /dev/null on all three streams, also when the game was started without standard input.
  {
    struct ClosedInput
    {
      int saved = ::dup(0);
      ClosedInput()
      {
        (void)::close(0);
      }
      ~ClosedInput()
      {
        if (saved >= 0) {
          (void)::dup2(saved, 0);
          (void)::close(saved);
        }
      }
    };
    const ClosedInput closed;
    const auto quiet = open((root / "streams").string());
    EXPECT_TRUE(quiet) << (quiet ? "" : quiet.error());
  }
  std::vector<std::string> streams;
  std::ifstream recorded(root / "streams.txt");
  for (std::string line; std::getline(recorded, line);) {
    streams.push_back(line);
  }
  EXPECT_EQ(streams, (std::vector<std::string>{"/dev/null", "/dev/null", "/dev/null"}));

  const auto failed = open((root / "fails").string());
  ASSERT_FALSE(failed);
  EXPECT_EQ(failed.error(), (root / "fails" / "xdg-open").string() + " ended with 4");
  const auto none = open(".");
  ASSERT_FALSE(none);
  EXPECT_EQ(none.error(), "no xdg-open on PATH");

  fs::remove(opened, ignored);
  const auto began = std::chrono::steady_clock::now();
  const auto running = open((root / "browser").string());
  EXPECT_TRUE(running) << (running ? "" : running.error());
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(9)); // its 5 s, with room for a slow runner
  bool written = false;
  for (int i = 0; i < 100 && !written; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    written = firstLine(opened) == "https://faf.test/device";
  }
  EXPECT_TRUE(written) << "the opener was ended before it handed the page on";
}
#endif

/**
 * FAF's .fafreplay: a JSON header line, then the replay stream as zstd or as base64 of a big-endian length and zlib.
 */
TEST(
  OnlineFafReplay,
  DecodesBothBodiesAndRefusesDamage
)
{
  std::string stream;
  for (int i = 0; i < 5000; ++i) {
    stream += static_cast<char>((i * 7) % 251);
  }
  stream += std::string("Supreme Commander v1.50.3841\0", 29);

  // Older files: base64(length, big-endian + zlib).
  uLongf packedSize = compressBound(static_cast<uLong>(stream.size()));
  std::string packed(packedSize, '\0');
  ASSERT_EQ(
    compress(
      reinterpret_cast<Bytef*>(packed.data()),
      &packedSize,
      reinterpret_cast<const Bytef*>(stream.data()),
      static_cast<uLong>(stream.size())
    ),
    Z_OK
  );
  packed.resize(packedSize);
  const std::uint32_t length = static_cast<std::uint32_t>(stream.size());
  std::string blob;
  blob += static_cast<char>((length >> 24) & 0xFF);
  blob += static_cast<char>((length >> 16) & 0xFF);
  blob += static_cast<char>((length >> 8) & 0xFF);
  blob += static_cast<char>(length & 0xFF);
  blob += packed;
  static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string base64;
  for (std::size_t i = 0; i < blob.size(); i += 3) {
    const std::uint32_t chunk = (static_cast<std::uint32_t>(static_cast<unsigned char>(blob[i])) << 16) |
      (i + 1 < blob.size() ? static_cast<unsigned char>(blob[i + 1]) << 8 : 0) |
      (i + 2 < blob.size() ? static_cast<unsigned char>(blob[i + 2]) : 0);
    base64 += kAlphabet[(chunk >> 18) & 63];
    base64 += kAlphabet[(chunk >> 12) & 63];
    base64 += i + 1 < blob.size() ? kAlphabet[(chunk >> 6) & 63] : '=';
    base64 += i + 2 < blob.size() ? kAlphabet[chunk & 63] : '=';
  }
  const std::string zlibFile =
    "{\"uid\": 12345, \"title\": \"test game\", \"mapname\": \"scmp_009\", \"featured_mod\": \"faf\"}\n" + base64;
  const auto older = scfa::online::DecodeFafReplay(zlibFile);
  ASSERT_TRUE(older) << older.error();
  EXPECT_EQ(older->header.String("title"), "test game");
  EXPECT_EQ(older->header.String("uid"), "12345");
  EXPECT_EQ(older->stream, stream);

  // Newer files: a zstd frame, the header saying so.
  std::string frame(ZSTD_compressBound(stream.size()), '\0');
  const std::size_t frameSize = ZSTD_compress(frame.data(), frame.size(), stream.data(), stream.size(), 3);
  ASSERT_EQ(ZSTD_isError(frameSize), 0u);
  frame.resize(frameSize);
  const std::string zstdFile = "{\"uid\": 7, \"compression\": \"zstd\", \"mapname\": \"scmp_009\"}\n" + frame;
  const auto newer = scfa::online::DecodeFafReplay(zstdFile);
  ASSERT_TRUE(newer) << newer.error();
  EXPECT_EQ(newer->stream, stream);
  const auto header = scfa::online::ReadFafReplayHeader(zstdFile);
  ASSERT_TRUE(header);
  EXPECT_EQ(header->String("mapname"), "scmp_009");

  // Damage: cut short, no header, not base64.
  EXPECT_FALSE(scfa::online::DecodeFafReplay(zstdFile.substr(0, zstdFile.size() - 20)));
  EXPECT_FALSE(scfa::online::DecodeFafReplay(zlibFile.substr(0, zlibFile.size() - 40)));
  EXPECT_FALSE(scfa::online::DecodeFafReplay("Supreme Commander replay"));
  EXPECT_FALSE(scfa::online::DecodeFafReplay("{\"uid\": 1}\n!!!not base64!!!"));
}

/**
 * The replay vault's filters (#634): FAF's Java and Rust clients' clauses, a name typed in part looked up among the
 * players first and searched by their ids, the dates (none for one game by its id), and the orders allowed.
 */
TEST(
  OnlineFafVault,
  ReplaySearchFilters
)
{
  const auto decoded = [](const std::string& url) {
    std::string out;
    for (std::size_t i = 0; i < url.size(); ++i) {
      if (url[i] == '%' && i + 2 < url.size()) {
        out += static_cast<char>(std::stoi(url.substr(i + 1, 2), nullptr, 16));
        i += 2;
      } else {
        out += url[i];
      }
    }
    return out;
  };
  const auto has = [](const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
  };

  scfa::online::ReplayQuery query;
  query.player = "Seraphim-Noob";
  query.playerIds = {"501", "12x", "77"}; // ids win over the login; a non-number is dropped
  query.mapAuthor = "Gyle";
  query.title = "no rush";
  query.host = "Petric";
  query.featuredMod = "ladder1v1";
  query.leaderboard = "ladder_1v1";
  query.faction = "cybran";
  query.victoryCondition = "Domination";
  query.rankedMapOnly = true;
  query.minRating = 1200;
  query.maxRating = 1800;
  query.minMinutes = 10;
  query.maxMinutes = 45;
  query.minReviewScore = 3.5;
  query.mapMinPlayers = 2;
  query.mapMaxPlayers = 8;
  query.after = "2026-01-02";
  query.before = "2026-03-04T05:06:07Z";
  query.sort = "-replayTicks";
  const std::string url = decoded(scfa::online::ReplaySearchUrl("https://api.example", query));
  EXPECT_TRUE(has(url, "sort=-replayTicks&")) << url;
  EXPECT_TRUE(has(url, "playerStats.player.id=in=(\"501\",\"77\")")) << url;
  EXPECT_FALSE(has(url, "playerStats.player.login")) << url;
  EXPECT_TRUE(has(url, "mapVersion.map.author.login==\"*Gyle*\"")) << url;
  EXPECT_TRUE(has(url, "name==\"*no rush*\"")) << url;
  EXPECT_TRUE(has(url, "host.login==\"*Petric*\"")) << url;
  EXPECT_TRUE(has(url, "featuredMod.technicalName==\"ladder1v1\"")) << url;
  EXPECT_TRUE(has(url, "playerStats.ratingChanges.leaderboard.technicalName==\"ladder_1v1\"")) << url;
  EXPECT_TRUE(has(url, "playerStats.faction==\"CYBRAN\"")) << url;
  EXPECT_TRUE(has(url, "victoryCondition==\"DOMINATION\"")) << url;
  EXPECT_TRUE(has(url, "mapVersion.ranked==\"true\"")) << url;
  // Displayed rating + 300 = the mean, as both clients bridge it; minutes in ticks (600 a minute).
  EXPECT_TRUE(has(url, "playerStats.ratingChanges.meanBefore=ge=\"1500\"")) << url;
  EXPECT_TRUE(has(url, "playerStats.ratingChanges.meanBefore=le=\"2100\"")) << url;
  EXPECT_TRUE(has(url, "replayTicks=ge=\"6000\"")) << url;
  EXPECT_TRUE(has(url, "replayTicks=le=\"27000\"")) << url;
  EXPECT_TRUE(has(url, "reviewsSummary.averageScore=ge=\"3.5\"")) << url;
  EXPECT_TRUE(has(url, "mapVersion.maxPlayers=ge=\"2\"")) << url;
  EXPECT_TRUE(has(url, "mapVersion.maxPlayers=le=\"8\"")) << url;
  // A bare day from its start; a whole time as it is.
  EXPECT_TRUE(has(url, "startTime=ge=\"2026-01-02T00:00:00Z\"")) << url;
  EXPECT_TRUE(has(url, "startTime=le=\"2026-03-04T05:06:07Z\"")) << url;

  // Nothing else gets in: an unknown faction, victory or order, a date that isn't one.
  scfa::online::ReplayQuery odd;
  odd.faction = "Cybran\";drop";
  odd.victoryCondition = "WIN";
  odd.after = "yesterday";
  odd.sort = "-startTime;id";
  const std::string oddUrl = decoded(scfa::online::ReplaySearchUrl("https://api.example", odd));
  EXPECT_TRUE(oddUrl.starts_with("https://api.example/data/game?sort=-startTime&")) << oddUrl;
  EXPECT_FALSE(has(oddUrl, "filter=")) << oddUrl;

  // One game by its id: no date bound hides an old game.
  scfa::online::ReplayQuery one;
  one.id = "123";
  one.after = "2026-01-02";
  const std::string oneUrl = decoded(scfa::online::ReplaySearchUrl("https://api.example", one));
  EXPECT_TRUE(has(oneUrl, "filter=id==\"123\"")) << oneUrl;
  EXPECT_FALSE(has(oneUrl, "startTime=ge")) << oneUrl;

  for (const std::string& sort : scfa::online::ReplaySorts()) {
    scfa::online::ReplayQuery sorted;
    sorted.sort = sort;
    EXPECT_TRUE(has(decoded(scfa::online::ReplaySearchUrl("https://api.example", sorted)), "sort=" + sort + "&"))
      << sort;
  }

  // A name in part: the players table, logins and ids only, at most 100.
  const std::string players = decoded(scfa::online::PlayerSearchUrl("https://api.example", " Tex*\" ", 500));
  EXPECT_TRUE(players.starts_with("https://api.example/data/player?filter=login==\"*Tex*\"&")) << players;
  EXPECT_TRUE(has(players, "fields[player]=login")) << players;
  EXPECT_TRUE(has(players, "page[size]=100")) << players;
  scfa::online::VaultPage found;
  const auto rows = scfa::online::ReadPlayerPage(
    R"({"data":[{"type":"player","id":"7","attributes":{"login":"Tex"}},{"type":"player","id":"x",)"
    R"("attributes":{"login":"Bad"}},{"type":"player","id":"8","attributes":{"login":"TexMex"}}],)"
    R"("meta":{"page":{"totalPages":1,"totalRecords":2}}})",
    &found
  );
  ASSERT_TRUE(rows) << rows.error();
  ASSERT_EQ(rows->size(), 2u);
  EXPECT_EQ((*rows)[0].id, "7");
  EXPECT_EQ((*rows)[1].login, "TexMex");
  EXPECT_EQ(found.totalRecords, 2);
  EXPECT_FALSE(scfa::online::ReadPlayerPage(R"({"errors":[{"detail":"bad filter"}]})"));

  EXPECT_EQ(scfa::online::IsoTime(0), "1970-01-01T00:00:00Z");
  EXPECT_EQ(scfa::online::IsoTime(scfa::online::IsoSeconds("2026-12-14T07:08:09Z")), "2026-12-14T07:08:09Z");
}

/**
 * FAF's replay and mod vaults: the queries as the FAF clients send them, and their JSON:API answers read into rows.
 */
TEST(
  OnlineFafVault,
  BuildsQueriesAndReadsPages
)
{
  scfa::online::ReplayQuery replays;
  replays.player = "Seraphim\"-Noob*";
  replays.map = "seton";
  replays.ratedOnly = true;
  const std::string replayUrl = scfa::online::ReplaySearchUrl("https://api.example", replays);
  EXPECT_TRUE(replayUrl.starts_with("https://api.example/data/game?sort=-startTime&page%5Bsize%5D=30")) << replayUrl;
  EXPECT_NE(replayUrl.find("page%5Btotals%5D&"), std::string::npos) << replayUrl;
  // The quote and the star from the search box are gone; the clauses are joined with ';' in parentheses. The login
  // is matched whole: a part of it would be a match over every game's players that runs past the timeout (#634).
  EXPECT_NE(replayUrl.find("playerStats.player.login%3D%3D%22Seraphim-Noob%22"), std::string::npos) << replayUrl;
  EXPECT_EQ(replayUrl.find("%2ASeraphim"), std::string::npos) << replayUrl;
  EXPECT_NE(replayUrl.find("validity%3D%3D%22VALID%22"), std::string::npos) << replayUrl;

  const std::string gamePage =
    R"({"data":[{"type":"game","id":"12345","attributes":{"name":"all welcome","startTime":"2026-01-01T12:00:00Z",)"
    R"("endTime":"2026-01-01T12:30:00Z","replayTicks":12345,"replayAvailable":true,"validity":"VALID"},)"
    R"("relationships":{"mapVersion":{"data":{"type":"mapVersion","id":"9"}},"featuredMod":{"data":{"type":)"
    R"("featuredMod","id":"1"}},"playerStats":{"data":[{"type":"gamePlayerStats","id":"100"},{"type":)"
    R"("gamePlayerStats","id":"101"}]},"reviewsSummary":{"data":{"type":"gameReviewsSummary","id":"12345"}}}}],)"
    R"("included":[{"type":"mapVersion","id":"9","attributes":{"folderName":"scmp_009"},"relationships":{"map":)"
    R"({"data":{"type":"map","id":"77"}}}},{"type":"map","id":"77","attributes":{"displayName":"Seton's Clutch"}},)"
    R"({"type":"featuredMod","id":"1","attributes":{"technicalName":"faf"}},{"type":"gamePlayerStats","id":"100",)"
    R"("attributes":{"team":2,"faction":1,"result":"VICTORY","score":3210},"relationships":{"player":{"data":)"
    R"({"type":"player","id":"500"}},"ratingChanges":{"data":[{"type":"leaderboardRatingJournal","id":"700"}]}}},)"
    R"({"type":"gamePlayerStats","id":"101","attributes":{"team":3,"faction":"CYBRAN","beforeMean":1500.0,)"
    R"("beforeDeviation":200.0},"relationships":{"player":{"data":{"type":"player","id":"501"}}}},)"
    R"({"type":"player","id":"500","attributes":{"login":"Seraphim-Noob"}},{"type":"player","id":"501",)"
    R"("attributes":{"login":"Other"}},{"type":"leaderboardRatingJournal","id":"700","attributes":{"meanBefore":)"
    R"(1600.0,"deviationBefore":100.0,"meanAfter":1615.0,"deviationAfter":98.0}},{"type":"gameReviewsSummary",)"
    R"("id":"12345","attributes":{"averageScore":4.5,"reviews":2}}],"meta":{"page":{"number":1,"totalPages":7,)"
    R"("totalRecords":201}}})";
  scfa::online::VaultPage page;
  const auto games = scfa::online::ReadReplayPage(gamePage, &page);
  ASSERT_TRUE(games) << games.error();
  ASSERT_EQ(games->size(), 1u);
  const auto& game = games->front();
  EXPECT_EQ(game.id, "12345");
  EXPECT_EQ(game.title, "all welcome");
  EXPECT_EQ(game.mapFolder, "scmp_009");
  EXPECT_EQ(game.mapName, "Seton's Clutch");
  EXPECT_EQ(game.featuredMod, "faf");
  EXPECT_NEAR(game.seconds, 1234.5, 0.01);
  EXPECT_TRUE(game.replayAvailable);
  EXPECT_NEAR(game.reviewScore, 4.5, 0.01);
  ASSERT_EQ(game.players.size(), 2u);
  EXPECT_EQ(game.players[0].login, "Seraphim-Noob");
  EXPECT_EQ(game.players[0].team, 2);
  EXPECT_EQ(game.players[0].rating, 1300); // the journal: 1600 - 3 * 100
  EXPECT_EQ(game.players[1].rating, 900);  // the stat's own: 1500 - 3 * 200
  EXPECT_TRUE(game.players[0].changed);
  EXPECT_EQ(game.players[0].ratingAfter, 1321); // the journal after the game: 1615 - 3 * 98
  EXPECT_FALSE(game.players[1].changed);
  EXPECT_NEAR(game.wallSeconds, 1800.0, 0.5); // 12:00 to 12:30
  EXPECT_NEAR(scfa::online::IsoSeconds("1970-01-02T00:00:10Z"), 86410.0, 0.5);
  EXPECT_EQ(scfa::online::IsoSeconds("not a time"), 0.0);
  EXPECT_EQ(game.players[1].faction, "CYBRAN");
  EXPECT_EQ(page.totalPages, 7);
  EXPECT_EQ(page.totalRecords, 201);
  EXPECT_EQ(scfa::online::ReplayDownloadUrl("https://replay.example", "12345"), "https://replay.example/12345");
  EXPECT_EQ(
    scfa::online::ReplayFileUrl("https://c.example", "28260512"),
    "https://c.example/replays/0/28/26/5/28260512.fafreplay"
  );
  EXPECT_EQ(scfa::online::ReplayFileUrl("https://c.example", "../1"), "");

  scfa::online::ModQuery mods;
  mods.name = "supreme economy";
  mods.type = "UI";
  const std::string modUrl = scfa::online::ModSearchUrl("https://api.example", mods);
  EXPECT_NE(modUrl.find("latestVersion.hidden%3D%3D%22false%22"), std::string::npos) << modUrl;
  EXPECT_NE(modUrl.find("displayName%3D%3D%22%2Asupreme%2A%22"), std::string::npos) << modUrl;
  EXPECT_NE(modUrl.find("displayName%3D%3D%22%2Aeconomy%2A%22"), std::string::npos) << modUrl;
  EXPECT_NE(modUrl.find("latestVersion.type%3D%3D%22UI%22"), std::string::npos) << modUrl;
  // Somebody's new mod is found by their name too, and among the newest.
  EXPECT_NE(
    modUrl.find(
      "%28displayName%3D%3D%22%2Aeconomy%2A%22%2Cauthor%3D%3D%22%2Aeconomy%2A%22%2C"
      "uploader.login%3D%3D%22%2Aeconomy%2A%22%29"
    ),
    std::string::npos
  ) << modUrl;
  EXPECT_NE(modUrl.find("sort=-reviewsSummary.lowerBound"), std::string::npos) << modUrl;
  mods.name = "Ann's";
  const std::string quoteUrl = scfa::online::ModSearchUrl("https://api.example", mods);
  EXPECT_NE(quoteUrl.find("displayName%3D%3D%22%2AAnn%2A%22"), std::string::npos) << quoteUrl;
  EXPECT_NE(quoteUrl.find("displayName%3D%3D%22%2As%2A%22"), std::string::npos) << quoteUrl;
  mods.sort = "-latestVersion.createTime";
  EXPECT_NE(
    scfa::online::ModSearchUrl("https://api.example", mods).find("sort=-latestVersion.createTime"), std::string::npos
  );

  const std::string modPage =
    R"({"data":[{"type":"mod","id":"3","attributes":{"displayName":"Supreme Economy","author":"Crotalus",)"
    R"("recommended":true},"relationships":{"latestVersion":{"data":{"type":"modVersion","id":"30"}},)"
    R"("uploader":{"data":{"type":"player","id":"9"}},"reviewsSummary":{"data":{"type":"modReviewsSummary",)"
    R"("id":"3"}}}}],"included":[{"type":"modVersion","id":"30","attributes":{"uid":"89BF1572-9EA8-11DC-1313-)"
    R"(635F56D89591","version":"4","description":"Economy at a glance","type":"UI","ranked":true,"downloadUrl":)"
    R"("https://content.example/mods/supreme_economy.v0004.zip","thumbnailUrl":"https://content.example/t.png"}},)"
    R"({"type":"player","id":"9","attributes":{"login":"uploader1"}},{"type":"modReviewsSummary","id":"3",)"
    R"("attributes":{"averageScore":4.8,"reviews":40}}]})";
  const auto found = scfa::online::ReadModPage(modPage);
  ASSERT_TRUE(found) << found.error();
  ASSERT_EQ(found->size(), 1u);
  EXPECT_EQ(found->front().name, "Supreme Economy");
  EXPECT_EQ(found->front().uploader, "uploader1");
  EXPECT_EQ(found->front().uid, "89BF1572-9EA8-11DC-1313-635F56D89591");
  EXPECT_EQ(found->front().type, "UI");
  EXPECT_TRUE(found->front().recommended);
  EXPECT_EQ(found->front().reviews, 40);
  EXPECT_EQ(found->front().downloadUrl, "https://content.example/mods/supreme_economy.v0004.zip");

  EXPECT_FALSE(scfa::online::ReadModPage("not json"));
  EXPECT_FALSE(scfa::online::ReadReplayPage(R"({"errors":[{"detail":"bad filter"}]})"));
}

/**
 * A match's map from FAF's content server, named as FAF's client names it (MapService.getDownloadUrl: lower case,
 * escaped, <content>/maps/<folder>.zip); a generated map isn't there.
 */
TEST(
  OnlineVault,
  AMapDownloadsFromTheContentServerByItsFolderName
)
{
  using scfa::online::MapContentUrl;
  EXPECT_EQ(
    MapContentUrl("https://content.example", "Dualgap_Adaptive.v0014", "", ".zip"),
    "https://content.example/maps/dualgap_adaptive.v0014.zip"
  );
  EXPECT_EQ(
    MapContentUrl("https://content.example", "SCMP_009", "previews/small/", ".png"),
    "https://content.example/maps/previews/small/scmp_009.png"
  );
  // Spaces and other characters escaped (a folder such as "phenom spartiate v2"), non-ASCII byte by byte.
  EXPECT_EQ(
    MapContentUrl("https://c", "phenom spartiate v2", "", ".zip"), "https://c/maps/phenom%20spartiate%20v2.zip"
  );
  EXPECT_EQ(MapContentUrl("https://c", "seton's_clutch", "", ".zip"), "https://c/maps/seton%27s_clutch.zip");
  EXPECT_EQ(MapContentUrl("https://c", "\xC3\xA9t\xC3\xA9", "", ".zip"), "https://c/maps/%C3%A9t%C3%A9.zip");
  // Nothing to download: a generated map (FAF's map generator makes it), no name, or a name no folder has.
  EXPECT_EQ(MapContentUrl("https://c", "neroxis_map_generator_1.21.2_2flgorxwbnh6a_bafq", "", ".zip"), "");
  EXPECT_EQ(MapContentUrl("https://c", "", "", ".zip"), "");
  EXPECT_EQ(MapContentUrl("https://c", std::string(201, 'a'), "", ".zip"), "");
}

/**
 * The game starting itself again on another featured mod: its own path and switches, and a start that doesn't wait.
 */
TEST(
  OnlinePlatformProcess,
  StartsAProgramWithoutWaitingAndKnowsItsOwnPath
)
{
  const auto self = platform::process::CurrentProgram();
  ASSERT_TRUE(self) << self.error();
  EXPECT_TRUE(std::filesystem::exists(*self)) << *self;
  EXPECT_NE(std::filesystem::path(*self).filename().string().find("scfa_online_tests"), std::string::npos) << *self;
  for (const std::string& argument : platform::process::CurrentArgs()) {
    EXPECT_NE(argument, *self); // the program itself isn't among its arguments
  }

  // Its name alone, so in the folder that both programs run in: the path of a folder can have a space.
  const std::filesystem::path marker = "scfa-online-start-" + std::to_string(std::random_device{}()) + ".txt";
  std::error_code ignored;
  std::filesystem::remove(marker, ignored);
#if SCFA_PLATFORM_WINDOWS
  const char* const comspec = std::getenv("ComSpec");
  const std::string shell = comspec != nullptr ? comspec : "C:\\Windows\\System32\\cmd.exe";
  // cmd takes the rest of its line as it is: no quotes around the name.
  const std::vector<std::string> write{"/c", "ping -n 2 127.0.0.1 >nul & echo started>" + marker.string()};
  const std::string missing = "C:\\no\\such\\program.exe";
#else
  const std::string shell = "/bin/sh";
  const std::vector<std::string> write{"-c", "sleep 1; echo started > '" + marker.string() + "'"};
  const std::string missing = "/no/such/program";
#endif
  const auto began = std::chrono::steady_clock::now();
  const auto started = platform::process::Start(shell, write);
  ASSERT_TRUE(started) << started.error();
  // Back before the program's one-second pause is over: it didn't wait.
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::milliseconds(800));
  bool written = false;
  for (int i = 0; i < 100 && !written; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    written = std::filesystem::exists(marker);
  }
  EXPECT_TRUE(written) << marker.string();
  std::this_thread::sleep_for(std::chrono::milliseconds(200)); // the shell finishes its write
  std::filesystem::remove(marker, ignored);
  EXPECT_FALSE(platform::process::Start(missing, {}));
}

namespace
{
  template <class Done>
  bool WaitUntil(
    Done done,
    std::chrono::milliseconds limit = std::chrono::seconds(10)
  )
  {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!done() && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return done();
  }
} // namespace

TEST(
  OnlineFafLobby,
  SignsInWithTheExactSessionAndKeepsTheGameList
)
{
  const std::string session = "9007199254740993";
  std::atomic<bool> ponged{false};
  EchoServer server(false, [&](const std::string& received) -> std::vector<std::string> {
    const auto message = scfa::online::ParseJson(received.substr(0, received.find('\n')));
    if (!message) {
      return {};
    }
    const std::string command = message->String("command");
    if (command == "ask_session") {
      return {R"({"command":"session","session":)" + session + "}\n"};
    }
    if (command == "auth") {
      return {
        R"({"command":"welcome","me":{"id":346886,"login":"Tester"}})"
        "\n",
        R"({"command":"game_info","games":[)"
        R"({"uid":101,"title":"One","featured_mod":"faf","state":"open","num_players":1,"max_players":8,)"
        R"("mapname":"scmp_009","host":"Tester","rating_type":"global","visibility":"public","password_protected":false,)"
        R"("sim_mods":{}},)"
        R"({"uid":102,"title":"Two","featured_mod":"coop","state":"playing","num_players":2,"max_players":4,)"
        R"("mapname":"x","host":"B","rating_type":"global","visibility":"public","password_protected":true,)"
        R"("rating_min":800,"rating_max":null,"sim_mods":{"abc":"Mod A","def":"Mod B"},)"
        R"("hosted_at":"2026-12-04T03:05:44.123456+00:00","launched_at":1796353900.25},)"
        R"({"uid":104,"title":"Three","featured_mod":"coop","state":"open","hosted_at":"2026-12-04T05:05:44+02:00"},)"
        R"({"uid":105,"title":"Four","featured_mod":"coop","state":"playing","hosted_at":null},)"
        R"({"uid":106,"title":"Five","featured_mod":"coop","state":"open","hosted_at":"yesterday"},)"
        R"({"uid":107,"title":"Six","featured_mod":"coop","state":"open","hosted_at":"2026-13-04T03:05:44Z"}]})"
        "\n",
        // Two messages in one frame: a game closes, and the lobby asks for a pong.
        R"({"command":"game_info","uid":101,"state":"closed"})"
        "\n"
        R"({"command":"ping"})"
        "\n",
        R"({"command":"notice","style":"info","text":"hello"})"
        "\n",
      };
    }
    if (command == "pong") {
      ponged = true;
      return {};
    }
    if (command == "game_host") {
      return {R"({"command":"game_info","uid":104,"state":"playing","visibility":"friends"})"
              "\n"
              R"({"command":"game_info","uid":105,"state":"closed"})"
              "\n"
              R"({"command":"game_launch","uid":103,"mod":"faf","args":["/numgames",5]})"
              "\n"};
    }
    return {};
  });
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  settings.version = "1.2.3";
  scfa::online::FafServerSession lobby(settings);
  const auto first = lobby.Watch("101");
  const auto never = lobby.Watch("999");
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(
    WaitUntil([&] {
    return lobby.GetState() == scfa::online::FafServerSession::State::SignedIn;
  })
  ) << lobby.Message();
  EXPECT_EQ(lobby.Login(), "Tester");
  EXPECT_EQ(lobby.PlayerId(), "346886");
  ASSERT_TRUE(WaitUntil([&] {
    return ponged.load() && lobby.Games().size() == 5u;
  }));
  EXPECT_TRUE(lobby.GameListReady());
  const auto second = lobby.Watch("105");
  const auto open = lobby.Watch("104");
  const auto openRevision = lobby.OpenGamesRevision();
  const auto openGames = lobby.Games(true);
  ASSERT_EQ(openGames.size(), 3u); // 104, 106 and 107; 101 closed, 102 and 105 are playing
  EXPECT_EQ(openGames.front().uid, "104");
  EXPECT_EQ(openGames.back().uid, "107");
  EXPECT_GT(openRevision, 0u);
  EXPECT_EQ(openRevision, lobby.OpenGamesRevision());
  const auto games = lobby.Games();
  ASSERT_EQ(games.size(), 5u);
  EXPECT_EQ(games[0].uid, "102");
  EXPECT_EQ(games[0].featuredMod, "coop");
  EXPECT_EQ(games[0].state, "playing");
  EXPECT_TRUE(games[0].passwordProtected);
  EXPECT_EQ(games[0].ratingMin, 800.0);
  EXPECT_FALSE(games[0].ratingMax);
  ASSERT_EQ(games[0].simMods.size(), 2u);
  EXPECT_EQ(games[0].simMods[0].first, "abc");
  EXPECT_EQ(games[0].simMods[0].second, "Mod A");
  EXPECT_EQ(games[0].simMods[1].second, "Mod B");
  // When the host opened it: 2026-12-04 03:05:44 UTC, also written in another zone; none, or not a time, is none.
  EXPECT_EQ(games[0].hostedAt, 1796353544);
  EXPECT_EQ(games[0].launchedAt, 1796353900.25);
  // The test lobby's HTTP Date is 299.75 seconds after launch, regardless of the machine's clock.
  ASSERT_TRUE(games[0].playingSeconds);
  EXPECT_NEAR(*games[0].playingSeconds, 299.75, 10.0);
  EXPECT_FALSE(games[1].playingSeconds);
  EXPECT_FALSE(games[1].launchedAt);
  EXPECT_EQ(games[1].hostedAt, 1796353544);
  EXPECT_FALSE(games[2].hostedAt);
  ASSERT_TRUE(games[2].playingSeconds);
  EXPECT_LT(*games[2].playingSeconds, 10.0);
  EXPECT_FALSE(games[3].hostedAt);
  EXPECT_FALSE(games[4].hostedAt);

  scfa::online::FafHostRequest request;
  request.title = "Mine";
  request.mapname = "scmp_009";
  ASSERT_TRUE(lobby.HostGame(request));
  std::vector<scfa::online::JsonNode> messages;
  ASSERT_TRUE(WaitUntil([&] {
    for (auto& message : lobby.TakeMessages()) {
      messages.push_back(std::move(message));
    }
    return !messages.empty() && messages.back().String("command") == "game_launch";
  }));
  EXPECT_EQ(messages.front().String("command"), "welcome");
  EXPECT_EQ(messages.back().Get("uid")->text, "103");
  // Two matches' own games: known after they closed, whether they were listed after Watch (101) or before (105).
  ASSERT_TRUE(first->Get());
  EXPECT_EQ(first->Get()->title, "One");
  ASSERT_TRUE(second->Get());
  EXPECT_EQ(second->Get()->title, "Four");
  ASSERT_TRUE(second->Get()->playingSeconds);
  EXPECT_LT(*second->Get()->playingSeconds, 10.0); // by the lobby's clock, as Games() has it
  ASSERT_TRUE(open->Get());
  EXPECT_EQ(open->Get()->state, "playing"); // the lobby's last word, not its first
  EXPECT_FALSE(never->Get());
  EXPECT_EQ(lobby.Watch("101"), first); // who watches the same game shares it
  EXPECT_GT(lobby.OpenGamesRevision(), openRevision);
  const auto remaining = lobby.Games(true);
  ASSERT_EQ(remaining.size(), 2u);
  EXPECT_EQ(remaining.front().uid, "106");
  EXPECT_EQ(remaining.back().uid, "107");
  EXPECT_TRUE(lobby.Message().contains("hello")) << lobby.Message();
  lobby.Disconnect();

  const auto received = server.Received();
  ASSERT_GE(received.size(), 4u);
  EXPECT_EQ(received[0], "{\"command\":\"ask_session\",\"version\":\"1.2.3\",\"user_agent\":\"scfa-re-client\"}\n");
  EXPECT_EQ(
    received[1], "{\"command\":\"auth\",\"token\":\"ACCESS\",\"unique_id\":\"test-uid\",\"session\":" + session + "}\n"
  );
  EXPECT_EQ(received[2], "{\"command\":\"pong\"}\n");
  EXPECT_EQ(
    received[3],
    "{\"command\":\"game_host\",\"request_id\":\"scfa-game\",\"title\":\"Mine\",\"mod\":\"faf\",\"mapname\":\"scmp_"
    "009\","
    "\"visibility\":\"public\",\"enforce_rating_range\":false,\"access\":\"public\",\"options\":[],\"version\":0}\n"
  );
}

/**
 * FAF's message broker and game service refuse a request to host or join with messages of their own.
 */
TEST(
  OnlineFafLobby,
  ReadsWhyFafRefusedAGame
)
{
  using namespace scfa::online;
  const auto refusal = [](const char* const text) {
    const auto message = ParseJson(text);
    return message ? FafServerSession::GameRefusal(*message) : std::string("not JSON");
  };
  EXPECT_EQ(
    refusal(R"({"command":"game_host_failed","request_id":"x","reason":"title_not_ascii"})"), "title_not_ascii"
  );
  EXPECT_EQ(refusal(R"({"command":"game_join_failed","reason":"bad_password","uid":5})"), "bad_password");
  EXPECT_EQ(
    refusal(
      R"({"command":"failed_message","request_id":"scfa-game","message":"Invalid message received",)"
      R"("message_key":"message.invalid","errors":["required property 'access' not found"]})"
    ),
    "Invalid message received; required property 'access' not found"
  );
  EXPECT_EQ(
    refusal(R"({"command":"failed_message","request_id":"scfa-game","message":"Invalid message received"})"),
    "Invalid message received"
  );
  EXPECT_EQ(
    refusal(R"({"command":"notice","style":"error","text":"Title must not be empty."})"), "Title must not be empty."
  );
  // About another message of ours, or none of these. A notice of another style is news, not a refusal.
  EXPECT_EQ(refusal(R"({"command":"notice","style":"info","text":"The server restarts soon."})"), "");
  EXPECT_EQ(refusal(R"({"command":"failed_message","request_id":"7f3a","message":"Invalid message received"})"), "");
  EXPECT_EQ(refusal(R"({"command":"game_launch","uid":5})"), "");
}

TEST(
  OnlineFafLobby,
  DistinguishesAnEmptyGameListFromOneThatHasNotArrived
)
{
  using namespace scfa::online;
  EchoServer server(false, [](const std::string& text) -> std::vector<std::string> {
    const auto message = ParseJson(text.substr(0, text.find('\n')));
    const std::string command = message ? message->String("command") : "";
    if (command == "ask_session") {
      return {R"({"command":"session","session":42})"
              "\n"};
    }
    if (command == "auth") {
      return {R"({"command":"welcome","me":{"id":1,"login":"Tester"}})"
              "\n"};
    }
    if (command == "send_list") {
      return {R"({"command":"game_info","games":[]})"
              "\n"};
    }
    return {};
  });
  FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.GetState() == FafServerSession::State::SignedIn;
  }));
  EXPECT_FALSE(lobby.GameListReady());
  const auto revision = lobby.OpenGamesRevision();
  ASSERT_TRUE(lobby.Send(JsonObject({{"command", JsonString("send_list")}})));
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.GameListReady();
  }));
  EXPECT_TRUE(lobby.Games().empty());
  EXPECT_EQ(lobby.OpenGamesRevision(), revision);
  lobby.Disconnect();
  EXPECT_FALSE(lobby.GameListReady());
}

/**
 * The launcher keeps its list of games as long as nothing in it changed, and each player in it is marked as a friend or
 * not. Who is a friend can come after the games.
 */
TEST(
  OnlineFafSocial,
  FriendsThatComeAfterTheGamesAreANewRevision
)
{
  using namespace scfa::online;
  EchoServer server(false, [](const std::string& text) -> std::vector<std::string> {
    const auto message = ParseJson(text.substr(0, text.find('\n')));
    const std::string command = message ? message->String("command") : "";
    if (command == "ask_session") {
      return {R"({"command":"session","session":42})"
              "\n"};
    }
    if (command == "auth") {
      return {
        R"({"command":"welcome","me":{"id":1,"login":"Tester"}})"
        "\n",
        R"({"command":"game_info","games":[{"uid":7,"title":"One","featured_mod":"faf","state":"open"}]})"
        "\n",
      };
    }
    if (command == "send_social") {
      return {R"({"command":"social","friends":[21,22],"foes":[31]})"
              "\n"};
    }
    return {};
  });
  FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.Games(true).size() == 1u;
  }));
  FafSocial social;
  const auto games = lobby.OpenGamesRevision();
  const auto before = social.Revision();
  ASSERT_TRUE(lobby.Send(JsonObject({{"command", JsonString("send_social")}})));
  ASSERT_TRUE(WaitUntil([&] {
    for (const JsonNode& message : lobby.TakeMessages()) {
      if (message.String("command") == "social") {
        social.Read(message);
      }
    }
    return !social.Friends().empty();
  }));
  EXPECT_NE(social.Revision(), before);
  EXPECT_EQ(lobby.OpenGamesRevision(), games); // the games alone don't tell that a mark changed
  EXPECT_EQ(social.Friends(), (std::set<std::string>{"21", "22"}));
  EXPECT_EQ(social.Foes(), (std::set<std::string>{"31"}));
  lobby.Disconnect();
}

TEST(
  OnlineFafSocial,
  EachChangeIsANewRevisionAndNobodyIsFriendAndFoe
)
{
  using scfa::online::ParseJson;
  scfa::online::FafSocial social;
  social.Read(*ParseJson(R"({"command":"social","friends":[21,"22"],"foes":[31]})"));
  auto last = social.Revision();
  const auto changed = [&] {
    return std::exchange(last, social.Revision()) != social.Revision();
  };
  social.SetFriend("31", true);
  EXPECT_TRUE(changed());
  EXPECT_EQ(social.Friends(), (std::set<std::string>{"21", "22", "31"}));
  EXPECT_TRUE(social.Foes().empty());
  social.SetFoe("21", true);
  EXPECT_TRUE(changed());
  EXPECT_EQ(social.Friends(), (std::set<std::string>{"22", "31"}));
  EXPECT_EQ(social.Foes(), (std::set<std::string>{"21"}));
  social.SetFriend("22", false);
  EXPECT_TRUE(changed());
  social.SetFoe("21", false);
  EXPECT_TRUE(changed());
  EXPECT_TRUE(social.Foes().empty());
  // A message without a list leaves that list as it was.
  social.Read(*ParseJson(R"({"command":"social","foes":[5]})"));
  EXPECT_EQ(social.Friends(), (std::set<std::string>{"31"}));
  EXPECT_EQ(social.Foes(), (std::set<std::string>{"5"}));
  EXPECT_TRUE(changed());
}

TEST(
  OnlineFafLobby,
  NeverSendsATestUniqueIdToFafsServers
)
{
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = "wss://ws.faforever.com/?verify=x";
  settings.testUniqueId = "test-uid";
  scfa::online::FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.GetState() == scfa::online::FafServerSession::State::Failed;
  }));
  EXPECT_EQ(lobby.Message(), "a test unique_id is never sent to FAF's own servers");
}

/**
 * makeUniqueId makes auth's unique_id from the session number, on the session's thread; its error fails the sign-in.
 */
TEST(
  OnlineFafLobby,
  SignsInWithTheUniqueIdMadeForTheSession
)
{
  const std::string session = "4242";
  EchoServer server(false, [&](const std::string& text) -> std::vector<std::string> {
    const auto message = scfa::online::ParseJson(text.substr(0, text.find('\n')));
    if (message && message->String("command") == "ask_session") {
      return {R"({"command":"session","session":)" + session + "}\n"};
    }
    if (message && message->String("command") == "auth") {
      return {R"({"command":"welcome","me":{"id":1,"login":"Tester"}})"
              "\n"};
    }
    return {};
  });
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  std::atomic<int> asked{0};
  settings.makeUniqueId = [&asked](const std::string& digits) -> std::expected<std::string, std::string> {
    ++asked;
    return "made-" + digits;
  };
  scfa::online::FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(
    WaitUntil([&] {
    return lobby.GetState() == scfa::online::FafServerSession::State::SignedIn;
  })
  ) << lobby.Message();
  lobby.Disconnect();
  EXPECT_EQ(asked.load(), 1);
  const auto sent = server.Received();
  ASSERT_GE(sent.size(), 2u);
  EXPECT_EQ(
    sent[1],
    "{\"command\":\"auth\",\"token\":\"ACCESS\",\"unique_id\":\"made-" + session + "\",\"session\":" + session + "}\n"
  );
}

TEST(
  OnlineFafLobby,
  SaysWhyWhenNoUniqueIdCanBeMade
)
{
  const std::string session = "77";
  EchoServer server(false, [&](const std::string& text) -> std::vector<std::string> {
    const auto message = scfa::online::ParseJson(text.substr(0, text.find('\n')));
    if (message && message->String("command") == "ask_session") {
      return {R"({"command":"session","session":)" + session + "}\n"};
    }
    return {};
  });
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.makeUniqueId = [](const std::string&) -> std::expected<std::string, std::string> {
    return std::unexpected(std::string("none here"));
  };
  scfa::online::FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.GetState() == scfa::online::FafServerSession::State::Failed;
  }));
  EXPECT_EQ(lobby.Message(), "no unique_id: none here");
  lobby.Disconnect();
  for (const std::string& message : server.Received()) {
    EXPECT_FALSE(message.contains("\"auth\"")) << message;
  }
}

// --- FafUid: the unique_id faf-uid would print -----------------------------------------------------------------------

namespace
{
  scfa::online::FafUidMachine SampleMachine()
  {
    scfa::online::FafUidMachine m;
    m.uuid = "00000000-1111-2222-3333-444444444444";
    m.model = "MS-7C06";
    m.manufacturer = "Micro-Star International Co., Ltd.";
    m.displayWidth = "3840";
    m.displayHeight = "2160";
    m.memorySerial0 = "12345678";
    m.motherboardVendor = "Micro-Star International Co., Ltd.";
    m.motherboardName = "MEG X299 CREATION (MS-7C06)";
    m.disksControllerId = "PCI\\VEN_8086&DEV_A282\\3&11583659&0&B8";
    m.disksVolumeSerial = "96FD124A";
    m.biosManufacturer = "American Megatrends Inc.";
    m.biosSmbiosVersion = "1.70";
    m.biosSerial = "Default string";
    m.biosDescription = "1.70";
    m.biosDate = "20200601000000.000000+000";
    m.biosVersion = "ALASKA - 1072009";
    m.processorName = "Intel(R) Core(TM) i9-10980XE CPU @ 3.00GHz";
    m.processorId = "BFEBFBFF00050657";
    m.osType = "Windows";
    m.osVersion = "10.0.22000";
    return m;
  }

  std::string Base64Decode(
    const std::string& text
  )
  {
    std::size_t length = 0;
    (void)mbedtls_base64_decode(nullptr, 0, &length, reinterpret_cast<const unsigned char*>(text.data()), text.size());
    std::string out(length, '\0');
    if (
      mbedtls_base64_decode(
        reinterpret_cast<unsigned char*>(out.data()),
        out.size(),
        &length,
        reinterpret_cast<const unsigned char*>(text.data()),
        text.size()
      ) != 0
    ) {
      return {};
    }
    out.resize(length);
    return out;
  }
} // namespace

// The layout that the output of faf-uid itself had when decrypted (a copy of it with a test key, on Windows): jsoncpp's
// styled writer with tabs, keys in byte order, no newline at the end.
TEST(
  OnlineFafUid,
  WritesTheJsonAsFafUidDoes
)
{
  const std::string expected = "2{\n"
                               "\t\"machine\" : \n"
                               "\t{\n"
                               "\t\t\"bios\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"date\" : \"20200601000000.000000+000\",\n"
                               "\t\t\t\"description\" : \"1.70\",\n"
                               "\t\t\t\"manufacturer\" : \"American Megatrends Inc.\",\n"
                               "\t\t\t\"serial\" : \"Default string\",\n"
                               "\t\t\t\"smbbversion\" : \"1.70\",\n"
                               "\t\t\t\"version\" : \"ALASKA - 1072009\"\n"
                               "\t\t},\n"
                               "\t\t\"disks\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"controller_id\" : \"PCI\\\\VEN_8086&DEV_A282\\\\3&11583659&0&B8\",\n"
                               "\t\t\t\"vserial\" : \"96FD124A\"\n"
                               "\t\t},\n"
                               "\t\t\"display\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"height\" : \"2160\",\n"
                               "\t\t\t\"width\" : \"3840\"\n"
                               "\t\t},\n"
                               "\t\t\"manufacturer\" : \"Micro-Star International Co., Ltd.\",\n"
                               "\t\t\"memory\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"serial0\" : \"12345678\"\n"
                               "\t\t},\n"
                               "\t\t\"model\" : \"MS-7C06\",\n"
                               "\t\t\"motherboard\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"name\" : \"MEG X299 CREATION (MS-7C06)\",\n"
                               "\t\t\t\"vendor\" : \"Micro-Star International Co., Ltd.\"\n"
                               "\t\t},\n"
                               "\t\t\"os\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"type\" : \"Windows\",\n"
                               "\t\t\t\"version\" : \"10.0.22000\"\n"
                               "\t\t},\n"
                               "\t\t\"processor\" : \n"
                               "\t\t{\n"
                               "\t\t\t\"id\" : \"BFEBFBFF00050657\",\n"
                               "\t\t\t\"name\" : \"Intel(R) Core(TM) i9-10980XE CPU @ 3.00GHz\"\n"
                               "\t\t},\n"
                               "\t\t\"uuid\" : \"00000000-1111-2222-3333-444444444444\"\n"
                               "\t},\n"
                               "\t\"session\" : \"4242\"\n"
                               "}";
  EXPECT_EQ(scfa::online::FafUid_Json("4242", SampleMachine()), expected);
}

/**
 * Escapes as faf-uid's jsoncpp writes them: faf-uid.exe printed "q\"b\\c/d\t\ufffd" for the session q"b\c/d<TAB>
 * followed by a lone 0xE9 byte; text past ASCII is \u with lowercase hex, beyond U+FFFF a surrogate pair.
 */
TEST(
  OnlineFafUid,
  EscapesTextAsFafUidDoes
)
{
  const auto sessionText = [](const std::string& session) {
    const std::string json = scfa::online::FafUid_Json(session, {});
    const std::string label = "\"session\" : ";
    const std::size_t at = json.find(label) + label.size();
    return json.substr(at, json.size() - at - 2); // without "\n}"
  };
  EXPECT_EQ(sessionText("q\"b\\c/d\t\xE9"), "\"q\\\"b\\\\c/d\\t\\ufffd\"");
  EXPECT_EQ(sessionText("\xC3\xA9"), "\"\\u00e9\"");                // e acute
  EXPECT_EQ(sessionText("\xE2\x84\xA2"), "\"\\u2122\"");            // trade mark sign
  EXPECT_EQ(sessionText("\xF0\x9F\x98\x80"), "\"\\ud83d\\ude00\""); // an emoji: a surrogate pair
  EXPECT_EQ(
    sessionText(
      std::string(
        "a\x01"
        "b\x7f",
        4
      )
    ),
    std::string("\"a\\u0001b\x7f\"")
  );
  EXPECT_EQ(sessionText("\r\n\b\f"), "\"\\r\\n\\b\\f\"");
}

/**
 * FAF's key as PEM text (as the release's secret holds it) gives the modulus the encryption takes; a key faf-uid
 * couldn't have (another size or exponent) or text that isn't a key is refused.
 */
TEST(
  OnlineFafUid,
  ReadsTheKeyFromPem
)
{
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  ASSERT_EQ(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, nullptr, 0), 0);
  const auto pemOf = [&drbg](const unsigned bits, const int exponent, std::array<std::uint8_t, 256>* modulus) {
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    std::string pem;
    if (
      mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) == 0 &&
      mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &drbg, bits, exponent) == 0
    ) {
      if (modulus != nullptr) {
        (void)mbedtls_rsa_export_raw(
          mbedtls_pk_rsa(key), modulus->data(), modulus->size(), nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0
        );
      }
      std::string buffer(4096, '\0');
      if (mbedtls_pk_write_pubkey_pem(&key, reinterpret_cast<unsigned char*>(buffer.data()), buffer.size()) == 0) {
        pem = buffer.c_str();
      }
    }
    mbedtls_pk_free(&key);
    return pem;
  };

  std::array<std::uint8_t, 256> expected{};
  const std::string pem = pemOf(2048, 65537, &expected);
  ASSERT_TRUE(pem.starts_with("-----BEGIN PUBLIC KEY-----")) << pem;
  const auto modulus = scfa::online::FafUid_ModulusFromPem(pem);
  ASSERT_TRUE(modulus) << modulus.error();
  EXPECT_EQ(*modulus, expected);
  // As a secret may come back: Windows line ends and no line end at the end.
  std::string crlf;
  for (const char c : pem) {
    crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
  }
  while (!crlf.empty() && (crlf.back() == '\n' || crlf.back() == '\r')) {
    crlf.pop_back();
  }
  const auto fromCrlf = scfa::online::FafUid_ModulusFromPem(crlf);
  ASSERT_TRUE(fromCrlf) << fromCrlf.error();
  EXPECT_EQ(*fromCrlf, expected);

  // The same modulus with exponent 3: a public key put together from its parts, no new key needed.
  std::string otherExponent;
  {
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    const unsigned char three[1] = {3};
    std::string buffer(4096, '\0');
    if (
      mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) == 0 &&
      mbedtls_rsa_import_raw(
        mbedtls_pk_rsa(key), expected.data(), expected.size(), nullptr, 0, nullptr, 0, nullptr, 0, three, sizeof(three)
      ) == 0 &&
      mbedtls_rsa_complete(mbedtls_pk_rsa(key)) == 0 &&
      mbedtls_pk_write_pubkey_pem(&key, reinterpret_cast<unsigned char*>(buffer.data()), buffer.size()) == 0
    ) {
      otherExponent = buffer.c_str();
    }
    mbedtls_pk_free(&key);
  }
  ASSERT_TRUE(otherExponent.starts_with("-----BEGIN PUBLIC KEY-----"));
  EXPECT_FALSE(scfa::online::FafUid_ModulusFromPem(otherExponent));
  EXPECT_FALSE(scfa::online::FafUid_ModulusFromPem(pemOf(1024, 65537, nullptr)));
  EXPECT_FALSE(scfa::online::FafUid_ModulusFromPem("-----BEGIN PUBLIC KEY-----\nAAAA\n-----END PUBLIC KEY-----\n"));
  EXPECT_FALSE(scfa::online::FafUid_ModulusFromPem(""));
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
}

/**
 * The answer decrypts with the private half of the key it was made for, in faf-uid's layout: the padding's length,
 * the IV (24 base64 characters), the AES-CBC text and the RSA-wrapped AES key (344 characters).
 */
TEST(
  OnlineFafUid,
  EncryptsLikeFafUid
)
{
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  ASSERT_EQ(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, nullptr, 0), 0);
  mbedtls_rsa_context rsa;
  mbedtls_rsa_init(&rsa);
  ASSERT_EQ(mbedtls_rsa_gen_key(&rsa, mbedtls_ctr_drbg_random, &drbg, 2048, 65537), 0);
  std::array<std::uint8_t, 256> modulus{};
  ASSERT_EQ(
    mbedtls_rsa_export_raw(&rsa, modulus.data(), modulus.size(), nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0), 0
  );

  for (const std::string& text : {scfa::online::FafUid_Json("4242", SampleMachine()), std::string(32, 'x')}) {
    const auto made = scfa::online::FafUid_Encrypt(text, modulus);
    ASSERT_TRUE(made) << made.error();
    const std::string whole = Base64Decode(*made);
    ASSERT_GT(whole.size(), 1u + 24u + 344u);
    const auto padding = static_cast<unsigned char>(whole[0]);
    EXPECT_EQ(padding, 16u - text.size() % 16u);
    const std::string iv = Base64Decode(whole.substr(1, 24));
    const std::string sealed = Base64Decode(whole.substr(25, whole.size() - 25 - 344));
    const std::string wrapped = Base64Decode(whole.substr(whole.size() - 344));
    ASSERT_EQ(iv.size(), 16u);
    ASSERT_EQ(wrapped.size(), 256u);
    ASSERT_EQ(sealed.size(), text.size() + padding);

    unsigned char key[16];
    std::size_t keyLength = 0;
    ASSERT_EQ(
      mbedtls_rsa_pkcs1_decrypt(
        &rsa,
        mbedtls_ctr_drbg_random,
        &drbg,
        &keyLength,
        reinterpret_cast<const unsigned char*>(wrapped.data()),
        key,
        sizeof(key)
      ),
      0
    );
    ASSERT_EQ(keyLength, 16u);
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    ASSERT_EQ(mbedtls_aes_setkey_dec(&aes, key, 128), 0);
    unsigned char chain[16];
    std::memcpy(chain, iv.data(), sizeof(chain));
    std::string plain(sealed.size(), '\0');
    ASSERT_EQ(
      mbedtls_aes_crypt_cbc(
        &aes,
        MBEDTLS_AES_DECRYPT,
        sealed.size(),
        chain,
        reinterpret_cast<const unsigned char*>(sealed.data()),
        reinterpret_cast<unsigned char*>(plain.data())
      ),
      0
    );
    mbedtls_aes_free(&aes);
    EXPECT_EQ(plain.substr(0, text.size()), text);
    EXPECT_EQ(plain.substr(text.size()), std::string(padding, static_cast<char>(padding)));
  }
  mbedtls_rsa_free(&rsa);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
}

/**
 * The build's own key (from the release's secret, or from FAF's program) makes a unique_id in faf-uid's layout. A
 * build that has neither skips: it needs a faf-uid program instead.
 */
TEST(
  OnlineFafUid,
  MakesAUniqueIdWithTheBuiltInKey
)
{
  if (!scfa::online::FafUid_KeyBuiltIn()) {
    GTEST_SKIP() << "this build has no key for the unique_id";
  }

#if SCFA_PLATFORM_ANDROID // only the app can ask for the phone's id, and there is no unique_id without one
  if (std::getenv("SCFA_ANDROID_ID") == nullptr) {
    EXPECT_FALSE(scfa::online::FafUid_Make("1234"));
    GTEST_SKIP() << "SCFA_ANDROID_ID isn't set";
  }
#endif
  const auto made = scfa::online::FafUid_Make("1234");
  ASSERT_TRUE(made) << made.error();
  const std::string whole = Base64Decode(*made);
  ASSERT_GT(whole.size(), 1u + 24u + 344u);
  EXPECT_EQ(Base64Decode(whole.substr(1, 24)).size(), 16u);
  EXPECT_EQ(Base64Decode(whole.substr(whole.size() - 344)).size(), 256u);
  const std::size_t sealed = Base64Decode(whole.substr(25, whole.size() - 25 - 344)).size();
  EXPECT_EQ(sealed % 16u, 0u);
  const auto padding = static_cast<unsigned char>(whole[0]);
  EXPECT_GE(padding, 1u);
  EXPECT_LE(padding, 16u);
}

/**
 * On a computer where FAF's own faf-uid ran with a test key and its output was decrypted: this computer's text, read
 * the game's way, equals what faf-uid encrypted there. SCFA_FAFUID_GOLDEN names the decrypted file and
 * SCFA_FAFUID_GOLDEN_SESSION the session it ran with; skipped without them.
 */
TEST(
  OnlineFafUid,
  ReadsThisComputerAsFafUidDid
)
{
  const char* const golden = std::getenv("SCFA_FAFUID_GOLDEN");
  const char* const session = std::getenv("SCFA_FAFUID_GOLDEN_SESSION");
  if (golden == nullptr || session == nullptr) {
    GTEST_SKIP() << "SCFA_FAFUID_GOLDEN and SCFA_FAFUID_GOLDEN_SESSION aren't set";
  }
  std::ifstream in(golden, std::ios::binary);
  ASSERT_TRUE(in.good()) << golden;
  const std::string expected((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
#if SCFA_PLATFORM_WINDOWS
  // SCFA_FAFUID_GOLDEN_COM_FIRST: as in the game, where something may have set the process's COM security first (at a
  // lower level than faf-uid asks for), so the reader's own CoInitializeSecurity is refused and WMI must still
  // answer. It changes the whole test process, so it is a run of its own.
  if (std::getenv("SCFA_FAFUID_GOLDEN_COM_FIRST") != nullptr) {
    ASSERT_TRUE(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    ASSERT_EQ(
      ::CoInitializeSecurity(
        nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr
      ),
      S_OK
    );
  }
#endif
  EXPECT_EQ(scfa::online::FafUid_Json(session, scfa::online::FafUid_ReadMachine()), expected);
}

// --- platform::http::Stream: a response read as it comes -------------------------------------------------------------

namespace
{
  /**
   * One connection: reads the request head, answers `head`, then each part of `parts` after `pause`, then waits
   * `hold` before it closes.
   */
  class PlainHttpServer
  {
  public:
    PlainHttpServer(
      std::string head,
      std::vector<std::string> parts,
      std::chrono::milliseconds pause,
      std::chrono::milliseconds hold
    )
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this, head = std::move(head), parts = std::move(parts), pause, hold] {
        net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
        net::NoSigPipe(client);
        if (client == net::kInvalidSocket) {
          return;
        }
        std::string request;
        char c = 0;
        while (request.find("\r\n\r\n") == std::string::npos && ::recv(client, &c, 1, 0) == 1) {
          request += c;
        }
        {
          std::lock_guard<std::mutex> guard(mLock);
          mRequestHead = request;
        }
        (void)net::SendAll(client, head.data(), head.size());
        for (const std::string& part : parts) {
          std::this_thread::sleep_for(pause);
          (void)net::SendAll(client, part.data(), part.size());
        }
        std::this_thread::sleep_for(hold);
        net::CloseSocket(client);
      });
    }

    ~PlainHttpServer()
    {
      net::CloseSocket(mListener);
      if (mThread.joinable()) {
        mThread.join();
      }
    }

    [[nodiscard]] std::string Url() const
    {
      return "http://127.0.0.1:" + std::to_string(mPort) + "/api/v1/events";
    }

    [[nodiscard]] std::string RequestHead()
    {
      std::lock_guard<std::mutex> guard(mLock);
      return mRequestHead;
    }

  private:
    std::mutex mLock;
    std::string mRequestHead;
    net::SocketHandle mListener = net::kInvalidSocket;
    unsigned short mPort = 0;
    std::thread mThread;
  };
} // namespace

TEST(
  OnlineHttpStream,
  ReadsAnEventStreamAsItComes
)
{
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n",
    {"event: snapshot\ndata: {}\n\n", ": keep-alive\n\n", "event: lobby\ndata: {\"key\":\"eu-1/l3\"}\n\n"},
    std::chrono::milliseconds(100),
    std::chrono::milliseconds(0)
  );
  platform::http::Stream stream;
  platform::http::Call call;
  call.url = server.Url();
  call.headers = "Accept: text/event-stream\r\nAuthorization: Bearer X\r\n";
  const auto status = stream.Open(call);
  ASSERT_TRUE(status) << status.error();
  EXPECT_EQ(*status, 200);
  std::string all;
  for (;;) {
    const auto part = stream.Read();
    ASSERT_TRUE(part) << part.error();
    if (part->empty()) {
      break;
    }
    all += *part;
  }
  EXPECT_EQ(all, "event: snapshot\ndata: {}\n\n: keep-alive\n\nevent: lobby\ndata: {\"key\":\"eu-1/l3\"}\n\n");
}

TEST(
  OnlineHttpStream,
  CloseEndsABlockedRead
)
{
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n",
    {},
    std::chrono::milliseconds(0),
    std::chrono::milliseconds(3000)
  );
  platform::http::Stream stream;
  platform::http::Call call;
  call.url = server.Url();
  ASSERT_TRUE(stream.Open(call));
  std::atomic<bool> returned{false};
  std::thread reader([&] {
    (void)stream.Read();
    returned = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_FALSE(returned.load());
  const auto closed = std::chrono::steady_clock::now();
  stream.Close();
  reader.join();
  EXPECT_TRUE(returned.load());
  EXPECT_LT(std::chrono::steady_clock::now() - closed, std::chrono::seconds(2));
}

TEST(
  OnlineHttpStream,
  TheIdleLimitIsForEachPauseAndNotForTheDownload
)
{
  // Six pauses of 500 ms: each far below the limit, together longer. A slow download must not break off.
  const std::vector<std::string> parts(6, std::string(1000, 'x'));
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Length: 6000\r\nConnection: close\r\n\r\n",
    parts,
    std::chrono::milliseconds(500),
    std::chrono::milliseconds(0)
  );
  platform::http::Stream stream;
  platform::http::Call call;
  call.url = server.Url();
  call.idleTimeoutMs = 2500;
  const auto status = stream.Open(call);
  ASSERT_TRUE(status) << status.error();
  std::string all;
  for (;;) {
    const auto part = stream.Read();
    ASSERT_TRUE(part) << part.error() << " after " << all.size() << " bytes";
    if (part->empty()) {
      break;
    }
    all += *part;
  }
  EXPECT_EQ(all, std::string(6000, 'x'));
}

// --- WP3: the control-service client ---------------------------------------------------------------------------------

TEST(
  OnlineControlService,
  FollowsTheLobbiesFromTheEventStream
)
{
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n",
    {
      "event: snapshot\ndata: {\"hosts\":[],\"lobbies\":["
      "{\"key\":\"eu-1/l1\",\"host\":\"eu-1\",\"name\":\"Cup semi\",\"state\":\"lobby\",\"origin\":\"organised\","
      "\"map\":\"scmp_009\",\"seats\":[{\"seat\":1,\"kind\":\"human\",\"name\":\"Ann\",\"uid\":10},"
      "{\"seat\":2,\"kind\":\"human\",\"name\":\"\"}],\"you\":{\"seat\":1,\"join\":\"/connectserver 203.0.113.5:27200 "
      "/servertoken t /serveruid 10\"}},"
      "{\"key\":\"eu-1/l2\",\"host\":\"eu-1\",\"name\":\"Old\",\"state\":\"game\",\"seats\":[]}]}\n\n",
      ": keep-alive\n\n",
      "event: lobby\r\ndata: {\"key\":\"eu-1/l1\",\"host\":\"eu-1\",\"name\":\"Cup "
      "semi\",\"state\":\"game\",\"seats\":[]}\r\n\r\n",
      "event: lobby_removed\ndata: {\"key\":\"eu-1/l2\"}\n\n",
    },
    std::chrono::milliseconds(100),
    std::chrono::milliseconds(2000)
  );
  const std::string base = server.Url().substr(0, server.Url().find("/api/"));
  scfa::online::ControlServiceClient client(base, "scfa-re-client/test");
  client.SetTokens([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  client.Start();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  for (;;) {
    const auto lobbies = client.Lobbies();
    if ((lobbies.size() == 1 && lobbies[0].state == "game") || std::chrono::steady_clock::now() > until) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  const auto lobbies = client.Lobbies();
  client.Stop();
  ASSERT_EQ(lobbies.size(), 1u) << client.Message();
  EXPECT_EQ(lobbies[0].key, "eu-1/l1");
  EXPECT_EQ(lobbies[0].state, "game");
  EXPECT_TRUE(server.RequestHead().starts_with("GET /api/v1/events ")) << server.RequestHead();
  EXPECT_TRUE(server.RequestHead().contains("Authorization: Bearer ACCESS"));
}

/**
 * The status bar's game hosts: the snapshot's hosts, then a host that changed and one taken out of the configuration.
 */
TEST(
  OnlineControlService,
  FollowsTheHostsFromTheEventStream
)
{
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n",
    {
      "event: snapshot\ndata: {\"hosts\":["
      "{\"name\":\"eu-1\",\"region\":\"eu\",\"reachable\":true,\"lobbies\":2,\"player_hosting\":true,"
      "\"rtt_echo\":\"203.0.113.5:27182\"},"
      "{\"name\":\"eu-2\",\"region\":\"eu\",\"reachable\":true,\"lobbies\":0,\"player_hosting\":false}],"
      "\"lobbies\":[]}\n\n",
      "event: host\ndata: {\"name\":\"eu-1\",\"region\":\"eu\",\"reachable\":false,\"lobbies\":0,"
      "\"player_hosting\":true}\n\n",
      "event: host_removed\ndata: {\"name\":\"eu-2\"}\n\n",
    },
    std::chrono::milliseconds(100),
    std::chrono::milliseconds(2000)
  );
  const std::string base = server.Url().substr(0, server.Url().find("/api/"));
  scfa::online::ControlServiceClient client(base, "scfa-re-client/test");
  client.SetTokens([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  EXPECT_TRUE(client.Hosts().empty());
  client.Start();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  for (;;) {
    const auto hosts = client.Hosts();
    if ((hosts.size() == 1 && !hosts[0].reachable) || std::chrono::steady_clock::now() > until) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  const auto hosts = client.Hosts();
  client.Stop();
  ASSERT_EQ(hosts.size(), 1u) << client.Message();
  EXPECT_EQ(hosts[0].name, "eu-1");
  EXPECT_EQ(hosts[0].region, "eu");
  EXPECT_FALSE(hosts[0].reachable);
  EXPECT_EQ(hosts[0].lobbies, 0);
  EXPECT_TRUE(hosts[0].playerHosting);
}

/**
 * A host object as the service sends it; missing fields read as empty, false and 0.
 */
TEST(
  OnlineControlService,
  ReadsAHost
)
{
  const auto full = scfa::online::ParseJson(
    "{\"name\":\"ru-1\",\"region\":\"ru\",\"reachable\":true,\"lobbies\":3,\"player_hosting\":true}"
  );
  ASSERT_TRUE(full.has_value());
  const scfa::online::ServerHost host = scfa::online::ReadServerHost(*full);
  EXPECT_EQ(host.name, "ru-1");
  EXPECT_EQ(host.region, "ru");
  EXPECT_TRUE(host.reachable);
  EXPECT_EQ(host.lobbies, 3);
  EXPECT_TRUE(host.playerHosting);
  const auto bare = scfa::online::ParseJson("{\"name\":\"x\"}");
  ASSERT_TRUE(bare.has_value());
  const scfa::online::ServerHost empty = scfa::online::ReadServerHost(*bare);
  EXPECT_EQ(empty.region, "");
  EXPECT_FALSE(empty.reachable);
  EXPECT_EQ(empty.lobbies, 0);
  EXPECT_FALSE(empty.playerHosting);
  // A count out of int's range is clamped, not cast as it came.
  const auto huge = scfa::online::ParseJson("{\"name\":\"x\",\"lobbies\":1e300}");
  ASSERT_TRUE(huge.has_value());
  EXPECT_EQ(scfa::online::ReadServerHost(*huge).lobbies, 1000000);
  const auto negative = scfa::online::ParseJson("{\"name\":\"x\",\"lobbies\":-5}");
  ASSERT_TRUE(negative.has_value());
  EXPECT_EQ(scfa::online::ReadServerHost(*negative).lobbies, 0);
}

/**
 * A real service keeps the event stream open: the snapshot has to arrive while it stays open, not when it closes.
 */
TEST(
  OnlineControlService,
  SeesTheSnapshotWhileTheStreamStaysOpen
)
{
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n",
    {
      "event: snapshot\ndata: {\"hosts\":[],\"lobbies\":[{\"key\":\"eu-1/l1\",\"host\":\"eu-1\",\"name\":\"Open\","
      "\"state\":\"lobby\",\"seats\":[]}]}\n\n",
    },
    std::chrono::milliseconds(10),
    std::chrono::milliseconds(4000)
  );
  const std::string base = server.Url().substr(0, server.Url().find("/api/"));
  scfa::online::ControlServiceClient client(base, "scfa-re-client/test");
  client.SetTokens([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  client.Start();
  const auto start = std::chrono::steady_clock::now();
  while (client.Lobbies().empty() && std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1500)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  const auto lobbies = client.Lobbies();
  client.Stop();
  ASSERT_EQ(lobbies.size(), 1u) << "no snapshot within 1.5 s while the stream stayed open: " << client.Message();
  EXPECT_EQ(lobbies[0].key, "eu-1/l1");
}

TEST(
  OnlineControlService,
  ReadsALobbysSeatsAndTheViewersJoinLine
)
{
  const auto parsed = scfa::online::ParseJson(
    R"({"key":"eu-1/l1","state":"lobby","seats":[{"seat":1,"kind":"human","name":"Ann","uid":10},)"
    R"({"seat":2,"kind":"ai","ai":"rush"}],"you":{"seat":1,"join":"/connectserver a:1 /servertoken t /serveruid 10"}})"
  );
  ASSERT_TRUE(parsed);
  const auto lobby = scfa::online::ReadServerLobby(*parsed);
  ASSERT_EQ(lobby.seats.size(), 2u);
  EXPECT_EQ(lobby.seats[0].uid, "10");
  EXPECT_EQ(lobby.seats[1].ai, "rush");
  EXPECT_TRUE(lobby.seats[1].uid.empty());
  EXPECT_EQ(lobby.join, "/connectserver a:1 /servertoken t /serveruid 10");
}

TEST(
  OnlineControlService,
  AsksForAGameThePlayerHosts
)
{
  const std::string answer =
    "{\"ok\":true,\"request\":{\"id\":\"r1\",\"state\":\"queued\",\"position\":1},\"ref\":\"eu-1/r1\"}";
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(answer.size()) +
      "\r\nConnection: close\r\n\r\n" + answer,
    {},
    std::chrono::milliseconds(0),
    std::chrono::milliseconds(0)
  );
  const std::string base = server.Url().substr(0, server.Url().find("/api/"));
  scfa::online::ControlServiceClient client(base, "scfa-re-client/test");
  client.SetTokens([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  scfa::online::ServerGameRequest request;
  request.map = "scmp_007";
  request.otherSeats = {"human", "rush"};
  request.options = {{"UnitCap", "500"}};
  request.byPing = true;
  const auto result = client.RequestGame(request);
  ASSERT_TRUE(result) << result.error();
  EXPECT_EQ(result->String("ref"), "eu-1/r1");
  EXPECT_TRUE(server.RequestHead().starts_with("POST /api/v1/requests ")) << server.RequestHead();
  EXPECT_TRUE(server.RequestHead().contains("Content-Type: application/json"));
}

TEST(
  OnlineControlService,
  ReadsTheMapAsTheServiceSendsIt
)
{
  // The service sends a lobby's map as an object; its id is what the launcher shows and matches.
  const auto parsed = scfa::online::ParseJson(
    R"({"key":"eu-1/l4","state":"game","map":{"id":"scmp_009","name":"Seton's Clutch","km":20,"players":8}})"
  );
  ASSERT_TRUE(parsed);
  EXPECT_EQ(scfa::online::ReadServerLobby(*parsed).map, "scmp_009");
  const auto plain = scfa::online::ParseJson(R"({"key":"eu-1/l5","map":"scmp_007"})");
  ASSERT_TRUE(plain);
  EXPECT_EQ(scfa::online::ReadServerLobby(*plain).map, "scmp_007");
}

TEST(
  OnlineControlService,
  ReadsTheConnectionEachPlayerNeeds
)
{
  // The launcher shows it on the game's card; a lobby whose host gave none reads as 0 and shows no line.
  const auto parsed = scfa::online::ParseJson(R"({"key":"eu-1/l6","state":"lobby","min_connection_kbps":165})");
  ASSERT_TRUE(parsed);
  EXPECT_EQ(scfa::online::ReadServerLobby(*parsed).minConnectionKBps, 165);
  const auto none = scfa::online::ParseJson(R"({"key":"eu-1/l7","state":"lobby"})");
  ASSERT_TRUE(none);
  EXPECT_EQ(scfa::online::ReadServerLobby(*none).minConnectionKBps, 0);
}

TEST(
  OnlineControlService,
  FollowsAndCancelsTheRequestByItsReference
)
{
  const std::string answer = "{\"ok\":true,\"request\":{\"id\":\"r1\",\"state\":\"lobby\",\"ref\":\"eu-1/r1\"}}";
  const std::string reply =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(answer.size()) +
    "\r\nConnection: close\r\n\r\n" + answer;
  for (const bool cancel : {false, true}) {
    PlainHttpServer server(reply, {}, std::chrono::milliseconds(0), std::chrono::milliseconds(0));
    const std::string base = server.Url().substr(0, server.Url().find("/api/"));
    scfa::online::ControlServiceClient client(base, "scfa-re-client/test");
    client.SetTokens([] {
      return std::expected<std::string, std::string>("ACCESS");
    });
    const auto result = cancel ? client.CancelRequest("eu-1/r1") : client.FollowRequest("eu-1/r1");
    ASSERT_TRUE(result) << result.error();
    EXPECT_EQ(result->Get("request")->String("state"), "lobby");
    const std::string expected = cancel ? "DELETE /api/v1/requests/eu-1/r1 " : "GET /api/v1/requests/eu-1/r1 ";
    EXPECT_TRUE(server.RequestHead().starts_with(expected)) << server.RequestHead();
    EXPECT_TRUE(server.RequestHead().contains("Authorization: Bearer ACCESS"));
  }
  // A reference that isn't one never leaves the client: no path of the service's but the request's own.
  scfa::online::ControlServiceClient client("http://127.0.0.1:9", "scfa-re-client/test");
  client.SetTokens([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  for (const char* const bad :
       {"eu-1/../../admin", "../r1", "eu-1/..", "./r1", "eu-1", "/r1", "eu-1/r1?x=1", "eu 1/r1"}) {
    EXPECT_FALSE(client.FollowRequest(bad)) << bad;
    EXPECT_FALSE(client.CancelRequest(bad)) << bad;
  }
}

/**
 * #352: an open seat of a player's lobby on our servers comes with the host's stand-in uid (1001 and up) and `open`;
 * the launcher counts it open (no FAF id), so the games list offers it to others. A player's seat keeps its id.
 */
TEST(
  OnlineControlService,
  OpenSeatsStandInUidIsNoPlayer
)
{
  const auto parsed = scfa::online::ParseJson(
    R"({"key":"eu-1/l3","state":"lobby","origin":"hosted","seats":[)"
    R"({"seat":1,"kind":"human","name":"Ann","uid":10},{"seat":2,"kind":"human","name":"Player 2","uid":1001,"open":true},)"
    R"({"seat":3,"kind":"ai","name":"AI: rush","ai":"rush"}]})"
  );
  ASSERT_TRUE(parsed);
  const scfa::online::ServerRoom lobby = scfa::online::ReadServerLobby(*parsed);
  ASSERT_EQ(lobby.seats.size(), 3u);
  EXPECT_EQ(lobby.origin, "hosted");
  EXPECT_EQ(lobby.seats[0].uid, "10");
  EXPECT_EQ(lobby.seats[1].uid, "");
  EXPECT_EQ(lobby.seats[2].uid, "");
}

TEST(
  OnlineControlService,
  ClaimsAnOpenSeatOfAPlayersLobby
)
{
  for (const bool withLine : {true, false}) {
    const std::string answer = withLine
      ? "{\"ok\":true,\"join\":\"/connectserver 203.0.113.5:27200 /servertoken t2 /serveruid 1001\"}"
      : "{\"ok\":true}";
    const std::string reply =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(answer.size()) +
      "\r\nConnection: close\r\n\r\n" + answer;
    PlainHttpServer server(reply, {}, std::chrono::milliseconds(0), std::chrono::milliseconds(0));
    const std::string base = server.Url().substr(0, server.Url().find("/api/"));
    scfa::online::ControlServiceClient client(base, "scfa-re-client/test");
    client.SetTokens([] {
      return std::expected<std::string, std::string>("ACCESS");
    });
    const auto join = client.ClaimLobbySeat("eu-1/l3");
    EXPECT_TRUE(server.RequestHead().starts_with("POST /api/v1/lobbies/eu-1/l3/claim ")) << server.RequestHead();
    EXPECT_TRUE(server.RequestHead().contains("Authorization: Bearer ACCESS"));
    if (withLine) {
      ASSERT_TRUE(join) << join.error();
      EXPECT_EQ(*join, "/connectserver 203.0.113.5:27200 /servertoken t2 /serveruid 1001");
    } else {
      EXPECT_FALSE(join);
    }
  }
  // A key that isn't a lobby's never leaves the client.
  scfa::online::ControlServiceClient client("http://127.0.0.1:9", "scfa-re-client/test");
  client.SetTokens([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  for (const char* const bad : {"eu-1/../../admin", "../l3", "eu-1/..", "eu-1", "/l3", "eu-1/l3?x=1"}) {
    EXPECT_FALSE(client.ClaimLobbySeat(bad)) << bad;
  }
}

/**
 * The built-in service off its network: a name that doesn't resolve leaves a quiet client Unavailable (the launcher
 * shows nothing of it), a client that isn't quiet Failed; Stop returns at once from the 60 s wait.
 */
TEST(
  OnlineControlService,
  QuietServiceNotReachedStaysOutOfSight
)
{
  for (const bool quiet : {true, false}) {
    scfa::online::ControlServiceClient client("https://no-such-host.invalid", "scfa-re-client/test");
    client.SetTokens([] {
      return std::expected<std::string, std::string>("ACCESS");
    });
    client.SetQuietUntilLive(quiet);
    client.Start();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    using State = scfa::online::ControlServiceClient::State;
    while (std::chrono::steady_clock::now() < until &&
           (client.GetState() == State::Stopped || client.GetState() == State::Connecting)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(client.GetState(), quiet ? State::Unavailable : State::Failed) << client.Message();
    EXPECT_TRUE(client.Lobbies().empty());
    const auto stopping = std::chrono::steady_clock::now();
    client.Stop();
    EXPECT_LT(std::chrono::steady_clock::now() - stopping, std::chrono::seconds(2));
  }
}

// --- WP4: the launcher's launcher link side of a match
// ----------------------------------------------------------------------

TEST(
  OnlineGameLink,
  CreatesTheLobbyOnIdleAndHoldsLobbyMessagesUntilTheGameIsInItsLobby
)
{
  // The game's launcher link is in this process (moho::LAUNCHLINK_AttachInProcess): what it sends comes in through
  // FromGame, and what the link hands it goes out through the ToGame callback. No socket.
  using scfa::online::link::LinkArg;
  using scfa::online::link::LinkMessage;
  scfa::online::GameLink link;
  std::vector<std::string> toLobby;
  std::vector<LinkMessage> toGame;
  scfa::online::GameLinkSettings settings;
  settings.login = "Tester";
  settings.playerId = 346886;
  settings.iceServersJson = R"({"id":"s1","forceRelay":false,"servers":[]})";
  link.Start(settings, [&](const scfa::online::JsonNode& message) {
    toLobby.push_back(scfa::online::ToJson(message));
  }, [&](const LinkMessage& message) {
    toGame.push_back(message);
  });
  EXPECT_TRUE(link.Connected());
  // The lobby's HostGame before the game is in its lobby: held.
  link.FromLobby(*scfa::online::ParseJson(R"({"command":"HostGame","target":"game","args":["scmp_009"]})"));
  EXPECT_TRUE(toGame.empty());

  link.FromGame({"GameState", {LinkArg::Str("Idle")}});
  ASSERT_EQ(toGame.size(), 2u);
  EXPECT_EQ(toGame[0].command, "IceServers");
  ASSERT_EQ(toGame[0].args.size(), 1u);
  EXPECT_EQ(toGame[0].args[0].text, settings.iceServersJson);
  EXPECT_EQ(toGame[1].command, "CreateLobby");
  ASSERT_EQ(toGame[1].args.size(), 5u);
  EXPECT_EQ(toGame[1].args[0].number, 0);
  EXPECT_EQ(toGame[1].args[2].text, "Tester");
  EXPECT_EQ(toGame[1].args[3].number, 346886);
  EXPECT_EQ(toGame[1].args[4].number, 1);

  link.FromGame({"GameState", {LinkArg::Str("Lobby")}});
  ASSERT_EQ(toGame.size(), 3u);
  EXPECT_EQ(toGame[2].command, "HostGame");
  ASSERT_EQ(toGame[2].args.size(), 1u);
  EXPECT_EQ(toGame[2].args[0].text, "scmp_009");

  // In the lobby: sent at once, the lobby's numbers as launcher link ints.
  link.FromLobby(*scfa::online::ParseJson(R"({"command":"ConnectToPeer","target":"game","args":["Bo",42,1]})"));
  ASSERT_EQ(toGame.size(), 4u);
  EXPECT_EQ(toGame[3].command, "ConnectToPeer");
  ASSERT_EQ(toGame[3].args.size(), 3u);
  EXPECT_EQ(toGame[3].args[1].kind, LinkArg::Kind::Int);
  EXPECT_EQ(toGame[3].args[1].number, 42);

  link.FromGame({"GameOption", {LinkArg::Str("Title"), LinkArg::Str("a/tb")}});
  ASSERT_EQ(toLobby.size(), 3u);
  EXPECT_EQ(toLobby[0], R"({"command":"GameState","target":"game","args":["Idle"]})");
  EXPECT_EQ(toLobby[1], R"({"command":"GameState","target":"game","args":["Lobby"]})");
  EXPECT_EQ(toLobby[2], R"({"command":"GameOption","target":"game","args":["Title","a\tb"]})");

  // Stopped: nothing goes either way any more.
  link.Stop();
  EXPECT_FALSE(link.Connected());
  link.FromLobby(*scfa::online::ParseJson(R"({"command":"DisconnectFromPeer","target":"game","args":[42]})"));
  link.FromGame({"GameState", {LinkArg::Str("Ended")}});
  EXPECT_EQ(toGame.size(), 4u);
  EXPECT_EQ(toLobby.size(), 3u);
}

TEST(
  OnlineFafLobby,
  AMatchIsAskedBackByItsNumberAndTheWholeListTellsWhichOnesRun
)
{
  std::mutex lock;
  std::string asked;
  EchoServer server(false, [&](const std::string& received) -> std::vector<std::string> {
    const auto message = scfa::online::ParseJson(received.substr(0, received.find('\n')));
    const std::string command = message ? message->String("command") : "";
    if (command == "ask_session") {
      return {"{\"command\":\"session\",\"session\":1}\n"};
    }
    if (command == "auth") {
      // One game that changed says nothing of the others.
      return {"{\"command\":\"welcome\",\"me\":{\"id\":2,\"login\":\"Dostya\"}}\n"
              "{\"command\":\"game_info\",\"uid\":50,\"state\":\"open\"}\n"};
    }
    if (command == "send_list") {
      return {"{\"command\":\"game_info\",\"games\":[{\"uid\":51,\"state\":\"playing\"}]}\n"};
    }
    if (command == "restore_game_session") {
      std::lock_guard<std::mutex> guard(lock);
      asked = received.substr(0, received.find('\n'));
      return {"{\"command\":\"game_restore_failed\",\"reason\":\"not_in_game\"}\n"};
    }
    return {};
  });
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  scfa::online::FafServerSession lobby(settings);
  EXPECT_FALSE(lobby.RestoreGame("51")); // not signed in
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.GameListReady();
  }));
  EXPECT_FALSE(lobby.AllGamesKnown());
  EXPECT_LT(lobby.GameListAge(), 0.0);
  ASSERT_TRUE(lobby.Send(scfa::online::JsonObject({{"command", scfa::online::JsonString("send_list")}})));
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.AllGamesKnown();
  }));

  ASSERT_TRUE(lobby.RestoreGame("51"));
  std::string refused;
  ASSERT_TRUE(WaitUntil([&] {
    for (const auto& message : lobby.TakeMessages()) {
      refused += scfa::online::FafServerSession::RestoreRefusal(message);
    }
    return !refused.empty();
  }));
  EXPECT_GE(lobby.GameListAge(), 0.0);
  EXPECT_EQ(lobby.RestoredGame(), "");
  lobby.Disconnect();
  EXPECT_FALSE(lobby.AllGamesKnown());
  std::lock_guard<std::mutex> guard(lock);
  EXPECT_EQ(asked, R"({"command":"restore_game_session","request_id":"scfa-restore","game_id":51})");
  EXPECT_NE(refused.find("player of this match"), std::string::npos);
}

/**
 * FAF answers a restore only when it refuses, and refuses a second one: the player is in that game already.
 */
TEST(
  OnlineFafLobby,
  AMatchIsAskedBackOnceAndGivenUpOnce
)
{
  std::mutex lock;
  std::vector<std::string> sent;
  EchoServer server(false, [&](const std::string& received) -> std::vector<std::string> {
    const std::string line = received.substr(0, received.find('\n'));
    const auto message = scfa::online::ParseJson(line);
    const std::string command = message ? message->String("command") : "";
    if (command == "ask_session") {
      return {"{\"command\":\"session\",\"session\":1}\n"};
    }
    if (command == "auth") {
      return {"{\"command\":\"welcome\",\"me\":{\"id\":2,\"login\":\"Dostya\"}}\n"};
    }
    std::lock_guard<std::mutex> guard(lock);
    sent.push_back(line);
    return {};
  });
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  scfa::online::FafServerSession lobby(settings);
  EXPECT_FALSE(lobby.RestoreGame("51")); // not signed in
  EXPECT_EQ(lobby.RestoredGame(), "");
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return lobby.GetState() == scfa::online::FafServerSession::State::SignedIn;
  }));
  ASSERT_TRUE(lobby.RestoreGame("51"));
  ASSERT_TRUE(lobby.RestoreGame("51"));
  EXPECT_EQ(lobby.RestoredGame(), "51");
  lobby.EndGame();
  EXPECT_EQ(lobby.RestoredGame(), "");
  ASSERT_TRUE(WaitUntil([&] {
    std::lock_guard<std::mutex> guard(lock);
    return sent.size() >= 2;
  }));
  lobby.Disconnect();
  std::lock_guard<std::mutex> guard(lock);
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_NE(sent[0].find("restore_game_session"), std::string::npos);
  EXPECT_EQ(sent[1], R"({"command":"GameState","target":"game","args":["Ended"]})");
}

TEST(
  OnlineFafLobby,
  MessagesForTheGameGoToTheGameHandler
)
{
  EchoServer server(false, [](const std::string& received) -> std::vector<std::string> {
    const auto message = scfa::online::ParseJson(received.substr(0, received.find('\n')));
    if (!message) {
      return {};
    }
    if (message->String("command") == "ask_session") {
      return {"{\"command\":\"session\",\"session\":1}\n"};
    }
    if (message->String("command") == "auth") {
      return {"{\"command\":\"welcome\",\"me\":{\"id\":2,\"login\":\"Dostya\"}}\n"
              "{\"command\":\"HostGame\",\"target\":\"game\",\"args\":[\"scmp_009\"]}\n"};
    }
    return {};
  });
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  scfa::online::FafServerSession lobby(settings);
  std::mutex lock;
  std::vector<std::string> forGame;
  lobby.SetGameHandler([&](const scfa::online::JsonNode& message) {
    std::lock_guard<std::mutex> guard(lock);
    forGame.push_back(message.String("command"));
  });
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    std::lock_guard<std::mutex> guard(lock);
    return !forGame.empty();
  }));
  lobby.Disconnect();
  EXPECT_EQ(forGame.front(), "HostGame");
  for (const auto& message : lobby.TakeMessages()) {
    EXPECT_NE(message.String("command"), "HostGame");
  }
}

// --- WP4: a FAF match's switches
// ---------------------------------------------------------------------------------------

TEST(
  OnlineLaunchArgs,
  ACustomGameGetsTheServersArgsThePlayersAndTheLaunchersOwn
)
{
  using namespace scfa::online;
  const auto launchMessage = ParseJson(
    R"({"command":"game_launch","args":["/numgames",12],"uid":51,"mod":"faf","name":"x","init_mode":0,)"
    R"("game_type":"custom","rating_type":"global"})"
  );
  const auto me = ParseJson(
    R"({"id":346886,"login":"Draiget","country":"RU","clan":"BC","ratings":{)"
    R"("global":{"rating":[1523.4,85.6],"number_of_games":321},"ladder_1v1":{"rating":[1400,90],"number_of_games":50}}})"
  );
  ASSERT_TRUE(launchMessage && me);
  const GameLaunch launch = ReadGameLaunch(*launchMessage);
  EXPECT_EQ(launch.uid, "51");
  // A custom game's join names no map: the launcher takes it from the games list.
  EXPECT_TRUE(launch.mapName.empty());
  const LaunchPlayer player = ReadLaunchPlayer(*me);
  EXPECT_EQ(player.id, "346886");
  ASSERT_EQ(player.ratings.size(), 2u);
  EXPECT_TRUE(player.avatarUrl.empty());
  // The picture FAF gave a player comes with the record; one without it, or with something else there, has none.
  const auto decorated = ParseJson(
    R"({"id":7,"login":"Brackman","avatar":{"url":"https://content.faforever.com/faf/avatars/qai2.png",)"
    R"("tooltip":"QAI"},"ratings":{}})"
  );
  const auto odd = ParseJson(R"({"id":8,"login":"Dostya","avatar":"none"})");
  ASSERT_TRUE(decorated && odd);
  EXPECT_EQ(ReadLaunchPlayer(*decorated).avatarUrl, "https://content.faforever.com/faf/avatars/qai2.png");
  EXPECT_EQ(ReadLaunchPlayer(*decorated).avatarTip, "QAI");
  EXPECT_TRUE(ReadLaunchPlayer(*odd).avatarUrl.empty());
  LaunchLocal local;
  local.replayPort = 52115;
  local.logFile = "C:\\logs\\game_51.log";
  local.forceRelay = true;
  const std::vector<std::string> expected{
    "/numgames",
    "12",
    "/mean",
    "1523",
    "/deviation",
    "86",
    "/country",
    "RU",
    "/clan",
    "BC",
    "/init",
    "init_faf.lua",
    "/nobugreport",
    "/savereplay",
    "gpgnet://127.0.0.1:52115/51/Draiget.SCFAreplay",
    "/gpgnet",
    "in-process",
    "/log",
    "C:\\logs\\game_51.log",
    "/nativenet",
    "/nativenetrelay",
  };
  EXPECT_EQ(BuildLaunchArgs(launch, &player, local), expected);
}

TEST(
  OnlineLaunchArgs,
  TheRatingPairIsNeverLeftOut
)
{
  using namespace scfa::online;
  GameLaunch launch;
  launch.uid = "7";
  launch.ratingType = "tmm_2v2";
  LaunchLocal local;
  local.nativeNet = false;
  // No player record: the TrueSkill starting pair.
  auto args = BuildLaunchArgs(launch, nullptr, local);
  ASSERT_GE(args.size(), 4u);
  EXPECT_EQ(
    std::vector<std::string>(args.begin(), args.begin() + 4),
    (std::vector<std::string>{"/mean", "1500", "/deviation", "500"})
  );
  // A rating type the player has no rating in: their global one.
  LaunchPlayer player;
  player.login = "Bo";
  player.ratings["global"] = {1200.0, 150.0, 10};
  args = BuildLaunchArgs(launch, &player, local);
  EXPECT_EQ(
    std::vector<std::string>(args.begin(), args.begin() + 4),
    (std::vector<std::string>{"/mean", "1200", "/deviation", "150"})
  );
}

/**
 * A game on our server gets the player's own switches alone (FAF's lobby script puts them in the player's slot: the
 * flag, clan and rating the other players see), with no launcher link, replay or network switch.
 */
TEST(
  OnlineLaunchArgs,
  AServerGameGetsThePlayersOwnSwitches
)
{
  using namespace scfa::online;
  LaunchPlayer player;
  player.login = "Draiget";
  player.country = "RU";
  player.clan = "BC";
  player.ratings["global"] = {1523.4, 86.2, 9};
  player.ratings["ladder_1v1"] = {1700.0, 70.0, 3};
  EXPECT_EQ(
    BuildPlayerArgs(&player, "global"),
    (std::vector<std::string>{"/mean", "1523", "/deviation", "86", "/country", "RU", "/clan", "BC", "/numgames", "12"})
  );
  // No player record yet: the starting pair, and nothing else to say.
  EXPECT_EQ(BuildPlayerArgs(nullptr, "global"), (std::vector<std::string>{"/mean", "1500", "/deviation", "500"}));
}

/**
 * FAF's game service names the faction; its lobby server sent the number.
 */
TEST(
  OnlineLaunchArgs,
  ReadsTheFactionAsANameAndAsANumber
)
{
  using namespace scfa::online;
  const auto faction = [](const std::string& value) {
    const auto message = ParseJson(R"({"command":"game_launch","uid":1,"mod":"faf","faction":)" + value + "}");
    return message ? ReadGameLaunch(*message).faction.value_or(0) : -1;
  };
  EXPECT_EQ(faction(R"("uef")"), 1);
  EXPECT_EQ(faction(R"("aeon")"), 2);
  EXPECT_EQ(faction(R"("cybran")"), 3);
  EXPECT_EQ(faction(R"("seraphim")"), 4);
  EXPECT_EQ(faction("3"), 3);
  EXPECT_EQ(faction("null"), 0);
}

/**
 * FAF's server sends the id as a number, and null when it made no game (ladder_service.py).
 */
TEST(
  OnlineLaunchArgs,
  ACancelIsForTheMatchItNames
)
{
  using namespace scfa::online;
  const auto cancels = [](const std::string& cancel, const GameLaunch& launch) {
    const auto message = ParseJson(cancel);
    EXPECT_TRUE(message) << cancel;
    return message && CancelsLaunch(*message, launch);
  };
  const auto launchMessage = ParseJson(R"({"command":"game_launch","uid":28350905,"mod":"faf"})");
  ASSERT_TRUE(launchMessage);
  const GameLaunch launch = ReadGameLaunch(*launchMessage);
  EXPECT_TRUE(cancels(R"({"command":"match_cancelled","game_id":28350905})", launch));
  EXPECT_FALSE(cancels(R"({"command":"match_cancelled","game_id":28350893})", launch));
  EXPECT_FALSE(cancels(R"({"command":"match_cancelled","game_id":null})", launch));
  EXPECT_FALSE(cancels(R"({"command":"match_cancelled"})", launch));
  // No match here yet: a cancel names none, whatever it carries.
  EXPECT_FALSE(cancels(R"({"command":"match_cancelled","game_id":null})", GameLaunch{}));
  EXPECT_FALSE(cancels(R"({"command":"match_cancelled","game_id":""})", GameLaunch{}));
}

TEST(
  OnlineLaunchArgs,
  AMatchmakerGameGetsItsFactionTeamSpotAndOptions
)
{
  using namespace scfa::online;
  const auto launchMessage = ParseJson(
    R"({"command":"game_launch","args":["/numgames",3],"uid":900,"mod":"faf","game_type":"matchmaker",)"
    R"("rating_type":"ladder_1v1","faction":3,"team":2,"expected_players":2,"map_position":1,)"
    R"("mapname":"dualgap_adaptive.v0014","game_options":{"Share":"ShareUntilDeath"}})"
  );
  ASSERT_TRUE(launchMessage);
  const GameLaunch launch = ReadGameLaunch(*launchMessage);
  // The map the launcher has to have before the game starts (FAF's server: ladder_service.py make_game_options).
  EXPECT_EQ(launch.mapName, "dualgap_adaptive.v0014");
  LaunchPlayer player;
  player.login = "Ann";
  player.ratings["ladder_1v1"] = {1650.0, 70.0, 40};
  LaunchLocal local;
  local.nativeNet = false;
  const std::vector<std::string> expected{
    "/numgames",
    "3",
    "/mean",
    "1650",
    "/deviation",
    "70",
    "/cybran",
    "/team",
    "2",
    "/players",
    "2",
    "/startspot",
    "1",
    "/gameoptions",
    "Share:ShareUntilDeath",
    "/init",
    "init_faf.lua",
    "/nobugreport",
    "/gpgnet",
    "in-process",
  };
  EXPECT_EQ(BuildLaunchArgs(launch, &player, local), expected);
}

TEST(
  OnlineWebSocket,
  WhatIsSentBeforeFinishArrives
)
{
  const std::string bytes(100000, 'r');
  // Also with a message of the server's that nobody has read.
  for (const std::string& unread : {std::string(), std::string("\x81\x02hi", 4)}) {
    for (int round = 0; round < 5; ++round) { // without the wait Windows loses bytes in most rounds, not in all
      EchoServer server(false, [](const std::string&) {
        return std::vector<std::string>{};
      }, unread);
      platform::http::WebSocket socket;
      ASSERT_TRUE(socket.Open(server.Url()));
      for (std::size_t at = 0; at < bytes.size(); at += 16384) {
        ASSERT_TRUE(socket.SendBinary(std::string_view(bytes).substr(at, 16384)));
      }
      const auto answered = socket.Finish();
      ASSERT_TRUE(answered) << answered.error();
      EXPECT_TRUE(*answered);
      EXPECT_TRUE(server.ReceivedBinary() == bytes) << server.ReceivedBinary().size(); // at once: Finish waited for it
      EXPECT_FALSE(socket.IsOpen());
    }
  }
}

TEST(
  OnlineWebSocket,
  CloseEndsTheWaitForAServerThatNeverAnswers
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  server.atClose = EchoServer::AtClose::Ignores;
  platform::http::WebSocket socket;
  ASSERT_TRUE(socket.Open(server.Url()));
  auto finished = std::async(std::launch::async, [&socket] {
    return socket.Finish();
  });
  EXPECT_TRUE(WaitUntil([&] {
    return server.gotClose.load();
  }));
  const auto second = socket.Finish(); // has no connection, and must not take the first one's place
  ASSERT_TRUE(second);
  EXPECT_FALSE(*second);
  socket.Close();
  const auto answered = finished.get();
  ASSERT_TRUE(answered) << answered.error(); // an error would say that it waited until its time was over
  EXPECT_FALSE(*answered);
}

TEST(
  OnlineWebSocket,
  AServerThatLeavesWithoutAnAnswerIsAnError
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  server.atClose = EchoServer::AtClose::Leaves;
  platform::http::WebSocket socket;
  ASSERT_TRUE(socket.Open(server.Url()));
  ASSERT_TRUE(socket.SendBinary("the end"));
  const auto answered = socket.Finish();
  EXPECT_TRUE(server.gotClose); // it left after the goodbye, not before
  ASSERT_FALSE(answered.has_value());
  EXPECT_FALSE(answered.error().empty());
}

TEST(
  OnlineWebSocket,
  ASlowServerGetsEverythingHoweverLongItTakes
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  server.KeepLittle();
  server.mayRead = 0;
  platform::http::WebSocket socket;
  ASSERT_TRUE(socket.Open(server.Url()));
  const std::string bytes(4000000, 'r');
  auto sent = std::async(std::launch::async, [&] {
    return socket.SendBinary(bytes);
  });
  while (sent.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
    server.mayRead += 262144; // until the systems hold the rest
  }
  ASSERT_TRUE(sent.get());
#if SCFA_PLATFORM_WINDOWS
  const auto quiet = std::chrono::milliseconds(500); // times 20
#else
  const auto quiet = std::chrono::milliseconds(2500);
#endif
  auto finished = std::async(std::launch::async, [&] {
    return socket.Finish(quiet);
  });
  // Three portions, each well before `quiet` is over, together longer. macOS keeps up to 522 KB for the server,
  // whatever it asks for, and takes more only when half of that has been read; a portion is larger than this half.
  for (int portion = 0; portion < 3; ++portion) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    server.mayRead += 327680;
  }
  server.mayRead = -1;
  const auto answered = finished.get();
  ASSERT_TRUE(answered) << answered.error();
  EXPECT_TRUE(*answered);
  EXPECT_TRUE(server.ReceivedBinary() == bytes) << server.ReceivedBinary().size();
}

TEST(
  OnlineWebSocket,
  FinishGivesUpWhenNothingMoves
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  server.atClose = EchoServer::AtClose::Ignores;
  platform::http::WebSocket socket;
  ASSERT_TRUE(socket.Open(server.Url()));
  ASSERT_TRUE(socket.SendBinary("the end"));
  auto finished = std::async(std::launch::async, [&socket] {
    return socket.Finish(std::chrono::milliseconds(100));
  });
  EXPECT_EQ(finished.wait_for(std::chrono::seconds(8)), std::future_status::ready); // WinHTTP's own limit is 10 seconds
  const auto answered = finished.get();
  EXPECT_TRUE(server.gotClose);
  ASSERT_FALSE(answered.has_value());
  EXPECT_TRUE(answered.error().contains("didn't answer")) << answered.error();
}

TEST(
  OnlineWebSocket,
  FinishUsesWhatReceiveHadReadAlready
)
{
  // A whole message and the start of a second in one go; its rest comes only during the goodbye.
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  }, std::string("\x81\x02hi\x81\x05he", 8));
  server.rawBeforeClose = "llo";
  platform::http::WebSocket socket;
  ASSERT_TRUE(socket.Open(server.Url()));
  std::string message;
  ASSERT_TRUE(socket.Receive(message));
  EXPECT_EQ(message, "hi");
  const auto answered = socket.Finish();
  ASSERT_TRUE(answered) << answered.error();
  EXPECT_TRUE(*answered);
}

/**
 * Waits until `count` is above 0 and has stood for half a second: who counts there is stuck.
 */
template <class Count>
bool WaitUntilItStands(
  Count count
)
{
  std::uint64_t last = 0;
  int looks = 0;
  return WaitUntil([&] {
    const std::uint64_t now = count();
    looks = now == last && now > 0 ? looks + 1 : 0;
    last = now;
    return looks >= 25; // WaitUntil looks every 20 ms
  });
}

/**
 * Close on a thread of its own; whether it came back, and `sender` ended, while the server still reads nothing.
 */
bool ClosesWhileTheServerStalls(
  platform::http::WebSocket& socket,
  EchoServer& server,
  std::future<void>& sender
)
{
  std::atomic<bool> closed{false};
  std::thread closer([&] {
    socket.Close();
    closed = true;
  });
  const bool atOnce = WaitUntil([&] {
    return closed.load() && sender.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  });
  server.mayRead = -1; // lets go of a Close that waits after all, so that the test ends
  closer.join();
  return atOnce;
}

TEST(
  OnlineWebSocket,
  CloseWaitsForNoServerThatStalls
)
{
  const std::string chunk(16384, 'r');
  std::atomic<std::uint64_t> fit{0};
  { // beside a send that is stuck
    EchoServer server(false, [](const std::string&) {
      return std::vector<std::string>{};
    });
    server.KeepLittle();
    server.mayRead = 0;
    platform::http::WebSocket socket;
    ASSERT_TRUE(socket.Open(server.Url()));
    auto sender = std::async(std::launch::async, [&] {
      while (socket.SendBinary(chunk)) {
        ++fit;
      }
    });
    EXPECT_TRUE(WaitUntilItStands([&] {
      return fit.load();
    }));
    EXPECT_TRUE(ClosesWhileTheServerStalls(socket, server, sender));
  }
  { // with no room for a goodbye, and no send under way either when as many fit as before
    EchoServer server(false, [](const std::string&) {
      return std::vector<std::string>{};
    });
    server.KeepLittle();
    server.mayRead = 0;
    platform::http::WebSocket socket;
    ASSERT_TRUE(socket.Open(server.Url()));
    std::atomic<std::uint64_t> sent{0};
    auto sender = std::async(std::launch::async, [&] {
      while (sent < fit && socket.SendBinary(chunk)) {
        ++sent;
      }
    });
    EXPECT_TRUE(WaitUntilItStands([&] {
      return sent.load();
    }));
    EXPECT_TRUE(ClosesWhileTheServerStalls(socket, server, sender));
  }
}

TEST(
  OnlineWebSocket,
  FinishWithoutAConnectionHasNoAnswer
)
{
  platform::http::WebSocket socket;
  const auto answered = socket.Finish();
  ASSERT_TRUE(answered);
  EXPECT_FALSE(*answered);
}

// --- WP4: the live replay relay
// ----------------------------------------------------------------------------------------

TEST(
  OnlineReplayRelay,
  PassesTheGamesStreamOnWithItsOpening
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::ReplayRelay relay(settings);
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start({});

  // A fake game: the posting opening, then 100 KB of replay, then the end of the stream.
  std::string stream = std::string("P/51/Tester") + '\0';
  for (int i = 0; i < 100000; ++i) {
    stream += static_cast<char>((i * 7) & 0xFF);
  }
  {
    net::SocketHandle game = ConnectLocal(*port);
    ASSERT_NE(game, net::kInvalidSocket);
    for (std::size_t at = 0; at < stream.size(); at += 7000) {
      const std::size_t size = std::min<std::size_t>(7000, stream.size() - at);
      (void)net::SendAll(game, stream.data() + at, size);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    net::CloseSocket(game);
  }
  EXPECT_TRUE(relay.Finish(std::chrono::seconds(20)));
  EXPECT_EQ(relay.BytesFromGame(), stream.size());
  EXPECT_EQ(relay.BytesSent(), stream.size());
  ASSERT_TRUE(WaitUntil([&] {
    return server.ReceivedBinary().size() >= stream.size();
  }));
  EXPECT_EQ(server.ReceivedBinary(), stream); // the opening kept, every byte in order
}

TEST(
  OnlineReplayRelay,
  AnUploadThatBeginsAfterTheGameArrivesWhole
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::ReplayRelay relay(settings);
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  // The first try finds no sign-in, so everything is sent in one go once the game has ended, and then closed.
  relay.Start([tries = 0]() mutable -> std::expected<std::string, std::string> {
    return tries++ == 0 ? std::expected<std::string, std::string>(std::unexpected(std::string("not yet"))) : "ACCESS";
  });
  const std::string stream = std::string("P/51/Tester") + '\0' + std::string(100000, 'r');
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  EXPECT_TRUE(net::SendAll(game, stream.data(), stream.size()));
  net::CloseSocket(game);
  ASSERT_TRUE(relay.Finish(std::chrono::seconds(20)));
  EXPECT_EQ(server.ReceivedBinary(), stream); // at once: sent means arrived
}

TEST(
  OnlineReplayRelay,
  EndsByItselfWhenTheMatchEndsBeforeAGameCame
)
{
  scfa::online::ReplayRelay relay;
  ASSERT_TRUE(relay.Listen());
  relay.Start({});
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_FALSE(relay.Ended()); // a game may still come
  relay.GameEnded();
  EXPECT_TRUE(WaitUntil([&] {
    return relay.Ended();
  }));
}

TEST(
  OnlineReplayRelay,
  StopEndsAnUploadToAServerThatStalls
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  server.KeepLittle();
  server.mayRead = 0;
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::ReplayRelay relay(settings);
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start({});
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  std::thread player([&] { // the relay takes no more while its upload stands, so the game's side stands too
    const std::string stream = std::string("P/51/Tester") + '\0' + std::string(16 * 1024 * 1024, 'r');
    (void)net::SendAll(game, stream.data(), stream.size());
  });
  EXPECT_TRUE(WaitUntilItStands([&] {
    return relay.BytesSent();
  }));
  EXPECT_FALSE(relay.Ended()); // all that a frame of the launcher asks
  std::atomic<bool> stopped{false};
  std::thread quitting([&] {
    relay.Stop();
    stopped = true;
  });
  EXPECT_TRUE(WaitUntil([&] { // while the server still reads nothing
    return stopped.load();
  }));
  server.mayRead = -1; // lets go of a Stop that waits after all, so that the test ends
  quitting.join();
  EXPECT_TRUE(relay.Ended());
  player.join();
  net::CloseSocket(game);
}

TEST(
  OnlineReplayRelay,
  StopDoesNotWaitForAServerThatNeverSaysGoodbye
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  server.atClose = EchoServer::AtClose::Ignores;
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  std::mutex logLock;
  std::string log;
  scfa::online::ReplayRelay relay(settings);
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.SetLog([&](const char* const line) {
    const std::lock_guard<std::mutex> lock(logLock);
    log += std::string(line) + '\n';
  });
  relay.Start({});
  const std::string stream = std::string("P/51/Tester") + '\0' + "a recording";
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  EXPECT_TRUE(net::SendAll(game, stream.data(), stream.size()));
  net::CloseSocket(game);
  ASSERT_TRUE(WaitUntil([&] {
    return server.gotClose.load();
  }));
  relay.Stop();
  EXPECT_FALSE(relay.Finish(std::chrono::milliseconds(0))); // nobody knows whether it arrived
  const std::lock_guard<std::mutex> lock(logLock);
  // That is said when the wait's time is over.
  EXPECT_EQ(log.find("may lack its end"), std::string::npos) << log;
}

namespace
{
  /**
   * A game that sends `stream` to the relay at `port` and ends.
   */
  void PlayGame(
    const std::uint16_t port,
    const std::string& stream
  )
  {
    net::SocketHandle game = ConnectLocal(port);
    ASSERT_NE(game, net::kInvalidSocket);
    (void)net::SendAll(game, stream.data(), stream.size());
    net::CloseSocket(game);
  }
} // namespace

TEST(
  OnlineReplayRelay,
  KeepsTheRecordingWithoutHoldingTheUpload
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  });
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  std::string kept;
  bool keptWhole = false;
  std::promise<void> disk;
  scfa::online::ReplayRelay relay(settings);
  relay.SetKeep([&, written = disk.get_future().share()](const std::string_view recording, const bool whole) {
    kept = recording;
    keptWhole = whole;
    (void)written.wait_for(std::chrono::seconds(20)); // a disk that takes its time
  });
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  // The first try finds no sign-in, so that the whole upload is still to do when the game's stream has ended.
  relay.Start([tries = 0]() mutable -> std::expected<std::string, std::string> {
    return tries++ == 0 ? std::expected<std::string, std::string>(std::unexpected(std::string("not yet"))) : "ACCESS";
  });
  const std::string opening = std::string("P/51/Tester") + '\0';
  const std::string recording = std::string("Supreme Commander") + '\0' + std::string(100000, 'r');
  PlayGame(*port, opening + recording);
  EXPECT_TRUE(WaitUntil([&] {
    return server.ReceivedBinary().size() >= opening.size() + recording.size();
  }));
  EXPECT_FALSE(relay.Ended());
  disk.set_value();
  ASSERT_TRUE(relay.Finish(std::chrono::seconds(20)));
  EXPECT_TRUE(relay.Ended());
  EXPECT_EQ(kept, recording); // what the game would write to a file: no opening
  EXPECT_TRUE(keptWhole);
}

TEST(
  OnlineReplayRelay,
  KeepsTheRecordingThatFafDoesNotTake
)
{
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = "ws://127.0.0.1:1"; // nobody listens
  std::promise<std::string> kept;
  scfa::online::ReplayRelay relay(settings);
  relay.SetKeep([&kept](const std::string_view recording, bool) {
    kept.set_value(std::string(recording));
  });
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start({});
  PlayGame(*port, std::string("P/51/Tester") + '\0' + "a recording");
  auto recording = kept.get_future();
  ASSERT_EQ(recording.wait_for(std::chrono::seconds(20)), std::future_status::ready);
  EXPECT_EQ(recording.get(), "a recording");
  EXPECT_FALSE(relay.Ended()); // it goes on trying to send
  relay.Stop();
  EXPECT_TRUE(relay.Ended());
  EXPECT_FALSE(relay.Finish(std::chrono::milliseconds(0)));
}

TEST(
  OnlineReplayRelay,
  KeepsNothingOfAGameThatNeverBegan
)
{
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = "ws://127.0.0.1:1";
  std::atomic<bool> kept{false};
  scfa::online::ReplayRelay relay(settings);
  relay.SetKeep([&kept](std::string_view, bool) {
    kept = true;
  });
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start({});
  PlayGame(*port, std::string("P/51/Tester") + '\0');
  EXPECT_TRUE(WaitUntil([&] {
    return relay.BytesFromGame() == 12u;
  }));
  relay.Stop();
  EXPECT_FALSE(kept.load());
}

TEST(
  OnlineReplayRelay,
  KeepsWhatTheGameSentWhileTheUploadStood
)
{
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = "ws://127.0.0.1:1";
  std::string kept;
  bool keptWhole = false;
  std::promise<void> asked;
  std::promise<void> answer;
  scfa::online::ReplayRelay relay(settings);
  relay.SetKeep([&](const std::string_view recording, const bool whole) {
    kept = recording;
    keptWhole = whole;
  });
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  // The upload stands at its first step, as with a service that doesn't answer.
  relay.Start(
    [&asked,
     released = answer.get_future().share(),
     first = true]() mutable -> std::expected<std::string, std::string> {
    if (std::exchange(first, false)) {
      asked.set_value();
      (void)released.wait_for(std::chrono::seconds(20));
    }
    return std::unexpected(std::string("no answer"));
  }
  );
  const std::string opening = std::string("P/51/Tester") + '\0';
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  ASSERT_TRUE(net::SendAll(game, opening.data(), opening.size()));
  ASSERT_EQ(asked.get_future().wait_for(std::chrono::seconds(20)), std::future_status::ready);
  const std::string recording(20000, 'r'); // the rest of the game, which nobody reads yet
  ASSERT_TRUE(net::SendAll(game, recording.data(), recording.size()));
  net::CloseSocket(game);
  auto signedOut = std::async(std::launch::async, [&relay] {
    relay.Stop();
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200)); // it has begun and waits for the upload's step
  answer.set_value();
  signedOut.get();
  EXPECT_EQ(kept, recording);
  EXPECT_TRUE(keptWhole);
}

TEST(
  OnlineReplayRelay,
  SaysWhenTheRecordingWasCut
)
{
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = "ws://127.0.0.1:1";
  std::string kept;
  bool keptWhole = true;
  scfa::online::ReplayRelay relay(settings);
  relay.SetKeep([&](const std::string_view recording, const bool whole) {
    kept = recording;
    keptWhole = whole;
  });
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start({});
  const std::string stream = std::string("P/51/Tester") + '\0' + "a part";
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  (void)net::SendAll(game, stream.data(), stream.size());
  EXPECT_TRUE(WaitUntil([&] {
    return relay.BytesFromGame() == stream.size();
  }));
  relay.Stop(); // the player quits in the middle of the game
  net::CloseSocket(game);
  EXPECT_EQ(kept, "a part");
  EXPECT_FALSE(keptWhole);
}

namespace
{
  /**
   * Counts every request and gives `answer` to it after `delay`: FAF's user service.
   */
  class UserServiceStub
  {
  public:
    explicit UserServiceStub(
      std::string answer,
      const std::chrono::milliseconds delay = std::chrono::milliseconds(0)
    )
      : mAnswer(std::move(answer))
      , mDelay(delay)
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        while (!mStop.load()) {
          const int ready = net::WaitReadable(mListener, 100);
          if (ready <= 0) {
            continue;
          }
          net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
          net::NoSigPipe(client);
          if (client == net::kInvalidSocket) {
            continue;
          }
          std::string request;
          char c = 0;
          while (request.find("\r\n\r\n") == std::string::npos && ::recv(client, &c, 1, 0) == 1) {
            request += c;
          }
          ++mRequests;
          std::this_thread::sleep_for(mDelay);
          (void)net::SendAll(client, mAnswer.data(), mAnswer.size());
          net::CloseSocket(client);
        }
      });
    }

    ~UserServiceStub()
    {
      mStop = true;
      if (mThread.joinable()) {
        mThread.join();
      }
      net::CloseSocket(mListener);
    }

    [[nodiscard]] std::string Url() const
    {
      return "http://127.0.0.1:" + std::to_string(mPort);
    }

    [[nodiscard]] int Requests() const
    {
      return mRequests.load();
    }

  private:
    const std::string mAnswer;
    const std::chrono::milliseconds mDelay;
    net::SocketHandle mListener = net::kInvalidSocket;
    unsigned short mPort = 0;
    std::atomic<bool> mStop{false};
    std::atomic<int> mRequests{0};
    std::thread mThread;
  };

  /**
   * The user service's answer with the address of a server on this computer.
   */
  std::string AddressAnswer(
    const unsigned short port
  )
  {
    const std::string body = R"({"accessUrl":"ws://127.0.0.1:)" + std::to_string(port) + R"(/"})";
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  }
} // namespace

// The player signs out while the address is still being fetched: nothing is open yet that Disconnect could close, and
// the session went on to connect and waited 30 s for the answer, with the game's thread waiting for the session's.
TEST(
  OnlineFafLobby,
  DisconnectDuringTheAddressRequestIsNotFollowedByAConnect
)
{
  net::SocketHandle silent = SilentServer();
  ASSERT_NE(silent, net::kInvalidSocket);
  UserServiceStub userService(AddressAnswer(net::LocalPort(silent)), std::chrono::seconds(1));
  scfa::online::FafServerSessionSettings settings;
  settings.userServiceUrl = userService.Url();
  settings.testUniqueId = "test-uid";
  scfa::online::FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return userService.Requests() == 1;
  }));
  const auto started = std::chrono::steady_clock::now();
  lobby.Disconnect();
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
  EXPECT_EQ(lobby.GetState(), scfa::online::FafServerSession::State::Disconnected) << lobby.Message();
  net::CloseSocket(silent);
}

/**
 * The player leaves FAF's lobby and comes back while the first connection still makes its unique_id: leaving doesn't
 * wait for it, nothing of the first session is left, and the new connection gets only its own messages.
 */
TEST(
  OnlineFafLobby,
  LeavingAndComingBackKeepsTheConnectionsApart
)
{
  std::promise<void> release;
  const std::shared_future<void> released = release.get_future().share();
  std::atomic<bool> firstWaits{false};
  std::atomic<bool> firstDone{false};
  std::mutex receivedLock;
  std::vector<std::string> received;
  const auto command = [](const std::string& text) {
    const auto message = scfa::online::ParseJson(text.substr(0, text.find('\n')));
    return message ? message->String("command") : std::string();
  };
  EchoServer first(false, [&](const std::string& text) -> std::vector<std::string> {
    if (command(text) == "ask_session") {
      return {"{\"command\":\"session\",\"session\":1}\n"};
    }
    return {};
  });
  EchoServer second(false, [&](const std::string& text) -> std::vector<std::string> {
    {
      const std::lock_guard<std::mutex> guard(receivedLock);
      received.push_back(text);
    }
    if (command(text) == "ask_session") {
      release.set_value(); // the first one's unique_id is ready while this one waits for its session
      (void)WaitUntil([&] {
        return firstDone.load();
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      return {"{\"command\":\"session\",\"session\":2}\n"};
    }
    if (command(text) == "auth") {
      return {"{\"command\":\"welcome\",\"me\":{\"id\":2,\"login\":\"Second\"}}\n"};
    }
    return {};
  });
  UserServiceStub userService(AddressAnswer(1));
  std::atomic<bool> toSecond{false};
  scfa::online::FafServerSessionSettings settings;
  settings.userServiceUrl = userService.Url();
  settings.reachAt = [&](const std::string&) {
    return toSecond.load() ? second.Url() : first.Url();
  };
  settings.makeUniqueId = [&](const std::string& session) -> std::expected<std::string, std::string> {
    if (session == "1") {
      firstWaits = true;
      (void)released.wait_for(std::chrono::seconds(10));
      firstDone = true;
    }
    return "uid-of-" + session;
  };
  scfa::online::FafServerSession lobby(settings);
  const auto token = [] {
    return std::expected<std::string, std::string>("ACCESS");
  };
  lobby.Connect(token);
  ASSERT_TRUE(WaitUntil([&] {
    return firstWaits.load();
  }));
  const auto started = std::chrono::steady_clock::now();
  lobby.DisconnectAndClear();
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
  EXPECT_EQ(lobby.GetState(), scfa::online::FafServerSession::State::Disconnected);
  EXPECT_TRUE(lobby.Message().empty()) << lobby.Message();
  EXPECT_FALSE(lobby.Send(scfa::online::JsonObject({{"command", scfa::online::JsonString("late")}})).has_value());
  toSecond = true;
  lobby.Connect(token);
  ASSERT_TRUE(
    WaitUntil([&] {
    return lobby.GetState() == scfa::online::FafServerSession::State::SignedIn;
  })
  ) << lobby.Message();
  EXPECT_EQ(lobby.Login(), "Second");
  lobby.Disconnect();
  const std::lock_guard<std::mutex> guard(receivedLock);
  ASSERT_EQ(received.size(), 2u);
  EXPECT_NE(received[1].find("uid-of-2"), std::string::npos) << received[1];
}

/**
 * A message that FAF's server doesn't take keeps the sending thread waiting; leaving the lobby ends that send, and
 * waits for nothing.
 */
TEST(
  OnlineFafLobby,
  LeavingEndsASendThatIsStuck
)
{
  std::atomic<bool> asked{false};
  EchoServer server(false, [&](const std::string&) -> std::vector<std::string> {
    asked = true;
    return {};
  });
  server.KeepLittle();
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = server.Url();
  settings.testUniqueId = "test-uid";
  scfa::online::FafServerSession lobby(settings);
  lobby.Connect([] {
    return std::expected<std::string, std::string>("ACCESS");
  });
  ASSERT_TRUE(WaitUntil([&] {
    return asked.load();
  }));
  server.mayRead = 0;
  auto sent = std::async(std::launch::async, [&] {
    return lobby.Send(scfa::online::JsonObject({{"command", scfa::online::JsonString(std::string(64000000, 'r'))}}));
  });
  ASSERT_EQ(sent.wait_for(std::chrono::seconds(1)), std::future_status::timeout) << "the send isn't stuck";
  auto left = std::async(std::launch::async, [&] {
    lobby.DisconnectAndClear();
  });
  EXPECT_EQ(left.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  EXPECT_EQ(sent.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  server.mayRead = -1; // lets go of what waits after all, so that the test ends
  left.get();
  EXPECT_FALSE(sent.get().has_value());
}

/**
 * The game's log sink may read the session's state (what the launcher shows comes from there).
 */
TEST(
  OnlineFafLobby,
  TheLogSinkMayAskTheSession
)
{
  // Outlives the test: where the session logs under its own lock, its thread never ends.
  struct Shared
  {
    std::unique_ptr<scfa::online::FafServerSession> lobby;
    std::atomic<int> lines{0};
  };
  auto* const shared = new Shared;
  scfa::online::FafServerSessionSettings settings;
  settings.webSocketUrl = "ws://127.0.0.1:1/";
  settings.testUniqueId = "test-uid";
  shared->lobby = std::make_unique<scfa::online::FafServerSession>(settings);
  shared->lobby->SetLog([shared](const char*) {
    (void)shared->lobby->Message();
    ++shared->lines;
  });
  shared->lobby->Connect([] {
    return std::expected<std::string, std::string>(std::unexpected(std::string("signed out")));
  });
  ASSERT_TRUE(WaitUntil([&] {
    return shared->lines.load() > 0;
  }));
  EXPECT_EQ(shared->lobby->GetState(), scfa::online::FafServerSession::State::Failed);
  delete shared;
}

TEST(
  OnlineReplayRelay,
  StopDuringTheAddressRequestIsNotFollowedByAConnect
)
{
  net::SocketHandle silent = SilentServer();
  ASSERT_NE(silent, net::kInvalidSocket);
  UserServiceStub userService(AddressAnswer(net::LocalPort(silent)), std::chrono::seconds(1));
  scfa::online::ReplayRelaySettings settings;
  settings.userServiceUrl = userService.Url();
  scfa::online::ReplayRelay relay(settings);
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start([] {
    return std::expected<std::string, std::string>("token");
  });
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  (void)net::SendAll(game, "replay", 6);
  ASSERT_TRUE(WaitUntil([&] {
    return userService.Requests() == 1;
  }));
  const auto started = std::chrono::steady_clock::now();
  relay.Stop();
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
  net::CloseSocket(game);
  net::CloseSocket(silent);
}

TEST(
  OnlineReplayRelay,
  ARefusedAddressIsAskedAgainOnlyAfterAPause
)
{
  UserServiceStub userService("HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  scfa::online::ReplayRelaySettings settings;
  settings.userServiceUrl = userService.Url();
  scfa::online::ReplayRelay relay(settings);
  std::mutex lock;
  std::vector<std::string> lines;
  relay.SetLog([&](const char* line) {
    std::lock_guard<std::mutex> guard(lock);
    lines.emplace_back(line);
  });
  const auto port = relay.Listen();
  ASSERT_TRUE(port) << port.error();
  relay.Start([] {
    return std::expected<std::string, std::string>("token");
  });

  // A game writes its replay many times a second: 30 writes, inside the relay's 2 s pause but on a very busy computer.
  const auto began = std::chrono::steady_clock::now();
  net::SocketHandle game = ConnectLocal(*port);
  ASSERT_NE(game, net::kInvalidSocket);
  const std::string piece(1000, 'r');
  for (int i = 0; i < 30; ++i) {
    (void)net::SendAll(game, piece.data(), piece.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(WaitUntil([&] {
    return relay.BytesFromGame() == 30u * piece.size();
  }));
  // The first write asked and was refused; the others asked at most once after each pause of 2 s.
  const int requests = userService.Requests(); // before the time: another one may come between the two
  const auto pauses = (std::chrono::steady_clock::now() - began) / std::chrono::seconds(2);
  EXPECT_GE(requests, 1);
  EXPECT_LE(requests, 1 + pauses);
  net::CloseSocket(game);
  relay.Stop();
  std::lock_guard<std::mutex> guard(lock);
  const auto refused = std::count_if(lines.begin(), lines.end(), [](const std::string& line) {
    return line.find("answered 401") != std::string::npos;
  });
  EXPECT_GE(refused, 1);
  EXPECT_LE(refused, 1 + (std::chrono::steady_clock::now() - began) / std::chrono::seconds(2));
}

TEST(
  OnlineReplayRelay,
  LiveViewerDoesNotGiveAnErrorTextToTheGame
)
{
  // Send a complete 16-byte text frame first. The fixture's default binary path records
  // uploads without sending a reply, so a text callback there would never run.
  EchoServer server(false, {}, "\x81\x10Replay not ready");
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::LiveReplayViewer viewer(settings);
  viewer.Start({}, "51", "Viewer");
  ASSERT_TRUE(WaitUntil([&] {
    const auto result = viewer.Poll();
    return !result || !result->empty();
  }));
  const auto result = viewer.Poll();
  ASSERT_FALSE(result);
  // The upgrade worked and the text frame was read: not a connect failure.
  EXPECT_EQ(result.error(), "FAF has no live replay available for this game yet.");
}

/**
 * Added in our engine implementation: a text message after the replay started is skipped, not the end of it.
 */
TEST(
  OnlineReplayRelay,
  LiveViewerSkipsATextFrameInTheMiddleOfTheStream
)
{
  const std::string opening = std::string("G/51/Viewer.scfareplay") + '\0';
  const std::string header("version\0header\0", 15);
  const std::string data(4000, static_cast<char>(0xE7));
  EchoServer server(false, [&](const std::string&) {
    return std::vector<std::string>{header, "Viewer count: 3", data};
  }, {}, true, 1);
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::LiveReplayViewer viewer(settings);
  viewer.Start({}, "51", "Viewer");
  ASSERT_TRUE(WaitUntil([&] {
    const auto result = viewer.Poll();
    return !result || !result->empty();
  }));
  const auto uri = viewer.Poll();
  ASSERT_TRUE(uri) << uri.error();
  constexpr std::string_view prefix = "gpgnet://127.0.0.1:";
  ASSERT_TRUE(uri->starts_with(prefix));
  const auto port = static_cast<std::uint16_t>(std::stoi(uri->substr(prefix.size())));
  auto game = ConnectLocal(port, 3000);
  ASSERT_NE(game, net::kInvalidSocket);
  EXPECT_TRUE(net::SendAll(game, opening.data(), opening.size()));
  std::string received(header.size() + data.size(), '\0');
  EXPECT_TRUE(ReadExactly(game, received.data(), static_cast<int>(received.size())));
  EXPECT_EQ(received, header + data);
  net::CloseSocket(game);
  viewer.Stop();
}

TEST(
  OnlineReplayRelay,
  LiveViewerStreamsBinaryFramesOnlyToTheMatchingGame
)
{
  const std::string opening = std::string("G/51/Viewer.scfareplay") + '\0';
  const std::string header("version\0header\0", 15);
  const std::string data(42000, static_cast<char>(0xE7));
  EchoServer server(false, [&](const std::string&) {
    return std::vector<std::string>{header, data};
  }, {}, true);
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::LiveReplayViewer viewer(settings);
  viewer.Start({}, "51", "Viewer");
  ASSERT_TRUE(WaitUntil([&] {
    const auto result = viewer.Poll();
    return !result || !result->empty();
  }));
  const auto uri = viewer.Poll();
  ASSERT_TRUE(uri) << uri.error();
  constexpr std::string_view prefix = "gpgnet://127.0.0.1:";
  ASSERT_TRUE(uri->starts_with(prefix));
  EXPECT_TRUE(uri->ends_with("/51/Viewer.scfareplay"));
  const auto port = static_cast<std::uint16_t>(std::stoi(uri->substr(prefix.size())));
  EXPECT_EQ(server.Received(), std::vector<std::string>{opening});

  auto game = ConnectLocal(port, 3000);
  ASSERT_NE(game, net::kInvalidSocket);
  std::string wrong = opening;
  wrong[2] = '9';
  EXPECT_TRUE(net::SendAll(game, wrong.data(), wrong.size()));
  char byte = 0;
  EXPECT_LE(::recv(game, &byte, 1, 0), 0);
  net::CloseSocket(game);

  game = ConnectLocal(port, 3000);
  ASSERT_NE(game, net::kInvalidSocket);
  EXPECT_TRUE(net::SendAll(game, opening.data(), 1));
  EXPECT_TRUE(net::SendAll(game, opening.data() + 1, opening.size() - 1));
  std::string received(header.size() + data.size(), '\0');
  EXPECT_TRUE(ReadExactly(game, received.data(), static_cast<int>(received.size())));
  EXPECT_EQ(received, header + data);
  net::CloseSocket(game);
  viewer.Stop();
}

TEST(
  OnlineReplayRelay,
  LiveViewerCanCancelWhileWaitingForTheFirstBytes
)
{
  EchoServer server(false, [](const std::string&) {
    return std::vector<std::string>{};
  }, {}, true);
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  scfa::online::LiveReplayViewer viewer(settings);
  viewer.Start({}, "5/1", "Viewer");
  EXPECT_FALSE(viewer.Poll());
  viewer.Start({}, "51", "Viewer");
  ASSERT_TRUE(WaitUntil([&] {
    return !server.Received().empty();
  }));
  EXPECT_EQ(viewer.Poll(), "");
  viewer.Stop();
  EXPECT_EQ(viewer.Poll(), "");
}

TEST(
  OnlineReplayRelay,
  LiveViewerReportsATimeoutAfterARejectedConnection
)
{
  // When the game never comes, the wait ends as a failure that Poll reports.
  const std::string opening = std::string("G/52/Viewer.scfareplay") + '\0';
  EchoServer server(false, [&](const std::string&) {
    return std::vector<std::string>{std::string("version\0header\0", 15)};
  }, {}, true);
  scfa::online::ReplayRelaySettings settings;
  settings.webSocketUrl = server.Url();
  settings.liveOpenWait = std::chrono::milliseconds(1500);
  scfa::online::LiveReplayViewer viewer(settings);
  viewer.Start({}, "52", "Viewer");
  ASSERT_TRUE(WaitUntil([&] {
    const auto result = viewer.Poll();
    return !result || !result->empty();
  }));
  const auto uri = viewer.Poll();
  ASSERT_TRUE(uri) << uri.error();
  const auto port = static_cast<std::uint16_t>(std::stoi(uri->substr(std::string_view("gpgnet://127.0.0.1:").size())));
  // A connection that sends part of an opening and holds on past the wait: the viewer closes it as the wait ends.
  auto stranger = ConnectLocal(port, 3000);
  ASSERT_NE(stranger, net::kInvalidSocket);
  EXPECT_TRUE(net::SendAll(stranger, opening.data(), 3));
  ASSERT_TRUE(WaitUntil([&] {
    return !viewer.Poll();
  }, std::chrono::milliseconds(5000)));
  EXPECT_EQ(viewer.Poll().error(), "The game did not open the live replay in time.");
  net::CloseSocket(stranger);
  viewer.Stop();
}

// --- platform::http: answers a server can get wrong ---------------------------------------------------------------

TEST(
  OnlineHttp,
  ReadsAChunkedAnswer
)
{
  PlainHttpServer server(
    "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n",
    {"5\r\nhello\r\n", "7;name=value\r\n, world\r\n", "0\r\n\r\n"},
    std::chrono::milliseconds(20),
    std::chrono::milliseconds(0)
  );
  platform::http::Call call;
  call.url = server.Url();
  long status = 0;
  std::string body;
  const auto sent = platform::http::Request(call, status, body);
  ASSERT_TRUE(sent) << sent.error();
  EXPECT_EQ(status, 200);
  EXPECT_EQ(body, "hello, world");
}

// --- FAF's chat: IRC over a WebSocket -----------------------------------------------------------------------------

TEST(
  FafChat,
  ParsesTagsSenderCommandAndTrailing
)
{
  using scfa::online::FafChat;
  const FafChat::IrcMessage message =
    FafChat::Parse("@time=2026-11-27T10:00:00.000Z;label=a\\sb :Other!user@host privmsg #aeolus :hello : world\r");
  EXPECT_EQ(message.tags.at("time"), "2026-11-27T10:00:00.000Z");
  EXPECT_EQ(message.tags.at("label"), "a b");
  EXPECT_EQ(message.nick, "Other");
  EXPECT_EQ(message.command, "PRIVMSG");
  ASSERT_EQ(message.params.size(), 2u);
  EXPECT_EQ(message.params[0], "#aeolus");
  EXPECT_EQ(message.params[1], "hello : world");
  const FafChat::IrcMessage ping = FafChat::Parse("PING :keepalive");
  EXPECT_EQ(ping.command, "PING");
  ASSERT_EQ(ping.params.size(), 1u);
  EXPECT_EQ(ping.params[0], "keepalive");
}

TEST(
  FafChat,
  SignsInWithSaslJoinsReadsHistoryAndSays
)
{
  using namespace scfa::online;
  EchoServer server(false, [](const std::string& received) -> std::vector<std::string> {
    if (received == "CAP LS 302") {
      return {":srv CAP * LS :sasl=PLAIN server-time message-tags draft/chathistory batch"};
    }
    if (received.rfind("CAP REQ", 0) == 0) {
      return {":srv CAP * ACK :sasl server-time message-tags draft/chathistory batch"};
    }
    if (received == "AUTHENTICATE PLAIN") {
      return {"AUTHENTICATE +"};
    }
    if (received.rfind("AUTHENTICATE ", 0) == 0) {
      return {":srv 903 Tester :SASL authentication successful"};
    }
    if (received.rfind("USER ", 0) == 0) {
      return {":srv 001 Tester :Welcome to FAF's chat"};
    }
    if (received == "JOIN #aeolus") {
      return {
        ":Tester!u@h JOIN #aeolus",
        ":srv 353 Tester = #aeolus :Tester @Mod Other",
        ":srv 332 Tester #aeolus :Welcome to FAF"
      };
    }
    if (received.rfind("CHATHISTORY LATEST #aeolus", 0) == 0) {
      return {
        ":srv BATCH +b1 chathistory #aeolus",
        "@batch=b1;time=2026-11-27T10:00:00.000Z :Other!u@h PRIVMSG #aeolus :hello there",
        "@batch=b1;time=2026-11-27T10:01:00.000Z :Mod!u@h PRIVMSG #aeolus :\x01"
        "ACTION waves\x01",
        ":srv BATCH -b1"
      };
    }
    if (received.rfind("PRIVMSG #aeolus :", 0) == 0) {
      return {"@time=2026-11-27T10:02:00.000Z :Other!u@h PRIVMSG #aeolus :welcome back", "PING :keepalive"};
    }
    if (received == "PRIVMSG Other :psst") {
      return {
        ":Other!u@h PRIVMSG Tester :hi back", ":NickServ!s@services.faforever.com NOTICE Tester :you are identified"
      };
    }
    return {};
  }, {}, true);
  FafChatSettings settings;
  settings.webSocketUrl = server.Url();
  FafChat chat(settings);
  chat.Connect([] {
    return std::expected<std::string, std::string>("chat-token");
  }, "Tester");

  const auto waitFor = [&](const std::function<bool()>& done) {
    for (int i = 0; i < 300 && !done(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
  };
  std::size_t total = 0;
  ASSERT_TRUE(
    waitFor([&] {
    (void)chat.Lines("#aeolus", 0, total);
    return chat.GetState() == FafChat::State::Joined && total >= 2;
  })
  ) << chat.Message();
  auto lines = chat.Lines("#aeolus", 0, total);
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[0].from, "Other");
  EXPECT_EQ(lines[0].text, "hello there");
  EXPECT_EQ(lines[0].time, "2026-11-27T10:00:00.000Z");
  EXPECT_TRUE(lines[0].history);
  EXPECT_EQ(lines[1].from, "Mod");
  EXPECT_EQ(lines[1].text, "waves");
  EXPECT_TRUE(lines[1].action);
  EXPECT_EQ(chat.Channels(), std::vector<std::string>{"#aeolus"});
  EXPECT_EQ(chat.Topic("#aeolus"), "Welcome to FAF");
  const auto users = chat.Users("#aeolus");
  EXPECT_NE(std::find(users.begin(), users.end(), "@Mod"), users.end());
  EXPECT_NE(std::find(users.begin(), users.end(), "Other"), users.end());

  ASSERT_TRUE(chat.Say("#aeolus", "hi all"));
  ASSERT_TRUE(waitFor([&] {
    (void)chat.Lines("#aeolus", 0, total);
    return total >= 4;
  }));
  lines = chat.Lines("#aeolus", 2, total);
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[0].text, "hi all");
  EXPECT_TRUE(lines[0].self);
  EXPECT_EQ(lines[1].text, "welcome back");
  EXPECT_FALSE(lines[1].history);
  EXPECT_TRUE(waitFor([&] {
    const auto received = server.Received();
    return std::find(received.begin(), received.end(), "PONG :keepalive") != received.end();
  }));

  // A private message: a conversation named after the other player, both sides in it; the services' notice opens none.
  ASSERT_TRUE(chat.Say("Other", "psst"));
  ASSERT_TRUE(waitFor([&] {
    (void)chat.Lines("Other", 0, total);
    return total >= 2;
  }));
  lines = chat.Lines("Other", 0, total);
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[0].text, "psst");
  EXPECT_TRUE(lines[0].self);
  EXPECT_EQ(lines[1].from, "Other");
  EXPECT_EQ(lines[1].text, "hi back");
  EXPECT_EQ(chat.Channels(), (std::vector<std::string>{"#aeolus", "Other"}));
  // Closing it sends nothing: there is nothing to leave on the server.
  ASSERT_TRUE(chat.Part("Other"));
  EXPECT_EQ(chat.Channels(), std::vector<std::string>{"#aeolus"});
  const auto afterPart = server.Received();
  EXPECT_EQ(std::find(afterPart.begin(), afterPart.end(), "PART Other"), afterPart.end());

  // SASL PLAIN as FAF's clients send it: nick, nick, "token:" and the chat's token.
  const auto received = server.Received();
  EXPECT_NE(
    std::find(received.begin(), received.end(), "AUTHENTICATE VGVzdGVyAFRlc3RlcgB0b2tlbjpjaGF0LXRva2Vu"), received.end()
  );
  EXPECT_NE(server.requestHead.find("Sec-WebSocket-Protocol: binary.ircv3.net"), std::string::npos);
  chat.Disconnect();
}

TEST(
  OnlineZip,
  WritesWhatTheReaderReadsBack
)
{
  using namespace scfa::online;
  // A map's folder as the launcher uploads it: the folder, a compressible text, a tiny file, an empty one, UTF-8.
  std::string script;
  for (int i = 0; i < 200; ++i) {
    script += "-- line " + std::to_string(i) + " of a map's script\n";
  }
  // The UTF-8 name and text are Russian ("map", "hello").
  const std::vector<ZipEntry> written = {
    {"my_map/", ""},
    {"my_map/my_map_scenario.lua", "version = 3\nScenarioInfo = {}\n"},
    {"my_map/my_map_script.lua", script},
    {"my_map/x", "x"},
    {"my_map/empty.txt", ""},
    {"my_map/\xd0\xba\xd0\xb0\xd1\x80\xd1\x82\xd0\xb0"
     ".txt",
     "\xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82"},
  };
  const auto zip = WriteZip(written);
  ASSERT_TRUE(zip) << zip.error();
  EXPECT_LT(zip->size(), script.size()); // the script compressed
  const auto read = ReadZip(*zip);
  ASSERT_TRUE(read) << read.error();
  ASSERT_EQ(read->size(), written.size());
  for (std::size_t i = 0; i < written.size(); ++i) {
    EXPECT_EQ((*read)[i].name, written[i].name);
    EXPECT_EQ((*read)[i].data, written[i].data);
  }
}

/**
 * An archive's own numbers decide where the reader looks and how much it copies: wrong ones are refused.
 */
TEST(
  OnlineZip,
  RefusesOffsetsAndSizesThatDontFit
)
{
  using namespace scfa::online;
  const std::string stored = "abc"; // too short to pack: stored
  const auto zip = WriteZip({{"a.txt", stored}});
  ASSERT_TRUE(zip) << zip.error();
  ASSERT_TRUE(ReadZip(*zip));
  const auto get32 = [&](const std::size_t at) {
    std::uint32_t value = 0;
    std::memcpy(&value, zip->data() + at, sizeof(value));
    return value;
  };
  const std::size_t end = zip->size() - 22;
  const std::size_t directory = get32(end + 16);
  const auto changed = [&](const std::size_t at, const std::uint32_t value) {
    std::string copy = *zip;
    std::memcpy(copy.data() + at, &value, sizeof(value));
    return copy;
  };
  // The local header's offset, and the directory's, near 2^32: a sum of 32 bits wraps to the archive's start.
  for (const std::uint32_t offset : {0xFFFFFFFFu, 0xFFFFFFF0u, 0xFFFFFFE2u, 0xFFFFFFD2u, 0x7FFFFFFFu}) {
    EXPECT_FALSE(ReadZip(changed(directory + 42, offset))) << offset;
    EXPECT_FALSE(ReadZip(changed(end + 16, offset))) << offset;
  }
  // A stored entry whose size, which the limit counts, isn't the bytes it takes.
  EXPECT_FALSE(ReadZip(changed(directory + 24, 0u)));
  EXPECT_FALSE(ReadZip(changed(directory + 20, 0xFFFFFFFFu)));
  // More than the limit in one entry.
  EXPECT_FALSE(ReadZip(changed(directory + 24, 0xFFFFFFFFu)));
}

/**
 * 65535 entries that all name the same bytes would unpack those that often: hours, for an archive of some MB.
 */
TEST(
  OnlineZip,
  RefusesEntriesThatShareTheirBytes
)
{
  using namespace scfa::online;
  std::string noise; // doesn't pack, so it is stored
  for (std::uint32_t i = 0, value = 1; i < 4000; ++i) {
    value = value * 1664525u + 1013904223u;
    noise.push_back(static_cast<char>(value >> 24));
  }
  const auto zip = WriteZip({{"a.txt", noise}});
  ASSERT_TRUE(zip) << zip.error();
  const std::size_t end = zip->size() - 22;
  std::uint32_t directory = 0;
  std::memcpy(&directory, zip->data() + end + 16, sizeof(directory));
  const auto named = [&](const std::uint16_t times) {
    std::string copy = zip->substr(0, directory);
    for (int i = 0; i < times; ++i) {
      copy += zip->substr(directory, end - directory);
    }
    copy += zip->substr(end);
    std::memcpy(copy.data() + copy.size() - 22 + 10, &times, sizeof(times));
    return copy;
  };
  EXPECT_TRUE(ReadZip(named(1)));
  EXPECT_FALSE(ReadZip(named(2)));
  EXPECT_FALSE(ReadZip(named(1000)));
  // Nor does one go on that nobody waits for.
  const std::atomic<bool> stop{true};
  EXPECT_FALSE(ReadZip(*zip, 100000, &stop));
}

TEST(
  OnlineWebSocket,
  CloseEndsAConnectThatGetsNoAnswer
)
{
  // The lobby's Disconnect during its WebSocket's connect: the socket wasn't known to Close until it had opened.
  platform::http::WebSocket socket;
  const auto started = std::chrono::steady_clock::now();
  std::expected<void, std::string> opened;
  CloseWhileItOpens(socket, [&] {
    opened = socket.Open("ws://192.0.2.1:81/lobby", "", "scfa-re-client/test");
  });
  EXPECT_LT(std::chrono::steady_clock::now() - started, kClosedInTime);
  EXPECT_FALSE(opened);
  EXPECT_FALSE(socket.IsOpen());
}

TEST(
  OnlineWebSocket,
  CloseEndsAnUpgradeThatGetsNoAnswer
)
{
  // On Windows Open waited 30 s for the answer, whatever Close did, and the game's thread waited for Open's when the
  // player left the chat, the lobby or the game.
  net::SocketHandle listener = SilentServer();
  ASSERT_NE(listener, net::kInvalidSocket);
  platform::http::WebSocket socket;
  const auto started = std::chrono::steady_clock::now();
  std::expected<void, std::string> opened;
  CloseWhileItOpens(socket, [&] {
    opened =
      socket.Open("ws://127.0.0.1:" + std::to_string(net::LocalPort(listener)) + "/lobby", "", "scfa-re-client/test");
  });
  net::CloseSocket(listener);
  EXPECT_LT(std::chrono::steady_clock::now() - started, kClosedInTime);
  EXPECT_FALSE(opened);
  EXPECT_FALSE(socket.IsOpen());
}

#if SCFA_PLATFORM_POSIX // our own HTTP/1.1 and WebSocket code; on Windows WinHTTP reads these

TEST(
  OnlineHttp,
  RefusesABrokenChunkSize
)
{
  // An empty size line used to read as the last chunk, a sign as a size near 2^64: both handed back a body as whole.
  for (const char* size : {"\r\n", "zz\r\n", "-5\r\n", "fffffffffffffffffff\r\n", "5 junk\r\n"}) {
    PlainHttpServer server(
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n",
      {std::string("3\r\nabc\r\n") + size + "hello\r\n0\r\n\r\n"},
      std::chrono::milliseconds(0),
      std::chrono::milliseconds(0)
    );
    platform::http::Call call;
    call.url = server.Url();
    long status = 0;
    std::string body;
    const auto sent = platform::http::Request(call, status, body);
    EXPECT_FALSE(sent) << "size line '" << size << "' gave body '" << body << "'";
  }
}

TEST(
  OnlineHttp,
  ReachesAnIpv6AddressWithAPort
)
{
  const int listener = ::socket(AF_INET6, SOCK_STREAM, 0);
  sockaddr_in6 address{};
  address.sin6_family = AF_INET6;
  address.sin6_addr = in6addr_loopback;
  if (
    listener < 0 || ::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
    ::listen(listener, 1) != 0
  ) {
    if (listener >= 0) {
      ::close(listener);
    }
    GTEST_SKIP() << "no IPv6 loopback here";
  }
  socklen_t length = sizeof(address);
  (void)::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
  const int port = ntohs(address.sin6_port);
  std::string requestHead;
  std::thread serve([listener, &requestHead] {
    const int client = ::accept(listener, nullptr, nullptr);
    if (client < 0) {
      return;
    }
    char c = 0;
    while (requestHead.find("\r\n\r\n") == std::string::npos && ::recv(client, &c, 1, 0) == 1) {
      requestHead += c;
    }
    const std::string answer = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
    (void)::send(client, answer.data(), answer.size(), 0);
    ::close(client);
  });
  platform::http::Call call;
  call.url = "http://[::1]:" + std::to_string(port) + "/x";
  long status = 0;
  std::string body;
  const auto sent = platform::http::Request(call, status, body);
  ::shutdown(listener, SHUT_RDWR);
  serve.join();
  ::close(listener);
  ASSERT_TRUE(sent) << sent.error();
  EXPECT_EQ(body, "ok");
  EXPECT_TRUE(requestHead.contains("Host: [::1]:" + std::to_string(port) + "\r\n")) << requestHead;
}

TEST(
  OnlineHttpStream,
  CloseEndsAConnectThatGetsNoAnswer
)
{
  // An address in a range that drops packets: connect() waited for the system's timeout (about 2 minutes on Linux),
  // and Close from another thread couldn't end it. An unreachable network that refuses at once passes too.
  platform::http::Stream stream;
  platform::http::Call call;
  call.url = "http://192.0.2.1:81/api/v1/events";
  const auto started = std::chrono::steady_clock::now();
  CloseWhileItOpens(stream, [&stream, &call] {
    (void)stream.Open(call);
  });
  EXPECT_LT(std::chrono::steady_clock::now() - started, kClosedInTime);
}

TEST(
  OnlineWebSocket,
  RefusesAFrameLongerThanAMessageMayBe
)
{
  // A final text frame with a 64-bit length of 2^64 - 10: the sum of header and length wrapped to 0, and Receive
  // handed back the same empty message forever without reading again.
  const std::string wrapping("\x81\x7F\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xF6", 10);
  // 1 GB, under 2^63: the buffer grew toward it until memory ran out.
  const std::string huge("\x81\x7F\x00\x00\x00\x00\x40\x00\x00\x00", 10);
  for (const std::string& frame : {wrapping, huge}) {
    EchoServer server(false, {}, frame);
    platform::http::WebSocket socket;
    const auto opened = socket.Open(server.Url(), "", "scfa-re-client/test");
    ASSERT_TRUE(opened) << opened.error();
    std::string message;
    const auto received = socket.Receive(message);
    EXPECT_FALSE(received);
    socket.Close();
  }
}

#endif
