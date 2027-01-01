// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/ServerConnect.h"
#include "platform/EnvNames.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <expected>
#include <optional>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "moho/app/WinApp.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/Common.h"
#include "moho/net/NetConVars.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "remote/ContentCheck.h"
#include "remote/SecondHostRule.h"
#include "remote/ViewCheck.h"
#include "remote/client/HostChecks.h"
#include "remote/client/NetworkSimDriver.h"
#include "remote/client/SaidToHost.h"
#include "remote/client/ServerRelayConnector.h"
#include "remote/net/GameLinks.h"
#include "remote/net/Datagram.h"
#include "remote/net/Handshake.h"
#include "remote/net/RoomSignals.h"
#include "remote/net/UdpSocket.h"
#include "platform/NumberText.h"

namespace scfa
{
  void Logf(const char* fmt, ...);
} // namespace scfa

namespace scfa::remote
{
  namespace
  {
    /**
     * The token is opaque to the client: the server checks it. These limits only keep a
     * malformed launch line from reaching the network.
     */
    constexpr std::size_t kMaxTokenLength = 1024;

    /**
     * `/gpgnet` isn't one (plan WP12.2): with a server session it is only the launcher's channel.
     */
    constexpr std::array<const char*, 7> kLockstepStartupFlags{
      "/hostgame",
      "/joingame",
      "/replay",
      "/load",
      "/scenario",
      "/map",
      "/perf",
    };

    [[nodiscard]] bool IsTokenText(
      const std::string_view token
    )
    {
      return !token.empty() && token.size() <= kMaxTokenLength && std::ranges::all_of(token, [](const char c) {
        return c > ' ' && c < 0x7F;
      });
    }

    [[nodiscard]] bool ReadOneArg(
      const char* const option,
      std::string& value
    )
    {
      fa::vector<fa::string> args;
      if (!moho::CFG_GetArgOption(option, 1, &args) || args.empty()) {
        return false;
      }
      value = args[0].c_str();
      return true;
    }
  } // namespace

  EServerConnectArgs ReadServerConnectArgs(
    SServerConnectRequest& request,
    std::string& error
  )
  {
    if (!moho::CFG_GetArgOption("/connectserver", 0, nullptr)) {
      return EServerConnectArgs::Absent;
    }

    for (const char* const flag : kLockstepStartupFlags) {
      if (moho::CFG_GetArgOption(flag, 0, nullptr)) {
        error = std::string{"/connectserver cannot be combined with "} + flag + ".";
        return EServerConnectArgs::Invalid;
      }
    }

    std::string endpoint;
    if (!ReadOneArg("/connectserver", endpoint)) {
      error = "/connectserver needs the server's address as host:port.";
      return EServerConnectArgs::Invalid;
    }
    std::string token;
    if (!ReadOneArg("/servertoken", token) || !IsTokenText(token)) {
      error = "/connectserver needs /servertoken with the token the launcher was given.";
      return EServerConnectArgs::Invalid;
    }
    std::string uid;
    if (!ReadOneArg("/serveruid", uid) || platform::ReadInt(uid.c_str()) <= 0) {
      error = "/connectserver needs /serveruid with the player's id, which the token was made for.";
      return EServerConnectArgs::Invalid;
    }
    if (auto made = MakeServerConnectRequest(endpoint, token, platform::ReadInt(uid.c_str()), request); !made) {
      error = made.error();
      return EServerConnectArgs::Invalid;
    }
    if (moho::CFG_GetArgOption("/fallbackserver", 0, nullptr)) {
      net::SEndpoint second;
      if (!ReadOneArg("/fallbackserver", request.fallback) || !net::ParseEndpoint(request.fallback, second)) {
        error = "/fallbackserver needs the second host's address and port (a.b.c.d:port or [address]:port).";
        return EServerConnectArgs::Invalid;
      }
      // A window that its simulating program started after a crash (headless/GameWindow.cpp) has a second host, too.
      request.carried = !moho::CFG_GetArgOption("/keptby", 0, nullptr);
    }
    return EServerConnectArgs::Valid;
  }

  std::expected<void, std::string> MakeServerConnectRequest(
    const std::string_view endpoint,
    const std::string_view token,
    const std::int32_t uid,
    SServerConnectRequest& request
  )
  {
    // The session's channel takes an IPv4 or IPv6 address and port, or a host name and port that `StartServerSession`
    // looks up when it opens the channel; here only the text is checked.
    const std::string endpointText(endpoint);
    if (!net::IsEndpointText(endpointText)) {
      return std::unexpected(
        "The game server's address must be an IPv4 address and port (a.b.c.d:port), an IPv6 address in brackets "
        "and port ([address]:port) or a host name and port (name:port): \"" +
        endpointText + "\"."
      );
    }
    if (!IsTokenText(token)) {
      return std::unexpected(
        "The game server's token must be 1 to " + std::to_string(kMaxTokenLength) +
        " printable characters without spaces."
      );
    }
    if (uid <= 0) {
      return std::unexpected("The player's id for the game server must be above 0, not " + std::to_string(uid) + ".");
    }
    request.endpoint = endpointText;
    // A host name leaves the address empty until the channel opens; its port is the text's.
    net::SEndpoint parsed;
    if (net::ParseEndpoint(endpointText, parsed)) {
      request.address = parsed.address;
      request.port = parsed.port;
    } else {
      request.address = {};
      request.port = static_cast<std::uint16_t>(std::atoi(endpointText.c_str() + endpointText.rfind(':') + 1u));
    }
    request.token.assign(token);
    request.uid = uid;
    return {};
  }

  bool IsPeerLinkCommand(
    const std::string_view command
  )
  {
    constexpr std::array<std::string_view, 9> kCommands{
      "CreateLobby",
      "HostGame",
      "JoinGame",
      "ConnectToPeer",
      "DisconnectFromPeer",
      "SendNatPacket",
      "EjectPlayer",
      "IceServers",
      "IceMsg",
    };
    return std::ranges::find(kCommands, command) != kCommands.end() || command.starts_with("Netlink");
  }

  namespace
  {
    [[nodiscard]] std::uint64_t NowUs() noexcept
    {
      return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count()
      );
    }

    /**
     * Issue #721: a carried player's two hosts, and what a link of its own to the second one takes.
     */
    struct STwoHosts
    {
      net::SEndpoint host;   // this player's
      net::SEndpoint second; // serves this player too
      std::string hostName;
      std::string secondName;
      /**
       * A carried player's game takes the second host's checks. A simulating player's has none to take: the others
       * build no views for it while its own program plays.
       */
      bool watchSecond = false;
      std::int32_t uid = 0;
      net::Token token{};
      net::ChannelConfig config;
      net::SEndpoint local; // the socket's address; unset: every address
    };

    /**
     * A host for the log: its player's name and address, or the address alone.
     */
    [[nodiscard]] std::string HostText(
      const std::string& name,
      const net::SEndpoint& host
    )
    {
      return name.empty() ? host.Text() : name + " (" + host.Text() + ")";
    }

    /**
     * The client's channel to the server as the lobby uses it: lobby frames in arrival order (`CMatchLobbyInbox`: a
     * server signal holds back the frames after it), the rest kept for the game's session. Its methods take one lock:
     * the stall cover (`CoverStall`) moves the link from its own thread while the game's thread is busy.
     */
    class CLinkRelayChannel final : public IRelayChannel
    {
    public:
      explicit CLinkRelayChannel(
        net::CClientLink& link
      )
        : mLink(link)
      {}

      /**
       * Issue #721: this player's host is `host`, and `second` serves it too: the game goes on there if `host` falls
       * silent.
       */
      void SetSecondHost(
        STwoHosts hosts
      )
      {
        const std::scoped_lock lock(mLock);
        mHosts = std::move(hosts);
        mHasSecondHost = true;
      }

      /**
       * Issue #721: what the player holds after a checked beat's view (`NoteServerViewHeld`).
       */
      void NoteViewHeld(
        const SViewCheck& held,
        const bool settled
      )
      {
        const std::scoped_lock lock(mLock);
        mHeldSettled = settled;
        if (settled && WatchWanted()) {
          NoteCompared(held.beat, mComparison.TakeOwn(held.beat, held.held));
        }
      }

      [[nodiscard]] std::optional<SServerHostsDiffer> TakeHostsDiffer()
      {
        const std::scoped_lock lock(mLock);
        return std::exchange(mHostsDifferNews, std::nullopt);
      }

      [[nodiscard]] SServerHostChecks HostChecks() const
      {
        const std::scoped_lock lock(mLock);
        return mHostChecks;
      }

      void SendLobbyFrame(
        const std::span<const std::uint8_t> frame
      ) override
      {
        const std::scoped_lock lock(mLock);
        (void)mLink.SendReliable(frame.data(), frame.size());
      }

      std::uint64_t UnackedBytes() const override
      {
        const std::scoped_lock lock(mLock);
        return mLink.ReliableUnacked();
      }

      bool TakeLobbyFrame(
        std::vector<std::uint8_t>& frame
      ) override
      {
        const std::scoped_lock lock(mLock);
        Pump();
        return mInbox.TakeLobbyFrame(frame);
      }

      bool Up() const override
      {
        const std::scoped_lock lock(mLock);
        const net::CClientLink::EState state = mLink.State();
        return state == net::CClientLink::EState::Connected || state == net::CClientLink::EState::Connecting;
      }

      void TakeGone(
        std::vector<std::int32_t>& uids
      ) override
      {
        uids.insert(uids.end(), mGone.begin(), mGone.end());
        mGone.clear();
      }

      void ConnectorGone() override
      {
        mConnectorLive = false;
        mGone.clear(); // the old lobby's; a new one's connections start whole
      }

      /**
       * One connector at a time: false while the last one handed out is alive.
       */
      [[nodiscard]] bool TakeConnectorSlot()
      {
        return !std::exchange(mConnectorLive, true);
      }

      [[nodiscard]] bool TakeSignal(
        net::SRoomSignal& signal
      )
      {
        const std::scoped_lock lock(mLock);
        Pump();
        return mInbox.TakeSignal(signal);
      }

      void MarkGone(
        const std::int32_t uid
      )
      {
        mGone.push_back(uid);
      }

      /**
       * The next message for the game's session (not a lobby frame), in arrival order.
       */
      [[nodiscard]] bool TakeGameMessage(
        std::vector<std::uint8_t>& message,
        SMessageArrival* const arrival
      )
      {
        const std::scoped_lock lock(mLock);
        Pump();
        if (mForGameNext >= mForGame.size()) {
          mForGame.clear();
          mForGameNext = 0;
          return false;
        }
        SForGame& next = mForGame[mForGameNext++];
        message = std::move(next.message);
        if (arrival != nullptr) {
          *arrival = next.arrival;
        }
        return true;
      }

      void SendGameMessage(
        const std::span<const std::uint8_t> message
      )
      {
        const std::scoped_lock lock(mLock);
        mSaid.Note(message);
        mSaidLeaving =
          mSaidLeaving || (!message.empty() && message[0] == static_cast<std::uint8_t>(net::ESeatMessage::Leaving));
        (void)mLink.SendReliable(message.data(), message.size());
      }

      /**
       * Issue #720: the server was told that this player leaves for good.
       */
      [[nodiscard]] bool SaidLeaving() const
      {
        const std::scoped_lock lock(mLock);
        return mSaidLeaving;
      }

      /**
       * Issue #721: an order, only over session `session` of the link.
       */
      [[nodiscard]] bool SendOrder(
        const std::span<const std::uint8_t> message,
        const std::uint32_t session
      )
      {
        const std::scoped_lock lock(mLock);
        return mLink.SendReliableIn(session, message.data(), message.size());
      }

      /**
       * Issue #190: how long nothing has come from the server, keepalives included.
       */
      [[nodiscard]] std::uint64_t QuietUs() const
      {
        const std::scoped_lock lock(mLock);
        return mLink.SinceLastReceivedUs(NowUs());
      }

      [[nodiscard]] EServerGameEnd End(
        std::string* const why
      ) const
      {
        const std::scoped_lock lock(mLock);
        if (mClosed) {
          if (why != nullptr) {
            *why = mClosedWhy;
          }
          return EServerGameEnd::Closed;
        }
        const net::CClientLink::EState state = mLink.State();
        return state == net::CClientLink::EState::Lost || state == net::CClientLink::EState::Refused
          ? EServerGameEnd::Lost
          : EServerGameEnd::None;
      }

      /**
       * The link moves (keepalives, acknowledgements); what arrives waits in order for its taker.
       */
      void KeepAlive()
      {
        const std::scoped_lock lock(mLock);
        Pump();
      }

      /**
       * Called by the stall cover's thread every `kStallCheckMs`: moves the link when the game's thread hasn't for
       * `kStallStartUs`, up to `kStallCoverUs` into the stall.
       */
      void CoverStall()
      {
        const std::scoped_lock lock(mLock);
        const std::uint64_t now = NowUs();
        const std::uint64_t stalledUs = now - mLastPumpUs;
        if (mLastPumpUs == 0 || stalledUs < kStallStartUs || stalledUs > kStallCoverUs) {
          return;
        }
        if (!mStallSaid) {
          mStallSaid = true;
          scfa::Logf("Server session: the game's thread is busy; the link to the server is kept up meanwhile.");
        }
        if (!mLinkThread) { // with its own thread the link moves already, and stops on its own after the cover
          mLink.Pump(now);
        }
        TakeArrived();
        NoteReconnects(now);
        PumpWatch(now);
      }

      /**
       * Issue #529: the link reads and acknowledges on its own thread; the game's thread only takes what came.
       */
      void StartLinkThread()
      {
        const std::scoped_lock lock(mLock);
        mLinkThread = true;
        mLink.StartPumpThread([] {
          return NowUs();
        }, kStallCoverUs, moho::PlaceNetworkThread);
      }

      [[nodiscard]] std::uint32_t Reconnects() const
      {
        const std::scoped_lock lock(mLock);
        return mLink.Reconnects();
      }

      [[nodiscard]] std::optional<SServerLinkView> LinkView() const
      {
        const std::scoped_lock lock(mLock);
        const std::optional<net::ChannelStats> stats = mLink.LiveChannelStats();
        if (!stats || mLink.State() != net::CClientLink::EState::Connected) {
          return std::nullopt;
        }
        return ViewOfServerLink(*stats, mLink.Reconnects(), mQueue);
      }

      static constexpr int kStallCheckMs = 100;

    private:
      static constexpr std::uint64_t kStallStartUs = 250'000;
      static constexpr std::uint64_t kStallCoverUs = 30'000'000;

      /**
       * The lobby pulls every frame, and the session's task too: the link moves here. The caller holds `mLock`.
       */
      void Pump()
      {
        const std::uint64_t now = NowUs();
        mLastPumpUs = now;
        mStallSaid = false;
        mLink.Pump(now);
        TakeArrived();
        NoteReconnects(now);
        PumpWatch(now);
        NoteQueueing(now);
      }

      /**
       * Issue #529: once a second.
       */
      void NoteQueueing(
        const std::uint64_t now
      )
      {
        if (now < mNextQueueCheckUs) {
          return;
        }
        mNextQueueCheckUs = now + 1'000'000u;
        const std::optional<net::ChannelStats> stats = mLink.LiveChannelStats();
        const std::optional<net::SRoundTrip> measured = stats ? stats->RoundTrip() : std::nullopt;
        if (!mQueue.Note(measured, mLink.Reconnects())) {
          return;
        }
        const double lowestMs = static_cast<double>(measured->lowestUs) / 1000.0;
        scfa::Logf(
          mQueue.Queueing(mLink.Reconnects())
            ? "Server session: the round trip stays %.0f ms over its lowest (%.0f ms): a queue on the line, "
              "most often another download or upload filling the home router's buffer"
            : "Server session: the queue on the line is gone (the round trip is %.0f ms over its lowest, %.0f ms)",
          std::max(0.0, static_cast<double>(measured->smoothedUs) / 1000.0 - lowestMs),
          lowestMs
        );
      }

      /**
       * Issue #721: a carried player whose host is silent goes on with the other simulating player that serves it.
       */
      void ChangeHostIfSilent(
        const std::uint64_t now
      )
      {
        if (!mHasSecondHost || mClosed) {
          return;
        }
        // This side's own stall (a long frame, a window that stood still) isn't the host's silence: what the host sent
        // meanwhile waits in the socket. The link is read for a second before the silence counts again.
        constexpr std::uint64_t kOwnStallUs = 500'000u;
        constexpr std::uint64_t kAfterStallUs = 1'000'000u;
        if (mSilenceCheckedUs != 0u && now - mSilenceCheckedUs > kOwnStallUs) {
          mSilenceCountsFromUs = now + kAfterStallUs;
        }
        mSilenceCheckedUs = now;
        if (now < mSilenceCountsFromUs) {
          return;
        }
        const net::CClientLink::EState state = mLink.State();
        const bool connected = state == net::CClientLink::EState::Connected;
        const std::uint64_t silentUs = mLink.SinceLastReceivedUs(now);
        const std::int32_t seconds = moho::net_ServerFallbackSeconds;
        if (!mSecondHostRule.Due(
              now,
              silentUs,
              connected || state == net::CClientLink::EState::Connecting,
              connected,
              seconds > 0 ? static_cast<std::uint64_t>(seconds) * 1'000'000u : 0u
            )) {
          return;
        }
        scfa::Logf(
          "Server session: the host %s has been silent for %.1f s; going on with %s",
          HostText(mHosts.hostName, mHosts.host).c_str(),
          static_cast<double>(silentUs) / 1e6,
          HostText(mHosts.secondName, mHosts.second).c_str()
        );
        mWatch.reset(); // the new host has one link for this player, the one that moves there
        std::swap(mHosts.host, mHosts.second);
        std::swap(mHosts.hostName, mHosts.secondName);
        mLink.MoveTo(mHosts.host, now);
        TakeArrived(); // the last of the old host's messages count as held
        AskToGoOn();
        mComparison.Reset(); // from here on the old host is the second one, if it comes back
      }

      /**
       * Issue #721: both hosts send a player the same views, so the new one can go on after the last one held, unless
       * the two differ or what is held isn't what the old one sent. Without the request its view comes whole.
       */
      void AskToGoOn()
      {
        mResumeOwed = false;
        mAskedToGoOn = false;
        mWentOnAfter.reset();
        if (mHostsDiffered || !mHeldSettled || !mHeldBeats.CanResume()) {
          scfa::Logf(
            "Server session: the new host's view comes whole: %s",
            mHostsDiffered   ? "the two hosts differ"
              : mHeldSettled ? "no whole view is held"
                             : "the frames held don't match the old host's check"
          );
          return;
        }
        mAskedToGoOn = true;
        mWentOnAfter = mHeldBeats.View();
        scfa::Logf(
          "Server session: asks the new host to go on after beat %llu (tables %llu, Lua %llu)",
          static_cast<unsigned long long>(mHeldBeats.View()),
          static_cast<unsigned long long>(mHeldBeats.Tables()),
          static_cast<unsigned long long>(mHeldBeats.Lua())
        );
        // The link keeps it until it is connected; without a reconnect window it doesn't, and `NoteReconnects` sends
        // it.
        const std::vector<std::uint8_t> resume = mHeldBeats.EncodeResume();
        mResumeOwed = !mLink.SendReliable(resume.data(), resume.size());
      }

      /**
       * Issue #721: a message for the game's session, for what is held of the host's views; the first view after a
       * host change tells whether the new host went on from there.
       */
      void NoteHeld(
        const std::vector<std::uint8_t>& message
      )
      {
        const bool view = !message.empty() && message[0] == static_cast<std::uint8_t>(net::ESeatMessage::View);
        const bool whole = mHeldBeats.WholeViewComing();
        mHeldBeats.Took(message);
        if (!view || !mWentOnAfter) {
          return;
        }
        if (whole) {
          scfa::Logf(
            "Server session: the new host sends its view whole, from beat %llu",
            static_cast<unsigned long long>(mHeldBeats.View())
          );
        } else {
          scfa::Logf(
            "Server session: the new host goes on from the views held: beat %llu follows beat %llu",
            static_cast<unsigned long long>(mHeldBeats.View()),
            static_cast<unsigned long long>(*mWentOnAfter)
          );
        }
        mWentOnAfter.reset();
      }

      /**
       * Issue #721: whether the second host's checks are taken. One address for both hosts has one link for a player.
       */
      [[nodiscard]] bool WatchWanted() const
      {
        return mHasSecondHost && mHosts.watchSecond && !mClosed && moho::net_CarryWatchOtherHost != 0 &&
          !(mHosts.host == mHosts.second);
      }

      /**
       * Issue #721: the second host's link, on this side's pumps: the checks need no thread of their own.
       */
      void PumpWatch(
        const std::uint64_t now
      )
      {
        if (!WatchWanted()) {
          if (mWatch) {
            mWatch.reset();
            mComparison.Reset();
          }
          return;
        }
        if (!mWatch) {
          if (mWatchFailed || mLink.State() != net::CClientLink::EState::Connected) {
            return;
          }
          mWatch = std::make_unique<client::COtherHostWatch>(mHosts.uid, mHosts.token, mHosts.second, mHosts.config);
          if (const auto opened = mWatch->Open(mHosts.local); !opened) {
            scfa::Warnf("Server session: no link to the other host for its checks: %s", opened.error().c_str());
            mWatch.reset();
            mWatchFailed = true;
            return;
          }
        }
        const client::COtherHostWatch::ENews news = mWatch->Pump(now);
        const std::string other =
          news == client::COtherHostWatch::ENews::None ? std::string() : HostText(mHosts.secondName, mHosts.second);
        switch (news) {
        case client::COtherHostWatch::ENews::None:
          break;
        case client::COtherHostWatch::ENews::Watching:
          scfa::Logf("Server session: takes the checks of the other host %s", other.c_str());
          break;
        case client::COtherHostWatch::ENews::Lost:
          scfa::Logf("Server session: the link to the other host %s is lost; trying again", other.c_str());
          break;
        case client::COtherHostWatch::ENews::Refused:
          scfa::Logf("Server session: the other host %s refuses this player; its checks aren't taken", other.c_str());
          break;
        case client::COtherHostWatch::ENews::GaveUp:
          scfa::Logf(
            "Server session: the other host %s sends views, not checks; its checks aren't taken", other.c_str()
          );
          break;
        }
        while (const std::optional<SViewCheck> check = mWatch->TakeCheck()) {
          NoteCompared(check->beat, mComparison.TakeOther(check->beat, check->held));
        }
      }

      /**
       * Issue #721: one beat that both this player's view and the second host's check came for.
       */
      void NoteCompared(
        const std::uint64_t beat,
        const client::CHostComparison::EResult result
      )
      {
        if (result == client::CHostComparison::EResult::NotYet) {
          return;
        }
        ++mHostChecks.compared;
        if (result == client::CHostComparison::EResult::Agree) {
          if (mComparison.Compared() == 1u) {
            scfa::Logf(
              "Server session: the views agree with the other host %s (first beat compared: %llu)",
              HostText(mHosts.secondName, mHosts.second).c_str(),
              static_cast<unsigned long long>(beat)
            );
          }
          return;
        }
        ++mHostChecks.differing;
        mHostsDiffered = true;
        constexpr std::uint64_t kDifferencesLogged = 5;
        if (mComparison.Differing() <= kDifferencesLogged) {
          scfa::Warnf(
            "Server session: the view from the host %s differs at beat %llu from what the other host %s holds",
            HostText(mHosts.hostName, mHosts.host).c_str(),
            static_cast<unsigned long long>(beat),
            HostText(mHosts.secondName, mHosts.second).c_str()
          );
        }
        if (!std::exchange(mHostsDifferSaid, true)) {
          mHostsDifferNews = SServerHostsDiffer{
            mHosts.hostName.empty() ? mHosts.host.Text() : mHosts.hostName,
            mHosts.secondName.empty() ? mHosts.second.Text() : mHosts.secondName
          };
        }
      }

      /**
       * Issue #529: the log says when the link connects again on its own, why, and when it's back or lost for good.
       */
      void NoteReconnects(
        const std::uint64_t now
      )
      {
        ChangeHostIfSilent(now);
        const net::CClientLink::EState state = mLink.State();
        if (mLink.Reconnects() != mReconnectsSaid) {
          mReconnectsSaid = mLink.Reconnects();
          if (!mReconnecting) {
            mReconnecting = true;
            mReconnectFromUs = now;
          }
          scfa::Logf(
            "Server session: %s; connecting again (try %u, up to %d s)",
            mLink.LastReconnectForAddress() ? "the server answers but the link stays silent: this end's address changed"
                                            : "the link to the server is lost",
            static_cast<unsigned>(mReconnectsSaid),
            static_cast<int>(moho::net_ServerReconnect)
          );
        }
        if (mReconnecting && state == net::CClientLink::EState::Connected) {
          mReconnecting = false;
          if (std::exchange(mResumeOwed, false)) {
            const std::vector<std::uint8_t> resume = mHeldBeats.EncodeResume();
            (void)mLink.SendReliable(resume.data(), resume.size());
          }
          for (const std::vector<std::uint8_t>& said : mSaid.Messages()) {
            (void)mLink.SendReliable(said.data(), said.size());
          }
          scfa::Logf(
            "Server session: back with the server after %.1f s; %s",
            static_cast<double>(now - mReconnectFromUs) / 1e6,
            std::exchange(mAskedToGoOn, false) ? "asked it to go on from the views held" : "the next view comes whole"
          );
        } else if (mReconnecting && state != net::CClientLink::EState::Connecting) {
          mReconnecting = false;
          scfa::Logf(
            "Server session: couldn't connect again in %.1f s; the link is lost",
            static_cast<double>(now - mReconnectFromUs) / 1e6
          );
        }
      }

      void TakeArrived()
      {
        while (mLink.TakeReliable(mMessage)) {
          if (!mMessage.empty() && mMessage[0] == static_cast<std::uint8_t>(net::ESeatMessage::Lobby)) {
            mInbox.Push(std::move(mMessage));
          } else if (!mMessage.empty() && mMessage[0] == static_cast<std::uint8_t>(net::ESeatMessage::Closing)) {
            mClosed = true; // nor a host to leave for the second one
            // Issue #538: the server closes the game's link for good, so its going isn't a lost link to win back.
            mClosedWhy.assign(mMessage.begin() + 1, mMessage.end());
            scfa::Logf("Server session: the server closes the game's link: %s", mClosedWhy.c_str());
            mLink.SetReconnectWindow(0u);
          } else {
            NoteHeld(mMessage);
            // The game's session takes these (plan WP11).
            const SMessageArrival arrival{
              static_cast<double>(mLink.ReadyAtUs()) / 1e6,
              static_cast<double>(mLink.ReadyGapUs()) / 1e6,
              mLink.ReadySession()
            };
            mForGame.push_back(SForGame{std::move(mMessage), arrival});
          }
          mMessage.clear();
        }
      }

      mutable std::mutex mLock;
      std::uint64_t mLastPumpUs = 0; // 0: not pumped by the game's thread yet
      bool mStallSaid = false;
      net::CClientLink& mLink;
      CMatchLobbyInbox mInbox;
      std::vector<std::uint8_t> mMessage;
      std::vector<std::int32_t> mGone;
      struct SForGame
      {
        std::vector<std::uint8_t> message;
        SMessageArrival arrival;
      };
      std::vector<SForGame> mForGame;
      std::size_t mForGameNext = 0;
      bool mConnectorLive = false;
      std::uint32_t mReconnectsSaid = 0;
      std::uint64_t mNextQueueCheckUs = 0;
      CQueueWatch mQueue;
      bool mLinkThread = false;
      bool mReconnecting = false;
      std::uint64_t mReconnectFromUs = 0;
      client::CSaidToHost mSaid; // issue #720
      bool mSaidLeaving = false;
      /**
       * Issue #721.
       */
      STwoHosts mHosts;
      bool mHasSecondHost = false;
      std::unique_ptr<client::COtherHostWatch> mWatch;
      bool mWatchFailed = false; // no socket for it
      client::CHostComparison mComparison;
      SServerHostChecks mHostChecks; // over every host change
      bool mHostsDiffered = false;   // from the first beat that differs: two games that parted stay apart
      bool mHostsDifferSaid = false;
      std::optional<SServerHostsDiffer> mHostsDifferNews; // for the player, not taken yet
      client::CHeldBeats mHeldBeats;
      bool mHeldSettled = true;                  // the frames held are what the host sent, as far as its checks tell
      bool mResumeOwed = false;                  // `ResumeViews` goes out once the link is connected
      std::optional<std::uint64_t> mWentOnAfter; // asked to go on after this beat's view; until the next view comes
      bool mAskedToGoOn = false;                 // the link that connects now goes to a host that was asked so
      bool mClosed = false;
      std::string mClosedWhy; // the server's words
      CSecondHostRule mSecondHostRule;
      std::uint64_t mSilenceCheckedUs = 0;    // when `ChangeHostIfSilent` last ran
      std::uint64_t mSilenceCountsFromUs = 0; // after this side's own stall: the host's silence counts from here
    };

    /**
     * One server session: the link, the channel the lobby uses over it, the thread that covers the game's stalls.
     */
    struct SServerSession
    {
      SServerSession(
        const std::int32_t uid,
        const net::Token& token,
        const net::SEndpoint& server
      )
        : uid(uid)
        , link(uid, token, server, LinkChannelConfig())
        , channel(link)
      {
        // Issue #529, tests only: a lossy downlink on one machine (net_DebugServerLinkLoss, 0 by default).
        if (moho::net_DebugServerLinkLoss > 0.0f) {
          link.SetTestLoss(moho::net_DebugServerLinkLoss / 100.0, moho::net_DebugServerLinkLossRun);
        }
        if (moho::net_DebugServerLinkDelayMs > 0 || moho::net_DebugServerLinkJitterMs > 0) {
          link.SetTestDelay(
            static_cast<std::uint64_t>(std::max(0, moho::net_DebugServerLinkDelayMs)) * 1000u,
            static_cast<std::uint64_t>(std::max(0, moho::net_DebugServerLinkJitterMs)) * 1000u
          );
        }
      }

      /**
       * The player's channel to the server: the congestion window by `net_ServerLinkCongestion`, the resend timeout
       * restarted by progress by `net_ServerLinkTimeoutFromAck` (issue #529).
       */
      [[nodiscard]] static net::ChannelConfig LinkChannelConfig()
      {
        net::ChannelConfig config;
        config.congestionControl = moho::net_ServerLinkCongestion != 0;
        config.timeoutFromProgress = moho::net_ServerLinkTimeoutFromAck != 0;
        return config;
      }

      SServerSession(const SServerSession&) = delete;
      SServerSession& operator=(const SServerSession&) = delete;

      ~SServerSession()
      {
        StopThreads();
      }

      void StopThreads()
      {
        stopCover.store(true);
        if (stallCover.joinable()) {
          stallCover.join();
        }
        link.StopPumpThread();
      }

      /**
       * Once connected: from here on the link is only touched through `channel`.
       */
      void StartStallCover()
      {
        stallCover = std::thread([this] {
          moho::PlaceNetworkThread();
          while (!stopCover.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(CLinkRelayChannel::kStallCheckMs));
            channel.CoverStall();
          }
        });
      }

      std::int32_t uid;
      net::CClientLink link;
      CLinkRelayChannel channel;
      bool carried = false; // `SServerConnectRequest::carried`
      std::atomic<bool> stopCover{false};
      std::thread stallCover;
    };

    /**
     * Stopped before the end by `StopServerSessionThreads`.
     */
    std::unique_ptr<SServerSession> sSession;
    std::string sSessionPlayerName; // the session's request's `playerName` (empty from the command line)

    /**
     * How long startup waits for the server's answer before telling the player.
     */
    constexpr double kConnectSeconds = 15.0;

    /**
     * A host name's lookup on a thread of its own (the system's resolver blocks, for as long as DNS takes). The thread
     * owns a share of this, so a start given up meanwhile only drops its own share.
     */
    struct SNameLookup
    {
      std::mutex lock;
      bool done = false;
      std::expected<net::SEndpoint, std::string> result = std::unexpected(std::string("not looked up yet"));
    };

    /**
     * Added in our engine implementation (in-game launcher): the stepped start's request, when it began, and its name
     * lookup until done.
     */
    SServerConnectRequest sConnectRequest;
    std::chrono::steady_clock::time_point sConnectStart;
    bool sConnecting = false;
    bool sMeeting = false; // issue #802: the server is one a player hosts, met through both routers
    bool sMoving = false;  // issue #854: this start is `MoveServerSession`'s
    std::string sMoveFailure; // and why the last one came to nothing
    std::shared_ptr<SNameLookup> sLookup;

    /**
     * The endpoint `request` names, or why not; logs the address a host name stands for.
     */
    std::expected<net::SEndpoint, std::string> FindServer(
      const SServerConnectRequest& request,
      const std::expected<net::SEndpoint, std::string>& server
    )
    {
      if (!server) {
        return std::unexpected("Can't find the game server " + request.endpoint + ": " + server.error() + ".");
      }
      if (server->Text() != request.endpoint) {
        scfa::Logf("server session: %s is %s", request.endpoint.c_str(), server->Text().c_str());
      }
      return *server;
    }

    /**
     * Opens the channel to `request`'s server at `server`; why not, or empty.
     */
    std::string OpenSession(
      const SServerConnectRequest& request,
      const net::SEndpoint& server
    )
    {
      sSession = std::make_unique<SServerSession>(request.uid, net::MakeToken(request.token), server);
      sSession->carried = request.carried;
      sSessionPlayerName = request.playerName;
      // SCFA_SERVER_LOCAL_ADDRESS (a test hook, unset for players): the client's socket on that one address (IPv4, or
      // IPv6 in brackets) instead of every address, for a test machine that drops what any-address sockets send.
      net::SEndpoint local;
      if (
        const char* const address = std::getenv(SCFA_ENV("SERVER_LOCAL_ADDRESS")); address != nullptr && *address != 0
      ) {
        if (!net::ParseEndpoint(std::string(address) + ":1", local)) { // the parser wants a port; the system picks one
          return std::string("SCFA_SERVER_LOCAL_ADDRESS isn't an address: ") + address;
        }
        local.port = 0;
      }
      if (auto opened = sSession->link.Open(local); !opened) {
        return "Can't reach the game server: " + opened.error();
      }
      if (net::SEndpoint second; !request.fallback.empty() && net::ParseEndpoint(request.fallback, second)) {
        sSession->channel.SetSecondHost(
          STwoHosts{
            .host = server,
            .second = second,
            .hostName = request.hostName,
            .secondName = request.fallbackName,
            .watchSecond = request.carried,
            .uid = request.uid,
            .token = net::MakeToken(request.token),
            .config = SServerSession::LinkChannelConfig(),
            .local = local
          }
        );
        scfa::Logf("Server session: %s serves this player too", HostText(request.fallbackName, second).c_str());
      }
      return {};
    }

    /**
     * With the server's answer in: why it refused, or empty and the session's lobby UI started.
     */
    std::string FinishSessionStart(
      const std::string& endpoint,
      bool (*const startLobbyUi)()
    )
    {
      if (sSession->link.State() != net::CClientLink::EState::Connected) {
        const auto refusal = sSession->link.Refusal();
        if (refusal == net::EHandshakeRefusal::Version) {
          return "The game server runs another version of the game's network protocol: this game can't play there.";
        }
        if (refusal == net::EHandshakeRefusal::NotAdmitted) {
          return "The game server doesn't admit this player: no seat in its match, or the time to join is over.";
        }
        return "The game server refused this player" +
          (refusal ? " (reason " + std::to_string(static_cast<int>(*refusal)) + ")" : std::string()) + ".";
      }
      scfa::Logf("Server session: connected to %s", endpoint.c_str());
      // Issue #529: from here on a lost link connects again on its own (the first connect has its own limit).
      if (moho::net_ServerReconnect > 0) {
        sSession->link.SetReconnectWindow(static_cast<std::uint64_t>(moho::net_ServerReconnect) * 1'000'000u);
      }
      if (moho::net_ServerLinkThread != 0) {
        sSession->channel.StartLinkThread();
      }
      sSession->channel.KeepAlive(); // the stall cover counts from the game thread's last pump
      sSession->StartStallCover();

      // The front end waits for the server's lobby signals (plan WP2.12): a task the UI side runs takes them and makes
      // the lobby as launcher link's commands would (moho/app/ServerRoomUi.h); `InternalCreateLobby` takes
      // `TakeServerLobbyConnector`.
      if (startLobbyUi == nullptr || !startLobbyUi()) {
        return "Unable to start the lobby.";
      }
      return {};
    }
  } // namespace

  moho::INetConnector* TakeServerLobbyConnector()
  {
    if (sSession == nullptr || !sSession->channel.TakeConnectorSlot()) {
      return nullptr;
    }
    return new CServerRelayConnector(sSession->channel); // `CMatchLobby` destroys it, which frees the slot
  }

  void ReportServerContent(
    moho::RRuleGameRules& rules,
    const std::string& gameMods
  )
  {
    if (sSession == nullptr) {
      return;
    }
    const SContentReport report = MakeContentReport(rules, gameMods);
    const std::vector<std::uint8_t> message = EncodeContentReport(report);
    sSession->channel.SendGameMessage(message);
    scfa::Logf(
      "Server session: content reported: blueprints %016llx, mods %016llx",
      static_cast<unsigned long long>(report.blueprints),
      static_cast<unsigned long long>(report.mods)
    );

    // Plan WP17.8: each mod it runs. The sim mods are the launch's; the UI mods FAF's `lua/mods.lua` `GetUiMods()`
    // lists (each with `uid` and `version`). A Lua without it reports none.
    std::vector<SModEntry> mods;
    for (std::string& uid : ReadModUids(gameMods)) {
      mods.push_back(SModEntry{false, std::move(uid), {}});
    }
    try {
      LuaPlus::LuaState* const state = moho::USER_GetLuaState();
      const LuaPlus::LuaObject module =
        state != nullptr ? moho::SCR_Import(state, "/lua/mods.lua") : LuaPlus::LuaObject{};
      const LuaPlus::LuaObject getUiMods = module.IsTable() ? module["GetUiMods"] : LuaPlus::LuaObject{};
      if (getUiMods.IsFunction()) {
        LuaPlus::LuaFunction<LuaPlus::LuaObject> call(getUiMods);
        LuaPlus::LuaObject list = call();
        for (LuaPlus::LuaTableIterator it(&list, 1); list.IsTable() && !it.m_isDone; it.Next()) {
          LuaPlus::LuaObject info = it.GetValue();
          if (!info.IsTable()) {
            continue;
          }
          const LuaPlus::LuaObject uid = info["uid"];
          const LuaPlus::LuaObject version = info["version"];
          if (uid.IsString()) {
            mods.push_back(
              SModEntry{
                true,
                uid.GetString(),
                version.IsString() || version.IsNumber() ? std::string(version.ToString()) : std::string()
              }
            );
          }
        }
      }
    } catch (const std::exception& error) {
      scfa::Warnf("Server session: the UI mods couldn't be read: %s", error.what());
    }
    sSession->channel.SendGameMessage(EncodeModReport(mods));
    const auto ui = static_cast<std::size_t>(std::count_if(mods.begin(), mods.end(), [](const SModEntry& mod) {
      return mod.ui;
    }));
    scfa::Logf("Server session: mods reported: %zu sim, %zu UI", mods.size() - ui, ui);
  }

  bool TakeServerLobbySignal(
    net::SRoomSignal& signal
  )
  {
    return sSession != nullptr && sSession->channel.TakeSignal(signal);
  }

  void EndServerLobbyPeer(
    const std::int32_t uid
  )
  {
    if (sSession != nullptr) {
      sSession->channel.MarkGone(uid);
    }
  }

  namespace
  {
    /**
     * A lobby message for the server itself, not for another participant.
     */
    bool SendLobbyToServer(
      const std::vector<std::uint8_t>& message
    )
    {
      if (sSession == nullptr) {
        return false;
      }
      std::vector<std::uint8_t> frame;
      net::ByteWriter writer(frame);
      writer.Byte(static_cast<std::uint8_t>(net::ESeatMessage::Lobby));
      writer.Varint(0u); // the server itself
      writer.Bytes(message.data(), message.size());
      sSession->channel.SendLobbyFrame(frame);
      return true;
    }
  } // namespace

  bool SendServerLaunchRequest(
    const std::span<const std::uint8_t> configuration
  )
  {
    return SendLobbyToServer(net::EncodeLaunchRequest(configuration));
  }

  bool SendServerMapPick(
    const std::string_view scenario
  )
  {
    return SendLobbyToServer(net::EncodeMapPick(scenario));
  }

  bool SendServerSetupChange()
  {
    return SendLobbyToServer(net::EncodeSetupChange());
  }

  bool TakeServerGameMessage(
    std::vector<std::uint8_t>& message,
    SMessageArrival* const arrival
  )
  {
    return sSession != nullptr && sSession->channel.TakeGameMessage(message, arrival);
  }

  void KeepServerSessionAlive()
  {
    if (sSession != nullptr) {
      sSession->channel.KeepAlive();
    }
  }

  bool SendServerGameMessage(
    const std::span<const std::uint8_t> message
  )
  {
    if (sSession == nullptr) {
      return false;
    }
    sSession->channel.SendGameMessage(message);
    return true;
  }

  bool SendServerOrder(
    const std::span<const std::uint8_t> message,
    const std::uint32_t session
  )
  {
    return sSession != nullptr && sSession->channel.SendOrder(message, session);
  }

  std::int32_t ServerSessionUid()
  {
    return sMoving ? sConnectRequest.uid : sSession != nullptr ? sSession->uid : 0;
  }

  std::string ServerSessionPlayerName()
  {
    return sMoving ? sConnectRequest.playerName : sSession != nullptr ? sSessionPlayerName : std::string();
  }

  bool ServerSessionUp()
  {
    return sMoving || (sSession != nullptr && sSession->channel.Up());
  }

  std::uint64_t ServerSessionQuietUs()
  {
    return sSession != nullptr ? sSession->channel.QuietUs() : 0u;
  }

  EServerGameEnd ServerSessionEnd(
    std::string* const why
  )
  {
    return sSession != nullptr ? sSession->channel.End(why) : EServerGameEnd::None;
  }

  std::uint32_t ServerSessionReconnects()
  {
    return sSession != nullptr ? sSession->channel.Reconnects() : 0u;
  }

  std::optional<SServerLinkView> ServerSessionLinkView()
  {
    return sSession != nullptr ? sSession->channel.LinkView() : std::nullopt;
  }

  void NoteServerViewHeld(
    const SViewCheck& held,
    const bool settled
  )
  {
    if (sSession != nullptr) {
      sSession->channel.NoteViewHeld(held, settled);
    }
  }

  std::optional<SServerHostsDiffer> TakeServerHostsDiffer()
  {
    return sSession != nullptr ? sSession->channel.TakeHostsDiffer() : std::nullopt;
  }

  SServerHostChecks ServerSessionHostChecks()
  {
    return sSession != nullptr ? sSession->channel.HostChecks() : SServerHostChecks{};
  }

  EServerSessionStart StartServerSessionFromCommandLine(
    bool (*const startLobbyUi)()
  )
  {
    SServerConnectRequest request;
    std::string error;
    switch (ReadServerConnectArgs(request, error)) {
    case EServerConnectArgs::Absent:
      return EServerSessionStart::NotRequested;
    case EServerConnectArgs::Invalid:
      // Issue #536: the reason goes to the log first; the box waits for a click that an unattended run never gives.
      scfa::Warnf("Server session: %s", error.c_str());
      moho::WIN_OkBox("Ack!", error.c_str());
      return EServerSessionStart::Failed;
    case EServerConnectArgs::Valid:
      break;
    }
    std::string told; // the player has seen it; there is no launcher to tell
    return StartServerSession(request, startLobbyUi, told);
  }

  bool ServerSessionStarted()
  {
    return sMoving || sSession != nullptr;
  }

  void StopServerSessionThreads()
  {
    if (sSession == nullptr) {
      return;
    }
    // Issue #720: a carried game closed while its map loads has no driver yet that says so, and the others would wait
    // for this player to load. A game server keeps the seat instead: who closed a stuck load may start the game again.
    CLinkRelayChannel& channel = sSession->channel;
    if (sSession->carried && channel.Up() && !channel.SaidLeaving()) {
      const std::uint8_t leaving = static_cast<std::uint8_t>(net::ESeatMessage::Leaving);
      channel.SendGameMessage(std::span<const std::uint8_t>(&leaving, 1u));
      const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
      while (channel.Up() && channel.UnackedBytes() > 0 && std::chrono::steady_clock::now() < until) {
        channel.KeepAlive();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
    sSession->StopThreads();
  }

  void EndServerSession(
    const int flushMs
  )
  {
    sConnecting = false; // a stepped start still looking up its server's name is given up
    sMoving = false;
    sLookup.reset();
    if (sSession == nullptr) {
      client::ClearServerLaunch();
      return;
    }
    // The player leaves for good (the lobby's Leave, or back to the launcher after the game, where the game's driver
    // said it already): the server frees the seat at once instead of holding it for the reconnect window, so a lobby
    // the last player left ends at once (ServerNet.cpp: a seat gone after `Leaving`; a seat already gone ignores it).
    if (sSession->channel.Up()) {
      const std::uint8_t leaving = static_cast<std::uint8_t>(net::ESeatMessage::Leaving);
      sSession->channel.SendGameMessage(std::span<const std::uint8_t>(&leaving, 1u));
    }
    const auto start = std::chrono::steady_clock::now();
    while (sSession->channel.Up() &&
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() < flushMs) {
      sSession->channel.KeepAlive(); // pumps the link: the reliable messages left go out
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    sSession.reset(); // the stall cover stops with it
    client::ClearServerLaunch();
    scfa::Logf("Server session: ended; the next session is a lockstep one.");
  }

  EServerSessionStart StartServerSession(
    const SServerConnectRequest& request,
    bool (*const startLobbyUi)(),
    std::string& error
  )
  {
    if (sSession != nullptr) {
      error = "a server session is already running";
      return EServerSessionStart::Failed;
    }
    scfa::Logf("Server session requested: %s as player %d", request.endpoint.c_str(), request.uid);
    const auto fail = [&](std::string text) {
      // Issue #536: logged before the box, which waits for a click.
      scfa::Warnf("Server session: %s", text.c_str());
      moho::WIN_OkBox("Ack!", text.c_str());
      error = std::move(text);
      sSession.reset();
      return EServerSessionStart::Failed;
    };

    // Plan WP12.1: the channel first (one handshake, the token), then the lobby over it. This start waits for the
    // server's answer anyway, so a host name is looked up here, waiting too.
    const auto server = FindServer(request, net::ResolveEndpoint(request.endpoint));
    if (!server) {
      return fail(server.error());
    }
    if (std::string why = OpenSession(request, *server); !why.empty()) {
      return fail(std::move(why));
    }
    const auto start = std::chrono::steady_clock::now();
    while (sSession->link.State() == net::CClientLink::EState::Connecting) {
      if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kConnectSeconds) {
        return fail("The game server at " + request.endpoint + " doesn't answer.");
      }
      sSession->link.Pump(NowUs());
      sSession->link.Wait(20);
    }
    if (std::string why = FinishSessionStart(request.endpoint, startLobbyUi); !why.empty()) {
      return fail(std::move(why));
    }
    return EServerSessionStart::Started;
  }

  bool BeginServerSession(
    const SServerConnectRequest& request,
    std::string& error
  )
  {
    if (sSession != nullptr || sConnecting) {
      error = "a server session is already running";
      return false;
    }
    scfa::Logf("Server session requested: %s as player %d", request.endpoint.c_str(), request.uid);
    sConnectRequest = request;
    sConnectStart = std::chrono::steady_clock::now();
    sConnecting = true;
    sMeeting = false;
    // The name is looked up on a thread of its own, so the game's frames go on meanwhile; PollServerSession opens the
    // channel once it is done. An address (no name) is read at once.
    auto lookup = std::make_shared<SNameLookup>();
    sLookup = lookup;
    std::thread([lookup, endpoint = request.endpoint] {
      auto result = net::ResolveEndpoint(endpoint);
      const std::lock_guard<std::mutex> lock(lookup->lock);
      lookup->result = std::move(result);
      lookup->done = true;
    }).detach();
    return true;
  }

  bool MoveServerSession(
    SServerConnectRequest request,
    std::string& error
  )
  {
    if (sSession == nullptr || sConnecting) {
      error = "there is no server session to move";
      return false;
    }
    request.playerName = sSessionPlayerName;
    EndServerSession(100); // the lobby's server frees the seat at once
    sMoving = BeginServerSession(request, error);
    sMoveFailure = sMoving ? std::string() : error;
    return sMoving;
  }

  std::string TakeServerMoveFailure()
  {
    return std::exchange(sMoveFailure, {});
  }

  std::vector<net::SEndpoint> MeetServerSession(
    const std::vector<net::SEndpoint>& stunServers,
    const std::vector<net::SEndpoint>& host
  )
  {
    std::vector<net::SEndpoint> outside;
    if (!sConnecting || sSession == nullptr) {
      return outside;
    }
    sMeeting = true;
    sSession->link.SetStunServers(stunServers);
    sSession->link.AddServerAddresses(host);
    for (const net::CStunProbe::SAnswer& answer : sSession->link.OutsideAddresses()) {
      if (std::ranges::find(outside, answer.outside) == outside.end()) {
        outside.push_back(answer.outside);
      }
    }
    return outside;
  }

  EServerSessionStart PollServerSession(
    bool (*const startLobbyUi)(),
    std::string& error
  )
  {
    if (!sConnecting || (sSession == nullptr && sLookup == nullptr)) {
      sConnecting = false;
      sMoving = false;
      error = "no server session is starting";
      return EServerSessionStart::Failed;
    }
    const auto fail = [&](std::string text) {
      scfa::Logf("Server session: %s", text.c_str());
      error = std::move(text);
      if (std::exchange(sMoving, false)) {
        sMoveFailure = error;
      }
      sSession.reset();
      sLookup.reset();
      sConnecting = false;
      return EServerSessionStart::Failed;
    };
    const bool late =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - sConnectStart).count() > kConnectSeconds;
    if (sLookup != nullptr) {
      std::optional<std::expected<net::SEndpoint, std::string>> looked;
      {
        const std::lock_guard<std::mutex> lock(sLookup->lock);
        if (sLookup->done) {
          looked = sLookup->result;
        }
      }
      if (!looked) {
        if (late) {
          return fail("Can't find the game server " + sConnectRequest.endpoint + ": the name lookup takes too long.");
        }
        return EServerSessionStart::NotRequested; // still looking up
      }
      sLookup.reset();
      const auto server = FindServer(sConnectRequest, *looked);
      if (!server) {
        return fail(server.error());
      }
      if (std::string why = OpenSession(sConnectRequest, *server); !why.empty()) {
        return fail(std::move(why));
      }
      sConnectStart = std::chrono::steady_clock::now(); // the server's answer gets its own time from here
      return EServerSessionStart::NotRequested;
    }
    if (sSession->link.State() == net::CClientLink::EState::Connecting) {
      if (late) {
        if (sSession->link.Refusal()) {
          // Issue #802: one of the server's addresses refused, and none of the others answered.
          return fail(FinishSessionStart(sConnectRequest.endpoint, startLobbyUi));
        }
        if (sMeeting) {
          return fail(
            "The host's PC can't be reached: its network or yours lets no direct connection through. The host can "
            "forward the game's UDP port on the router, or make the game on our servers."
          );
        }
        return fail("The game server at " + sConnectRequest.endpoint + " doesn't answer.");
      }
      sSession->link.Pump(NowUs());
      if (sSession->link.State() == net::CClientLink::EState::Connecting) {
        return EServerSessionStart::NotRequested; // still waiting
      }
    }
    sConnecting = false;
    if (const std::string at = sSession->link.Server().Text(); sMeeting && at != sConnectRequest.endpoint) {
      scfa::Logf("Server session: the server is reached at %s", at.c_str());
    }
    if (std::string why = FinishSessionStart(sConnectRequest.endpoint, startLobbyUi); !why.empty()) {
      return fail(std::move(why));
    }
    sMoving = false;
    return EServerSessionStart::Started;
  }
} // namespace scfa::remote
