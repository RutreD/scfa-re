// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #561): the launcher's Discord status
// (src/online/DiscordPresence.h).

#include "online/DiscordPresence.h"

#include "online/Json.h"
#include "platform/LocalSocket.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <utility>

namespace scfa::online
{
  namespace
  {
    enum Opcode : std::uint32_t
    {
      kHandshake = 0,
      kFrame = 1,
      kClose = 2,
      kPing = 3,
      kPong = 4,
    };

    /**
     * The reference library's frame buffer; a longer frame is a broken stream.
     */
    constexpr std::uint32_t kMaxFrameBody = 64 * 1024;
    /**
     * Discord takes 5 activity updates in 20 s; one at most every 4 s stays under that while players come and go.
     */
    constexpr auto kActivityGap = std::chrono::seconds(4);
    /**
     * Join clicks kept until the game takes them (TakeJoinSecrets); more are dropped.
     */
    constexpr std::size_t kMaxPendingJoins = 8;
    constexpr auto kReadyWait = std::chrono::seconds(10);
    constexpr auto kFirstRetry = std::chrono::milliseconds(500);
    constexpr auto kLastRetry = std::chrono::milliseconds(60'000);

    bool AllDigits(
      const std::string& text
    )
    {
      return !text.empty() && text.size() <= 19 && std::all_of(text.begin(), text.end(), [](const char c) {
        return c >= '0' && c <= '9';
      });
    }

    /**
     * Discord takes 2 to 128 characters in each text field. Longer text is cut at 128 bytes, back to the start of a
     * UTF-8 character; shorter than 2 is left out (empty).
     */
    std::string FieldText(
      std::string text
    )
    {
      constexpr std::size_t kMax = 128;
      if (text.size() > kMax) {
        std::size_t end = kMax;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
          --end;
        }
        text.resize(end);
      }
      return text.size() >= 2 ? text : std::string();
    }

    void AddText(
      std::vector<std::pair<std::string, JsonNode>>& members,
      const char* const key,
      const std::string& text
    )
    {
      if (std::string kept = FieldText(text); !kept.empty()) {
        members.emplace_back(key, JsonString(std::move(kept)));
      }
    }

    void PutU32(
      std::string& out,
      const std::uint32_t value
    )
    {
      for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFF));
      }
    }

    std::uint32_t GetU32(
      const std::string& in,
      const std::size_t at
    )
    {
      std::uint32_t value = 0;
      for (int i = 3; i >= 0; --i) {
        value = (value << 8) | static_cast<unsigned char>(in[at + static_cast<std::size_t>(i)]);
      }
      return value;
    }
  } // namespace

  std::vector<std::string> DiscordAddresses()
  {
    std::vector<std::string> addresses;
#if SCFA_PLATFORM_WINDOWS
    for (int index = 0; index < 10; ++index) {
      addresses.push_back("\\\\?\\pipe\\discord-ipc-" + std::to_string(index));
    }
#else
    // The reference library's order: XDG_RUNTIME_DIR, TMPDIR, TMP, TEMP, then /tmp. Discord from Flatpak and Snap puts
    // its socket one folder further down, under the same base.
    std::string base = "/tmp";
    for (const char* const name : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
      if (const char* const value = std::getenv(name); value != nullptr && value[0] != '\0') {
        base = value;
        break;
      }
    }
    while (base.size() > 1 && base.back() == '/') {
      base.pop_back();
    }
    for (const char* const folder : {"", "/app/com.discordapp.Discord", "/snap.discord"}) {
      for (int index = 0; index < 10; ++index) {
        addresses.push_back(base + folder + "/discord-ipc-" + std::to_string(index));
      }
    }
#endif
    return addresses;
  }

  std::string DiscordFrame(
    const std::uint32_t opcode,
    const std::string& json
  )
  {
    std::string frame;
    frame.reserve(8 + json.size());
    PutU32(frame, opcode);
    PutU32(frame, static_cast<std::uint32_t>(json.size()));
    frame += json;
    return frame;
  }

  std::string DiscordActivityCommand(
    const std::optional<DiscordActivity>& activity,
    const unsigned long pid,
    const std::string& nonce
  )
  {
    std::vector<std::pair<std::string, JsonNode>> args;
    args.emplace_back("pid", JsonDigits(std::to_string(pid)));
    if (activity) {
      const DiscordActivity& a = *activity;
      std::vector<std::pair<std::string, JsonNode>> body;
      AddText(body, "state", a.state);
      AddText(body, "details", a.details);
      if (a.startTime > 0) {
        body.emplace_back("timestamps", JsonObject({{"start", JsonDigits(std::to_string(a.startTime))}}));
      }
      std::vector<std::pair<std::string, JsonNode>> assets;
      AddText(assets, "large_image", a.largeImage);
      AddText(assets, "large_text", a.largeText);
      AddText(assets, "small_image", a.smallImage);
      AddText(assets, "small_text", a.smallText);
      if (!assets.empty()) {
        body.emplace_back("assets", JsonObject(std::move(assets)));
      }
      // Discord wants a party with a join secret, and a size whose first number isn't above the second.
      if (!a.partyId.empty()) {
        std::vector<std::pair<std::string, JsonNode>> party;
        party.emplace_back("id", JsonString(a.partyId));
        if (a.partySize > 0 && a.partyMax > 0) {
          party.emplace_back(
            "size",
            JsonArray(
              {JsonDigits(std::to_string(std::min(a.partySize, a.partyMax))), JsonDigits(std::to_string(a.partyMax))}
            )
          );
        }
        body.emplace_back("party", JsonObject(std::move(party)));
        if (!a.joinSecret.empty()) {
          body.emplace_back("secrets", JsonObject({{"join", JsonString(a.joinSecret)}}));
        }
      }
      body.emplace_back("instance", JsonBool(false));
      args.emplace_back("activity", JsonObject(std::move(body)));
    }
    return ToJson(JsonObject({
      {"cmd", JsonString("SET_ACTIVITY")},
      {"args", JsonObject(std::move(args))},
      {"nonce", JsonString(nonce)},
    }));
  }

  std::string DiscordJoinSecret(
    const std::string& gameUid
  )
  {
    if (!AllDigits(gameUid)) {
      return {};
    }
    return ToJson(JsonObject({{"gameId", JsonDigits(gameUid)}}));
  }

  std::optional<std::string> DiscordJoinGame(
    const std::string& secret
  )
  {
    const auto parsed = ParseJson(secret);
    if (!parsed || parsed->kind != JsonNode::Kind::Object) {
      return std::nullopt;
    }
    const JsonNode* const id = parsed->Get("gameId");
    if (id == nullptr || id->kind != JsonNode::Kind::Number || !AllDigits(id->text)) {
      return std::nullopt;
    }
    return id->text;
  }

  DiscordPresence::DiscordPresence(
    std::string applicationId,
    std::vector<std::string> addresses
  )
    : applicationId_(std::move(applicationId))
    , addresses_(addresses.empty() ? DiscordAddresses() : std::move(addresses))
  {}

  DiscordPresence::~DiscordPresence()
  {
    Stop();
  }

  void DiscordPresence::SetLog(
    std::function<void(const char*)> log
  )
  {
    log_ = std::move(log);
  }

  void DiscordPresence::Start()
  {
    if (worker_.joinable()) {
      return;
    }
    stop_ = false;
    {
      std::lock_guard<std::mutex> guard(lock_);
      state_ = State::Looking;
    }
    worker_ = std::thread([this] {
      Run();
    });
  }

  void DiscordPresence::Stop()
  {
    stop_ = true;
    if (worker_.joinable()) {
      worker_.join();
    }
    std::lock_guard<std::mutex> guard(lock_);
    state_ = State::Off;
    userName_.clear();
  }

  void DiscordPresence::SetActivity(
    std::optional<DiscordActivity> activity
  )
  {
    std::lock_guard<std::mutex> guard(lock_);
    wanted_ = std::move(activity);
  }

  void DiscordPresence::SetAcceptJoins(
    const bool accept
  )
  {
    std::lock_guard<std::mutex> guard(lock_);
    acceptJoins_ = accept;
    if (!accept) {
      joins_.clear();
    }
  }

  std::vector<std::string> DiscordPresence::TakeJoinSecrets()
  {
    std::lock_guard<std::mutex> guard(lock_);
    return std::exchange(joins_, {});
  }

  DiscordPresence::State DiscordPresence::GetState() const
  {
    std::lock_guard<std::mutex> guard(lock_);
    return state_;
  }

  std::string DiscordPresence::UserName() const
  {
    std::lock_guard<std::mutex> guard(lock_);
    return userName_;
  }

  void DiscordPresence::Run()
  {
    const auto log = [this](const std::string& line) {
      if (log_) {
        log_(("discord: " + line).c_str());
      }
    };
    const auto sleepUnlessStopped = [this](const std::chrono::milliseconds wait) {
      const auto until = std::chrono::steady_clock::now() + wait;
      while (!stop_ && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    };
    const unsigned long pid = platform::process::CurrentProcessId();
    std::chrono::milliseconds retry = kFirstRetry;
    bool saidAbsent = false;
    int nonce = 0;
    const auto nextNonce = [&nonce] {
      return std::to_string(++nonce);
    };

    while (!stop_) {
      std::unique_ptr<platform::local::Stream> stream;
      std::string address;
      std::string firstError;
      for (const std::string& candidate : addresses_) {
        auto connected = platform::local::Connect(candidate);
        if (connected) {
          stream = std::move(*connected);
          address = candidate;
          break;
        }
        if (firstError.empty()) {
          firstError = candidate + ": " + connected.error();
        }
      }
      if (!stream) {
        if (!saidAbsent) {
          // Not found: Discord isn't running. Access denied: it runs under another account (or the other way round).
          log("no Discord app answered (" + firstError + "); looking again now and then");
          saidAbsent = true;
        }
        sleepUnlessStopped(retry);
        retry = std::min(retry * 2, kLastRetry);
        continue;
      }
      saidAbsent = false;

      const auto send = [&](const std::uint32_t opcode, const std::string& json) {
        const std::string frame = DiscordFrame(opcode, json);
        return stream->Write(frame.data(), frame.size()).has_value();
      };
      bool ready = false;
      bool alive =
        send(kHandshake, ToJson(JsonObject({{"v", JsonDigits("1")}, {"client_id", JsonString(applicationId_)}})));
      const auto readyBy = std::chrono::steady_clock::now() + kReadyWait;
      std::string buffer;
      std::optional<DiscordActivity> sent;
      bool sentOnce = false;
      std::chrono::steady_clock::time_point lastSend{};
      bool subscribed = false;

      while (alive && !stop_) {
        char chunk[4096];
        const auto got = stream->Read(chunk, sizeof(chunk), std::chrono::milliseconds(100));
        if (!got) {
          log("the connection to Discord ended: " + got.error());
          break;
        }
        buffer.append(chunk, *got);
        while (alive && buffer.size() >= 8) {
          const std::uint32_t opcode = GetU32(buffer, 0);
          const std::uint32_t length = GetU32(buffer, 4);
          if (length > kMaxFrameBody) {
            log("Discord sent a frame of " + std::to_string(length) + " bytes; reconnecting");
            alive = false;
            break;
          }
          if (buffer.size() < 8 + static_cast<std::size_t>(length)) {
            break;
          }
          const std::string body = buffer.substr(8, length);
          buffer.erase(0, 8 + static_cast<std::size_t>(length));
          if (opcode == kPing) {
            alive = send(kPong, body);
            continue;
          }
          if (opcode == kPong) {
            continue;
          }
          const auto message = ParseJson(body);
          if (opcode == kClose) {
            log(
              "Discord closed the connection: " + (message ? message->String("message") : body) + " (code " +
              (message ? message->String("code") : std::string("?")) + ")"
            );
            alive = false;
            break;
          }
          if (opcode != kFrame || !message) {
            log("Discord sent an unreadable frame; reconnecting");
            alive = false;
            break;
          }
          const std::string cmd = message->String("cmd");
          const std::string evt = message->String("evt");
          const JsonNode* const data = message->Get("data");
          if (cmd == "DISPATCH" && evt == "READY") {
            ready = true;
            retry = kFirstRetry;
            std::string user;
            if (data != nullptr) {
              if (const JsonNode* const who = data->Get("user")) {
                user = who->String("global_name");
                if (user.empty()) {
                  user = who->String("username");
                }
              }
            }
            {
              std::lock_guard<std::mutex> guard(lock_);
              state_ = State::Connected;
              userName_ = user;
            }
            log("connected to Discord at " + address + (user.empty() ? std::string() : " as " + user));
          } else if (evt == "ERROR") {
            log(
              "Discord refused " + cmd + ": " + (data != nullptr ? data->String("message") : std::string()) +
              " (code " + (data != nullptr ? data->String("code") : std::string()) + ")"
            );
          } else if (cmd == "SET_ACTIVITY") {
            // Discord's answer: the activity as it took it, or null once cleared.
            log(
              data != nullptr && data->kind == JsonNode::Kind::Object
                ? "Discord shows \"" + data->String("state") + "\" / \"" + data->String("details") + "\""
                : std::string("Discord shows nothing from this game")
            );
          } else if (cmd == "DISPATCH" && evt == "ACTIVITY_JOIN") {
            const std::string secret = data != nullptr ? data->String("secret") : std::string();
            std::lock_guard<std::mutex> guard(lock_);
            if (acceptJoins_ && !secret.empty() && joins_.size() < kMaxPendingJoins) { // a flood of clicks stays small
              joins_.push_back(secret);
            }
          } else if (cmd == "DISPATCH" && evt == "ACTIVITY_JOIN_REQUEST") {
            const JsonNode* const user = data != nullptr ? data->Get("user") : nullptr;
            const std::string userId = user != nullptr ? user->String("id") : std::string();
            bool accept = false;
            {
              std::lock_guard<std::mutex> guard(lock_);
              accept = acceptJoins_;
            }
            if (!userId.empty()) {
              alive = send(
                kFrame,
                ToJson(JsonObject({
                  {"cmd", JsonString(accept ? "SEND_ACTIVITY_JOIN_INVITE" : "CLOSE_ACTIVITY_JOIN_REQUEST")},
                  {"args", JsonObject({{"user_id", JsonString(userId)}})},
                  {"nonce", JsonString(nextNonce())},
                }))
              );
              log(
                std::string(accept ? "let in" : "turned down") + " a Discord friend's ask to join (" +
                (user != nullptr ? user->String("username") : std::string()) + ")"
              );
            }
          }
        }
        if (!alive) {
          break;
        }
        if (!ready) {
          if (std::chrono::steady_clock::now() >= readyBy) {
            log("Discord didn't say READY within 10 s; trying again later");
            break;
          }
          continue;
        }
        std::optional<DiscordActivity> wanted;
        bool accept = false;
        {
          std::lock_guard<std::mutex> guard(lock_);
          wanted = wanted_;
          accept = acceptJoins_;
        }
        if (accept != subscribed) {
          for (const char* const event : {"ACTIVITY_JOIN", "ACTIVITY_JOIN_REQUEST"}) {
            alive = alive &&
              send(kFrame,
                   ToJson(JsonObject({
                     {"cmd", JsonString(accept ? "SUBSCRIBE" : "UNSUBSCRIBE")},
                     {"evt", JsonString(event)},
                     {"nonce", JsonString(nextNonce())},
                   })));
          }
          subscribed = accept;
        }
        const auto now = std::chrono::steady_clock::now();
        // Nothing to clear on a fresh connection: Discord shows nothing for it yet.
        const bool changed = sentOnce ? wanted != sent : wanted.has_value();
        if (alive && changed && (!sentOnce || now - lastSend >= kActivityGap)) {
          alive = send(kFrame, DiscordActivityCommand(wanted, pid, nextNonce()));
          sent = wanted;
          sentOnce = true;
          lastSend = now;
        }
      }
      if (stop_ && alive && ready && sent.has_value()) {
        (void)send(kFrame, DiscordActivityCommand(std::nullopt, pid, nextNonce()));
      }
      stream.reset();
      {
        std::lock_guard<std::mutex> guard(lock_);
        state_ = stop_ ? State::Off : State::Looking;
        userName_.clear();
      }
      if (!stop_) {
        if (ready) {
          retry = kFirstRetry;
        }
        sleepUnlessStopped(retry);
        retry = std::min(retry * 2, kLastRetry);
      }
    }
  }
} // namespace scfa::online
