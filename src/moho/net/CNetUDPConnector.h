// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

#include "legacy/thread/Mutex.h"
#include <memory>
#include "CNetUDPConnection.h"
#include "Common.h"
#include "platform/Net.h"
#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/Sync.h"
#include "INetConnector.h"
#include "INetNATTraversalHandler.h"
#include "INetNATTraversalProvider.h"
#include "legacy/containers/Deque.h"
#include "moho/containers/TDatList.h"
#include "platform/Platform.h"
#include "SNetPacket.h"

namespace moho
{
  constexpr uint32_t kReceiveUdpPacketPoolSize = 20;

  /**
   * Remote-created connections not yet accepted or rejected. A lobby holds at
   * most 16 players and drains these every frame.
   */
  constexpr int kMaxPendingUdpConnections = 32;

  /**
   * NAT traversal packets queued for the game thread's next `Pull`.
   */
  constexpr std::size_t kMaxQueuedTraversalPackets = 1024;

  /**
   * Datagrams `ReceiveData` takes in one pass of the connector thread.
   */
  constexpr std::size_t kMaxDatagramsPerReceive = 1024;

  struct SReceivePacket
  {
    SNetPacket* mPacket{nullptr};
    u_long mAddr{0};
    u_short mPort{0};
  };

  /**
   * 16-byte header written before each payload block in .pktlog.
   */
  struct PacketLogRecord
  {
    int64_t timestamp_us{0};
    uint32_t addr{0};        // IPv4 (host order)
    uint16_t len_flags{0};   // low 15 bits = payload len, bit15 (0x8000) = incoming
    uint16_t port{0};        // host-order
  };
  static_assert(offsetof(PacketLogRecord, timestamp_us) == 0x00, "PacketLogRecord::timestamp_us must be +0x00");
  static_assert(offsetof(PacketLogRecord, addr) == 0x08, "PacketLogRecord::addr must be +0x08");
  static_assert(offsetof(PacketLogRecord, len_flags) == 0x0C, "PacketLogRecord::len_flags must be +0x0C");
  static_assert(offsetof(PacketLogRecord, port) == 0x0E, "PacketLogRecord::port must be +0x0E");
  static_assert(sizeof(PacketLogRecord) == 16, "PacketLogRecord must be 16 bytes");

  /*
   * Game Types:
   *
   * Multiplayer - CMatchLobby::LaunchGame
   * Replay - VCR_SetupReplaySession
   * SinglePlayer - WLD_SetupSessionInfo
   * Saved Game - CSavedGame::CreateSinglePlayerSession
   *
   * Session State
   * 0 - None?
   * 1 - Loading?
   * 2 - Started?
   * 3 - SIM Initialized
   * 4 - SIM Started
   * 5 - Game Started
   * 7 - Restart Requested
   * 8 - Session Halted
   */
  class CNetUDPConnector : public INetConnector, public INetNATTraversalHandler
  {
  public:
    /**
     * Releases lists, socket/event, packet pool, NAT provider weak_ptr.
     */
    ~CNetUDPConnector() override;

    /**
     * Initializes connector runtime state, starts worker `Entry` thread, and
     * registers NAT traversal callback with provider.
     */
    CNetUDPConnector(platform::net::Socket sock, std::weak_ptr<INetNATTraversalProvider>& prov);

    /**
     * This does: 1) locks weak_ptr to NAT provider and notifies it with local port 2) clears weak_ptr safely
     * 3) calls a "close/shutdown" on each connection 4) sets a "stopping" flag and signals worker event Once every.
     */
    void Destroy() override;

    /**
     * Returns UDP transport protocol tag for this connector implementation.
     */
    ENetProtocolType GetProtocol() override;

    u_short GetLocalPort() override;

    /**
     * Returns an existing connection for endpoint handshakes or allocates a
     * new outbound connection.
     */
    CNetUDPConnection* Connect(u_long address, u_short port) override;

    /**
     * Added in our engine implementation (issue #232): wakes this connector's thread for datagrams queued by an
     * in-process transport (NetPeerTransport.h).
     */
    void SignalPeerTransportDelivery() noexcept;

    bool FindNextAddress(u_long& outAddress, u_short& outPort) override;

    INetConnection* Accept(u_long address, u_short port) override;

    void Reject(u_long address, u_short port) override;

    /**
     * Drains connector input and NAT traversal queues and dispatches input.
     */
    void Pull() override;

    void Push() override;

    void SelectEvent(HANDLE ev) override;

    /**
     * Logs connector and per-connection diagnostics.
     */
    void Debug() override;

    /**
     * Returns a snapshot view of send/recv stamps from `since` milliseconds up to current connector time.
     */
    SSendStampWindow SnapshotSendStamps(int32_t since) override;

    /**
     * Returns a monotonic microsecond timestamp based on a baseline plus the timer's elapsed time,
     * clamped so it never goes backwards.
     */
    int64_t GetTime();

    static int32_t ChooseTimeout(int32_t current, int32_t choice);

    /**
     * Receives and dispatches UDP packets, recycling unconsumed buffers.
     */
    void ReceiveData();

    /**
     * Added in our engine implementation (issue #232): ReceiveData's
     * per-datagram half.
     */
    void HandleReceivedDatagram(SNetPacket* packet, int n, uint32_t addrHost, uint16_t portHost);

    /**
     * Handles incoming CONNECT packets and creates pending connections.
     */
    void ProcessConnect(const SNetPacket* packet, u_long address, u_short port);

    /**
     * @param direction
     * @param timestampUs
     * @param addressHost
     * @param portHost
     * @param payload
     * @param payloadLen
     */
    void LogPacket(
      int direction,
      std::int64_t timestampUs,
      std::uint32_t addressHost,
      std::uint16_t portHost,
      const void* payload,
      int payloadLen
    );

    /**
     * Signals this connector's socket wake event.
     */
    bool SignalSocketEvent() noexcept;

    /**
     * Relinks a connection's intrusive node to the front of connector list.
     */
    CNetUDPConnection& RelinkConnectionToFront(CNetUDPConnection& connection) noexcept;

    void DisposePacket(SNetPacket* packet);

    /**
     * Initializes outbound NAT traversal message marker (type byte 8).
     */
    void PrepareTraversalMessage(CMessage* msg) override;

    /**
     * Enqueues NAT traversal payload for UDP send to (`address`,`port`) and
     * signals connector event.
     */
    void ReceivePacket(u_long address, u_short port, const char* dat, size_t size) override;

    SNetPacket& NewPacket();

    void Entry();

    int32_t SendData();

  public:
    /**
     * Helper alias used by callsites that map to `DisposePacket`.
     *
     * No standalone FA symbol.
     */
    void AddPacket(SNetPacket* packet);

  public:
    // Vptr(INetConnector)
    // Vptr(INetNATTraversalHandler)

    fa::recursive_mutex lock_;
    platform::net::Socket socket_{platform::net::kInvalidSocket};
    HANDLE event_{nullptr};
    std::weak_ptr<INetNATTraversalProvider> mNatTraversalProvider;
    scfa::DList<CNetUDPConnection> mConnections;
    TDatList<SNetPacket, void> mPacketList;
    uint32_t mPacketPoolSize{0};
    /**
     * FILETIME-based absolute microsecond baseline captured at ctor.
     */
    int64_t mTimeBaseUs{0};
    scfa::time::Timer mTimer;
    /**
     * Monotonic connector time in microseconds (never decreases).
     */
    int64_t mCurrentTimeUs{0};
    /**
     * Worker-thread close/pull coordination flags.
     */
    bool mClosed{false};
    bool mIsPulling{false};
    /**
     * Outbound NAT traversal queue and inbound NAT traversal queue.
     */
    fa::deque<SReceivePacket> mOutboundPackets;
    fa::deque<SReceivePacket> mInboundTraversalPackets;
    /**
     * Optional externally provided wake event for select-style polling.
     */
    HANDLE mSelectedEvent{nullptr};
    /**
     * Rolling send/recv stamp window for diagnostics/snapshot APIs.
     */
    SSendStampBuffer mSendStampBuffer;
    /**
     * Optional packet-log stream (.pktlog).
     */
    FILE* mPacketLogFile{nullptr};
  };
} // namespace moho
