// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CClientManagerImpl.h"
#include "CLocalClient.h"
#include "CMessage.h"
#include "CMessageStream.h"
#include "CNetClient.h"
#include "CNetUDPConnection.h"
#include "CNetUDPConnector.h"
#include "CNullClient.h"
#include "LagControl.h"
#include "CReplayClient.h"
#include "EClientMsg.h"
#include "ECmdStreamOp.h"
#include "SessionSave.h"
#include "moho/command/ClientOnlyIds.h"
#include "lua/LuaTableIterator.h"

#include <utility>
#include <algorithm>
#include <iterator>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <cstring>
#include <mutex>
#include <random>

#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "INetConnection.h"
#include "INetConnector.h"
#include "IClientMgrUIInterface.h"
#include "NetConVars.h"
#include "moho/containers/BVIntSet.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/SOCellPos.h"
#include "platform/NanSign.h"

using namespace moho;
namespace
{
  /**
   * Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/978): the commands hold floats as a
   * PC does, whatever the processor of the player who gives them. CDecoder reads them so.
   */
  template <typename Floats>
  void WriteFloats(
    CMessageStream& stream,
    const Floats& value
  )
  {
    const Floats onPc = platform::NansToPc(value);
    stream.Write(&onPc, sizeof(onPc));
  }

  float GetBottleneckUiTimestampMs(
    const CClientManagerImpl& manager
  )
  {
    // Low-dword float pun over Timer::mTime (binary reads only 4 of the 8 bytes).
    float out = 0.0f;
    std::memcpy(&out, &manager.mTimer2.mTime, sizeof(out));
    return out;
  }

  void SetBottleneckUiTimestampMs(
    CClientManagerImpl& manager,
    const float value
  )
  {
    // Low-dword float pun over Timer::mTime (binary writes only 4 of the 8 bytes).
    std::memcpy(&manager.mTimer2.mTime, &value, sizeof(value));
  }

  /**
   * Returns whether at least one non-ejection-pending client is already
   * ejected/eject-pending or has queued through `beat`.
   */
  bool ClientNeedsPartiallyQueuedBeatsUntil(
    CClientManagerImpl& manager,
    const int beat
  )
  {
    const std::size_t count = manager.mClients.size();
    if (count == 0u) {
      return false;
    }

    for (std::size_t index = 0; index < count; ++index) {
      CClientBase* const client = manager.mClients[index];
      if (client->NoEjectionPending()) {
        if (client->mEjected || client->mEjectPending || ((beat - static_cast<int>(client->mQueuedBeat)) <= 0)) {
          return true;
        }
      }
    }

    return false;
  }

  /**
   * It is the furthest beat any non-ejecting client has queued (at least `beat + 1`, as the loop always steps once).
   * The loop stepped one beat per iteration.
   */
  [[nodiscard]] int FurthestPartiallyQueuedBeat(
    CClientManagerImpl& manager,
    const int beat
  )
  {
    std::uint32_t furthestAhead = 1u;
    for (CClientBase* const client : manager.mClients) {
      if (client == nullptr || !client->NoEjectionPending()) {
        continue;
      }

      // The loop's own wrap-safe test, `(beat - mQueuedBeat) <= 0`.
      const auto ahead = static_cast<int32_t>(client->mQueuedBeat - static_cast<std::uint32_t>(beat));
      if (ahead > 0 && static_cast<std::uint32_t>(ahead) > furthestAhead) {
        furthestAhead = static_cast<std::uint32_t>(ahead);
      }
    }

    return static_cast<int>(static_cast<std::uint32_t>(beat) + furthestAhead);
  }
} // namespace

/**
 * Initializes marshaller vtable and binds owner client-manager pointer.
 */
CMarshaller::CMarshaller(
  CClientManagerImpl* manager
)
  : mClientManager(manager)
{}

/**
 * Runs interface-base teardown for `IClientManager`.
 */
IClientManager::~IClientManager() = default;

/**
 * Initializes client-manager runtime state, client vector storage, and
 * timing/connectivity lanes.
 */
CClientManagerImpl::CClientManagerImpl(
  const std::size_t clientCount,
  INetConnector* const connector,
  const int gameSpeed,
  const bool adjustableGameSpeed
)
  : mLock()
  , mInterface(nullptr)
  , mClients()
  , mConnector(connector)
  , mLocalClient(nullptr)
  , mWeAreReady(false)
  , mEveryoneIsReady(false)
  , mDispatchedBeat(0)
  , mAvailableBeat(0)
  , mFullyQueuedBeat(0)
  , mPartiallyQueuedBeat(0)
  , mGameSpeedClock(0)
  , mGameSpeedRequester(0)
  , mGameSpeed(gameSpeed)
  , mAdjustableGameSpeed(adjustableGameSpeed)
  , mCurrentEvent(nullptr)
  , gap(0)
  , mTimer3()
  , mStampBuffer()
  , mStream()
  , mLastEmittedCommandSource(0xFF)
  , mInDoBeat(false)
  , mDispatchedTimer()
  , mTimer2()
  , mStreamCheck(
      net_CheckOrderStreams > 0 ? std::make_unique<CommandStreamCheck>(clientCount, net_CheckOrderStreams >= 2)
                                : nullptr
    )
  , mPeerFeatures(std::make_unique<CPeerFeatures>(clientCount))
{
  mClients.resize(clientCount, nullptr);
  for (std::atomic<std::int32_t>& beat : mBecameCarriedAtBeat) {
    beat.store(0, std::memory_order_relaxed);
  }
  for (std::atomic<std::int8_t>& speaker : mCarriedSpeaker) {
    speaker.store(-1, std::memory_order_relaxed);
  }
  for (std::atomic<std::int64_t>& orders : mCarriedOrdersIn) {
    orders.store(0, std::memory_order_relaxed);
  }
  mSeatSource.assign(clientCount, std::int16_t{-1});
  for (std::atomic<std::int32_t>& beat : mBecameSimulatingAtBeat) {
    beat.store(0, std::memory_order_relaxed);
  }
  // A manager with no clients (`CRemoteClientManager`) stands beside a session's real one.
  if (clientCount != 0) {
    NET_ResetReadyDeparture();
  }
}

/**
 * Added in our engine implementation (wld_PreciseSharedStart): see the
 * declaration.
 */
void CClientManagerImpl::NoteClientReady(
  const int clientIndex
)
{
  std::scoped_lock lock(mLock);
  mPeerFeatures->NoteReady(clientIndex, NET_SteadyClockMicroseconds());
}

/**
 * Added in our engine implementation (wld_PreciseSharedStart): see the
 * declaration.
 */
std::int64_t CClientManagerImpl::EstimateSharedStartUs(
  const bool logDetails
)
{
  struct SReadyTiming
  {
    std::size_t mIndex;
    std::int64_t mHandledUs;
    float mPingMs;
    std::int64_t mLeftUs;
  };

  std::scoped_lock lock(mLock);
  fa::vector<SReadyTiming> timings;
  std::int64_t start = 0;
  for (std::size_t index = 0; index < mClients.size(); ++index) {
    CClientBase* const client = mClients[index];
    if (client == nullptr || !client->NoEjectionPending()) {
      continue;
    }
    const std::int64_t handledUs = mPeerFeatures->ReadyUs(static_cast<int>(index));
    if (handledUs == 0) {
      return 0;
    }
    // Every ready message is timed as it left its sender. Ours: when our connection sent it
    // (NET_GetReadyDepartureUs). A peer's: when it was handled here, less the one-way trip, which
    // is half of what is left of its ping after the peer's wait before it acknowledges
    // (`PeerAckDelayMs`: what it announced, or as this client does if it announced nothing).
    // The local client reports a ping of 0.
    const float pingMs = client->GetStatusMetricA();
    std::int64_t leftUs = handledUs;
    if (pingMs > 0.0f) {
      const float ackDelayMs = static_cast<float>(mPeerFeatures->PeerAckDelayMs(static_cast<int>(index)));
      const float oneWayMs = std::max(0.0f, (pingMs - ackDelayMs) * 0.5f);
      leftUs = handledUs - static_cast<std::int64_t>(oneWayMs * 1000.0f);
    } else if (mLocalClient == client && mClients.size() > 1) {
      // Not known until our ready message has left; the caller asks again.
      leftUs = NET_GetReadyDepartureUs();
      if (leftUs == 0) {
        return 0;
      }
    }
    timings.push_back(SReadyTiming{index, handledUs, pingMs, leftUs});
    start = std::max(start, leftUs);
  }

  if (logDetails) {
    // Times are relative to the shared start, which is the latest departure; players on one PC
    // read one steady clock, so the absolute time compares their estimates directly.
    scfa::Logf("SharedStart: %lld us on the steady clock", static_cast<long long>(start));
    for (const SReadyTiming& timing : timings) {
      const float handledMs = static_cast<float>(timing.mHandledUs - start) * 0.001f;
      const float leftMs = static_cast<float>(timing.mLeftUs - start) * 0.001f;
      if (static_cast<CClientBase*>(mLocalClient) == mClients[timing.mIndex]) {
        scfa::Logf(
          "SharedStart: client %d (this one) queued its ready at %+.1f ms, it left at %+.1f ms",
          static_cast<int>(timing.mIndex),
          handledMs,
          leftMs
        );
      } else {
        scfa::Logf(
          "SharedStart: client %d's ready arrived at %+.1f ms, ping %.1f ms, so it left at %+.1f ms",
          static_cast<int>(timing.mIndex),
          handledMs,
          timing.mPingMs,
          leftMs
        );
      }
    }
  }
  return start;
}

/**
 * Added in our engine implementation: see the declaration.
 */
void CClientManagerImpl::NoteDivergentOrders()
{
  const auto nickname = [this](const int index) -> fa::string {
    const bool known = index >= 0 && static_cast<std::size_t>(index) < mClients.size() && mClients[index] != nullptr;
    return known ? mClients[static_cast<std::size_t>(index)]->GetNickname() : fa::string("?");
  };
  const bool stopped = mStreamCheck->StopsOnDivergence();

  for (const CommandStreamCheck::Divergence& divergence : mStreamCheck->TakeFindings()) {
    const fa::string sender = nickname(divergence.sender);
    const fa::string reporter = nickname(divergence.reporter);
    const bool selfReport = divergence.sender == divergence.reporter;

    if (selfReport) {
      scfa::Warnf(
        "NET: %s's orders as received here differ from what %s acknowledged sending at beat %u: %s sent "
        "different orders to different players, or they were changed on the way to this client. Desyncs "
        "against %s are logged here and not reported to FAF. %s",
        sender.c_str(),
        sender.c_str(),
        static_cast<unsigned>(divergence.beat),
        sender.c_str(),
        sender.c_str(),
        stopped ? "No further beat will run." : "The game goes on."
      );
    } else {
      scfa::Warnf(
        "NET: %s's orders at beat %u differ between this client and %s: either %s sent different orders to "
        "different players or %s misreported them. %s",
        sender.c_str(),
        static_cast<unsigned>(divergence.beat),
        reporter.c_str(),
        sender.c_str(),
        reporter.c_str(),
        stopped ? "No further beat will run." : "The game goes on; a desync may follow."
      );
    }

    if (mInterface != nullptr) {
      mInterface->NoteOrdersDiffer(sender, reporter, selfReport, stopped);
    }
  }
}

/**
 * Added in our engine implementation: see the declaration.
 */
bool CClientManagerImpl::OrdersAlteredFrom(
  const CommandSourceId source
)
{
  std::scoped_lock lock(mLock);
  if (mStreamCheck == nullptr) {
    return false;
  }
  for (const CClientBase* const client : mClients) {
    if (client == nullptr || !mStreamCheck->ProvenAltered(client->GetIndex())) {
      continue;
    }
    // Checksums go out under a client's own sources (CClientBase::UpdateState); a carried player sends none.
    if (client->mCommandSourceId == source || client->mValidCommandSources.Contains(source)) {
      return true;
    }
  }
  return false;
}

/**
 * Allocates and constructs one `CClientManagerImpl`.
 */
CClientManagerImpl* moho::CLIENT_CreateClientManager(
  const std::size_t clientCount,
  INetConnector* const connector,
  const int gameSpeed,
  const bool adjustableGameSpeed
)
{
  return new CClientManagerImpl(clientCount, connector, gameSpeed, adjustableGameSpeed);
}

void CMarshaller::SetCommandSource(
  const CommandSourceId sourceId
)
{
  CMessage message{ECmdStreamOp::CMDST_SetCommandSource};
  CMessageStream stream{message};
  const auto sourceByte = static_cast<std::uint8_t>(sourceId);
  stream.Write(sourceByte);
  std::scoped_lock lock(mClientManager->mLock);
  mClientManager->mLocalStreamSource = sourceId;
  mClientManager->ProcessClients(message);
}

/**
 * Added in our engine implementation: see the declaration.
 */
void CClientManagerImpl::SetCarriedSources(
  const BVIntSet& sources
)
{
  std::scoped_lock lock(mLock);
  mCarriedSources = sources;
  mCarriedEndedHere = BVIntSet();
}

bool CClientManagerImpl::AdmitSeat(
  const std::int32_t seat,
  const CommandSourceId source,
  const std::int32_t beat
)
{
  if (mAdmission.seat >= 0 || seat < 0 || static_cast<std::size_t>(seat) >= mClients.size()) {
    return false;
  }
  CClientBase* const client = mClients[static_cast<std::size_t>(seat)];
  // A kept seat is one that counts as left and never had a source; the beat has to be one nobody has run.
  if (
    client == nullptr || client == mLocalClient || !client->mEjected || client->mCommandSourceId != 0xFFu ||
    !mCarriedSources.Contains(static_cast<unsigned int>(source)) ||
    mSeatSource[static_cast<std::size_t>(seat)] != static_cast<std::int16_t>(source) || beat <= mDispatchedBeat
  ) {
    return false;
  }
  const std::int32_t before = beat - 1;
  client->mEjected = false;
  client->mEjectPending = false;
  client->mEjectRequests.clear();
  client->mPipe.VirtFlush();
  for (CMessage left{}; client->mPipe.GetLength() != 0u && left.ReadMessage(&client->mPipe);) {
    left.Clear();
  }
  client->mQueuedBeat = static_cast<std::uint32_t>(before);
  client->mDispatchedBeat = static_cast<std::uint32_t>(before);
  client->mAvailableBeatRemote = static_cast<std::uint32_t>(before);
  client->mLatestBeatDispatchedRemote = before;
  client->mSimRate = 50;
  client->mReady = true;
  // Who holds whose data: the seat has everyone's through the beat before, and everyone has the seat's.
  for (std::int32_t& ack : client->mLatestAckReceived) {
    ack = before;
  }
  for (CClientBase* const other : mClients) {
    if (other != nullptr && static_cast<std::size_t>(seat) < other->mLatestAckReceived.size()) {
      other->mLatestAckReceived[static_cast<std::size_t>(seat)] = before;
    }
  }
  if (mStreamCheck != nullptr) {
    mStreamCheck->ResetStream(seat);
  }
  mAdmission = SSeatAdmission{seat, source, beat};
  scfa::Logf(
    "TAKEOVER: client %d:%s is admitted: its seat plays from beat %d under command source %d",
    seat,
    client->GetNickname().c_str(),
    beat,
    static_cast<int>(source)
  );
  return true;
}

bool CClientManagerImpl::TakeoverSeatOpen(
  const std::int32_t seat
) const
{
  if (seat < 0 || static_cast<std::size_t>(seat) >= mClients.size()) {
    return false;
  }
  const CClientBase* const client = mClients[static_cast<std::size_t>(seat)];
  const std::int16_t source = mSeatSource[static_cast<std::size_t>(seat)];
  if (
    client == nullptr || client == mLocalClient || source < 0 ||
    !mCarriedSources.Contains(static_cast<unsigned int>(source))
  ) {
    return false;
  }
  // Either nobody has it yet, or it is the one being admitted, whose player may still be linking to this client.
  return mAdmission.seat >= 0 ? mAdmission.seat == seat : client->mEjected;
}

bool CClientManagerImpl::TakeoverPending(
  const CommandSourceId source
)
{
  std::scoped_lock lock(mLock);
  return mAdmission.seat >= 0 && mAdmission.source == source;
}

namespace
{
  constexpr std::uint8_t kRosterEjected = 1u;
  constexpr std::uint8_t kRosterEjectPending = 2u;

  template <class T>
  void PutRoster(
    std::vector<char>& out,
    const T value
  )
  {
    const char* const bytes = reinterpret_cast<const char*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
  }

  template <class T>
  [[nodiscard]] bool TakeRoster(
    const char*& at,
    const char* const end,
    T& value
  )
  {
    if (static_cast<std::size_t>(end - at) < sizeof(T)) {
      return false;
    }
    std::memcpy(&value, at, sizeof(T));
    at += sizeof(T);
    return true;
  }
} // namespace

std::vector<char> CClientManagerImpl::WriteTakeoverRoster() const
{
  std::vector<char> out;
  PutRoster(out, mAdmission.beat);
  PutRoster(out, static_cast<std::uint8_t>(mAdmission.seat));
  PutRoster(out, static_cast<std::uint8_t>(mAdmission.source));
  PutRoster(out, static_cast<std::uint8_t>(mLastEmittedCommandSource));
  PutRoster(out, static_cast<std::int32_t>(mGameSpeed));
  PutRoster(out, static_cast<std::int32_t>(mGameSpeedClock));
  PutRoster(out, static_cast<std::int32_t>(mGameSpeedRequester));
  PutRoster(out, static_cast<std::uint8_t>(mClients.size()));
  for (const CClientBase* const client : mClients) {
    const std::uint8_t flags = static_cast<std::uint8_t>(
      (client->mEjected ? kRosterEjected : 0u) | (client->mEjectPending ? kRosterEjectPending : 0u)
    );
    PutRoster(out, flags);
    PutRoster(out, static_cast<std::uint8_t>(client->mCommandSourceId));
    PutRoster(out, static_cast<std::int32_t>(client->mSimRate));
    // Who has asked to eject this player, and after which beat: the beat it ends at comes from all of them.
    PutRoster(out, static_cast<std::uint8_t>(client->mEjectRequests.size()));
    for (const SEjectRequest& request : client->mEjectRequests) {
      PutRoster(out, static_cast<std::uint8_t>(request.mRequester->GetIndex()));
      PutRoster(out, static_cast<std::int32_t>(request.mAfterBeat));
    }
  }
  std::vector<std::uint8_t> carried;
  for (unsigned int source = 0; source < 255u; ++source) {
    if (mCarriedSources.Contains(source)) {
      carried.push_back(static_cast<std::uint8_t>(source));
    }
  }
  PutRoster(out, static_cast<std::uint8_t>(carried.size()));
  for (const std::uint8_t source : carried) {
    PutRoster(out, source);
    PutRoster(out, mCarriedSpeaker[source].load(std::memory_order_relaxed));
    PutRoster(out, mBecameCarriedAtBeat[source].load(std::memory_order_relaxed));
  }
  // Issue #721: a build before it stops reading here.
  for (const std::uint8_t source : carried) {
    PutRoster(out, mCarriedOrdersIn[source].load(std::memory_order_relaxed));
  }
  return out;
}

bool CClientManagerImpl::TakeoverFitsLeavingPlayers() const
{
  for (const CClientBase* const client : mClients) {
    if (client == nullptr || client->mEjected || !client->mEjectPending) {
      continue;
    }
    std::int32_t last = static_cast<std::int32_t>(client->mQueuedBeat);
    for (const SEjectRequest& request : client->mEjectRequests) {
      last = std::min(last, static_cast<std::int32_t>(request.mAfterBeat));
    }
    if (last >= mAdmission.beat) {
      return false;
    }
  }
  return true;
}

bool CClientManagerImpl::ApplyTakeoverRoster(
  const char* const data,
  const std::size_t size
)
{
  const char* at = data;
  const char* const end = data + size;
  std::int32_t beat = 0;
  std::uint8_t seat = 0;
  std::uint8_t source = 0;
  std::uint8_t lastEmitted = 0;
  std::int32_t speed = 0;
  std::int32_t speedClock = 0;
  std::int32_t speedRequester = 0;
  std::uint8_t seats = 0;
  if (
    !TakeRoster(at, end, beat) || !TakeRoster(at, end, seat) || !TakeRoster(at, end, source) ||
    !TakeRoster(at, end, lastEmitted) || !TakeRoster(at, end, speed) || !TakeRoster(at, end, speedClock) ||
    !TakeRoster(at, end, speedRequester) || !TakeRoster(at, end, seats)
  ) {
    return false;
  }
  if (
    seats != mClients.size() || mLocalClient == nullptr ||
    seat != static_cast<std::uint8_t>(mLocalClient->GetIndex()) ||
    source != static_cast<std::uint8_t>(mLocalClient->mCommandSourceId) || beat < 1
  ) {
    scfa::Warnf(
      "TAKEOVER: the game's roster is for seat %d, source %d, of %d seats: not this player's", seat, source, seats
    );
    return false;
  }
  for (CClientBase* const client : mClients) {
    std::uint8_t flags = 0;
    std::uint8_t clientSource = 0xFFu;
    std::int32_t simRate = 0;
    std::uint8_t requests = 0;
    if (
      !TakeRoster(at, end, flags) || !TakeRoster(at, end, clientSource) || !TakeRoster(at, end, simRate) ||
      !TakeRoster(at, end, requests)
    ) {
      return false;
    }
    for (std::uint8_t request = 0; request < requests; ++request) {
      std::uint8_t requester = 0;
      std::int32_t afterBeat = 0;
      if (!TakeRoster(at, end, requester) || !TakeRoster(at, end, afterBeat) || requester >= mClients.size()) {
        return false;
      }
      if (client != mLocalClient) {
        client->AddOrUpdateEjectRequest(mClients[requester], afterBeat);
      }
    }
    if (client == mLocalClient) {
      continue;
    }
    const bool gone = (flags & (kRosterEjected | kRosterEjectPending)) != 0u;
    // A seat with no link is one nobody sits on; any other kind of client stands for a player.
    const auto* const net = dynamic_cast<const CNetClient*>(client);
    const bool linked = net == nullptr || net->mConnection != nullptr;
    if (gone == linked) {
      scfa::Warnf(
        "TAKEOVER: client %d:%s %s, and this player has %s to it",
        client->GetIndex(),
        client->GetNickname().c_str(),
        gone ? "has left the game" : "plays the game",
        linked ? "a link" : "no link"
      );
      return false;
    }
    client->mEjected = (flags & kRosterEjected) != 0u;
    client->mEjectPending = gone;
    client->mCommandSourceId = clientSource;
    BVIntSet valid{};
    if (clientSource != 0xFFu) {
      (void)valid.Add(clientSource);
    }
    client->mValidCommandSources = valid;
    client->mSimRate = simRate;
  }
  std::uint8_t carriedCount = 0;
  if (!TakeRoster(at, end, carriedCount)) {
    return false;
  }
  BVIntSet carried{};
  std::vector<std::uint8_t> carriedSources;
  for (std::uint8_t index = 0; index < carriedCount; ++index) {
    std::uint8_t carriedSource = 0;
    std::int8_t speaker = -1;
    std::int32_t since = 0;
    if (!TakeRoster(at, end, carriedSource) || !TakeRoster(at, end, speaker) || !TakeRoster(at, end, since)) {
      return false;
    }
    carriedSources.push_back(carriedSource);
    // This player's own source is the one that stops being carried.
    if (carriedSource == source) {
      continue;
    }
    (void)carried.Add(carriedSource);
    mCarriedSpeaker[carriedSource].store(speaker, std::memory_order_relaxed);
    mBecameCarriedAtBeat[carriedSource].store(since, std::memory_order_relaxed);
  }
  // Issue #721: how many of each one's orders are in the game; a build before it doesn't say.
  for (const std::uint8_t carriedSource : carriedSources) {
    std::int64_t orders = -1;
    if (at != end && !TakeRoster(at, end, orders)) {
      return false;
    }
    mCarriedOrdersIn[carriedSource].store(orders, std::memory_order_relaxed);
  }
  mCarriedSources = carried;
  mCarriedEndedHere = BVIntSet();
  mLastEmittedCommandSource = lastEmitted;
  mGameSpeed = speed;
  mGameSpeedClock = speedClock;
  mGameSpeedRequester = speedRequester;
  mBecameSimulatingAtBeat[source].store(beat, std::memory_order_relaxed);
  scfa::Logf(
    "TAKEOVER: this player takes seat %d and simulates from beat %d under command source %d; %u player(s) stay carried",
    seat,
    beat,
    source,
    static_cast<unsigned int>(carried.Count())
  );
  return true;
}

void CClientManagerImpl::GiveSeatItsSource(
  const std::int32_t seat,
  const CommandSourceId source,
  const std::int32_t beat
)
{
  CClientBase* const client = mClients[static_cast<std::size_t>(seat)];
  BVIntSet sources{};
  (void)sources.Add(static_cast<unsigned int>(source));
  client->mValidCommandSources = sources;
  client->mCommandSourceId = static_cast<std::uint32_t>(source);
  (void)mCarriedSources.Remove(static_cast<unsigned int>(source));
  mCarriedSources.Finalize();
  mCarriedSpeaker[static_cast<std::size_t>(source)].store(-1, std::memory_order_relaxed);
  mBecameCarriedAtBeat[static_cast<std::size_t>(source)].store(0, std::memory_order_relaxed);
  mBecameSimulatingAtBeat[static_cast<std::size_t>(source)].store(beat, std::memory_order_relaxed);
  scfa::Logf(
    "TAKEOVER: client %d:%s simulates from beat %d: command source %d is its own",
    seat,
    client->GetNickname().c_str(),
    beat,
    static_cast<int>(source)
  );
}

namespace
{
  void SendSetCommandSource(
    CClientManagerImpl& manager,
    const CommandSourceId sourceId
  )
  {
    CMessage message{ECmdStreamOp::CMDST_SetCommandSource};
    CMessageStream stream{message};
    stream.Write(static_cast<std::uint8_t>(sourceId));
    manager.ProcessClients(message);
  }
} // namespace

bool CClientManagerImpl::CarriedElsewhere(
  const CommandSourceId source
)
{
  const std::scoped_lock lock(mLock);
  return mCarriedElsewhere.Contains(static_cast<unsigned int>(source));
}

CClientManagerImpl::SOrdersSettling CClientManagerImpl::BeginOrdersSettling()
{
  const std::scoped_lock lock(mLock);
  SOrdersSettling settling;
  settling.ownBeat = mLocalClient != nullptr ? static_cast<std::int32_t>(mLocalClient->mQueuedBeat) + 1 : 0;
  settling.peerBeats.assign(mClients.size(), -1);
  return settling;
}

void CClientManagerImpl::CountCarriedOrder(
  const CommandSourceId source
)
{
  // The merging thread alone writes it.
  const std::int64_t orders = mCarriedOrdersIn[source].load(std::memory_order_relaxed);
  if (orders >= 0) {
    mCarriedOrdersIn[source].store(orders + 1, std::memory_order_relaxed);
  }
}

void CClientManagerImpl::NoteCarriedArrival(
  const CClientBase& client,
  const CommandSourceId source
)
{
  if (&client == static_cast<const CClientBase*>(mLocalClient)) {
    mCarriedArriving[source] = std::max(mCarriedArriving[source] - 1, 0);
    (void)mCarriedElsewhere.Remove(static_cast<unsigned int>(source));
  } else if (mCarriedArriving[source] == 0) {
    (void)mCarriedElsewhere.Add(static_cast<unsigned int>(source));
  }
  mCarriedElsewhere.Finalize();
}

std::optional<std::int64_t> CClientManagerImpl::CarriedOrdersSettled(
  const CommandSourceId source,
  SOrdersSettling& settling
)
{
  const std::scoped_lock lock(mLock);
  const std::int32_t played = mDispatchedBeat;
  bool settled = played >= settling.ownBeat;
  for (std::size_t index = 0; index < mClients.size() && index < settling.peerBeats.size(); ++index) {
    const CClientBase* const client = mClients[index];
    if (client == nullptr || client == mLocalClient || client->mEjected) {
      continue;
    }
    // A player that has played this one's beat speaks for the source no more; what it had sent by then is in its beats
    // up to the one after the last that has come.
    std::int32_t& last = settling.peerBeats[index];
    if (last < 0 && client->mLatestBeatDispatchedRemote >= settling.ownBeat) {
      last = static_cast<std::int32_t>(client->mQueuedBeat) + 1;
    }
    settled = settled && last >= 0 && played >= last;
  }
  if (!settled) {
    RequestBeat(); // a paused game issues none of its own
    return std::nullopt;
  }
  return mCarriedOrdersIn[source].load(std::memory_order_relaxed);
}

CClientManagerImpl::CarriedOrders::CarriedOrders(
  CClientManagerImpl& manager,
  const CommandSourceId source,
  const EPurpose purpose
)
  : mManager(manager)
  , mSource(source)
{
  mManager.mLock.lock();
  mActive = mManager.mCarriedSources.Contains(static_cast<unsigned int>(source)) &&
    !mManager.mCarriedEndedHere.Contains(static_cast<unsigned int>(source));
  // Issue #725: from the beat its own seat plays, the player's orders come in that seat's stream.
  const SSeatAdmission& admission = mManager.mAdmission;
  if (
    mActive && admission.seat >= 0 && admission.source == source && mManager.mLocalClient != nullptr &&
    static_cast<std::int32_t>(mManager.mLocalClient->mQueuedBeat) + 1 >= admission.beat
  ) {
    mActive = false;
  }
  if (purpose == EPurpose::Arrival) {
    (void)mManager.mCarriedElsewhere.Remove(static_cast<unsigned int>(source));
    mManager.mCarriedElsewhere.Finalize();
  } else if (mManager.mCarriedElsewhere.Contains(static_cast<unsigned int>(source))) {
    mActive = false;
  }
  if (mActive) {
    SendSetCommandSource(mManager, source);
    mManager.mCarriedArriving[source] += purpose == EPurpose::Arrival ? 1 : 0;
  }
}

CClientManagerImpl::CarriedOrders::~CarriedOrders()
{
  if (mActive) {
    SendSetCommandSource(mManager, mManager.mLocalStreamSource);
    mManager.RequestBeat();
  }
  mManager.mLock.unlock();
}

void CClientManagerImpl::CarriedOrders::Skip()
{
  if (mActive) {
    SendSetCommandSource(mManager, mSource);
  }
}

void CClientManagerImpl::CarriedOrders::Terminate()
{
  if (mActive) {
    CMessage message{ECmdStreamOp::CMDST_CommandSourceTerminated};
    mManager.ProcessClients(message);
    (void)mManager.mCarriedEndedHere.Add(static_cast<unsigned int>(mSource));
  }
}

void CMarshaller::OnCommandSourceTerminated()
{
  CMessage message{ECmdStreamOp::CMDST_CommandSourceTerminated};
  mClientManager->ProcessClients(message);
}

void CMarshaller::VerifyChecksum(
  const scfa::MD5Digest& digest,
  const CSeqNo seqNo
)
{
  CMessage message{ECmdStreamOp::CMDST_VerifyChecksum};
  CMessageStream stream{message};
  stream.Write(&digest, sizeof(digest));
  stream.Write(seqNo);
  mClientManager->ProcessClients(message);
}

void CMarshaller::RequestPause()
{
  CMessage message{ECmdStreamOp::CMDST_RequestPause};
  mClientManager->ProcessClients(message);
}

void CMarshaller::Resume()
{
  CMessage message{ECmdStreamOp::CMDST_Resume};
  mClientManager->ProcessClients(message);
}

void CMarshaller::SingleStep()
{
  CMessage message{ECmdStreamOp::CMDST_SingleStep};
  mClientManager->ProcessClients(message);
}

void CMarshaller::CreateUnit(
  const std::uint32_t armyIndex,
  const RResId& blueprintId,
  const SCoordsVec2& pos,
  const float heading
)
{
  CMessage message{ECmdStreamOp::CMDST_CreateUnit};
  CMessageStream stream{message};
  const auto armyByte = static_cast<std::uint8_t>(armyIndex);
  stream.Write(armyByte);
  stream.Write(blueprintId.name);
  WriteFloats(stream, pos);
  WriteFloats(stream, heading);
  mClientManager->ProcessClients(message);
}

void CMarshaller::CreateProp(
  const char* blueprintPath,
  const moho::math::Vector3f& pos
)
{
  CMessage message{ECmdStreamOp::CMDST_CreateProp};
  CMessageStream stream{message};
  stream.Write(blueprintPath);
  WriteFloats(stream, pos);
  mClientManager->ProcessClients(message);
}

void CMarshaller::DestroyEntity(
  const EntId entityId
)
{
  if (IsClientOnlyUnitId(static_cast<std::uint32_t>(entityId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_DestroyEntity};
  CMessageStream stream{message};
  stream.Write(entityId);
  mClientManager->ProcessClients(message);
}

void CMarshaller::WarpEntity(
  const EntId entityId,
  const VTransform& transform
)
{
  if (IsClientOnlyUnitId(static_cast<std::uint32_t>(entityId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_WarpEntity};
  CMessageStream stream{message};
  stream.Write(entityId);
  WriteFloats(stream, transform);
  mClientManager->ProcessClients(message);
}

void CMarshaller::ProcessInfoPair(
  const EntId entityId,
  const scfa::StrArg key,
  const scfa::StrArg value
)
{
  if (IsClientOnlyUnitId(static_cast<std::uint32_t>(entityId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_ProcessInfoPair};
  CMessageStream stream{message};
  stream.Write(entityId);
  stream.Write(key);
  stream.Write(value);
  mClientManager->ProcessClients(message);
}

void CMarshaller::IssueCommand(
  const BVSet<EntId, EntIdUniverse>& entities,
  const SSTICommandIssueData& commandData,
  const bool clear
)
{
  // Added in our engine implementation (ClientOnlyIds.h): no client-only unit or target reaches the
  // stream, and an order that had only client-only units is not sent at all.
  if (IsClientOnlyTarget(commandData.mTarget) || IsClientOnlyTarget(commandData.mTarget2)) {
    return;
  }
  BVSet<EntId, EntIdUniverse> filteredStorage{};
  const BVSet<EntId, EntIdUniverse>& sent = WithoutClientOnlyUnits(entities, filteredStorage);
  if (&sent != &entities && sent.begin() == sent.end()) {
    return;
  }
  CMessage message{ECmdStreamOp::CMDST_IssueCommand};
  CMessageStream stream{message};
  WriteEntIdSet(stream, sent);
  WriteCommandData(stream, commandData);
  const auto clearByte = static_cast<std::uint8_t>(clear);
  stream.Write(clearByte);
  mClientManager->ProcessClients(message);
}

void CMarshaller::IssueFactoryCommand(
  const BVSet<EntId, EntIdUniverse>& entities,
  const SSTICommandIssueData& commandData,
  const bool clear
)
{
  // Added in our engine implementation (ClientOnlyIds.h): no client-only unit or target reaches the
  // stream, and an order that had only client-only units is not sent at all.
  if (IsClientOnlyTarget(commandData.mTarget) || IsClientOnlyTarget(commandData.mTarget2)) {
    return;
  }
  BVSet<EntId, EntIdUniverse> filteredStorage{};
  const BVSet<EntId, EntIdUniverse>& sent = WithoutClientOnlyUnits(entities, filteredStorage);
  if (&sent != &entities && sent.begin() == sent.end()) {
    return;
  }
  CMessage message{ECmdStreamOp::CMDST_IssueFactoryCommand};
  CMessageStream stream{message};
  WriteEntIdSet(stream, sent);
  WriteCommandData(stream, commandData);
  const auto clearByte = static_cast<std::uint8_t>(clear);
  stream.Write(clearByte);
  mClientManager->ProcessClients(message);
}

void CMarshaller::IncreaseCommandCount(
  const CmdId cmdId,
  const int count
)
{
  if (IsClientOnlyCommand(static_cast<std::int32_t>(cmdId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_IncreaseCommandCount};
  CMessageStream stream{message};
  stream.Write(cmdId);
  stream.Write(count);
  mClientManager->ProcessClients(message);
}

void CMarshaller::DecreaseCommandCount(
  const CmdId cmdId,
  const int count
)
{
  if (IsClientOnlyCommand(static_cast<std::int32_t>(cmdId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_DecreaseCommandCount};
  CMessageStream stream{message};
  stream.Write(cmdId);
  stream.Write(count);
  mClientManager->ProcessClients(message);
}

void CMarshaller::SetCommandTarget(
  const CmdId cmdId,
  const SSTITarget& target
)
{
  if (IsClientOnlyCommand(static_cast<std::int32_t>(cmdId)) || IsClientOnlyTarget(target)) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_SetCommandTarget};
  CMessageStream stream{message};
  stream.Write(cmdId);
  WriteTarget(stream, target);
  mClientManager->ProcessClients(message);
}

void CMarshaller::SetCommandType(
  const CmdId cmdId,
  const EUnitCommandType type
)
{
  if (IsClientOnlyCommand(static_cast<std::int32_t>(cmdId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_SetCommandType};
  CMessageStream stream{message};
  stream.Write(cmdId);
  const auto typeWord = std::to_underlying(type);
  stream.Write(typeWord);
  mClientManager->ProcessClients(message);
}

void CMarshaller::SetCommandCells(
  const CmdId cmdId,
  const scfa::core::FastVector<SOCellPos>& cells,
  const moho::math::Vector3<float>& pos
)
{
  if (IsClientOnlyCommand(static_cast<std::int32_t>(cmdId))) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_SetCommandCells};
  CMessageStream stream{message};
  stream.Write(cmdId);
  WriteCells(stream, cells);
  WriteFloats(stream, pos);
  mClientManager->ProcessClients(message);
}

void CMarshaller::RemoveCommandFromUnitQueue(
  const CmdId cmdId,
  const EntId entityId
)
{
  if (
    IsClientOnlyCommand(static_cast<std::int32_t>(cmdId)) || IsClientOnlyUnitId(static_cast<std::uint32_t>(entityId))
  ) {
    return; // Added in our engine implementation: see ClientOnlyIds.h
  }
  CMessage message{ECmdStreamOp::CMDST_RemoveCommandFromQueue};
  CMessageStream stream{message};
  stream.Write(cmdId);
  stream.Write(entityId);
  mClientManager->ProcessClients(message);
}

void CMarshaller::ExecuteDebugCommand(
  const char* commandText,
  const moho::math::Vector3<float>& worldPos,
  const std::uint32_t armyIndex,
  const BVSet<EntId, EntIdUniverse>& entities
)
{
  BVSet<EntId, EntIdUniverse> filteredStorage{}; // Added in our engine implementation: see ClientOnlyIds.h
  const BVSet<EntId, EntIdUniverse>& sent = WithoutClientOnlyUnits(entities, filteredStorage);
  CMessage message{ECmdStreamOp::CMDST_DebugCommand};
  CMessageStream stream{message};
  stream.Write(commandText);
  WriteFloats(stream, worldPos);
  const auto armyByte = static_cast<std::uint8_t>(armyIndex);
  stream.Write(armyByte);
  WriteEntIdSet(stream, sent);
  mClientManager->ProcessClients(message);
}

void CMarshaller::ExecuteLuaInSim(
  const char* functionName,
  const LuaPlus::LuaObject& args
)
{
  CMessage message{ECmdStreamOp::CMDST_ExecuteLuaInSim};
  CMessageStream stream{message};
  stream.Write(functionName);
  if (!const_cast<LuaPlus::LuaObject&>(args).ToByteStream(stream)) {
    scfa::Die("Unable to package lua args");
  }
  mClientManager->ProcessClients(message);
}

namespace
{
  /**
   * Added in our engine implementation (ClientOnlyIds.h): whether a sim callback's arguments name a client-only unit
   * alive now. Only live ones match, so another number that happens to fall in the range keeps its callback.
   */
  [[nodiscard]] bool LuaArgsNameClientOnlyUnit(
    const LuaPlus::LuaObject& value,
    const int depth
  )
  {
    if (value.IsString()) {
      const char* const text = value.GetString();
      if (text == nullptr || *text == '\0') {
        return false;
      }
      std::uint64_t id = 0;
      for (const char* c = text; *c != '\0'; ++c) {
        if (*c < '0' || *c > '9' || id > 0xFFFFFFFFull) {
          return false;
        }
        id = (id * 10u) + static_cast<std::uint64_t>(*c - '0');
      }
      return id <= 0xFFFFFFFFull && IsLiveClientOnlyUnit(static_cast<std::uint32_t>(id));
    }
    if (value.IsTable() && depth < 4) {
      for (LuaPlus::LuaTableIterator it(value, 1); !it.m_isDone; it.Next()) {
        if (LuaArgsNameClientOnlyUnit(it.m_keyObj, depth + 1) || LuaArgsNameClientOnlyUnit(it.m_valueObj, depth + 1)) {
          return true;
        }
      }
    }
    return false;
  }
} // namespace

void CMarshaller::LuaSimCallback(
  const char* callbackName,
  const LuaPlus::LuaObject& args,
  const BVSet<EntId, EntIdUniverse>& entities
)
{
  // Added in our engine implementation (ClientOnlyIds.h): a callback about a client-only unit has nothing to
  // act on in any sim.
  if (LuaArgsNameClientOnlyUnit(args, 0)) {
    return;
  }
  BVSet<EntId, EntIdUniverse> filteredStorage{}; // Added in our engine implementation: see ClientOnlyIds.h
  const BVSet<EntId, EntIdUniverse>& sent = WithoutClientOnlyUnits(entities, filteredStorage);
  CMessage message{ECmdStreamOp::CMDST_LuaSimCallback};
  CMessageStream stream{message};
  stream.Write(callbackName);
  if (!const_cast<LuaPlus::LuaObject&>(args).ToByteStream(stream)) {
    scfa::Die("Unable to package lua function %s", callbackName);
  }
  WriteEntIdSet(stream, sent);
  mClientManager->ProcessClients(message);
}

void CMarshaller::AdvanceBeat(
  const int beatDelta
)
{
  CMessage message{ECmdStreamOp::CMDST_Advance};
  CMessageStream stream{message};
  stream.Write(beatDelta);
  mClientManager->ProcessClients(message);
  // Added in our engine implementation (net_FlushBeats): the beat is complete, so it leaves now rather than
  // net_SendDelay (25 ms) later. Only when it is sent changes; the bytes and their order are the same.
  if (net_FlushBeats != 0) {
    mClientManager->FlushConnections();
  }
}

void CClientManagerImpl::FlushConnections()
{
  std::scoped_lock lock(mLock);
  // Only the UDP connector: its Push flushes under its own lock and wakes its thread. A game on the TCP protocol
  // keeps the shipped timing; CNetTCPConnector::Push walks its connections without a lock and may delete one, and
  // nothing called it during a game before.
  if (auto* const udp = dynamic_cast<CNetUDPConnector*>(mConnector); udp != nullptr) {
    udp->Push();
  }
}

void CMarshaller::EndGame()
{
  CMessage message{ECmdStreamOp::CMDST_EndGame};
  mClientManager->ProcessClients(message);
}

void CMarshaller::WriteEntIdSet(
  CMessageStream& stream,
  const BVSet<EntId, EntIdUniverse>& entities
)
{
  const BVIntSet& bits = entities.Bits();

  const auto count = static_cast<std::int32_t>(bits.Count());
  stream.Write(count);

  entities.ForEachValue([&stream](const unsigned int value) {
    const auto entityId = static_cast<EntId>(value);
    stream.Write(entityId);
  });
}

void CMarshaller::WriteCommandData(
  CMessageStream& stream,
  const SSTICommandIssueData& commandData
)
{
  stream.Write(commandData.nextCommandId);
  stream.Write(commandData.unk04);

  const auto commandTypeByte = static_cast<std::uint8_t>(commandData.mCommandType);
  stream.Write(commandTypeByte);
  stream.Write(commandData.mIndex);

  WriteTarget(stream, commandData.mTarget);
  WriteTarget(stream, commandData.mTarget2);

  stream.Write(commandData.unk38);
  if (commandData.unk38 != -1) {
    WriteFloats(stream, commandData.mOri);
    WriteFloats(stream, commandData.unk4C);
  }

  if (commandData.mBlueprint != nullptr) {
    stream.Write(commandData.mBlueprint->mBlueprintId);
  } else {
    stream.Write("");
  }

  WriteCells(stream, commandData.mCells);
  stream.Write(commandData.unk70);
  stream.Write(commandData.unk74);
  (void)const_cast<LuaPlus::LuaObject&>(commandData.mObject).ToByteStream(stream);
}

void CMarshaller::WriteTarget(
  CMessageStream& stream,
  const SSTITarget& target
)
{
  const auto targetTypeWord = std::to_underlying(target.mType);
  const auto targetTypeByte = static_cast<std::uint8_t>(targetTypeWord);
  stream.Write(targetTypeByte);

  if (targetTypeWord == std::to_underlying(EAiTargetType::AITARGET_Entity)) {
    stream.Write(target.mEntityId);
  } else if (targetTypeWord == std::to_underlying(EAiTargetType::AITARGET_Ground)) {
    WriteFloats(stream, target.mPos);
  }
}

void CMarshaller::WriteCells(
  CMessageStream& stream,
  const scfa::core::FastVector<SOCellPos>& cells
)
{
  const auto count = static_cast<std::int32_t>(cells.Size());
  stream.Write(count);

  if (count > 0) {
    stream.Write(cells.start_, static_cast<std::size_t>(count) * sizeof(SOCellPos));
  }
}

/**
 * Destroys owned clients, tears down connector ownership, and leaves
 * remaining member/base teardown to C++ destruction order.
 */
CClientManagerImpl::~CClientManagerImpl()
{
  // It holds client pointers, and deleting a client can still route a message.
  mRejoinFeed.reset();
  // Added in our engine implementation (issue #275): rejoin candidates hold this manager, its seats and
  // links of its connector.
  // A save vote (issue #575) belongs to this game too. Issue #720: the manager of a window beside an embedded player
  // has no connector, and what both hold is the embedded player's.
  if (mConnector != nullptr || !SIM_EmbeddedRuns()) {
    REJOIN_ForgetManager(*this);
    SESSIONSAVE_Reset();
  }

  for (CClientBase*& client : mClients) {
    delete client;
    client = nullptr;
  }
  mLocalClient = nullptr;

  if (mConnector != nullptr) {
    mConnector->Destroy();
    mConnector = nullptr;
  }

  mClients.clear();
}

IClient* CClientManagerImpl::CreateLocalClient(
  const char* name,
  const int32_t index,
  const int32_t ownerId,
  const uint32_t sourceId
)
{
  BVIntSet commandSources{};
  commandSources.Add(sourceId);

  const auto client = new CLocalClient(index, this, name, ownerId, commandSources, sourceId);
  mLocalClient = client;
  mClients[index] = client;
  return client;
}

IClient* CClientManagerImpl::CreateNetClient(
  const char* name,
  const int32_t index,
  const int32_t ownerId,
  const uint32_t sourceId,
  INetConnection* connection
)
{
  BVIntSet commandSources{};
  commandSources.Add(sourceId);

  const auto client = new CNetClient(index, this, name, ownerId, commandSources, sourceId, connection);
  mClients[index] = client;
  return client;
}

IClient* CClientManagerImpl::CreateAbsentClient(
  const char* name,
  const int32_t index,
  const int32_t ownerId,
  const int32_t keptForSource
)
{
  mSeatSource[static_cast<std::size_t>(index)] = static_cast<std::int16_t>(keptForSource);
  BVIntSet commandSources{};
  const auto client = new CNetClient(index, this, name, ownerId, commandSources, 0xFFu, nullptr);
  client->mEjectPending = true;
  client->mEjected = true;
  client->mReady = true;
  mClients[index] = client;
  return client;
}

IClient* CClientManagerImpl::CreateNullClient(
  const char* name,
  const int32_t index,
  const int32_t ownerId,
  const uint32_t sourceId
)
{
  BVIntSet commandSources{};
  commandSources.Add(sourceId);

  const auto client = new CNullClient(index, this, name, ownerId, commandSources, sourceId);
  mClients[index] = client;
  return client;
}

IClient* CClientManagerImpl::CreateReplayClient(
  scfa::Stream** replayStreamStorage,
  BVIntSet* set
)
{
  const auto client = new CReplayClient(this, *set, *replayStreamStorage);
  if (mClients.empty()) {
    mClients.resize(1, nullptr);
  }
  mClients[0] = client;
  return client;
}

INetConnector* CClientManagerImpl::GetConnector()
{
  std::scoped_lock lock(mLock);
  return mConnector;
}

size_t CClientManagerImpl::NumberOfClients()
{
  std::scoped_lock lock(mLock);
  return mClients.size();
}

IClient* CClientManagerImpl::GetClient(
  const int idx
)
{
  std::scoped_lock lock(mLock);
  if (idx < 0 || static_cast<size_t>(idx) >= mClients.size()) {
    return nullptr;
  }
  return mClients[static_cast<size_t>(idx)];
}

IClient* CClientManagerImpl::GetClientWithData(
  const int32_t ownerId
)
{
  std::scoped_lock lock(mLock);
  for (CClientBase* const client : mClients) {
    if (client != nullptr && client->GetOwnerId() == ownerId) {
      return client;
    }
  }
  return nullptr;
}

IClient* CClientManagerImpl::GetLocalClient()
{
  std::scoped_lock lock(mLock);
  return mLocalClient;
}

void CClientManagerImpl::SetUIInterface(
  IClientMgrUIInterface* clientMgrInterface
)
{
  std::scoped_lock lock(mLock);
  mInterface = clientMgrInterface;
}

void CClientManagerImpl::Cleanup()
{
  {
    std::scoped_lock lock(mLock);
    mWeAreReady = true;
    mDispatchedTimer.Reset();
  }

  // Added in our engine implementation (issue #285): before this client's
  // ready, so a peer knows what it supports before the game runs.
  mPeerFeatures->Announce(*this);

  CMessage message{EClientMsg::CLIMSG_Ready};
  ProcessClients(message);
}

bool CClientManagerImpl::IsEveryoneReady()
{
  std::scoped_lock lock(mLock);
  return mEveryoneIsReady;
}

void CClientManagerImpl::SetSimRate(
  const int rate
)
{
  if (!mAdjustableGameSpeed) {
    return;
  }

  std::scoped_lock lock(mLock);
  CMessage message{EClientMsg::CLIMSG_AdjustSimSpeed};
  CMessageStream stream{message};
  const int nextClock = mGameSpeedClock + 1;
  stream.Write(nextClock);
  stream.Write(rate);
  ProcessClients(message);
}

int CClientManagerImpl::GetSimRate()
{
  std::scoped_lock lock(mLock);
  int simRate = mGameSpeed;
  for (CClientBase* const client : mClients) {
    if (client == nullptr || !client->NoEjectionPending()) {
      continue;
    }

    const int clientRate = client->GetSimRate();
    if (clientRate < simRate) {
      simRate = clientRate;
    }
  }

  // Added in our engine implementation: the result is kept to the range the
  // game-speed controls request (`WLD_DecreaseSimRate` stops at -10,
  // `WLD_IncreaseSimRate` at 50). Every input here comes off the wire as sent
  // (`CLIMSG_IntParam`, `CLIMSG_AdjustSimSpeed`), and the issue thread paces
  // with 10^(rate/10): one peer reporting -1000 made the beat period infinite
  // and the schedule an out-of-range float-to-integer conversion, so no client
  // issued another beat, with nobody shown as the bottleneck to eject. Only a
  // client measuring itself below 0.1x real time reports less than -10.
  constexpr int kMinSimRate = -10;
  constexpr int kMaxSimRate = 50;
  return std::clamp(simRate, kMinSimRate, kMaxSimRate);
}

int CClientManagerImpl::GetSimRateRequested()
{
  std::scoped_lock lock(mLock);
  return mGameSpeed;
}

/**
 * Broadcasts `CLIMSG_IntParam` with a 32-bit payload to all managed clients.
 */
void CClientManagerImpl::BroadcastIntParam(
  const int value
)
{
  std::scoped_lock lock(mLock);
  CMessage message{EClientMsg::CLIMSG_IntParam};
  CMessageStream stream{message};
  stream.Write(value);
  ProcessClients(message);
}

void CClientManagerImpl::ProcessClients(
  CMessage& msg
)
{
  std::scoped_lock lock(mLock);

  // Added in our engine implementation (issue #275): null outside a rejoin.
  if (mRejoinFeed != nullptr && mRejoinFeed->Route(msg)) {
    return;
  }

  for (CClientBase* const client : mClients) {
    if (client != nullptr) {
      client->Process(msg);
    }
  }
}

/**
 * Returns whether all non-ejected clients have queued data through `beat`. Clients in eject-pending state are probed
 * for oldest-eject bookkeeping but do not block advancement.
 */
bool CClientManagerImpl::ClientNeedsFullyQueuedBeatsUntil(
  const int beat
)
{
  const std::size_t count = mClients.size();
  if (count == 0u) {
    return true;
  }

  for (std::size_t index = 0; index < count; ++index) {
    CClientBase* const client = mClients[index];
    if (client->mEjected) {
      continue;
    }

    if (client->mEjectPending) {
      int ignoredMostExpiredBeat = beat;
      client->GetMostExpiredEjectRequest(ignoredMostExpiredBeat);
      continue;
    }

    if (beat > static_cast<int>(client->mQueuedBeat)) {
      return false;
    }
  }

  return true;
}

/**
 * Returns whether every managed client is responsive for the requested beat.
 */
bool CClientManagerImpl::EveryoneResponsiveSince(
  const int beat
)
{
  // Added in our engine implementation: with net_CheckOrderStreams 2, once a
  // stream reached players differently no further beat runs here
  // (CommandStreamCheck finds it before any affected beat).
  if (mStreamCheck != nullptr && mStreamCheck->StopsGame()) {
    return false;
  }

  const std::size_t count = mClients.size();
  if (count == 0u) {
    return true;
  }

  for (std::size_t index = 0; index < count; ++index) {
    if (!mClients[index]->IsReadyForBeat(beat)) {
      return false;
    }
  }

  return true;
}

namespace
{
  /**
   * Additions made in our engine implementation (issue #236), both off by
   * default; not members.
   */
  std::chrono::steady_clock::time_point sLastAvailableAt{};
  int sLastAvailableBeat = -1;
  bool sTestBurstSent = false;

  /**
   * A type no client registers a receiver for once the lobby is gone (the sim
   * takes 0-49, the clients 50-57, connection events 200-209): the peer's
   * connection drops it after logging the first few.
   */
  constexpr std::uint8_t kTestBurstMessageType = 90;

  /**
   * net_LogBeatWaitMs: a beat that became available long after the one before
   * it waited on some player's data.
   */
  void NoteAvailableBeat(
    const int before,
    const int now
  )
  {
    if (now == before) {
      return;
    }
    const auto at = std::chrono::steady_clock::now();
    if (now < sLastAvailableBeat) {
      sLastAvailableBeat = -1; // a new game in this process
      sTestBurstSent = false;
    }
    if (net_LogBeatWaitMs > 0 && sLastAvailableBeat >= 0 && sLastAvailableBeat == before) {
      const long long waited = std::chrono::duration_cast<std::chrono::milliseconds>(at - sLastAvailableAt).count();
      if (waited >= net_LogBeatWaitMs) {
        scfa::Logf("NET: beat %d available %lld ms after beat %d", now, waited, before);
      }
    }
    if (net_LogTraffic > 0 && now / net_LogTraffic != before / net_LogTraffic) {
      if (gNetLinkTrafficLog != nullptr) {
        gNetLinkTrafficLog(now);
      }
      const std::int64_t samples = gNetTraffic.pingSamples.load(std::memory_order_relaxed);
      const std::int64_t pingSum = gNetTraffic.pingMicrosSum.load(std::memory_order_relaxed);
      scfa::Logf(
        "NET: traffic at beat %d: %lld packets, %lld bytes, %lld resends, %lld copies, %lld acks, mean ping %.1f ms",
        now,
        static_cast<long long>(gNetTraffic.packets.load(std::memory_order_relaxed)),
        static_cast<long long>(gNetTraffic.bytes.load(std::memory_order_relaxed)),
        static_cast<long long>(gNetTraffic.resends.load(std::memory_order_relaxed)),
        static_cast<long long>(gNetTraffic.duplicates.load(std::memory_order_relaxed)),
        static_cast<long long>(gNetTraffic.acks.load(std::memory_order_relaxed)),
        samples > 0 ? static_cast<double>(pingSum) / static_cast<double>(samples) / 1000.0 : 0.0
      );
    }
    sLastAvailableAt = at;
    sLastAvailableBeat = now;
  }

  /**
   * net_TestBurstBeat / net_TestBurstBytes: filler on the ordered stream to every
   * peer, incompressible so the deflated size on the wire is the given size.
   */
  void MaybeSendTestBurst(
    const fa::vector<CClientBase*>& clients,
    const int availableBeat
  )
  {
    if (sTestBurstSent || net_TestBurstBeat < 0 || net_TestBurstBytes <= 0 || availableBeat < net_TestBurstBeat) {
      return;
    }
    sTestBurstSent = true;
    std::minstd_rand random(static_cast<std::uint32_t>(net_TestBurstBytes));
    int left = net_TestBurstBytes;
    int messages = 0;
    while (left > 0) {
      const int size = left < 60000 ? left : 60000;
      CMessage message{MessageType(kTestBurstMessageType), static_cast<std::size_t>(size)};
      for (int i = 0; i < size; ++i) {
        message.mBuff[3 + i] = static_cast<char>(random() >> 7);
      }
      for (CClientBase* const client : clients) {
        if (auto* const net = dynamic_cast<CNetClient*>(client)) {
          net->Process(message);
        }
      }
      left -= size;
      ++messages;
    }
    scfa::Logf(
      "NET: test burst of %d bytes in %d messages sent to every peer at beat %d",
      net_TestBurstBytes,
      messages,
      availableBeat
    );
  }
} // namespace

void CClientManagerImpl::DoBeat()
{
  std::scoped_lock lock(mLock);

  mInDoBeat = true;

  if (mConnector != nullptr) {
    mConnector->Pull();
  }

  // Added in our engine implementation (issue #275): null outside a rejoin.
  if (mRejoinFeed != nullptr) {
    mRejoinFeed->Pump();
  }
  if (
    mConnector != nullptr && (mRejoinFeed == nullptr || !mRejoinFeed->CatchingUp()) &&
    mPeerFeatures->EveryoneSupports(*this, EPeerFeature::Rejoin)
  ) {
    REJOIN_ServeRestartedPeers(*this);
  }
  mPeerFeatures->NotePlayersLeft(*this);

  if (mWeAreReady && !mEveryoneIsReady) {
    bool everyoneReady = true;
    for (const CClientBase* const client : mClients) {
      if (client != nullptr && !client->mReady) {
        everyoneReady = false;
        break;
      }
    }
    if (everyoneReady) {
      mEveryoneIsReady = true;
    }
  }

  if (ClientNeedsPartiallyQueuedBeatsUntil(*this, mPartiallyQueuedBeat + 1)) {
    if (mPartiallyQueuedBeat == mDispatchedBeat) {
      mDispatchedTimer.Reset();
    }
    mPartiallyQueuedBeat = FurthestPartiallyQueuedBeat(*this, mPartiallyQueuedBeat);
  }

  if (ClientNeedsFullyQueuedBeatsUntil(mFullyQueuedBeat + 1)) {
    if (mFullyQueuedBeat == mDispatchedBeat) {
      mDispatchedTimer.Reset();
    }
    do {
      ++mFullyQueuedBeat;
    } while (ClientNeedsFullyQueuedBeatsUntil(mFullyQueuedBeat + 1));
  }

  const int availableBefore = mAvailableBeat;
  if (EveryoneResponsiveSince(mAvailableBeat + 1)) {
    do {
      ++mAvailableBeat;
    } while (EveryoneResponsiveSince(mAvailableBeat + 1));

    CMessage message{EClientMsg::CLIMSG_Available};
    CMessageStream stream{message};
    stream.Write(mAvailableBeat);
    ProcessClients(message);
  }
  // Added in our engine implementation (net_LagAuto): the slowest round trip to a peer, once per new beat,
  // for the order delay (LagControl.h).
  if (mAvailableBeat > availableBefore) {
    float maxPingMs = 0.0f;
    for (CClientBase* const client : mClients) {
      if (auto* const net = dynamic_cast<CNetClient*>(client); net != nullptr && net->mConnection != nullptr) {
        maxPingMs = std::max(maxPingMs, net->mConnection->GetPing());
      }
    }
    NET_LagNotePing(maxPingMs);
  }
  // Additions made in our engine implementation (issue #236), off by default.
  NoteAvailableBeat(availableBefore, mAvailableBeat);
  MaybeSendTestBurst(mClients, mAvailableBeat);

  const SClientBottleneckInfo bottleneckInfo = GetBottleneckInfo();
  const float currentUiBottleneckTimeMs = GetBottleneckUiTimestampMs(*this);
  if (
    ((bottleneckInfo.mType == SClientBottleneckInfo::Nothing) || (currentUiBottleneckTimeMs > bottleneckInfo.mFloat)) &&
    currentUiBottleneckTimeMs != 0.0f
  ) {
    if (mInterface != nullptr) {
      mInterface->ReportBottleneckCleared();
    }
    SetBottleneckUiTimestampMs(*this, 0.0f);
  }

  const float uiBottleneckTimeMs = GetBottleneckUiTimestampMs(*this);
  if (
    (bottleneckInfo.mType != SClientBottleneckInfo::Nothing) && (bottleneckInfo.mFloat >= uiBottleneckTimeMs + 5000.0f)
  ) {
    SetBottleneckUiTimestampMs(*this, bottleneckInfo.mFloat);
    if (mInterface != nullptr) {
      mInterface->ReportBottleneck(bottleneckInfo);
    }
  }

  if (!mClients.empty()) {
    auto* const replayClient = dynamic_cast<CReplayClient*>(mClients[0]);
    if (replayClient != nullptr) {
      replayClient->Start();
    }
  }

  mInDoBeat = false;
}

/**
 * Added in our engine implementation: see the declaration.
 */
void CClientManagerImpl::RequestBeat()
{
  mBeatRequested.store(true);
  std::scoped_lock lock(mLock);
  if (mCurrentEvent != nullptr) {
    SetEvent(mCurrentEvent);
  }
}

/**
 * Added in our engine implementation: see the declaration.
 */
void CClientManagerImpl::EjectWithBeat(
  IClient& client
)
{
  client.Eject();
  RequestBeat();
}

/**
 * Added in our engine implementation: see the declaration.
 */
bool CClientManagerImpl::RejoinHoldsIssue(
  int& nextIssueBeat
)
{
  if (mRejoinFeed == nullptr) {
    return false;
  }
  std::scoped_lock lock(mLock);
  return mRejoinFeed->HoldIssue(nextIssueBeat);
}

/**
 * Added in our engine implementation: see the declaration.
 */
bool CClientManagerImpl::RejoinCatchingUp()
{
  if (mRejoinFeed == nullptr) {
    return false;
  }
  std::scoped_lock lock(mLock);
  return mRejoinFeed->CatchingUp();
}

/**
 * Added in our engine implementation: see the declaration.
 */
int CClientManagerImpl::RejoinSkippedBeats()
{
  if (mRejoinFeed == nullptr) {
    return 0;
  }
  std::scoped_lock lock(mLock);
  return mRejoinFeed->SkippedBeats();
}

void CClientManagerImpl::SelectEvent(
  HANDLE ev
)
{
  std::scoped_lock lock(mLock);
  if (mConnector != nullptr) {
    mConnector->SelectEvent(ev);
  }
  mCurrentEvent = ev;
}

void CClientManagerImpl::GetPartiallyQueuedBeat(
  int& out
)
{
  std::scoped_lock lock(mLock);
  out = mPartiallyQueuedBeat;
}

void CClientManagerImpl::GetAvailableBeat(
  int& out
)
{
  std::scoped_lock lock(mLock);
  out = mAvailableBeat;
}

void CClientManagerImpl::UpdateStates(
  const int beat
)
{
  {
    std::scoped_lock lock(mLock);
    // Added in our engine implementation (issue #725): the admitted seat's own stream starts with this beat. A seat
    // that ends before it plays that beat stays empty, and its player stays carried. Whether it plays the beat is
    // what `CClientBase::UpdateState` goes by for a player that is leaving, so every simulating player decides alike.
    if (mAdmission.seat >= 0 && beat >= mAdmission.beat) {
      const SSeatAdmission admission = mAdmission;
      mAdmission = SSeatAdmission{};
      const CClientBase* const seat = mClients[static_cast<std::size_t>(admission.seat)];
      std::int32_t lastBeat = static_cast<std::int32_t>(seat->mQueuedBeat);
      for (const SEjectRequest& request : seat->mEjectRequests) {
        lastBeat = std::min(lastBeat, static_cast<std::int32_t>(request.mAfterBeat));
      }
      if (seat->mEjected || (seat->mEjectPending && lastBeat < admission.beat)) {
        scfa::Logf("TAKEOVER: client %d left before beat %d: its player stays carried", admission.seat, beat);
      } else {
        GiveSeatItsSource(admission.seat, admission.source, admission.beat);
      }
    }
    for (CClientBase* const client : mClients) {
      if (client != nullptr) {
        client->UpdateState(beat, &mLastEmittedCommandSource, &mStream);
      }
    }

    CMessage dispatchedMessage{EClientMsg::CLIMSG_Dispatched};
    CMessageStream dispatchedStream{dispatchedMessage};
    dispatchedStream.Write(beat);
    ProcessClients(dispatchedMessage);
    ++mDispatchedBeat;

    if (mDispatchedBeat == mAvailableBeat) {
      mDispatchedTimer.Reset();
    }
  }

  mStream.VirtFlush();

  while (mStream.GetLength() != 0u) {
    CMessage nextMessage{};
    if (!nextMessage.ReadMessage(&mStream)) {
      break;
    }
    Dispatch(&nextMessage);
  }

  CMessage beatMessage{ECmdStreamOp::CMDST_Advance};
  CMessageStream beatStream{beatMessage};
  const int beatDelta = 1;
  beatStream.Write(beatDelta);
  Dispatch(&beatMessage);
}

SSendStampWindow CClientManagerImpl::GetBetween(
  const int since
)
{
  std::scoped_lock lock(mLock);
  const auto nowUs = static_cast<uint64_t>(mTimer3.ElapsedMicroseconds());
  const auto sinceUs = since > 0 ? static_cast<uint64_t>(since) * 1000ULL : 0ULL;
  return mStampBuffer.GetBetween(nowUs, sinceUs);
}

SClientBottleneckInfo CClientManagerImpl::GetBottleneckInfo()
{
  std::scoped_lock lock(mLock);

  SClientBottleneckInfo out{};
  if (!mWeAreReady) {
    out.mType = SClientBottleneckInfo::Nothing;
    return out;
  }

  if (!mEveryoneIsReady) {
    out.mType = SClientBottleneckInfo::Readiness;
    for (size_t index = 0; index < mClients.size(); ++index) {
      const CClientBase* const client = mClients[index];
      if (client != nullptr && !client->mReady) {
        out.mSubobj.Add(static_cast<unsigned int>(index));
      }
    }
  } else if (mAvailableBeat > mDispatchedBeat || mPartiallyQueuedBeat == mDispatchedBeat) {
    out.mType = SClientBottleneckInfo::Nothing;
    return out;
  } else if (mFullyQueuedBeat <= mAvailableBeat) {
    out.mType = SClientBottleneckInfo::Data;
    const int targetBeat = mAvailableBeat + 1;
    for (size_t index = 0; index < mClients.size(); ++index) {
      const CClientBase* const client = mClients[index];
      if (client == nullptr || client->mEjected) {
        continue;
      }

      if (client->mEjectPending) {
        int expiredEjectBeat = 0;
        client->GetMostExpiredEjectRequest(expiredEjectBeat);
        if (targetBeat > expiredEjectBeat) {
          out.mSubobj.Add(static_cast<unsigned int>(index));
        }
        continue;
      }

      if (targetBeat > static_cast<int>(client->mQueuedBeat)) {
        out.mSubobj.Add(static_cast<unsigned int>(index));
      }
    }
  } else {
    out.mType = SClientBottleneckInfo::Ack;
    const int targetBeat = mAvailableBeat + 1;
    for (size_t index = 0; index < mClients.size(); ++index) {
      const CClientBase* const client = mClients[index];
      if (client != nullptr && !client->IsReadyForBeat(targetBeat)) {
        out.mSubobj.Add(static_cast<unsigned int>(index));
      }
    }
  }

  out.mVal = mAvailableBeat + 1;
  out.mFloat = static_cast<float>(mDispatchedTimer.ElapsedMilliseconds());
  return out;
}

void CClientManagerImpl::Debug()
{
  std::scoped_lock lock(mLock);

  scfa::Logf("CClientManagerImpl %p:", static_cast<const void*>(this));
  scfa::Logf("  mWeAreReady=%s", mWeAreReady ? "true" : "false");
  scfa::Logf("  mEveryoneIsReady=%s", mEveryoneIsReady ? "true" : "false");
  scfa::Logf("  mDispatchedBeat=%d", mDispatchedBeat);
  scfa::Logf("  mAvailableBeat=%d", mAvailableBeat);
  scfa::Logf("  mFullyQueuedBeat=%d", mFullyQueuedBeat);
  scfa::Logf("  mPartiallyQueuedBeat=%d", mPartiallyQueuedBeat);
  scfa::Logf("  mGameSpeedClock=%d", mGameSpeedClock);
  scfa::Logf("  mGameSpeedRequester=%d", mGameSpeedRequester);
  scfa::Logf("  mGameSpeed=%d", mGameSpeed);
  scfa::Logf("  mAdjustableGameSpeed=%s", mAdjustableGameSpeed ? "true" : "false");
  scfa::Logf("  mClients.size()=%d", static_cast<int>(mClients.size()));

  for (size_t index = 0; index < mClients.size(); ++index) {
    CClientBase* const client = mClients[index];
    if (client != nullptr) {
      scfa::Logf("  mClients[%d]=%p", static_cast<int>(index), static_cast<const void*>(client));
      client->Debug();
    }
  }

  if (mConnector != nullptr) {
    mConnector->Debug();
  }
}

void CClientManagerImpl::Disconnect()
{
  std::scoped_lock lock(mLock);
  for (CClientBase* const client : mClients) {
    if (client != nullptr && client != mLocalClient) {
      client->Open(); // closes its link
    }
  }
  // The players whose links are gone count as left, or our sim waits for their next beat and never reaches the end of
  // the game below. After the links, so none of them hears of an eject.
  for (CClientBase* const client : mClients) {
    if (client != mLocalClient && dynamic_cast<CNetClient*>(client) != nullptr) {
      client->Eject();
    }
  }

  // Added in our engine implementation: a paused sim runs no tick, so it would not send the score at the end either.
  CMessage resume{ECmdStreamOp::CMDST_Resume};
  ProcessClients(resume);

  CMessage message{ECmdStreamOp::CMDST_EndGame};
  ProcessClients(message);
}
