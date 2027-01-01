// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "INetTCPSocket.h"

#include <new>

#include "CNetTCPBuf.h"
#include "Common.h"
#include "remote/net/TcpSocket.h"
#include "scfa/core/utils/Logging.h"

using namespace moho;

/**
 * Base deleting-destructor entry for TCP stream sockets.
 */
INetTCPSocket::~INetTCPSocket() = default;

/**
 * Initializes stream base and installs INetTCPSocket vtable.
 */
INetTCPSocket::INetTCPSocket() = default;

/**
 * Opens and connects a TCP stream socket to `address:port`.
 */
INetTCPSocket* moho::NET_TCPConnect(
  const u_long address,
  const u_short port
)
{
  if (!NET_Init()) {
    return nullptr;
  }

  const platform::net::Socket sock = platform::net::OpenSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == platform::net::kInvalidSocket) {
    const fa::string hostName = NET_GetDottedOctetFromUInt32(address);
    scfa::Logf(
      "NET_TCPConnect(%s:%d): socket() errors: %s",
      hostName.c_str(),
      static_cast<int>(port),
      NET_GetWinsockErrorString()
    );
    return nullptr;
  }

  sockaddr_in name{};
  name.sin_family = AF_INET;
  name.sin_port = htons(port);
  name.sin_addr.s_addr = htonl(address);

  if (platform::net::Connect(sock, name) == platform::net::kSocketError) {
    const fa::string hostName = NET_GetDottedOctetFromUInt32(address);
    scfa::Logf(
      "NET_TCPConnect(%s:%d): connect() errors: %s",
      hostName.c_str(),
      static_cast<int>(port),
      NET_GetWinsockErrorString()
    );
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  // Added in our engine implementation: a delayed live game sends nothing for minutes (see KeepAlive).
  scfa::remote::net::tcp::KeepAlive(sock);

  return platform::net::SocketOwner(sock).GiveTo<CNetTCPBuf>();
}
