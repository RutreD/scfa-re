// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "IMessageReceiver.h"
#include "legacy/containers/String.h"
#include "platform/Net.h"

namespace moho
{
  struct CMessage;

  struct NetDataSpan
  {
    uint8_t* start{nullptr};
    uint8_t* end{nullptr};

    /**
     * Stores a caller-provided byte span [start, end).
     */
    NetDataSpan(uint8_t* begin, uint8_t* finish) noexcept;

    /**
     * Creates a span over a message's whole wire buffer (header + payload).
     */
    explicit NetDataSpan(const CMessage& message) noexcept;

    /**
     * Returns byte length of [start, end).
     */
    [[nodiscard]]
    size_t size() const noexcept;

    /**
     * Returns span start pointer.
     */
    [[nodiscard]]
    uint8_t* data() const noexcept;
  };

  class INetConnection : public CMessageDispatcher
  {
  public:
    virtual u_long GetAddr() = 0;

    virtual u_short GetPort() = 0;

    virtual float GetPing() = 0;

    virtual float GetTime() = 0;

    virtual void Write(NetDataSpan* data) = 0;

    virtual void Close() = 0;

    virtual fa::string ToString() = 0;

    virtual void ScheduleDestroy() = 0;

    /**
     * Added in our engine implementation: bytes queued here that the other side hasn't let us send yet.
     */
    [[nodiscard]] virtual size_t UnsentBytes()
    {
      return 0;
    }

    /**
     * Added in our engine implementation (issue #1472): whether this peer announced that it acknowledges within
     * net_FastAckDelay (EPeerFeature::FastAck). Until then the connection goes by how long its answers take.
     */
    virtual void SetPeerAcksQuickly(
      bool /*quickly*/
    )
    {}

    /**
     * Queues one whole message (3-byte header + payload) through Write(NetDataSpan*).
     */
    void Write(const CMessage& message);
  };
  // The vtable and `CMessageDispatcher`. A derived connection's own
  // `scfa::DListItem` does not start right after them: its empty `noncopyable`
  // base may not share an address with the one inside
  // `CMessageDispatcher::mLinkages`.
} // namespace moho
