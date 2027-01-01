// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, WP2): FAF's lobby, as the official client and the Rust
// client speak it. GET <user service>/lobby/access for a one-time WebSocket address; ask_session; FAF's faf-uid run
// with the session for `unique_id`; auth; then newline-separated JSON messages (FAForeverRustClient lobby_ws.rs,
// faf-message-broker's SessionHandler, FAForever/server lobbyconnection.py). Checked live on 2026-11-26
// (tmp/claude/ingame-client/wp0).

#include <atomic>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "online/Json.h"
#include "platform/Http.h"

namespace scfa::online
{
  struct FafServerSessionSettings
  {
    std::string userServiceUrl = "https://user.faforever.com";
    /**
     * A WebSocket address used as it is, instead of asking the user service (a local FAF stack).
     */
    std::string webSocketUrl;
    /**
     * Where to reach an address the user service gave, when not at that address itself (another set of FAF's names).
     */
    std::function<std::string(const std::string& url)> reachAt;
    /**
     * What the lobby stores and shows for this program (ask_session's user_agent).
     */
    std::string userAgent = "scfa-re-client";
    std::string version = "0.0.0";
    /**
     * FAF's faf-uid program, run with the session number; its output is auth's `unique_id`.
     */
    std::string uidProgram;
    /**
     * Makes auth's `unique_id` for the session number instead of running uidProgram (the game's own, FafUid.h);
     * called on the session's thread. Its error fails the sign-in with it.
     */
    std::function<std::expected<std::string, std::string>(const std::string& session)> makeUniqueId;
    /**
     * Sent as `unique_id` instead of faf-uid's output, for a local FAF stack only. Refused for an address on
     * faforever.com: FAF's policy server judges that value (tmp/claude/ingame-client/wp0, plan section 4).
     */
    std::string testUniqueId;
  };

  /**
   * One game, from `game_info` (FAForever/server game.py to_dict).
   */
  struct FafGame
  {
    std::string uid; ///< the id's digits
    std::string title;
    std::string host;
    std::string mapname;
    std::string featuredMod;
    std::string state; ///< open, playing (closed games are dropped)
    std::string visibility;
    std::string ratingType;
    std::string gameType;
    int numPlayers = 0;
    int maxPlayers = 0;
    bool passwordProtected = false;
    bool enforceRatingRange = false;
    std::optional<double> ratingMin;
    std::optional<double> ratingMax;
    std::vector<std::pair<std::string, std::string>> simMods; ///< uid, name
    /**
     * When the host opened it (`hosted_at`), in seconds since 1970 UTC.
     */
    std::optional<std::int64_t> hostedAt;
    /**
     * Game start in Unix seconds (FAF's launched_at, or first seen playing when absent).
     */
    std::optional<double> launchedAt;
    std::optional<double> playingSeconds; ///< Age at Games() or Watch's Get(), from the lobby's clock when available.
    /**
     * Each team's number and its players' logins, as game_info's "teams" has them (team 1 is "no team" in FFA).
     */
    std::vector<std::pair<std::string, std::vector<std::string>>> teams;
  };

  /**
   * One game's last description by the lobby (FafServerSession::Watch), for any thread.
   */
  class WatchedGame
  {
  public:
    /**
     * The game with its age now, by the lobby's clock; nothing before the lobby has listed it.
     */
    [[nodiscard]] std::optional<FafGame> Get() const;

  private:
    friend class FafServerSession;

    /**
     * Takes the lobby's next description in the place of the last one; `lobbyEpoch` as the session's mLobbyEpoch.
     */
    void Set(const FafGame& game, double lobbyEpoch);

    mutable std::mutex mLock;
    std::optional<FafGame> mGame;
    double mLobbyEpoch = 0.0;
  };

  /**
   * What `game_host` takes. FAF's game service (faf-game-service, GameMessage.HostGameRequest) refuses one that lacks a
   * member it requires, or has one it doesn't know.
   */
  struct FafHostRequest
  {
    std::string title;
    std::string mapname;
    std::string featuredMod = "faf";
    std::string visibility = "public";
    std::string password; ///< empty: none
    std::optional<double> ratingMin;
    std::optional<double> ratingMax;
    bool enforceRatingRange = false;
  };

  class FafServerSession
  {
  public:
    enum class State
    {
      Disconnected,
      Connecting,
      SignedIn,
      Failed,
    };

    /**
     * A current access token (with the `lobby` scope).
     */
    using TokenSource = std::function<std::expected<std::string, std::string>()>;

    explicit FafServerSession(FafServerSessionSettings settings);
    ~FafServerSession();
    FafServerSession(const FafServerSession&) = delete;
    FafServerSession& operator=(const FafServerSession&) = delete;

    /**
     * Where lines for a log go ("lobby: ..."); never a token or unique_id.
     */
    void SetLog(std::function<void(const char*)> log);
    /**
     * Where the lobby's messages for the game go ("target": "game": HostGame, JoinGame, ConnectToPeer, IceMsg...),
     * on the lobby's thread, instead of TakeMessages. Set before Connect, or while no match runs.
     */
    void SetGameHandler(std::function<void(const JsonNode& message)> handler);
    /**
     * Signs in on a thread of its own; GetState says how it goes.
     */
    void Connect(TokenSource tokens);
    void Disconnect();
    /**
     * Stops the active connection without blocking on DNS/handshake, clears all cached lobby state and queued
     * messages, and resets state to Disconnected. Any superseded worker thread is joined at shutdown.
     */
    void DisconnectAndClear();

    [[nodiscard]] State GetState() const noexcept
    {
      return mState.load();
    }
    [[nodiscard]] std::string Message() const;
    /**
     * True when FAF's lobby signed this session out on purpose (a notice of style "kick" before it closed): the same
     * account signed in elsewhere, or an admin closed it. Connecting again at once would sign the other session out.
     */
    [[nodiscard]] bool Kicked() const noexcept
    {
      return mKicked.load();
    }
    /**
     * The login and id `welcome` named, once signed in.
     */
    [[nodiscard]] std::string Login() const;
    [[nodiscard]] std::string PlayerId() const;
    /**
     * The signed-in session has received its first game list (possibly empty) or individual game.
     */
    [[nodiscard]] bool GameListReady() const noexcept
    {
      return GetState() == State::SignedIn && mGameListReady.load();
    }
    /**
     * The signed-in session has received the lobby's list of all its games: one that isn't in Games() is over.
     */
    [[nodiscard]] bool AllGamesKnown() const noexcept
    {
      return GetState() == State::SignedIn && mAllGamesKnown.load();
    }
    /**
     * Seconds since the last list of games came to this session, -1 before the first: FAF's services send one each.
     */
    [[nodiscard]] double GameListAge() const;
    /**
     * The games the lobby announced and hasn't closed, in no particular order.
     */
    [[nodiscard]] std::vector<FafGame> Games(bool openOnly = false) const;
    /**
     * Game `uid` as the lobby describes it from now on, also after it has closed. The session forgets it with the last
     * owner of the result, which may outlive the session.
     */
    [[nodiscard]] std::shared_ptr<const WatchedGame> Watch(const std::string& uid);
    /**
     * Changes when the open game list could have changed, including on reconnect.
     */
    [[nodiscard]] std::uint64_t OpenGamesRevision() const;
    /**
     * The messages other than the handshake's, `ping` and `game_info`, in the order they came (welcome, notice,
     * player_info, social, game_launch, ...). At most 1000 wait; older ones are dropped.
     */
    [[nodiscard]] std::vector<JsonNode> TakeMessages();
    /**
     * How many messages of each command came, all of them included.
     */
    [[nodiscard]] std::map<std::string, int> Counts() const;

    [[nodiscard]] std::expected<void, std::string> Send(const JsonNode& message);
    [[nodiscard]] std::expected<void, std::string> HostGame(const FafHostRequest& request);
    /**
     * Why FAF refused the last HostGame or JoinGame, when `message` says so; empty for any other message.
     */
    [[nodiscard]] static std::string GameRefusal(const JsonNode& message);
    [[nodiscard]] std::expected<void, std::string> JoinGame(const std::string& uid, const std::string& password = {});
    /**
     * Back into the running game `uid` after this player's connection was lost: the lobby passes that game's messages
     * to and from this session from now on. It answers only when it refuses (RestoreRefusal). Asked once a session: FAF
     * counts the player as in that game from then on, also when the game itself doesn't get back into the match.
     */
    [[nodiscard]] std::expected<void, std::string> RestoreGame(const std::string& uid);
    /**
     * Why FAF refused the last RestoreGame, a sentence for the player; empty for any other message.
     */
    [[nodiscard]] static std::string RestoreRefusal(const JsonNode& message);
    /**
     * The RestoreRefusal another try may get past: FAF counts the player elsewhere.
     */
    static constexpr const char* kRestoreNotReady =
      "FAF counts you in another game or a match search. Leave it, or try again in a moment.";
    /**
     * The game this session was restored to and FAF still counts the player in; empty for none.
     */
    [[nodiscard]] std::string RestoredGame() const;
    /**
     * The player's game ended: FAF takes the player out of the match, and out of a restored one for good.
     */
    void EndGame();

  private:
    struct RunState
    {
      std::atomic<bool> stop{false};
      std::atomic<bool> done{false};
      bool authSent = false; ///< the reader thread's own
      platform::http::WebSocket socket;
      std::thread thread;
    };

    void Run(const std::shared_ptr<RunState>& run, TokenSource tokens);
    void Handle(const std::shared_ptr<RunState>& run, const JsonNode& message, const std::string& token);
    void Fail(const std::shared_ptr<RunState>& run, std::string why, bool preserveFailed = false);
    /**
     * Sends on `run`'s own connection: a retired one's thread never writes to its successor's.
     */
    [[nodiscard]] std::expected<void, std::string>
    SendOn(const std::shared_ptr<RunState>& run, const JsonNode& message);
    void Log(const std::string& line) const;
    void SetMessage(const std::shared_ptr<RunState>& run, std::string text);
    [[nodiscard]] bool IsActive(const std::shared_ptr<RunState>& run) const;
    [[nodiscard]] std::shared_ptr<RunState> CurrentRun() const;
    void ClearStateLocked();
    void RetireRun(std::shared_ptr<RunState> run, std::thread thread);
    void PruneRetiring(bool waitAll);

    FafServerSessionSettings mSettings;
    std::function<void(const char*)> mLog;
    std::mutex mGameHandlerLock;
    std::function<void(const JsonNode&)> mGameHandler;
    std::mutex mRetireLock;
    std::vector<std::shared_ptr<RunState>> mRetiring;
    std::shared_ptr<RunState> mRun; ///< protected by mLock
    std::thread mThread;            ///< active run's thread, moved to RunState on retire
    std::atomic<State> mState{State::Disconnected};
    std::atomic<bool> mKicked{false};
    std::atomic<bool> mGameListReady{false};
    std::atomic<bool> mAllGamesKnown{false};
    std::atomic<double> mListAt{0.0}; ///< when the last list of games came, on the steady clock
    std::string mRestored;            ///< RestoredGame (mLock)
    std::string mLastNotice; ///< the text of the lobby's last notice, the reason it gives before it closes (mLock)
    /**
     * One send at a time: the reader thread answers ping while the caller hosts or joins.
     */
    std::mutex mSendLock;
    mutable std::mutex mLock;
    std::string mMessage;
    std::string mLogin;
    std::string mPlayerId;
    std::map<std::string, FafGame> mGames;
    std::map<std::string, std::weak_ptr<WatchedGame>> mWatched; ///< Watch's, by the game's number (mLock)
    std::uint64_t mOpenGamesRevision = 0;
    double mLobbyEpoch = 0; ///< Unix time at the steady clock's origin, sampled on connect.
    std::vector<JsonNode> mMessages;
    std::map<std::string, int> mCounts;
  };
} // namespace scfa::online
