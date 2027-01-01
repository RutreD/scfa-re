// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ReSharper disable CppTooWideScope
#include "CNetUDPConnection.h"
#include <utility>
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <random>
#include <unordered_map>
#include <vector>

#include "MatchLobby.h"
#include "CNetUDPConnector.h"
#include "EClientMsg.h"
#include "MatchLobbyMsg.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/ZLibOutputFilterStream.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "NetConVars.h"
#include "NetMessageRanges.h"
#include "NetGameChannel.h"
#include "NetPeerTransport.h"
#include "legacy/thread/Mutex.h"
using namespace moho;

namespace
{
  /**
   * Received bytes waiting for the game thread to dispatch them. The window
   * bounds what a peer has in flight, not what deflate expands it to, nor how
   * far ahead of a stalled dispatcher it may run; real traffic stays far below.
   */
  constexpr std::size_t kMaxBufferedInputBytes = 16u * 1024u * 1024u;

  /**
   * "No receiver for message type" warnings logged per connection.
   */
  constexpr std::uint32_t kMaxUnroutedMessageWarnings = 8;

  /**
   * Added in our engine implementation (wld_PreciseSharedStart): connections holding a queued
   * ready message that has not left yet, and the packet that carried it on each connection once
   * it has (both guarded by the connector lock).
   */
  struct SReadyCarrier
  {
    const CNetUDPConnection* mConnection;
    std::uint16_t mSequenceNumber;
  };
  std::vector<const CNetUDPConnection*> gReadyAwaitingDeparture;
  std::vector<SReadyCarrier> gReadyCarriers;

  /**
   * Added in our engine implementation, issue #529 (net_DuplicateGapMs): per connection, the DATA packets whose
   * copy is due (oldest first) and what it knows of its losses. Every use but the destructor's holds the connector
   * lock; the destructor may run on another thread, hence the table's own lock.
   */
  struct SDuplicates
  {
    struct SDue
    {
      std::int64_t mAtUs;
      std::uint16_t mSequenceNumber;
    };
    std::deque<SDue> mDue;
    /**
     * Issue #1472: a resent packet the peer hasn't acknowledged yet, and the serial of its first resend. An answer to
     * an earlier serial then says that the packet itself had arrived.
     */
    struct SResent
    {
      std::uint16_t mSequenceNumber;
      std::uint16_t mSerialNumber;
      std::int64_t mAtUs;
    };
    std::vector<SResent> mResent;
    /**
     * The copies sent last. A copy has an earlier serial than its time: an answer to one says nothing about a resend.
     */
    struct SCopy
    {
      std::uint16_t mSerialNumber = 0;
      std::int64_t mAtUs = std::numeric_limits<std::int64_t>::min() / 2;
    };
    std::array<SCopy, 32> mCopies{};
    std::size_t mNextCopy = 0;
    std::int64_t mLastLossUs = std::numeric_limits<std::int64_t>::min() / 2;

    /**
     * The link loses packets, or may: a resend counts until the peer's answer says that it wasn't needed.
     */
    [[nodiscard]] bool Lossy(
      const std::int64_t nowUs
    ) const
    {
      return net_DuplicateLossySeconds <= 0 || !mResent.empty() ||
        nowUs - mLastLossUs < 1'000'000LL * net_DuplicateLossySeconds;
    }
  };
  struct SDuplicateTable
  {
    std::mutex mLock;
    /**
     * Found and erased by connection, never walked: its order reaches nothing (and only send timing, never the sim).
     */
    std::unordered_map<const CNetUDPConnection*, SDuplicates> mByConnection;
  };
  SDuplicateTable& Duplicates()
  {
    static SDuplicateTable* const table = new SDuplicateTable(); // used by connector threads until they end
    return *table;
  }
} // namespace

/**
 * Returns remote IPv4 host address in host byte order.
 */
u_long CNetUDPConnection::GetAddr()
{
  return mAddr;
}

/**
 * Returns remote UDP port in host byte order.
 */
uint16_t CNetUDPConnection::GetPort()
{
  return mPort;
}

/**
 * Returns the current UDP connection state lane.
 */
ENetConnectionState CNetUDPConnection::GetConnectionState() const noexcept
{
  return mState;
}

/**
 * Returns whether state is still before errored lane (`< kNetStateErrored`).
 */
bool CNetUDPConnection::IsBeforeErroredState() const noexcept
{
  return static_cast<int>(mState) < static_cast<int>(kNetStateErrored);
}

/**
 * Returns whether destroy was already requested.
 */
bool CNetUDPConnection::IsDestroyScheduled() const noexcept
{
  return mScheduleDestroy;
}

/**
 * Returns whether this connection has already been fully destroyed.
 */
bool CNetUDPConnection::IsDestroyedFlagSet() const noexcept
{
  return mDestroyed;
}

/**
 * Returns filtered ping in milliseconds under connector lock.
 */
float CNetUDPConnection::GetPing()
{
  fa::recursive_mutex::scoped_lock lock{mConnector->lock_};
  return mPingTime;
}

/**
 * Returns milliseconds elapsed since last received packet, or -1 when no packet was seen.
 */
float CNetUDPConnection::GetTime()
{
  fa::recursive_mutex::scoped_lock lock{mConnector->lock_};
  if (!mLastRecv) {
    return -1.0;
  }

  const std::int64_t now = mConnector->GetTime();
  return static_cast<float>(now - mLastRecv) * 0.001f;
}

size_t CNetUDPConnection::UnsentBytes()
{
  return mPendingOutputData.GetLength();
}

/**
 * Queues bytes from NetDataSpan [start, end) into the pending output stream/filter,
 * schedules send deadline, updates queued-byte MD5/counters, and signals socket event.
 */
void CNetUDPConnection::Write(
  NetDataSpan* data
)
{
  const uint8_t* begin = data->start;
  const uint8_t* end = data->end;
  const size_t len = static_cast<size_t>(end - begin);
  fa::recursive_mutex::scoped_lock lock{mConnector->lock_};

  if (auto* target = mOutputFilterStream) {
    target->VirtWrite(reinterpret_cast<const char*>(begin), len);
  } else {
    mPendingOutputData.VirtWrite(reinterpret_cast<const char*>(begin), len);
  }

  // Added in our engine implementation (wld_PreciseSharedStart): the ready message is timed when it
  // leaves (SendPacket).
  if (
    len != 0 && begin[0] == std::to_underlying(EClientMsg::CLIMSG_Ready) &&
    std::find(gReadyAwaitingDeparture.begin(), gReadyAwaitingDeparture.end(), this) == gReadyAwaitingDeparture.end()
  ) {
    gReadyAwaitingDeparture.push_back(this);
  }
  // Schedule earliest send time once:
  // mSendBy = now + net_SendDelay * 1000 (ms > us ticks in bin)
  if (mSendBy.mTime == 0) {
    const std::int64_t now = mConnector->GetTime();
    mSendBy.mTime = now + static_cast<std::int64_t>(net_SendDelay) * 1000;
  }

  // Mark output stream as having pending post-filter bytes.
  mOutputFlushPending = true;

  // Update counters and MD5 of total queued bytes
  mTotalBytesQueued += static_cast<std::uint64_t>(len);
  mTotalBytesQueuedMD5.Update(begin, len);

  // Verbose debug (net_DebugLevel >= 3)
  if (net_DebugLevel >= 3) {
    const auto dig = mTotalBytesQueuedMD5.Digest();
    const auto ts = scfa::FileTimeToString(mConnector->GetTime());

    const unsigned msgType = len ? begin[0] : 0;
    scfa::Debugf(
      "%s: %s: msg type %u queued [%zu bytes, total now %llu, md5 %s]",
      ts.c_str(),
      ToString().c_str(),
      msgType,
      len,
      static_cast<unsigned long long>(mTotalBytesQueued),
      dig.ToString().c_str()
    );
  }

  mConnector->SignalSocketEvent();
}

/**
 * Closes outbound stream/filter state once, marks output shutdown, and wakes the
 * connector worker event.
 */
void CNetUDPConnection::Close()
{
  fa::recursive_mutex::scoped_lock lock{mConnector->lock_};
  if (mOutputShutdown) {
    return;
  }

  if (mOutputFilterStream) {
    mOutputFilterStream->VirtClose(scfa::Stream::ModeBoth);
    auto* const oldFilter = mOutputFilterStream;
    mOutputFilterStream = nullptr;
    delete oldFilter;
  }

  mPendingOutputData.VirtClose(scfa::Stream::ModeBoth);
  mOutputShutdown = true;
  mOutputFlushPending = false;

  mConnector->SignalSocketEvent();
}

/**
 * Formats the remote endpoint as "a.b.c.d:port". Never by name: this runs on the game thread and on the connector's,
 * its lock held, and reverse DNS can take seconds for an address nobody has a name for.
 */
fa::string CNetUDPConnection::ToString()
{
  const auto host = NET_GetDottedOctetFromUInt32(mAddr);
  return scfa::STR_Printf("%s:%d", host.c_str(), static_cast<int>(mPort));
}

/**
 * Requests connection teardown, closes output path, and wakes the connector.
 */
void CNetUDPConnection::ScheduleDestroy()
{
  fa::recursive_mutex::scoped_lock lock{mConnector->lock_};
  Close();
  mScheduleDestroy = true;

  mConnector->SignalSocketEvent();
}

void CNetUDPConnection::SetWindow(
  const uint16_t window
)
{
  fa::recursive_mutex::scoped_lock lock{mConnector->lock_};
  mWindow = window;
}

/**
 * Initializes UDP connection transport state, inserts the connection into the
 * connector list, and configures send compression/filtering.
 */
CNetUDPConnection::CNetUDPConnection(
  CNetUDPConnector& connector,
  const u_long address,
  const u_short port,
  const ENetConnectionState state
)
  : mConnector(&connector)
  , mAddr(address)
  , mPort(port)
  , mOurCompressionMethod(static_cast<ENetCompressionMethod>(net_CompressionMethod))
  , mState(state)
  , mUnAckedPayloads()
  , mEarlyPackets()
  , mMessage()
{
  // Binary initializes these timer slots to zero, not "now".
  mLastSend.mTime = 0;
  mSendTime = 0;
  mLastRecv = 0;
  mLastKeepAlive = 0;

  // Init small scratch buffers
  std::memset(mNonceA, 0, sizeof(mNonceA));
  std::memset(mNonceB, 0, sizeof(mNonceB));
  // Added in our engine implementation (net_LateConnectGuard, issue #529): a nonce of our own, so the peer's late
  // CONNECT can be told from a new one (ProcessConnect). A shipped peer only echoes it back in its ANSWER. Only the
  // handshake reads these bytes; they never reach the sim.
  if (net_LateConnectGuard != 0) {
    std::random_device random;
    for (std::size_t i = 0; i < sizeof(mNonceA); i += sizeof(std::uint32_t)) {
      const std::uint32_t word = random();
      std::memcpy(mNonceA + i, &word, sizeof(word));
    }
  }
  mHandshakeTime = 0;
  mNextSerialNumber = 1;
  mInResponseTo = 0;

  // Initialize MD5 accumulators
  mTotalBytesQueuedMD5.Reset();
  mTotalBytesSentMD5.Reset();
  mTotalBytesReceivedMD5.Reset();
  mTotalBytesDispatchedMD5.Reset();

  // Streams: output first
  // ctor call observed in ASM
  // NOTE: mOutputData default-constructs; ensure default ctor matches
  // the in-game PipeStream behavior (no pending buffers, etc.)
  // Then clear filter & flags (ASM stores 0 to [0x500],[0x508],[0x50C],[0x50D])
  mOutputFilterStream = nullptr;
  mFlushedOutputData = 0;
  mOutputShutdown = false;
  mSentShutdown = false;

  // Streams: input
  {
    // Clear filter and EoI flags
    mFilterStream = nullptr;
    mReceivedEndOfInput = false;
    mDispatchedEndOfInput = false;
    // Nothing else to do: PipeStream() ctor already allocated a buffer
    // and set [mReadHead==mReadEnd==begin(), mWriteHead==mWriteStart==begin(), mWriteEnd==end()].
  }

  mSendBy.mTime = 0;

  // Link this connection into connector's intrusive list
  connector.RelinkConnectionToFront(*this);

  const fa::string peerName = CNetUDPConnection::ToString();

  // Select SEND compression (controlled by moho::net_CompressionMethod)
  switch (mOurCompressionMethod) {
  case NETCOMP_None:
    scfa::Logf("NET: no compression in use on sends to %s.", peerName.c_str());
    break;
  case NETCOMP_Deflate: {
    scfa::Logf("NET: deflate compression in use on sends to %s.", peerName.c_str());

    // Allocate filter.
    // Construct zlib filter for deflate (send path).
    const auto* const oldFilter = mOutputFilterStream;
    mOutputFilterStream = new scfa::ZLibOutputFilterStream(&mPendingOutputData, scfa::FLOP_Deflate);
    delete oldFilter;
    break;
  }
  default:
    scfa::Warnf("Invalid compression method %d, assuming none.", static_cast<int>(mOurCompressionMethod));
    mOurCompressionMethod = NETCOMP_None;
    break;
  }

  // Initialize pings structure and ping time
  std::memset(static_cast<void*>(&mPings), 0, sizeof(mPings));
  mPingTime = 0.0f;
}

/**
 * Recycles queued packet nodes, tears down optional filter streams, and unlinks
 * this connection from the connector intrusive list.
 */
CNetUDPConnection::~CNetUDPConnection()
{
  // Added in our engine implementation (wld_PreciseSharedStart): a connection that goes before its
  // ready message left.
  gReadyAwaitingDeparture.erase(
    std::remove(gReadyAwaitingDeparture.begin(), gReadyAwaitingDeparture.end(), this), gReadyAwaitingDeparture.end()
  );
  gReadyCarriers.erase(
    std::remove_if(
      gReadyCarriers.begin(),
      gReadyCarriers.end(),
      [this](const SReadyCarrier& carrier) {
    return carrier.mConnection == this;
  }
    ),
    gReadyCarriers.end()
  );

  // Added in our engine implementation (issue #805): most failed joins end here, the lobby dropping the peer before
  // the connection's own timeout, so the channel's counts go to the log when it ends too.
  if (const std::string channel = GameChannelReceiveSummary(); !channel.empty()) {
    scfa::Logf("NET: %s game channel ends: %s", ToString().c_str(), channel.c_str());
  } else if (const std::string left = StreamLeftSummary(); !left.empty()) {
    scfa::Logf("NET: %s ends with %s", ToString().c_str(), left.c_str());
  }
  NET_ForgetGameChannel(this); // Added in our engine implementation (net_GameChannel)
  {
    SDuplicateTable& t = Duplicates(); // Added in our engine implementation (net_DuplicateGapMs)
    const std::scoped_lock lock(t.mLock);
    t.mByConnection.erase(this);
  }

  constexpr int poolCap = 0x14u;

  auto recyclePacket = [this](SNetPacket* p) noexcept {
    if (!p) {
      return;
    }
    if (mConnector->mPacketPoolSize >= poolCap) {
      operator delete(p);
    } else {
      mConnector->mPacketList.push_back(p);
      ++mConnector->mPacketPoolSize;
    }
  };

  // Un-acked
  for (auto it = mUnAckedPayloads.begin(); it != mUnAckedPayloads.end();) {
    auto* n = it.node();
    auto* p = static_cast<SNetPacket*>(n);
    it = mUnAckedPayloads.erase(it);
    recyclePacket(p);
  }

  // Early
  for (auto it = mEarlyPackets.begin(); it != mEarlyPackets.end();) {
    auto* n = it.node();
    auto* p = static_cast<SNetPacket*>(n);
    it = mEarlyPackets.erase(it);
    recyclePacket(p);
  }

  if (mFilterStream) {
    delete mFilterStream;
    mFilterStream = nullptr;
  }

  if (mOutputFilterStream) {
    delete mOutputFilterStream;
    mOutputFilterStream = nullptr;
  }

  // The ctor links this node into CNetUDPConnector::mConnections; the
  // `scfa::DListItem` base's destructor takes it out.
}

/**
 * Transitions to established state, injects ConnMade marker into input stream.
 */
void CNetUDPConnection::CreateFilterStream()
{
  mState = kNetStateEstablishing;

  CMessage msg(EMatchLobbyMsg::LOBMSG_ConnMade);
  mInputBuffer.Write(msg.mBuff.Data(), msg.mBuff.Size());

  // Added in our engine implementation (net_GameChannel): from here on the stream may travel
  // on the game channel.
  (void)StartGameChannel();

  if (mReceivedCompressionMethod == NETCOMP_None) {
    scfa::Logf("NET: no compression in use on receives from %s", ToString().c_str());
    return;
  }

  if (mReceivedCompressionMethod != NETCOMP_Deflate) {
    SCFA_ASSERT_UNREACHABLE()
  }

  scfa::Logf("NET: deflate compression in use on receives from %s", ToString().c_str());

  const auto* const old = mFilterStream;
  mFilterStream = new scfa::ZLibOutputFilterStream(&mInputBuffer, scfa::FLOP_Inflate);
  delete old;
}

/**
 * Validates CONNECT handshake packets, updates nonce/compression handshake
 * state, and handles invalid state transitions.
 */
bool CNetUDPConnection::ProcessConnect(
  const SNetPacket* packet
)
{
  const auto& pConnect = *reinterpret_cast<const SPacketBodyConnect*>(packet->data);

  // Obsolete CONNECT: ignore
  if (pConnect.time <= mHandshakeTime) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessConnect(): ignoring obsolete CONNECT",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return true;
  }

  // Added in our engine implementation (net_LateConnectGuard, issue #529): a connection that is up and gets a newer
  // CONNECT with the nonce it already shook hands with sees a copy the peer sent while it was still connecting,
  // overtaken on the way by the DATA the peer sent once our ANSWER arrived. The peer is up too, and while the map
  // loads nothing accepts the pending one the connector then makes for the peer.
  if (
    net_LateConnectGuard != 0 && (mState == kNetStateEstablishing || mState == kNetStateTimedOut) &&
    std::any_of(
      std::begin(mNonceB),
      std::end(mNonceB),
      [](const char c) {
    return c != 0;
  }
    ) &&
    std::memcmp(pConnect.senderNonce, mNonceB, sizeof(mNonceB)) == 0
  ) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessConnect(): ignoring late CONNECT of this session",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return true;
  }

  // Fresh packet: record last-recv wall clock from peer
  mLastRecv = packet->mSentTime;

  // Unknown compression method
  if (pConnect.comp >= NETCOMP_Deflate + 1) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessConnect(): ignoring connect w/ unknown compression method (%u)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        static_cast<unsigned>(pConnect.comp)
      );
    }
    return true;
  }

  switch (mState) {
  case kNetStatePending:   // 0
  case kNetStateAnswering: // 2
  {
    // Copy remote nonce and adopt compression.
    std::copy_n(pConnect.senderNonce, 32, mNonceB);
    mHandshakeTime = pConnect.time;
    mReceivedCompressionMethod = pConnect.comp;

    // Binary rebinds/repurposes packet memory to this connection.
    AdoptPacket(packet);
    return true;
  }
  case kNetStateConnecting: // 1 (Connecting)
  {
    // Crypto nonce blob copy (opaque 32-byte handshake field).
    std::copy_n(pConnect.senderNonce, 32, mNonceB);
    mHandshakeTime = pConnect.time;
    mReceivedCompressionMethod = pConnect.comp;

    AdoptPacket(packet);

    // Transition to Answering
    mState = kNetStateAnswering;
    return true;
  }
  case kNetStateEstablishing: // 3
  case kNetStateTimedOut:     // 4
  {
    mState = kNetStateErrored;
    mReceivedEndOfInput = true;

    // Close input side (ModeBoth per binary)
    mInputBuffer.Close(scfa::Stream::ModeBoth);

    if (mConnector->mSelectedEvent) {
      SetEvent(mConnector->mSelectedEvent);
    }
    return false;
  }
  default:
    SCFA_ASSERT_UNREACHABLE()
    return false;
  }
}

/**
 * Validates ANSWER handshake packets and completes negotiated receive setup.
 */
void CNetUDPConnection::ProcessAnswer(
  const SNetPacket* packet
)
{
  const auto& pAnswer = *reinterpret_cast<const SPacketBodyAnswer*>(packet->data);

  // Strict size check: expected 92 bytes
  if (packet->mSize != 92) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAnswer(): ignoring wrong length ANSWER (got %d bytes, required %d)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        packet->mSize,
        92
      );
    }
    return;
  }

  // Obsolete ANSWER
  if (pAnswer.time <= mHandshakeTime) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAnswer(): ignoring obsolete ANSWER",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return;
  }

  // Receiver nonce must match what we sent earlier
  if (ReceiverNonceDiffers32(mNonceA, pAnswer.receiverNonce)) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAnswer(): ignoring ANSWER with wrong receiver nonce",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return;
  }

  // Unknown compression method
  if (pAnswer.comp >= 2u) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessConnect(): ignoring answer w/ unknown compression method (%u)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        static_cast<unsigned>(pAnswer.comp)
      );
    }
    return;
  }

  // Must be in Connecting (1) or Answering (2)
  if (mState == kNetStatePending) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAnswer(): ignoring ANSWER on pending connection",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return;
  }

  if (!(mState == kNetStateConnecting || mState == kNetStateAnswering)) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAnswer(): ignoring ANSWER on established connection",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return;
  }

  // Update remote timing/window from header.
  UpdatePingInfoFromPacket(*packet);

  // Refresh peer time and negotiated params.
  mLastRecv = packet->mSentTime;
  // Crypto nonce blob copy (opaque 32-byte handshake field).
  std::copy_n(pAnswer.senderNonce, 32, mNonceB);
  mHandshakeTime = pAnswer.time;
  mReceivedCompressionMethod = pAnswer.comp;

  // Enable RX filter according to negotiated compression.
  CreateFilterStream();

  // Binary rebinds/repurposes packet memory to this connection.
  AdoptPacket(packet);

  if (mConnector->mSelectedEvent) {
    SetEvent(mConnector->mSelectedEvent);
  }
}

/**
 * Validates peer ACK window, updates ping timing, releases acknowledged
 * reliable packets, and advances remote expected sequence tracker.
 */
bool CNetUDPConnection::ProcessAckInternal(
  const SNetPacket* packet
)
{
  switch (mState) {
  case kNetStatePending: { // 0
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAck(): ignoring traffic on Pending connection.",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return false;
  }
  case kNetStateConnecting: { // 1
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAck(): ignoring traffic on Connecting connection.",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return false;
  }
  case kNetStateAnswering: // 2
    // First ACK on Active path turns on RX filter if not set.
    CreateFilterStream();
  case kNetStateEstablishing: // 3
    break;                    // proceed
  case kNetStateTimedOut:     // 4
    // Transition: Error -> Closing before handling.
    mState = kNetStateEstablishing;
    break;
  case kNetStateErrored: { // 5
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessAck(): ignoring traffic on Errored connection.",
        mConnector->GetLocalPort(),
        ToString().c_str()
      );
    }
    return false;
  }
  default:
    SCFA_ASSERT_UNREACHABLE()
    return false;
  }

  // Validate that remote's ExpectedSeq isn't ahead of what we've sent.
  const uint16_t expected = packet->header.mExpectedSequenceNumber;
  if (static_cast<int16_t>(mNextSequenceNumber - expected) < 0) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessHeader(): ignoring acknowledgement of data we haven't sent (packet=%u, "
        "next=%u)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        static_cast<unsigned>(expected),
        static_cast<unsigned>(mNextSequenceNumber)
      );
    }
    return false;
  }

  // Fold in timing/window accounting first.
  UpdatePingInfoFromPacket(*packet);

  // Ack window: ack everything older than 'expected', and also bits in early mask for last 32.
  const uint32_t earlyMask = packet->header.mEarlyMask;

  // Iterate intrusive list and prefetch next before AddPacket(), because AddPacket unlinks nodes.
  using PacketNode = TDatListItem<SNetPacket, void>;
  PacketNode* const end = static_cast<PacketNode*>(&mUnAckedPayloads);
  for (PacketNode* node = end->mNext; node != end;) {
    auto* p = static_cast<SNetPacket*>(node);
    node = node->mNext;

    const int16_t d = static_cast<int16_t>(p->header.mSequenceNumber - expected);
    bool ack = false;
    if (d < 0) {
      ack = true;
    } else {
      const uint16_t idx = static_cast<uint16_t>(d - 1);
      if (idx <= 0x1F) {
        ack = ((earlyMask >> idx) & 1u) != 0;
      }
    }

    if (ack && mConnector) {
      const SFirstSend& first = mFirstSends[p->header.mSequenceNumber % mFirstSends.size()];
      if (first.mAtUs != 0 && first.mSequenceNumber == p->header.mSequenceNumber && mPingTime > 0.0f) {
        const float answerMs = static_cast<float>(mConnector->GetTime() - first.mAtUs) * 0.001f;
        mLateAnswers.Note(answerMs, QuickResendMs(), PatientResendMs());
        mAnswersLate.store(mLateAnswers.Late(), std::memory_order_relaxed);
      }
      if (p->mResendCount > 1) {
        JudgeResend(p->header.mSequenceNumber, packet->header.mInResponseTo);
      }
      mConnector->AddPacket(p);
    }
  }

  // Added in our engine implementation (issue #237), off by default: resend a
  // packet the peer reports 3 later packets past without waiting for its resend
  // timer.
  if (NET_FastRetransmitEnabled()) {
    FastRetransmitFromMask(expected, earlyMask);
  }

  // Track far end's window head if it advanced.
  if (static_cast<int16_t>(expected - mRemoteExpectedSequenceNumber) > 0) {
    mRemoteExpectedSequenceNumber = expected;
  }

  return true;
}

/**
 * Added in our engine implementation (issue #237).
 */
void CNetUDPConnection::FastRetransmitFromMask(
  const uint16_t expected,
  const uint32_t earlyMask
)
{
  const int64_t now = mConnector->GetTime();
  const int64_t roundTripUs = std::max<int64_t>(5'000, static_cast<int64_t>(mPingTime * 1000.0f));

  SNetPacket* due[32];
  int dueCount = 0;
  for (SNetPacket* p : mUnAckedPayloads.owners()) {
    const int16_t d = static_cast<int16_t>(p->header.mSequenceNumber - expected);
    if (d < 0 || d > 31 || p->mSentTime <= now) {
      continue;
    }
    // Bit i of the mask is sequence expected + 1 + i: the packets after p.
    if (std::popcount(earlyMask >> d) < 3) {
      continue;
    }
    if (now - (p->mSentTime - CalcResendDelayForCount(p->mResendCount - 1)) < roundTripUs) {
      continue;
    }
    if (dueCount < 32) {
      due[dueCount++] = p;
    }
  }
  for (int i = 0; i < dueCount; ++i) {
    due[i]->mSentTime = now;
    InsertUnAckedSorted(due[i]);
  }
  NET_CountFastRetransmits(dueCount);
}

/**
 * Applies ACK processing, inserts/filters incoming DATA by sequence window,
 * drains in-order payloads into input stream, and rebuilds early ACK mask.
 */
void CNetUDPConnection::ProcessData(
  SNetPacket* packet
)
{
  if (!ProcessAckInternal(packet)) {
    return;
  }

  AdoptPacket(packet);

  // Compute delta = seq - expected
  const uint16_t seq = packet->header.mSequenceNumber;
  const int16_t delta = static_cast<int16_t>(seq - mExpectedSequenceNumber);

  if (delta < 0) {
    // Repeat of old DATA
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessData(): ignoring repeat of old DATA (seqno=%d, expected=%d)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        static_cast<unsigned>(seq),
        static_cast<unsigned>(mExpectedSequenceNumber)
      );
    }
    return;
  }

  if (delta > static_cast<int16_t>(mWindow)) {
    // Too far in the future
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessData(): ignoring DATA from too far in the future (seqno=%d, expected=%d, "
        "delta=%d)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        static_cast<unsigned>(seq),
        static_cast<unsigned>(mExpectedSequenceNumber),
        static_cast<int>(delta)
      );
    }
    return;
  }

  // Queue packet into early set (sorted, unique). A duplicate stays in the
  // connector's receive batch, which recycles it.
  const bool inserted = InsertEarlySorted(packet);

  if (!inserted) {
    if (net_DebugLevel) {
      scfa::Logf(
        "CNetUDPConnection<%u,%s>::ProcessData(): ignoring repeat of future DATA (seqno=%d, expected=%d)",
        mConnector->GetLocalPort(),
        ToString().c_str(),
        static_cast<unsigned>(seq),
        static_cast<unsigned>(mExpectedSequenceNumber)
      );
    }
    return;
  }

  // Only an inserted packet refreshes the receive time.
  mLastRecv = packet->mSentTime;

  // Drain in-order packets from the head
  bool progressed = false;
  while (true) {
    if (mEarlyPackets.empty()) {
      break;
    }

    // End-of-stream guard
    if (mReceivedEndOfInput) {
      if (net_DebugLevel) {
        scfa::Logf(
          "CNetUDPConnection<%u,%s>::ProcessAnswer(): ignoring DATA after end-of-stream",
          mConnector->GetLocalPort(),
          ToString().c_str()
        );
      }

      SNetPacket* drop = EarlyPopFront();
      if (drop && mConnector) {
        mConnector->AddPacket(drop);
      }
      continue;
    }

    // Peek head; stop if not the expected sequence
    auto* n = mEarlyPackets.begin().node();
    auto* headPacket = static_cast<SNetPacket*>(n);
    if (headPacket->header.mSequenceNumber != mExpectedSequenceNumber) {
      break;
    }

    // Consume this packet
    ConsumePacketHeaderData(headPacket);
    progressed = true;
  }

  // Rebuild ACK mask from remaining early packets
  EarlyRebuildAckMask(mExpectedSequenceNumber, mMask);

  // Signal connector event if progressed.
  if (progressed && mConnector && mConnector->mSelectedEvent) {
    SetEvent(mConnector->mSelectedEvent);
  }
}

/**
 * ACK wrapper that refreshes last receive timestamp on successful ACK handling.
 */
bool CNetUDPConnection::ProcessAck(
  const SNetPacket* packet
)
{
  if (!ProcessAckInternal(packet)) {
    return false;
  }

  mLastRecv = packet->mSentTime;
  return true;
}

/**
 * KEEPALIVE wrapper that applies ACK handling and updates response tracking.
 */
bool CNetUDPConnection::ProcessKeepAlive(
  const SNetPacket* packet
)
{
  if (!ProcessAckInternal(packet)) {
    return false;
  }

  mLastRecv = packet->mSentTime;
  AdoptPacket(packet); // SPacket::SPacket(pkt, this)
  return true;
}

/**
 * Processes remote GOODBYE by closing receive side and transitioning to errored
 * end-of-input state when needed.
 */
bool CNetUDPConnection::ProcessGoodbye(
  const SNetPacket* packet
)
{
  if (!ProcessAckInternal(packet)) {
    return false;
  }

  mLastRecv = packet->mSentTime;

  if (!mReceivedEndOfInput) {
    mState = kNetStateErrored;
    mReceivedEndOfInput = true;

    if (mFilterStream) {
      try {
        mFilterStream->Close(scfa::Stream::ModeBoth); // VirtClose(2)
      } catch (const std::exception& e) {
        scfa::Logf("Fault decompressing data from %s: %s", ToString().c_str(), e.what());
        mState = kNetStateErrored;
      }
      const auto* z = mFilterStream;
      mFilterStream = nullptr;
      delete z;
    }

    mInputBuffer.Close(scfa::Stream::ModeBoth);
    if (mConnector && mConnector->mSelectedEvent) {
      SetEvent(mConnector->mSelectedEvent);
    }
  }

  return true;
}

/**
 * Calculates exponential resend delay (microseconds) clamped by net resend CVars.
 */
int64_t CNetUDPConnection::CalcResendDelay(
  const SNetPacket* packet
) const
{
  return CalcResendDelayForCount(packet->mResendCount);
}

/**
 * The body of CalcResendDelay for a given resend count (added in our engine implementation, issue #237:
 * FastRetransmitFromMask needs the count of the last send, one below the packet's).
 */
int64_t CNetUDPConnection::CalcResendDelayForCount(
  int rc
) const
{
  // Issue #237: at the game's packet rate no acknowledgement can show a loss
  // before the timer fires, so with the switch the timer itself follows the
  // round trip. Before the first measured round trip it stays as shipped.
  if (rc == 0 && mPingTime > 0.0f && NET_FastRetransmitEnabled()) {
    const float quickMs = QuickResendMs();
    return static_cast<int64_t>((PeerAcksLate() ? std::max(quickMs, PatientResendMs()) : quickMs) * 1000.0f);
  }
  return static_cast<int64_t>(ShippedResendMs(rc)) * 1000LL;
}

/**
 * Issue #237: the first resend, a little over a round trip after the send.
 */
float CNetUDPConnection::QuickResendMs() const
{
  constexpr float kLowestFastResendMs = 10.0f;
  return std::max(mPingTime * net_FastResendPings, kLowestFastResendMs);
}

/**
 * Issue #1472: the first resend to a peer that keeps its acknowledgements back longer than our builds do, never later
 * than the shipped one. The ping has little of that wait in it, as many answers leave at once on a DATA packet.
 */
float CNetUDPConnection::PatientResendMs() const
{
  constexpr float kMarginMs = 5.0f;
  return std::min(mPingTime + static_cast<float>(net_AckDelay) + kMarginMs, static_cast<float>(ShippedResendMs(0)));
}

int CNetUDPConnection::ShippedResendMs(
  int rc
) const
{

  const float baseMs = mPingTime * net_ResendPingMultiplier + static_cast<float>(net_ResendDelayBias);

  if (rc > 3) {
    rc = 3;
  }

  int delayMs = static_cast<int>((1 << rc) * baseMs);
  if (delayMs > net_MaxResendDelay) {
    delayMs = net_MaxResendDelay;
  }
  if (delayMs < net_MinResendDelay) {
    delayMs = net_MinResendDelay;
  }

  return delayMs;
}

void CNetUDPConnection::SetPeerAcksQuickly(
  const bool quickly
)
{
  mPeerAcks.store(quickly ? EPeerAcks::Quick : EPeerAcks::Late, std::memory_order_relaxed);
}

bool CNetUDPConnection::PeerAcksLate() const
{
  const EPeerAcks announced = mPeerAcks.load(std::memory_order_relaxed);
  return announced == EPeerAcks::Late ||
    (announced == EPeerAcks::Unknown && mAnswersLate.load(std::memory_order_relaxed));
}

void CNetUDPConnection::JudgeResend(
  const std::uint16_t sequence,
  const std::uint16_t inResponseTo
)
{
  SDuplicateTable& t = Duplicates();
  const std::scoped_lock lock(t.mLock);
  const auto found = t.mByConnection.find(this);
  if (found == t.mByConnection.end()) {
    return;
  }
  SDuplicates& d = found->second;
  const auto resent = std::ranges::find(d.mResent, sequence, &SDuplicates::SResent::mSequenceNumber);
  if (resent == d.mResent.end()) {
    return;
  }
  const bool answersACopy = std::ranges::any_of(d.mCopies, [&](const SDuplicates::SCopy& copy) {
    return copy.mSerialNumber == inResponseTo && copy.mAtUs >= resent->mAtUs;
  });
  const SFirstSend& first = mFirstSends[sequence % mFirstSends.size()];
  const bool lost = first.mSequenceNumber != sequence ||
    ShowsALoss(SResendAnswer{
      .firstSerial = first.mSerialNumber,
      .resentSerial = resent->mSerialNumber,
      .answered = inResponseTo,
      .answersACopy = answersACopy,
      .afterMs = static_cast<float>(mConnector->GetTime() - first.mAtUs) * 0.001f,
      .patientMs = PatientResendMs(),
    });
  if (lost) {
    d.mLastLossUs = std::max(d.mLastLossUs, resent->mAtUs);
  }
  d.mResent.erase(resent);
}

/**
 * Returns remaining send backlog budget in bytes (rate-shaped by net_MaxSendRate),
 * or 0 and clears mSendTime when the budget has expired.
 */
int CNetUDPConnection::GetSentTime(
  const int64_t time
)
{
  if (mSendTime != 0) {
    const int result = mSendTime - (time - mLastSend.mTime) * net_MaxSendRate * 0.000001;
    if (result > 0) {
      return result;
    }
    mSendTime = 0;
  }
  return 0;
}

/**
 * Helper used by connector send loop to convert per-connection backlog into timeout ms against net_MaxBacklog. Binary
 * note: In FA this logic is inlined in CNetUDPConnector::SendData, not a standalone method symbol.
 */
int CNetUDPConnection::GetBacklogTimeout(
  const int64_t time,
  int32_t& timeout
)
{
  const int backlog = GetSentTime(time);
  if (backlog > net_MaxBacklog) {
    timeout = 1000 * (backlog - net_MaxBacklog) / net_MaxSendRate;
    return false;
  }

  timeout = 0;
  return true;
}

/**
 * Returns non-negative milliseconds until `time` relative to connector clock.
 */
int CNetUDPConnection::TimeSince(
  const int64_t time
) const
{
  const int64_t since = (time - mConnector->GetTime()) / 1000;
  if (since < 0) {
    return 0;
  }
  return static_cast<int>(since);
}

/**
 * Main per-connection send scheduler: emits control/data frames, retries
 * unacked payloads, handles timeouts, and returns next wake timeout (ms).
 */
int CNetUDPConnection::SendData()
{
  if (mDestroyed) {
    return -1;
  }

  switch (mState) {
  case kNetStatePending:
  case kNetStateErrored:
    if (mScheduleDestroy) {
      mDestroyed = true;
      return -1;
    }
    return -1;

  case kNetStateConnecting: {
    if (mScheduleDestroy) {
      mDestroyed = true;
      return -1;
    }

    if (mInResponseTo != 0 || mConnector->GetTime() - mLastSend.mTime > 1'000'000) {
      SendPacket(&NewConnectPacket());
    }

    return TimeSince(mLastSend.mTime + 1'000'000);
  }

  case kNetStateAnswering: {
    if (mScheduleDestroy) {
      mDestroyed = true;
      return -1;
    }

    if (mInResponseTo != 0 || mConnector->GetTime() - mLastSend.mTime > 1'000'000) {
      SendPacket(&NewAnswerPacket());
    }

    return TimeSince(mLastSend.mTime + 1'000'000);
  }

  case kNetStateEstablishing: {
    const int64_t curTime = mConnector->GetTime();

    if (curTime - mLastRecv > 10'000'000) {
      if (net_DebugLevel) {
        scfa::Logf(
          "CNetUDPConnection<%u,%s>::SendData(): connection timed out.", mConnector->GetLocalPort(), ToString().c_str()
        );
      }
      // Added in our engine implementation (issue #805): on the game channel, whether the peer's datagrams stopped
      // coming or came and were turned away, whatever net_DebugLevel is.
      if (const std::string channel = GameChannelReceiveSummary(); !channel.empty()) {
        scfa::Logf("NET: %s timed out on the game channel: %s", ToString().c_str(), channel.c_str());
      } else if (const std::string left = StreamLeftSummary(); !left.empty()) {
        scfa::Logf("NET: %s timed out with %s", ToString().c_str(), left.c_str());
      }
      mState = kNetStateTimedOut;
    } else if (InGameChannel()) {
      // Added in our engine implementation (net_GameChannel): the stream goes
      // on the game channel.
      return GameChannelSendData(curTime);
    } else {
      // Added in our engine implementation, issue #529 (net_DuplicateGapMs): the copies that are due,
      // before anything else.
      (void)SendDueDuplicates(curTime);
      SNetPacket* packet = nullptr;
      if (!mUnAckedPayloads.empty() && curTime >= mUnAckedPayloads.ListGetNext()->mSentTime) {
        packet = mUnAckedPayloads.ListGetNext();
        packet->ListUnlink();
      } else if (HasPacketWaiting(curTime)) {
        packet = ReadPacket();
      } else if (mScheduleDestroy && mSentShutdown && mUnAckedPayloads.empty()) {
        packet = &NewGoodbyePacket();
        mDestroyed = true;
      } else if (curTime >= mLastKeepAlive + mKeepAliveFreqUs) {
        packet = &NewPacket(true, 0, PT_KeepAlive);
      } else if (mInResponseTo != 0 && curTime >= mSendBy.mTime) {
        // A bare ACK only while a received packet is owed one.
        packet = &NewPacket(true, 0, PT_Ack);
      }

      if (packet) {
        SendPacket(packet);
      }

      // Zero asks the connector to call again at once. With nothing sent,
      // flushed data is waiting on a full window: calling again changes nothing
      // until a timer below is due -- the game thread with it -- for as long as
      // the peer withheld its ACKs. Sleep to the next timer instead; the peer's
      // ACK wakes the connector through the socket event.
      if (packet && (mFlushedOutputData || mPendingOutputData.GetLength() > 0x1F1)) {
        return 0;
      }

      auto since = TimeSince(mLastKeepAlive + mKeepAliveFreqUs);
      if (!mUnAckedPayloads.empty()) {
        const auto sentTime = mUnAckedPayloads.ListGetNext()->mSentTime;
        since = ChooseTimeout(since, TimeSince(sentTime));
      }
      // Pending data only waits on the send deadline while the window can take
      // it (`HasPacketWaiting`); behind a full window that deadline is no
      // reason to wake, and an expired one would spin the same way.
      const bool windowOpen =
        static_cast<int16_t>(mNextSequenceNumber - mRemoteExpectedSequenceNumber) <= static_cast<int16_t>(mWindow);
      if (
        mSendBy.mTime != 0 &&
        (mInResponseTo != 0 || (windowOpen && (mPendingOutputData.GetLength() != 0 || mOutputFlushPending)))
      ) {
        since = ChooseTimeout(since, TimeSince(mSendBy.mTime));
      }
      // net_DuplicateGapMs: asked again here, as the packet just sent may have queued a copy.
      since = ChooseTimeout(since, SendDueDuplicates(mConnector->GetTime()));
      return since;
    }
  }
  case kNetStateTimedOut: {
    if (mScheduleDestroy) {
      mDestroyed = true;
      return -1;
    }

    if (mConnector->GetTime() - mLastKeepAlive > mKeepAliveFreqUs) {
      SendPacket(&NewPacket(true, 0, PT_KeepAlive));
    }
    return TimeSince(mLastKeepAlive + mKeepAliveFreqUs);
  }

  default:
    SCFA_ASSERT_UNREACHABLE()
    return -1;
  }
}

bool CNetUDPConnection::HasPacketWaiting(
  const int64_t nowUs
)
{
  // Window check (16-bit arithmetic)
  if (static_cast<int16_t>(mNextSequenceNumber - mRemoteExpectedSequenceNumber) > static_cast<int16_t>(mWindow)) {
    return false;
  }

  scfa::PipeStream* out = &mPendingOutputData;

  // End-of-stream pending? (read head == read end && AtEnd && !mSentShutdown)
  if (mPendingOutputData.mReadHead == mPendingOutputData.mReadEnd && out->VirtAtEnd() && !mSentShutdown) {
    return true;
  }

  // Hold-off sending small chunks until mSendBy or keepalive kick-in
  if (nowUs <= mSendBy.mTime && !mFlushedOutputData && nowUs < (mLastKeepAlive + mKeepAliveFreqUs)) {
    // 497 bytes threshold
    return mPendingOutputData.GetLength() >= kNetPacketMaxPayload;
  }

  // Pending flush request?
  if (mOutputFlushPending) {
    if (mOutputFilterStream) {
      mOutputFilterStream->VirtFlush();
    }
    out->VirtFlush();
    mOutputFlushPending = false;
  }

  // Any bytes available?
  return mPendingOutputData.GetLength() != 0;
}

/**
 * Builds next DATA packet from pending output stream and updates send counters.
 */
SNetPacket* CNetUDPConnection::ReadPacket()
{
  // clamp payload to wire limit
  unsigned int len = mPendingOutputData.GetLength();
  if (len >= static_cast<unsigned int>(kNetPacketMaxPayload)) {
    len = kNetPacketMaxPayload;
  }

  // allocate with header inheritance (seq/expected/mask)
  SNetPacket* const packet = &NewPacket(true, static_cast<int>(len), PT_Data);

  // copy payload
  if (len != 0) {
    const auto dst = reinterpret_cast<char*>(&packet->data[0]);

    // fast path if contiguous
    if (len <= static_cast<unsigned int>(mPendingOutputData.mReadEnd - mPendingOutputData.mReadHead)) {
      // Raw pending-output stream blob copy.
      std::copy_n(mPendingOutputData.mReadHead, len, dst);
      mPendingOutputData.mReadHead += len;
    } else {
      mPendingOutputData.Read(dst, len); // virtual read
    }

    // adjust "flushed output" debt
    if (len >= mFlushedOutputData) {
      mFlushedOutputData = 0;
    } else {
      mFlushedOutputData -= len;
    }

    // stats + md5
    mTotalBytesSent += len;
    mTotalBytesSentMD5.Update(dst, len);

    // advance local sequence
    ++mNextSequenceNumber;
    return packet;
  }

  // zero-length DATA > EOF marker;
  // flag shutdown and advance seq
  ++mNextSequenceNumber;
  mSentShutdown = true;
  return packet;
}

/**
 * Builds a CONNECT control packet with current nonce/time/compression.
 */
SNetPacket& CNetUDPConnection::NewConnectPacket() const
{
  constexpr auto payloadSize = sizeof(SPacketBodyConnect);

  // allocate with no header inheritance (seq/expected/mask all zero)
  SNetPacket& packet = NewPacket(false, payloadSize, PT_Connect);

  auto& connectPacket = packet.As<SPacketBodyConnect>();

  connectPacket.protocol = ENetProtocolType::kUdp;
  connectPacket.time = mConnector->GetTime();
  connectPacket.comp = mOurCompressionMethod;

  // Crypto nonce blob copy (opaque 32-byte handshake field).
  std::copy_n(mNonceA, 32, connectPacket.senderNonce);
  return packet;
}

/**
 * Builds an ANSWER control packet with local/remote nonce fields.
 */
SNetPacket& CNetUDPConnection::NewAnswerPacket() const
{
  constexpr auto payloadSize = sizeof(SPacketBodyAnswer);

  // allocate with no header inheritance (seq/expected/mask all zero)
  SNetPacket& packet = NewPacket(false, payloadSize, PT_Answer);

  auto& answerPacket = packet.As<SPacketBodyAnswer>();

  answerPacket.protocol = ENetProtocolType::kUdp;
  answerPacket.time = mConnector->GetTime();
  answerPacket.comp = mOurCompressionMethod;

  // Crypto nonce blob copy (opaque 32-byte handshake field).
  std::copy_n(mNonceA, 32, answerPacket.senderNonce);
  // Crypto nonce blob copy (opaque 32-byte handshake field).
  std::copy_n(mNonceB, 32, answerPacket.receiverNonce);
  return packet;
}

/**
 * Builds a GOODBYE control packet (empty payload).
 */
SNetPacket& CNetUDPConnection::NewGoodbyePacket() const
{
  return NewPacket(false, 0, PT_Goodbye);
}

/**
 * Allocates/reuses a packet node, resets metadata, and fills transport header
 * fields with optional sequence inheritance.
 */
SNetPacket& CNetUDPConnection::NewPacket(
  const bool inherit,
  const int size,
  const EPacketType state
) const
{
  // take from connector's pool or allocate
  SNetPacket* pkt;
  if (mConnector->mPacketList.mNext != &mConnector->mPacketList) {
    --mConnector->mPacketPoolSize;
    pkt = static_cast<SNetPacket*>(mConnector->mPacketList.mNext);
    // unlink from pool
    pkt->ListUnlink();
  } else {
    // 536 bytes (0x218)
    pkt = new SNetPacket();
  }
  // reset intrusive node
  pkt->mNext = pkt;
  pkt->mPrev = pkt;

  // zero resend counter and set wire sizes/state
  pkt->mResendCount = 0;
  pkt->mSize = static_cast<int32_t>(size) + kNetPacketHeaderSize;
  pkt->header.mType = state;

  // sequence/ack header inheritance
  pkt->header.mSequenceNumber = inherit ? mNextSequenceNumber : 0;
  pkt->header.mExpectedSequenceNumber = inherit ? mExpectedSequenceNumber : 0;
  pkt->header.mEarlyMask = inherit ? mMask : 0u;

  // payload length always set in header (even for control packets)
  pkt->header.mPayloadLength = static_cast<std::uint16_t>(size);

  return *pkt;
}

/**
 * Emits a packet to socket, updates resend/sequence/keepalive bookkeeping, and
 * records send diagnostics.
 */
void CNetUDPConnection::SendPacket(
  SNetPacket* packet
)
{
  // Added in our engine implementation (wld_PreciseSharedStart): the first new payload after a
  // queued ready message carries it; a resend of older data goes before it and says nothing
  // about it. A resend of the carrier moves the time, as the peer times the copy that reached
  // it: a lost first copy would otherwise leave the two players a whole resend wait apart on the
  // shared start. When only the ACK was lost the peer timed the earlier copy, so that gap
  // remains; the reply echoes the last serial it saw (`AdoptPacket`) either way, and nothing
  // here can tell the two cases apart.
  if (packet->header.mType == PT_Data && packet->header.mPayloadLength != 0) {
    if (packet->mResendCount != 0) {
      for (const SReadyCarrier& carrier : gReadyCarriers) {
        if (carrier.mConnection == this && carrier.mSequenceNumber == packet->header.mSequenceNumber) {
          NET_NoteReadyLeftNow();
          break;
        }
      }
    } else if (!gReadyAwaitingDeparture.empty()) {
      const auto awaiting = std::find(gReadyAwaitingDeparture.begin(), gReadyAwaitingDeparture.end(), this);
      if (awaiting != gReadyAwaitingDeparture.end()) {
        gReadyAwaitingDeparture.erase(awaiting);
        gReadyCarriers.push_back(SReadyCarrier{this, packet->header.mSequenceNumber});
        NET_NoteReadyLeftNow();
      }
    }
  }
  packet->header.mSerialNumber = mNextSerialNumber;
  packet->header.mInResponseTo = mInResponseTo;

  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(mPort);
  to.sin_addr.s_addr = htonl(mAddr);

  const auto payloadLen = static_cast<int>(packet->GetPayloadSize());
  const auto payload = static_cast<const char*>(packet->GetPayload());
  // Added in our engine implementation (issue #232): an in-process transport
  // for this address.
  if (
    !NET_PeerTransportsActive() ||
    !NET_SendThroughPeerTransport(mConnector, mAddr, mPort, payload, static_cast<std::size_t>(payloadLen))
  ) {
    platform::net::SendTo(mConnector->socket_, payload, payloadLen, to);
  }

  const int64_t nowUs = mConnector->GetTime();
  mConnector->LogPacket(0, nowUs, mAddr, mPort, payload, payloadLen);
  mConnector->mSendStampBuffer.Add(0, nowUs, payloadLen);
  gNetTraffic.packets.fetch_add(1, std::memory_order_relaxed);
  gNetTraffic.bytes.fetch_add(payloadLen, std::memory_order_relaxed);
  if (packet->header.mType == PT_Ack) {
    gNetTraffic.acks.fetch_add(1, std::memory_order_relaxed);
  } else if (packet->header.mType == PT_Data && packet->mResendCount > 0) {
    gNetTraffic.resends.fetch_add(1, std::memory_order_relaxed);
  }

  if (packet->header.mType == PT_Data && packet->header.mPayloadLength != 0 && packet->mResendCount == 0) {
    mFirstSends[packet->header.mSequenceNumber % mFirstSends.size()] =
      SFirstSend{nowUs, packet->header.mSequenceNumber, packet->header.mSerialNumber}; // issue #1472
  }

  // Added in our engine implementation, issue #529 (net_DuplicateGapMs): a new DATA packet's copy is due a
  // gap later while this connection has lost something lately (`SDuplicates::Lossy`).
  if (packet->header.mType == PT_Data && packet->header.mPayloadLength != 0 && net_DuplicateGapMs > 0) {
    SDuplicateTable& t = Duplicates();
    const std::scoped_lock lock(t.mLock);
    SDuplicates& d = t.mByConnection[this];
    if (packet->mResendCount != 0) {
      if (packet->mResendCount == 1) {
        d.mResent.push_back(SDuplicates::SResent{packet->header.mSequenceNumber, packet->header.mSerialNumber, nowUs});
      }
    } else if (d.Lossy(nowUs)) {
      d.mDue.push_back(SDuplicates::SDue{nowUs + 1000LL * net_DuplicateGapMs, packet->header.mSequenceNumber});
    }
  }

  if (packet->header.mType == PT_Data) {
    // The delay uses the count before this send, so the first resend waits one
    // base delay, not two.
    packet->mSentTime = nowUs + CalcResendDelay(packet); // microseconds
    ++packet->mResendCount;
    InsertUnAckedSorted(packet);
  } else {
    // Return to connector pool immediately for any other:
    // CONNECT, ANSWER, RESETSERIAL, SERIALRESET, ACK, KEEPALIVE, GOODBYE, NATTRAVERSAL
    mConnector->AddPacket(packet);
  }

  if (net_DebugLevel >= 2) {
    const auto pktStr = packet->ToString();
    const auto connStr = ToString();
    const auto timeStr = scfa::FileTimeToString(nowUs);
    scfa::Debugf("%s: send %s, %s", timeStr.c_str(), connStr.c_str(), pktStr.c_str());
  }

  ++mNextSerialNumber;
  mInResponseTo = 0;

  // A ready message queued at the start of the long first frame of play waited out the whole frame,
  // some 250 ms. Behind a full window the bytes cannot go anyway (`HasPacketWaiting`), and an
  // expired deadline kept there would take every later ACK at once instead of after net_AckDelay
  // (`AdoptPacket` only arms a clear deadline); the peer's ACK wakes the connector when the window
  // opens.
  const bool sendWindowOpen = static_cast<int16_t>(mNextSequenceNumber - mRemoteExpectedSequenceNumber) <= 32;
  if (mPendingOutputData.GetLength()) {
    // time in us
    mSendBy.mTime = nowUs + 1000LL * net_SendDelay;
  } else if (!mOutputFlushPending || !sendWindowOpen) {
    mSendBy.mTime = 0;
  }

  mTimings[packet->header.mSerialNumber & 0x7F].mSource = packet->header.mSerialNumber;
  mTimings[packet->header.mSerialNumber & 0x8000007F].mTime.Reset();

  mSendTime = packet->mSize + GetSentTime(nowUs);
  mLastSend.mTime = nowUs;

  if (packet->header.mType != PT_Ack) {
    mLastKeepAlive = nowUs;
  }

  if (packet->header.mType == PT_KeepAlive) {
    mKeepAliveFreqUs = 2'000'000; // 2s
  }
}

/**
 * Added in our engine implementation, issue #529 (net_DuplicateGapMs). Sends a copy of an unacked DATA packet: its
 * first send's serial, answering nothing (`mInResponseTo` 0).
 */
void CNetUDPConnection::SendDuplicate(
  SNetPacket* packet,
  const std::int64_t nowUs
)
{
  packet->header.mInResponseTo = 0; // a later resend writes its own header (SendPacket)
  {
    SDuplicateTable& t = Duplicates();
    const std::scoped_lock lock(t.mLock);
    SDuplicates& d = t.mByConnection[this];
    d.mCopies[d.mNextCopy++ % d.mCopies.size()] = SDuplicates::SCopy{packet->header.mSerialNumber, nowUs};
  }

  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(mPort);
  to.sin_addr.s_addr = htonl(mAddr);
  const auto payloadLen = static_cast<int>(packet->GetPayloadSize());
  const auto payload = static_cast<const char*>(packet->GetPayload());
  if (
    !NET_PeerTransportsActive() ||
    !NET_SendThroughPeerTransport(mConnector, mAddr, mPort, payload, static_cast<std::size_t>(payloadLen))
  ) {
    platform::net::SendTo(mConnector->socket_, payload, payloadLen, to);
  }
  mConnector->LogPacket(0, nowUs, mAddr, mPort, payload, payloadLen);
  mConnector->mSendStampBuffer.Add(0, nowUs, payloadLen);
  gNetTraffic.packets.fetch_add(1, std::memory_order_relaxed);
  gNetTraffic.bytes.fetch_add(payloadLen, std::memory_order_relaxed);
  gNetTraffic.duplicates.fetch_add(1, std::memory_order_relaxed);
}

int CNetUDPConnection::SendDueDuplicates(
  const std::int64_t nowUs
)
{
  std::vector<std::uint16_t> due;
  int wakeMs = -1;
  {
    SDuplicateTable& t = Duplicates();
    const std::scoped_lock lock(t.mLock);
    const auto it = t.mByConnection.find(this);
    if (it == t.mByConnection.end()) {
      return -1;
    }
    std::deque<SDuplicates::SDue>& queue = it->second.mDue;
    while (!queue.empty() && queue.front().mAtUs <= nowUs) {
      due.push_back(queue.front().mSequenceNumber);
      queue.pop_front();
    }
    if (!queue.empty()) {
      wakeMs = static_cast<int>(std::max<std::int64_t>(0, (queue.front().mAtUs - nowUs + 999) / 1000));
    }
  }
  if (!due.empty()) {
    using PacketNode = TDatListItem<SNetPacket, void>;
    PacketNode* const end = static_cast<PacketNode*>(&mUnAckedPayloads);
    for (const std::uint16_t sequence : due) {
      for (PacketNode* node = end->mNext; node != end; node = node->mNext) {
        auto* const p = static_cast<SNetPacket*>(node);
        if (p->header.mSequenceNumber == sequence) {
          SendDuplicate(p, nowUs); // an acked packet left the list: nothing to copy
          break;
        }
      }
    }
  }
  return wakeMs;
}

/**
 * Flushes receive filter/input stream while input is still open.
 */
void CNetUDPConnection::FlushInput()
{
  if (!mScheduleDestroy && !mReceivedEndOfInput) {
    if (mFilterStream != nullptr) {
      try {
        mFilterStream->VirtFlush();
      } catch (const std::exception& e) {
        scfa::Logf("Fault decompressing data from %s: %s", ToString().c_str(), e.what());
        mInputBuffer.Close(scfa::Stream::ModeBoth);
        mState = kNetStateErrored;
        mReceivedEndOfInput = true;
        return;
      }
    }
    mInputBuffer.VirtFlush();
  }
}

/**
 * Flushes pending output/filter streams and snapshots currently flushed bytes. Binary note: In FA this logic is inlined
 * in CNetUDPConnector::Push, not a standalone CNetUDPConnection symbol.
 */
bool CNetUDPConnection::FlushOutput()
{
  if (!mOutputShutdown) {
    if (mOutputFilterStream != nullptr) {
      mOutputFilterStream->VirtFlush();
    }
    mPendingOutputData.VirtFlush();
    mFlushedOutputData = mPendingOutputData.GetLength();
  }
  return mFlushedOutputData != 0;
}

/**
 * Drains framed messages from input stream, updates dispatch stats, forwards to
 * per-type receiver, and emits EOF/errored disconnect notifications.
 */
void CNetUDPConnection::DispatchFromInput()
{
  if (mDispatchedEndOfInput || mScheduleDestroy) {
    return;
  }

  while (mMessage.Read(&mInputBuffer)) {
    const EMatchLobbyMsg streamMsg = mMessage.GetType();
    const auto msgType = std::to_underlying(streamMsg);

    // Types 200..209 are connection events this side makes up; no peer sends
    // them. The only genuine one in the stream is the ConnMade that
    // `CreateFilterStream` writes ahead of the peer's first byte.
    if (msgType >= MSGTYPE_MatchLobbyBase && msgType < MSGTYPE_MatchLobbyEnd) {
      if (streamMsg != EMatchLobbyMsg::LOBMSG_ConnMade || mDispatchedConnMade) {
        mMessage.mBuff.Clear();
        mMessage.mPos = 0;
        continue;
      }
      mDispatchedConnMade = true;
    }
    if (streamMsg != EMatchLobbyMsg::LOBMSG_ConnMade) {
      const size_t len = mMessage.mBuff.Size();
      mTotalBytesDispatched += len;
      mTotalBytesDispatchedMD5.Update(&mMessage.mBuff[0], len);
    }

    if (net_DebugLevel >= 3) {
      fa::string digStr = mTotalBytesDispatchedMD5.Digest().ToString();
      fa::string thisStr = ToString();
      fa::string timeStr = scfa::FileTimeToString(mConnector->GetTime());
      scfa::Debugf(
        "%s: %s: msg type %d handed off [%d bytes, total now %lld, md5 %s]",
        timeStr.c_str(),
        thisStr.c_str(),
        static_cast<unsigned>(msgType),
        static_cast<int>(mMessage.mBuff.Size()),
        mTotalBytesDispatched,
        digStr.c_str()
      );
    }

    const auto receiver = mReceivers[msgType];
    if (receiver == nullptr) {
      // A peer can send any type byte; warn about the first few only.
      if (mUnroutedMessageCount < kMaxUnroutedMessageWarnings) {
        ++mUnroutedMessageCount;
        fa::string host = NET_GetDottedOctetFromUInt32(mAddr);
        scfa::Warnf(
          "No listener for message type %d received from %s:%d.", static_cast<unsigned>(msgType), host.c_str(), mPort
        );
        if (mUnroutedMessageCount == kMaxUnroutedMessageWarnings) {
          scfa::Warnf("Further messages without a receiver from %s:%d will not be reported.", host.c_str(), mPort);
        }
      }
    } else {
      receiver->ReceiveMessage(&mMessage, this);
    }
    mMessage.mBuff.Clear();
    mMessage.mPos = 0;
    if (mScheduleDestroy) {
      return;
    }
  }

  // A header claiming under 3 bytes stops `Read` for good: nothing after it
  // can be framed, and the input would pile up behind it unread.
  if (mMessage.HasInvalidLength()) {
    scfa::Logf(
      "CNetUDPConnection<%u,%s>::DispatchFromInput(): corrupt message (type %u, size %u), dropping input.",
      mConnector->GetLocalPort(),
      ToString().c_str(),
      static_cast<unsigned>(mMessage.GetType().raw()),
      static_cast<unsigned>(mMessage.GetSize())
    );
    {
      fa::recursive_mutex::scoped_lock lock{mConnector->lock_};
      AbortInput();
    }
    mMessage.mBuff.Clear();
    mMessage.mPos = 0;
    mDispatchedEndOfInput = true;
    CMessage lost{EMatchLobbyMsg::LOBMSG_ConnLostErrored};
    Dispatch(&lost);
    return;
  }

  if (!mInputBuffer.CanRead() && mInputBuffer.VirtAtEnd()) {
    mDispatchedEndOfInput = true;
    // The notice lives on the stack; nothing keeps it.
    CMessage lost{
      mState == kNetStateErrored ? EMatchLobbyMsg::LOBMSG_ConnLostErrored : EMatchLobbyMsg::LOBMSG_ConnLostEof
    };
    Dispatch(&lost);
  }
}

/**
 * Dumps detailed per-connection transport/queue/timing/hash diagnostics.
 */
void CNetUDPConnection::Debug()
{
  const auto time = mConnector->GetTime();
  scfa::Logf("  CNetUDPConnection %p:", static_cast<const void*>(this));
  scfa::Logf("    remote host: %s", ToString().c_str());
  const char* state;
  fa::string stateBuffer;
  if (mState > kNetStateErrored) {
    stateBuffer = scfa::STR_Printf("??? (%d)", mState);
    state = stateBuffer.c_str();
  } else {
    state = NetConnectionStateToStr(mState);
  }
  scfa::Logf("    State: %s", state);
  scfa::Logf("    Prev Send: %7dusec ago", time - mLastSend.mTime);
  scfa::Logf("    Prev Recv: %7dusec ago", time - mLastRecv);
  scfa::Logf("    Prev KeepAlive: %7dusec ago", time - mLastKeepAlive);
  scfa::Logf("    KeepAlive Rate: %d", mKeepAliveFreqUs);
  scfa::Logf("    Next Packet Number: %d", mNextSerialNumber);
  scfa::Logf("    Answers Packet: %d", mInResponseTo);
  if (mSendBy.mTime != 0) {
    scfa::Logf("    Send At: %7dusec from now", mSendBy.mTime - time);
  } else {
    scfa::Logf("    Send At: NA");
  }
  const LONGLONG sentTime = GetSentTime(time);
  scfa::Logf("    Pending: %d bytes", sentTime);
  scfa::Logf("    Next Sequence Offset: %d", mNextSequenceNumber);
  scfa::Logf("    Distant Awaited Sequence Number: %d", mRemoteExpectedSequenceNumber);
  scfa::Logf("    Required Sequence Number: %d", mExpectedSequenceNumber);
  scfa::Logf("    Waiting Output Data: %d", mPendingOutputData.GetLength());
  scfa::Logf("    Written Output Data: %d", mFlushedOutputData);
  scfa::Logf("    Output Finished: %s", mOutputShutdown ? "true" : "false");
  scfa::Logf("    Sent Finished: %s", mSentShutdown ? "true" : "false");
  scfa::Logf("    Pending Payloads:");
  for (const auto* packet : mUnAckedPayloads.owners()) {
    packet->LogPacket("Sent", time);
  }
  scfa::Logf("    Ping Span=%f", mPingTime);
  scfa::Logf("    Ahead Packets:");
  for (const auto* packet : mEarlyPackets.owners()) {
    packet->LogPacket("Received", time);
  }
  scfa::Logf("    Retained Input Data: %d bytes", mInputBuffer.GetLength());
  scfa::Logf("    Observed End of Input: %s", mReceivedEndOfInput ? "true" : "false");
  scfa::Logf("    Delivered End of Stream: %s", mDispatchedEndOfInput ? "true" : "false");
  scfa::Logf("    Closed: %s", mScheduleDestroy ? "true" : "false");
  scfa::Logf("    Gross bytes queued: %llu [%s]", mTotalBytesQueued, mTotalBytesQueuedMD5.Digest().ToString().c_str());
  scfa::Logf("    Gross bytes sent: %llu [%s]", mTotalBytesSent, mTotalBytesSentMD5.Digest().ToString().c_str());
  scfa::Logf(
    "    Gross bytes received: %llu [%s]", mTotalBytesReceived, mTotalBytesReceivedMD5.Digest().ToString().c_str()
  );
  scfa::Logf(
    "    Gross bytes dispatched: %llu [%s]", mTotalBytesDispatched, mTotalBytesDispatchedMD5.Digest().ToString().c_str()
  );
}

/**
 * Adopts peer serial as response target and schedules ACK deadline if idle.
 */
void CNetUDPConnection::AdoptPacket(
  const SNetPacket* packet
)
{
  mInResponseTo = packet->header.mSerialNumber;

  if (mSendBy.mTime == 0) {
    // net_AckDelay (ms) -> us; issue #237: less with net_FastRetransmit.
    const int64_t ackDelayUs = static_cast<int64_t>(NET_AckDelayMs()) * 1000LL;
    mSendBy.mTime = packet->mSentTime + ackDelayUs;
  }
}

/**
 * handler> Drops the inflate filter, closes the input stream and marks the connection errored: DATA after this is
 * discarded, and dispatch reports `LOBMSG_ConnLostErrored` once the buffered messages are delivered.
 */
void CNetUDPConnection::AbortInput()
{
  if (mFilterStream) {
    const auto* z = mFilterStream;
    mFilterStream = nullptr;
    delete z;
  }
  mInputBuffer.Close(scfa::Stream::ModeBoth);
  mState = kNetStateErrored;
  mReceivedEndOfInput = true;
}

/**
 * Updates rolling ping/jitter statistics from packet response serial timing.
 */
void CNetUDPConnection::UpdatePingInfoFromPacket(
  const SNetPacket& packet
)
{
  if (!packet.header.mInResponseTo) {
    return;
  }

  const uint16_t src = packet.header.mInResponseTo;
  const uint32_t index = (src & 0x7F); // 128-entry ring

  if (mTimings[index].mSource == src) {
    // Elapsed time in ms since we timestamped that serial
    const float rawMs = mTimings[index].mTime.ElapsedMilliseconds();

    // Update running stats (median/jitter)
    mPings.Append(rawMs);
    const float filtered = mPings.Median();
    mPingTime = filtered;
    gNetTraffic.pingSamples.fetch_add(1, std::memory_order_relaxed);
    gNetTraffic.pingMicrosSum.fetch_add(static_cast<std::int64_t>(filtered * 1000.0f), std::memory_order_relaxed);
    const float jit = mPings.Jitter(filtered);

    if (net_DebugLevel) {
      scfa::Logf("Ping time: raw=%7.3fms smoothed=%7.3fms, jitter=%7.3f", rawMs, mPingTime, jit);
    }

    // Reset keep-alive cadence to 2s (microseconds)
    mKeepAliveFreqUs = 2'000'000;

    // Added in our engine implementation, issue #529 (net_DuplicateGapMs): with copies on, a serial is timed by its
    // first answer only. A copy reaching the peer after its answer makes it answer that serial once more, late
    // (SendDuplicate). The mark can't match a later serial at this slot: those are src plus a multiple of 128.
    if (net_DuplicateGapMs > 0) {
      mTimings[index].mSource = static_cast<uint16_t>(src + 0x40);
    }
  }
}

/**
 * Inserts DATA packet into future-queue sorted by sequence and rejects duplicates.
 */
bool CNetUDPConnection::InsertEarlySorted(
  SNetPacket* packet
)
{
  // Walk list to find insertion point (first element with seq > p->seq).
  SNetPacket* insertBefore = nullptr;
  for (auto* cur : mEarlyPackets.owners()) {
    if (cur->header.mSequenceNumber == packet->header.mSequenceNumber) {
      // Duplicate of a future DATA - ignore insertion
      return false;
    }

    if (static_cast<int16_t>(cur->header.mSequenceNumber - packet->header.mSequenceNumber) > 0) {
      insertBefore = cur;
      break;
    }
  }

  // Detach from the receive batch. ListUnlink() (not used here) returns the
  // OLD mNext -- some other node entirely, not packet itself -- so using its
  // return value here spliced whatever packet used to point to into
  // mEarlyPackets instead of packet. ListUnlinkSelf() returns `this`.
  const auto node = packet->ListUnlinkSelf();
  if (insertBefore != nullptr) {
    node->ListLinkBefore(insertBefore);
  } else {
    // Insert at tail (before end sentinel)
    node->ListLinkBefore(mEarlyPackets.end().node());
  }
  return true;
}

/**
 * Pops the oldest packet from the early/future queue.
 */
SNetPacket* CNetUDPConnection::EarlyPopFront()
{
  // mEarlyPackets.ListUnlink() (not used here) unlinks the SENTINEL itself
  // from the ring -- it returns the front element (correct value), but also
  // splices the sentinel out, leaving any remaining queued packets linked to
  // each other but unreachable from mEarlyPackets. pop_front() unlinks the
  // front element instead, which is what this needs.
  auto* const node = mEarlyPackets.pop_front();
  return static_cast<SNetPacket*>(node);
}

/**
 * Recomputes ACK early-mask bits from queued future packet sequences.
 */
void CNetUDPConnection::EarlyRebuildAckMask(
  const uint16_t expected,
  uint32_t& mask
)
{
  mask = 0;
  for (const auto* cur : mEarlyPackets.owners()) {
    const int16_t d = static_cast<int16_t>(cur->header.mSequenceNumber - expected);
    if (d >= 1 && d <= 32) {
      mask |= (1u << (d - 1));
    }
  }
}

/**
 * Consumes one in-order DATA packet payload into input pipeline and advances
 * expected sequence/input-end state.
 */
void CNetUDPConnection::ConsumePacketHeaderData(
  SNetPacket* packet
)
{
  const uint16_t payloadLen = packet->header.mPayloadLength;

  if (payloadLen != 0) {
    ConsumeInputBytes(reinterpret_cast<const char*>(&packet->data[0]), payloadLen);
  } else {
    ConsumeEndOfInput();
  }

  // Advance expected sequence
  ++mExpectedSequenceNumber;

  // Return packet to pool
  if (mConnector) {
    mConnector->AddPacket(packet);
  }
}

void CNetUDPConnection::ConsumeInputBytes(
  const char* const payload,
  const std::size_t size
)
{
  // Stats
  mTotalBytesReceived += static_cast<std::int64_t>(size);
  mTotalBytesReceivedMD5.Update(payload, size);

  // Write through filter if present
  try {
    if (mFilterStream) {
      mFilterStream->Write(payload, size);
    } else {
      mInputBuffer.Write(payload, size);
    }
  } catch (const std::exception& e) {
    scfa::Logf("Fault decompressing data from %s: %s", ToString().c_str(), e.what());
    AbortInput();
  }

  // The game thread has fallen this far behind, or a small deflate stream
  // has expanded this far: either way the peer is not playing. The held count,
  // as the game thread moves the read cursor without the pipe's lock.
  if (!mReceivedEndOfInput && mInputBuffer.GetHeldLength() > kMaxBufferedInputBytes) {
    scfa::Logf(
      "CNetUDPConnection<%u,%s>: over %u bytes received and not yet dispatched, dropping input.",
      mConnector->GetLocalPort(),
      ToString().c_str(),
      static_cast<unsigned>(kMaxBufferedInputBytes)
    );
    AbortInput();
  }
}

void CNetUDPConnection::ConsumeEndOfInput()
{
  if (mFilterStream) {
    try {
      mFilterStream->Close(scfa::Stream::ModeBoth);
    } catch (const std::exception& e) {
      scfa::Logf("Fault decompressing data from %s: %s", ToString().c_str(), e.what());
      mState = kNetStateErrored;
    }
    const auto* z = mFilterStream;
    mFilterStream = nullptr;
    delete z;
  }
  mInputBuffer.Close(scfa::Stream::ModeBoth);
  mReceivedEndOfInput = true;
}

/**
 * Compares expected and received 32-byte nonce lanes.
 */
bool CNetUDPConnection::ReceiverNonceDiffers32(
  const char (&expected)[32],
  const char (&received)[32]
) noexcept
{
  return ByteArrayDiffers(expected, received);
}

/**
 * Inserts outbound DATA packet into resend queue ordered by scheduled send time.
 */
void CNetUDPConnection::InsertUnAckedSorted(
  SNetPacket* packet
)
{
  // See InsertEarlySorted's comment: ListUnlinkSelf() returns `this`
  // (packet), not the OLD mNext ListUnlink() would return.
  const auto node = packet->ListUnlinkSelf();

  for (auto* cur : mUnAckedPayloads.owners()) {
    if (packet->mSentTime < cur->mSentTime) {
      node->ListLinkBefore(cur);
      return;
    }
  }
  // append at tail
  node->ListLinkBefore(mUnAckedPayloads.end().node());
}
