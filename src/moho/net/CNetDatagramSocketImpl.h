// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "INetDatagramSocket.h"
#include "platform/Net.h"

namespace moho
{
  /**
   * Log/code strings:
   *  - CNetDatagramSocketImpl::Send: send() failed: %s
   *  - CNetBroadcastSocketImpl::Pull: recv() failed: %s
   */
  class CNetDatagramSocketImpl : public INetDatagramSocket
  {
  public:
    /**
     * CNetDatagramSocketImpl
     *
     * Closes UDP socket/event resources and tears down datagram socket object.
     */
    ~CNetDatagramSocketImpl() override;

    /**
     * Broadcast helper that forwards to `Send(..., -1, port)`.
     */
    void SendDefault(CMessage* msg, u_short port) override;

    /**
     * Sends one datagram packet to target IPv4 address/port and logs
     * truncation or Winsock send failures.
     */
    void Send(CMessage* msg, u_long address, u_short port) override;

    /**
     * void () Drains non-blocking UDP receive queue and dispatches each datagram to `INetDatagramHandler`.
     */
    void Pull() override;

    /**
     * HANDLE ()
     *
     * Lazily creates/socket-binds a WSA event object for `FD_READ`.
     */
    HANDLE CreateEvent() override;

    /**
     * Initializes handler/socket/event fields for datagram-socket objects.
     * The same field-init lane is also emitted inline in `NET_OpenDatagramSocket`.
     */
    CNetDatagramSocketImpl(INetDatagramHandler* handler, platform::net::Socket sock);

  private:
    INetDatagramHandler* mDatagramHandler{nullptr};
    platform::net::Socket mSocket{platform::net::kInvalidSocket};
    HANDLE mEvent{nullptr};
  };
} // namespace moho
