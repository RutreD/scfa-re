// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1355): see Session.h.

#include "steampipe/Session.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <random>

#include "online/Json.h"

namespace scfa::steam
{
  namespace
  {
    /**
     * The kinds of messages used (EMsg).
     */
    enum Kind : std::uint32_t
    {
      kServiceAnswer = 147,
      kServiceCall = 151,
      kLogOff = 706,
      kLogOnAnswer = 751,
      kLoggedOff = 757,
      kDepotKey = 5438,
      kDepotKeyAnswer = 5439,
      kLogOn = 5514,
      kAppInfo = 8903,
      kAppInfoAnswer = 8904,
      kHello = 9805,
    };

    /**
     * The version of the protocol spoken here, which Steam asks for at the start.
     */
    constexpr std::uint64_t kProtocol = 65580;
    constexpr std::uint64_t kClientPackage = 1771;
    constexpr std::uint64_t kWindows10 = 16;
    /**
     * Steam ids of nobody in particular: a person whose number Steam fills in, and an anonymous user.
     */
    constexpr std::uint64_t kSomePerson = 1ULL << 56 | 1ULL << 52 | 1ULL << 32;
    constexpr std::uint64_t kAnonymous = 1ULL << 56 | 10ULL << 52;
    constexpr auto kPatience = std::chrono::seconds(25);

    template <typename Number>
    Number NumberOf(
      const std::string& text
    )
    {
      Number value = 0;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
      return error == std::errc() && end == text.data() + text.size() ? value : 0;
    }

    /**
     * The float with these bits; one that is no number is the largest, as it can't be sorted.
     */
    float FloatOf(
      const std::uint64_t bits
    )
    {
      auto narrow = static_cast<std::uint32_t>(bits);
      if ((narrow & 0x7F800000U) == 0x7F800000U) {
        narrow = 0x7F7FFFFFU;
      }
      float value = 0.0F;
      std::memcpy(&value, &narrow, sizeof(value));
      return value;
    }

    /**
     * The links of Steam's servers that take a WebSocket, the least busy first.
     */
    std::expected<std::vector<std::string>, Failure> ListServers()
    {
      platform::http::Call call;
      call.url = "https://api.steampowered.com/ISteamDirectory/GetCMListForConnect/v1/"
                 "?cellid=0&cmtype=websockets&format=json";
      long status = 0;
      std::string body;
      if (const auto got = platform::http::Request(call, status, body); !got) {
        return std::unexpected(Failure{Problem::kNetwork, "asking for Steam's servers: " + got.error()});
      }
      std::vector<std::string> links;
      if (const auto json = scfa::online::ParseJson(body); status == 200 && json) {
        const auto* const response = json->Get("response");
        const auto* const list = response != nullptr ? response->Get("serverlist") : nullptr;
        if (list != nullptr) {
          for (const auto& server : list->items) {
            if (server.String("realm") == "steamglobal" && !server.String("endpoint").empty()) {
              links.push_back("wss://" + server.String("endpoint") + "/cmsocket/");
            }
          }
        }
      }
      if (links.empty()) {
        return std::unexpected(Failure{Problem::kNetwork, "Steam listed no servers"});
      }
      return links;
    }

    /**
     * What a Steam client says of its computer, three hashes. These come from the account's name alone, so Steam learns
     * nothing of this computer and sees the same one at the next download.
     */
    std::string MachineId(
      const std::string& account
    )
    {
      using namespace std::string_literals;
      std::string out = "\0MessageObject\0"s;
      for (const char* const name : {"BB3", "FF2", "3B3"}) {
        out += "\1"s + name + "\0"s + Hex(Sha1Of("scfa-re "s + name + " " + account)) + "\0"s;
      }
      return out + "\b\b";
    }
  } // namespace

  std::vector<Depot> DepotsOf(
    const KeyValues& appInfo
  )
  {
    std::vector<Depot> depots;
    const KeyValues* const list = appInfo.Find("depots");
    if (list == nullptr) {
      return depots;
    }
    for (const KeyValues& entry : list->blocks) {
      Depot depot;
      depot.id = NumberOf<std::uint32_t>(entry.key);
      const KeyValues* const manifests = entry.Find("manifests");
      const KeyValues* const current = manifests != nullptr ? manifests->Find("public") : nullptr;
      // Another app's depots are the runtimes that Steam installs beside a game.
      if (depot.id == 0 || current == nullptr || !entry.Value("depotfromapp").empty()) {
        continue;
      }
      depot.manifest = NumberOf<std::uint64_t>(current->Value("gid"));
      depot.size = NumberOf<std::uint64_t>(current->Value("size"));
      if (const KeyValues* const config = entry.Find("config"); config != nullptr) {
        depot.language = config->Value("language");
        const std::string systems = config->Value("oslist");
        if (!systems.empty() && !systems.contains("windows")) {
          continue;
        }
      }
      if (depot.manifest != 0) {
        depots.push_back(std::move(depot));
      }
    }
    std::ranges::sort(depots, {}, &Depot::id);
    return depots;
  }

  Session::~Session()
  {
    Close();
    if (mReader.joinable()) {
      mReader.join();
    }
  }

  std::expected<void, Failure> Session::Connect(
    std::vector<std::string> servers
  )
  {
    if (servers.empty()) {
      auto listed = ListServers();
      if (!listed) {
        return std::unexpected(listed.error());
      }
      servers = std::move(*listed);
    }
    if (mReader.joinable()) {
      return std::unexpected(Failure{Problem::kRefused, "connected to Steam before"});
    }
    constexpr std::size_t kTries = 6;
    std::string why;
    for (std::size_t i = 0; i < std::min(kTries, servers.size()) && !mClosed; ++i) {
      const auto opened = mSocket.Open(servers[i]);
      if (!opened) {
        why = opened.error();
        continue;
      }
      if (mClosed) {
        mSocket.Close(); // Close came while no socket was there to close
        break;
      }
      mReader = std::thread(&Session::Read, this);
      return Send(kHello, ProtoWriter().Number(1, kProtocol).Text());
    }
    return std::unexpected(
      mClosed ? Failure{Problem::kStopped, "stopped"} : Failure{Problem::kNetwork, "connecting to Steam: " + why}
    );
  }

  std::expected<void, Failure> Session::LogOn(
    const Account* const account
  )
  {
    ProtoWriter message;
    message.Number(1, kProtocol).Number(5, kClientPackage).Bytes(6, "english").Number(7, kWindows10);
    if (account != nullptr) {
      // A number of its own, or Steam would end the sign-in of a Steam client behind the same address.
      const std::uint32_t login = std::random_device{}() | 1U;
      message.Bytes(11, ProtoWriter().Fixed32(1, login).Text())
        .Bytes(30, MachineId(account->name))
        .Bytes(50, account->name)
        .Bytes(96, "scfa-re setup")
        .Number(102, 1)
        .Bytes(108, account->token);
    }
    {
      std::lock_guard<std::mutex> lock(mLock);
      mSteamId = account != nullptr ? kSomePerson : kAnonymous;
      mSession = 0;
    }
    if (const auto sent = Send(kLogOn, message.Text()); !sent) {
      return sent;
    }
    const std::string doing = "signing in to Steam";
    const auto answer = Wait({kLogOnAnswer, 0}, doing);
    if (!answer) {
      return std::unexpected(answer.error());
    }
    int result = 2;
    ProtoReader reader(answer->body);
    ProtoField field;
    while (reader.Next(field)) {
      if (field.field == 1) {
        result = static_cast<int>(field.number);
      } else if (field.field == 7) {
        mCell = static_cast<std::uint32_t>(field.number);
      }
    }
    if (result != 1) {
      return std::unexpected(FailureOf(result, doing));
    }
    return {};
  }

  std::expected<std::vector<Depot>, Failure> Session::Depots(
    const std::uint32_t app
  )
  {
    const std::string doing = "asking Steam about the game";
    const std::uint64_t job = ++mJobs;
    const std::string message = ProtoWriter().Bytes(2, ProtoWriter().Number(1, app).Text()).Number(3, 0).Text();
    if (const auto sent = Send(kAppInfo, message, job); !sent) {
      return std::unexpected(sent.error());
    }
    // The answer can come in several messages; all but the last say that more follows.
    for (bool more = true; more;) {
      const auto answer = Wait({kAppInfoAnswer, job}, doing);
      if (!answer) {
        return std::unexpected(answer.error());
      }
      more = false;
      ProtoReader reader(answer->body);
      ProtoField field;
      while (reader.Next(field)) {
        if (field.field == 6) {
          more = field.number != 0;
        }
        if (field.field != 1) {
          continue;
        }
        std::uint64_t id = 0;
        std::string_view text;
        ProtoReader one(field.bytes);
        ProtoField part;
        while (one.Next(part)) {
          if (part.field == 1) {
            id = part.number;
          } else if (part.field == 5) {
            text = part.bytes;
          }
        }
        if (id != app || text.empty()) {
          continue;
        }
        const auto info = ParseKeyValues(text);
        const KeyValues* const root = info ? info->Find("appinfo") : nullptr;
        if (root == nullptr) {
          return std::unexpected(Failure{Problem::kMalformed, doing + ": the answer can't be read"});
        }
        return DepotsOf(*root);
      }
    }
    return std::unexpected(Failure{Problem::kMalformed, doing + ": Steam sent nothing"});
  }

  std::expected<DepotKey, Failure> Session::KeyOf(
    const std::uint32_t app,
    const std::uint32_t depot
  )
  {
    const std::string doing = "asking for the key of depot " + std::to_string(depot);
    const auto answer = Call(kDepotKey, kDepotKeyAnswer, ProtoWriter().Number(1, depot).Number(2, app).Text(), doing);
    if (!answer) {
      return std::unexpected(answer.error());
    }
    int result = 2;
    DepotKey key{};
    bool given = false;
    ProtoReader reader(answer->body);
    ProtoField field;
    while (reader.Next(field)) {
      if (field.field == 1) {
        result = static_cast<int>(field.number);
      } else if (field.field == 3 && field.bytes.size() == key.size()) {
        std::ranges::copy(field.bytes, key.begin());
        given = true;
      }
    }
    // What Steam answers to an account without the game: blocked, or access denied.
    if (result == 40 || result == 15) {
      return std::unexpected(Failure{Problem::kNotOwned, "this Steam account doesn't own Forged Alliance"});
    }
    if (result != 1) {
      return std::unexpected(FailureOf(result, doing));
    }
    if (!given) {
      return std::unexpected(Failure{Problem::kMalformed, doing + ": Steam sent none"});
    }
    return key;
  }

  std::expected<std::uint64_t, Failure> Session::ManifestCode(
    const std::uint32_t app,
    const std::uint32_t depot,
    const std::uint64_t manifest
  )
  {
    const std::string doing = "asking for the file list of depot " + std::to_string(depot);
    const auto answer = Call(
      kServiceCall,
      kServiceAnswer,
      ProtoWriter().Number(1, app).Number(2, depot).Number(3, manifest).Bytes(4, "public").Text(),
      doing,
      "ContentServerDirectory.GetManifestRequestCode#1"
    );
    if (!answer) {
      return std::unexpected(answer.error());
    }
    if (answer->result != 1) {
      return std::unexpected(FailureOf(answer->result, doing));
    }
    ProtoReader reader(answer->body);
    ProtoField field;
    while (reader.Next(field)) {
      if (field.field == 1 && field.number != 0) {
        return field.number;
      }
    }
    return std::unexpected(Failure{Problem::kRefused, doing + ": Steam gave no permission"});
  }

  std::expected<std::vector<std::string>, Failure> Session::ContentServers(
    const std::uint32_t app
  )
  {
    const std::string doing = "asking for Steam's content servers";
    constexpr int kMost = 20;
    const auto answer = Call(
      kServiceCall,
      kServiceAnswer,
      ProtoWriter().Number(1, mCell).Number(2, kMost).Text(),
      doing,
      "ContentServerDirectory.GetServersForSteamPipe#1"
    );
    if (!answer) {
      return std::unexpected(answer.error());
    }
    if (answer->result != 1) {
      return std::unexpected(FailureOf(answer->result, doing));
    }
    std::vector<std::pair<float, std::string>> servers;
    ProtoReader reader(answer->body);
    ProtoField field;
    while (reader.Next(field)) {
      if (field.field != 1) {
        continue;
      }
      std::string type;
      std::string host;
      std::string https;
      float load = 0.0F;
      bool usable = true;
      bool limited = false;
      bool allowed = false;
      ProtoReader one(field.bytes);
      ProtoField part;
      while (one.Next(part)) {
        switch (part.field) {
        case 1:
          type = part.bytes;
          break;
        case 5:
          load = FloatOf(part.number);
          break;
        case 7:  // only for Steam in China
        case 10: // reached through a proxy with rules of its own
          usable = usable && part.number == 0;
          break;
        case 8:
          host = part.bytes;
          break;
        case 12:
          https = part.bytes;
          break;
        case 13:
          limited = true;
          allowed = allowed || part.number == app;
          break;
        default:
          break;
        }
      }
      const bool plainName = !host.empty() && std::ranges::all_of(host, [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
      });
      // Only over TLS: nobody on the way then sees or changes what comes.
      if (
        usable && plainName && (!limited || allowed) && (type == "SteamCache" || type == "CDN") &&
        (https == "mandatory" || https == "optional")
      ) {
        servers.emplace_back(load, "https://" + host);
      }
    }
    std::ranges::stable_sort(servers, {}, &std::pair<float, std::string>::first);
    std::vector<std::string> links;
    for (auto& [load, link] : servers) {
      if (std::ranges::find(links, link) == links.end()) {
        links.push_back(std::move(link));
      }
    }
    if (links.empty()) {
      return std::unexpected(Failure{Problem::kNetwork, "Steam listed no content servers"});
    }
    return links;
  }

  void Session::Close()
  {
    mClosed = true;
    if (mSocket.IsOpen()) {
      (void)Send(kLogOff, {});
    }
    mSocket.Close();
  }

  std::expected<void, Failure> Session::Send(
    const std::uint32_t kind,
    std::string body,
    const std::uint64_t job,
    const std::string& method
  )
  {
    Packet packet;
    packet.kind = kind;
    packet.job = job;
    packet.method = method;
    packet.body = std::move(body);
    {
      std::lock_guard<std::mutex> lock(mLock);
      packet.steamId = mSteamId;
      packet.session = mSession;
    }
    if (const auto sent = mSocket.SendBinary(EncodePacket(packet)); !sent) {
      return std::unexpected(Failure{Problem::kNetwork, "the connection to Steam: " + sent.error()});
    }
    return {};
  }

  std::expected<Packet, Failure> Session::Wait(
    const Wanted& wanted,
    const std::string& doing
  )
  {
    std::unique_lock<std::mutex> lock(mLock);
    const auto until = std::chrono::steady_clock::now() + kPatience;
    for (;;) {
      const auto found = std::ranges::find_if(mPackets, [&wanted](const Packet& packet) {
        return packet.kind == wanted.kind && (wanted.job == 0 || packet.answers == wanted.job);
      });
      if (found != mPackets.end()) {
        Packet packet = std::move(*found);
        mPackets.erase(found);
        return packet;
      }
      if (!mLost.empty()) {
        return std::unexpected(Failure{Problem::kNetwork, doing + ": " + mLost});
      }
      if (mCame.wait_until(lock, until) == std::cv_status::timeout) {
        return std::unexpected(Failure{Problem::kNetwork, doing + ": Steam doesn't answer"});
      }
    }
  }

  std::expected<Packet, Failure> Session::Call(
    const std::uint32_t kind,
    const std::uint32_t answerKind,
    std::string body,
    const std::string& doing,
    const std::string& method
  )
  {
    const std::uint64_t job = ++mJobs;
    if (const auto sent = Send(kind, std::move(body), job, method); !sent) {
      return std::unexpected(sent.error());
    }
    return Wait({answerKind, job}, doing);
  }

  void Session::Read()
  {
    std::string why = "Steam closed the connection";
    std::string message;
    for (;;) {
      const auto received = mSocket.Receive(message);
      if (!received) {
        why = received.error();
        break;
      }
      if (*received == platform::http::WebSocket::Received::Closed) {
        break;
      }
      std::vector<Packet> packets;
      if (!DecodePackets(message, packets)) {
        why = "Steam sent something that can't be read";
        break;
      }
      std::lock_guard<std::mutex> lock(mLock);
      for (Packet& packet : packets) {
        if (packet.kind == kLogOnAnswer) {
          mSteamId = packet.steamId;
          mSession = packet.session;
        }
        // Steam also sends friends, licences and news; only answers are kept.
        switch (packet.kind) {
        case kServiceAnswer:
        case kLogOnAnswer:
        case kDepotKeyAnswer:
        case kAppInfoAnswer:
          mPackets.push_back(std::move(packet));
          break;
        case kLoggedOff:
          mLost = "Steam ended the sign-in";
          break;
        default:
          break;
        }
      }
      mCame.notify_all();
    }
    std::lock_guard<std::mutex> lock(mLock);
    mLost = why;
    mCame.notify_all();
  }
} // namespace scfa::steam
