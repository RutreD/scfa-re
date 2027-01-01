// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CNetTCPServerImpl.h"

#include <new>

#include "CNetTCPBuf.h"
#include "Common.h"
#include "scfa/core/utils/Logging.h"

using namespace moho;

/**
 * Closes active listening socket and tears down server object.
 */
CNetTCPServerImpl::~CNetTCPServerImpl()
{
  if (mSocket != platform::net::kInvalidSocket) {
    platform::net::CloseSocket(mSocket);
    mSocket = platform::net::kInvalidSocket;
  }
}

/**
 * Returns listening socket's local port.
 */
u_short CNetTCPServerImpl::GetLocalPort()
{
  sockaddr_in name{};
  platform::net::GetLocalAddress(mSocket, &name);
  return ntohs(name.sin_port);
}

/**
 * Accepts next inbound client and wraps it into CNetTCPBuf.
 */
INetTCPSocket* CNetTCPServerImpl::Accept()
{
  sockaddr_in addr{};
  const platform::net::Socket acceptedSocket = platform::net::Accept(mSocket, &addr);
  if (acceptedSocket == platform::net::kInvalidSocket) {
    scfa::Logf("CNetTCPServerImpl::Accept(): accept() errors: %s", NET_GetWinsockErrorString());
    return nullptr;
  }

  return platform::net::SocketOwner(acceptedSocket).GiveTo<CNetTCPBuf>();
}

/**
 * Closes listening socket and marks it invalid.
 */
void CNetTCPServerImpl::CloseSocket()
{
  if (mSocket != platform::net::kInvalidSocket) {
    platform::net::CloseSocket(mSocket);
    mSocket = platform::net::kInvalidSocket;
  }
}

/**
 * Initializes CNetTCPServerImpl around already-open listening socket.
 */
CNetTCPServerImpl::CNetTCPServerImpl(
  const platform::net::Socket socket
) noexcept
  : mSocket(socket)
{}
