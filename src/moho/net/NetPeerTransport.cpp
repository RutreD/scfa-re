// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/NetPeerTransport.h"

#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#include "moho/net/CNetUDPConnector.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  std::atomic<int> gNetPeerTransports{0};

  namespace
  {
    using AddressKey = std::pair<std::uint32_t, std::uint16_t>;

    struct ConnectorEntry
    {
      std::map<AddressKey, std::shared_ptr<INetPeerTransport>> transports;
      std::vector<SNetDeliveredDatagram> delivered;
      std::uint64_t dropped = 0; // issue #805: what came while the queue was full
    };

    /**
     * What came before a connector sent to the address.
     */
    struct Held
    {
      std::vector<SNetDeliveredDatagram> datagrams;
      std::uint64_t dropped = 0;
    };

    constexpr std::size_t kMaxDelivered = 4096; // like the socket's receive buffer
    constexpr std::size_t kMaxHeld = 256;

    /**
     * Built on first use and never destroyed: a connector's thread may use
     * the table until it ends, and then deletes its connector, whose
     * destructor forgets it here; both can happen while the process exits
     * (the game's WinMain and the Linux client's main return without
     * waiting for connector threads).
     */
    struct TransportTable
    {
      std::mutex lock;
      /**
       * Key nullptr: transports for every connector.
       */
      std::map<const CNetUDPConnector*, ConnectorEntry> connectors;
      /**
       * For those: the connector that sent to the address first, and what
       * arrived before it did.
       */
      std::map<AddressKey, CNetUDPConnector*> anySender;
      std::map<AddressKey, Held> held;
    };

    [[nodiscard]] TransportTable& Table()
    {
      static TransportTable* const table = new TransportTable();
      return *table;
    }

    /**
     * The table's lock held. The connector's destructor forgets its entry
     * first, so a connector found in the table is alive.
     */
    void QueueLocked(
      TransportTable& table,
      CNetUDPConnector* connector,
      SNetDeliveredDatagram d
    )
    {
      const auto c = table.connectors.find(connector);
      if (c == table.connectors.end()) {
        return;
      }
      if (c->second.delivered.size() >= kMaxDelivered) {
        ++c->second.dropped;
        return;
      }
      c->second.delivered.push_back(std::move(d));
      connector->SignalPeerTransportDelivery();
    }
  } // namespace

  void NET_SetPeerTransport(
    CNetUDPConnector* connector,
    const std::uint32_t addrHost,
    const std::uint16_t portHost,
    std::shared_ptr<INetPeerTransport> transport
  )
  {
    TransportTable& table = Table();
    std::lock_guard lock(table.lock);
    auto& transports = table.connectors[connector].transports;
    const AddressKey key = std::make_pair(addrHost, portHost);
    const auto it = transports.find(key);
    if (it != transports.end()) {
      transports.erase(it);
      gNetPeerTransports.fetch_sub(1);
    }
    if (connector == nullptr) {
      table.anySender.erase(key);
      table.held.erase(key);
    }
    if (transport) {
      transports.emplace(key, std::move(transport));
      gNetPeerTransports.fetch_add(1);
    }
  }

  bool NET_PeerTransportOffersGameChannel(
    const CNetUDPConnector* connector,
    const std::uint32_t addrHost,
    const std::uint16_t portHost,
    scfa::remote::net::ChannelKeys& keys,
    bool& keyed
  )
  {
    keyed = false;
    std::shared_ptr<INetPeerTransport> transport;
    {
      TransportTable& table = Table();
      std::lock_guard lock(table.lock);
      const AddressKey key = std::make_pair(addrHost, portHost);
      for (const CNetUDPConnector* owner : {connector, static_cast<const CNetUDPConnector*>(nullptr)}) {
        const auto c = table.connectors.find(owner);
        if (c == table.connectors.end()) {
          continue;
        }
        const auto it = c->second.transports.find(key);
        if (it != c->second.transports.end()) {
          transport = it->second;
          break;
        }
      }
    }
    return transport && transport->OffersGameChannel(keys, keyed);
  }

  bool NET_SendThroughPeerTransport(
    const CNetUDPConnector* connector,
    const std::uint32_t addrHost,
    const std::uint16_t portHost,
    const void* data,
    const std::size_t size
  )
  {
    std::shared_ptr<INetPeerTransport> transport;
    {
      TransportTable& table = Table();
      std::lock_guard lock(table.lock);
      const AddressKey key = std::make_pair(addrHost, portHost);
      const auto c = table.connectors.find(connector);
      if (c != table.connectors.end()) {
        const auto it = c->second.transports.find(key);
        if (it != c->second.transports.end()) {
          transport = it->second;
        }
      }
      if (!transport) {
        const auto any = table.connectors.find(nullptr);
        if (any == table.connectors.end()) {
          return false;
        }
        const auto it = any->second.transports.find(key);
        if (it == any->second.transports.end()) {
          return false;
        }
        transport = it->second;
        // The first connector to send here receives from here.
        auto* sender = const_cast<CNetUDPConnector*>(connector);
        if (table.anySender.emplace(key, sender).second) {
          table.connectors[sender];
          const auto held = table.held.find(key);
          if (held != table.held.end()) {
            for (SNetDeliveredDatagram& d : held->second.datagrams) {
              QueueLocked(table, sender, std::move(d));
            }
            table.connectors[sender].dropped += held->second.dropped;
            table.held.erase(held);
          }
        }
      }
    }
    transport->SendDatagram(data, size);
    return true;
  }

  void NET_DeliverFromPeerTransport(
    CNetUDPConnector* connector,
    const std::uint32_t addrHost,
    const std::uint16_t portHost,
    const void* data,
    const std::size_t size
  )
  {
    SNetDeliveredDatagram d;
    d.addrHost = addrHost;
    d.portHost = portHost;
    d.bytes.assign(static_cast<const unsigned char*>(data), static_cast<const unsigned char*>(data) + size);

    TransportTable& table = Table();
    std::lock_guard lock(table.lock);
    if (connector == nullptr) {
      const AddressKey key = std::make_pair(addrHost, portHost);
      const auto sender = table.anySender.find(key);
      if (sender == table.anySender.end()) {
        Held& held = table.held[key];
        if (held.datagrams.size() < kMaxHeld) {
          held.datagrams.push_back(std::move(d));
        } else {
          ++held.dropped;
        }
        return;
      }
      connector = sender->second;
    }
    QueueLocked(table, connector, std::move(d));
  }

  void NET_TakeDeliveredDatagrams(
    const CNetUDPConnector* connector,
    std::vector<SNetDeliveredDatagram>& out
  )
  {
    TransportTable& table = Table();
    std::lock_guard lock(table.lock);
    const auto c = table.connectors.find(connector);
    if (c == table.connectors.end()) {
      return;
    }
    out.swap(c->second.delivered);
    c->second.delivered.clear();
  }

  void NET_ForgetPeerTransports(
    const CNetUDPConnector* connector
  )
  {
    std::uint64_t dropped = 0;
    {
      TransportTable& table = Table();
      std::lock_guard lock(table.lock);
      for (auto it = table.anySender.begin(); it != table.anySender.end();) {
        it = it->second == connector ? table.anySender.erase(it) : std::next(it);
      }
      const auto c = table.connectors.find(connector);
      if (c == table.connectors.end()) {
        return;
      }
      dropped = c->second.dropped;
      gNetPeerTransports.fetch_sub(static_cast<int>(c->second.transports.size()));
      table.connectors.erase(c);
    }
    if (dropped != 0) {
      scfa::Logf(
        "NET: %llu datagrams from peers were dropped: too many waited for this game",
        static_cast<unsigned long long>(dropped)
      );
    }
  }
} // namespace moho
