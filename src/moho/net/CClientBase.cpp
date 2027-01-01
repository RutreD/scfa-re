// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CClientBase.h"

#include <utility>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>

#include "CClientManagerImpl.h"
#include "CMessage.h"
#include "EClientMsg.h"
#include "ECmdStreamOp.h"
#include "MatchLobbyMsg.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Logging.h"
#include "IClientMgrUIInterface.h"
#include "moho/misc/DiagnosticBudget.h"
#include "moho/net/NetConVars.h"
#include "moho/net/PeerFeatures.h"
using namespace moho;

namespace
{
  constexpr std::size_t kMessageHeaderSize = 3;

  /**
   * Writes one `CMDST_SetCommandSource` into the merged stream unless `sourceId` is already the last one announced
   * there. The comparison and the store are full dwords; the slot is the manager's `mLastEmittedCommandSource`.
   */
  void WriteSetCommandSourceMessage(
    const CommandSourceId sourceId,
    scfa::PipeStream* const outPipe,
    CommandSourceId* const lastEmittedSource
  )
  {
    if (sourceId == *lastEmittedSource) {
      return;
    }

    CMessage message{ECmdStreamOp::CMDST_SetCommandSource};
    CMessageStream stream(message);
    stream.Write(static_cast<std::uint8_t>(sourceId)); // one byte on the wire
    outPipe->Write(message.mBuff.start_, message.mBuff.Size());
    *lastEmittedSource = sourceId;
  }

  /**
   * Added in our engine implementation: the fewest payload bytes each message `Process` (and `UpdateState`, for the two
   * command-stream ops it reads) parses with `ReadExact` needs. Every message the engine writes is at least this long.
   */
  [[nodiscard]] std::size_t MinimumPayloadBytes(
    const uint8_t msgType
  ) noexcept
  {
    switch (msgType) {
    case std::to_underlying(ECmdStreamOp::CMDST_Advance):
      return sizeof(int32_t);
    case std::to_underlying(ECmdStreamOp::CMDST_SetCommandSource):
      return sizeof(uint8_t);
    case std::to_underlying(EClientMsg::CLIMSG_Ack):
    case std::to_underlying(EClientMsg::CLIMSG_Eject):
      return sizeof(uint8_t) + sizeof(int32_t);
    case std::to_underlying(EClientMsg::CLIMSG_Dispatched):
    case std::to_underlying(EClientMsg::CLIMSG_Available):
    case std::to_underlying(EClientMsg::CLIMSG_IntParam):
      return sizeof(int32_t);
    case std::to_underlying(EClientMsg::CLIMSG_AdjustSimSpeed):
      return 2 * sizeof(int32_t);
    case std::to_underlying(EClientMsg::CLIMSG_ReceiveChat):
      // An empty chat payload reached the UI's Lua decode and threw there.
      return 1;
    default:
      return 0;
    }
  }

  moho::DiagnosticBudget sDroppedMessageWarnings;
  constexpr int kMaxDroppedMessageWarnings = 100;
} // namespace

/**
 * Initializes one eject-request record from requester and beat fields.
 */
SEjectRequest::SEjectRequest(
  const CClientBase* const requester,
  const int afterBeat
)
  : mRequester(requester)
  , mAfterBeat(afterBeat)
{}

BVIntSet* CClientBase::GetValidCommandSources()
{
  return &mValidCommandSources;
}

/**
 * Returns the owning client-manager pointer lane.
 */
CClientManagerImpl* CClientBase::GetManager() const
{
  return mManager;
}

/**
 * Returns the readiness bit lane for this client.
 */
bool CClientBase::IsReady() const
{
  return mReady;
}

/**
 * Defaulted source owner for base-client teardown.
 */
CClientBase::~CClientBase() = default;

void CClientBase::Open() {}

void CClientBase::Debug()
{
  scfa::Logf("      mNickname=\"%s\"", mNickname.c_str());
  scfa::Logf("      mIndex=%d", mIndex);

  fa::string validSources;
  for (auto value = mValidCommandSources.GetNext(std::numeric_limits<unsigned>::max());
       value < mValidCommandSources.Max();
       value = mValidCommandSources.GetNext(value)) {
    if (!validSources.empty()) {
      validSources = validSources + ",";
    }
    validSources += scfa::STR_Printf("%d", value);
  }
  scfa::Logf("      mValidCommandSources={%s}", validSources.c_str());

  scfa::Logf("      mCommandSource=%d", mCommandSourceId);
  scfa::Logf("      mReady=%s", mReady ? "true" : "false");
  scfa::Logf("      mPipe.GetLength()=%d", static_cast<int>(mPipe.GetLength()));
  scfa::Logf("      mQueuedBeat=%d", mQueuedBeat);
  scfa::Logf("      mDispatchedBeat=%d", mDispatchedBeat);
  scfa::Logf("      mAvailableBeatRemote=%d", mAvailableBeatRemote);

  fa::string ackList;
  for (size_t i = 0; i < mLatestAckReceived.size(); ++i) {
    if (!ackList.empty()) {
      ackList = ackList + ",";
    }
    ackList += scfa::STR_Printf("%d", mLatestAckReceived[i]);
  }
  scfa::Logf("      mLatestAckReceived=[%s]", ackList.c_str());
  scfa::Logf("      mLatestBeatDispatchedRemote=%d", mLatestBeatDispatchedRemote);
  scfa::Logf("      mEjectPending=%s", mEjectPending ? "true" : "false");
  scfa::Logf("      mEjected=%s", mEjected ? "true" : "false");
  scfa::Logf("      mEjectRequests.size()=%d", static_cast<int>(mEjectRequests.size()));

  for (size_t i = 0; i < mEjectRequests.size(); ++i) {
    const auto& req = mEjectRequests[i];
    const int requesterIdx = req.mRequester ? req.mRequester->mIndex : -1;
    const char* requesterName = req.mRequester ? req.mRequester->mNickname.c_str() : "<null>";

    scfa::Logf("      mEjectRequests[%d]:", static_cast<int>(i));
    scfa::Logf("        mRequester=%d [\"%s\"]", requesterIdx, requesterName);
    scfa::Logf("        mAfterBeat=%d", req.mAfterBeat);
  }
}

/**
 * Formats one bottleneck record into `out`: "<type> <mVal>[ (<members>)][ <mFloat>ms]". The type token is selected by
 * `mType`; the member set (when non-empty) is comma-joined from `mSubobj`.
 */
fa::string& moho::FormatBottleneckLabel(
  const SClientBottleneckInfo& info,
  fa::string& out
)
{
  // Type token (switch on mType, 0..3) -> assignment.
  switch (info.mType) {
  case SClientBottleneckInfo::Nothing:
    out = "nothing";
    break;
  case SClientBottleneckInfo::Readiness:
    out = "readiness";
    break;
  case SClientBottleneckInfo::Data:
    out = "data";
    break;
  case SClientBottleneckInfo::Ack:
    out = "ack";
    break;
  }

  // " %u" of mVal. Binary passes the raw dword as unsigned; reproduce that
  // exactly.
  out += scfa::STR_Printf(" %u", static_cast<unsigned int>(info.mVal));

  // Member set, comma-joined inside "( ... )", only when non-empty.
  if (info.mSubobj.Count() != 0) {
    out += " (";
    // GetNext walks values strictly greater than the argument; start at
    // 0xFFFFFFFF so the first present value is returned, and stop at Max() (==
    // 32 * (mFirstWordIndex + wordCount)).
    const unsigned int end = info.mSubobj.Max();
    unsigned int value = info.mSubobj.GetNext(std::numeric_limits<unsigned int>::max());
    if (value != end) {
      // First member: "%d".
      out += scfa::STR_Printf("%d", value);
      value = info.mSubobj.GetNext(value);
      // Subsequent members: ",%d".
      while (value != end) {
        out += scfa::STR_Printf(",%d", value);
        value = info.mSubobj.GetNext(value);
      }
    }
    out += ")";
  }

  // " %.1fms" of mFloat, only when mType != Nothing.
  if (info.mType != SClientBottleneckInfo::Nothing) {
    out += scfa::STR_Printf(" %.1fms", info.mFloat);
  }

  return out;
}

/**
 * Out-of-line body for pure-virtual slot 7 (`Process`) in `CClientBase`; Handles client-control/lifecycle message ids
 * (`50..57`, `202`, `203`), updates ACK/beat/eject state, and appends non-client traffic into `mPipe`.
 */
void CClientBase::Process(
  CMessage& msg
)
{
  CMessageStream stream(msg, CMessageStream::Access::kReadOnly);
  scfa::BinaryReader reader(&stream);

  const uint8_t msgType = msg.GetType().raw();

  // Added in our engine implementation: a message too short for its fixed
  // fields is dropped. The decision is made from the bytes alone, so every
  // receiver drops it alike.
  if (static_cast<std::size_t>(msg.GetMessageSize()) < MinimumPayloadBytes(msgType)) {
    if (sDroppedMessageWarnings.Take(kMaxDroppedMessageWarnings)) {
      scfa::Warnf(
        "CClientBase::Process(): dropping truncated message type %d (%d bytes) from client %d:%s",
        static_cast<int>(msgType),
        msg.GetMessageSize(),
        mIndex,
        mNickname.c_str()
      );
    }
    return;
  }

  if (msgType < std::to_underlying(EClientMsg::CLIMSG_Ack)) {
    // Added in our engine implementation: this client's stream as received
    // here, for the cross-check (CommandStreamCheck.h).
    CommandStreamCheck* const streamCheck = mManager->mStreamCheck.get();
    if (streamCheck != nullptr) {
      streamCheck->Append(mIndex, msg);
    }

    if (msgType == std::to_underlying(ECmdStreamOp::CMDST_Advance)) {
      int32_t beatDelta = 0;
      reader.ReadExact(beatDelta);
      mQueuedBeat += static_cast<uint32_t>(beatDelta);
      if (net_DebugLevel >= 2) {
        // Added in our engine implementation (issue #529): when each peer's beat came in, on the wall clock every
        // process on the machine shares, to set against the sender's "beat issued" line (SimDriver) and find the late
        // one behind a stall.
        const double wallMs =
          std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
        scfa::Debugf("BEATIN client %d beat %u at %.3f", mIndex, mQueuedBeat, wallMs);
      }

      CMessage ackMessage(EClientMsg::CLIMSG_Ack);
      CMessageStream ackStream(ackMessage, CMessageStream::Access::kReadWrite);
      const auto senderIndex = static_cast<uint8_t>(mIndex);
      ackStream.Write(senderIndex);
      ackStream.Write(mQueuedBeat);
      if (streamCheck != nullptr) {
        // Added in our engine implementation: the stream's hash at this
        // boundary.
        const CommandStreamCheck::AckDigest digest = streamCheck->NoteBoundary(mIndex, mQueuedBeat);
        ackStream.Write(digest.data(), digest.size());
        if (streamCheck->HasFindings()) {
          mManager->NoteDivergentOrders();
        }
      }
      mManager->ProcessClients(ackMessage);
    }

    // It uses the inlined `Stream::Write` fast path: raw loads of `mWriteHead`
    // and `mWriteEnd`, a `memcpy`, and a non-atomic `mWriteHead += n`, falling
    // back to the locking virtual only when the message does not
    // fit the chunk.
    //
    // An earlier note here claimed that shortcut races the dispatch thread and
    // can walk off a retired 4KB chunk. That race cannot occur: every path into
    // this function already holds `mManager->mLock`, which is also held across
    // the `UpdateState` drain loop in `CClientManagerImpl::UpdateStates`. The
    // mutex is recursive, so the marshaller's re-entrant `ProcessClients`
    // during `Dispatch` is covered too.
    //
    // `VirtWrite` is kept because, under that lock, it is behaviourally
    // identical to the inlined form and the lock makes the difference
    // unobservable. Do not cite the stale race note as evidence of a
    // sim-dispatch/issue-thread data race -- it was not one.
    mPipe.VirtWrite(msg.mBuff.start_, msg.mBuff.Size());
    return;
  }

  switch (msgType) {
  case std::to_underlying(EClientMsg::CLIMSG_Ack): {
    const auto ackClientIndex = reader.ReadExact<uint8_t>();
    int32_t ackBeat = 0;
    reader.ReadExact(ackBeat);

    if (ackClientIndex < mLatestAckReceived.size()) {
      const int32_t previousAck = mLatestAckReceived[ackClientIndex];
      if (ackBeat > previousAck) {
        mLatestAckReceived[ackClientIndex] = ackBeat;
        if (net_DebugLevel >= 2) {
          // Added in our engine implementation (issue #529 follow-up): client mIndex has client ackClientIndex's
          // beats up to ackBeat, on the shared wall clock (BEATIN above): a beat waits for these too
          // (IsReadyForBeat).
          const double wallMs =
            std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
          scfa::Debugf(
            "ACKIN client %d acks client %d beat %d at %.3f", mIndex, static_cast<int>(ackClientIndex), ackBeat, wallMs
          );
        }
      } else {
        scfa::Logf(
          "CClientBase::Process(): dropping out of sequence ACK from client %d for %d (beat=%d, prevack=%d)",
          mIndex,
          static_cast<int>(ackClientIndex),
          ackBeat,
          previousAck
        );
      }
    } else {
      scfa::Logf(
        "CClientBase::Process(): dropping ACK from client %d for invalid client %d.",
        mIndex,
        static_cast<int>(ackClientIndex)
      );
    }

    // Added in our engine implementation: the hash this client reports for that stream,
    // when it sent one. Our own acks describe our own copy, so there is nothing to
    // compare. Issue #285: a peer that announced what it supports (net_PeerFeatures) counts
    // only with OrderStreamCheck in it. From one that announced nothing, an older build or one
    // with announcements off, the message's size says it. The bytes sent don't change either way.
    CommandStreamCheck* const streamCheck = mManager->mStreamCheck.get();
    const CPeerFeatures* const features = net_PeerFeatures != 0 ? mManager->mPeerFeatures.get() : nullptr;
    const bool reportCounts = features == nullptr || !features->PeerAnnounced(mIndex) ||
      features->PeerSupports(mIndex, EPeerFeature::OrderStreamCheck);
    if (
      streamCheck != nullptr && this != mManager->mLocalClient && reportCounts &&
      static_cast<std::size_t>(msg.GetMessageSize()) >=
        sizeof(uint8_t) + sizeof(int32_t) + CommandStreamCheck::kAckDigestBytes
    ) {
      CommandStreamCheck::AckDigest digest{};
      reader.Read(digest.data(), digest.size());
      streamCheck->NoteReport(mIndex, ackClientIndex, static_cast<uint32_t>(ackBeat), digest);
      if (streamCheck->HasFindings()) {
        mManager->NoteDivergentOrders();
      }
    }
    return;
  }

  case std::to_underlying(EClientMsg::CLIMSG_Dispatched): {
    int32_t remoteDispatchedBeat = 0;
    reader.ReadExact(remoteDispatchedBeat);

    const int32_t previousBeat = mLatestBeatDispatchedRemote;
    if (remoteDispatchedBeat >= previousBeat) {
      mLatestBeatDispatchedRemote = remoteDispatchedBeat;
    } else {
      scfa::Logf(
        "CClientBase::Process(): dropping out of sequence DISPATCHED message from client %d (beat=%d, prev=%d)",
        mIndex,
        remoteDispatchedBeat,
        previousBeat
      );
    }
    return;
  }

  case std::to_underlying(EClientMsg::CLIMSG_Available): {
    int32_t remoteAvailableBeat = 0;
    reader.ReadExact(remoteAvailableBeat);

    const int32_t previousBeat = static_cast<int32_t>(mAvailableBeatRemote);
    if (remoteAvailableBeat >= previousBeat) {
      mAvailableBeatRemote = static_cast<uint32_t>(remoteAvailableBeat);
    } else {
      scfa::Logf(
        "CClientBase::Process(): dropping out of sequence AVAILABLE message from client %d (beat=%d, prev=%d)",
        mIndex,
        remoteAvailableBeat,
        previousBeat
      );
    }
    return;
  }

  case std::to_underlying(EClientMsg::CLIMSG_Ready):
    mReady = true;
    // Added in our engine implementation (wld_PreciseSharedStart): note when this ready was handled,
    // for the shared start.
    mManager->NoteClientReady(mIndex);
    return;

  case std::to_underlying(EClientMsg::CLIMSG_Eject): {
    const auto targetClientIndex = reader.ReadExact<uint8_t>();
    int32_t afterBeat = 0;
    reader.ReadExact(afterBeat);
    HandleIncomingEjectRequest(targetClientIndex, afterBeat);
    return;
  }

  case std::to_underlying(EClientMsg::CLIMSG_ReceiveChat): {
    const auto payloadBytes = static_cast<size_t>(msg.GetMessageSize());
    const auto payload = scfa::CopyMemBuffer(msg.mBuff.start_ + kMessageHeaderSize, payloadBytes);
    mManager->mInterface->ReceiveChat(this, payload);
    return;
  }

  case std::to_underlying(EClientMsg::CLIMSG_AdjustSimSpeed): {
    int32_t gameSpeedClock = 0;
    int32_t requestedSimRate = 0;
    reader.ReadExact(gameSpeedClock);
    reader.ReadExact(requestedSimRate);

    if (mManager->mAdjustableGameSpeed) {
      ApplyIncomingGameSpeedRequest(gameSpeedClock, requestedSimRate);
    }
    return;
  }

  case std::to_underlying(EClientMsg::CLIMSG_IntParam):
    reader.ReadExact(mSimRate);
    return;

  case std::to_underlying(EMatchLobbyMsg::LOBMSG_ConnLostErrored):
  case std::to_underlying(EMatchLobbyMsg::LOBMSG_ConnLostEof):
    Eject();
    mManager->mInterface->NoteDisconnect(this);
    return;

  default:
    // Added in our engine implementation: throttled. A peer can send these
    // types at will (58, 59 and the 200..209 connection-event range are routed
    // here from the wire).
    if (sDroppedMessageWarnings.Take(kMaxDroppedMessageWarnings)) {
      scfa::Logf("CClientBase::Queue(): Dropping message type %d", static_cast<int>(msgType));
    }
    return;
  }
}

/**
 * `this` sent the request; the payload index names the client it wants ejected. The request is filed on that target
 * with `this` as requester, so the target's `mEjectRequests` holds one "last beat I have from you" report per survivor.
 */
void CClientBase::HandleIncomingEjectRequest(
  const uint8_t targetClientIndex,
  const int32_t afterBeat
)
{
  if (targetClientIndex < mManager->mClients.size()) {
    CClientBase* const target = mManager->mClients[targetClientIndex];
    target->AddOrUpdateEjectRequest(this, afterBeat);

    if (this != mManager->mLocalClient) {
      mManager->mInterface->NoteEjectRequest(target, this);
    }
    return;
  }

  scfa::Logf(
    "Dropping eject request from %s for invalid client index %u",
    mNickname.c_str(),
    static_cast<unsigned int>(targetClientIndex)
  );
}

/**
 * Applies inbound adjustable-speed arbitration. Newer clocks win; ties are
 * broken by lower requester index.
 */
void CClientBase::ApplyIncomingGameSpeedRequest(
  const int32_t speedClock,
  int32_t requestedSimRate
)
{
  // Added in our engine implementation: the request is held to the range the
  // speed controls can produce (`WLD_DecreaseSimRate` stops at -10,
  // `WLD_IncreaseSimRate` at 50). A peer's -1000 otherwise reached
  // `GetSimRateRequested`, whose 10^(rate/10) froze the display clock.
  requestedSimRate = std::clamp(requestedSimRate, -10, 50);

  if (
    (mManager->mGameSpeedClock < speedClock) ||
    ((mManager->mGameSpeedClock == speedClock) &&
     (static_cast<uint32_t>(mIndex) < static_cast<uint32_t>(mManager->mGameSpeedRequester)))
  ) {
    mManager->mGameSpeedClock = speedClock;
    mManager->mGameSpeedRequester = mIndex;
    mManager->mGameSpeed = requestedSimRate;
    mManager->mInterface->NoteGameSpeedChanged(this, requestedSimRate);
  }
}

/**
 * The third parameter goes straight to `WriteSetCommandSourceMessage`, which reads and writes it as a dword.
 */
void CClientBase::UpdateState(
  const int beat,
  CommandSourceId* const lastEmittedSource,
  scfa::PipeStream* const outPipe
)
{
  static constexpr uint32_t kInvalidCommandSource = 0xFFu;

  if (mEjected) {
    return;
  }

  // Set here and nowhere else -- see the authorized branch below.
  bool hasCommandSource = mCommandSourceId != kInvalidCommandSource;
  const bool startedWithoutSource = !hasCommandSource;
  if (hasCommandSource) {
    WriteSetCommandSourceMessage(mCommandSourceId, outPipe, lastEmittedSource);
  }

  CMessage message{};
  mPipe.VirtFlush();

  // Added in our engine implementation (issue #721): the turn a client speaks for a carried player in, from the message
  // that names its source to the one that names the client's own again.
  int carriedTurn = -1;
  bool carriedTurnEmpty = false;

  while (static_cast<int32_t>(mDispatchedBeat - static_cast<uint32_t>(beat)) < 0) {
    if (mEjectPending) {
      int earliestEjectBeat = static_cast<int>(mQueuedBeat);
      for (const SEjectRequest& request : mEjectRequests) {
        // Differs only on overflow.
        if (request.mAfterBeat < earliestEjectBeat) {
          earliestEjectBeat = request.mAfterBeat;
        }
      }

      if (static_cast<int32_t>(mDispatchedBeat - static_cast<uint32_t>(earliestEjectBeat)) >= 0) {
        CMessage terminateSourceMessage{ECmdStreamOp::CMDST_CommandSourceTerminated};
        for (unsigned int source = mValidCommandSources.GetNext(std::numeric_limits<unsigned int>::max());
             source < mValidCommandSources.Max();
             source = mValidCommandSources.GetNext(source)) {
          // Added in our engine implementation (issue #723): the player keeps its army as a carried one.
          if (mManager->mEjectedStayCarried && source < mManager->mBecameCarriedAtBeat.size()) {
            (void)mManager->mCarriedSources.Add(source);
            mManager->mBecameCarriedAtBeat[source].store(std::max(beat, 1), std::memory_order_relaxed);
            mManager->mCarriedOrdersIn[source].store(0, std::memory_order_relaxed);
            continue;
          }
          WriteSetCommandSourceMessage(source, outPipe, lastEmittedSource);
          outPipe->Write(terminateSourceMessage.mBuff.start_, terminateSourceMessage.mBuff.Size());
        }

        mValidCommandSources = BVIntSet{};
        mEjected = true;
        break;
      }
    }

    while (true) {
      // Kept as a safety net -- unreachable, since a beat is only counted once
      // a whole `CMDST_Advance` has been queued.
      if (!message.ReadMessage(&mPipe)) {
        return;
      }

      CMessageStream stream(message, CMessageStream::Access::kReadOnly);
      const ECmdStreamOp op = static_cast<ECmdStreamOp>(message.GetType().raw());

      if (op == ECmdStreamOp::CMDST_Advance) {
        scfa::BinaryReader reader(&stream);
        int32_t beatDelta = 0;
        reader.ReadExact(beatDelta);
        mDispatchedBeat += static_cast<uint32_t>(beatDelta);
        carriedTurn = -1;
        break;
      }

      if (op == ECmdStreamOp::CMDST_SetCommandSource) {
        scfa::BinaryReader reader(&stream);
        uint8_t claimedSource = 0;
        reader.ReadExact(claimedSource);

        // Added in our engine implementation (issue #720): who speaks for a carried player serves it.
        if (mManager->mCarriedSources.Contains(claimedSource)) {
          mManager->mCarriedSpeaker[claimedSource].store(static_cast<std::int8_t>(mIndex), std::memory_order_relaxed);
        }

        // Issue #721: a carried player's source named again in its turn stands for an order that didn't go in, and a
        // turn with nothing in it says the player has come to this client.
        if (carriedTurn >= 0 && carriedTurn == claimedSource) {
          mManager->CountCarriedOrder(claimedSource);
          carriedTurnEmpty = false;
        } else {
          if (carriedTurn >= 0 && carriedTurnEmpty) {
            mManager->NoteCarriedArrival(*this, static_cast<CommandSourceId>(carriedTurn));
          }
          carriedTurn = mManager->mCarriedSources.Contains(claimedSource) ? claimedSource : -1;
          carriedTurnEmpty = true;
        }

        // Added in our engine implementation (issue #719): any client may speak for a carried player.
        if (!mValidCommandSources.Contains(claimedSource) && !mManager->mCarriedSources.Contains(claimedSource)) {
          scfa::Logf(
            "Client %d:%s claims command source %d, yet lacks permission for it.",
            mIndex,
            mNickname.c_str(),
            claimedSource
          );
          hasCommandSource = false;
          mCommandSourceId = kInvalidCommandSource;
        } else {
          // We do, at the bottom of this branch, as a deliberate fix -- see
          // [DELIBERATE-FIX] below. What follows is the evidence that the
          // omission is real and what it costs.
          //
          // It never touches the flag's stack slot. That slot is written
          // non-zero exactly once, at entry (from
          // `mCommandSourceId != kInvalidCommandSource`); the only other writes
          // to it anywhere in the function clear it.
          //
          // The consequence is a real engine defect. Once a
          // `CMDST_CommandSourceTerminated` clears the flag and parks
          // `mCommandSourceId` at 0xFF, the `if (hasCommandSource)` gate below
          // silently discards every payload op that follows -- no log line,
          // nothing, unlike the neighbouring "not authorized" case.
          //
          // How MANY beats that costs is not fixed, and this is the part that
          // matters. So a call that is several beats behind processes them all
          // under one stale flag, and every beat after the terminate in that
          // batch is dropped. If the terminate lands in the batch's final beat,
          // the call ends with `mCommandSourceId` at 0xFF and the whole of the
          // next call drops too. Only a call that starts with a valid
          // `mCommandSourceId` recovers.
          //
          // Batch depth is dispatch lag, which is a property of the machine and
          // its load. Two clients replaying the same stream therefore need not
          // lose the same commands. That makes this a timing-dependent,
          // per-machine divergence in what the sim is even told about -- not
          // merely in when it is told. It is distinct from beat pacing, where
          // the beat stamp travels with the command and the command still
          // arrives.
          //
          // Live sessions never see it: each player owns a `CClientBase`, so a
          // terminate only poisons the leaver's object, and the leaver issues
          // nothing afterwards. A replay funnels every command source through
          // the single `CReplayClient` that `CClientManagerImpl::
          // CreateReplayClient` installs at `mClients[0]`, so the beat after
          // any player's departure also loses everyone else's commands. That is
          // the long-standing "replay desyncs one tick after someone leaves".
          mCommandSourceId = claimedSource;
          WriteSetCommandSourceMessage(claimedSource, outPipe, lastEmittedSource);

          // We restore it on purpose, because not restoring it is an engine
          // defect that loses commands.
          //
          // One difference stays on purpose: #172 sets the flag for every
          // authorized claim, and we leave it clear for a claim of 0xFF (see
          // below), which only a replay's local viewer makes. Live sessions
          // never take this branch after a terminate, so it needs no
          // game-version gate.
          //
          // Revert by deleting this one line; nothing else in the gating path
          // deviates, so that alone restores bug-compatible playback if a
          // historical desync ever needs reproducing.
          //
          // Source 0xFF means "no command source", exactly as at entry. A
          // replay's local client is created with it as its only valid source,
          // and the driver's constructor claims it
          // (`CMarshaller:: SetCommandSource` at SimDriver construction).
          // Re-enabling the gate for that claim let whatever the viewer's UI
          // sent before the first beat into the sim with no command source:
          // FAF's `OnFirstUpdate` renames the focus army's ACU, so a focus army
          // chosen before beat 0 ran a `ProcessInfoPair`, whose
          // `OkayToMessWith` -> `CheatsEnabled` hashed one byte and desynced
          // the replay at beat 50.
          hasCommandSource = claimedSource != kInvalidCommandSource;
        }

        continue;
      }

      if (carriedTurn >= 0) {
        carriedTurnEmpty = false;
        if (op != ECmdStreamOp::CMDST_CommandSourceTerminated && op != ECmdStreamOp::CMDST_VerifyChecksum) {
          mManager->CountCarriedOrder(static_cast<CommandSourceId>(carriedTurn));
        }
      }

      if (hasCommandSource) {
        // [DELIBERATE-FIX] companion, before its first `CMDST_Advance`. We keep
        // the stretch's commands, which the live players ran, and drop only
        // those reports.
        if (op == ECmdStreamOp::CMDST_VerifyChecksum && startedWithoutSource && mDispatchedBeat == 0) {
          continue;
        }

        // The source was already emitted either at entry or by the branch
        // above, so the dedup made the extra call a no-op.
        outPipe->Write(message.mBuff.start_, message.mBuff.Size());

        if (op == ECmdStreamOp::CMDST_CommandSourceTerminated) {
          (void)mValidCommandSources.Remove(mCommandSourceId);
          mValidCommandSources.Finalize();
          // Added in our engine implementation (issue #719): a carried player that left is nobody's to speak for from
          // here in the merged stream on, which is the same point on every machine.
          if (mManager->mCarriedSources.Contains(mCommandSourceId)) {
            (void)mManager->mCarriedSources.Remove(mCommandSourceId);
            mManager->mCarriedSources.Finalize();
          }
          hasCommandSource = false;
          mCommandSourceId = kInvalidCommandSource;
        }
      } else if (
        op == ECmdStreamOp::CMDST_EndGame &&
        (static_cast<IClient*>(this) == mManager->GetLocalClient() || mEndsGameWithoutSource)
      ) {
        // Fixed in our engine implementation (issue #651): leaving the game (`SessionEndGame`) ends it in our own sim
        // also with no command source, as a replay's viewer has; the score screen and the way out wait for game over.
        WriteSetCommandSourceMessage(kInvalidCommandSource, outPipe, lastEmittedSource);
        outPipe->Write(message.mBuff.start_, message.mBuff.Size());
      }
    }
  }
}

bool CClientBase::NoEjectionPending()
{
  std::scoped_lock lock(mManager->mLock);
  return !mEjectPending;
}

const fa::vector<int32_t>* CClientBase::GetLatestAcksVector()
{
  std::scoped_lock lock(mManager->mLock);
  return &mLatestAckReceived;
}

void CClientBase::GetLatestBeatDispatchedRemote(
  uint32_t& out
)
{
  std::scoped_lock lock(mManager->mLock);
  out = static_cast<uint32_t>(mLatestBeatDispatchedRemote);
}

void CClientBase::GetAvailableBeatRemote(
  uint32_t& out
)
{
  std::scoped_lock lock(mManager->mLock);
  out = mAvailableBeatRemote;
}

void CClientBase::ReceiveChat(
  scfa::MemBuffer<const char> data
)
{
  CMessage msg(EClientMsg::CLIMSG_ReceiveChat);
  msg.Append(data, data.Size());
  Process(msg);
}

void CClientBase::GetQueuedBeat(
  uint32_t& out
)
{
  std::scoped_lock lock(mManager->mLock);
  out = mQueuedBeat;
}

void CClientBase::Eject()
{
  std::scoped_lock lock(mManager->mLock);
  if (mEjectPending) {
    return;
  }

  mEjectPending = true;
  mReady = true;
  Open();
  ProcessEject(mManager, mQueuedBeat);
}

void CClientBase::CollectEjecters(
  fa::vector<const CClientBase*>& out
)
{
  std::scoped_lock lock(mManager->mLock);

  out.clear();
  out.reserve(mEjectRequests.size());
  for (const SEjectRequest& request : mEjectRequests) {
    out.push_back(request.mRequester);
  }
}

int32_t CClientBase::GetSimRate()
{
  std::scoped_lock lock(mManager->mLock);
  return mSimRate;
}

CClientBase::CClientBase(
  int clientIndex,
  CClientManagerImpl* manager,
  const char* name,
  const int32_t ownerId,
  const BVIntSet& commandSources,
  uint32_t sourceId
)
  : IClient(name, clientIndex, ownerId)
  , mManager(manager)
  , mValidCommandSources(commandSources)
  , mCommandSourceId(sourceId)
  , mReady(false)
  , mPipe()
  , mQueuedBeat(0)
  , mDispatchedBeat(0)
  , mAvailableBeatRemote(0)
  , mLatestAckReceived()
  , mLatestBeatDispatchedRemote(0)
  , mEjectPending(false)
  , mEjected(false)
  , mEjectRequests()
  , mSimRate(50)
{
  const size_t clientCount = mManager ? mManager->NumberOfClients() : 0;
  mLatestAckReceived.resize(clientCount, 0);
}

void CClientBase::AddOrUpdateEjectRequest(
  const CClientBase* requester,
  const int afterBeat
)
{
  for (SEjectRequest& request : mEjectRequests) {
    if (request.mRequester == requester) {
      if (afterBeat < request.mAfterBeat) {
        request.mAfterBeat = afterBeat;
      }
      return;
    }
  }

  mEjectRequests.push_back(SEjectRequest(requester, afterBeat));
}

void CClientBase::GetMostExpiredEjectRequest(
  int& outBeat
) const
{
  outBeat = static_cast<int>(mQueuedBeat);
  for (const SEjectRequest& request : mEjectRequests) {
    if (request.mAfterBeat < outBeat) {
      outBeat = request.mAfterBeat;
    }
  }
}

void CClientBase::RemoveEjectRequestsByRequester(
  const CClientBase* requester
)
{
  if (mEjectRequests.empty()) {
    return;
  }

  for (auto it = mEjectRequests.begin(); it != mEjectRequests.end();) {
    if (it->mRequester == requester) {
      it = mEjectRequests.erase(it);
      continue;
    }
    ++it;
  }
}

bool CClientBase::IsReadyForBeat(
  const int beat
) const
{
  if (mEjected || mEjectPending || mManager == nullptr) {
    return true;
  }

  const size_t ackCount = mLatestAckReceived.size();
  if (ackCount == 0) {
    return true;
  }

  for (size_t idx = 0; idx < ackCount; ++idx) {
    auto* peer = static_cast<CClientBase*>(mManager->GetClient(static_cast<int>(idx)));
    if (peer == nullptr || peer->mEjected) {
      continue;
    }

    bool blocksBeat = !peer->mEjectPending;
    if (peer->mEjectPending) {
      int mostExpiredBeat = beat;
      peer->GetMostExpiredEjectRequest(mostExpiredBeat);
      blocksBeat = beat < mostExpiredBeat;
    }

    if (blocksBeat && mLatestAckReceived[idx] < beat) {
      return false;
    }
  }

  return true;
}

/**
 * Runs on the client being ejected. Broadcasts `CLIMSG_Eject` naming this client and the last beat of its data we hold;
 * every receiver files it on this client with the sender as requester (`HandleIncomingEjectRequest`).
 */
void CClientBase::ProcessEject(
  CClientManagerImpl* manager,
  const uint32_t beat
) const
{
  CMessage msg(EClientMsg::CLIMSG_Eject);
  CMessageStream s(msg, CMessageStream::Access::kReadWrite);
  const auto targetIndex = static_cast<uint8_t>(mIndex);
  s.Write(targetIndex);
  s.Write(beat);
  manager->ProcessClients(msg);

  for (CClientBase* client : manager->mClients) {
    if (client != nullptr) {
      client->RemoveEjectRequestsByRequester(this);
    }
  }
}
