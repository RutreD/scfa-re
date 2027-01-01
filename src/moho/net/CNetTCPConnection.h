// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "CMessage.h"
#include "scfa/core/streams/PipeStream.h"
#include "scfa/core/time/Timer.h"
#include "INetConnection.h"
#include "scfa/core/containers/DList.h"
#include "NetConstants.h"
#include "NetTransportEnums.h"
#include "platform/Net.h"
#include "platform/Platform.h"

namespace moho
{
  class CNetTCPConnector;

  /**
   * `noncopyable` base at the same offset -- the connector's ring node.
   */
  class CNetTCPConnection : public INetConnection, public scfa::DListItem<CNetTCPConnection>
  {
  public:
    /**
     * Returns remote IPv4 address in host byte order.
     */
    u_long GetAddr() override;

    /**
     * Returns remote TCP port in host byte order.
     */
    u_short GetPort() override;

    /**
     * Returns current TCP connection state enum lane.
     */
    [[nodiscard]] ENetConnectionState GetState() const noexcept;

    /**
     * Attaches an accepted socket and transitions state to establishing.
     */
    void AdoptSocketAndSetEstablishing(platform::net::Socket socket) noexcept;

    /**
     * Returns fixed placeholder ping value used by legacy TCP path.
     */
    float GetPing() override;

    /**
     * Returns elapsed time in milliseconds since last timer reset.
     */
    float GetTime() override;

    /**
     * Queues span bytes into outbound pipe stream.
     */
    void Write(NetDataSpan* data) override;

    /**
     * Added in our engine implementation: what `Write` took and the socket hasn't.
     */
    [[nodiscard]] size_t UnsentBytes() override;

    /**
     * Closes outbound direction for this connection.
     */
    void Close() override;

    /**
     * Returns "host:port" textual identity for logs/debug.
     */
    fa::string ToString() override;

    /**
     * Marks connection for deferred destroy.
     */
    void ScheduleDestroy() override;

    /**
     * Initializes TCP connection object and links it into connector list.
     */
    CNetTCPConnection(
      CNetTCPConnector* connector,
      platform::net::Socket socket,
      u_long address,
      u_short port,
      ENetConnectionState state
    );

    /**
     * Closes socket/streams and unlinks from connector intrusive list.
     */
    ~CNetTCPConnection();

    /**
     * Polls socket input/connect state and dispatches buffered messages.
     */
    void Pull();

    /**
     * Flushes outbound stream bytes to socket and handles send-side shutdown.
     */
    void Push();

  public:
    CNetTCPConnector* mConnector{nullptr};
    platform::net::Socket mSocket{platform::net::kInvalidSocket};
    u_long mAddr{0};
    u_short mPort{0};
    ENetConnectionState mState{kNetStatePending};
    scfa::time::Timer mTimer;
    scfa::PipeStream mInputStream;
    scfa::PipeStream mOutputStream;
    char mSendBuffer[kNetIoBufferSize]{};
    std::uint32_t mSendBufferSize{0};
    std::uint8_t mHasShutdownOutput{0};
    CMessage mDatagram;
    std::uint8_t mPushFailed{0};
    std::uint8_t mPullFailed{0};
    std::uint8_t mScheduleDestroy{0};
    /**
     * Set once the locally injected LOBMSG_ConnMade has been dispatched.
     */
    std::uint8_t mDispatchedConnMade{0};
  };
} // namespace moho
