// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

// Added in our engine implementation (issue #802): the home router forwards a UDP port to this computer while a game
// the player hosts runs, asked by UPnP-IGD, NAT-PMP or PCP (libplum, cmake/deps/libplum), so other players reach the
// server without a forward made by hand. Builds without libplum (Android, which hosts no server) map nothing.

namespace scfa::online
{
  enum class EPortMapping
  {
    Off,     ///< not asked for, or not in this build
    Pending, ///< asking the router
    Mapped,  ///< the router forwards the port
    Direct,  ///< this computer has the outside address itself: nothing to map
    Failed,  ///< no router answered, or it refused
  };

  struct SPortMappingResult
  {
    EPortMapping state = EPortMapping::Off;
    std::string protocol;           ///< "UPnP", "NAT-PMP", "PCP"; empty when nothing was mapped
    std::string externalHost;       ///< the outside address the router reports
    std::uint16_t externalPort = 0; ///< the outside port players reach
  };

  /**
   * The kind of an address, for what a router's or a STUN server's answer says about the network in between.
   */
  enum class EAddressKind
  {
    Invalid,
    Public,
    Private,      ///< 10/8, 172.16/12, 192.168/16; fc00::/7
    CarrierGrade, ///< 100.64/10: the provider's own NAT
    LinkLocal,    ///< 169.254/16; fe80::/10
    Loopback,
    Ipv6, ///< an IPv6 address of none of these kinds
  };
  [[nodiscard]] EAddressKind ClassifyAddress(std::string_view address);

  /**
   * Where libplum's warnings go (the launcher's log); none: they are dropped.
   */
  using PortMappingLog = void (*)(const char* message);
  void SetPortMappingLog(PortMappingLog sink) noexcept;

  class PortMapping
  {
  public:
    /**
     * Asks the router to forward UDP `port` (the same port outside); nullptr in a build that can't.
     */
    [[nodiscard]] static std::unique_ptr<PortMapping> Start(std::uint16_t port);
    /**
     * Removes the forward.
     */
    ~PortMapping();
    PortMapping(const PortMapping&) = delete;
    PortMapping& operator=(const PortMapping&) = delete;

    [[nodiscard]] SPortMappingResult Result() const;
    /**
     * Waits until the router has answered (no longer Pending) or `limit` passes; the result then.
     */
    [[nodiscard]] SPortMappingResult WaitAnswer(std::chrono::milliseconds limit) const;

    /**
     * For libplum's callback, on its own thread.
     */
    void Update(const SPortMappingResult& result);

  private:
    PortMapping() = default;

    /**
     * A build without libplum, as Android's, has no use for these three.
     */
    [[maybe_unused]] int mId = -1;
    [[maybe_unused]] std::uintptr_t mToken = 0; ///< how libplum's callback finds this mapping
    [[maybe_unused]] bool mUsesPlum = false;
    mutable std::mutex mLock;
    mutable std::condition_variable mChanged;
    mutable SPortMappingResult mResult; // Result() refreshes it from libplum
  };
} // namespace scfa::online
