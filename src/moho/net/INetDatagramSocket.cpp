// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "INetDatagramSocket.h"
#include "INetDatagramHandler.h"

#include <new>

#include "CNetDatagramSocketImpl.h"
#include "Common.h"
#include "scfa/core/utils/Logging.h"
using namespace moho;

/**
 * Base constructor lane that installs INetDatagramSocket vtable.
 */
INetDatagramSocket::INetDatagramSocket() = default;

/**
 * Base vtable destructor entry for datagram-socket interface.
 */
INetDatagramSocket::~INetDatagramSocket() = default;

/**
 * Opens/configures non-blocking broadcast UDP socket, binds it to `port`,
 * and returns datagram-socket implementation bound to `handler`.
 */
INetDatagramSocket* moho::NET_OpenDatagramSocket(
  const u_short port,
  INetDatagramHandler* handler
)
{
  if (!NET_Init()) {
    return nullptr;
  }

  const platform::net::Socket sock = platform::net::OpenSocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == platform::net::kInvalidSocket) {
    scfa::Logf("NET_OpenDatagramSocket: socket() errors: %s", NET_GetWinsockErrorString());
    return nullptr;
  }

  {
    const int on = 1; // a BOOL TRUE
    if (platform::net::SetOption(sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) == platform::net::kSocketError) {
      scfa::Logf("NET_OpenDatagramSocket: setsockopt(SO_BROADCAST) errors : %s", NET_GetWinsockErrorString());
      platform::net::CloseSocket(sock);
      return nullptr;
    }
  }

  {
    if (platform::net::SetNonBlocking(sock) == platform::net::kSocketError) {
      scfa::Logf("NET_OpenDatagramSocket: ioctlsocket(FIONBIO) errors: %s", NET_GetWinsockErrorString());
      platform::net::CloseSocket(sock);
      return nullptr;
    }
  }

  sockaddr_in name{};
  name.sin_family = AF_INET;
  name.sin_port = htons(port);
  name.sin_addr.s_addr = NET_TestLocalAddress();
  if (platform::net::Bind(sock, name) == platform::net::kSocketError) {
    scfa::Logf("NET_OpenDatagramSocket: bind() errors: %s", NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  return platform::net::SocketOwner(sock).GiveTo<CNetDatagramSocketImpl>(handler);
}
