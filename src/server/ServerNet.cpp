// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/PlatformDefines.h"
#include "server/ServerNet.h"
#include "remote/SpeedLimit.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <span>
#include <utility>

#include "moho/console/CConCommand.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/net/MatchLobbyMsg.h"
#include "remote/SaveVoteMessages.h"
#include "remote/ServerClient.h"
#include "remote/net/Datagram.h"
#include "update/Utf8Path.h"

#if SCFA_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <time.h>
#endif

namespace scfa::server
{
  namespace
  {
    /**
     * How long the thread sleeps with nothing arriving: the time a beat's news and a resend can wait.
     */
    constexpr int kWaitMilliseconds = 5;
    /**
     * A stream message: type, 2 bytes of whole size, payload (moho/net/CMessage.h). The intake takes it from here.
     */
    constexpr std::size_t kCommandHeaderBytes = 3;
    /**
     * About a minute of a big game's views: past this a player isn't keeping up, and holds memory for nothing.
     */
    constexpr std::uint64_t kMaxUnackedViewBytes = 16u * 1024u * 1024u;
    /**
     * Plan WPR.50: a participant counted away is heard again once something came this recently (keepalives: 0.25 s).
     */
    constexpr std::uint64_t kHeardAgainUs = 1'000'000u;
    /**
     * Plan WP11.4: how often the roster is looked at, and how often ping and quiet time alone send it again.
     */
    constexpr std::uint64_t kRosterCheckUs = 100'000u;
    constexpr std::uint64_t kRosterTimesUs = 1'000'000u;

    [[nodiscard]] std::string Hex(
      const std::uint64_t value
    )
    {
      static constexpr char kDigits[] = "0123456789abcdef";
      std::string text(16u, '0');
      for (int i = 15; i >= 0; --i) {
        text[static_cast<std::size_t>(i)] = kDigits[(value >> (4u * static_cast<unsigned>(15 - i))) & 0xFu];
      }
      return text;
    }

    [[nodiscard]] std::uint64_t NowUs() noexcept
    {
      return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count()
      );
    }

    /**
     * Plan WP10.13: the calling thread's CPU time, user and system; 0 when the system doesn't say.
     */
    [[nodiscard]] std::uint64_t ThreadCpuNs() noexcept
    {
#if SCFA_PLATFORM_WINDOWS
      FILETIME created{};
      FILETIME exited{};
      FILETIME kernel{};
      FILETIME user{};
      if (::GetThreadTimes(::GetCurrentThread(), &created, &exited, &kernel, &user) == 0) {
        return 0u;
      }
      const auto ticks = [](const FILETIME& time) {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32u) | time.dwLowDateTime;
      };
      return (ticks(kernel) + ticks(user)) * 100u; // 100 ns ticks
#else
      timespec spent{};
      if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &spent) != 0) {
        return 0u;
      }
      return static_cast<std::uint64_t>(spent.tv_sec) * 1'000'000'000u + static_cast<std::uint64_t>(spent.tv_nsec);
#endif
    }

    [[nodiscard]] std::string Megabytes(
      const std::uint64_t bytes
    )
    {
      char text[32];
      std::snprintf(text, sizeof(text), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
      return text;
    }

    [[nodiscard]] std::string Percent(
      const std::uint64_t part,
      const std::uint64_t whole
    )
    {
      char text[32];
      std::snprintf(
        text,
        sizeof(text),
        "%.1f %%",
        whole == 0u ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole)
      );
      return text;
    }

    /**
     * Plan WP10.13 (docs/reference/SWITCHES.md, server): in a 10-minute 8v8 with two remote players, level 3 sent
     * them 30.9 MB of datagrams for 2.9 s more of the network thread's CPU, level 1 32.8 MB for 1.2 s more, off 56.6
     * MB. Level 3: the fewest bytes, and the cost is on the network thread, not the sim's.
     */
    constexpr int kDefaultViewCompression = 3;
    constexpr int kMaxViewCompression = 19;
    std::int32_t srv_ViewCompression = kDefaultViewCompression;
    moho::TConVar<std::int32_t> gTConVar_srv_ViewCompression(
      "srv_ViewCompression",
      "Game server: the zstd level each player's reliable stream (views, Lua sync, tables) is compressed at on the "
      "network thread, for a client that offers it; 0 sends it as it is. Read when the server starts listening.",
      &srv_ViewCompression
    );
  } // namespace

  int ViewCompressionSwitch() noexcept
  {
    return std::clamp(static_cast<int>(srv_ViewCompression), 0, kMaxViewCompression);
  }

  void SetViewCompressionSwitch(
    const int level
  ) noexcept
  {
    srv_ViewCompression = std::clamp(level, 0, kMaxViewCompression);
  }

  CServerNet::CServerNet(
    const SServerNetConfig& config
  )
    : mConfig(config)
    , mLinks([&config] {
      remote::net::ChannelConfig channel;
      channel.congestionControl = config.congestionControl; // plan WP10.7
      channel.congestionDelayTargetUs = static_cast<std::uint64_t>(std::max(0.0, config.congestionDelayMs) * 1000.0);
      channel.reorderPersist = config.reorderPersist;                                                   // issue #529
      channel.timeoutCopyUs = static_cast<std::uint64_t>(std::max(0.0, config.timeoutCopyMs) * 1000.0); // issue #529
      // Issue #529: repeats of the view stream while lossy (--view-repeats).
      channel.reliableRepeats = config.viewRepeats;
      channel.reliableRepeatMaxInFlight = static_cast<std::uint64_t>(std::max(0.0, config.viewRepeatMaxKb) * 1024.0);
      channel.reliableRepeatHoldUs = static_cast<std::uint64_t>(std::max(0.0, config.viewRepeatHoldMs) * 1000.0);
      channel.reliableRepeatMinLoss = std::max(0.0, config.viewRepeatMinLossPercent) / 100.0;
      channel.reliableRepeatMaxLossRise = std::max(0.0, config.viewRepeatMaxLossRisePercent) / 100.0;
      channel.reliableRepeatStopUs = static_cast<std::uint64_t>(std::max(0.0, config.viewRepeatStopMs) * 1000.0);
      channel.reliableRepeatStopMaxUs =
        static_cast<std::uint64_t>(std::max(config.viewRepeatStopMs, config.viewRepeatStopMaxMs) * 1000.0);
      return channel;
    }())
  {
    mReconnectSeconds.store(config.reconnectSeconds, std::memory_order_relaxed);
    mLobby.SetControl(config.lobbyControl);
    mLinks.SetCompression(config.viewCompression); // plan WP10.13
    if (!config.meetingFolder.empty()) {
      mMeeting.emplace(moho::PathFromUtf8(config.meetingFolder));
    }
  }

  CServerNet::~CServerNet()
  {
    Stop();
  }

  void CServerNet::AddSeat(
    const std::int32_t uid,
    const char* const name,
    const std::string& token,
    remote::ISeat& seat
  )
  {
    SSeat& entry = mSeats[uid];
    entry.name = name;
    entry.token = token;
    entry.seat = &seat;
    entry.clientIndex = seat.SeatIndex();
    entry.sources = seat.SeatSources();
    if (entry.sources.size() > remote::wire::SRosterEntry::kMaxSources) {
      entry.sources.resize(remote::wire::SRosterEntry::kMaxSources);
    }
    mIntake.AddSeat(uid, seat);
    mLinks.AddPlayer(uid, remote::net::MakeToken(token));
    mLobby.AddParticipant(uid);
  }

  void CServerNet::PrepareRecovery()
  {
    mRecovering = true;
    mJoinWaitOver = true; // every player was in the game: nobody "never joined"
    mAnyoneJoined = true;
    for (auto& [uid, seat] : mSeats) {
      seat.joinedEver = true;
      seat.loaded = true;
      seat.lost = true;        // until they're back, with the reconnect window from the start
      seat.substituted = true; // their first join here is a return: the view comes whole
      seat.startSent = true;   // their game is past its launch: rosters and chat go to it
      seat.seat->MarkLoaded(); // their game loaded the map long ago and doesn't say so again
    }
    mLobby.Close();
  }

  std::expected<void, std::string> CServerNet::Start()
  {
    if (auto opened = mLinks.Open(mConfig.listen); !opened) {
      return opened;
    }
    mStartUs = NowUs();
    if (mRecovering) {
      for (auto& [uid, seat] : mSeats) {
        seat.lostAtUs = mStartUs;
        seat.away.Lost(mStartUs);
      }
    }
    mThread = std::thread([this] {
      Run();
    });
    return {};
  }

  void CServerNet::Stop()
  {
    mStop.store(true, std::memory_order_relaxed);
    if (mThread.joinable()) {
      mThread.join();
    }
  }

  void CServerNet::TickMeeting(
    const std::uint64_t nowUs
  )
  {
    if (!mMeeting) {
      return;
    }
    if (mCloseLobby.load(std::memory_order_relaxed)) {
      // The game has its players: their channels keep the way open from here on.
      mLinks.SetStunServers({});
      mLinks.SetComingPlayers({});
      mMeeting.reset();
      return;
    }
    mMeeting->Tick(nowUs, mLinks);
  }

  void CServerNet::Run()
  {
    moho::PlaceNetworkThread();
    while (!mStop.load(std::memory_order_relaxed)) {
      mNowUs = NowUs();
      // Time since the start, as a cookie's period counts from 0.
      mLobby.SetHost(mLobbyHost.load(std::memory_order_relaxed));
      {
        const std::scoped_lock lock(mNewsLock);
        if (mPinsIn) {
          mLobby.PinOptions(std::move(*mPinsIn)); // plan WP17.2: the organiser's options from now on
          mPinsIn.reset();
        }
      }
      if (mLobby.Open() && mCloseLobby.load(std::memory_order_relaxed)) {
        mLobby.Close();
        for (auto& [uid, seat] : mSeats) {
          if (seat.lost) {
            seat.lostAtUs = mNowUs; // the match's own time starts with it
            seat.away = {};
            seat.away.Lost(mNowUs);
          }
        }
      }
      TickMeeting(mNowUs);
      mLinks.Pump(mNowUs - mStartUs, *this);
      if (!mContentKnown) {
        {
          const std::scoped_lock lock(mNewsLock);
          mContentKnown = mContentSet;
          mContentMode = mContentModeIn;
          mContentExpected = mContentExpectedIn;
        }
        if (mContentKnown) {
          for (auto& [uid, seat] : mSeats) {
            JudgeContent(uid, seat);
            JudgeMods(uid, seat);
          }
        }
      }
      SendLobby();
      SendViews();
      SendForSessions();
      Tick(mNowUs);
      mLinks.Wait(kWaitMilliseconds);
    }
    mThreadCpuNs = ThreadCpuNs(); // read after `Stop` joins
  }

  namespace
  {
    /**
     * A `View` or `LuaSync` message's beat (the varint after its type); 0 for anything shorter.
     */
    [[nodiscard]] std::uint64_t MessageBeat(
      const std::vector<std::uint8_t>& message
    )
    {
      if (message.size() < 2u) {
        return 0u;
      }
      remote::net::ByteReader reader(message.data() + 1, message.size() - 1u);
      const std::uint64_t beat = reader.Varint();
      return reader.Ok() ? beat : 0u;
    }

    /**
     * Issue #721: how long a player that just joined a host of carried players has to say what it holds.
     */
    constexpr std::uint64_t kResumeWaitUs = 500'000u;
  } // namespace

  void CServerNet::QueueView(
    const std::int32_t uid,
    std::vector<std::uint8_t> message,
    const bool fresh
  )
  {
    const std::scoped_lock lock(mViewLock);
    if (
      !message.empty() &&
      (message[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::GameInfo) ||
       message[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::LaunchInfo) ||
       message[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::ContentNames))
    ) {
      mStartMessages[uid].push_back(message);
    }
    if (!message.empty() && message[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::SessionTables)) {
      mTableLogs[uid].push_back(message);
    }
    mViewQueue[uid].push_back(SQueuedMessage{std::move(message), fresh});
  }

  void CServerNet::QueueForSession(
    const std::int32_t uid,
    const std::uint32_t session,
    std::vector<std::uint8_t> message
  )
  {
    const std::scoped_lock lock(mViewLock);
    mForSessions.push_back(SForSession{uid, session, std::move(message)});
  }

  void CServerNet::SendForSessions()
  {
    std::vector<SForSession> sending;
    {
      const std::scoped_lock lock(mViewLock);
      sending.swap(mForSessions);
    }
    for (const SForSession& queued : sending) {
      const auto found = mSeats.find(queued.uid);
      if (
        found != mSeats.end() && found->second.sessions == queued.session && !found->second.lost && !found->second.gone
      ) {
        (void)mLinks.SendReliable(queued.uid, queued.message.data(), queued.message.size());
      }
    }
  }

  void CServerNet::SendViews()
  {
    for (auto& [uid, seat] : mSeats) {
      if (const remote::net::ChannelStats* const stats = mLinks.StatsOf(uid); stats != nullptr) {
        seat.bytesSeen = stats->bytesSent < seat.bytesSeen ? 0u : seat.bytesSeen;
        mBytesSent.fetch_add(stats->bytesSent - seat.bytesSeen, std::memory_order_relaxed);
        seat.bytesSeen = stats->bytesSent;
      }
      // Before the player has a channel the messages wait, as the first of them make the rest readable.
      if (!seat.joinedEver && !seat.gone && mConfig.holdViewsForJoin) {
        continue;
      }
      mViewSending.clear();
      std::vector<std::vector<std::uint8_t>> startMessages;
      std::vector<std::vector<std::uint8_t>> tableLog;
      {
        const std::scoped_lock lock(mViewLock);
        const auto queue = mViewQueue.find(uid);
        if (queue != mViewQueue.end()) {
          mViewSending.swap(queue->second);
        }
        if (seat.viewBroken) {
          if (const auto info = mStartMessages.find(uid); info != mStartMessages.end()) {
            startMessages = info->second;
          }
          if (const auto log = mTableLogs.find(uid); log != mTableLogs.end()) {
            tableLog = log->second; // with the queue's: they were taken together
          }
        }
      }
      if (!seat.loaded && !seat.gone && mConfig.resumeBeats == 0u) {
        for (const SQueuedMessage& queued : mViewSending) {
          seat.untilLoaded.push_back(queued.bytes);
        }
      }
      if (mConfig.resumeBeats != 0u && !GameRuns()) {
        for (const SQueuedMessage& queued : mViewSending) {
          seat.beginning.Keep(queued.bytes, mConfig.resumeBeats);
        }
        if (seat.resumeWait && mNowUs - seat.resumeWaitSinceUs > kResumeWaitUs && !seat.gone && !seat.lost) {
          if (SendBeginning(uid, seat, startMessages)) {
            continue; // what was queued now is part of it
          }
          seat.resumeWaitSinceUs = 0; // its first view isn't built yet
        }
      } else {
        seat.beginning.Clear();
      }
      if (GameRuns() && seat.resumeWait && mNowUs - seat.resumeWaitSinceUs > kResumeWaitUs) {
        // It said nothing about what it holds: a whole view, as a returning player gets.
        seat.resumeWait = false;
        seat.tail.Clear();
        SendWholeView(uid);
      }
      if (mConfig.resumeBeats != 0u && !seat.gone && (seat.lost || seat.resumeWait || seat.checksOnly)) {
        // Issue #721: nobody takes these views here, but a player coming from another host may go on from them.
        for (SQueuedMessage& queued : mViewSending) {
          if (queued.bytes.empty()) {
            continue;
          }
          const auto kind = static_cast<remote::net::ESeatMessage>(queued.bytes[0]);
          if (seat.checksOnly && !seat.lost && kind == remote::net::ESeatMessage::ViewCheck) {
            (void)mLinks.SendReliable(uid, queued.bytes.data(), queued.bytes.size());
          }
          seat.tail.Keep(std::move(queued.bytes), mConfig.resumeBeats);
        }
        continue;
      }
      if (seat.gone || seat.lost) {
        continue;
      }
      std::size_t first = 0;
      if (seat.viewBroken && !seat.loaded && !startMessages.empty() && !seat.untilLoaded.empty()) {
        // The game stands at its first beat until this player has loaded, so no other view comes. A new window starts
        // from the launch; a game that is still there leaves out the beats it has.
        const std::uint8_t reset[] = {static_cast<std::uint8_t>(remote::net::ESeatMessage::SessionTables), 0u, 1u};
        bool tables = false;
        for (const std::vector<std::uint8_t>& message : seat.untilLoaded) {
          if (!message.empty() && message[0] == reset[0] && !std::exchange(tables, true)) {
            (void)mLinks.SendReliable(uid, reset, sizeof(reset));
          }
          (void)mLinks.SendReliable(uid, message.data(), message.size());
        }
        seat.viewBroken = false;
        seat.viewBytesQueued = 0; // a new channel; its acked prefix starts again
        seat.viewEnds.clear();
        seat.startSent = true;
        seat.rosterOwed = true;
        Say(seat.name + " loads the game again from the launch");
        continue;
      }
      if (seat.viewBroken) {
        // Back from a lost connection: what's encoded against frames it no longer holds goes nowhere, up to a fresh
        // view.
        while (first < mViewSending.size() && !mViewSending[first].fresh) {
          ++first;
        }
        if (first == mViewSending.size()) {
          // Plan WP14.1: no fresh view yet. A `LuaSync` may come ahead of its beat's view when the views' pipeline is
          // late; those wait for the next pass, where the ones older than the fresh view are dropped.
          const std::scoped_lock lock(mViewLock);
          std::vector<SQueuedMessage>& queue = mViewQueue[uid];
          std::vector<SQueuedMessage> kept;
          for (SQueuedMessage& message : mViewSending) {
            if (
              !message.bytes.empty() &&
              message.bytes[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::LuaSync)
            ) {
              kept.push_back(std::move(message));
            }
          }
          queue.insert(queue.begin(), std::make_move_iterator(kept.begin()), std::make_move_iterator(kept.end()));
          continue;
        }
        seat.viewBroken = false;
        for (const std::vector<std::uint8_t>& message : startMessages) {
          (void)mLinks.SendReliable(uid, message.data(), message.size());
        }
        if (!startMessages.empty()) {
          seat.startSent = true;
          seat.rosterOwed = true; // its game starts again: the roster with the rest
        }
        // Plan WP14.1: the fresh view's beat's `LuaSync` (with the UI's state sent again) and later ones may be queued
        // ahead of it when the views' pipeline is late; they aren't deltas, and the client holds a beat's Lua lane
        // until its view comes (`CNetworkSimDriver`'s early lanes), so they go, ahead of the view, as queued.
        const std::uint64_t freshBeat = MessageBeat(mViewSending[first].bytes);
        for (std::size_t i = 0; i < first; ++i) {
          const std::vector<std::uint8_t>& bytes = mViewSending[i].bytes;
          if (
            !bytes.empty() && bytes[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::LuaSync) &&
            MessageBeat(bytes) >= freshBeat
          ) {
            (void)mLinks.SendReliable(uid, bytes.data(), bytes.size());
          }
        }
        // The session tables again from the first record, less those still to go after the fresh view in the queue.
        std::size_t queuedTables = 0;
        for (std::size_t i = first; i < mViewSending.size(); ++i) {
          const std::vector<std::uint8_t>& bytes = mViewSending[i].bytes;
          queuedTables +=
            !bytes.empty() && bytes[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::SessionTables) ? 1u : 0u;
        }
        seat.viewBytesQueued = 0; // plan WP10.7: a new channel; its acked prefix starts again
        seat.viewEnds.clear();
        const std::uint8_t reset[] = {static_cast<std::uint8_t>(remote::net::ESeatMessage::SessionTables), 0u, 1u};
        (void)mLinks.SendReliable(uid, reset, sizeof(reset));
        for (std::size_t i = 0; i + queuedTables < tableLog.size(); ++i) {
          (void)mLinks.SendReliable(uid, tableLog[i].data(), tableLog[i].size());
        }
        Say(seat.name + " has their view again, from beat " + std::to_string(mBeat.load(std::memory_order_relaxed)));
      }
      for (std::size_t i = first; i < mViewSending.size(); ++i) {
        const std::vector<std::uint8_t>& bytes = mViewSending[i].bytes;
        if (seat.tail.HeldAlready(bytes)) {
          continue;
        }
        std::size_t streamBytes = 0;
        (void)mLinks.SendReliable(uid, bytes.data(), bytes.size(), &streamBytes);
        // Plan WP10.7: where this view ends in the stream, to tell how many beats the player's link is behind. As the
        // stream has it, compressed when the player's channel is (plan WP10.13), as the unacked count has it.
        seat.viewBytesQueued += streamBytes;
        if (!bytes.empty() && bytes[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::View)) {
          remote::net::ByteReader reader(bytes.data() + 1, bytes.size() - 1u);
          const auto beat = static_cast<std::uint32_t>(reader.Varint());
          if (reader.Ok()) {
            seat.viewEnds.push_back(SSeat::SViewEnd{seat.viewBytesQueued, beat, mNowUs});
            seat.lastViewBeat = beat;
          }
        }
        if (!bytes.empty() && bytes[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::LaunchInfo)) {
          seat.startSent = true;
          seat.rosterOwed = true;
        }
      }
      if (mLinks.ReliableUnacked(uid) > kMaxUnackedViewBytes) {
        Remove(uid, seat, "can't keep up with the game");
      }
    }
  }

  std::vector<CServerNet::SMatchLobbyMessage> CServerNet::TakeLobbyMessages()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mLobbyIn, {});
  }

  std::vector<CServerNet::SMatchLobbyMessage> CServerNet::TakeSaveVotes()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mSaveVotesIn, {});
  }

  std::vector<std::int32_t> CServerNet::TakeEndingGame()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mEndingGame, {});
  }

  std::vector<std::int32_t> CServerNet::TakeLobbyLeft()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mLobbyLeft, {});
  }

  std::vector<std::int32_t> CServerNet::TakeLobbyJoined()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mLobbyJoined, {});
  }

  std::vector<CServerNet::SPresence> CServerNet::TakeLobbyPresence()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mLobbyPresence, {});
  }

  void CServerNet::NoteLobbyPresence(
    const std::int32_t uid,
    SSeat& seat,
    const bool away
  )
  {
    seat.lobbyAway = away;
    {
      const std::scoped_lock lock(mNewsLock);
      mLobbyPresence.push_back(SPresence{uid, away});
    }
    Say(seat.name + (away ? " has gone quiet in the lobby" : " is heard again in the lobby"));
  }

  void CServerNet::WatchLobbyPresence(
    const std::uint64_t nowUs
  )
  {
    if (!mLobby.Open() || mConfig.lobbyAwaySeconds <= 0.0) {
      return;
    }
    const auto awayUs = static_cast<std::uint64_t>(mConfig.lobbyAwaySeconds * 1e6);
    for (auto& [uid, seat] : mSeats) {
      if (!seat.joinedEver || seat.gone || seat.lost) {
        continue; // a lost channel counts as away already (`OnLost`)
      }
      const std::uint64_t silentUs = mLinks.SilentUs(uid, nowUs - mStartUs);
      if (!seat.lobbyAway && silentUs >= awayUs) {
        NoteLobbyPresence(uid, seat, true);
      } else if (seat.lobbyAway && silentUs < kHeardAgainUs) {
        NoteLobbyPresence(uid, seat, false);
      }
    }
  }

  void CServerNet::SetContentCheck(
    const remote::EContentCheck mode,
    const remote::SContentReport& expected
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mContentSet = true;
    mContentModeIn = mode;
    mContentExpectedIn = expected;
  }

  void CServerNet::JudgeContent(
    const std::int32_t uid,
    SSeat& seat
  )
  {
    if (!mContentKnown || mContentMode == remote::EContentCheck::Off || seat.gone || seat.contentJudged) {
      return;
    }
    if (!seat.reported && !seat.loaded) {
      return; // nothing to judge yet
    }
    seat.contentJudged = true;
    const remote::EContentVerdict verdict =
      remote::JudgeContent(mContentExpected, seat.reported ? &seat.report : nullptr);
    seat.contentVerdict = verdict == remote::EContentVerdict::Same
      ? "same"
      : (verdict == remote::EContentVerdict::Differs ? "differs" : "missing");
    NoteJudged(uid, seat);
    if (verdict == remote::EContentVerdict::Same) {
      Say(seat.name + "'s game content is the server's");
      return;
    }
    const std::string what = verdict == remote::EContentVerdict::Missing
      ? std::string("loaded without reporting its game content")
      : "its game content isn't the server's (blueprints " + Hex(seat.report.blueprints) + ", mods " +
        Hex(seat.report.mods) + "; the server's " + Hex(mContentExpected.blueprints) + ", " +
        Hex(mContentExpected.mods) + ")";
    if (remote::RefusesPlayer(mContentMode, verdict)) {
      Remove(uid, seat, what);
    } else {
      Say(seat.name + ": " + what + "; the match only warns");
    }
  }

  void CServerNet::JudgeMods(
    const std::int32_t uid,
    SSeat& seat
  )
  {
    if (
      !mConfig.uiModsAllowed || !mContentKnown || mContentMode == remote::EContentCheck::Off || seat.gone ||
      seat.modsJudged
    ) {
      return;
    }
    if (!seat.modsReported && !seat.loaded) {
      return; // nothing to judge yet
    }
    seat.modsJudged = true;
    std::string what;
    const std::vector<std::string> outside =
      seat.modsReported ? remote::UiModsOutside(seat.mods, *mConfig.uiModsAllowed) : std::vector<std::string>{};
    seat.modsVerdict = !seat.modsReported ? "missing" : (outside.empty() ? "allowed" : "outside");
    NoteJudged(uid, seat);
    if (!seat.modsReported) {
      what = "loaded without reporting its mods";
    } else if (!outside.empty()) {
      what = "runs UI mods the match doesn't allow:";
      for (const std::string& mod : outside) {
        what += " " + mod;
      }
    } else {
      const auto ui = std::count_if(seat.mods.begin(), seat.mods.end(), [](const remote::SModEntry& mod) {
        return mod.ui;
      });
      Say(seat.name + "'s UI mods are the match's to allow (" + std::to_string(ui) + ")");
      return;
    }
    if (mContentMode == remote::EContentCheck::Refuse) {
      Remove(uid, seat, what);
    } else {
      Say(seat.name + ": " + what + "; the match only warns");
    }
  }

  void CServerNet::QueueLobbyFromServer(
    const std::int32_t uid,
    const std::vector<std::uint8_t>& message
  )
  {
    const std::scoped_lock lock(mViewLock);
    mLobbyOut.push_back(SMatchLobbyMessage{uid, CRoomRelay::FrameFromServer(message)});
  }

  void CServerNet::QueueLobbyAs(
    const std::int32_t uid,
    const std::int32_t from,
    const std::vector<std::uint8_t>& message
  )
  {
    const std::scoped_lock lock(mViewLock);
    mLobbyOut.push_back(SMatchLobbyMessage{uid, CRoomRelay::FrameFrom(from, message)});
  }

  bool CServerNet::RequestSubstitute(
    const std::int32_t uid,
    const std::string& token,
    std::string name
  )
  {
    const std::scoped_lock lock(mNewsLock);
    const bool known = std::any_of(mSeatStates.begin(), mSeatStates.end(), [uid](const SSeatState& seat) {
      return seat.uid == uid && !seat.gone;
    });
    if (known) {
      mSubstitutes.push_back(SSubstitute{uid, token, std::move(name)});
    }
    return known;
  }

  void CServerNet::RequestReseat(
    const std::int32_t uid,
    std::string name,
    const int clientIndex,
    const std::uint32_t source
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mReseats.push_back(SReseat{uid, std::move(name), clientIndex, source});
  }

  void CServerNet::RequestPins(
    SPinnedOptions pinned
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mPinsIn = std::move(pinned);
  }

  void CServerNet::SendLobby()
  {
    std::vector<SMatchLobbyMessage> sending;
    {
      const std::scoped_lock lock(mViewLock);
      sending.swap(mLobbyOut);
    }
    std::vector<SMatchLobbyMessage> waiting;
    for (SMatchLobbyMessage& frame : sending) {
      const auto found = mSeats.find(frame.from);
      if (found == mSeats.end() || found->second.gone) {
        continue;
      }
      // Before the participant's first join there's no channel: the frame waits, in order with the rest.
      if (!found->second.joinedEver || !waiting.empty()) {
        waiting.push_back(std::move(frame));
        continue;
      }
      (void)mLinks.SendReliable(frame.from, frame.message.data(), frame.message.size());
    }
    if (!waiting.empty()) {
      const std::scoped_lock lock(mViewLock);
      mLobbyOut.insert(
        mLobbyOut.begin(), std::make_move_iterator(waiting.begin()), std::make_move_iterator(waiting.end())
      );
    }
  }

  std::vector<CServerNet::SSeatState> CServerNet::Seats()
  {
    const std::scoped_lock lock(mNewsLock);
    return mSeatStates;
  }

  bool CServerNet::RequestEject(
    const std::int32_t uid,
    std::string reason
  )
  {
    const std::scoped_lock lock(mNewsLock);
    const bool known = std::any_of(mSeatStates.begin(), mSeatStates.end(), [uid](const SSeatState& seat) {
      return seat.uid == uid && !seat.gone;
    });
    if (known) {
      mEjects.emplace_back(uid, std::move(reason));
    }
    return known;
  }

  void CServerNet::RequestAddress(
    const remote::net::IpAddress& address,
    const bool allow
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mAddressChanges.emplace_back(address, allow);
  }

  void CServerNet::Tick(
    const std::uint64_t nowUs
  )
  {
    WatchLobbyPresence(nowUs);
    LogLinkStats(nowUs);

    // Plan WP17.2: the organiser's ejects and allowlist changes, and the seats as the control API reports them.
    std::vector<std::pair<std::int32_t, std::string>> ejects;
    std::vector<std::pair<remote::net::IpAddress, bool>> addresses;
    std::vector<SSubstitute> substitutes;
    std::vector<SReseat> reseats;
    {
      const std::scoped_lock lock(mNewsLock);
      ejects.swap(mEjects);
      addresses.swap(mAddressChanges);
      substitutes.swap(mSubstitutes);
      reseats.swap(mReseats);
    }
    for (SReseat& reseat : reseats) {
      const auto found = mSeats.find(reseat.uid);
      if (found == mSeats.end()) {
        continue;
      }
      SSeat& seat = found->second;
      seat.name = std::move(reseat.name);
      seat.clientIndex = reseat.clientIndex;
      seat.sources.assign(1u, static_cast<std::uint8_t>(reseat.source));
      seat.rosterOwed = true;
    }
    for (SSubstitute& substitute : substitutes) {
      const auto found = mSeats.find(substitute.uid);
      if (found == mSeats.end() || found->second.gone) {
        continue;
      }
      SSeat& seat = found->second;
      // The old channel goes with the old token; the seat waits for its new player as for one who lost the connection.
      mLinks.RemovePlayer(substitute.uid);
      mLinks.AddPlayer(substitute.uid, remote::net::MakeToken(substitute.token));
      seat.token = substitute.token;
      const std::string before = seat.name;
      seat.name = std::move(substitute.name);
      seat.lost = true;
      seat.lostAtUs = nowUs;
      seat.away = {}; // another player, whose time is their own
      seat.playedEver = false;
      seat.away.Lost(nowUs);
      seat.substituted = true; // its next join is a return: launch info, game info and a whole view then (OnJoined)
      seat.rosterOwed = true;
      {
        const std::scoped_lock lock(mNewsLock);
        mPresence.push_back(SPresence{substitute.uid, true});
      }
      Say(
        seat.name + " takes " + before + "'s seat (uid " + std::to_string(substitute.uid) +
        "): " + std::to_string(static_cast<int>(mReconnectSeconds.load(std::memory_order_relaxed))) + " s to join"
      );
    }
    for (const auto& [address, allow] : addresses) {
      if (allow) {
        mLinks.AllowAddress(address);
      } else {
        mLinks.DisallowAddress(address);
      }
    }
    for (const auto& [uid, reason] : ejects) {
      if (const auto found = mSeats.find(uid); found != mSeats.end() && !found->second.gone) {
        Remove(uid, found->second, reason);
      }
    }
    std::vector<SSeatState> states;
    states.reserve(mSeats.size());
    for (auto& [uid, seat] : mSeats) {
      SSeatState state;
      state.uid = uid;
      state.name = seat.name;
      state.joined = seat.joinedEver;
      state.loaded = seat.loaded;
      state.lost = seat.lost;
      state.gone = seat.gone;
      if (seat.awayTooLong) {
        state.returnSeconds = 0.0;
      } else if (CountsAway() && seat.joinedEver && !seat.gone && uid != mConfig.hostUid) {
        // A game that just stopped answering may be lost: its silence counts before the channel gives up.
        const std::uint64_t silentUs = seat.away.Away() || nowUs < seat.heardAtUs ? 0u : nowUs - seat.heardAtUs;
        state.returnSeconds = std::max(
          0.0,
          seat.away.LeftSeconds(mReconnectSeconds.load(std::memory_order_relaxed), nowUs) -
            static_cast<double>(silentUs) * 1e-6
        );
      }
      state.playsHere = seat.joinedEver && !seat.lost && !seat.gone && !seat.checksOnly && !seat.resumeWait;
      state.sessions = seat.sessions;
      state.saysLoaded = seat.saysLoaded;
      state.checksOnly = seat.checksOnly && !seat.lost;
      state.away = seat.lobbyAway;
      state.content = seat.contentVerdict;
      if (const std::optional<bool> ready = mLobby.ReadyOf(uid); ready) {
        state.ready = *ready ? "yes" : "no";
      }
      state.lobbySlot = mLobby.LobbySlotOf(uid);
      state.country = mLobby.CountryOf(uid);
      if (state.country != seat.country) {
        seat.country = state.country;
        Say(seat.name + "'s flag in the lobby: " + (state.country.empty() ? std::string("none") : state.country));
      }
      state.address = seat.address;
      // A host of carried players (issue #721) counts the ones it serves: a player whose link is down here, or who
      // takes only this host's checks, may play from another host, and that host reports its limit.
      const bool elsewhere = mConfig.resumeBeats != 0u && (seat.lost || seat.checksOnly || seat.resumeWait);
      state.speedLimit = seat.gone || elsewhere ? std::nullopt : seat.speedLimit;
      state.cameraUpdates = seat.cameraUpdates;
      // Plan WP10.7: the views the peer has acked whole leave the list; the oldest left is the first it lacks.
      state.backlogBytes = seat.gone ? 0u : mLinks.ReliableUnacked(uid);
      const std::uint64_t acked =
        seat.viewBytesQueued > state.backlogBytes ? seat.viewBytesQueued - state.backlogBytes : 0u;
      while (!seat.viewEnds.empty() && seat.viewEnds.front().offset <= acked) {
        seat.viewEnds.pop_front();
      }
      state.behindBeats = seat.gone || seat.viewEnds.empty() ? 0u : seat.lastViewBeat - seat.viewEnds.front().beat + 1u;
      state.behindSeconds = seat.gone || seat.viewEnds.empty() || mNowUs < seat.viewEnds.front().queuedUs
        ? 0.0
        : static_cast<double>(mNowUs - seat.viewEnds.front().queuedUs) * 1e-6;
      state.silentSeconds = seat.joinedEver && !seat.gone && !seat.lost && mNowUs >= mStartUs
        ? static_cast<double>(mLinks.SilentUs(uid, mNowUs - mStartUs)) * 1e-6
        : 0.0;
      state.load =
        seat.loaded ? "loaded" : (seat.reported ? "rules" : (mContentKnown && seat.joinedEver ? "loading" : ""));
      state.mods = seat.modsVerdict;
      for (const remote::SModEntry& mod : seat.mods) {
        if (mod.ui) {
          state.uiMods.push_back(mod.uid);
        }
      }
      if (const remote::net::ChannelStats* const stats = mLinks.StatsOf(uid); stats != nullptr && !seat.gone) {
        if (const std::optional<remote::net::SRoundTrip> measured = stats->RoundTrip()) {
          state.pingMs = static_cast<std::uint32_t>(measured->smoothedUs / 1000u);
        }
        state.datagramsSent = stats->datagramsSent;
        state.datagramsAcked = stats->datagramsAcked;
        state.datagramsLost = stats->datagramsLost;
        state.datagramsReceived = stats->datagramsReceived;
      }
      states.push_back(std::move(state));
    }
    {
      const std::vector<std::pair<std::int32_t, bool>> readyChanges = mLobby.TakeReadyChanges();
      const std::scoped_lock lock(mNewsLock);
      mSeatStates.swap(states);
      mReadyNews.insert(mReadyNews.end(), readyChanges.begin(), readyChanges.end());
    }

    if (const std::int32_t beat = mBeat.load(std::memory_order_relaxed); beat != mBeatSent) {
      mBeatSent = beat;
      std::vector<std::uint8_t> message;
      remote::net::ByteWriter writer(message);
      writer.Byte(static_cast<std::uint8_t>(remote::net::ESeatMessage::Beat));
      writer.Varint(static_cast<std::uint64_t>(beat));
      mLinks.SendUnreliableToAll(message.data(), message.size());
    }

    WatchAbsences(nowUs);

    for (const std::int32_t uid : mToUnlink) {
      mLinks.RemovePlayer(uid);
    }
    mToUnlink.clear();
    // Their old channel goes; the same token lets them in again with a new one.
    for (const std::int32_t uid : mToReopen) {
      if (const auto found = mSeats.find(uid); found != mSeats.end() && !found->second.gone) {
        mLinks.RemovePlayer(uid);
        mLinks.AddPlayer(uid, remote::net::MakeToken(found->second.token));
      }
    }
    mToReopen.clear();

    SendRosters(nowUs);

    if (!mJoinWaitOver && nowUs - mStartUs >= static_cast<std::uint64_t>(mConfig.joinSeconds * 1e6)) {
      mJoinWaitOver = true;
      for (auto& [uid, seat] : mSeats) {
        if (!seat.gone && !seat.joinedEver) {
          Remove(uid, seat, "never joined");
        }
      }
      // Anyone who joined at all, also one who left the lobby since (`Reopen` counts them as not joined).
      if (!mAnyoneJoined && !mSeats.empty()) {
        mNobodyCame.store(true, std::memory_order_relaxed);
      }
    }
    if (!mSeats.empty() && !mEveryoneGone.load(std::memory_order_relaxed)) {
      bool allGone = true;
      for (const auto& [uid, seat] : mSeats) {
        // A seat nobody took doesn't keep it going: a lobby's seats wait as long as it is open (--join-seconds), so
        // a host who left a lobby nobody else joined would otherwise hold the server until the lobby's time ran out.
        // One who left the lobby counts as gone until they join again.
        allGone = allGone && (seat.gone || !seat.joinedEver);
      }
      if (mAnyoneJoined && allGone) {
        mEveryoneGone.store(true, std::memory_order_relaxed);
      }
    }
  }

  remote::wire::SRoster CServerNet::BuildRoster(
    const std::uint64_t nowUs
  ) const
  {
    // The players' seats; the server's own client is no player and isn't listed.
    remote::wire::SRoster roster{};
    for (const auto& [uid, seat] : mSeats) {
      if (seat.clientIndex < 0 || static_cast<std::size_t>(seat.clientIndex) >= remote::wire::SRoster::kMaxEntries) {
        continue;
      }
      remote::wire::SRosterEntry entry{};
      entry.index = static_cast<std::uint8_t>(seat.clientIndex);
      entry.name = seat.name.size() > remote::wire::SRosterEntry::kMaxNameBytes
        ? seat.name.substr(0, remote::wire::SRosterEntry::kMaxNameBytes)
        : seat.name;
      entry.ownerId = uid;
      entry.sources = seat.sources;
      if (seat.lost) {
        entry.quiet = QuietToldToOthersMs(nowUs - seat.lostAtUs);
      } else if (seat.joinedEver && !seat.gone) {
        if (const remote::net::ChannelStats* const stats = mLinks.StatsOf(uid); stats != nullptr) {
          entry.ping = remote::RosterPing(*stats);
        }
        entry.quiet = QuietToldToOthersMs(mLinks.SilentUs(uid, nowUs - mStartUs));
      }
      entry.connected = !seat.gone;
      if (!seat.gone && seat.playedEver && (seat.lost || seat.away.OnTheWayBack())) {
        entry.away = seat.lost ? remote::wire::SRosterEntry::EAway::Lost : remote::wire::SRosterEntry::EAway::Returning;
        const double limit = mReconnectSeconds.load(std::memory_order_relaxed);
        const double left = CountsAway() ? seat.away.LeftSeconds(limit, nowUs)
                                         : limit - static_cast<double>(nowUs - seat.lostAtUs) * 1e-6;
        // The seat of the host, whose new window this server starts, waits without a limit: no time is told.
        entry.awaySeconds = uid == mConfig.hostUid ? 0u : static_cast<std::uint32_t>(std::clamp(left, 0.0, 86400.0));
      }
      // Issue #797 follow-up: how long the oldest view it hasn't confirmed has waited, as `Seats` says, in whole
      // milliseconds: every player's network stats show whose link lags or stalls.
      if (!seat.gone && !seat.lost) {
        const std::uint64_t backlog = mLinks.ReliableUnacked(uid);
        const std::uint64_t acked = seat.viewBytesQueued > backlog ? seat.viewBytesQueued - backlog : 0u;
        for (const SSeat::SViewEnd& end : seat.viewEnds) {
          if (end.offset > acked) {
            if (mNowUs >= end.queuedUs) {
              entry.behind = static_cast<float>((mNowUs - end.queuedUs) / 1000u) / 1000.0f;
            }
            break;
          }
        }
      }
      roster.entries.push_back(std::move(entry));
    }
    std::sort(roster.entries.begin(), roster.entries.end(), [](const auto& a, const auto& b) {
      return a.index < b.index;
    });
    // Issue #190: a seat out of the game (it left, or the server let it go) is ejected by every seat still in it. When
    // a lockstep peer's connection ends, each client ejects it and tells the others (`CClientBase::Process`,
    // `LOBMSG_ConnLost*`), so FAF's Connectivity dialog, open for a client that isn't connected while its `ejectedBy`
    // differs from the clients still connected, doesn't open for a player who left.
    std::vector<std::uint8_t> stillIn;
    for (const remote::wire::SRosterEntry& entry : roster.entries) {
      if (entry.connected) {
        stillIn.push_back(entry.index);
      }
    }
    for (remote::wire::SRosterEntry& entry : roster.entries) {
      if (!entry.connected) {
        entry.ejectedBy = stillIn;
      }
    }
    return roster;
  }

  void CServerNet::SendRosters(
    const std::uint64_t nowUs
  )
  {
    bool owed = false;
    for (const auto& [uid, seat] : mSeats) {
      owed = owed || (seat.rosterOwed && seat.startSent && !seat.gone && !seat.lost);
    }
    if (!owed && nowUs - mRosterCheckedUs < kRosterCheckUs) {
      return;
    }
    mRosterCheckedUs = nowUs;
    remote::wire::SRoster roster = BuildRoster(nowUs);
    const bool changed = !mRosterSentEver || !remote::SameBesidesTimes(roster, mRosterSent);
    const bool timesDue = mRosterSentEver && nowUs - mRosterSentUs >= kRosterTimesUs && !(roster == mRosterSent);
    const bool everyone = changed || timesDue;
    if (!everyone && !owed) {
      return;
    }
    bool anySent = false;
    for (auto& [uid, seat] : mSeats) {
      if (!seat.startSent || seat.gone || seat.lost || (!everyone && !seat.rosterOwed)) {
        continue;
      }
      roster.localIndex = seat.clientIndex;
      const std::vector<std::uint8_t> message = remote::EncodeRosterMessage(roster);
      if (mLinks.SendReliable(uid, message.data(), message.size())) {
        ++mRostersSent;
        seat.rosterOwed = false;
        anySent = true;
      }
    }
    if (everyone && anySent) {
      roster.localIndex = -1;
      mRosterSent = std::move(roster);
      mRosterSentEver = true;
      mRosterSentUs = nowUs;
    }
  }

  void CServerNet::RelayChat(
    SSeat& from,
    const std::vector<std::uint8_t>& message
  )
  {
    int to = 0;
    std::span<const std::uint8_t> payload;
    if (!remote::DecodeChatMessage(message, to, payload)) {
      ++mBadMessages;
      return;
    }
    if (!from.startSent || !from.chatBudget.Take(mNowUs)) {
      ++mChatDropped;
      return;
    }
    for (auto& [uid, seat] : mSeats) {
      if (seat.clientIndex != to) {
        continue;
      }
      if (seat.gone || seat.lost || !seat.startSent) {
        break;
      }
      // The sender as the server knows it: no player names whom a line seems to come from.
      const std::vector<std::uint8_t> relayed = remote::EncodeChatMessage(from.clientIndex, payload);
      if (mLinks.SendReliable(uid, relayed.data(), relayed.size())) {
        ++mChatRelayed;
        return;
      }
      break;
    }
    ++mChatDropped;
  }

  bool CServerNet::CountsAway() const noexcept
  {
    return mConfig.absencesAddUp && !mLobby.Open();
  }

  void CServerNet::WatchAbsences(
    const std::uint64_t nowUs
  )
  {
    constexpr std::uint64_t kStillReportsUs = 5'000'000u;
    const double limit = mReconnectSeconds.load(std::memory_order_relaxed);
    for (auto& [uid, seat] : mSeats) {
      if (seat.gone || (!seat.joinedEver && !seat.lost)) {
        continue;
      }
      if (!seat.lost) {
        const std::uint64_t silentUs = mLinks.SilentUs(uid, nowUs - mStartUs);
        seat.heardAtUs = nowUs > silentUs ? nowUs - silentUs : 0u;
      }
      if (uid == mConfig.hostUid) {
        continue; // the server on their PC starts their new window itself, and ends without one
      }
      if (CountsAway()) {
        if (seat.away.RanOut(limit, nowUs, nowUs - seat.heardAtUs < kStillReportsUs)) {
          seat.awayTooLong = true;
          Remove(uid, seat, "was away for longer than the match allows");
        }
      } else if (seat.lost && static_cast<double>(nowUs - seat.lostAtUs) * 1e-6 >= limit) {
        Remove(uid, seat, "didn't come back in time");
      }
    }
  }

  void CServerNet::NotePlaying(
    SSeat& seat
  )
  {
    seat.playedEver = seat.playedEver || !mLobby.Open();
    if (!seat.away.Away()) {
      return;
    }
    seat.away.Playing(mNowUs);
    if (CountsAway()) {
      const double left = seat.away.LeftSeconds(mReconnectSeconds.load(std::memory_order_relaxed), mNowUs);
      Say(
        seat.name + " plays again: away for " + std::to_string(seat.away.UsedUs(mNowUs) / 1'000'000u) + " s so far, " +
        std::to_string(static_cast<int>(left)) + " s left"
      );
    }
  }

  void CServerNet::Remove(
    const std::int32_t uid,
    SSeat& seat,
    const std::string& why
  )
  {
    seat.gone = true;
    seat.lost = false;
    mLobby.RemoveParticipant(uid);
    seat.seat->LeaveGame();
    mIntake.Forget(uid);
    mToUnlink.push_back(uid);
    {
      const std::scoped_lock lock(mNewsLock);
      mGone.push_back(uid);
      mLobbyLeft.push_back(uid);
      mPresence.push_back(SPresence{uid, false, true});
    }
    Say(seat.name + " is out of the game: " + why);
  }

  void CServerNet::Reopen(
    const std::int32_t uid,
    SSeat& seat,
    const std::string& why
  )
  {
    // As if they had not joined yet: their next join is a first one, which the lobby's signals hear (`OnJoined`).
    seat.joinedEver = false;
    seat.lost = false;
    seat.lobbyAway = false;
    seat.address.clear();
    mLobby.RemoveParticipant(uid);
    mToReopen.push_back(uid);
    {
      const std::scoped_lock lock(mNewsLock);
      mLobbyLeft.push_back(uid);
    }
    Say(seat.name + " is out of the lobby: " + why + "; their seat stays theirs while the lobby is open");
  }

  void CServerNet::LogLinkStats(
    const std::uint64_t nowUs
  )
  {
    if (mConfig.linkStatsSeconds <= 0.0) {
      return;
    }
    if (mNextLinkStatsUs == 0u) {
      mNextLinkStatsUs = nowUs + static_cast<std::uint64_t>(mConfig.linkStatsSeconds * 1e6);
      return;
    }
    if (nowUs < mNextLinkStatsUs) {
      return;
    }
    mNextLinkStatsUs = nowUs + static_cast<std::uint64_t>(mConfig.linkStatsSeconds * 1e6);
    for (const auto& [uid, seat] : mSeats) {
      const remote::net::ChannelStats* const stats = mLinks.StatsOf(uid);
      if (stats == nullptr) {
        continue;
      }
      const std::optional<remote::net::SRoundTrip> measured = stats->RoundTrip();
      const remote::net::SRoundTrip roundTrip = measured.value_or(remote::net::SRoundTrip{});
      char line[768];
      std::snprintf(
        line,
        sizeof(line),
        "link %d: rtt %.1f var %.1f min %.1f ms, sent %llu (reliable %llu, unreliable only %llu, ack only %llu, "
        "keepalive %llu) lost %llu (spurious %llu), reorder allowance %u datagrams "
        "%u/8 rtt (reset %llu times), timeouts %llu backoff %u, resent %llu copied %llu repeated %llu bytes, repeats "
        "stopped by their own loss %llu times (%llu of them back at once, the loss the link's own); congestion window "
        "%.1f KB, base rtt %.1f ms, cut %llu times for a loss and %llu for the queue, %llu drains%s",
        uid,
        static_cast<double>(roundTrip.smoothedUs) / 1000.0,
        static_cast<double>(measured ? stats->rttVarUs : 0u) / 1000.0,
        static_cast<double>(roundTrip.lowestUs) / 1000.0,
        static_cast<unsigned long long>(stats->datagramsSent),
        static_cast<unsigned long long>(stats->reliableDatagramsSent),
        static_cast<unsigned long long>(stats->unreliableOnlySent),
        static_cast<unsigned long long>(stats->ackOnlySent),
        static_cast<unsigned long long>(stats->keepalivesSent),
        static_cast<unsigned long long>(stats->datagramsLost),
        static_cast<unsigned long long>(stats->spuriousLosses),
        static_cast<unsigned>(stats->reorderThreshold),
        static_cast<unsigned>(stats->reorderTimeEighths),
        static_cast<unsigned long long>(stats->reorderResets),
        static_cast<unsigned long long>(stats->rtoTimeouts),
        static_cast<unsigned>(stats->rtoBackoff),
        static_cast<unsigned long long>(stats->reliableBytesResent),
        static_cast<unsigned long long>(stats->reliableBytesCopied),
        static_cast<unsigned long long>(stats->reliableBytesRepeated),
        static_cast<unsigned long long>(stats->reliableRepeatLossStops),
        static_cast<unsigned long long>(stats->reliableRepeatLossResumes),
        static_cast<double>(stats->congestionWindow) / 1024.0,
        static_cast<double>(stats->rttBaseUs) / 1000.0,
        static_cast<unsigned long long>(stats->congestionCuts),
        static_cast<unsigned long long>(stats->congestionDelayCuts),
        static_cast<unsigned long long>(stats->congestionDrains),
        measured ? "" : "; no round trip measured yet"
      );
      Say(line);
    }
  }

  void CServerNet::Say(
    std::string line
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mNews.push_back(std::move(line));
  }

  std::vector<std::int32_t> CServerNet::TakeGone()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mGone, {});
  }

  std::string CServerNet::LinkReport() const
  {
    const remote::net::SGameLinkStats& stats = mLinks.Stats();
    return "network: " + std::to_string(stats.datagramsIn) +
      " datagrams in; dropped: " + std::to_string(stats.strangersDropped) + " not a player's, " +
      std::to_string(stats.unlistedDropped) + " from unlisted addresses past their budget, " +
      std::to_string(stats.addressLimited) + " handshakes past their address's limit, " +
      std::to_string(stats.handshakesLimited) + " past the server's, " + std::to_string(stats.badCookies) +
      " with a bad cookie; " + std::to_string(stats.refused) + " refused; " + std::to_string(mViewMismatches) +
      " views reported damaged; lobby: " + std::to_string(mLobby.Count(ERoomRelayVerdict::Forward)) + " relayed (" +
      std::to_string(mLobbyUndelivered) + " to no channel), " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::ToServer)) + " for the server, dropped " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::TooFast)) + " too fast, " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::TooLarge)) + " too large, " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::Closed)) + " after launch, " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::EjectIgnored)) + " ejects of participants, " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::Locked)) + " players' changes refused and " +
      std::to_string(mLobby.PlayerOptionsLimited()) + " cut to Ready in an organised lobby, " +
      std::to_string(mLobby.Count(ERoomRelayVerdict::EjectForwarded)) + " ejects by a player host relayed, " +
      std::to_string(
             mLobby.Count(ERoomRelayVerdict::UnknownSender) + mLobby.Count(ERoomRelayVerdict::UnknownTarget) +
             mLobby.Count(ERoomRelayVerdict::Malformed)
      ) +
      " malformed or misaddressed; " + std::to_string(mLobby.OptionsPinned()) +
      " relayed with the match's pinned options written back; " + std::to_string(mRostersSent) +
      " rosters sent; chat: " + std::to_string(mChatRelayed) + " relayed, " + std::to_string(mChatDropped) +
      " dropped; focus requests refused " + std::to_string(mFocusRefused) + ", camera updates dropped " +
      std::to_string(mCamerasDropped);
  }

  std::vector<std::string> CServerNet::CompressionReport() const
  {
    // Plan WP10.13: what each player was sent, before and after compression, and what it cost the network thread.
    remote::net::SLinkTraffic all;
    std::vector<std::string> lines(1u);
    for (const auto& [uid, seat] : mSeats) {
      const remote::net::SLinkTraffic traffic = mLinks.TrafficOf(uid);
      if (traffic.channels == 0u) {
        continue;
      }
      all.datagramsSent += traffic.datagramsSent;
      all.datagramBytesSent += traffic.datagramBytesSent;
      all.messages += traffic.messages;
      all.messageBytes += traffic.messageBytes;
      all.streamBytes += traffic.streamBytes;
      all.compressedMessages += traffic.compressedMessages;
      all.compressedMessageBytes += traffic.compressedMessageBytes;
      all.compressedStreamBytes += traffic.compressedStreamBytes;
      all.compressNs += traffic.compressNs;
      lines.push_back(
        "compression: " + seat.name + " (uid " + std::to_string(uid) + "): " + Megabytes(traffic.datagramBytesSent) +
        " in " + std::to_string(traffic.datagramsSent) + " datagrams; " + std::to_string(traffic.messages) +
        " messages, " + Megabytes(traffic.messageBytes) + " as given, " + Megabytes(traffic.streamBytes) +
        " in the stream (" + Percent(traffic.streamBytes, traffic.messageBytes) + "); " +
        std::to_string(traffic.compressedMessages) + " compressed, " + Megabytes(traffic.compressedMessageBytes) +
        " to " + Megabytes(traffic.compressedStreamBytes) + "; " + std::to_string(traffic.compressedChannels) + " of " +
        std::to_string(traffic.channels) + " channels compressed"
      );
    }
    const remote::net::SGameLinkStats& stats = mLinks.Stats();
    char cost[192];
    std::snprintf(
      cost,
      sizeof(cost),
      "%.1f ms in the compressor (%.1f us a message), network thread %.2f s CPU",
      static_cast<double>(all.compressNs) * 1e-6,
      all.compressedMessages == 0u
        ? 0.0
        : static_cast<double>(all.compressNs) * 1e-3 / static_cast<double>(all.compressedMessages),
      static_cast<double>(mThreadCpuNs) * 1e-9
    );
    lines[0] = "compression: level " + std::to_string(mConfig.viewCompression) + ", " +
      std::to_string(stats.compressOffers) + " offers taken, " + std::to_string(stats.compressOffersIgnored) +
      " set aside, " + std::to_string(stats.compressFailures) + " failures; to players " +
      Megabytes(all.datagramBytesSent) + " in " + std::to_string(all.datagramsSent) + " datagrams; " +
      std::to_string(all.messages) + " messages, " + Megabytes(all.messageBytes) + " as given, " +
      Megabytes(all.streamBytes) + " in the stream (" + Percent(all.streamBytes, all.messageBytes) + "); " +
      std::to_string(all.compressedMessages) + " compressed, " + Megabytes(all.compressedMessageBytes) + " to " +
      Megabytes(all.compressedStreamBytes) + " (" + Percent(all.compressedStreamBytes, all.compressedMessageBytes) +
      "); " + cost;
    return lines;
  }

  bool CServerNet::SendBeginning(
    const std::int32_t uid,
    SSeat& seat,
    const std::vector<std::vector<std::uint8_t>>& startMessages
  )
  {
    if (!seat.beginning.HoldsAView()) {
      return false;
    }
    for (const std::vector<std::uint8_t>& message : startMessages) {
      (void)mLinks.SendReliable(uid, message.data(), message.size());
    }
    // The table records follow from the first: one that got them on an earlier link forgets those.
    const std::uint8_t reset[] = {static_cast<std::uint8_t>(remote::net::ESeatMessage::SessionTables), 0u, 1u};
    (void)mLinks.SendReliable(uid, reset, sizeof(reset));
    for (const std::vector<std::uint8_t>& message : seat.beginning.Messages()) {
      (void)mLinks.SendReliable(uid, message.data(), message.size());
    }
    seat.tail.Clear();
    seat.resumeWait = false;
    seat.viewBroken = false;
    seat.startSent = true;
    seat.rosterOwed = true;
    seat.viewBytesQueued = 0;
    seat.viewEnds.clear();
    Say(
      seat.name + " gets the game from its start (" + std::to_string(startMessages.size()) + " start messages, " +
      std::to_string(seat.beginning.Kept()) + " of the views)"
    );
    return true;
  }

  void CServerNet::SendWholeView(
    const std::int32_t uid
  )
  {
    if (mConfig.resumeBeats != 0u && !GameRuns()) {
      // Issue #720: no beat brings a view before the first one: `SendViews` gives the game's start at its next pass.
      if (const auto found = mSeats.find(uid); found != mSeats.end()) {
        found->second.resumeWait = true;
        found->second.resumeWaitSinceUs = 0;
      }
      return;
    }
    {
      const std::scoped_lock lock(mNewsLock);
      mReturned.push_back(uid);
    }
    mIntake.RequestBeat();
  }

  std::vector<std::int32_t> CServerNet::TakeReturned()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mReturned, {});
  }

  void CServerNet::NoteJudged(
    const std::int32_t uid,
    const SSeat& seat
  )
  {
    SSeatState state;
    state.uid = uid;
    state.name = seat.name;
    state.content = seat.contentVerdict;
    state.mods = seat.modsVerdict;
    for (const remote::SModEntry& mod : seat.mods) {
      if (mod.ui) {
        state.uiMods.push_back(mod.uid);
      }
    }
    const std::scoped_lock lock(mNewsLock);
    mJudged.push_back(std::move(state));
  }

  std::vector<std::pair<std::int32_t, bool>> CServerNet::TakeReadyChanges()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mReadyNews, {});
  }

  void CServerNet::SetFocusRule(
    const std::int32_t uid,
    const int ownArmy
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mFocusRules[uid].ownArmy = ownArmy;
  }

  void CServerNet::FreeFocus(
    const std::int32_t uid
  )
  {
    const std::scoped_lock lock(mNewsLock);
    mFocusRules[uid].free = true;
  }

  std::optional<std::pair<int, std::int32_t>> CServerNet::SlowestSpeedLimit()
  {
    const std::scoped_lock lock(mNewsLock);
    std::optional<std::pair<int, std::int32_t>> slowest;
    for (const SSeatState& seat : mSeatStates) {
      if (seat.speedLimit && (!slowest || *seat.speedLimit < slowest->first)) {
        slowest.emplace(*seat.speedLimit, seat.uid);
      }
    }
    return slowest;
  }

  std::vector<CServerNet::SSeatState> CServerNet::TakeJudged()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mJudged, {});
  }

  std::vector<CServerNet::SPresence> CServerNet::TakePresence()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mPresence, {});
  }

  std::vector<std::string> CServerNet::TakeNews()
  {
    const std::scoped_lock lock(mNewsLock);
    return std::exchange(mNews, {});
  }

  void CServerNet::OnJoined(
    const std::int32_t uid,
    const remote::net::SEndpoint& from,
    const bool linkReturning
  )
  {
    const auto found = mSeats.find(uid);
    if (found == mSeats.end()) {
      return;
    }
    SSeat& seat = found->second;
    // Plan WP15.4: a substitute's first join is the seat's return (the links see a new player: its record is new).
    const bool returning = linkReturning || std::exchange(seat.substituted, false);
    mAnyoneJoined = true;
    ++seat.sessions;
    if (!std::exchange(seat.joinedEver, true) && mLobby.Open()) {
      mLobby.AddParticipant(uid); // again, after `Reopen`
      const std::scoped_lock lock(mNewsLock);
      mLobbyJoined.push_back(uid);
    }
    const bool wasLost = std::exchange(seat.lost, false);
    if (!CountsAway()) {
      seat.away = {};
    } else if (returning) {
      if (!wasLost) {
        seat.away.Lost(seat.heardAtUs); // its game started again before the old channel gave up
      }
      seat.away.Linked();
    }
    seat.heardAtUs = mNowUs;
    if (returning && seat.lobbyAway && mLobby.Open()) {
      NoteLobbyPresence(uid, seat, false);
    }
    const bool mayResume = returning && mConfig.resumeBeats != 0u;
    seat.checksOnly = false;
    seat.saysLoaded = false; // the game says it again on each link, and a new window after a crash once it has loaded
    seat.tail.StopSkipping();
    if (mayResume) {
      seat.speedLimit.reset(); // what it reported on an earlier link may be old: its game says it again on this one
    }
    if (returning) {
      seat.viewBroken = true;
      seat.resumeWait = mayResume;
      seat.resumeWaitSinceUs = mNowUs;
      if (!mayResume) {
        SendWholeView(uid);
      }
      if (wasLost) {
        const std::scoped_lock lock(mNewsLock);
        mPresence.push_back(SPresence{uid, false});
      }
    }
    seat.address = from.Text();
    Say(
      seat.name + (returning ? " is back, from " : " joined, from ") + from.Text() +
      (mayResume     ? ""
         : returning ? "; their view comes whole with the next beat"
                     : "")
    );
  }

  void CServerNet::OnLost(
    const std::int32_t uid
  )
  {
    const auto found = mSeats.find(uid);
    if (found == mSeats.end() || found->second.gone) {
      return;
    }
    SSeat& seat = found->second;
    seat.lost = true;
    seat.lostAtUs = mNowUs;
    if (CountsAway()) {
      seat.away.Lost(std::min(seat.heardAtUs, mNowUs));
    }
    {
      const std::scoped_lock lock(mNewsLock);
      mPresence.push_back(SPresence{uid, true});
    }
    Say(
      seat.name + " lost the connection: " +
      (uid == mConfig.hostUid
         ? std::string("their seat is kept")
         : std::to_string(
             static_cast<int>(seat.away.LeftSeconds(mReconnectSeconds.load(std::memory_order_relaxed), mNowUs))
           ) +
           " s to come back")
    );
    if (mLobby.Open() && !seat.lobbyAway) {
      NoteLobbyPresence(uid, seat, true);
    }
  }

  void CServerNet::OnMessage(
    const std::int32_t uid,
    const std::vector<std::uint8_t>& message
  )
  {
    const auto found = mSeats.find(uid);
    if (found == mSeats.end() || found->second.gone || message.empty()) {
      return;
    }
    SSeat& seat = found->second;

    switch (static_cast<remote::net::ESeatMessage>(message[0])) {
    case remote::net::ESeatMessage::Command: {
      // The whole of a stream message after the kind, with its own size matching.
      if (message.size() < 1u + kCommandHeaderBytes) {
        ++mBadMessages;
        return;
      }
      NotePlaying(seat);
      const std::uint8_t* const body = message.data() + 1;
      const std::size_t bodySize = message.size() - 1u;
      const std::size_t declared = static_cast<std::size_t>(body[1]) | (static_cast<std::size_t>(body[2]) << 8);
      if (declared != bodySize) {
        ++mBadMessages;
        return;
      }
      if (!mIntake.Push(uid, body, bodySize)) {
        Remove(uid, seat, "sends commands faster than a game can");
      }
      return;
    }
    case remote::net::ESeatMessage::Loaded:
      seat.saysLoaded = true;
      NotePlaying(seat);
      if (!seat.loaded) {
        seat.loaded = true;
        seat.untilLoaded = {};
        JudgeContent(uid, seat); // plan WP2.6: one with no report counts once the server's content is known
        JudgeMods(uid, seat);
        if (seat.gone) {
          return;
        }
        seat.seat->MarkLoaded();
        Say(seat.name + " has loaded the game");
      }
      return;
    case remote::net::ESeatMessage::ContentReport: {
      remote::SContentReport report;
      if (!remote::DecodeContentReport(message, report)) {
        ++mBadMessages;
        return;
      }
      if (!seat.reported) { // the first counts
        seat.reported = true;
        seat.report = report;
        JudgeContent(uid, seat);
      }
      return;
    }
    case remote::net::ESeatMessage::Leaving:
      // Once the game is launching, one who leaves is out of it (the launch may already count them in).
      if (mLobby.Open() && !mCloseLobby.load(std::memory_order_relaxed)) {
        Reopen(uid, seat, "left");
      } else {
        Remove(uid, seat, "left");
      }
      return;
    case remote::net::ESeatMessage::WatchViews:
      if (mConfig.resumeBeats != 0u && seat.viewBroken) {
        seat.checksOnly = true;
        seat.resumeWait = false;
        Say(seat.name + " plays from another host's views and takes this host's checks");
      }
      return;
    case remote::net::ESeatMessage::OrdersIn: // a host says it, no player
      ++mBadMessages;
      return;
    case remote::net::ESeatMessage::ResumeViews: {
      if (mConfig.resumeBeats == 0u || !seat.viewBroken || !(seat.resumeWait || seat.checksOnly)) {
        return;
      }
      remote::net::ByteReader reader(message.data() + 1, message.size() - 1u);
      const std::uint64_t heldView = reader.Varint();
      const std::uint64_t heldTables = reader.Varint();
      const std::uint64_t heldLua = reader.Varint();
      seat.resumeWait = false;
      seat.checksOnly = false;
      std::vector<std::vector<std::uint8_t>> lacking;
      if (!reader.Ok() || !seat.tail.Resume(heldView, heldTables, heldLua, lacking)) {
        seat.tail.Clear();
        SendWholeView(uid);
        Say(
          seat.name + " holds views up to beat " + std::to_string(heldView) +
          ", which this host no longer has the next of; their view comes whole with the next beat"
        );
        return;
      }
      seat.viewBroken = false;
      seat.viewBytesQueued = 0; // a new channel; its acked prefix starts again
      seat.viewEnds.clear();
      for (const std::vector<std::uint8_t>& kept : lacking) {
        (void)mLinks.SendReliable(uid, kept.data(), kept.size());
      }
      Say(
        seat.name + " goes on with this host's views after beat " + std::to_string(heldView) +
        ", no whole view needed (" + std::to_string(lacking.size()) + " kept messages sent)"
      );
      return;
    }
    case remote::net::ESeatMessage::ViewMismatch:
      // Plan WPR.30: the next view goes whole. At most one in `kResyncSeconds`, as each costs a whole frame.
      ++mViewMismatches;
      if (
        seat.viewBroken ||
        (seat.lastResyncUs != 0u && mNowUs - seat.lastResyncUs < static_cast<std::uint64_t>(kResyncSeconds * 1e6))
      ) {
        return;
      }
      seat.lastResyncUs = mNowUs;
      seat.viewBroken = true;
      SendWholeView(uid);
      Say(seat.name + "'s view didn't match the server's check; it gets it whole with the next beat");
      return;
    case remote::net::ESeatMessage::Lobby: {
      // Plan WP2.13: to another participant with the sender written here, or to the server itself (uid 0).
      std::int32_t to = 0;
      std::span<const std::uint8_t> lobbyMessage;
      const ERoomRelayVerdict verdict =
        mLobby.Take(uid, std::span<const std::uint8_t>(message).subspan(1), mNowUs, to, mLobbyFrame, lobbyMessage);
      if (verdict == ERoomRelayVerdict::Forward || verdict == ERoomRelayVerdict::EjectForwarded) {
        if (!mLinks.SendReliable(to, mLobbyFrame.data(), mLobbyFrame.size())) {
          ++mLobbyUndelivered;
        }
        // Plan WP17.1: a player-hosted lobby's host rejected a participant (`CMatchLobby::KickPeer`): they're out of
        // the lobby, and may join it again while it is open, as after a lockstep lobby's kick; once the game is
        // launching, out of the match. (`LOBMSG_DeletePeer` tells the others; it takes nobody out by itself.)
        if (
          verdict == ERoomRelayVerdict::EjectForwarded &&
          lobbyMessage[0] == static_cast<std::uint8_t>(moho::EMatchLobbyMsg::LOBMSG_Rejected)
        ) {
          if (const auto ejected = mSeats.find(to); ejected != mSeats.end() && !ejected->second.gone) {
            const std::string why = "turned away by the lobby's host, " + seat.name;
            if (!mCloseLobby.load(std::memory_order_relaxed)) {
              Reopen(to, ejected->second, why);
            } else {
              Remove(to, ejected->second, why);
            }
          }
        }
      } else if (verdict == ERoomRelayVerdict::ToServer) {
        const std::scoped_lock lock(mNewsLock);
        mLobbyIn.push_back(
          SMatchLobbyMessage{uid, std::vector<std::uint8_t>(lobbyMessage.begin(), lobbyMessage.end())}
        );
      }
      return; // the relay counts what it drops
    }
    case remote::net::ESeatMessage::Chat:
      RelayChat(seat, message); // plan WP11.4
      return;
    case remote::net::ESeatMessage::EndingGame:
      if (!mLobby.Open()) {
        const std::scoped_lock lock(mNewsLock);
        mEndingGame.push_back(uid);
      }
      return;
    case remote::net::ESeatMessage::SaveVote: {
      // Issue #577: the main thread runs the vote; a player's ask or answer waits for it there.
      const std::optional<remote::ESaveVoteKind> kind = remote::SaveVoteKind(message);
      if (
        !kind || *kind == remote::ESaveVoteKind::State ||
        (*kind == remote::ESaveVoteKind::Answer && !remote::DecodeSaveVoteAnswer(message))
      ) {
        break;
      }
      const std::scoped_lock lock(mNewsLock);
      if (mSaveVotesIn.size() < 64u) {
        mSaveVotesIn.push_back(SMatchLobbyMessage{uid, std::vector<std::uint8_t>(message.begin(), message.end())});
      }
      return;
    }
    case remote::net::ESeatMessage::ModReport: {
      std::vector<remote::SModEntry> mods;
      if (!remote::DecodeModReport(message, mods)) {
        ++mBadMessages;
        return;
      }
      if (!seat.modsReported) { // the first counts
        seat.modsReported = true;
        seat.mods = std::move(mods);
        JudgeMods(uid, seat);
      }
      return;
    }
    case remote::net::ESeatMessage::SpeedLimit: {
      // Plan WP10.7: the player's game says how fast it keeps up; the server runs at the slowest playing seat's.
      const std::optional<int> limit = remote::DecodeSpeedLimit(message);
      if (!limit) {
        ++mBadMessages;
        return;
      }
      if (seat.speedLimit != limit) {
        seat.speedLimit = limit;
        Say(seat.name + "'s game keeps up with speed " + (*limit >= 0 ? "+" : "") + std::to_string(*limit));
      }
      return;
    }
    case remote::net::ESeatMessage::FocusArmy: {
      // Plan WP11.1: the UI's `SetFocusArmy`; the server answers with the army it grants.
      const std::optional<int> asked = remote::DecodeFocusArmy(message);
      if (!asked) {
        ++mBadMessages;
        return;
      }
      int granted = -1;
      {
        const std::scoped_lock lock(mNewsLock);
        const auto rule = mFocusRules.find(uid);
        granted = rule == mFocusRules.end() ? -1 : (rule->second.free ? *asked : rule->second.ownArmy);
      }
      if (granted != *asked) {
        ++mFocusRefused;
        Say(
          seat.name + " asked to focus on army " + std::to_string(*asked) + "; refused, they keep army " +
          std::to_string(granted)
        );
      }
      QueueView(uid, remote::EncodeFocusArmy(granted));
      return;
    }
    case remote::net::ESeatMessage::Cameras: {
      NotePlaying(seat); // a game sends them four times a second, from its first frame in the match
      // Plan WP11.1: what the player's cameras see, kept for camera-ordered work (WP8.2). A game sends four a second
      // (kCameraPeriodMs), but they arrive bunched (frame hitches, datagrams carrying two), so a bucket of tokens
      // refilled at eight a second and holding four takes them all and drops only a sustained flood.
      std::vector<remote::SCameraReport> cameras;
      if (!remote::DecodeCameras(message, cameras)) {
        ++mBadMessages;
        return;
      }
      constexpr double kCameraTokensPerSecond = 8.0;
      constexpr double kCameraBurst = 4.0;
      seat.cameraTokens = seat.camerasAtUs == 0u
        ? kCameraBurst
        : std::min(
            kCameraBurst,
            seat.cameraTokens + static_cast<double>(mNowUs - seat.camerasAtUs) * 1e-6 * kCameraTokensPerSecond
          );
      seat.camerasAtUs = mNowUs;
      if (seat.cameraTokens < 1.0) {
        ++mCamerasDropped;
        return;
      }
      seat.cameraTokens -= 1.0;
      seat.cameras = std::move(cameras);
      {
        const std::scoped_lock lock(mCameraSinkLock);
        if (mCameraSink) {
          mCameraSink(uid, seat.cameras); // plan WP8.2: the views order its pose lane by them
        }
      }
      if (++seat.cameraUpdates == 1u) {
        Say(seat.name + "'s game sends its cameras");
      }
      return;
    }
    case remote::net::ESeatMessage::Roster:
    case remote::net::ESeatMessage::Beat:
    case remote::net::ESeatMessage::View:
    case remote::net::ESeatMessage::GameInfo:
    case remote::net::ESeatMessage::LaunchInfo:
    case remote::net::ESeatMessage::ContentNames:
    case remote::net::ESeatMessage::LuaSync:
    case remote::net::ESeatMessage::SessionTables:
    case remote::net::ESeatMessage::CommandAnswer:
    case remote::net::ESeatMessage::ViewCheck:
    case remote::net::ESeatMessage::Compressed:
    case remote::net::ESeatMessage::Closing:
      break; // the server's own to send
    case remote::net::ESeatMessage::CompressOffer:
      break; // the links take it (plan WP10.13); none reaches here
    }
    ++mBadMessages;
  }
} // namespace scfa::server
