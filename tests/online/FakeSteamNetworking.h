// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// A stand-in for the Steam client's networking (online/SteamInterfaces.h) that really carries packets: an account is a
// UDP port on 127.0.0.1, so two of them talk within one test or between two running games. As Steam's symmetric
// connections do, one stands only once both accounts connected to each other. SteamNetworkTests.cpp makes them itself;
// the stand-in steamclient (FakeSteamClient.cpp) has one for the account named by SCFA_FAKE_STEAM_ID, so real games can
// play over it: SCFA_STEAM_CLIENT_LIBRARY names that library, and while the file SCFA_FAKE_STEAM_CUT names exists,
// nothing gets through.

#include "online/SteamInterfaces.h"
#include "platform/PlatformDefines.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <system_error>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <WinSock2.h>
#include <Windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fakesteam
{
  namespace api = scfa::online::steamapi;

  class Networking final : public api::ISteamNetworkingSockets, public api::ISteamNetworkingUtils
  {
  public:
    static constexpr std::uint64_t kFirstAccount = 76561190000000000ull;
    static constexpr std::uint16_t kFirstPort = 41300;

    /**
     * What it answers, and what it saw.
     */
    std::atomic<int> relay{api::kAvailabilityCurrent};
    std::atomic<int> certificate{api::kAvailabilityCurrent};
    std::atomic<bool> cut{false}; ///< nothing gets through, as when Steam's relays are gone
    std::atomic<bool> relayOnly{false}; ///< of the last connection
    std::atomic<bool> hasty{true};      ///< a connection ends after 1 s of silence, not after what the engine asks for
    std::atomic<int> connections{0};
    std::atomic<int> closed{0};
    std::atomic<int> messagesOut{0}; ///< not given back yet

    /**
     * `number`: which account, from 1.
     */
    explicit Networking(
      const int number
    )
      : account_(kFirstAccount + static_cast<std::uint64_t>(number))
    {
#if SCFA_PLATFORM_WINDOWS
      WSADATA data{};
      (void)::WSAStartup(MAKEWORD(2, 2), &data);
#endif
      socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
      const sockaddr_in own = Address(account_);
      bound_ = ::bind(socket_, reinterpret_cast<const sockaddr*>(&own), sizeof(own)) == 0;
#if SCFA_PLATFORM_WINDOWS
      u_long on = 1;
      (void)::ioctlsocket(socket_, FIONBIO, &on);
#else
      (void)::fcntl(socket_, F_SETFL, O_NONBLOCK);
#endif
    }

    ~Networking()
    {
#if SCFA_PLATFORM_WINDOWS
      (void)::closesocket(socket_);
      (void)::WSACleanup();
#else
      (void)::close(socket_);
#endif
    }

    [[nodiscard]] bool Bound() const
    {
      return bound_;
    }
    [[nodiscard]] std::uint64_t Account() const
    {
      return account_;
    }

    api::HSteamNetConnection ConnectP2P(
      const api::NetIdentity& remote,
      int,
      const int count,
      const api::NetConfigValue* const options
    ) override
    {
      bool symmetric = false;
      relayOnly = false;
      std::chrono::milliseconds silence{1000};
      for (int i = 0; i < count; ++i) {
        symmetric = symmetric || (options[i].value == api::kConfigSymmetricConnect && options[i].int32 == 1);
        relayOnly = relayOnly || (options[i].value == api::kConfigIceEnable && options[i].int32 == 0);
        if (!hasty && options[i].value == api::kConfigTimeoutConnected) {
          silence = std::chrono::milliseconds(options[i].int32);
        }
      }
      if (!symmetric || remote.type != api::NetIdentity::kSteamId) {
        return 0;
      }
      std::lock_guard lock(mutex_);
      const api::HSteamNetConnection handle = ++last_;
      Connection& connection = connections_[handle];
      connection.peer = remote.steamId;
      connection.begun = Clock::now();
      connection.heard = connection.begun;
      connection.silence = silence;
      ++connections;
      return handle;
    }

    bool CloseConnection(
      const api::HSteamNetConnection handle,
      int,
      const char*,
      bool
    ) override
    {
      std::lock_guard lock(mutex_);
      const auto it = connections_.find(handle);
      if (it == connections_.end()) {
        return false;
      }
      Put(it->second.peer, kBye, nullptr, 0);
      connections_.erase(it);
      ++closed;
      return true;
    }

    int SendMessageToConnection(
      const api::HSteamNetConnection handle,
      const void* const data,
      const std::uint32_t size,
      int,
      std::int64_t*
    ) override
    {
      std::lock_guard lock(mutex_);
      const auto it = connections_.find(handle);
      if (it == connections_.end() || it->second.state != api::kConnectionConnected) {
        return 3; // k_EResultNoConnection
      }
      Put(it->second.peer, kData, data, size);
      return 1;
    }

    int ReceiveMessagesOnConnection(
      const api::HSteamNetConnection handle,
      api::NetMessage** const messages,
      const int count
    ) override
    {
      std::lock_guard lock(mutex_);
      Pump();
      const auto it = connections_.find(handle);
      if (it == connections_.end()) {
        return -1;
      }
      int given = 0;
      std::vector<std::vector<std::uint8_t>>& waiting = it->second.waiting;
      while (given < count && !waiting.empty()) {
        auto* const message = new api::NetMessage{};
        message->size = static_cast<int>(waiting.front().size());
        auto* const bytes = new std::uint8_t[waiting.front().size() + 1];
        std::memcpy(bytes, waiting.front().data(), waiting.front().size());
        message->data = bytes;
        message->connection = handle;
        message->userData = static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(this));
        message->release = [](api::NetMessage* const m) {
          --reinterpret_cast<Networking*>(static_cast<std::intptr_t>(m->userData))->messagesOut;
          delete[] static_cast<std::uint8_t*>(m->data);
          delete m;
        };
        ++messagesOut;
        waiting.erase(waiting.begin());
        messages[given++] = message;
      }
      return given;
    }

    bool GetConnectionInfo(
      const api::HSteamNetConnection handle,
      api::NetConnectionInfo* const info
    ) override
    {
      std::lock_guard lock(mutex_);
      Pump();
      const auto it = connections_.find(handle);
      if (it == connections_.end()) {
        return false;
      }
      *info = {};
      info->state = it->second.state;
      info->flags = api::kConnectionRelayed;
      std::strcpy(info->endText, "stand-in");
      return true;
    }

    int GetConnectionRealTimeStatus(
      const api::HSteamNetConnection handle,
      api::NetConnectionStatus* const status,
      int,
      void*
    ) override
    {
      std::lock_guard lock(mutex_);
      const auto it = connections_.find(handle);
      if (it == connections_.end()) {
        return 3;
      }
      *status = {};
      status->state = it->second.state;
      status->ping = 7;
      return 1;
    }

    bool GetIdentity(
      api::NetIdentity* const identity
    ) override
    {
      *identity = {};
      identity->type = api::NetIdentity::kSteamId;
      identity->size = 8;
      identity->steamId = account_;
      return true;
    }
    int InitAuthentication() override
    {
      return certificate;
    }
    int GetAuthenticationStatus(
      void*
    ) override
    {
      return certificate;
    }
    int GetRelayNetworkStatus(
      void*
    ) override
    {
      return relay;
    }
    bool CheckPingDataUpToDate(
      float
    ) override
    {
      return true;
    }

    /**
     * Not used by the engine.
     */
    api::HSteamListenSocket CreateListenSocketIP(
      const void*,
      int,
      const api::NetConfigValue*
    ) override
    {
      return 0;
    }
    api::HSteamNetConnection ConnectByIPAddress(
      const void*,
      int,
      const api::NetConfigValue*
    ) override
    {
      return 0;
    }
    api::HSteamListenSocket CreateListenSocketP2P(
      int,
      int,
      const api::NetConfigValue*
    ) override
    {
      return 0;
    }
    int AcceptConnection(
      api::HSteamNetConnection
    ) override
    {
      return 0;
    }
    bool CloseListenSocket(
      api::HSteamListenSocket
    ) override
    {
      return false;
    }
    bool SetConnectionUserData(
      api::HSteamNetConnection,
      std::int64_t
    ) override
    {
      return false;
    }
    std::int64_t GetConnectionUserData(
      api::HSteamNetConnection
    ) override
    {
      return -1;
    }
    void SetConnectionName(
      api::HSteamNetConnection,
      const char*
    ) override
    {}
    bool GetConnectionName(
      api::HSteamNetConnection,
      char*,
      int
    ) override
    {
      return false;
    }
    void SendMessages(
      int,
      api::NetMessage**,
      std::int64_t*,
      bool
    ) override
    {}
    int FlushMessagesOnConnection(
      api::HSteamNetConnection
    ) override
    {
      return 0;
    }
    int GetDetailedConnectionStatus(
      api::HSteamNetConnection,
      char*,
      int
    ) override
    {
      return -1;
    }
    bool GetListenSocketAddress(
      api::HSteamListenSocket,
      void*
    ) override
    {
      return false;
    }
    bool CreateSocketPair(
      api::HSteamNetConnection*,
      api::HSteamNetConnection*,
      bool,
      const api::NetIdentity*,
      const api::NetIdentity*
    ) override
    {
      return false;
    }
    int ConfigureConnectionLanes(
      api::HSteamNetConnection,
      int,
      const int*,
      const std::uint16_t*
    ) override
    {
      return 0;
    }
    api::NetMessage* AllocateMessage(
      int
    ) override
    {
      return nullptr;
    }
    float GetLocalPingLocation(
      void*
    ) override
    {
      return -1;
    }
    int EstimatePingTimeBetweenTwoLocations(
      const void*,
      const void*
    ) override
    {
      return -1;
    }
    int EstimatePingTimeFromLocalHost(
      const void*
    ) override
    {
      return -1;
    }
    void ConvertPingLocationToString(
      const void*,
      char*,
      int
    ) override
    {}
    bool ParsePingLocationString(
      const char*,
      void*
    ) override
    {
      return false;
    }

  private:
    using Clock = std::chrono::steady_clock;

    enum : std::uint8_t
    {
      kHello, ///< the sender connected to the receiver; `1` behind it: and has heard the receiver
      kData,
      kBye,
    };

    struct Connection
    {
      std::uint64_t peer = 0;
      int state = api::kConnectionConnecting;
      Clock::time_point begun;
      Clock::time_point heard;
      Clock::time_point helloAt{};
      std::chrono::milliseconds silence{0}; ///< it ends after this long without a packet
      std::vector<std::vector<std::uint8_t>> waiting;
    };

    static sockaddr_in Address(
      const std::uint64_t account
    )
    {
      sockaddr_in address{};
      address.sin_family = AF_INET;
      address.sin_port = htons(static_cast<std::uint16_t>(kFirstPort + (account - kFirstAccount) % 200));
      address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      return address;
    }

    void Put(
      const std::uint64_t peer,
      const std::uint8_t kind,
      const void* const data,
      const std::size_t size
    )
    {
      if (cut) {
        return;
      }
      std::vector<char> packet(9 + size);
      std::memcpy(packet.data(), &account_, 8);
      packet[8] = static_cast<char>(kind);
      if (size > 0) {
        std::memcpy(packet.data() + 9, data, size);
      }
      const sockaddr_in to = Address(peer);
      (void)::sendto(
        socket_, packet.data(), static_cast<int>(packet.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to)
      );
    }

    void Pump()
    {
      const Clock::time_point now = Clock::now();
      if (cutFile_ != nullptr && now >= cutFileAt_) {
        cutFileAt_ = now + std::chrono::milliseconds(100);
        std::error_code none;
        cut = std::filesystem::exists(cutFile_, none);
      }
      Read(now); // first: a game that stood still finds what came meanwhile, as from Steam's own thread
      for (auto& [handle, connection] : connections_) {
        if (connection.state > api::kConnectionConnected) {
          continue;
        }
        if (now - connection.helloAt > std::chrono::milliseconds(50)) {
          connection.helloAt = now;
          const std::uint8_t heard = connection.heard > connection.begun ? 1 : 0;
          Put(connection.peer, kHello, &heard, 1);
        }
        const auto silence = now - connection.heard;
        if (
          connection.state == api::kConnectionConnected ? silence > connection.silence
                                                        : silence > std::chrono::seconds(15)
        ) {
          connection.state = 5; // k_ESteamNetworkingConnectionState_ProblemDetectedLocally
        }
      }
    }

    void Read(
      const Clock::time_point now
    )
    {
      char packet[4096];
      for (;;) {
        const auto size = ::recv(socket_, packet, sizeof(packet), 0);
        if (size < 9) {
          if (size < 0) {
#if SCFA_PLATFORM_WINDOWS
            if (::WSAGetLastError() == WSAECONNRESET) {
              continue; // an earlier packet found nobody at that port
            }
#endif
            return;
          }
          continue;
        }
        if (cut) {
          continue;
        }
        std::uint64_t from = 0;
        std::memcpy(&from, packet, 8);
        for (auto& [handle, connection] : connections_) {
          if (connection.peer != from || connection.state > api::kConnectionConnected) {
            continue;
          }
          const auto kind = static_cast<std::uint8_t>(packet[8]);
          if (kind == kBye) {
            if (connection.state == api::kConnectionConnected) {
              connection.state = 4; // k_ESteamNetworkingConnectionState_ClosedByPeer
            }
            continue;
          }
          connection.heard = now;
          if (kind == kData) {
            connection.state = api::kConnectionConnected; // the peer has heard us, or it would not send
            connection.waiting.emplace_back(packet + 9, packet + size);
          } else if (size > 9 && packet[9] == 1) {
            connection.state = api::kConnectionConnected;
          }
        }
      }
    }

    const std::uint64_t account_;
    const char* const cutFile_ = std::getenv("SCFA_FAKE_STEAM_CUT");
    Clock::time_point cutFileAt_{};
#if SCFA_PLATFORM_WINDOWS
    SOCKET socket_ = INVALID_SOCKET;
#else
    int socket_ = -1;
#endif
    bool bound_ = false;
    std::mutex mutex_;
    std::map<api::HSteamNetConnection, Connection> connections_;
    api::HSteamNetConnection last_ = 0;
  };
} // namespace fakesteam
