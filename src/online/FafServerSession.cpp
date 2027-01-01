// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP2): FAF's lobby client
// (src/online/FafServerSession.h).

#include "online/FafServerSession.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>

#include "platform/Process.h"

namespace scfa::online
{
  namespace
  {
    constexpr std::size_t kMaxWaitingMessages = 1000;

    /**
     * launched_at is on FAF's clock. Anchor the countdown to the upgrade response's HTTP Date, so
     * changing the PC clock cannot skip the delay. A proxy may omit Date; only then use local UTC.
     */
    double LobbyTime(
      const std::string& date
    )
    {
      using namespace std::chrono;
      std::tm fields{};
      std::istringstream input(date);
      input.imbue(std::locale::classic());
      if (input >> std::get_time(&fields, "%a, %d %b %Y %H:%M:%S GMT")) {
        const year_month_day day{
          year(fields.tm_year + 1900), month(fields.tm_mon + 1), std::chrono::day(fields.tm_mday)
        };
        if (day.ok()) {
          return duration<double>(sys_days(day).time_since_epoch()).count() + fields.tm_hour * 3600 +
            fields.tm_min * 60 + fields.tm_sec;
        }
      }
      return duration<double>(system_clock::now().time_since_epoch()).count();
    }

    double SteadySeconds()
    {
      return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    /**
     * The host part of a link ("wss://ws.faforever.com/?verify=x" -> "ws.faforever.com").
     */
    std::string HostOf(
      const std::string& url
    )
    {
      const std::size_t start = url.find("://");
      const std::size_t from = start == std::string::npos ? 0 : start + 3;
      const std::size_t end = url.find_first_of(":/?", from);
      return url.substr(from, end == std::string::npos ? std::string::npos : end - from);
    }

    bool IsFafHost(
      const std::string& host
    )
    {
      // FAF's main servers and its test server: a made-up unique id goes to neither.
      return host == "faforever.com" || host.ends_with(".faforever.com") || host == "faforever.xyz" ||
        host.ends_with(".faforever.xyz");
    }

    std::optional<double> OptionalNumber(
      const JsonNode& node,
      const std::string& key
    )
    {
      const JsonNode* const value = node.Get(key);
      if (value == nullptr || value->kind != JsonNode::Kind::Number) {
        return std::nullopt;
      }
      return value->number;
    }

    /**
     * The number `count` digits at `at` write; nothing when one of them isn't a digit.
     */
    std::optional<int> ReadDigits(
      const std::string_view text,
      const std::size_t at,
      const std::size_t count
    )
    {
      if (text.size() < at + count) {
        return std::nullopt;
      }
      int value = 0;
      for (const char c : text.substr(at, count)) {
        if (c < '0' || c > '9') {
          return std::nullopt;
        }
        value = value * 10 + (c - '0');
      }
      return value;
    }

    /**
     * Seconds since 1970 UTC from the time FAF's server writes ("2026-12-04T03:05:44.123456+00:00": Python's isoformat;
     * a fraction, "Z" and a zone are optional, and no zone means UTC).
     */
    std::optional<std::int64_t> ReadIsoTime(
      const std::string_view text
    )
    {
      constexpr std::size_t kLength = std::string_view("2026-12-04T03:05:44").size();
      if (
        text.size() < kLength || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' ||
        text[16] != ':'
      ) {
        return std::nullopt;
      }
      const auto year = ReadDigits(text, 0, 4);
      const auto month = ReadDigits(text, 5, 2);
      const auto day = ReadDigits(text, 8, 2);
      const auto hour = ReadDigits(text, 11, 2);
      const auto minute = ReadDigits(text, 14, 2);
      const auto second = ReadDigits(text, 17, 2);
      if (!year || !month || !day || !hour || !minute || !second || *hour > 23 || *minute > 59 || *second > 60) {
        return std::nullopt;
      }
      const std::chrono::year_month_day date{
        std::chrono::year(*year),
        std::chrono::month(static_cast<unsigned>(*month)),
        std::chrono::day(static_cast<unsigned>(*day))
      };
      if (!date.ok()) {
        return std::nullopt;
      }
      const std::int64_t seconds = std::chrono::sys_days(date).time_since_epoch().count() * std::int64_t{86400} +
        std::int64_t{*hour} * 3600 + std::int64_t{*minute} * 60 + *second;
      std::string_view zone = text.substr(kLength);
      if (zone.starts_with('.')) {
        zone.remove_prefix(std::min(zone.find_first_not_of("0123456789", 1), zone.size()));
      }
      if (zone.empty() || zone == "Z") {
        return seconds;
      }
      const auto zoneHours = ReadDigits(zone, 1, 2);
      const auto zoneMinutes = ReadDigits(zone, 4, 2);
      if ((zone[0] != '+' && zone[0] != '-') || !zoneHours || !zoneMinutes) {
        return std::nullopt;
      }
      const std::int64_t offset = std::int64_t{*zoneHours} * 3600 + std::int64_t{*zoneMinutes} * 60;
      return zone[0] == '+' ? seconds - offset : seconds + offset;
    }

    /**
     * The request_id of a game_host or game_join, which FAF's message broker names when it refuses the message.
     */
    constexpr const char* kGameRequestId = "scfa-game";
    /**
     * restore_game_session's own, so that its refusal is told from a game_join's.
     */
    constexpr const char* kRestoreRequestId = "scfa-restore";

    FafGame ReadGame(
      const JsonNode& node
    )
    {
      FafGame game;
      if (const JsonNode* const uid = node.Get("uid")) {
        game.uid = uid->kind == JsonNode::Kind::Number || uid->kind == JsonNode::Kind::String ? uid->text : "";
      }
      game.title = node.String("title");
      game.host = node.String("host");
      game.mapname = node.String("mapname");
      game.featuredMod = node.String("featured_mod");
      game.state = node.String("state");
      game.visibility = node.String("visibility");
      game.ratingType = node.String("rating_type");
      game.gameType = node.String("game_type");
      game.numPlayers = static_cast<int>(node.Number("num_players"));
      game.maxPlayers = static_cast<int>(node.Number("max_players"));
      game.passwordProtected = node.Bool("password_protected");
      game.enforceRatingRange = node.Bool("enforce_rating_range");
      game.ratingMin = OptionalNumber(node, "rating_min");
      game.ratingMax = OptionalNumber(node, "rating_max");
      game.hostedAt = ReadIsoTime(node.String("hosted_at"));
      if (const double started = node.Number("launched_at"); started > 0) {
        game.launchedAt = started;
      }
      if (const JsonNode* const mods = node.Get("sim_mods"); mods != nullptr && mods->kind == JsonNode::Kind::Object) {
        for (const auto& [uid, name] : mods->members) {
          game.simMods.emplace_back(uid, name.text);
        }
      }
      if (const JsonNode* const teams = node.Get("teams"); teams != nullptr && teams->kind == JsonNode::Kind::Object) {
        for (const auto& [team, players] : teams->members) {
          std::vector<std::string> logins;
          if (players.kind == JsonNode::Kind::Array) {
            for (const JsonNode& player : players.items) {
              if (player.kind == JsonNode::Kind::String) {
                logins.push_back(player.text);
              }
            }
          }
          game.teams.emplace_back(team, std::move(logins));
        }
      }
      return game;
    }
  } // namespace

  FafServerSession::FafServerSession(
    FafServerSessionSettings settings
  )
    : mSettings(std::move(settings))
  {}

  FafServerSession::~FafServerSession()
  {
    Disconnect();
  }

  void FafServerSession::SetLog(
    std::function<void(const char*)> log
  )
  {
    mLog = std::move(log);
  }

  void FafServerSession::SetGameHandler(
    std::function<void(const JsonNode& message)> handler
  )
  {
    std::lock_guard<std::mutex> lock(mGameHandlerLock);
    mGameHandler = std::move(handler);
  }

  void FafServerSession::Log(
    const std::string& line
  ) const
  {
    if (mLog) {
      mLog(("lobby: " + line).c_str());
    }
  }

  void FafServerSession::SetMessage(
    const std::shared_ptr<RunState>& run,
    std::string text
  )
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      if (run && (run->stop.load() || mRun != run)) {
        return;
      }
      mMessage = text;
    }
    Log(text); // the caller's sink may ask this session something: not under its lock
  }

  void FafServerSession::Fail(
    const std::shared_ptr<RunState>& run,
    std::string why,
    const bool preserveFailed
  )
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      if (run && (run->stop.load() || mRun != run)) {
        return;
      }
      if (preserveFailed && mState.load() == State::Failed) {
        return;
      }
      mMessage = why;
      mState = State::Failed;
    }
    Log(why);
  }

  bool FafServerSession::IsActive(
    const std::shared_ptr<RunState>& run
  ) const
  {
    if (!run || run->stop.load()) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mLock);
    return mRun == run;
  }

  std::shared_ptr<FafServerSession::RunState> FafServerSession::CurrentRun() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mRun;
  }

  void FafServerSession::ClearStateLocked()
  {
    mKicked = false;
    mGameListReady = false;
    mAllGamesKnown = false;
    mListAt = 0.0;
    mMessage.clear();
    mLastNotice.clear();
    mLogin.clear();
    mPlayerId.clear();
    mGames.clear();
    mRestored.clear();
    ++mOpenGamesRevision;
    mMessages.clear();
    mCounts.clear();
  }

  void FafServerSession::RetireRun(
    std::shared_ptr<RunState> run,
    std::thread thread
  )
  {
    if (!run) {
      if (thread.joinable()) {
        thread.join();
      }
      return;
    }
    run->stop = true;
    run->thread = std::move(thread);
    run->socket.Close(); // without mSendLock: this is what ends a send that is stuck
    PruneRetiring(false);
    std::lock_guard<std::mutex> lock(mRetireLock);
    mRetiring.push_back(std::move(run));
  }

  void FafServerSession::PruneRetiring(
    const bool waitAll
  )
  {
    std::vector<std::shared_ptr<RunState>> toJoin;
    {
      std::lock_guard<std::mutex> lock(mRetireLock);
      auto it = mRetiring.begin();
      while (it != mRetiring.end()) {
        if (waitAll || (*it)->done.load()) {
          toJoin.push_back(std::move(*it));
          it = mRetiring.erase(it);
        } else {
          ++it;
        }
      }
    }
    for (const auto& entry : toJoin) {
      if (entry->thread.joinable()) {
        entry->thread.join();
      }
    }
  }

  std::string FafServerSession::Message() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mMessage;
  }

  std::string FafServerSession::Login() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mLogin;
  }

  std::string FafServerSession::PlayerId() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mPlayerId;
  }

  std::uint64_t FafServerSession::OpenGamesRevision() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mOpenGamesRevision;
  }

  double FafServerSession::GameListAge() const
  {
    return AllGamesKnown() ? SteadySeconds() - mListAt.load() : -1.0;
  }

  std::vector<FafGame> FafServerSession::Games(
    const bool openOnly
  ) const
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::vector<FafGame> games;
    games.reserve(mGames.size());
    const double now = mLobbyEpoch + SteadySeconds();
    for (const auto& [uid, game] : mGames) {
      if (!openOnly || game.state == "open") {
        games.push_back(game);
        if (game.launchedAt) {
          games.back().playingSeconds = std::max(0.0, now - *game.launchedAt);
        }
      }
    }
    return games;
  }

  std::optional<FafGame> WatchedGame::Get() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::optional<FafGame> game = mGame;
    if (game && game->launchedAt) {
      game->playingSeconds = std::max(0.0, mLobbyEpoch + SteadySeconds() - *game->launchedAt);
    }
    return game;
  }

  void WatchedGame::Set(
    const FafGame& game,
    const double lobbyEpoch
  )
  {
    std::lock_guard<std::mutex> lock(mLock);
    mGame = game;
    mLobbyEpoch = lobbyEpoch;
  }

  std::shared_ptr<const WatchedGame> FafServerSession::Watch(
    const std::string& uid
  )
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::erase_if(mWatched, [](const auto& other) {
      return other.second.expired();
    });
    if (const auto other = mWatched.find(uid); other != mWatched.end()) {
      if (auto shared = other->second.lock()) {
        return shared;
      }
    }
    const auto watched = std::make_shared<WatchedGame>();
    if (const auto listed = mGames.find(uid); listed != mGames.end()) {
      watched->Set(listed->second, mLobbyEpoch);
    }
    mWatched[uid] = watched;
    return watched;
  }

  std::vector<JsonNode> FafServerSession::TakeMessages()
  {
    std::lock_guard<std::mutex> lock(mLock);
    std::vector<JsonNode> taken;
    taken.swap(mMessages);
    return taken;
  }

  std::map<std::string, int> FafServerSession::Counts() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mCounts;
  }

  void FafServerSession::Connect(
    TokenSource tokens
  )
  {
    std::shared_ptr<RunState> old;
    std::thread oldThread;
    auto next = std::make_shared<RunState>();
    {
      std::lock_guard<std::mutex> lock(mLock);
      old = std::move(mRun);
      oldThread = std::move(mThread);
      mRun = next;
      ClearStateLocked();
      mState = State::Connecting;
    }
    RetireRun(std::move(old), std::move(oldThread));
    mThread = std::thread([this, next, tokens = std::move(tokens)] {
      Run(next, tokens);
    });
  }

  void FafServerSession::Disconnect()
  {
    std::shared_ptr<RunState> old;
    std::thread oldThread;
    {
      std::lock_guard<std::mutex> lock(mLock);
      old = std::move(mRun);
      oldThread = std::move(mThread);
    }
    if (old) {
      old->stop = true;
      old->socket.Close(); // as in RetireRun
    }
    if (oldThread.joinable()) {
      oldThread.join();
    }
    PruneRetiring(true);
    std::lock_guard<std::mutex> lock(mLock);
    const State current = mState.load();
    if (current == State::SignedIn || current == State::Connecting) {
      mState = State::Disconnected;
    }
  }

  void FafServerSession::DisconnectAndClear()
  {
    std::shared_ptr<RunState> old;
    std::thread oldThread;
    {
      std::lock_guard<std::mutex> lock(mLock);
      old = std::move(mRun);
      oldThread = std::move(mThread);
      ClearStateLocked();
      mState = State::Disconnected;
    }
    RetireRun(std::move(old), std::move(oldThread));
  }

  std::expected<void, std::string> FafServerSession::Send(
    const JsonNode& message
  )
  {
    return SendOn(CurrentRun(), message);
  }

  std::expected<void, std::string> FafServerSession::SendOn(
    const std::shared_ptr<RunState>& run,
    const JsonNode& message
  )
  {
    std::lock_guard<std::mutex> lock(mSendLock);
    if (!run || run->stop.load()) {
      return std::unexpected(std::string("not connected to FAF's lobby"));
    }
    return run->socket.SendText(ToJson(message) + "\n");
  }

  std::string FafServerSession::GameRefusal(
    const JsonNode& message
  )
  {
    const std::string command = message.String("command");
    if (command == "notice") { // the lobby server's way; any other style than "error" is no refusal
      return message.String("style") == "error" ? message.String("text") : std::string();
    }
    if (command == "game_host_failed" || command == "game_join_failed") {
      const std::string reason = message.String("reason");
      return reason.empty() ? command : reason;
    }
    if (command != "failed_message" || message.String("request_id") != kGameRequestId) {
      return {};
    }
    std::string why = message.String("message");
    if (const JsonNode* const errors = message.Get("errors"); errors != nullptr) {
      for (const JsonNode& error : errors->items) {
        why += (why.empty() ? "" : "; ") + error.text;
      }
    }
    return why.empty() ? command : why;
  }

  std::expected<void, std::string> FafServerSession::HostGame(
    const FafHostRequest& request
  )
  {
    std::vector<std::pair<std::string, JsonNode>> members{
      {"command", JsonString("game_host")},
      {"request_id", JsonString(kGameRequestId)},
      {"title", JsonString(request.title)},
      {"mod", JsonString(request.featuredMod)},
      {"mapname", JsonString(request.mapname)},
      {"visibility", JsonString(request.visibility)},
      {"enforce_rating_range", JsonBool(request.enforceRatingRange)},
      {"access", JsonString(request.password.empty() ? "public" : "password")},
      {"options", JsonArray({})}, // these two say nothing any more, but the service's first version requires them
      {"version", JsonNumber(0)},
    };
    if (!request.password.empty()) {
      members.emplace_back("password", JsonString(request.password));
    }
    if (request.ratingMin) {
      members.emplace_back("rating_min", JsonNumber(*request.ratingMin));
    }
    if (request.ratingMax) {
      members.emplace_back("rating_max", JsonNumber(*request.ratingMax));
    }
    return Send(JsonObject(std::move(members)));
  }

  std::expected<void, std::string> FafServerSession::JoinGame(
    const std::string& uid,
    const std::string& password
  )
  {
    std::vector<std::pair<std::string, JsonNode>> members{
      {"command", JsonString("game_join")},
      {"request_id", JsonString(kGameRequestId)},
      {"uid", JsonDigits(uid)},
    };
    if (!password.empty()) {
      members.emplace_back("password", JsonString(password));
    }
    return Send(JsonObject(std::move(members)));
  }

  std::expected<void, std::string> FafServerSession::RestoreGame(
    const std::string& uid
  )
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      if (mRestored == uid) {
        return {};
      }
      mRestored = uid; // before the refusal can come
    }
    auto sent = Send(JsonObject({
      {"command", JsonString("restore_game_session")},
      {"request_id", JsonString(kRestoreRequestId)},
      {"game_id", JsonDigits(uid)},
    }));
    if (!sent) {
      std::lock_guard<std::mutex> lock(mLock);
      mRestored.clear();
    }
    return sent;
  }

  std::string FafServerSession::RestoredGame() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mRestored;
  }

  void FafServerSession::EndGame()
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      mRestored.clear();
    }
    // The official client says so when its game process ends (FafServerAccessor.notifyGameEnded).
    (void)Send(JsonObject({
      {"command", JsonString("GameState")},
      {"target", JsonString("game")},
      {"args", JsonArray({JsonString("Ended")})},
    }));
  }

  std::string FafServerSession::RestoreRefusal(
    const JsonNode& message
  )
  {
    const std::string command = message.String("command");
    if (command == "notice") { // the lobby server's way: a plain notice, known only by its text
      const std::string text = message.String("text");
      for (const char* const refusal :
           {"The game you were connected to no longer exists",
            "The game you were connected to is no longer available",
            "You are not part of this game"}) {
        if (text.starts_with(refusal)) {
          return text;
        }
      }
      return text.starts_with("Can't reconnect to a game") ? kRestoreNotReady : std::string();
    }
    if (command == "failed_message" && message.String("request_id") == kRestoreRequestId) {
      const std::string why = message.String("message");
      return why.empty() ? command : why;
    }
    if (command != "game_restore_failed") {
      return {};
    }
    const std::string reason = message.String("reason");
    for (const auto& [known, text] : {
           std::pair<const char*, const char*>{"game_not_found", "FAF no longer runs this match."},
           {"not_in_game", "FAF no longer counts you as a player of this match."},
           {"player_ended", "The match is over for you: your game had told FAF its result."},
           {"player_not_ready", kRestoreNotReady},
         }) {
      if (reason == known) {
        return text;
      }
    }
    return "FAF didn't take you back into the match" + (reason.empty() ? std::string(".") : ": " + reason + ".");
  }

  void FafServerSession::Run(
    const std::shared_ptr<RunState>& run,
    TokenSource tokens
  )
  {
    struct DoneGuard
    {
      std::shared_ptr<RunState> state;
      ~DoneGuard()
      {
        state->done = true;
      }
    } doneGuard{run};

    const auto token = tokens();
    if (!IsActive(run)) {
      return;
    }
    if (!token) {
      Fail(run, "no FAF sign-in: " + token.error());
      return;
    }
    std::string url = mSettings.webSocketUrl;
    if (url.empty()) {
      platform::http::Call call;
      call.url = mSettings.userServiceUrl + "/lobby/access";
      call.headers = "Accept: application/json\r\nAuthorization: Bearer " + *token + "\r\n";
      call.userAgent = mSettings.userAgent + "/" + mSettings.version;
      long status = 0;
      std::string body;
      if (const auto sent = platform::http::Request(call, status, body); !sent) {
        Fail(run, "the lobby's address: " + sent.error());
        return;
      }
      if (!IsActive(run)) {
        return;
      }
      const auto answer = ParseJson(body);
      if (status != 200 || !answer || answer->String("accessUrl").empty()) {
        Fail(run, "the user service answered " + std::to_string(status) + " for the lobby's address");
        return;
      }
      url = answer->String("accessUrl");
      if (mSettings.reachAt) {
        url = mSettings.reachAt(url);
      }
    }
    if (!mSettings.testUniqueId.empty() && IsFafHost(HostOf(url))) {
      Fail(run, "a test unique_id is never sent to FAF's own servers");
      return;
    }
    if (mSettings.testUniqueId.empty() && mSettings.uidProgram.empty() && !mSettings.makeUniqueId) {
      Fail(run, "no faf-uid program set");
      return;
    }
    if (!IsActive(run)) {
      return; // Disconnect came while the token or the address was fetched; its Close can't end an Open after it
    }
    Log("linking up to " + HostOf(url));
    std::string serverDate;
    if (
      const auto opened = run->socket.Open(url, {}, mSettings.userAgent + "/" + mSettings.version, &serverDate); !opened
    ) {
      Fail(run, "the lobby: " + opened.error());
      return;
    }
    if (!IsActive(run)) {
      run->socket.Close();
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mLock);
      if (run->stop.load() || mRun != run) {
        run->socket.Close();
        return;
      }
      mLobbyEpoch = LobbyTime(serverDate) - SteadySeconds();
    }
    if (
      const auto sent = SendOn(
        run,
        JsonObject({
          {"command", JsonString("ask_session")},
          {"version", JsonString(mSettings.version)},
          {"user_agent", JsonString(mSettings.userAgent)},
        })
      );
      !sent
    ) {
      Fail(run, "the lobby: " + sent.error());
      return;
    }
    std::string buffer;
    while (IsActive(run)) {
      std::string text;
      const auto received = run->socket.Receive(text);
      if (!received || *received == platform::http::WebSocket::Received::Closed) {
        if (!IsActive(run)) {
          break;
        }
        // The lobby's last notice says why it closed (signed in elsewhere, an admin); a close after sign-in is a
        // failure too, so the launcher tries again (unless it was a kick) and says why.
        std::string notice;
        {
          std::lock_guard<std::mutex> lock(mLock);
          notice = mLastNotice;
        }
        std::string why = received ? std::string("the lobby closed the connection") : received.error();
        if (mKicked.load()) {
          why = "FAF signed this session out" + (notice.empty() ? std::string() : ": " + notice);
        } else if (!notice.empty()) {
          why += " (" + notice + ")";
        }
        // A refused sign-in already said why (the lobby closes right after it): that reason stays.
        Fail(run, why, /*preserveFailed=*/true);
        break;
      }
      buffer += text;
      for (std::size_t end; (end = buffer.find('\n')) != std::string::npos;) {
        const std::string line = buffer.substr(0, end);
        buffer.erase(0, end + 1);
        if (line.find_first_not_of(" \t\r") == std::string::npos) {
          continue;
        }
        const auto message = ParseJson(line);
        if (!message) {
          Log("a message that isn't JSON: " + message.error());
          continue;
        }
        Handle(run, *message, *token);
      }
    }
  }

  void FafServerSession::Handle(
    const std::shared_ptr<RunState>& run,
    const JsonNode& message,
    const std::string& token
  )
  {
    if (!IsActive(run)) {
      return;
    }
    const std::string command = message.String("command");
    {
      std::lock_guard<std::mutex> lock(mLock);
      if (run->stop.load() || mRun != run) {
        return;
      }
      ++mCounts[command];
    }
    if (message.String("target") == "game") {
      if (!IsActive(run)) {
        return;
      }
      std::lock_guard<std::mutex> lock(mGameHandlerLock);
      if (run->stop.load()) {
        return;
      }
      if (mGameHandler) {
        mGameHandler(message);
        return;
      }
    }
    if (command == "session") {
      if (run->authSent) {
        return;
      }
      const JsonNode* const session = message.Get("session");
      const std::string digits = session != nullptr ? session->text : std::string();
      if (digits.empty()) {
        Fail(run, "the lobby's session has no number");
        return;
      }
      std::string uniqueId = mSettings.testUniqueId;
      if (uniqueId.empty() && mSettings.makeUniqueId) {
        const auto made = mSettings.makeUniqueId(digits);
        if (!made) {
          Fail(run, "no unique_id: " + made.error());
          return;
        }
        uniqueId = *made;
      } else if (uniqueId.empty()) {
        const auto uid = platform::process::Run(mSettings.uidProgram, {digits}, std::chrono::seconds(60));
        if (!IsActive(run)) {
          return;
        }
        if (!uid || uid->exitCode != 0) {
          Fail(
            run, "faf-uid failed: " + (uid ? "exit " + std::to_string(uid->exitCode) + " " + uid->err : uid.error())
          );
          return;
        }
        uniqueId = uid->out;
        while (!uniqueId.empty() && (uniqueId.back() == '\n' || uniqueId.back() == '\r' || uniqueId.back() == ' ')) {
          uniqueId.pop_back();
        }
      }
      if (!IsActive(run)) {
        return;
      }
      run->authSent = true;
      Log("session received; signing in");
      if (
        const auto sent = SendOn(
          run,
          JsonObject({
            {"command", JsonString("auth")},
            {"token", JsonString(token)},
            {"unique_id", JsonString(uniqueId)},
            {"session", JsonDigits(digits)},
          })
        );
        !sent
      ) {
        Fail(run, "the lobby: " + sent.error());
      }
      return;
    }
    if (command == "ping") {
      std::vector<std::pair<std::string, JsonNode>> pong{{"command", JsonString("pong")}};
      if (const JsonNode* const id = message.Get("request_id")) {
        pong.emplace_back("request_id", *id);
      }
      (void)SendOn(run, JsonObject(std::move(pong)));
      return;
    }
    if (command == "game_info") {
      std::lock_guard<std::mutex> lock(mLock);
      if (run->stop.load() || mRun != run) {
        return;
      }
      const JsonNode* const list = message.Get("games");
      const auto apply = [this](const JsonNode& node) {
        FafGame game = ReadGame(node);
        if (game.uid.empty()) {
          return false;
        }
        const auto previous = mGames.find(game.uid);
        if (game.state == "open" || (previous != mGames.end() && previous->second.state == "open")) {
          ++mOpenGamesRevision;
        }
        if (game.state == "closed") {
          mGames.erase(game.uid);
        } else {
          // A feed without launched_at must not bypass the five-minute spectator delay.
          // Count from first sight in that case, keeping the estimate across later game_info updates.
          if (game.state == "playing" && !game.launchedAt) {
            game.launchedAt =
              previous != mGames.end() && previous->second.state == "playing" && previous->second.launchedAt
              ? *previous->second.launchedAt
              : mLobbyEpoch + SteadySeconds();
          }
          if (const auto watched = mWatched.find(game.uid); watched != mWatched.end()) {
            if (const auto watcher = watched->second.lock()) {
              watcher->Set(game, mLobbyEpoch);
            }
          }
          mGames[game.uid] = std::move(game);
        }
        return true;
      };
      if (list != nullptr && list->kind == JsonNode::Kind::Array) {
        for (const JsonNode& item : list->items) {
          apply(item);
        }
        mListAt = SteadySeconds();
        mAllGamesKnown = true;
      } else if (!apply(message)) {
        return;
      }
      mGameListReady = true;
      return;
    }
    if (command == "welcome") {
      std::string login;
      std::string id;
      if (const JsonNode* const me = message.Get("me")) {
        login = me->String("login");
        if (const JsonNode* const number = me->Get("id")) {
          id = number->text;
        }
      }
      {
        std::lock_guard<std::mutex> lock(mLock);
        if (run->stop.load() || mRun != run) {
          return;
        }
        mLogin = login;
        mPlayerId = id;
        mState = State::SignedIn;
      }
      SetMessage(run, "signed in to FAF's lobby as " + login);
    } else if (
      command == "authentication_failed" || command == "authentication_failure" || command == "login_failure"
    ) {
      Fail(run, "the lobby refused the sign-in: " + message.String("text"));
    } else if (command == "notice") {
      SetMessage(run, "notice (" + message.String("style") + "): " + message.String("text"));
      {
        std::lock_guard<std::mutex> lock(mLock);
        if (run->stop.load() || mRun != run) {
          return;
        }
        mLastNotice = message.String("text");
        if (message.String("style") == "kick") {
          mKicked = true;
        }
      }
    }
    const bool refused = !RestoreRefusal(message).empty();
    std::lock_guard<std::mutex> lock(mLock);
    if (run->stop.load() || mRun != run) {
      return;
    }
    if (refused) {
      mRestored.clear();
    }
    mMessages.push_back(message);
    if (mMessages.size() > kMaxWaitingMessages) {
      mMessages.erase(mMessages.begin());
    }
  }
} // namespace scfa::online
