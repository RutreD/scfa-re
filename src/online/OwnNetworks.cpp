// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/OwnNetworks.h"

#include <array>
#include <bit>
#include <string>
#include <string_view>

#include "online/link/LinkSocket.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

namespace
{
  std::uint32_t Bits(
    const sockaddr* const address
  )
  {
    return ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
  }

#if SCFA_PLATFORM_WINDOWS
  std::string LowerWideAscii(
    const wchar_t* const text
  )
  {
    if (text == nullptr) {
      return {};
    }
    std::string out;
    for (const wchar_t* p = text; *p != L'\0'; ++p) {
      if (*p >= L'A' && *p <= L'Z') {
        out.push_back(static_cast<char>(*p - L'A' + L'a'));
      } else if (*p < 0x80) {
        out.push_back(static_cast<char>(*p));
      } else {
        out.push_back('?');
      }
    }
    return out;
  }

  bool IsVirtualAdapterName(
    const std::string_view lowerName
  )
  {
    static constexpr auto kTokens = std::to_array<std::string_view>({
      "hyper-v",   "vethernet", "wsl",      "docker",  "virtualbox", "vmware",  "vbox",   "wintun",
      "wireguard", "tailscale", "zerotier", "openvpn", "nordlynx",   "hamachi", "radmin", "tap-windows",
      "km-test",   "virtual",   "vpn",      "tunnel",  "bluetooth",  "teredo",  "isatap", "npcap",
    });
    for (const std::string_view token : kTokens) {
      if (lowerName.contains(token)) {
        return true;
      }
    }
    return false;
  }
#else
  std::string LowerAscii(
    std::string_view text
  )
  {
    std::string out(text);
    for (char& c : out) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
    return out;
  }

  bool IsVirtualAdapterName(
    const std::string_view lowerName
  )
  {
    static constexpr auto kPrefixes = std::to_array<std::string_view>({
      "docker",    "br-", "veth", "virbr",   "vboxnet", "vmnet", "tun", "tap",  "utun", "wg",
      "tailscale", "zt",  "cni",  "flannel", "podman",  "lxc",   "lxd", "awdl", "llw",  "bridge",
    });
    for (const std::string_view prefix : kPrefixes) {
      if (lowerName.starts_with(prefix)) {
        return true;
      }
    }
    return false;
  }
#endif
} // namespace

std::vector<scfa::online::OwnNetwork> scfa::online::OwnNetworks()
{
  std::vector<OwnNetwork> networks;
#if SCFA_PLATFORM_WINDOWS
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buffer;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
    buffer.resize(size);
    result = GetAdaptersAddresses(
      AF_INET,
      GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS,
      nullptr,
      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()),
      &size
    );
  }
  if (result != NO_ERROR) {
    return networks;
  }
  for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter != nullptr;
       adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
      continue;
    }
    const bool virtualType = adapter->IfType != IF_TYPE_ETHERNET_CSMACD && adapter->IfType != IF_TYPE_IEEE80211;
    const bool virtualName = IsVirtualAdapterName(LowerWideAscii(adapter->Description)) ||
      IsVirtualAdapterName(LowerWideAscii(adapter->FriendlyName));
    const bool isVirtual = virtualType || virtualName;
    for (auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
      const sockaddr* const address = unicast->Address.lpSockaddr;
      if (address != nullptr && address->sa_family == AF_INET) {
        networks.push_back(
          {Bits(address), unicast->OnLinkPrefixLength, adapter->FirstGatewayAddress != nullptr, isVirtual}
        );
      }
    }
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) {
    return networks;
  }
  for (const ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next) {
    if (
      entry->ifa_addr == nullptr || entry->ifa_addr->sa_family != AF_INET || (entry->ifa_flags & IFF_UP) == 0 ||
      (entry->ifa_flags & IFF_RUNNING) == 0 || (entry->ifa_flags & IFF_LOOPBACK) != 0
    ) {
      continue;
    }
    const int prefix = entry->ifa_netmask != nullptr ? std::countl_one(Bits(entry->ifa_netmask)) : 0;
    const bool isVirtual = (entry->ifa_flags & IFF_POINTOPOINT) != 0 ||
      (entry->ifa_name != nullptr && IsVirtualAdapterName(LowerAscii(entry->ifa_name)));
    networks.push_back({Bits(entry->ifa_addr), prefix, false, isVirtual});
  }
  freeifaddrs(list);
#endif
  return networks;
}
