// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "remote/ContentCheck.h"
#include "remote/FocusAndCameras.h"
#include "remote/SeatRoster.h"
#include "remote/net/GameLinks.h"
#include "remote/net/MeetingFiles.h"
#include "server/AwayTime.h"
#include "server/RoomRelay.h"
#include "server/SeatIntake.h"
#include "server/ViewTail.h"

// Added in our engine implementation, dedicated server (plan WP1.1, WP3.5, WP10.1, WP10.5): the players'
// network. Its own thread takes what arrives on the socket and hands each player's commands to their seat,
// so a slow sim beat delays nobody's connection and a burst of datagrams delays no beat.
//
// A player who hasn't joined when the wait is over, or who stays away past the reconnect window, is
// ejected as a lockstep game would eject them. A game whose seats nobody ever sat in has no reason to run.

namespace moho
{
  class CClientManagerImpl;
}

namespace scfa::remote
{
  class ISeat;
}

namespace scfa::server
{
  struct SServerNetConfig
  {
    remote::net::SEndpoint listen;
    double joinSeconds = 120.0;
    double reconnectSeconds = 60.0;
    /**
     * The player on whose PC this server runs, when it starts a new window after a crash (`--window`): their seat
     * waits for that window however long it loads. The server ends when there is no window any more. 0: none.
     */
    std::int32_t hostUid = 0;
    /**
     * Added in our engine implementation: the server program's rule. `reconnectSeconds` is then the most a player may
     * be away from the match in all (AwayTime.h), and `SetReconnectSeconds` gives the match's own once it launches.
     * Else, and in the lobby, each absence has that time for itself.
     */
    bool absencesAddUp = false;
    /**
     * Views wait for a player who hasn't joined yet; off when nobody's expected, as they'd pile up.
     */
    bool holdViewsForJoin = true;
    /**
     * Plan WP10.7: each player's channel keeps a congestion window (`ChannelConfig::congestionControl`), on by default
     * (`--no-congestion-control`), with a queue target of congestionDelayMs (`ChannelConfig::congestionDelayTargetUs`,
     * `--congestion-delay-ms`; 0: Reno's halving on every loss). Without a window the server fills a slow line to the
     * brim and the player's whole connection waits behind its queue; docs/reference/SWITCHES.md has the bench's
     * numbers.
     */
    bool congestionControl = true;
    double congestionDelayMs = 50.0;
    /**
     * Plan WP10.13: the zstd level each player's reliable stream is compressed at, on the network thread, for a client
     * that offers it (remote/net/StreamCompression.h); 0 sends everything as it is. `srv_ViewCompression`.
     */
    int viewCompression = 0;
    /**
     * Added in our engine implementation (issue #721), for a host of carried players: the beats of view messages kept
     * for a player nobody serves here yet, so one that comes from another host can go on without a whole view
     * (`ResumeViews`). 0: none kept, as a game server.
     */
    std::uint32_t resumeBeats = 0;
    /**
     * Plan WPR.50: in the lobby, a participant heard from for this long counts as away (`TakeLobbyPresence`), well
     * before its channel's own 10 s timeout, so a logical host that is gone is succeeded within 10 s. A client sends
     * a keepalive every quarter second, also while its game thread is busy (loading the lobby screen takes seconds),
     * for up to 30 s of such a stall (`CoverStall`, remote/client/ServerConnect.cpp); a hung client goes quiet after
     * that. 0: only the channel's timeout.
     */
    double lobbyAwaySeconds = 6.0;
    /**
     * Issue #529 (`--link-stats <s>`): every this many seconds, a line per player with its channel's round trip, loss
     * detection (reordering allowance, losses that turned out not to be) and timeouts. 0: none.
     */
    double linkStatsSeconds = 0.0;
    /**
     * Issue #529 (`--reorder-persist <n>`): each player's `ChannelConfig::reorderPersist`.
     */
    std::uint32_t reorderPersist = remote::net::ChannelConfig{}.reorderPersist;
    /**
     * Issue #529 (`--timeout-copy-ms <ms>`): each player's `ChannelConfig::timeoutCopyUs`, in ms; 0: no copies. 20 by
     * default: in the lab's 5-minute games it froze the picture 9 against 122 ms a minute on the worst network and 381
     * against 540 at 8 % loss in runs of 4.
     */
    double timeoutCopyMs = 20.0;
    /**
     * Issue #529 (`--view-repeats <n>`, `--view-repeat-max-kb <kb>`, `--view-repeat-hold-ms <ms>`,
     * `--view-repeat-min-loss <percent>`): each player's `ChannelConfig::reliableRepeats`, `reliableRepeatMaxInFlight`,
     * `reliableRepeatHoldUs` and `reliableRepeatMinLoss`. Each new range of the view stream goes again up to n times
     * while unacked (30 ms after it was sent, then 60 ms later, 120 ...), as native ICE's game channel does, but only
     * while no more than the cap is in flight, for the hold after the channel starts and after each datagram counted
     * lost, and while the recent loss is at least the given share, so a clean link sends no repeats. Defaults 2, 64 KB,
     * 10 s and 1 %: on the bench's lossy networks orders reached the screen 12-54 ms sooner on wifi and 94-317 ms
     * sooner on bad and worse (median) and the picture froze less (the worst network late in a game 512 against 142 ms
     * a minute), at 2.5-3 times the server's bytes to that player while it loses; the typical network late in a game
     * 123 against 105 KB/s. 0 repeats: none.
     */
    std::uint32_t viewRepeats = 2;
    double viewRepeatMaxKb = 64.0;
    double viewRepeatHoldMs = 10000.0;
    double viewRepeatMinLossPercent = 1.0;
    /**
     * Issue #529 (`--view-repeat-max-loss-rise <percent>`, `--view-repeat-stop-ms <ms>`, `--view-repeat-stop-max-ms
     * <ms>`): each player's `ChannelConfig::reliableRepeatMaxLossRise`, `reliableRepeatStopUs` and
     * `reliableRepeatStopMaxUs`. The repeats stop when the share of that player's recent datagrams lost rose by more
     * than the given points above its level while they were on: their bytes overflow the player's downlink (a slow
     * line's router queue), so they make the loss they answer. They stay off for the shortest time, twice as long
     * after each stop soon after they came back, up to the longest. Defaults 20 points, 1 minute and 16 minutes; the
     * bench's numbers are in docs/reference/SWITCHES.md. 0 points: no such limit.
     */
    double viewRepeatMaxLossRisePercent = 20.0;
    double viewRepeatStopMs = 60000.0;
    double viewRepeatStopMaxMs = 960000.0;
    /**
     * Plan WP17.1: the match file's `MatchLobbyControl`: organised (WPR.49's rules) or player-hosted.
     */
    ERoomControl lobbyControl = ERoomControl::Organiser;
    /**
     * Plan WP17.8: the match file's `MatchUiMods`, the UI mods a player may run (empty: none); unset: any. A player who
     * runs another is judged under `MatchContentCheck` (warned, or out of the game), as reported by their game.
     */
    std::optional<std::vector<std::string>> uiModsAllowed;
    /**
     * Issue #802 (`--meeting-folder`): where the game that started this server leaves the players on their way and the
     * STUN servers to ask, and reads the socket's outside addresses (remote/net/MeetingFiles.h), while the lobby is
     * open. UTF-8; empty: none.
     */
    std::string meetingFolder;
  };

  /**
   * Added in our engine implementation: how long a player has been silent, as the others are told. Past 5 s their game
   * opens the Connectivity dialog, which says the game waits for that player; a server's game goes on without them.
   */
  [[nodiscard]] constexpr float QuietToldToOthersMs(
    const std::uint64_t silentUs
  ) noexcept
  {
    constexpr std::uint64_t kDialogOpensPastMs = 5000u;
    const std::uint64_t silentMs = silentUs / 1000u;
    return static_cast<float>(silentMs < kDialogOpensPastMs ? silentMs : kDialogOpensPastMs);
  }

  /**
   * Plan WP10.13: `srv_ViewCompression` (docs/reference/SWITCHES.md), the zstd level of each player's stream; 0 off.
   */
  [[nodiscard]] int ViewCompressionSwitch() noexcept;
  /**
   * `--view-compression <level>` sets it; the level is kept within zstd's (1 to 19) or 0.
   */
  void SetViewCompressionSwitch(int level) noexcept;

  class CServerNet final : private remote::net::CServerLinks::IEvents
  {
  public:
    explicit CServerNet(const SServerNetConfig& config);
    ~CServerNet() override;
    CServerNet(const CServerNet&) = delete;
    CServerNet& operator=(const CServerNet&) = delete;

    void AddSeat(std::int32_t uid, const char* name, const std::string& token, remote::ISeat& seat);

    /**
     * Before `Start`: an address the match knows a player by (`CServerLinks::AllowAddress`).
     */
    void AllowAddress(
      const remote::net::IpAddress& address
    )
    {
      mLinks.AllowAddress(address);
    }

    /**
     * Issue #196: this server goes on with a game another one ran (`--recover`). Every player was in it and loaded the
     * map long ago: each seat counts as lost from the start (the reconnect window applies).
     */
    void PrepareRecovery();
    /**
     * Binds the socket and starts the thread.
     */
    [[nodiscard]] std::expected<void, std::string> Start();
    /**
     * Stops the thread; no seat is touched after this returns.
     */
    void Stop();

    /**
     * A reliable message for a player, in order, from any thread: it waits until they've joined. `fresh`: a view
     * whose lanes are whole (`CViewLanes::RequestFresh`), which a returning player starts from.
     */
    void QueueView(std::int32_t uid, std::vector<std::uint8_t> message, bool fresh = false);
    /**
     * Issue #721: a reliable message for a player's connection `session` (`SSeatState::sessions`) alone, whatever its
     * views wait for. From any thread.
     */
    void QueueForSession(std::int32_t uid, std::uint32_t session, std::vector<std::uint8_t> message);
    /**
     * Bytes sent to all players so far.
     */
    [[nodiscard]] std::uint64_t BytesSent() const noexcept
    {
      return mBytesSent.load(std::memory_order_relaxed);
    }

    /**
     * The newest beat, for the players.
     */
    void NoteBeat(
      std::int32_t beat
    ) noexcept
    {
      mBeat.store(beat, std::memory_order_relaxed);
    }

    /**
     * Where the players' commands wait for the sim's thread.
     */
    [[nodiscard]] CSeatIntake& Intake() noexcept
    {
      return mIntake;
    }

    /**
     * Players gone for good since the last call: nobody needs their views any more.
     */
    [[nodiscard]] std::vector<std::int32_t> TakeGone();
    /**
     * Players back since the last call, who hold no view now: their next one must be fresh (plan WP14.1).
     */
    [[nodiscard]] std::vector<std::int32_t> TakeReturned();

    /**
     * A player who lost the connection (`away`), or came back or left the game since.
     */
    struct SPresence
    {
      std::int32_t uid;
      bool away;
      bool gone = false; // out of the game: no longer away, and not back either
    };
    /**
     * Who went away or stopped being away since the last call, in order.
     */
    [[nodiscard]] std::vector<SPresence> TakePresence();

    /**
     * Plan WP2.13: lobby messages between participants are relayed on the network thread (`CRoomRelay`); one for
     * the server itself (uid 0) waits here. From any thread.
     */
    struct SMatchLobbyMessage
    {
      std::int32_t from = 0;
      std::vector<std::uint8_t> message;
    };
    [[nodiscard]] std::vector<SMatchLobbyMessage> TakeLobbyMessages();
    /**
     * Issue #577: players' save vote messages (`ESeatMessage::SaveVote`), whole, for the main thread. From any thread.
     */
    [[nodiscard]] std::vector<SMatchLobbyMessage> TakeSaveVotes();
    /**
     * Players who ended their game from its menu since the last call (`ESeatMessage::EndingGame`). From any thread.
     */
    [[nodiscard]] std::vector<std::int32_t> TakeEndingGame();
    /**
     * A lobby signal from the server to a participant, in order, once they've joined. From any thread.
     */
    void QueueLobbyFromServer(std::int32_t uid, const std::vector<std::uint8_t>& message);
    /**
     * Plan WP17.2: a lobby message to `uid` in `from`'s name (`CRoomRelay::FrameFrom`), queued like the server's own.
     */
    void QueueLobbyAs(std::int32_t uid, std::int32_t from, const std::vector<std::uint8_t>& message);
    /**
     * Plan WP17.2: a new set of pinned options while the lobby is open; applied on the network thread.
     */
    void RequestPins(SPinnedOptions pinned);
    /**
     * Participants whose channel came up for the first time since the last call, for the lobby's signals.
     */
    [[nodiscard]] std::vector<std::int32_t> TakeLobbyJoined();
    /**
     * Participants out of the game since the last call, for the lobby's signals (the game's views read `TakeGone`).
     */
    [[nodiscard]] std::vector<std::int32_t> TakeLobbyLeft();
    /**
     * Plan WPR.50: while the lobby is open, participants who went quiet (`lobbyAwaySeconds`, or their channel timed
     * out) or were heard again since the last call, in order.
     */
    [[nodiscard]] std::vector<SPresence> TakeLobbyPresence();
    /**
     * How long a player may be away from the match (`reconnectSeconds`), from the options it launches with.
     */
    void SetReconnectSeconds(
      const double seconds
    ) noexcept
    {
      mReconnectSeconds.store(seconds, std::memory_order_relaxed);
    }

    /**
     * At launch (plan WPR.51): the relay takes nothing more. From any thread.
     */
    void CloseLobby() noexcept
    {
      mCloseLobby.store(true, std::memory_order_relaxed);
    }

    /**
     * Plan WP17.2: a seat as the control API reports it, refreshed on the network thread.
     */
    struct SSeatState
    {
      std::int32_t uid = 0;
      std::string name;
      bool joined = false;
      bool loaded = false;
      bool lost = false;
      bool gone = false;
      std::optional<double> returnSeconds; // in the match: what is left of the time its player may be away
      // Issue #720, on a host of carried players: it has a link here and plays from this host's views (not only
      // taking its checks, issue #721).
      bool playsHere = false;
      std::uint32_t sessions = 0; // issue #721: how many times it has connected here
      bool saysLoaded = false; // issue #720: its game said here that it has loaded (`loaded` also counts a recovery's)
      bool checksOnly = false; // issue #721: it plays from another host's views and takes only this host's checks
      bool away = false;       // quiet in the lobby
      std::optional<std::uint32_t> pingMs; // none: not measured yet on its connection, or no connection
      /**
       * Plan WP17.2, WP17.8: the server's verdicts on what the player's game reported ("" until judged): content
       * "same", "differs" or "missing"; UI mods "allowed", "outside" or "missing"; and the UI mods it reported.
       */
      std::string content;
      std::string mods;
      std::vector<std::string> uiMods;
      /**
       * Plan WP12.1: how far its game has loaded: "" before the launch, "loading", "rules" (its content report came, so
       * the rules are loaded), "loaded" (at the start barrier).
       */
      std::string load;
      /**
       * Plan WP17.2: in the lobby, the ready state its own PlayerOptions last set: "yes", "no", or "" before it did.
       */
      std::string ready;
      /**
       * Plan WP17.2: the lobby slot the host's lobby put it in (lobby.lua's slot, not the match's army); 0 before.
       */
      int lobbySlot = 0;
      /**
       * Its country code as the host's lobby shows it (the flag; from the player's own /country), or empty.
       */
      std::string country;
      /**
       * The address it last joined from ("ip:port"), or empty before it joined. For the operator and admins only.
       */
      std::string address;
      /**
       * Plan WP10.7: the sim-speed limit its game last reported (remote/SpeedLimit.h); nothing before it did.
       */
      std::optional<int> speedLimit;
      /**
       * Plan WP11.1: camera updates its game sent (`SetGeomCams`, at most four a second).
       */
      std::uint64_t cameraUpdates = 0;
      /**
       * Plan WP10.7: how far behind its link is: the reliable bytes it hasn't acked, and the beats between the newest
       * view queued and the newest it has acked whole (an estimate: other messages share the stream).
       */
      std::uint64_t backlogBytes = 0;
      std::uint32_t behindBeats = 0;
      double behindSeconds = 0.0; // how long the oldest view it hasn't acked whole has waited
      double silentSeconds = 0.0; // since its channel was last heard (0 before it joined, when lost or gone)
      /**
       * Its link's datagram counts so far (remote/net/NetChannel.h `ChannelStats`): the log says them when the link
       * stalls and moves again, so the two lines tell what got through in between.
       */
      std::uint64_t datagramsSent = 0;
      std::uint64_t datagramsAcked = 0;
      std::uint64_t datagramsLost = 0;
      std::uint64_t datagramsReceived = 0;
    };
    [[nodiscard]] std::vector<SSeatState> Seats();
    /**
     * Plan WP17.2: each verdict made since the last call, as the seat stood then (uid, name and the verdict fields).
     */
    [[nodiscard]] std::vector<SSeatState> TakeJudged();
    /**
     * Plan WP10.7: the lowest sim-speed limit of the seats still in the game (not gone) that reported one, and whose;
     * nothing when none did. As `CClientManagerImpl::GetSimRate` takes the lowest client's. Any thread.
     */
    [[nodiscard]] std::optional<std::pair<int, std::int32_t>> SlowestSpeedLimit();
    /**
     * Plan WP11.1: a player's own army, the focus the server grants their `SetFocusArmy` requests; `FreeFocus` lets
     * them pick any (defeated, with `DefeatedPlayerView = "observe"`). Any thread.
     */
    void SetFocusRule(std::int32_t uid, int ownArmy);
    /**
     * Plan WP8.2: called on the network thread with a player's cameras each time it reports them (WP11.1), for the
     * views' pose order. Any thread; an empty function stops it.
     */
    void SetCameraSink(
      std::function<void(std::int32_t uid, const std::vector<remote::SCameraReport>& cameras)> sink
    )
    {
      const std::scoped_lock lock(mCameraSinkLock);
      mCameraSink = std::move(sink);
    }
    void FreeFocus(std::int32_t uid);
    /**
     * Plan WP17.2: lobby ready states that changed since the last call (uid, ready), in order.
     */
    [[nodiscard]] std::vector<std::pair<std::int32_t, bool>> TakeReadyChanges();
    /**
     * Plan WP17.2: a participant out of the match (the organiser's eject, or a defeat with
     * `DefeatedPlayerView = "disconnect"`), as one who leaves is; done on the network thread.
     */
    bool RequestEject(std::int32_t uid, std::string reason);
    /**
     * Plan WP17.2: the organiser adds an address to the handshake allowlist or takes it off; done on the network
     * thread.
     */
    void RequestAddress(const remote::net::IpAddress& address, bool allow);
    /**
     * Plan WP15.4 (#200): another person takes a seat during the game. The seat keeps its uid; its admission token and
     * name become `token` and `name`, the old player's channel goes.
     */
    bool RequestSubstitute(std::int32_t uid, const std::string& token, std::string name);
    /**
     * Before the launch goes out: a player-hosted game launched for the players who are in, so a seat takes the name,
     * client and command source that launch gives it. Done on the network thread.
     */
    void RequestReseat(std::int32_t uid, std::string name, int clientIndex, std::uint32_t source);
    /**
     * Plan WP17.1: the current logical host (0: none), from the lobby's succession; its ejects go through in a
     * player-hosted lobby.
     */
    void SetLobbyHost(
      const std::int32_t uid
    ) noexcept
    {
      mLobbyHost.store(uid, std::memory_order_relaxed);
    }
    /**
     * Before `Start` (plan WPR.49): the game options the match pins (`CRoomRelay::PinOptions`).
     */
    void PinLobbyOptions(
      SPinnedOptions pinned
    )
    {
      mLobby.PinOptions(std::move(pinned));
    }
    /**
     * Forwarded lobby messages whose pinned options were written back; after `Stop`.
     */
    [[nodiscard]] std::uint64_t LobbyOptionsPinned() const noexcept
    {
      return mLobby.OptionsPinned();
    }

    /**
     * Plan WP2.6: the server's own content, once its rules are loaded, and what the match says to do with a player
     * whose report differs.
     */
    void SetContentCheck(remote::EContentCheck mode, const remote::SContentReport& expected);

    /**
     * What arrived that wasn't a player's, for the console; after `Stop`.
     */
    [[nodiscard]] std::string LinkReport() const;
    /**
     * Plan WP10.13: what each player was sent (datagrams, messages as given, the stream after compression) and the
     * compressor's time on the network thread; after `Stop`. Lines: the whole, then one per player.
     */
    [[nodiscard]] std::vector<std::string> CompressionReport() const;

    /**
     * Lines for the console since the last call.
     */
    [[nodiscard]] std::vector<std::string> TakeNews();
    /**
     * The wait is over and nobody ever joined.
     */
    [[nodiscard]] bool NobodyCame() const noexcept
    {
      return mNobodyCame.load(std::memory_order_relaxed);
    }
    /**
     * Every player who joined is gone for good (left, or didn't come back in time) and nobody else holds a seat: the
     * match has nobody to play it, so the lobby or game ends rather than running on with the AI alone.
     */
    [[nodiscard]] bool EveryoneGone() const noexcept
    {
      return mEveryoneGone.load(std::memory_order_relaxed);
    }

    [[nodiscard]] remote::net::SEndpoint Local() const noexcept
    {
      return mLinks.Local();
    }

  private:
    struct SSeat
    {
      std::string name;
      std::string token;   // its admission token, for a return to the lobby after leaving it (`Reopen`)
      std::string address; // where it last joined from
      std::string country; // its flag as last said in the news
      // Plan WP10.7: the reliable bytes queued to it from the views' path, and where each view's message ended in
      // them (with its beat), oldest first; the views behind the peer's acked prefix are dropped as it moves on.
      std::uint64_t viewBytesQueued = 0;
      struct SViewEnd
      {
        std::uint64_t offset = 0; // where the view's message ends in the views' bytes
        std::uint32_t beat = 0;
        std::uint64_t queuedUs = 0;
      };
      std::deque<SViewEnd> viewEnds;
      std::uint32_t lastViewBeat = 0;
      remote::ISeat* seat = nullptr;
      bool joinedEver = false;
      std::uint32_t sessions = 0;
      bool loaded = false;
      bool saysLoaded = false; // as SSeatState's, on its link now
      bool lost = false;
      bool gone = false;
      /**
       * A returning player has lost the frames the next one is encoded against, so it waits for a fresh one (WP14.1).
       */
      bool viewBroken = false;
      /**
       * All that was queued to it until its game has loaded, for a new window after a crash (not with `resumeBeats`:
       * such a host keeps the game's `beginning`, and its game gives a beat for a player who comes later).
       */
      std::vector<std::vector<std::uint8_t>> untilLoaded;
      /**
       * Issue #721 (`resumeBeats`): the view messages nobody took; a player that just joined and may yet say what it
       * holds (`ResumeViews`); one that wants only the checks (`WatchViews`).
       */
      CViewTail tail;
      /**
       * Issue #720 (`resumeBeats`): every view message until the first beat is played. The game waits for a player who
       * comes then, so no later beat brings it a whole view: it gets these.
       */
      CViewTail beginning;
      bool resumeWait = false;
      std::uint64_t resumeWaitSinceUs = 0;
      bool checksOnly = false;
      std::uint64_t lostAtUs = 0;
      std::uint64_t heardAtUs = 0;    // its channel's last word
      CAwayTime away;                 // from the match, not from its lobby
      bool awayTooLong = false;       // gone for that
      bool playedEver = false;        // this player's game was in the match: the others are told when it falls out
      std::uint64_t lastResyncUs = 0; // its last view sent whole on a `ViewMismatch`
      std::uint64_t bytesSeen = 0;    // its channel's count; a new channel starts again
      bool lobbyAway = false;         // plan WPR.50: quiet in the lobby
      bool reported = false;          // plan WP2.6: its content report came
      remote::SContentReport report;
      bool contentJudged = false;
      bool modsReported = false; // plan WP17.8: its mod report came
      std::vector<remote::SModEntry> mods;
      bool modsJudged = false;
      std::string contentVerdict; // plan WP17.2: as SSeatState's
      std::string modsVerdict;
      std::optional<int> speedLimit;              // plan WP10.7: the last its game reported
      std::vector<remote::SCameraReport> cameras; // plan WP11.1: its cameras, as last reported
      std::uint64_t cameraUpdates = 0;
      std::uint64_t camerasAtUs = 0;
      double cameraTokens = 0.0; // plan WP11.1: the camera updates it may still send now (refilled at eight a second)
      /**
       * Plan WP11.4: its client in the session, as every player's roster lists it.
       */
      int clientIndex = -1;
      std::vector<std::uint8_t> sources;
      bool startSent = false;   // its launch has gone: its game takes rosters and chat from now on
      bool rosterOwed = false;  // the next roster pass sends it the roster, changed or not
      bool substituted = false; // plan WP15.4: another person was given the seat; their first join counts as a return
      remote::CChatBudget chatBudget;
    };

    void Run();
    /**
     * Plan WPR.50: the lobby's view of who is quiet, each pass while it is open.
     */
    void WatchLobbyPresence(std::uint64_t nowUs);
    void NoteLobbyPresence(std::int32_t uid, SSeat& seat, bool away);
    /**
     * Plan WP2.6: once the server's content is known, a seat with a report, or loaded without one.
     */
    void JudgeContent(std::int32_t uid, SSeat& seat);
    /**
     * Plan WP17.8: once the server's content is known and a policy is set, a seat with a mod report, or loaded without
     * one.
     */
    void JudgeMods(std::int32_t uid, SSeat& seat);
    /**
     * The seat's verdicts so far, queued for `TakeJudged`.
     */
    void NoteJudged(std::int32_t uid, const SSeat& seat);
    void Tick(std::uint64_t nowUs);
    /**
     * Whether absences add up now: in the match, with `absencesAddUp`.
     */
    [[nodiscard]] bool CountsAway() const noexcept;
    /**
     * The seats' absences: who has been away for too long is out of the game.
     */
    void WatchAbsences(std::uint64_t nowUs);
    /**
     * The player's game says something that only a game in the match says.
     */
    void NotePlaying(SSeat& seat);
    void Remove(std::int32_t uid, SSeat& seat, const std::string& why);
    /**
     * While the lobby is open, a participant out of it (the host turned them away, or they left) keeps their seat:
     * their channel goes, and they may join again until the lobby closes, as in a lockstep lobby.
     */
    void Reopen(std::int32_t uid, SSeat& seat, const std::string& why);
    /**
     * The player's next view goes whole (`TakeReturned`), at a beat that is asked for if the game stands.
     */
    void SendWholeView(std::int32_t uid);
    /**
     * Issue #720: whether the first beat has been played (`NoteBeat`); until then the game may wait for players.
     */
    [[nodiscard]] bool GameRuns() const noexcept
    {
      return mBeat.load(std::memory_order_relaxed) >= 1;
    }
    /**
     * Issue #720: a player who came before the first beat gets the game from its start; false until it is built.
     */
    [[nodiscard]] bool
    SendBeginning(std::int32_t uid, SSeat& seat, const std::vector<std::vector<std::uint8_t>>& startMessages);
    void LogLinkStats(std::uint64_t nowUs);
    void Say(std::string line);
    void SendViews();
    void SendForSessions();
    void SendLobby();
    /**
     * Plan WP11.4: the roster to every player whose launch has gone, when it changed (ping and quiet time once a
     * second).
     */
    void SendRosters(std::uint64_t nowUs);
    [[nodiscard]] remote::wire::SRoster BuildRoster(std::uint64_t nowUs) const;
    void RelayChat(SSeat& from, const std::vector<std::uint8_t>& message);

    void OnJoined(std::int32_t uid, const remote::net::SEndpoint& from, bool returning) override;
    void OnMessage(std::int32_t uid, const std::vector<std::uint8_t>& message) override;
    void OnLost(std::int32_t uid) override;

    SServerNetConfig mConfig;
    CSeatIntake mIntake;
    remote::net::CServerLinks mLinks;
    std::map<std::int32_t, SSeat> mSeats;
    std::thread mThread;
    std::atomic<bool> mStop{false};
    std::atomic<bool> mNobodyCame{false};
    std::atomic<bool> mEveryoneGone{false};
    std::atomic<std::int32_t> mBeat{-1};
    std::int32_t mBeatSent = -1;
    std::uint64_t mStartUs = 0;
    std::uint64_t mNowUs = 0;
    std::uint64_t mNextLinkStatsUs = 0; // issue #529, `--link-stats`
    bool mJoinWaitOver = false;
    bool mRecovering = false;            // issue #196: PrepareRecovery
    std::vector<std::int32_t> mGone;     // under mNewsLock
    std::vector<std::int32_t> mReturned; // likewise
    std::vector<SPresence> mPresence;    // likewise
    std::vector<SSeatState> mJudged;
    std::vector<std::pair<std::int32_t, bool>> mReadyNews; // plan WP17.2 (`TakeReadyChanges`)          // plan WP17.2:
                                                           // each seat's verdicts as they were made (`TakeJudged`)
    std::uint64_t mBadMessages = 0;
    std::uint64_t mFocusRefused = 0;   // plan WP11.1
    std::uint64_t mCamerasDropped = 0; // plan WP11.1: camera updates past the bucket (eight a second, four at once)
    std::mutex mCameraSinkLock;
    std::function<void(std::int32_t, const std::vector<remote::SCameraReport>&)> mCameraSink; // plan WP8.2
    std::uint64_t mViewMismatches = 0;
    std::uint64_t mThreadCpuNs = 0;    // plan WP10.13: the network thread's CPU time, when it stopped; 0 unknown
    remote::wire::SRoster mRosterSent; // the last sent to everyone, without a local index
    bool mRosterSentEver = false;
    std::uint64_t mRosterSentUs = 0;
    std::uint64_t mRosterCheckedUs = 0;
    std::uint64_t mRostersSent = 0;
    std::uint64_t mChatRelayed = 0;
    std::uint64_t mChatDropped = 0;
    static constexpr double kResyncSeconds = 10.0;
    /**
     * `OnMessage` runs inside the links' pass over their players, so they go once it's over.
     */
    std::vector<std::int32_t> mToUnlink;

    struct SQueuedMessage
    {
      std::vector<std::uint8_t> bytes;
      bool fresh = false;
    };
    std::atomic<std::uint64_t> mBytesSent{0};
    std::mutex mViewLock;
    std::map<std::int32_t, std::vector<SQueuedMessage>> mViewQueue;
    /**
     * Each player's LaunchInfo and GameInfo, in the order queued, to send again on their return.
     */
    std::map<std::int32_t, std::vector<std::vector<std::uint8_t>>> mStartMessages;
    /**
     * Each player's session-table records (`SessionTables`), every one queued: a returning player, whose client may
     * have missed some, gets a reset and all of them again before its whole view (plan WP11 step 4).
     */
    std::map<std::int32_t, std::vector<std::vector<std::uint8_t>>> mTableLogs;
    std::vector<SQueuedMessage> mViewSending;
    struct SForSession
    {
      std::int32_t uid = 0;
      std::uint32_t session = 0;
      std::vector<std::uint8_t> message;
    };
    std::vector<SForSession> mForSessions; // issue #721 (`QueueForSession`), under mViewLock

    std::mutex mNewsLock;
    struct SFocusRule
    {
      int ownArmy = -1;
      bool free = false;
    };
    std::map<std::int32_t, SFocusRule> mFocusRules; // plan WP11.1, under mNewsLock
    std::vector<std::string> mNews;
    std::vector<SSeatState> mSeatStates;                                  // under mNewsLock
    std::vector<std::pair<std::int32_t, std::string>> mEjects;            // likewise: uid, reason
    std::vector<std::pair<remote::net::IpAddress, bool>> mAddressChanges; // likewise: address, allow
    std::optional<SPinnedOptions> mPinsIn;                                // likewise
    struct SSubstitute
    {
      std::int32_t uid;
      std::string token;
      std::string name;
    };
    std::vector<SSubstitute> mSubstitutes; // likewise
    struct SReseat
    {
      std::int32_t uid = 0;
      std::string name;
      int clientIndex = -1;
      std::uint32_t source = 0;
    };
    std::vector<SReseat> mReseats; // likewise
    // On the network thread: participants the host turned away or who left while the lobby is open, whose channel goes
    // at the end of the pass while their seat stays theirs (`Reopen`).
    std::vector<std::int32_t> mToReopen;
    bool mAnyoneJoined = false; // on the network thread: a player's channel came up at least once

    /**
     * Issue #802, on the network thread: the hosting game's file read and its answer written, a few times a second.
     */
    void TickMeeting(std::uint64_t nowUs);
    std::optional<remote::net::CMeetingFolder> mMeeting; // until the lobby closes

    CRoomRelay mLobby;                     // on the network thread
    std::vector<std::uint8_t> mLobbyFrame; // the frame being relayed
    std::atomic<bool> mCloseLobby{false};
    std::atomic<double> mReconnectSeconds{0.0};
    std::atomic<std::int32_t> mLobbyHost{0};
    std::uint64_t mLobbyUndelivered = 0;          // relayed to a participant with no channel
    std::vector<SMatchLobbyMessage> mLobbyIn;     // for the host; under mNewsLock
    std::vector<SMatchLobbyMessage> mSaveVotesIn; // issue #577; under mNewsLock
    std::vector<std::int32_t> mEndingGame;        // players who ended their game (`EndingGame`); under mNewsLock
    std::vector<std::int32_t> mLobbyLeft;         // likewise
    std::vector<std::int32_t> mLobbyJoined;       // likewise
    std::vector<SPresence> mLobbyPresence;        // likewise
    std::vector<SMatchLobbyMessage> mLobbyOut; // from the host, `from` being the participant it's for; under mViewLock

    // Plan WP2.6. Set from any thread under mNewsLock; the network thread takes it over once.
    bool mContentSet = false; // under mNewsLock
    remote::EContentCheck mContentModeIn = remote::EContentCheck::Off;
    remote::SContentReport mContentExpectedIn;
    bool mContentKnown = false; // on the network thread
    remote::EContentCheck mContentMode = remote::EContentCheck::Off;
    remote::SContentReport mContentExpected;
  };
} // namespace scfa::server
