// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CNetTCPConnection.h"

#include <cstring>

#include "CMessageStream.h"
#include "CNetTCPConnector.h"
#include "Common.h"
#include "MatchLobbyMsg.h"
#include "NetMessageRanges.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/WeakPtr.h"

using namespace moho;

namespace
{
  void DispatchConnectionEvent(
    CNetTCPConnection& connection,
    const EMatchLobbyMsg messageType
  )
  {
    CMessage event{messageType};
    connection.Dispatch(&event);
  }

  void QueueConnectorLocalPortHandshake(
    CNetTCPConnection& connection
  )
  {
    CMessage handshake{MessageType{0}};
    CMessageStream payload{handshake};

    const auto localPort = static_cast<std::uint16_t>(connection.mConnector->GetLocalPort());
    payload.Write(&localPort, sizeof(localPort));
    connection.mOutputStream.Write(handshake.mBuff);
  }

  /**
   * Settles a connection after one of its message handlers ran. A handler can destroy the connector, which deletes
   * every connection it owns, this one included; or it can schedule this connection's destruction.
   */
  bool DestroyedByHandler(
    CNetTCPConnection& connection,
    const WeakPtr<CNetTCPConnector>& connector
  )
  {
    if (connector.GetObjectPtr() == nullptr) {
      return true;
    }

    if (connection.mScheduleDestroy) {
      SCFA_NONVIRTUAL_DESTROY(delete &connection);
      return true;
    }
    return false;
  }
} // namespace

/**
 * Returns remote IPv4 address in host byte order.
 */
u_long CNetTCPConnection::GetAddr()
{
  return mAddr;
}

/**
 * Returns remote TCP port in host byte order.
 */
u_short CNetTCPConnection::GetPort()
{
  return mPort;
}

ENetConnectionState CNetTCPConnection::GetState() const noexcept
{
  return mState;
}

/**
 * Attaches an accepted socket and transitions state to establishing.
 */
void CNetTCPConnection::AdoptSocketAndSetEstablishing(
  const platform::net::Socket socket
) noexcept
{
  mSocket = socket;
  mState = kNetStateEstablishing;
}

/**
 * Returns fixed placeholder ping value used by legacy TCP path.
 */
float CNetTCPConnection::GetPing()
{
  return 100.0f;
}

/**
 * Returns elapsed time in milliseconds since last timer reset.
 */
float CNetTCPConnection::GetTime()
{
  return scfa::time::CyclesToMilliseconds(mTimer.ElapsedCycles());
}

/**
 * Queues span bytes into outbound pipe stream.
 */
void CNetTCPConnection::Write(
  NetDataSpan* const data
)
{
  const auto* const begin = reinterpret_cast<const char*>(data->start);
  const size_t size = static_cast<size_t>(data->end - data->start);
  mOutputStream.Write(begin, size);
}

size_t CNetTCPConnection::UnsentBytes()
{
  return mOutputStream.GetLength();
}

/**
 * Closes outbound direction for this connection.
 */
void CNetTCPConnection::Close()
{
  mOutputStream.Close(scfa::Stream::ModeSend);
}

/**
 * Returns "a.b.c.d:port" textual identity for logs/debug.
 */
fa::string CNetTCPConnection::ToString()
{
  const auto host = NET_GetDottedOctetFromUInt32(mAddr);
  return scfa::STR_Printf("%s:%d", host.c_str(), mPort);
}

/**
 * Marks connection for deferred destroy.
 */
void CNetTCPConnection::ScheduleDestroy()
{
  mScheduleDestroy = 1;
}

/**
 * Initializes TCP connection object and links it into connector list.
 */
CNetTCPConnection::CNetTCPConnection(
  CNetTCPConnector* const connector,
  const platform::net::Socket socket,
  const u_long address,
  const u_short port,
  const ENetConnectionState state
)
  : INetConnection()
  , mConnector(connector)
  , mSocket(socket)
  , mAddr(address)
  , mPort(port)
  , mState(state)
  , mTimer()
  , mInputStream()
  , mOutputStream()
  , mSendBuffer{}
  , mSendBufferSize(0)
  , mHasShutdownOutput(0)
  , mDatagram()
  , mPushFailed(0)
  , mPullFailed(0)
  , mScheduleDestroy(0)
  , mDispatchedConnMade(0)
{
  mConnector->mConnections.push_back(this);
  const HANDLE connectorEvent = mConnector->GetSelectedEventHandle();
  if (connectorEvent) {
    platform::net::SelectSocketEvents(
      mSocket, connectorEvent, platform::net::kEventRead | platform::net::kEventConnect | platform::net::kEventClose
    );
  }
}

/**
 * Closes the socket. The rest is member and base teardown: the datagram and both pipe streams, the connector-list
 * unlink, and `~CMessageDispatcher`, which deletes the receiver linkages.
 */
CNetTCPConnection::~CNetTCPConnection()
{
  if (mSocket != platform::net::kInvalidSocket) {
    platform::net::CloseSocket(mSocket);
  }
}

/**
 * Polls socket input/connect state and dispatches buffered messages. A message handler can destroy the connector, and
 * the connector deletes every connection with it.
 */
void CNetTCPConnection::Pull()
{
  const WeakPtr<CNetTCPConnector> connector{mConnector};

  if (mScheduleDestroy) {
    SCFA_NONVIRTUAL_DESTROY(delete this);
    return;
  }

  switch (mState) {
  case kNetStateConnecting: {
    // select() on the socket's write and exception sets, zero timeout.
    const platform::net::ConnectPoll polled = platform::net::PollConnect(mSocket);
    if (polled == platform::net::ConnectPoll::kPending) {
      return;
    }

    if (polled == platform::net::ConnectPoll::kConnected) {
      scfa::Logf(
        "CNetTCPConnection<%s:%d>::Pull(): connection completed", NET_GetDottedOctetFromUInt32(mAddr).c_str(), mPort
      );
      mState = kNetStateEstablishing;

      CMessage connMade{EMatchLobbyMsg::LOBMSG_ConnMade};
      mInputStream.Write(connMade.mBuff);
    } else if (polled == platform::net::ConnectPoll::kFailed) {
      scfa::Logf(
        "CNetTCPConnection<%s:%d>::Pull(): connection broken", NET_GetDottedOctetFromUInt32(mAddr).c_str(), mPort
      );
      mState = kNetStateErrored;
      DispatchConnectionEvent(*this, EMatchLobbyMsg::LOBMSG_ConnFailed);
      DestroyedByHandler(*this, connector);
      return;
    }

    // Neither set still sends the handshake and reads.
    QueueConnectorLocalPortHandshake(*this);
    [[fallthrough]];
  }

  case kNetStateEstablishing:
    break;

  case kNetStateTimedOut:
    if (mPushFailed) {
      mState = kNetStateErrored;
      DispatchConnectionEvent(*this, EMatchLobbyMsg::LOBMSG_ConnLostErrored);
    }
    return;

  default:
    return;
  }

  bool recvFailedWithError = false;
  char recvBuf[kNetTcpIoChunkSize];
  while (!mPullFailed) {
    const int received = platform::net::Recv(mSocket, recvBuf, static_cast<int>(sizeof(recvBuf)));
    if (received < 0) {
      if (platform::net::LastError() == platform::net::error::kWouldBlock) {
        break;
      }

      scfa::Logf(
        "CNetTCPConnection<%s:%d>::Pull(): recv() errors: %s",
        NET_GetDottedOctetFromUInt32(mAddr).c_str(),
        mPort,
        NET_GetWinsockErrorString()
      );
      mInputStream.Close(scfa::Stream::ModeSend);
      mPullFailed = 1;
      recvFailedWithError = true;
      break;
    }

    mTimer.Reset();
    if (received == 0) {
      scfa::Logf(
        "CNetTCPConnection<%s:%d>::Pull(): stream has ended.", NET_GetDottedOctetFromUInt32(mAddr).c_str(), mPort
      );
      mInputStream.Close(scfa::Stream::ModeSend);
      mPullFailed = 1;
      break;
    }

    mInputStream.Write(recvBuf, static_cast<size_t>(received));
  }

  for (; mDatagram.Read(&mInputStream); mDatagram.Clear()) {
    // Types 200..209 are connection events this side makes up; no peer sends
    // them. Only the ConnMade injected ahead of the peer's bytes is genuine.
    const unsigned type = mDatagram.GetType().raw();
    if (type >= MSGTYPE_MatchLobbyBase && type < MSGTYPE_MatchLobbyEnd) {
      if (type != static_cast<unsigned>(EMatchLobbyMsg::LOBMSG_ConnMade) || mDispatchedConnMade) {
        continue;
      }
      mDispatchedConnMade = 1;
    }

    auto* const receiver = mReceivers[mDatagram.GetType().raw()];
    if (receiver) {
      receiver->ReceiveMessage(&mDatagram, this);
    } else {
      scfa::Logf(
        "No listener for message type %d received from %s:%d.",
        mDatagram.GetType().raw(),
        NET_GetDottedOctetFromUInt32(mAddr).c_str(),
        mPort
      );
    }

    if (DestroyedByHandler(*this, connector)) {
      return;
    }
  }

  // A header claiming under 3 bytes stops `Read` for good; the stream behind
  // it can never be framed, so treat it like a failed receive.
  if (mDatagram.HasInvalidLength()) {
    scfa::Logf(
      "CNetTCPConnection<%s:%d>::Pull(): corrupt message (type %u, size %u), dropping connection.",
      NET_GetDottedOctetFromUInt32(mAddr).c_str(),
      mPort,
      static_cast<unsigned>(mDatagram.GetType().raw()),
      static_cast<unsigned>(mDatagram.GetSize())
    );
    mInputStream.Close(scfa::Stream::ModeSend);
    mPullFailed = 1;
    recvFailedWithError = true;
  }

  if (recvFailedWithError || mPushFailed) {
    mState = kNetStateErrored;
    DispatchConnectionEvent(*this, EMatchLobbyMsg::LOBMSG_ConnLostErrored);
    DestroyedByHandler(*this, connector);
    return;
  }

  if (mInputStream.Empty()) {
    mState = kNetStateTimedOut;
    DispatchConnectionEvent(*this, EMatchLobbyMsg::LOBMSG_ConnLostEof);
    DestroyedByHandler(*this, connector);
  }
}

/**
 * Flushes outbound stream bytes to socket and handles send-side shutdown.
 */
void CNetTCPConnection::Push()
{
  if (mScheduleDestroy) {
    SCFA_NONVIRTUAL_DESTROY(delete this);
    return;
  }

  if (mHasShutdownOutput || mPushFailed) {
    return;
  }
  if (mState != kNetStateEstablishing && mState != kNetStateTimedOut) {
    return;
  }

  while (true) {
    if (mSendBufferSize < sizeof(mSendBuffer)) {
      const size_t available = mOutputStream.GetLength();
      if (available != 0) {
        size_t chunk = sizeof(mSendBuffer) - mSendBufferSize;
        if (chunk > available) {
          chunk = available;
        }

        // The count `Read` returns is dropped.
        mOutputStream.Read(mSendBuffer + mSendBufferSize, chunk);
        mSendBufferSize += static_cast<std::uint32_t>(chunk);
      }
    }

    if (mSendBufferSize == 0) {
      if (mOutputStream.Empty()) {
        platform::net::Shutdown(mSocket, platform::net::ShutdownHow::kSend);
        mHasShutdownOutput = 1;
      }
      return;
    }

    const int sent = platform::net::Send(mSocket, mSendBuffer, static_cast<int>(mSendBufferSize));
    if (sent < 0) {
      if (platform::net::LastError() == platform::net::error::kWouldBlock) {
        return;
      }

      scfa::Logf("CNetTCPConnection::Push: send() errors: %s", NET_GetWinsockErrorString());
      mPushFailed = 1;
      // Wake the connector's poll so the next `Pull` reports the failure.
      const HANDLE connectorEvent = mConnector->GetSelectedEventHandle();
      if (connectorEvent) {
        ::SetEvent(connectorEvent);
      }
      return;
    }

    if (static_cast<std::uint32_t>(sent) < mSendBufferSize) {
      std::memmove(mSendBuffer, mSendBuffer + sent, mSendBufferSize - static_cast<std::uint32_t>(sent));
    }
    mSendBufferSize -= static_cast<std::uint32_t>(sent);
  }
}
