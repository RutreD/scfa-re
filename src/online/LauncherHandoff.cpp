// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation: the game's side of a launcher's handoff (LauncherHandoff.h,
// docs/network/LAUNCHER_HANDOFF.md).

#include "online/LauncherHandoff.h"

#include <algorithm>
#include <charconv>

#include "online/link/LinkSocket.h"

namespace scfa::online
{
  namespace
  {
    /**
     * No message of the protocol comes near this; a longer line means the other side isn't the launcher.
     */
    constexpr std::size_t kMaxLine = 64 * 1024;

    link::SocketHandle AsSocket(
      const std::uintptr_t s
    ) noexcept
    {
      return static_cast<link::SocketHandle>(s);
    }

    bool AllDigits(
      const std::string& text
    )
    {
      return !text.empty() && std::all_of(text.begin(), text.end(), [](const char c) {
        return c >= '0' && c <= '9';
      });
    }

    /**
     * Takes every full line out of `pending`.
     */
    std::vector<std::string> TakeLines(
      std::string& pending
    )
    {
      std::vector<std::string> lines;
      std::size_t start = 0;
      for (std::size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n', start)) {
        std::string line = pending.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        if (!line.empty()) {
          lines.push_back(std::move(line));
        }
        start = end + 1;
      }
      pending.erase(0, start);
      return lines;
    }
  } // namespace

  std::expected<std::uint16_t, std::string> ParseHandoffAddress(
    const std::string_view address
  )
  {
    constexpr std::string_view kLoopback = "127.0.0.1:";
    if (!address.starts_with(kLoopback)) {
      return std::unexpected("the launcher's address must be 127.0.0.1:<port>");
    }
    const std::string_view digits = address.substr(kLoopback.size());
    unsigned port = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), port);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size() || port == 0 || port > 65535) {
      return std::unexpected("the launcher's port is not a number from 1 to 65535");
    }
    return static_cast<std::uint16_t>(port);
  }

  std::expected<std::pair<std::string, HandoffIntent>, std::string> ParseHandoffWelcome(
    const JsonNode& message
  )
  {
    if (message.kind != JsonNode::Kind::Object) {
      return std::unexpected("the launcher's answer is not an object");
    }
    if (const std::string refused = message.String("refused"); !refused.empty()) {
      return std::unexpected("the launcher refused the game: " + refused);
    }
    std::string token = message.String("token");
    if (token.empty()) {
      return std::unexpected("the launcher sent no token");
    }
    const JsonNode* intent = message.Get("intent");
    if (intent == nullptr || intent->kind != JsonNode::Kind::Object) {
      return std::unexpected("the launcher sent no intent");
    }
    HandoffIntent out;
    out.files = intent->String("files");
    const std::string kind = intent->String("kind");
    if (kind == "join") {
      out.kind = HandoffIntent::Kind::Join;
      out.game = intent->String("game");
      out.password = intent->String("password");
      if (!AllDigits(out.game)) {
        return std::unexpected("the game to join has no id");
      }
    } else if (kind == "host") {
      out.kind = HandoffIntent::Kind::Host;
      out.title = intent->String("title");
      out.map = intent->String("map");
      out.mod = intent->String("mod");
      out.password = intent->String("password");
      out.visibility = intent->String("visibility");
      if (out.title.empty() || out.map.empty()) {
        return std::unexpected("the game to host has no title or map");
      }
      if (!out.visibility.empty() && out.visibility != "public" && out.visibility != "friends") {
        return std::unexpected("the game to host has an unknown visibility: " + out.visibility);
      }
      for (const auto& [key, field] :
           {std::pair{"rating_min", &out.ratingMin}, std::pair{"rating_max", &out.ratingMax}}) {
        if (const JsonNode* const value = intent->Get(key); value != nullptr && value->kind == JsonNode::Kind::Number) {
          *field = value->number;
        }
      }
      out.enforceRating = intent->Bool("enforce_rating");
    } else if (kind == "queue") {
      out.kind = HandoffIntent::Kind::Queue;
      if (
        const JsonNode* const queues = intent->Get("queues"); queues != nullptr && queues->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& queue : queues->items) {
          if (queue.kind != JsonNode::Kind::String || queue.text.empty()) {
            return std::unexpected(std::string("a matchmaker queue has no name"));
          }
          out.queues.push_back(queue.text);
        }
      } else if (std::string queue = intent->String("queue"); !queue.empty()) {
        out.queues.push_back(std::move(queue));
      }
      if (out.queues.empty()) {
        return std::unexpected("the matchmaker queue has no name");
      }
    } else {
      return std::unexpected("the launcher asked for an unknown kind of game: " + kind);
    }
    return std::pair{std::move(token), std::move(out)};
  }

  LauncherHandoff::~LauncherHandoff()
  {
    Stop();
  }

  bool LauncherHandoff::Send(
    const JsonNode& message
  )
  {
    const std::string line = ToJson(message) + "\n";
    const std::lock_guard sending(mSendLock);
    if (mSocket == static_cast<std::uintptr_t>(-1)) {
      return false;
    }
    return link::SendAll(AsSocket(mSocket), line.data(), line.size());
  }

  std::expected<HandoffIntent, std::string> LauncherHandoff::Start(
    const std::uint16_t port,
    const std::string& nonce,
    const std::string& version,
    const std::chrono::milliseconds timeout
  )
  {
    Stop();
    (void)link::SocketsInit();
    link::SocketHandle s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == link::kInvalidSocket) {
      return std::unexpected("no socket for the launcher");
    }
    link::NoSigPipe(s);
    const sockaddr_in to = link::MakeAddress("127.0.0.1", port);
    if (::connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != 0) {
      link::CloseSocket(s);
      return std::unexpected("the launcher is not listening on port " + std::to_string(port));
    }
    {
      const std::lock_guard sending(mSendLock);
      mSocket = static_cast<std::uintptr_t>(s);
    }
    mStop.store(false);
    mConnected.store(true);
    mPending.clear();

    if (!Send(JsonObject({{"hello", JsonNumber(1)}, {"nonce", JsonString(nonce)}, {"version", JsonString(version)}}))) {
      Stop();
      return std::unexpected("the launcher closed the connection");
    }

    // The first answer is the welcome: the token and the intent.
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::expected<std::pair<std::string, HandoffIntent>, std::string> welcome =
      std::unexpected("the launcher sent nothing in time");
    bool answered = false;
    while (!answered && std::chrono::steady_clock::now() < deadline) {
      const int ready = link::WaitReadable(s, 100);
      if (ready == 0) {
        continue;
      }
      char buffer[4096];
      const int got = ready < 0 ? -1 : static_cast<int>(::recv(s, buffer, sizeof(buffer), 0));
      if (got <= 0) {
        welcome = std::unexpected("the launcher closed the connection");
        break;
      }
      mPending.append(buffer, static_cast<std::size_t>(got));
      if (mPending.size() > kMaxLine) {
        welcome = std::unexpected("the launcher's answer is too long");
        break;
      }
      for (const std::string& line : TakeLines(mPending)) {
        if (answered) {
          break; // more than the welcome before the game asked: the rest waits for the reader
        }
        const auto message = ParseJson(line);
        welcome = message ? ParseHandoffWelcome(*message) : std::unexpected("the launcher's answer is not JSON");
        answered = true;
      }
    }
    if (!welcome) {
      Stop();
      return std::unexpected(welcome.error());
    }
    {
      const std::lock_guard locked(mLock);
      mToken = std::move(welcome->first);
      ++mTokenSerial;
    }
    mReader = std::thread([this] {
      ReadLoop();
    });
    return std::move(welcome->second);
  }

  void LauncherHandoff::ReadLoop()
  {
    const link::SocketHandle s = AsSocket(mSocket);
    while (!mStop.load()) {
      const int ready = link::WaitReadable(s, 200);
      if (ready == 0) {
        continue;
      }
      char buffer[4096];
      const int got = ready < 0 ? -1 : static_cast<int>(::recv(s, buffer, sizeof(buffer), 0));
      if (got <= 0) {
        break;
      }
      mPending.append(buffer, static_cast<std::size_t>(got));
      if (mPending.size() > kMaxLine) {
        break;
      }
      for (const std::string& line : TakeLines(mPending)) {
        const auto message = ParseJson(line);
        if (!message || message->kind != JsonNode::Kind::Object) {
          continue;
        }
        if (std::string token = message->String("token"); !token.empty()) {
          const std::lock_guard locked(mLock);
          mToken = std::move(token);
          ++mTokenSerial;
          mTokenChanged.notify_all();
        }
      }
    }
    mConnected.store(false);
    const std::lock_guard locked(mLock);
    mTokenChanged.notify_all();
  }

  std::string LauncherHandoff::Token() const
  {
    const std::lock_guard locked(mLock);
    return mToken;
  }

  std::expected<std::string, std::string> LauncherHandoff::FreshToken(
    const std::chrono::milliseconds timeout
  )
  {
    std::unique_lock locked(mLock);
    const std::uint64_t before = mTokenSerial;
    locked.unlock();
    if (!mConnected.load() || !Send(JsonObject({{"want", JsonString("token")}}))) {
      return std::unexpected("the launcher is gone");
    }
    locked.lock();
    mTokenChanged.wait_for(locked, timeout, [&] {
      return mTokenSerial != before || !mConnected.load();
    });
    if (mTokenSerial == before) {
      return std::unexpected(mConnected.load() ? "the launcher sent no new token in time" : "the launcher is gone");
    }
    return mToken;
  }

  void LauncherHandoff::Report(
    const std::string_view state,
    const std::string_view detail
  )
  {
    if (!mConnected.load()) {
      return;
    }
    std::vector<std::pair<std::string, JsonNode>> members{{"state", JsonString(std::string(state))}};
    if (!detail.empty()) {
      members.emplace_back("detail", JsonString(std::string(detail)));
    }
    (void)Send(JsonObject(std::move(members)));
  }

  void LauncherHandoff::Stop()
  {
    mStop.store(true);
    if (mReader.joinable()) {
      mReader.join();
    }
    {
      const std::lock_guard sending(mSendLock);
      auto s = AsSocket(mSocket);
      link::CloseSocket(s);
      mSocket = static_cast<std::uintptr_t>(-1);
    }
    mConnected.store(false);
    const std::lock_guard locked(mLock);
    mTokenChanged.notify_all();
  }
} // namespace scfa::online
