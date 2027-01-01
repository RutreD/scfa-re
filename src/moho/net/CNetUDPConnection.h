// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include <memory>
#include <string>
#include "platform/Net.h"
#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/containers/DList.h"
#include "scfa/core/streams/PipeStream.h"
#include "scfa/core/streams/ZLibOutputFilterStream.h"
#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/NonCopyable.h"
#include "INetConnection.h"
#include "INetConnector.h"
#include "LateAnswers.h"
#include "legacy/containers/String.h"
#include "SNetPacket.h"

namespace moho
{
  /**
   * Forward declarations
   */
  class INetNATTraversalProvider;
  class CNetUDPConnector;

  /**
   * `noncopyable` base at the same offset -- the connector's ring node.
   */
  class CNetUDPConnection : public INetConnection, public scfa::DListItem<CNetUDPConnection>
  {
  public:
    u_long GetAddr() override;

    uint16_t GetPort() override;

    float GetPing() override;

    float GetTime() override;

    void Write(NetDataSpan* data) override;

    void Close() override;

    fa::string ToString() override;

    void ScheduleDestroy() override;

    /**
     * Added in our engine implementation (issue #275).
     *
     * Sets how many packets this link may have on the way, in both directions.
     */
    void SetWindow(uint16_t window);

    CNetUDPConnection(CNetUDPConnector& connector, u_long address, u_short port, ENetConnectionState state);

    virtual ~CNetUDPConnection();

    /**
     * Initialize receive-side filter stream according to compression method.
     */
    void CreateFilterStream();

    bool ProcessConnect(const SNetPacket* pack);

    void ProcessAnswer(const SNetPacket* pack);

    /**
     * Returns current UDP connection state enum lane.
     */
    [[nodiscard]] ENetConnectionState GetConnectionState() const noexcept;

    /**
     * Returns true while state is before errored (`< kNetStateErrored`).
     */
    [[nodiscard]] bool IsBeforeErroredState() const noexcept;

    /**
     * Returns whether destroy was already requested.
     */
    [[nodiscard]] bool IsDestroyScheduled() const noexcept;

    /**
     * Returns whether this connection is already fully destroyed.
     */
    [[nodiscard]] bool IsDestroyedFlagSet() const noexcept;

    bool ProcessAckInternal(const SNetPacket* packet);

    /**
     * Added in our engine implementation (issue #237): early resend of packets
     * the peer's early mask shows 3 later packets past (net_FastRetransmit).
     */
    void FastRetransmitFromMask(uint16_t expected, uint32_t earlyMask);

    void ProcessData(SNetPacket* packet);

    bool ProcessAck(const SNetPacket* packet);

    [[nodiscard]] size_t UnsentBytes() override;

    void SetPeerAcksQuickly(bool quickly) override;

    /**
     * Added in our engine implementation (issue #1472): whether the first resend waits for a peer that keeps its
     * acknowledgements back, by its announcement or else by its answers so far.
     */
    [[nodiscard]] bool PeerAcksLate() const;

    bool ProcessKeepAlive(const SNetPacket* packet);

    bool ProcessGoodbye(const SNetPacket* packet);

    int64_t CalcResendDelay(const SNetPacket* packet) const;
    int64_t CalcResendDelayForCount(int resendCount) const;
    [[nodiscard]] float QuickResendMs() const;
    [[nodiscard]] float PatientResendMs() const;
    [[nodiscard]] int ShippedResendMs(int resendCount) const;

    int GetSentTime(int64_t time);

    /**
     * Helper extracted from inlined connector send loop.
     */
    int GetBacklogTimeout(int64_t time, int32_t& timeout);

    [[nodiscard]]
    int TimeSince(int64_t time) const;

    int SendData();

    template <class T>
    constexpr T ChooseTimeout(
      T cur,
      T candidate
    )
    {
      const T inf = static_cast<T>(-1);
      if (cur == inf) {
        return candidate;
      }
      if (candidate == inf) {
        return cur;
      }
      using U = std::make_unsigned_t<T>;
      return (static_cast<U>(candidate) >= static_cast<U>(cur)) ? cur : candidate;
    }

    bool HasPacketWaiting(int64_t nowUs);

    SNetPacket* ReadPacket();

    [[nodiscard]]
    SNetPacket& NewConnectPacket() const;

    [[nodiscard]]
    SNetPacket& NewAnswerPacket() const;

    [[nodiscard]]
    SNetPacket& NewGoodbyePacket() const;

    [[nodiscard]]
    SNetPacket& NewPacket(bool inherit, int size, EPacketType state) const;

    void SendPacket(SNetPacket* packet);

    void FlushInput();

    /**
     * Helper extracted from inlined connector push loop.
     */
    bool FlushOutput();

    void DispatchFromInput();

    void Debug();

    /**
     * Added in our engine implementation, game channel (net_GameChannel, NetGameChannel.cpp): with a peer transport
     * that offers it (NetPeerTransport.h).
     */
    [[nodiscard]] bool InGameChannel() const;
    /**
     * One game channel datagram from this connection's peer. Caller holds the connector lock.
     */
    void ProcessGameChannelDatagram(const std::uint8_t* data, std::size_t size);
    /**
     * Issue #805: what the game channel took from the peer and what it turned away, by reason, its state and what of
     * the stream the peer has not acknowledged; empty when the peer never used the channel. Caller holds the connector
     * lock, or is the connection's destructor.
     */
    [[nodiscard]] std::string GameChannelReceiveSummary();
    /**
     * Issue #805: how much of the stream the peer has not acknowledged and how much was never sent, on shipped packets
     * or the game channel; empty when nothing is left. Caller as above.
     */
    [[nodiscard]] std::string StreamLeftSummary();

  private:
    /**
     * Issue #1472: the peer has DATA packet `sequence`, which was resent. Its acknowledgement answers our serial
     * `inResponseTo` (0: none), by which the connection counts a loss or a resend that came too soon.
     */
    void JudgeResend(std::uint16_t sequence, std::uint16_t inResponseTo);
    /**
     * Added in our engine implementation, issue #529 (net_DuplicateGapMs): the copy of a DATA packet still waiting for
     * its ack, with its first send's serial and answering nothing, without touching its resend timer or count.
     */
    void SendDuplicate(SNetPacket* packet, std::int64_t nowUs);
    /**
     * net_DuplicateGapMs: the copies that are due go out; ms to the next one, -1 for none.
     */
    int SendDueDuplicates(std::int64_t nowUs);
    /**
     * Game channel: starts it when the transport offers it; whether the stream now goes on it.
     */
    bool StartGameChannel();
    /**
     * Game channel: SendData's established state; the next wake in ms.
     */
    int GameChannelSendData(std::int64_t nowUs);
    /**
     * Stream bytes from the peer, in order (a DATA packet's payload, or the game channel's).
     */
    void ConsumeInputBytes(const char* data, std::size_t size);
    /**
     * The peer's end of stream (an empty DATA packet, or the game channel's end marker).
     */
    void ConsumeEndOfInput();

    void AdoptPacket(const SNetPacket* packet);

    /**
     * Compares expected and received 32-byte nonce lanes.
     */
    static bool ReceiverNonceDiffers32(const char (&expected)[32], const char (&received)[32]) noexcept;

    template <std::size_t N>
    static bool ByteArrayDiffers(
      const char (&lhs)[N],
      const char (&rhs)[N]
    ) noexcept
    {
      for (std::size_t i = 0; i < N; ++i) {
        if (lhs[i] != rhs[i]) {
          return true;
        }
      }
      return false;
    }

    void UpdatePingInfoFromPacket(const SNetPacket& packet);

    /**
     * error handler> Gives up on the receive side after unusable input: drops the inflate filter, closes the input
     * stream and marks the connection errored.
     */
    void AbortInput();

    MOHO_FORCEINLINE bool InsertEarlySorted(SNetPacket* packet);

    MOHO_FORCEINLINE SNetPacket* EarlyPopFront();

    MOHO_FORCEINLINE void EarlyRebuildAckMask(uint16_t expected, uint32_t& mask);

    MOHO_FORCEINLINE void ConsumePacketHeaderData(SNetPacket* packet);

    MOHO_FORCEINLINE void InsertUnAckedSorted(SNetPacket* packet);

  public:
    // ...
    // Intrusive list node (connector-owned connection list link)
    // ENetConnectionState
    //          0=Pending, 1=Connecting, 2=Answering, 3=Establishing, 4=TimedOut, 5=Errored

    CNetUDPConnector* mConnector{nullptr};
    u_long mAddr{0};
    u_short mPort{0};
    ENetCompressionMethod mOurCompressionMethod{NETCOMP_None};
    ENetCompressionMethod mReceivedCompressionMethod{NETCOMP_None};
    ENetConnectionState mState{kNetStatePending};
    scfa::time::Timer mLastSend;
    int64_t mSendTime{0};
    int64_t mLastRecv{0};
    int64_t mLastKeepAlive{0};
    uint32_t mKeepAliveFreqUs{2000000}; // set (~2s)
    char mNonceA[32]{};
    char mNonceB[32]{};
    int64_t mHandshakeTime{0};
    uint16_t mNextSerialNumber{0};
    uint16_t mInResponseTo{0};
    scfa::time::Timer mSendBy;
    uint16_t mNextSequenceNumber{0};
    uint16_t mRemoteExpectedSequenceNumber{0};
    uint16_t mExpectedSequenceNumber{0};
    uint16_t mWindow{32};
    scfa::PipeStream mPendingOutputData;
    scfa::ZLibOutputFilterStream* mOutputFilterStream{nullptr};
    bool mOutputFlushPending{false};
    DWORD mFlushedOutputData{0};
    bool mOutputShutdown{false};
    bool mSentShutdown{false};
    TDatList<SNetPacket, void> mUnAckedPayloads;
    NetPacketTime mTimings[128];
    NetSpeeds mPings;
    float mPingTime{0.0f};
    /**
     * Issue #1472: `SetPeerAcksQuickly`. Set by the main thread, read by the connector's.
     */
    enum class EPeerAcks : std::uint8_t
    {
      Unknown, // the peer announced nothing: `mLateAnswers` says
      Quick,
      Late,
    };
    std::atomic<EPeerAcks> mPeerAcks{EPeerAcks::Unknown};
    std::atomic<bool> mAnswersLate{false};
    CLateAnswers mLateAnswers; // under the connector lock, as the sends below
    /**
     * Issue #1472: when each of the last DATA packets first left, and as which serial. More than a window (32) holds.
     */
    struct SFirstSend
    {
      std::int64_t mAtUs = 0;
      std::uint16_t mSequenceNumber = 0;
      std::uint16_t mSerialNumber = 0;
    };
    std::array<SFirstSend, 64> mFirstSends{};
    TDatList<SNetPacket, void> mEarlyPackets;
    uint32_t mMask{0};
    scfa::PipeStream mInputBuffer;
    scfa::ZLibOutputFilterStream* mFilterStream{nullptr};
    bool mReceivedEndOfInput{false};
    bool mDispatchedEndOfInput{false};
    CMessage mMessage;
    /**
     * Messages dispatched with no receiver registered; only the first few are
     * logged, so a peer cannot flood the log.
     */
    uint32_t mUnroutedMessageCount{0};
    bool mScheduleDestroy{false};
    bool mDestroyed{false};
    bool mClosed{false};
    /**
     * Set once the locally injected LOBMSG_ConnMade has been dispatched.
     */
    bool mDispatchedConnMade{false};
    int64_t mTotalBytesQueued{0};
    int64_t mTotalBytesSent{0};
    int64_t mTotalBytesReceived{0};
    int64_t mTotalBytesDispatched{0};
    scfa::MD5Context mTotalBytesQueuedMD5;
    scfa::MD5Context mTotalBytesSentMD5;
    scfa::MD5Context mTotalBytesReceivedMD5;
    scfa::MD5Context mTotalBytesDispatchedMD5;
  };
} // namespace moho
