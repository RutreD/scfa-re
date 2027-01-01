// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see SteamNetwork.h.

#include "online/SteamNetwork.h"

#include "online/SteamInterfaces.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <utility>
#include <vector>

namespace scfa::online
{
  namespace
  {
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;

    constexpr int kPort = 0; // Steam's "virtual port", the same at both ends
    constexpr std::int32_t kConnectTimeoutMs = 15000;
    /**
     * As long as Steam hears nothing the game stands still while ICE could carry it, so not Steam's own 10 s.
     */
    constexpr std::int32_t kSilenceTimeoutMs = 5000;
    constexpr auto kReceiveInterval = 1ms;
    constexpr auto kStateInterval = 50ms;
    constexpr auto kPingInterval = 500ms;
    constexpr auto kStatusInterval = 250ms;
    constexpr int kResultOk = 1; // EResult
  } // namespace

  class SteamChannel;

  struct SteamNetwork::Shared
  {
    /**
     * Shared around every call into Steam, exclusive to take the interfaces away. Never held while a callback runs.
     */
    std::shared_mutex api;
    steamapi::ISteamNetworkingSockets* sockets = nullptr;
    steamapi::ISteamNetworkingUtils* utils = nullptr;

    std::function<void(const char*)> log;
    std::function<void()> placeThisThread;

    std::mutex mutex; // the members below
    std::condition_variable wake;
    std::vector<std::shared_ptr<SteamChannel>> channels;
    std::thread receiver;
    bool stop = false;
    bool started = false;
    State state = State::Off;
    std::string address;
    Clock::time_point statusAt{};

    void Log(
      const std::string& line
    ) const
    {
      if (log) {
        log(line.c_str());
      }
    }

    void ReceiveLoop();
  };

  class SteamChannel final : public netlink::ISidePath
  {
  public:
    SteamChannel(
      std::shared_ptr<SteamNetwork::Shared> shared,
      const steamapi::HSteamNetConnection connection,
      std::function<void(const std::uint8_t*, std::size_t)> onData,
      std::function<void(const std::string&)> onLog
    )
      : shared_(std::move(shared))
      , connection_(connection)
      , onData_(std::move(onData))
      , onLog_(std::move(onLog))
    {}

    ~SteamChannel() override
    {
      Close();
    }

    [[nodiscard]] bool IsOpen() const override
    {
      return open_.load();
    }
    [[nodiscard]] bool HasFailed() const override
    {
      return failed_.load();
    }
    [[nodiscard]] double RoundTripMs() const override
    {
      return ping_.load();
    }
    [[nodiscard]] bool IsRelayed() const override
    {
      return relayed_.load();
    }

    bool Send(
      const void* const data,
      const std::size_t size,
      const bool reliable
    ) override
    {
      if (!open_.load()) {
        return false;
      }
      std::shared_lock api(shared_->api);
      return shared_->sockets != nullptr &&
        shared_->sockets->SendMessageToConnection(
          connection_,
          data,
          static_cast<std::uint32_t>(size),
          reliable ? steamapi::kSendReliableNoNagle : steamapi::kSendUnreliableNoNagle,
          nullptr
        ) == kResultOk;
    }

    void Close() override
    {
      if (closed_.exchange(true)) {
        return;
      }
      open_ = false;
      failed_ = true;
      {
        std::lock_guard callback(callback_); // waits for one that runs; none starts after it
      }
      {
        std::lock_guard lock(shared_->mutex);
        std::erase_if(shared_->channels, [this](const std::shared_ptr<SteamChannel>& channel) {
          return channel.get() == this;
        });
      }
      std::shared_lock api(shared_->api);
      if (shared_->sockets != nullptr) {
        (void)shared_->sockets->CloseConnection(connection_, 0, "closed by the game", false);
      }
    }

    /**
     * The interfaces are going: Steam closes the connection itself.
     */
    void Fail()
    {
      open_ = false;
      failed_ = true;
    }

    /**
     * The receiving thread, in turn: with the interfaces held, then the callbacks without them.
     */
    void Collect(
      steamapi::ISteamNetworkingSockets& sockets,
      const bool states,
      const bool pings
    )
    {
      if (failed_.load()) {
        return;
      }
      if (states) {
        CheckState(sockets);
      }
      if (pings && open_.load()) {
        steamapi::NetConnectionStatus status{};
        if (sockets.GetConnectionRealTimeStatus(connection_, &status, 0, nullptr) == kResultOk && status.ping >= 0) {
          ping_ = status.ping;
        }
      }
      if (!open_.load()) {
        return;
      }
      std::array<steamapi::NetMessage*, 32> messages{};
      int count = 0;
      do {
        count = sockets.ReceiveMessagesOnConnection(connection_, messages.data(), static_cast<int>(messages.size()));
        for (int i = 0; i < count; ++i) {
          steamapi::NetMessage& message = *messages[static_cast<std::size_t>(i)];
          const auto* const bytes = static_cast<const std::uint8_t*>(message.data);
          received_.emplace_back(bytes, bytes + std::max(0, message.size));
          message.release(&message);
        }
      } while (count == static_cast<int>(messages.size()));
    }

    void Deliver()
    {
      std::lock_guard callback(callback_);
      if (!closed_.load()) {
        if (!news_.empty() && onLog_) {
          onLog_(news_);
        }
        for (const std::vector<std::uint8_t>& datagram : received_) {
          onData_(datagram.data(), datagram.size());
        }
      }
      news_.clear();
      received_.clear();
    }

  private:
    void CheckState(
      steamapi::ISteamNetworkingSockets& sockets
    )
    {
      steamapi::NetConnectionInfo info{};
      const bool known = sockets.GetConnectionInfo(connection_, &info);
      const int state = known ? info.state : 0;
      if (state == steamapi::kConnectionConnected) {
        relayed_ = (info.flags & steamapi::kConnectionRelayed) != 0;
        open_ = true;
        return;
      }
      open_ = false;
      if (state != steamapi::kConnectionConnecting && state != steamapi::kConnectionFindingRoute) {
        failed_ = true;
        info.endText[sizeof(info.endText) - 1] = '\0';
        news_ = "Steam: connection ended, reason " + std::to_string(info.endReason) + " (" + info.endText + ")";
      }
    }

    const std::shared_ptr<SteamNetwork::Shared> shared_;
    const steamapi::HSteamNetConnection connection_;
    const std::function<void(const std::uint8_t*, std::size_t)> onData_;
    const std::function<void(const std::string&)> onLog_;
    std::mutex callback_; // held while a callback runs
    std::atomic<bool> open_{false};
    std::atomic<bool> failed_{false};
    std::atomic<bool> closed_{false};
    std::atomic<bool> relayed_{false};
    std::atomic<double> ping_{-1.0};
    /**
     * The receiving thread's own.
     */
    std::vector<std::vector<std::uint8_t>> received_;
    std::string news_;
  };

  void SteamNetwork::Shared::ReceiveLoop()
  {
    if (placeThisThread) {
      placeThisThread();
    }
    Clock::time_point statesAt{};
    Clock::time_point pingsAt{};
    std::vector<std::shared_ptr<SteamChannel>> now;
    std::unique_lock lock(mutex);
    while (!stop) {
      if (channels.empty()) {
        wake.wait(lock);
        continue;
      }
      now = channels;
      lock.unlock();
      const Clock::time_point time = Clock::now();
      const bool states = time >= statesAt;
      const bool pings = time >= pingsAt;
      if (states) {
        statesAt = time + kStateInterval;
      }
      if (pings) {
        pingsAt = time + kPingInterval;
      }
      {
        std::shared_lock hold(api);
        if (sockets != nullptr) {
          for (const std::shared_ptr<SteamChannel>& channel : now) {
            channel->Collect(*sockets, states, pings);
          }
        }
      }
      for (const std::shared_ptr<SteamChannel>& channel : now) {
        channel->Deliver();
      }
      now.clear();
      std::this_thread::sleep_for(kReceiveInterval);
      lock.lock();
    }
  }

  const char* SteamNetworkStateName(
    const SteamNetwork::State state
  )
  {
    switch (state) {
    case SteamNetwork::State::Off:
      return "off";
    case SteamNetwork::State::Starting:
      return "starting";
    case SteamNetwork::State::Ready:
      return "ready";
    case SteamNetwork::State::Failed:
      return "failed";
    }
    return "?";
  }

  SteamNetwork::SteamNetwork()
    : shared_(std::make_shared<Shared>())
  {}

  SteamNetwork::~SteamNetwork()
  {
    Detach();
    std::thread receiver;
    {
      std::lock_guard lock(shared_->mutex);
      shared_->stop = true;
      receiver = std::move(shared_->receiver);
    }
    shared_->wake.notify_all();
    if (receiver.joinable()) {
      receiver.join();
    }
  }

  void SteamNetwork::SetCallbacks(
    std::function<void(const char*)> log,
    std::function<void()> placeThisThread
  )
  {
    shared_->log = std::move(log);
    shared_->placeThisThread = std::move(placeThisThread);
  }

  bool SteamNetwork::Attach(
    steamapi::ISteamNetworkingSockets* const sockets,
    steamapi::ISteamNetworkingUtils* const utils
  )
  {
    if (sockets == nullptr || utils == nullptr) {
      shared_->Log("steam: this Steam client has no networking for games");
      return false;
    }
    std::unique_lock api(shared_->api);
    shared_->sockets = sockets;
    shared_->utils = utils;
    std::lock_guard lock(shared_->mutex);
    shared_->state = State::Starting;
    shared_->started = false;
    shared_->address.clear();
    return true;
  }

  void SteamNetwork::Detach()
  {
    std::vector<std::shared_ptr<SteamChannel>> channels;
    {
      std::unique_lock api(shared_->api);
      std::lock_guard lock(shared_->mutex);
      if (shared_->sockets != nullptr) {
        for (const std::shared_ptr<SteamChannel>& channel : shared_->channels) {
          channel->Fail();
        }
      }
      shared_->sockets = nullptr;
      shared_->utils = nullptr;
      shared_->state = State::Off;
      shared_->address.clear();
      channels = std::move(shared_->channels);
      shared_->channels.clear();
    }
    // The last references may go here, outside the locks Close takes.
  }

  void SteamNetwork::Start()
  {
    {
      std::lock_guard lock(shared_->mutex);
      if (shared_->started || shared_->state == State::Off) {
        return;
      }
      shared_->started = true;
    }
    std::shared_lock api(shared_->api);
    if (shared_->sockets != nullptr) {
      (void)shared_->sockets->InitAuthentication();
      (void)shared_->utils->CheckPingDataUpToDate(1e10f);
    }
  }

  SteamNetwork::State SteamNetwork::GetState()
  {
    Start();
    {
      std::lock_guard lock(shared_->mutex);
      const Clock::time_point now = Clock::now();
      if (shared_->state == State::Off || now < shared_->statusAt) {
        return shared_->state;
      }
      shared_->statusAt = now + kStatusInterval;
    }
    State state = State::Off;
    std::string address;
    {
      std::shared_lock api(shared_->api);
      if (shared_->sockets != nullptr) {
        const int relay = shared_->utils->GetRelayNetworkStatus(nullptr);
        const int account = shared_->sockets->GetAuthenticationStatus(nullptr);
        // -10 is Steam trying again; worse than that it has given up for now.
        state = relay == steamapi::kAvailabilityCurrent && account == steamapi::kAvailabilityCurrent ? State::Ready
          : relay < -10 || account < -10                                                             ? State::Failed
                                                                                                     : State::Starting;
        steamapi::NetIdentity identity{};
        if (state == State::Ready) {
          if (shared_->sockets->GetIdentity(&identity) && identity.type == steamapi::NetIdentity::kSteamId) {
            address = std::to_string(identity.steamId);
          } else {
            state = State::Starting;
          }
        }
      }
    }
    State before = State::Off;
    {
      std::lock_guard lock(shared_->mutex);
      if (shared_->state == State::Off) {
        return State::Off; // detached meanwhile
      }
      before = std::exchange(shared_->state, state);
      shared_->address = address;
    }
    if (before != state) {
      shared_->Log(std::string("steam: networking ") + SteamNetworkStateName(state));
    }
    return state;
  }

  std::string SteamNetwork::LocalAddress()
  {
    (void)GetState();
    std::lock_guard lock(shared_->mutex);
    return shared_->address;
  }

  bool SteamNetwork::MayCome()
  {
    const State state = GetState();
    return state == State::Starting || state == State::Ready;
  }

  std::shared_ptr<netlink::ISidePath> SteamNetwork::Connect(
    const std::string& peerAddress,
    const bool relayOnly,
    std::function<void(const std::uint8_t*, std::size_t)> onData,
    std::function<void(const std::string&)> onLog
  )
  {
    std::uint64_t id = 0;
    const char* const end = peerAddress.data() + peerAddress.size();
    const auto parsed = std::from_chars(peerAddress.data(), end, id);
    if (parsed.ec != std::errc{} || parsed.ptr != end || id == 0 || peerAddress == LocalAddress()) {
      if (onLog) {
        onLog("Steam: the peer's Steam account can't be connected to");
      }
      return nullptr;
    }
    std::shared_ptr<SteamChannel> channel;
    {
      std::shared_lock api(shared_->api);
      if (shared_->sockets == nullptr) {
        return nullptr;
      }
      steamapi::NetIdentity peer{};
      peer.type = steamapi::NetIdentity::kSteamId;
      peer.size = static_cast<int>(sizeof(peer.steamId));
      peer.steamId = id;
      const auto option = [](const int value, const std::int32_t number) {
        steamapi::NetConfigValue config{};
        config.value = value;
        config.type = steamapi::kConfigInt32;
        config.int32 = number;
        return config;
      };
      std::array options = {
        option(steamapi::kConfigSymmetricConnect, 1),
        option(steamapi::kConfigTimeoutInitial, kConnectTimeoutMs),
        option(steamapi::kConfigTimeoutConnected, kSilenceTimeoutMs),
        option(steamapi::kConfigIceEnable, 0),
      };
      // Without relayOnly the last is left out: the account's own setting decides.
      const int count = static_cast<int>(options.size()) - (relayOnly ? 0 : 1);
      const steamapi::HSteamNetConnection connection = shared_->sockets->ConnectP2P(peer, kPort, count, options.data());
      if (connection == 0) {
        return nullptr;
      }
      channel = std::make_shared<SteamChannel>(shared_, connection, std::move(onData), std::move(onLog));
      std::lock_guard lock(shared_->mutex);
      shared_->channels.push_back(channel);
      if (!shared_->receiver.joinable() && !shared_->stop) {
        // The loop ends before the thread is joined, so it needs no reference of its own.
        shared_->receiver = std::thread([shared = shared_.get()] {
          shared->ReceiveLoop();
        });
      }
    }
    shared_->wake.notify_all();
    return channel;
  }
} // namespace scfa::online
