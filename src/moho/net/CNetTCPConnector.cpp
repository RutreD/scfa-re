// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CNetTCPConnector.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>

#include "CMessageStream.h"
#include "CNetTCPConnection.h"
#include "Common.h"
#include "MatchLobbyMsg.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/WeakPtr.h"

using namespace moho;

namespace
{
  /**
   * Added in our engine implementation: NET_TCPConnectorOpen's count.
   */
  std::atomic<int> gOpenConnectors{0};
} // namespace

bool moho::NET_TCPConnectorOpen() noexcept
{
  return gOpenConnectors.load() > 0;
}

namespace moho
{
  /**
   * An accepted socket that has not yet said which port its peer listens on.
   * It buffers the stream until the first message -- the peer's local port --
   * decodes, then hands socket and stream to `CNetTCPConnector::ReadFromStream`.
   */
  struct SPartialConnection : TDatListItem<SPartialConnection, void>
  {
    CNetTCPConnector* mConnector;
    platform::net::Socket mSocket;
    u_long mAddr;
    u_short mPort;
    scfa::PipeStream mStream;
    CMessage mMessage;

    SPartialConnection(
      CNetTCPConnector* connector,
      const platform::net::Socket socket,
      const u_long address,
      const u_short port
    )
      : TDatListItem<SPartialConnection, void>()
      , mConnector(connector)
      , mSocket(socket)
      , mAddr(address)
      , mPort(port)
      , mStream()
      , mMessage()
    {}

    ~SPartialConnection()
    {
      if (mSocket != platform::net::kInvalidSocket) {
        platform::net::CloseSocket(mSocket);
        mSocket = platform::net::kInvalidSocket;
      }
    }

    /**
     * Receives initial stream bytes and hands completed payload to connector.
     */
    void Pull()
    {
      char buffer[kNetTcpIoChunkSize];

      int received = platform::net::Recv(mSocket, buffer, static_cast<int>(sizeof(buffer)));
      while (received >= 0) {
        if (received == 0) {
          scfa::Logf(
            "SPartialConnection<%s:%d>::Pull(): stream has ended.", NET_GetDottedOctetFromUInt32(mAddr).c_str(), mPort
          );
          delete this;
          return;
        }

        char* const writeHead = mStream.mWriteHead;
        const size_t capacity = static_cast<size_t>(mStream.mWriteEnd - writeHead);
        if (static_cast<size_t>(received) > capacity) {
          mStream.VirtWrite(buffer, static_cast<size_t>(received));
        } else {
          // Raw TCP receive blob into the stream buffer.
          std::copy_n(buffer, static_cast<size_t>(received), writeHead);
          mStream.mWriteHead += received;
        }

        if (mMessage.Read(&mStream)) {
          CMessageStream stream{mMessage};
          u_short port = 0;
          stream.Read(&port, sizeof(port));

          mConnector->ReadFromStream(mSocket, mAddr, port, mStream);
          mSocket = platform::net::kInvalidSocket;
          delete this;
          return;
        }

        // A header claiming under 3 bytes never completes; without this the
        // partial would sit on its socket buffering whatever follows.
        if (mMessage.HasInvalidLength()) {
          scfa::Logf(
            "SPartialConnection<%s:%d>::Pull(): corrupt handshake.", NET_GetDottedOctetFromUInt32(mAddr).c_str(), mPort
          );
          delete this;
          return;
        }

        received = platform::net::Recv(mSocket, buffer, static_cast<int>(sizeof(buffer)));
      }

      if (platform::net::LastError() == platform::net::error::kWouldBlock) {
        return;
      }

      scfa::Logf(
        "SPartialConnection<%s:%d>::Pull(): recv() errors: %s",
        NET_GetDottedOctetFromUInt32(mAddr).c_str(),
        mPort,
        NET_GetWinsockErrorString()
      );
      delete this;
    }
  };
} // namespace moho

/**
 * Deletes every connection -- each unlinks itself from `mConnections` as it goes -- and closes the listening socket.
 * `mConnections` unlinks in its destructor.
 */
CNetTCPConnector::~CNetTCPConnector()
{
  while (!mConnections.empty()) {
    SCFA_NONVIRTUAL_DESTROY(delete mConnections.front());
  }

  if (mSocket != platform::net::kInvalidSocket) {
    platform::net::CloseSocket(mSocket);
  }
  --gOpenConnectors;
}

/**
 * Self-destruct helper (equivalent to deleting this connector).
 */
void CNetTCPConnector::Destroy()
{
  delete this;
}

/**
 * Returns TCP protocol tag.
 */
ENetProtocolType CNetTCPConnector::GetProtocol()
{
  return ENetProtocolType::kTcp;
}

/**
 * Returns local listening port.
 */
u_short CNetTCPConnector::GetLocalPort()
{
  sockaddr_in name{};
  platform::net::GetLocalAddress(mSocket, &name);
  return ntohs(name.sin_port);
}

/**
 * Creates an outbound non-blocking TCP connection object.
 */
INetConnection* CNetTCPConnector::Connect(
  const u_long address,
  const u_short port
)
{
  const platform::net::Socket socket = platform::net::OpenSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (socket == platform::net::kInvalidSocket) {
    scfa::Logf(
      "CNetTCPConnector::Connect(%s:%d): socket() errors: %s",
      NET_GetDottedOctetFromUInt32(address).c_str(),
      port,
      NET_GetWinsockErrorString()
    );
    return nullptr;
  }

  if (platform::net::SetNonBlocking(socket) == platform::net::kSocketError) {
    scfa::Logf(
      "CNetTCPConnector::Connect(%s:%d): ioctlsocket(FIONBIO) errors: %s",
      NET_GetDottedOctetFromUInt32(address).c_str(),
      port,
      NET_GetWinsockErrorString()
    );
    platform::net::CloseSocket(socket);
    return nullptr;
  }

  sockaddr_in name{};
  name.sin_family = AF_INET;
  name.sin_port = htons(port);
  name.sin_addr.s_addr = htonl(address);
  if (
    platform::net::Connect(socket, name) == platform::net::kSocketError &&
    platform::net::LastError() != platform::net::error::kWouldBlock
  ) {
    scfa::Logf(
      "CNetTCPConnector::Connect(%s:%d): connect() errors: %s",
      NET_GetDottedOctetFromUInt32(address).c_str(),
      port,
      NET_GetWinsockErrorString()
    );
    platform::net::CloseSocket(socket);
    return nullptr;
  }

  scfa::Logf("CNetTCPConnector::Connect(%s:%d)...", NET_GetDottedOctetFromUInt32(address).c_str(), port);

  return new CNetTCPConnection(this, socket, address, port, kNetStateConnecting);
}

/**
 * Finds next pending remote endpoint awaiting accept.
 */
bool CNetTCPConnector::FindNextAddress(
  u_long& outAddress,
  u_short& outPort
)
{
  for (CNetTCPConnection* const connection : mConnections) {
    if (connection->mState == kNetStatePending) {
      outAddress = connection->GetAddr();
      outPort = connection->GetPort();
      return true;
    }
  }
  return false;
}

/**
 * Accepts endpoint into active connection list or creates placeholder.
 */
INetConnection* CNetTCPConnector::Accept(
  const u_long address,
  const u_short port
)
{
  scfa::Logf("CNetTCPConnector::Accept(%s:%d)", NET_GetDottedOctetFromUInt32(address).c_str(), port);

  for (CNetTCPConnection* const connection : mConnections) {
    if (connection->GetAddr() == address && connection->GetPort() == port && connection->mState == kNetStatePending) {
      connection->mState = kNetStateEstablishing;
      return connection;
    }
  }

  return new CNetTCPConnection(this, platform::net::kInvalidSocket, address, port, kNetStateAnswering);
}

/**
 * Rejects endpoint pending connection.
 */
void CNetTCPConnector::Reject(
  const u_long address,
  const u_short port
)
{
  scfa::Logf("CNetTCPConnector::Reject(%s:%d)", NET_GetDottedOctetFromUInt32(address).c_str(), port);

  for (CNetTCPConnection* const connection : mConnections) {
    if (connection->GetAddr() == address && connection->GetPort() == port && connection->mState == kNetStatePending) {
      connection->ScheduleDestroy();
      return;
    }
  }

  scfa::Warnf(
    "CNetTCPConnector::Reject(%s:%d): No such connection waiting.", NET_GetDottedOctetFromUInt32(address).c_str(), port
  );
}

/**
 * Polls listener/partials/connections and advances TCP handshake/data flow.
 */
void CNetTCPConnector::Pull()
{
  sockaddr_in address{};
  const platform::net::Socket accepted = platform::net::Accept(mSocket, &address);
  if (accepted == platform::net::kInvalidSocket) {
    if (platform::net::LastError() != platform::net::error::kWouldBlock) {
      scfa::Logf("CNetTCPConnector::Pull: accept() errors: %s", NET_GetWinsockErrorString());
    }
  } else {
    const u_long hostAddress = ntohl(address.sin_addr.s_addr);
    const u_short hostPort = ntohs(address.sin_port);
    scfa::Logf(
      "CNetTCPConnector::Pull(): admitted connection from %s:%d",
      NET_GetDottedOctetFromUInt32(hostAddress).c_str(),
      hostPort
    );

    mPartials.push_back(new SPartialConnection(this, accepted, hostAddress, hostPort));
  }

  // A connection's message handlers may destroy this connector (and with it
  // every connection); the weak reference going null is how the loop learns.
  const WeakPtr<CNetTCPConnector> self{this};

  for (SPartialConnection* const partial : mPartials.owners_safe()) {
    partial->Pull();
  }

  for (CNetTCPConnection* const connection : mConnections.owners_safe()) {
    connection->Pull();
    if (self.GetObjectPtr() == nullptr) {
      return;
    }
  }
}

/**
 * Flushes all TCP connection outbound queues.
 */
void CNetTCPConnector::Push()
{
  for (auto* current : mConnections.owners_safe()) {
    current->Push();
  }
}

/**
 * Redirects socket network events to supplied event handle.
 */
void CNetTCPConnector::SelectEvent(
  const HANDLE ev
)
{
  platform::net::SelectSocketEvents(mSocket, ev, platform::net::kEventAccept);

  for (CNetTCPConnection* const connection : mConnections) {
    platform::net::SelectSocketEvents(
      connection->mSocket, ev, platform::net::kEventRead | platform::net::kEventConnect | platform::net::kEventClose
    );
  }
}

/**
 * Returns currently selected socket-event handle for this connector.
 */
HANDLE CNetTCPConnector::GetSelectedEventHandle() const noexcept
{
  return mHandle;
}

/**
 * Returns empty stamp snapshot for legacy TCP path.
 */
SSendStampWindow CNetTCPConnector::SnapshotSendStamps(
  const int32_t /*since*/
)
{
  return SSendStampWindow{0, 0};
}

/**
 * Initializes TCP connector around already-open listening socket.
 */
CNetTCPConnector::CNetTCPConnector(
  const platform::net::Socket socket
) noexcept
  : INetConnector()
  , WeakObject()
  , mSocket(socket)
  , mConnections()
  , mPartials()
  , mHandle(nullptr)
{
  ++gOpenConnectors;
}

/**
 * Takes over a partial connection's socket and buffered stream: an answering connection for the same endpoint adopts
 * the socket and starts establishing, otherwise a new pending connection is made for it.
 */
void CNetTCPConnector::ReadFromStream(
  const platform::net::Socket socket,
  const u_long address,
  const u_short port,
  scfa::PipeStream& stream
)
{
  CNetTCPConnection* connection = nullptr;
  for (CNetTCPConnection* const current : mConnections) {
    if (current->GetAddr() == address && current->GetPort() == port && current->mState == kNetStateAnswering) {
      connection = current;
      connection->AdoptSocketAndSetEstablishing(socket);
      break;
    }
  }

  if (!connection) {
    connection = new CNetTCPConnection(this, socket, address, port, kNetStatePending);
  }

  CMessage connMade{EMatchLobbyMsg::LOBMSG_ConnMade};
  connection->mInputStream.Write(connMade.mBuff);

  stream.Close(scfa::Stream::ModeSend);
  char buffer[kNetTcpIoChunkSize];
  while (!stream.Empty()) {
    const size_t count = stream.Read(buffer, sizeof(buffer));
    connection->mInputStream.Write(buffer, count);
  }
}
