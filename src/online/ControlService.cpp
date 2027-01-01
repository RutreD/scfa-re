// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP3): the control-service client
// (src/online/ControlService.h).

#include "online/ControlService.h"

#include <algorithm>
#include <chrono>

namespace scfa::online
{
  ServerRoom ReadServerLobby(
    const JsonNode& node
  )
  {
    ServerRoom lobby;
    lobby.key = node.String("key");
    lobby.host = node.String("host");
    lobby.name = node.String("name");
    lobby.state = node.String("state");
    lobby.kind = node.String("kind");
    lobby.origin = node.String("origin");
    lobby.tournament = node.String("tournament");
    // The service sends the map as {id, name, km, players}; a plain name is taken too.
    if (const JsonNode* const map = node.Get("map"); map != nullptr && map->kind == JsonNode::Kind::Object) {
      lobby.map = map->String("id");
    } else {
      lobby.map = node.String("map");
    }
    lobby.stale = node.Bool("stale");
    lobby.minConnectionKBps = static_cast<int>(node.Number("min_connection_kbps"));
    if (const JsonNode* const seats = node.Get("seats"); seats != nullptr && seats->kind == JsonNode::Kind::Array) {
      for (const JsonNode& item : seats->items) {
        ServerSeat seat;
        seat.seat = static_cast<int>(item.Number("seat"));
        seat.kind = item.String("kind");
        seat.name = item.String("name");
        // An open seat's uid, if one comes, is the host's stand-in for whoever takes it, not a FAF id (#352).
        if (
          const JsonNode* const uid = item.Get("uid");
          uid != nullptr && uid->kind == JsonNode::Kind::Number && !item.Bool("open")
        ) {
          seat.uid = uid->text;
        }
        seat.ai = item.String("ai");
        lobby.seats.push_back(std::move(seat));
      }
    }
    if (const JsonNode* const you = node.Get("you"); you != nullptr && you->kind == JsonNode::Kind::Object) {
      lobby.join = you->String("join");
      lobby.watch = you->String("watch");
      lobby.seatLost = you->Bool("lost");
      lobby.seatGone = you->Bool("gone");
      if (
        const JsonNode* const left = you->Get("return_seconds"); left != nullptr && left->kind == JsonNode::Kind::Number
      ) {
        lobby.seatUntil = std::chrono::steady_clock::now() +
          std::chrono::milliseconds(static_cast<int>(std::clamp(you->Number("return_seconds"), 0.0, 86400.0) * 1000.0));
      }
    }
    lobby.gameSeconds = static_cast<int>(std::clamp(node.Number("tick"), 0.0, 1e9) / 10.0);
    if (const JsonNode* const status = node.Get("status"); status != nullptr) {
      if (
        const JsonNode* const seats = status->Get("seats"); seats != nullptr && seats->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& item : seats->items) {
          lobby.players.push_back({item.String("name"), item.Bool("lost"), item.Bool("gone")});
        }
      }
    }
    return lobby;
  }

  ServerHost ReadServerHost(
    const JsonNode& node
  )
  {
    ServerHost host;
    host.name = node.String("name");
    host.region = node.String("region");
    host.reachable = node.Bool("reachable");
    // A count from the network: clamped before the cast, which a huge or negative number would make undefined.
    host.lobbies = static_cast<int>(std::clamp(node.Number("lobbies"), 0.0, 1000000.0));
    host.playerHosting = node.Bool("player_hosting");
    return host;
  }

  ControlServiceClient::ControlServiceClient(
    std::string baseUrl,
    std::string userAgent
  )
    : mBaseUrl(std::move(baseUrl))
    , mUserAgent(std::move(userAgent))
  {}

  ControlServiceClient::~ControlServiceClient()
  {
    Stop();
  }

  void ControlServiceClient::SetLog(
    std::function<void(const char*)> log
  )
  {
    mLog = std::move(log);
  }

  void ControlServiceClient::Log(
    const std::string& line
  ) const
  {
    if (mLog) {
      mLog(("control service: " + line).c_str());
    }
  }

  void ControlServiceClient::SetMessage(
    std::string text
  )
  {
    Log(text);
    std::lock_guard<std::mutex> lock(mLock);
    mMessage = std::move(text);
  }

  std::string ControlServiceClient::Message() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mMessage;
  }

  std::vector<ServerRoom> ControlServiceClient::Lobbies() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::vector<ServerRoom> lobbies;
    lobbies.reserve(mLobbies.size());
    for (const auto& [key, lobby] : mLobbies) {
      lobbies.push_back(lobby);
    }
    return lobbies;
  }

  std::vector<ServerHost> ControlServiceClient::Hosts() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::vector<ServerHost> hosts;
    hosts.reserve(mHosts.size());
    for (const auto& [name, host] : mHosts) {
      hosts.push_back(host);
    }
    return hosts;
  }

  std::vector<PlayerGame> ControlServiceClient::PlayerGames() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::vector<PlayerGame> games;
    games.reserve(mGames.size());
    for (const auto& [id, game] : mGames) {
      games.push_back(game);
    }
    return games;
  }

  void ControlServiceClient::SetTokens(
    TokenSource tokens
  )
  {
    mTokens = std::move(tokens);
  }

  void ControlServiceClient::Start()
  {
    Stop();
    mStop = false;
    mState = State::Connecting;
    mThread = std::thread([this] {
      Run();
    });
  }

  void ControlServiceClient::Stop()
  {
    mStop = true;
    mStream.Close();
    if (mThread.joinable()) {
      mThread.join();
    }
    mState = State::Stopped;
  }

  void ControlServiceClient::Event(
    const std::string& name,
    const std::string& data
  )
  {
    const auto parsed = ParseJson(data);
    if (!parsed) {
      Log("an event that isn't JSON: " + name);
      return;
    }
    std::lock_guard<std::mutex> lock(mLock);
    if (name == "snapshot") {
      mLobbies.clear();
      mHosts.clear();
      mGames.clear();
      if (
        const JsonNode* const games = parsed->Get("games"); games != nullptr && games->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& item : games->items) {
          PlayerGame game = ReadPlayerGame(item);
          if (!game.id.empty()) {
            mGames[game.id] = std::move(game);
          }
        }
      }
      if (
        const JsonNode* const hosts = parsed->Get("hosts"); hosts != nullptr && hosts->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& item : hosts->items) {
          ServerHost host = ReadServerHost(item);
          if (!host.name.empty()) {
            mHosts[host.name] = std::move(host);
          }
        }
      }
      if (
        const JsonNode* const lobbies = parsed->Get("lobbies");
        lobbies != nullptr && lobbies->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& item : lobbies->items) {
          ServerRoom lobby = ReadServerLobby(item);
          if (!lobby.key.empty()) {
            mLobbies[lobby.key] = std::move(lobby);
          }
        }
      }
      mListed = true;
    } else if (name == "lobby") {
      ServerRoom lobby = ReadServerLobby(*parsed);
      if (!lobby.key.empty()) {
        mLobbies[lobby.key] = std::move(lobby);
      }
    } else if (name == "lobby_removed") {
      mLobbies.erase(parsed->String("key"));
    } else if (name == "host") {
      ServerHost host = ReadServerHost(*parsed);
      if (!host.name.empty()) {
        mHosts[host.name] = std::move(host);
      }
    } else if (name == "host_removed") {
      mHosts.erase(parsed->String("name"));
    } else if (name == "game") {
      PlayerGame game = ReadPlayerGame(*parsed);
      if (!game.id.empty()) {
        mGames[game.id] = std::move(game);
      }
    } else if (name == "game_removed") {
      mGames.erase(parsed->String("id"));
    }
  }

  void ControlServiceClient::Run()
  {
    bool first = true;
    while (!mStop.load()) {
      if (!first) {
        const int tenths = mState.load() == State::Unavailable ? 600 : 50;
        for (int i = 0; i < tenths && !mStop.load(); ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (mStop.load()) {
          break;
        }
      }
      first = false;
      const auto token =
        mTokens ? mTokens() : std::expected<std::string, std::string>(std::unexpected("no tokens set"));
      if (!token) {
        mState = State::Failed;
        SetMessage("no FAF sign-in: " + token.error());
        continue;
      }
      platform::http::Call call;
      call.url = mBaseUrl + "/api/v1/events";
      call.headers = "Accept: text/event-stream\r\nAuthorization: Bearer " + *token + "\r\n";
      call.userAgent = mUserAgent;
      const auto status = mStream.Open(call);
      if (!status || *status != 200) {
        const bool quiet = mQuietUntilLive && !mEverLive;
        const std::string why = status ? "the service answered " + std::to_string(*status) : status.error();
        if (quiet && mState.load() == State::Unavailable) {
          const std::lock_guard<std::mutex> lock(mLock); // logged once; the next tries stay out of the log
          mMessage = why;
        } else {
          mState = quiet ? State::Unavailable : State::Failed;
          SetMessage(quiet ? "not reached (tried again every 60 s): " + why : why);
        }
        continue;
      }
      mEverLive = true;
      mListed = false; // until its snapshot
      mState = State::Live;
      SetMessage("following " + mBaseUrl);
      // Server-Sent Events: "event:" and "data:" lines, a blank line ends one; ":" lines keep the stream open.
      std::string buffer;
      std::string event = "message";
      std::string data;
      while (!mStop.load()) {
        const auto part = mStream.Read();
        if (!part || part->empty()) {
          if (!mStop.load()) {
            mState = State::Connecting;
            SetMessage(part ? "the event stream ended" : part.error());
          }
          break;
        }
        buffer += *part;
        for (std::size_t end; (end = buffer.find('\n')) != std::string::npos;) {
          std::string line = buffer.substr(0, end);
          buffer.erase(0, end + 1);
          if (!line.empty() && line.back() == '\r') {
            line.pop_back();
          }
          if (line.empty()) {
            if (!data.empty()) {
              Event(event, data);
            }
            event = "message";
            data.clear();
          } else if (line.starts_with("event:")) {
            event = line.substr(line.size() > 6 && line[6] == ' ' ? 7 : 6);
          } else if (line.starts_with("data:")) {
            data += (data.empty() ? "" : "\n") + line.substr(line.size() > 5 && line[5] == ' ' ? 6 : 5);
          }
        }
      }
      mStream.Close();
    }
  }

  std::expected<JsonNode, std::string> ControlServiceClient::RequestGame(
    const ServerGameRequest& request
  )
  {
    std::vector<JsonNode> seats{JsonObject({{"kind", JsonString("human")}})};
    for (const std::string& other : request.otherSeats) {
      seats.push_back(
        other == "human" ? JsonObject({{"kind", JsonString("human")}})
                         : JsonObject({{"kind", JsonString("ai")}, {"ai", JsonString(other)}})
      );
    }
    std::vector<std::pair<std::string, JsonNode>> options;
    for (const auto& [key, value] : request.options) {
      options.emplace_back(key, JsonString(value));
    }
    const JsonNode body = JsonObject({
      {"map", JsonString(request.map)},
      {"seats", JsonArray(std::move(seats))},
      {"options", JsonObject(std::move(options))},
      {"host", JsonString(request.host)},
      {"region", JsonString(request.region)},
      {"placement", JsonString(request.byPing ? "ping" : "load")},
    });
    return Call("POST", "/api/v1/requests", ToJson(body));
  }

  namespace
  {
    /**
     * A player-hosted game's id as the service makes them: 'g' and hex digits.
     */
    [[nodiscard]] bool IsGameId(
      const std::string& id
    )
    {
      if (id.size() < 2u || id.size() > 40u || id[0] != 'g') {
        return false;
      }
      for (std::size_t i = 1; i < id.size(); ++i) {
        const char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
          return false;
        }
      }
      return true;
    }
    [[nodiscard]] JsonNode JsonStrings(
      const std::vector<std::string>& texts
    )
    {
      std::vector<JsonNode> nodes;
      for (const std::string& text : texts) {
        nodes.push_back(JsonString(text));
      }
      return JsonArray(std::move(nodes));
    }
  } // namespace

  std::expected<JsonNode, std::string> ControlServiceClient::ListPlayerGame(
    const PlayerGame& game
  )
  {
    if (!game.id.empty() && !IsGameId(game.id)) {
      return std::unexpected("not a game id: " + game.id);
    }
    const JsonNode body = JsonObject({
      {"name", JsonString(game.name)},
      {"map", JsonString(game.map)},
      {"address", JsonString(game.address)},
      {"region", JsonString(game.region)},
      {"version", JsonString(game.version)},
      {"players", JsonNumber(game.players)},
      {"max_players", JsonNumber(game.maxPlayers)},
      {"state", JsonString(game.state)},
      {"seats", JsonStrings(game.seats)},
      {"code", JsonString(game.code)},
      {"punch", JsonStrings(game.punch)},
      {"lan", JsonStrings(game.lan)},
    });
    return game.id.empty() ? Call("POST", "/api/v1/games", ToJson(body))
                           : Call("PUT", "/api/v1/games/" + game.id, ToJson(body));
  }

  std::expected<JsonNode, std::string> ControlServiceClient::UnlistPlayerGame(
    const std::string& id
  )
  {
    if (!IsGameId(id)) {
      return std::unexpected("not a game id: " + id);
    }
    return Call("DELETE", "/api/v1/games/" + id, {});
  }

  std::expected<ClaimedSeat, std::string> ControlServiceClient::ClaimSeat(
    const std::string& id,
    const std::string& code,
    const std::vector<std::string>& punch
  )
  {
    if (!IsGameId(id)) {
      return std::unexpected("not a game id: " + id);
    }
    const auto answer = Call(
      "POST",
      "/api/v1/games/" + id + "/claim",
      ToJson(JsonObject({{"code", JsonString(code)}, {"punch", JsonStrings(punch)}}))
    );
    if (!answer) {
      return std::unexpected(answer.error());
    }
    ClaimedSeat seat;
    seat.join = answer->String("join");
    if (!seat.join.starts_with("/connectserver ")) {
      return std::unexpected("the service's answer holds no join line");
    }
    if (const JsonNode* const host = answer->Get("punch"); host != nullptr) {
      for (const JsonNode& at : host->items) {
        seat.punch.push_back(at.text);
      }
    }
    return seat;
  }

  PlayerGame ReadPlayerGame(
    const JsonNode& node
  )
  {
    PlayerGame game;
    game.id = node.String("id");
    game.name = node.String("name");
    game.map = node.String("map");
    game.address = node.String("address");
    game.region = node.String("region");
    game.version = node.String("version");
    game.players = static_cast<int>(node.Number("players"));
    game.maxPlayers = static_cast<int>(node.Number("max_players"));
    game.password = node.Bool("password");
    game.openSeats = static_cast<int>(node.Number("open_seats"));
    game.state = node.String("state");
    game.hostUid = static_cast<int>(node.Number("host_uid"));
    game.hostName = node.String("host_name");
    return game;
  }

  namespace
  {
    /**
     * A request's <host>/<id> as the service makes them: letters, digits, '-', '_' and '.' around one '/'.
     */
    [[nodiscard]] bool IsRequestRef(
      const std::string& ref
    )
    {
      // No "." or ".." part: a client that tidies paths would send the token somewhere else in the service.
      if (ref.starts_with(".") || ref.contains("/.")) {
        return false;
      }
      int slashes = 0;
      for (const char c : ref) {
        if (c == '/') {
          ++slashes;
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                     c == '_' || c == '.')) {
          return false;
        }
      }
      return slashes == 1 && ref.front() != '/' && ref.back() != '/';
    }
  } // namespace

  std::expected<JsonNode, std::string> ControlServiceClient::FollowRequest(
    const std::string& ref
  )
  {
    if (!IsRequestRef(ref)) {
      return std::unexpected(std::string("not a request: ") + ref);
    }
    return Call("GET", "/api/v1/requests/" + ref, {});
  }

  std::expected<JsonNode, std::string> ControlServiceClient::PlayerRequests()
  {
    return Call("GET", "/api/v1/requests", {});
  }

  std::expected<JsonNode, std::string> ControlServiceClient::CancelRequest(
    const std::string& ref
  )
  {
    if (!IsRequestRef(ref)) {
      return std::unexpected(std::string("not a request: ") + ref);
    }
    return Call("DELETE", "/api/v1/requests/" + ref, {});
  }

  std::expected<std::string, std::string> ControlServiceClient::ClaimLobbySeat(
    const std::string& key
  )
  {
    if (!IsRequestRef(key)) {
      return std::unexpected("not a lobby: " + key);
    }
    const auto answer = Call("POST", "/api/v1/lobbies/" + key + "/claim", "{}");
    if (!answer) {
      return std::unexpected(answer.error());
    }
    std::string join = answer->String("join");
    if (!join.starts_with("/connectserver ")) {
      return std::unexpected("the service's answer holds no join line");
    }
    return join;
  }

  std::expected<JsonNode, std::string> ControlServiceClient::Call(
    const char* const method,
    const std::string& path,
    const std::string& body
  )
  {
    const auto token = mTokens ? mTokens() : std::expected<std::string, std::string>(std::unexpected("no tokens set"));
    if (!token) {
      return std::unexpected("no FAF sign-in: " + token.error());
    }
    platform::http::Call call;
    call.method = method;
    call.url = mBaseUrl + path;
    call.headers = std::string(body.empty() ? "" : "Content-Type: application/json\r\n") +
      "Accept: application/json\r\nAuthorization: Bearer " + *token + "\r\n";
    call.body = body;
    call.userAgent = mUserAgent;
    long status = 0;
    std::string text;
    if (const auto sent = platform::http::Request(call, status, text); !sent) {
      return std::unexpected(sent.error());
    }
    auto answer = ParseJson(text);
    if (!answer) {
      return std::unexpected("the service answered " + std::to_string(status) + " with text that isn't JSON");
    }
    if (status != 200 || !answer->Bool("ok")) {
      const std::string why = answer->String("error");
      return std::unexpected("the service answered " + std::to_string(status) + (why.empty() ? "" : ": " + why));
    }
    return std::move(*answer);
  }
} // namespace scfa::online
