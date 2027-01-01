// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CReplayClient.h"

#include <utility>
#include <cstdint>
#include <mutex>
#include <system_error>

#include "CClientManagerImpl.h"
#include "EClientMsg.h"
#include "ECmdStreamOp.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/Stream.h"
#include "scfa/core/utils/Logging.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/sim/SimWorkerPool.h"
#include "legacy/thread/Mutex.h"
#include "legacy/thread/Thread.h"

using namespace moho;

namespace
{
  /**
   * Replaces replay worker thread pointer and destroys the previous thread object.
   */
  void ReplaceReplayThread(
    fa::thread*& slot,
    fa::thread* replacement
  )
  {
    fa::thread* const previous = slot;
    slot = replacement;

    if (previous != nullptr) {
      delete previous;
    }
  }

  void SignalCurrentEventIfManagerIdle(
    CClientManagerImpl* const manager
  )
  {
    if (manager == nullptr) {
      return;
    }

    if (manager->mCurrentEvent != nullptr && !manager->mInDoBeat) {
      SetEvent(manager->mCurrentEvent);
    }
  }

  /**
   * Builds the callable handed to the replay worker thread. An earlier reconstruction modelled this as a
   * `void (*)(CReplayClient*)` / self-pointer pair, which has the same size but the wrong call shape.
   */
  [[nodiscard]] auto MakeReplayThreadCallback(
    CReplayClient* const self
  )
  {
    return [self]() {
      self->ReplayThread();
    };
  }
} // namespace

CReplayClient::CReplayClient(
  CClientManagerImpl* const manager,
  BVIntSet& commandSources,
  scfa::Stream*& replayStream
)
  : CClientBase(0, manager, "Replay", -1, commandSources, 0xFFu)
  , mReplayStream(replayStream)
{
  replayStream = nullptr;
}

CReplayClient::~CReplayClient()
{
  DestroyNonDeleting();
}

void CReplayClient::DestroyNonDeleting()
{
  if (mReplayThread != nullptr) {
    {
      std::scoped_lock lock(mManager->mLock);
      mReplayThreadStopRequested = true;
      mReplayWorkerCondition.notify_all();
    }

    mReplayThread->join();
  }

  delete mReplayThread;
  mReplayThread = nullptr;

  mReplayMessage.Clear();

  delete mReplayStream;
  mReplayStream = nullptr;
}

float CReplayClient::GetStatusMetricA()
{
  return 0.0f;
}

float CReplayClient::GetStatusMetricB()
{
  return 0.0f;
}

void CReplayClient::Process(
  CMessage& msg
)
{
  std::scoped_lock lock(mManager->mLock);

  CMessageStream input(msg, CMessageStream::Access::kReadOnly);
  scfa::BinaryReader reader(&input);

  switch (msg.GetType().raw()) {
  case std::to_underlying(ECmdStreamOp::CMDST_Advance): {
    std::int32_t beatDelta = 0;
    reader.ReadExact(beatDelta);

    CMessage ackMessage(EClientMsg::CLIMSG_Ack);
    CMessageStream ackStream(ackMessage);

    // The replay client credits the local client's beat progress on its own ack
    // ledger; with the replay client's own index the lane for the local peer
    // never advances, `EveryoneResponsiveSince` never unlocks `mAvailableBeat`,
    // and replay playback deadlocks on beat 0.
    const IClient* const localClient = mManager->GetLocalClient();
    const auto localClientIndex = static_cast<std::uint8_t>(localClient != nullptr ? localClient->GetIndex() : mIndex);
    ackStream.Write(localClientIndex);

    std::int32_t ackBeat = beatDelta;
    if (static_cast<std::size_t>(localClientIndex) < mLatestAckReceived.size()) {
      ackBeat += mLatestAckReceived[localClientIndex];
    }
    ackStream.Write(ackBeat);

    CClientBase::Process(ackMessage);
    Start();
    break;
  }

  case std::to_underlying(EClientMsg::CLIMSG_Dispatched):
    Start();
    break;

  case std::to_underlying(EClientMsg::CLIMSG_Available): {
    CClientBase::Process(msg);

    std::int32_t dispatchedBeat = 0;
    reader.ReadExact(dispatchedBeat);

    CMessage dispatchedMessage(EClientMsg::CLIMSG_Dispatched);
    CMessageStream dispatchedStream(dispatchedMessage);
    dispatchedStream.Write(dispatchedBeat);
    CClientBase::Process(dispatchedMessage);
    break;
  }

  case std::to_underlying(EClientMsg::CLIMSG_Ready):
    CClientBase::Process(msg);
    break;

  default:
    break;
  }

  SignalCurrentEventIfManagerIdle(mManager);
}

void CReplayClient::Start()
{
  if (
    mReplayPollRequested || mReplayStream == nullptr || static_cast<std::int32_t>(mQueuedBeat - mDispatchedBeat) > 0
  ) {
    return;
  }

  while (mReplayMessage.Read(mReplayStream)) {
    const std::uint8_t replayType = mReplayMessage.GetType().raw();
    if (replayType == 1u) {
      // Added in our engine implementation: a `CMDST_SetCommandSource` with no
      // source byte (a damaged replay file or live replay stream) threw
      // `PrematureEOF` out of `DoBeat` on the issue thread. It allows nothing.
      if (mReplayMessage.GetMessageSize() < 1) {
        mCurrentSourceAllowed = false;
      } else {
        CMessageStream stream(mReplayMessage, CMessageStream::Access::kReadOnly);
        scfa::BinaryReader reader(&stream);

        std::uint8_t sourceId = 0;
        reader.ReadExact(sourceId);
        mCurrentSourceAllowed = mValidCommandSources.Contains(sourceId);
      }
    }

    if (replayType != std::to_underlying(ECmdStreamOp::CMDST_Advance)) {
      if (mCurrentSourceAllowed) {
        CClientBase::Process(mReplayMessage);
      }
    } else {
      CClientBase::Process(mReplayMessage);

      CMessage ackMessage(EClientMsg::CLIMSG_Ack);
      CMessageStream ackStream(ackMessage);
      const auto localClientIndex = static_cast<std::uint8_t>(mIndex);
      ackStream.Write(localClientIndex);
      ackStream.Write(static_cast<std::int32_t>(mQueuedBeat));
      CClientBase::Process(ackMessage);
    }

    mReplayMessage.Clear();

    if (static_cast<std::int32_t>(mQueuedBeat - mDispatchedBeat) > 0) {
      return;
    }
  }

  // Added in our engine implementation: a header claiming under 3 bytes stops `Read` for good, as in
  // CNetUDPConnection::DispatchFromInput. No more data can help, so the replay ends here.
  const bool damaged = mReplayMessage.HasInvalidLength();
  if (damaged) {
    scfa::Warnf("The replay is damaged after beat %u and ends there.", mQueuedBeat);
  }
  const bool atEnd = damaged || (mReplayStream->mReadHead == mReplayStream->mReadEnd && mReplayStream->VirtAtEnd());

  // Added in our engine implementation: a refused thread left the program here. Nothing else waits for the data of a
  // live replay, so it ends at the last beat that came.
  bool refused = false;
  if (!atEnd && mReplayThread == nullptr) {
    try {
      CheckNeededThread(ENeededThread::LiveReplay);
      auto* const worker = new fa::thread(MakeReplayThreadCallback(this));
      ReplaceReplayThread(mReplayThread, worker);
    } catch (const std::system_error& error) {
      scfa::Warnf(
        "The system gave no thread to wait for the live replay (%s); it ends after beat %u.", error.what(), mQueuedBeat
      );
      refused = true;
    }
  }

  if (atEnd || refused) {
    delete mReplayStream;
    mReplayStream = nullptr;

    // Fixed in our engine implementation: a recording whose last message ended a player's command source left the
    // stream with no source, so this end of the game was dropped and the playback ran on with nothing to play.
    mEndsGameWithoutSource = true;
    CMessage endGameMessage(ECmdStreamOp::CMDST_EndGame);
    CClientBase::Process(endGameMessage);

    CMessage emptyAdvance(ECmdStreamOp::CMDST_Advance);
    CMessageStream advanceStream(emptyAdvance);
    const std::int32_t beatDelta = 1;
    advanceStream.WriteInt32(beatDelta);
    CClientBase::Process(emptyAdvance);

    Eject();
    return;
  }

  mReplayPollRequested = true;
  mReplayWorkerCondition.notify_all();
}

void CReplayClient::SkipBeats(
  const std::int32_t beats
)
{
  std::scoped_lock lock(mManager->mLock);

  // What `CClientBase` would have learned from the skipped messages: it passes a message on only
  // under a current source, and the stream names a source only when the source changes.
  static constexpr std::uint32_t kNoCommandSource = 0xFFu;
  std::uint32_t currentSource = mCommandSourceId;

  std::int32_t skipped = 0;
  while (skipped < beats && mReplayMessage.Read(mReplayStream)) {
    CMessageStream stream(mReplayMessage, CMessageStream::Access::kReadOnly);
    scfa::BinaryReader reader(&stream);

    const std::uint8_t replayType = mReplayMessage.GetType().raw();
    if (replayType == std::to_underlying(ECmdStreamOp::CMDST_SetCommandSource)) {
      std::uint8_t sourceId = 0;
      if (mReplayMessage.GetMessageSize() >= 1) {
        reader.ReadExact(sourceId);
      }
      mCurrentSourceAllowed = mReplayMessage.GetMessageSize() >= 1 && mValidCommandSources.Contains(sourceId);
      currentSource = mCurrentSourceAllowed ? sourceId : kNoCommandSource;
    } else if (replayType == std::to_underlying(ECmdStreamOp::CMDST_CommandSourceTerminated)) {
      if (mCurrentSourceAllowed && currentSource != kNoCommandSource) {
        (void)mValidCommandSources.Remove(currentSource);
        mValidCommandSources.Finalize();
        currentSource = kNoCommandSource;
      }
    } else if (replayType == std::to_underlying(ECmdStreamOp::CMDST_Advance)) {
      std::int32_t beatDelta = 0;
      reader.ReadExact(beatDelta);
      skipped += beatDelta;
    }
    mReplayMessage.Clear();
  }
  mCommandSourceId = currentSource;

  if (skipped > beats) {
    CMessage remainder(ECmdStreamOp::CMDST_Advance);
    CMessageStream remainderStream(remainder);
    remainderStream.WriteInt32(skipped - beats);
    CClientBase::Process(remainder);
  }
}

void CReplayClient::ReplayThread()
{
  PlaceNetworkThread();
  if (mManager == nullptr) {
    return;
  }

  fa::recursive_mutex::scoped_lock lock(mManager->mLock);

  while (!mReplayThreadStopRequested) {
    if (mReplayPollRequested) {
      scfa::Stream* const stream = mReplayStream;
      if (stream == nullptr) {
        mReplayPollRequested = false;
        SignalCurrentEventIfManagerIdle(mManager);
        continue;
      }

      bool hasReplayData = false;
      if (stream->mReadHead != stream->mReadEnd) {
        const int byteValue = static_cast<signed char>(*stream->mReadHead);
        ++stream->mReadHead;
        scfa::UnGetByteChecked(*stream, byteValue);
        hasReplayData = true;
      } else {
        char byteValue = 0;
        if (stream->ReadNonBlocking(&byteValue, 1u) == 1u) {
          scfa::UnGetByteChecked(*stream, static_cast<signed char>(byteValue));
          hasReplayData = true;
        } else if (stream->mReadHead == stream->mReadEnd && stream->VirtAtEnd()) {
          hasReplayData = true;
        }
      }

      if (hasReplayData) {
        mReplayPollRequested = false;
        SignalCurrentEventIfManagerIdle(mManager);
      } else {
        lock.unlock();
        ::SleepEx(100u, TRUE);
        lock.lock();
      }
      continue;
    }

    mReplayWorkerCondition.wait(lock);
  }
}

void CReplayClient::Debug()
{
  scfa::Logf("    CReplayClient %p:", static_cast<const void*>(this));
  CClientBase::Debug();
  scfa::Logf("      mReplayBeat=%d", mReplayBeat);
}
