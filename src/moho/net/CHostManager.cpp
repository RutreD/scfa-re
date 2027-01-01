// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CHostManager.h"

#include <cstring>
#if !SCFA_PLATFORM_WINDOWS
#include <winsock2.h> // platform/posix/win32: the BSD socket and resolver calls
#endif

#include "Common.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"

using namespace moho;

namespace
{
  /**
   * Formats one Win32 system message into a reusable wide-buffer lane.
   */
  [[nodiscard]] WCHAR* FormatSystemMessageWide(
    const DWORD messageId
  ) noexcept
  {
    static WCHAR messageFormatBuffer[0x400]{};
    FormatMessageW(
      FORMAT_MESSAGE_MAX_WIDTH_MASK | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr,
      messageId,
      0x400,
      messageFormatBuffer,
      0x400,
      nullptr
    );
    return messageFormatBuffer;
  }
} // namespace

Host::Host(
  const fa::string& name
)
  : TDatListItem<Host, void>{}
  , mName{}
  , mMapNodeBackLink(nullptr)
{
  mName = name;
}

void Host::ResetNameAndUnlink() noexcept
{
  mName.tidy(true, 0);
  auto& node = static_cast<TDatListItem<Host, void>&>(*this);
  node.ListUnlink();
}

void Host::DestroyHeapNode(
  Host* const host
) noexcept
{
  if (host == nullptr) {
    return;
  }

  host->ResetNameAndUnlink();
  delete host;
}

CHostManager::CHostManager() = default;

CHostManager::~CHostManager()
{
  while (!mHostList.empty()) {
    auto* const front = static_cast<Host*>(mHostList.mNext);
    auto it = FindByValue(front);
    if (it != mHosts.end()) {
      Host* const owned = it->second;
      mHosts.erase(it);
      Host::DestroyHeapNode(owned);
      continue;
    }

    Host::DestroyHeapNode(front);
  }

  mHosts.clear();
}

/**
 * Resolves "host[:port]" via getaddrinfo(AF_INET), returning host-order IPv4 and port.
 */
bool moho::NET_GetAddrInfo(
  const char* str,
  const u_short defaultPort,
  const bool isTcp,
  u_long& address,
  u_short& port
)
{
  if (!str) {
    return false;
  }

  NET_Init();

  fa::string nodeName;
  fa::string serviceName;
  const char* const lastColon = std::strrchr(str, ':');

  if (lastColon != nullptr) {
    nodeName.assign(str, static_cast<std::size_t>(lastColon - str));
    serviceName.assign(lastColon + 1, std::strlen(lastColon + 1));
  } else {
    nodeName = fa::string{str};
    serviceName = scfa::STR_Printf("%d", defaultPort);
  }

  ADDRINFOA hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = isTcp ? SOCK_STREAM : SOCK_DGRAM;
  hints.ai_protocol = isTcp ? IPPROTO_TCP : IPPROTO_UDP;

  ADDRINFOA* result = nullptr;
  const int rc = getaddrinfo(nodeName.c_str(), serviceName.c_str(), &hints, &result);
  if (rc != 0 || result == nullptr) {
    char narrowError[0x400]{};
    const wchar_t* const wideError = FormatSystemMessageWide(static_cast<DWORD>(rc));

    if (wideError[0] != L'\0') {
      WideCharToMultiByte(CP_ACP, 0, wideError, -1, narrowError, sizeof(narrowError), nullptr, nullptr);
    }

    scfa::Logf(
      "getaddrinfo(%s,%s) errors: %s [ret=%d]",
      nodeName.c_str(),
      serviceName.c_str(),
      narrowError[0] != '\0' ? narrowError : "UNKNOWN",
      rc
    );

    if (result != nullptr) {
      freeaddrinfo(result);
    }
    return false;
  }

  const auto* const sin = reinterpret_cast<const sockaddr_in*>(result->ai_addr);
  if (sin == nullptr) {
    freeaddrinfo(result);
    return false;
  }

  address = ntohl(sin->sin_addr.s_addr);
  port = htons(sin->sin_port);
  freeaddrinfo(result);
  return true;
}

/**
 * uint32_t Returns cached hostname for host-order IPv4 address and refreshes MRU order. On miss, resolves name, inserts
 * a new cache entry, and evicts LRU entries past cap.
 */
fa::string CHostManager::GetHostName(
  const std::uint32_t host
)
{
  {
    std::lock_guard<std::mutex> lock(mLock);
    const auto it = mHosts.find(host);
    if (it != mHosts.end() && it->second != nullptr) {
      Touch(*it->second);
      return it->second->mName;
    }
  }

  NET_Init();
  const fa::string resolvedName = ResolveHostName(host);
  Host* const pendingHost = new Host(resolvedName);

  std::lock_guard<std::mutex> lock(mLock);
  const auto [it, inserted] = mHosts.emplace(host, pendingHost);

  if (inserted) {
    Host* const insertedHost = it->second;
    insertedHost->mMapNodeBackLink = static_cast<void*>(&(*it));
    Touch(*insertedHost);
    EvictIfNeeded();
    return resolvedName;
  }

  // Match FA behavior: racing duplicate insert deletes pending host and returns
  // the freshly resolved name rather than reloading from the cache entry.
  Host::DestroyHeapNode(pendingHost);
  return resolvedName;
}

fa::string& CHostManager::GetHostName(
  const std::uint32_t host,
  fa::string& out
)
{
  out = GetHostName(host);
  return out;
}

void CHostManager::Touch(
  Host& h
) noexcept
{
  auto& node = static_cast<TDatListItem<Host, void>&>(h);
  node.ListLinkAfter(&mHostList);
}

void CHostManager::EvictIfNeeded() noexcept
{
  while (mHosts.size() > kMaxEntries) {
    if (mHostList.empty()) {
      break;
    }

    auto listIt = mHostList.end();
    --listIt;
    auto* node = listIt.node();
    if (node == static_cast<TDatListItem<Host, void>*>(&mHostList)) {
      break;
    }

    auto* const lru = static_cast<Host*>(node);
    auto mapIt = FindByValue(lru);
    if (mapIt != mHosts.end()) {
      Host* const owned = mapIt->second;
      mHosts.erase(mapIt);
      Host::DestroyHeapNode(owned);
      continue;
    }

    Host::DestroyHeapNode(lru);
  }
}

auto CHostManager::FindByValue(
  const Host* h
) -> CHostManager::HostMap::iterator
{
  for (auto it = mHosts.begin(); it != mHosts.end(); ++it) {
    if (it->second == h) {
      return it;
    }
  }
  return mHosts.end();
}

fa::string CHostManager::ResolveHostName(
  const std::uint32_t host
)
{
  // 240.0.0.0/4 is reserved and has no names; a native link gives each peer an address there
  // (scfa::netlink::EngineAddressFor), and asking DNS for one can take seconds.
  if (host >= 0xF0000000u) {
    return NET_GetDottedOctetFromUInt32(host);
  }

  sockaddr_in sockAddr{};
  sockAddr.sin_family = AF_INET;
  sockAddr.sin_port = htons(0);
  sockAddr.sin_addr.s_addr = htonl(host);

  char nodeBuffer[0x401]{};
  char serviceBuffer[0x20]{};

  const int rc = getnameinfo(
    reinterpret_cast<const sockaddr*>(&sockAddr),
    sizeof(sockAddr),
    nodeBuffer,
    sizeof(nodeBuffer),
    serviceBuffer,
    sizeof(serviceBuffer),
    NI_NUMERICSERV
  );

  if (rc != 0) {
    scfa::Logf("NET_GetHostName: getnameinfo() errors: %s", NET_GetWinsockErrorString());
    return NET_GetDottedOctetFromUInt32(host);
  }

  return fa::string{nodeBuffer};
}
