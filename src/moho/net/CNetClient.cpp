// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CNetClient.h"

#include <utility>
#include <mutex>

#include "CClientManagerImpl.h"
#include "Common.h"
#include "CRejoinFeed.h"
#include "EClientMsg.h"
#include "ECmdStreamOp.h"
#include "MatchLobbyMsg.h"
#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/Logging.h"
#include "INetConnection.h"
#include "PeerFeatures.h"
#include "moho/misc/DiagnosticBudget.h"
#include "NetConVars.h"

using namespace moho;

CNetClient::CNetClient(
  const int32_t index,
  CClientManagerImpl* manager,
  const char* name,
  const int32_t ownerId,
  BVIntSet& commandSources,
  const uint32_t sourceId,
  INetConnection* connection
)
  : CClientBase(index, manager, name, ownerId, commandSources, sourceId)
  , IMessageReceiver()
  , mConnection(connection)
{
  // Added in our engine implementation (issue #725): a seat kept for a carried player has no link yet.
  if (mConnection == nullptr) {
    return;
  }
  auto* const dispatcher = static_cast<CMessageDispatcher*>(mConnection);
  dispatcher->PushReceiver(MSGTYPE_SimBase, MSGTYPE_SimEnd, this);
  dispatcher->PushReceiver(MSGTYPE_ClientBase, MSGTYPE_ClientEnd, this);
  dispatcher->PushReceiver(MSGTYPE_MatchLobbyBase, MSGTYPE_MatchLobbyEnd, this);
}

/**
 * Nothing of its own: `~IMessageReceiver` on its base, then
 * `~CClientBase`.
 */
CNetClient::~CNetClient() = default;

float CNetClient::GetStatusMetricA()
{
  std::scoped_lock lock(mManager->mLock);
  return mConnection ? mConnection->GetPing() : 0.0f;
}

float CNetClient::GetStatusMetricB()
{
  std::scoped_lock lock(mManager->mLock);
  return mConnection ? mConnection->GetTime() : -1.0f;
}

void CNetClient::Process(
  CMessage& msg
)
{
  std::scoped_lock lock(mManager->mLock);
  if (mConnection == nullptr) {
    return;
  }

  // Added in our engine implementation (issue #275): the backlog this client is about
  // to get holds this.
  if (msg.GetType().raw() < std::to_underlying(EClientMsg::CLIMSG_Ack) && REJOIN_BacklogPending(*this)) {
    return;
  }

  const auto bytes = static_cast<int>(msg.mBuff.Size());
  const auto elapsedUs = scfa::time::CyclesToMicroseconds(mManager->mTimer3.ElapsedCycles());
  mManager->mStampBuffer.Push(0, elapsedUs, bytes);

  // Added in our engine implementation, test only (net_DebugAlterOrdersTo, off
  // by default): the checksum reports this client sends to one player differ
  // from the ones everyone else gets, which is what a player sending different
  // orders to different players looks like to CommandStreamCheck.
  if (
    net_DebugAlterOrdersTo == mIndex && msg.GetType().raw() == std::to_underlying(ECmdStreamOp::CMDST_VerifyChecksum) &&
    msg.GetMessageSize() > 0
  ) {
    CMessage altered = msg;
    altered.mBuff[3] = static_cast<char>(altered.mBuff[3] ^ 0x01); // first checksum byte
    NetDataSpan alteredSpan{
      reinterpret_cast<uint8_t*>(altered.mBuff.start_),
      reinterpret_cast<uint8_t*>(altered.mBuff.end_),
    };
    mConnection->Write(&alteredSpan);
    return;
  }

  NetDataSpan span{
    reinterpret_cast<uint8_t*>(msg.mBuff.start_),
    reinterpret_cast<uint8_t*>(msg.mBuff.end_),
  };
  mConnection->Write(&span);
}

void CNetClient::Open()
{
  if (mConnection != nullptr) {
    // Added in our engine implementation (issue #275): set only when `CClientBase::Eject` is
    // what closes the link.
    if (mEjectPending) {
      REJOIN_NoteSeatEjected(*mManager, *this);
    }
    mConnection->ScheduleDestroy();
    mConnection = nullptr;
  }
}

void CNetClient::Debug()
{
  scfa::Logf("    CNetClient %p:", static_cast<const void*>(this));
  CClientBase::Debug();
}

void CNetClient::ReceiveMessage(
  CMessage* message,
  CMessageDispatcher* dispatcher
)
{
  (void)dispatcher;

  std::scoped_lock lock(mManager->mLock);
  const auto bytes = static_cast<int>(message->mBuff.Size());
  const auto elapsedUs = scfa::time::CyclesToMicroseconds(mManager->mTimer3.ElapsedCycles());
  mManager->mStampBuffer.Push(1, elapsedUs, bytes);

  // Added in our engine implementation: `CMDST_EndGame` is never sent to a peer
  // -- `CClientManagerImpl::Disconnect` closes every remote connection before
  // it broadcasts it, so it only ever reaches the local stream. Taken from the
  // wire it went through `UpdateState` into every sim, where `Sim::EndGame`
  // froze the game for all players and `CDecoder` closed the replay recording.
  // It is dropped here, on every receiver alike.
  if (message->GetType().raw() == std::to_underlying(ECmdStreamOp::CMDST_EndGame)) {
    static DiagnosticBudget sEndGameWarnings;
    if (sEndGameWarnings.Take(20)) {
      scfa::Warnf("Ignoring end-game command from client %d:%s.", mIndex, mNickname.c_str());
    }
    return;
  }

  // Added in our engine implementation (issue #275): while catching up, what
  // this peer says waits its turn behind the recorded stream.
  if (mManager->mRejoinFeed != nullptr && mManager->mRejoinFeed->TakeIncoming(*this, *message)) {
    return;
  }

  // Added in our engine implementation (issue #285).
  if (message->GetType().raw() == std::to_underlying(EClientMsg::CLIMSG_PeerFeatures)) {
    mManager->mPeerFeatures->Receive(*mManager, *this, *message);
    return;
  }

  if (!HoldsSeat(*message)) {
    CClientBase::Process(*message);
  }
}

/**
 * Added in our engine implementation: see the declaration.
 */
bool CNetClient::HoldsSeat(
  CMessage& message
)
{
  // A restart of the peer replaces this link, and the Connectivity dialog can still eject it. With a retail client in
  // the game, nothing changes. A player who quits says goodbye, and that link ends cleanly (`LOBMSG_ConnLostEof`): they
  // left, as in any game. Only a link that was lost keeps the seat for them, and one that a try to come back ends with
  // before the player plays again: another try may work.
  const std::uint8_t type = message.GetType().raw();
  const bool lost = type == std::to_underlying(EMatchLobbyMsg::LOBMSG_ConnLostErrored);
  const bool tryEnded = type == std::to_underlying(EMatchLobbyMsg::LOBMSG_ConnLostEof) && !mEjected && !mEjectPending &&
    mManager->mAdmission.seat != mIndex && mManager->mPeerFeatures->ComingBack(mIndex);
  if ((!lost && !tryEnded) || !mManager->mPeerFeatures->CanComeBack(*mManager, mIndex)) {
    return false;
  }
  mManager->mPeerFeatures->NoteRejoinLost(mIndex);
  REJOIN_NoteTryEnded(*this);
  scfa::Logf("REJOIN: link to client %d:%s lost, seat held", mIndex, mNickname.c_str());
  return true;
}

/**
 * Added in our engine implementation: see the declaration.
 */
void CNetClient::ReplaceConnection(
  INetConnection* const connection
)
{
  std::scoped_lock lock(mManager->mLock);

  if (mConnection != nullptr) {
    auto* const previous = static_cast<CMessageDispatcher*>(mConnection);
    previous->RemoveReceiver(MSGTYPE_SimBase, MSGTYPE_SimEnd, this);
    previous->RemoveReceiver(MSGTYPE_ClientBase, MSGTYPE_ClientEnd, this);
    previous->RemoveReceiver(MSGTYPE_MatchLobbyBase, MSGTYPE_MatchLobbyEnd, this);
    mConnection->ScheduleDestroy();
  }

  mConnection = connection;
  if (mManager->mPeerFeatures->PeerAnnounced(mIndex)) {
    mConnection->SetPeerAcksQuickly(mManager->mPeerFeatures->PeerSupports(mIndex, EPeerFeature::FastAck));
  }
  auto* const dispatcher = static_cast<CMessageDispatcher*>(mConnection);
  dispatcher->PushReceiver(MSGTYPE_SimBase, MSGTYPE_SimEnd, this);
  dispatcher->PushReceiver(MSGTYPE_ClientBase, MSGTYPE_ClientEnd, this);
  dispatcher->PushReceiver(MSGTYPE_MatchLobbyBase, MSGTYPE_MatchLobbyEnd, this);
}
