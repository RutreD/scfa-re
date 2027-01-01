// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "CClientBase.h"
#include "IMessageReceiver.h"

namespace moho
{
  class INetConnection;

  class CNetClient : public CClientBase, public IMessageReceiver
  {
  public:
    /**
     * Builds a network-backed client and registers its receiver ranges
     * on the underlying net-connection dispatcher.
     */
    CNetClient(
      int32_t index,
      CClientManagerImpl* manager,
      const char* name,
      int32_t ownerId,
      BVIntSet& commandSources,
      uint32_t sourceId,
      INetConnection* connection
    );

    ~CNetClient() override;

    /**
     * Returns transport ping metric, or `0.0f` when no connection is bound.
     */
    float GetStatusMetricA() override;

    /**
     * Returns transport elapsed-time metric, or `-1.0f` when disconnected.
     */
    float GetStatusMetricB() override;

    /**
     * Sends one message to the bound connection while recording outbound
     * send-stamp stats.
     */
    void Process(CMessage& msg) override;

    /**
     * Schedules underlying connection teardown and clears local pointer.
     */
    void Open() override;

    /**
     * Dumps net-client header line, then delegates to base debug dump.
     */
    void Debug() override;

    /**
     * Receives inbound network message traffic, stamps it as inbound,
     * and forwards into shared client-base message processing.
     */
    void ReceiveMessage(CMessage* message, CMessageDispatcher* dispatcher) override;

    /**
     * Added in our engine implementation (issue #275): the peer restarted and reconnected; its old link goes and
     * `connection` takes its place. Takes the manager lock.
     */
    void ReplaceConnection(INetConnection* connection);

    /**
     * Added in our engine implementation (issue #275): whether `message` says this peer's link was lost in a game that
     * keeps the seat for it, which is then noted. Under the manager lock.
     */
    [[nodiscard]] bool HoldsSeat(CMessage& message);

  public:
    INetConnection* mConnection{nullptr};
  };
} // namespace moho
