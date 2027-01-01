// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/PortMapping.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>

#include "remote/net/UdpSocket.h"

#if defined(SCFA_PORT_MAPPING)
#include <plum/plum.h>
#endif

// Added in our engine implementation: see PortMapping.h.

namespace scfa::online
{
  namespace
  {
    std::atomic<PortMappingLog> gLog{nullptr};

    /**
     * The kind of an address that is no IPv4 one.
     */
    [[nodiscard]] EAddressKind ClassifyIpv6(
      const remote::net::IpAddress& ip
    )
    {
      if (ip == remote::net::IpAddress{} || ip[0] == 0xFFu) {
        return EAddressKind::Invalid; // `::` and multicast
      }
      if (std::ranges::all_of(ip.begin(), ip.end() - 1, [](const std::uint8_t byte) {
        return byte == 0u;
      })) {
        return ip[15] == 1u ? EAddressKind::Loopback : EAddressKind::Invalid;
      }
      if ((ip[0] & 0xFEu) == 0xFCu) {
        return EAddressKind::Private;
      }
      if (ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0x80u) {
        return EAddressKind::LinkLocal;
      }
      return EAddressKind::Ipv6;
    }
  } // namespace

  void SetPortMappingLog(
    const PortMappingLog sink
  ) noexcept
  {
    gLog.store(sink);
  }

  EAddressKind ClassifyAddress(
    const std::string_view address
  )
  {
    remote::net::IpAddress whole{};
    if (!remote::net::ParseAddress(address, whole)) {
      return EAddressKind::Invalid;
    }
    if (!remote::net::IsIpv4(whole)) {
      return ClassifyIpv6(whole);
    }
    const std::span<const std::uint8_t> ip = std::span(whole).last(4); // an IPv4 address in IPv6's form too
    if (ip[0] == 0u || ip[0] >= 224u) {
      return EAddressKind::Invalid; // "this network", multicast and reserved
    }
    if (ip[0] == 127u) {
      return EAddressKind::Loopback;
    }
    if (ip[0] == 10u || (ip[0] == 172u && (ip[1] & 0xF0u) == 16u) || (ip[0] == 192u && ip[1] == 168u)) {
      return EAddressKind::Private;
    }
    if (ip[0] == 100u && (ip[1] & 0xC0u) == 64u) {
      return EAddressKind::CarrierGrade;
    }
    if (ip[0] == 169u && ip[1] == 254u) {
      return EAddressKind::LinkLocal;
    }
    return EAddressKind::Public;
  }

  SPortMappingResult PortMapping::WaitAnswer(
    const std::chrono::milliseconds limit
  ) const
  {
    std::unique_lock<std::mutex> lock(mLock);
    mChanged.wait_for(lock, limit, [this] {
      return mResult.state != EPortMapping::Pending;
    });
    return mResult;
  }

  void PortMapping::Update(
    const SPortMappingResult& result
  )
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      mResult = result;
    }
    mChanged.notify_all();
  }

#if defined(SCFA_PORT_MAPPING)
  namespace
  {
    /**
     * libplum has one client per process: it starts with the first mapping and ends with the last, after the router
     * was asked to remove it. Its callback finds the mapping by the token it was created with, so a mapping destroyed
     * here is never reached from a late callback.
     */
    std::mutex gPlumLock;
    int gPlumUsers = 0;
    std::mutex gRegistryLock;
    std::map<std::uintptr_t, PortMapping*> gRegistry;
    std::uintptr_t gNextToken = 1;

    void PlumLog(
      const plum_log_level_t level,
      const char* const message
    )
    {
      (void)level;
      if (const PortMappingLog sink = gLog.load(); sink != nullptr && message != nullptr) {
        sink(message);
      }
    }

    [[nodiscard]] SPortMappingResult FromPlum(
      const plum_state_t state,
      const plum_mapping_t* const mapping
    )
    {
      SPortMappingResult out;
      switch (state) {
      case PLUM_STATE_SUCCESS:
        out.state = EPortMapping::Mapped;
        break;
      case PLUM_STATE_FAILURE:
        out.state = EPortMapping::Failed;
        break;
      case PLUM_STATE_PENDING:
        out.state = EPortMapping::Pending;
        break;
      default:
        out.state = EPortMapping::Off;
        break;
      }
      if (mapping == nullptr || out.state != EPortMapping::Mapped) {
        return out;
      }
      switch (mapping->mapping_protocol) {
      case PLUM_MAPPING_PROTOCOL_PCP:
        out.protocol = "PCP";
        break;
      case PLUM_MAPPING_PROTOCOL_NATPMP:
        out.protocol = "NAT-PMP";
        break;
      case PLUM_MAPPING_PROTOCOL_UPNP:
        out.protocol = "UPnP";
        break;
      case PLUM_MAPPING_PROTOCOL_DIRECT:
        out.state = EPortMapping::Direct;
        break;
      default:
        break;
      }
      out.externalHost.assign(
        mapping->external_host, ::strnlen(mapping->external_host, sizeof(mapping->external_host))
      );
      out.externalPort = mapping->external_port;
      return out;
    }

    void PlumCallback(
      const int id,
      const plum_state_t state,
      const plum_mapping_t* const mapping
    )
    {
      (void)id;
      if (mapping == nullptr) {
        return;
      }
      std::lock_guard<std::mutex> lock(gRegistryLock);
      const auto found = gRegistry.find(reinterpret_cast<std::uintptr_t>(mapping->user_ptr));
      if (found != gRegistry.end()) {
        found->second->Update(FromPlum(state, mapping));
      }
    }
  } // namespace

  SPortMappingResult PortMapping::Result() const
  {
    // Asked of libplum, not only taken from its callback: a new local address or a new search for the router puts a
    // forward back to "pending" without calling back.
    if (mUsesPlum && mId >= 0) {
      plum_state_t state = PLUM_STATE_DESTROYED;
      plum_mapping_t mapping{};
      if (plum_query_mapping(mId, &state, &mapping) == PLUM_ERR_SUCCESS) {
        SPortMappingResult now = FromPlum(state, &mapping);
        std::lock_guard<std::mutex> lock(mLock);
        mResult = now;
        return now;
      }
    }
    std::lock_guard<std::mutex> lock(mLock);
    return mResult;
  }

  std::unique_ptr<PortMapping> PortMapping::Start(
    const std::uint16_t port
  )
  {
    std::unique_ptr<PortMapping> made(new PortMapping());
    {
      std::lock_guard<std::mutex> lock(gPlumLock);
      if (gPlumUsers == 0) {
        plum_config_t config{};
        config.log_level = PLUM_LOG_LEVEL_WARN;
        config.log_callback = &PlumLog;
        // Short enough that PCP, then UPnP, then "no router" are all tried before the first listing waits no more.
        config.discover_timeout = 3000;
        config.mapping_timeout = 3000;
        if (plum_init(&config) != PLUM_ERR_SUCCESS) {
          made->mResult.state = EPortMapping::Failed;
          return made;
        }
      }
      ++gPlumUsers;
    }
    made->mUsesPlum = true;
    {
      std::lock_guard<std::mutex> lock(gRegistryLock);
      made->mToken = gNextToken++;
      gRegistry[made->mToken] = made.get();
    }
    made->mResult.state = EPortMapping::Pending;
    plum_mapping_t mapping{};
    mapping.protocol = PLUM_IP_PROTOCOL_UDP;
    mapping.internal_port = port;
    mapping.external_port = port; // a wish: the router may hand out another, which the result then says
    mapping.user_ptr = reinterpret_cast<void*>(made->mToken);
    made->mId = plum_create_mapping(&mapping, &PlumCallback);
    if (made->mId < 0) {
      made->Update(SPortMappingResult{EPortMapping::Failed, {}, {}, 0});
    }
    return made;
  }

  PortMapping::~PortMapping()
  {
    if (!mUsesPlum) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(gRegistryLock);
      gRegistry.erase(mToken);
    }
    std::lock_guard<std::mutex> lock(gPlumLock);
    if (mId >= 0) {
      (void)plum_destroy_mapping(mId);
    }
    if (--gPlumUsers == 0) {
      // Waits while the router is asked to remove the forward (at most the mapping timeout above).
      (void)plum_cleanup();
    }
  }
#else
  SPortMappingResult PortMapping::Result() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mResult;
  }

  std::unique_ptr<PortMapping> PortMapping::Start(
    const std::uint16_t port
  )
  {
    (void)port;
    return nullptr;
  }

  PortMapping::~PortMapping() = default;
#endif
} // namespace scfa::online
