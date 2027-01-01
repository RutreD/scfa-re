// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "INetTCPServer.h"

#include <new>

#include "CNetTCPServerImpl.h"
#include "Common.h"
#include "scfa/core/utils/Logging.h"

using namespace moho;

/**
 * Base deleting-destructor entry for TCP server interface.
 */
INetTCPServer::~INetTCPServer() = default;

/**
 * Initializes interface vtable for TCP server instances.
 */
INetTCPServer::INetTCPServer() = default;

/**
 * Creates a listening TCP server socket bound to `hostAddress:port`.
 */
INetTCPServer* moho::NET_CreateTCPServer(
  const u_long hostAddress,
  const u_short port
)
{
  if (!NET_Init()) {
    return nullptr;
  }

  const platform::net::Socket sock = platform::net::OpenSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == platform::net::kInvalidSocket) {
    scfa::Logf("NET_CreateTCPServer(%d): socket() errors: %s", static_cast<int>(port), NET_GetWinsockErrorString());
    return nullptr;
  }

  sockaddr_in name{};
  name.sin_family = AF_INET;
  name.sin_port = htons(port);
  name.sin_addr.s_addr = htonl(hostAddress);

  if (platform::net::Bind(sock, name) == platform::net::kSocketError) {
    scfa::Logf("NET_CreateTCPServer(%d): bind() errors: %s", static_cast<int>(port), NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  if (platform::net::Listen(sock, 5) == platform::net::kSocketError) {
    scfa::Logf("NET_CreateTCPServer(%d): listen() errors: %s", static_cast<int>(port), NET_GetWinsockErrorString());
    platform::net::CloseSocket(sock);
    return nullptr;
  }

  return platform::net::SocketOwner(sock).GiveTo<CNetTCPServerImpl>();
}
