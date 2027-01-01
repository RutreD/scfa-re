// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/net/Stun.h"

#include <algorithm>
#include <cstdio>

#include "remote/net/Handshake.h"

// Added in our engine implementation: see Stun.h.

namespace scfa::remote::net
{
  namespace
  {
    constexpr std::uint32_t kMagicCookie = 0x2112A442u;
    constexpr std::uint16_t kBindingRequest = 0x0001u;
    constexpr std::uint16_t kBindingSuccess = 0x0101u;
    constexpr std::uint16_t kMappedAddress = 0x0001u;
    constexpr std::uint16_t kXorMappedAddress = 0x0020u;
    constexpr std::uint16_t kXorMappedAddressOld = 0x8020u; // before RFC 5389 took 0x0020; some servers still send it
    constexpr std::size_t kHeader = 20;

    [[nodiscard]] std::uint16_t Read16(
      const std::span<const std::uint8_t> bytes,
      const std::size_t at
    )
    {
      return static_cast<std::uint16_t>((bytes[at] << 8u) | bytes[at + 1]);
    }

    [[nodiscard]] std::uint32_t Read32(
      const std::span<const std::uint8_t> bytes,
      const std::size_t at
    )
    {
      return (static_cast<std::uint32_t>(bytes[at]) << 24u) | (static_cast<std::uint32_t>(bytes[at + 1]) << 16u) |
        (static_cast<std::uint32_t>(bytes[at + 2]) << 8u) | bytes[at + 3];
    }

    /**
     * An address attribute's value; `xorred` undoes the XOR with the cookie (and the transaction id for IPv6).
     */
    [[nodiscard]] std::optional<SStunMapped> ReadAddress(
      const std::span<const std::uint8_t> value,
      const bool xorred,
      const StunTransactionId& id
    )
    {
      if (value.size() < 8) {
        return std::nullopt;
      }
      const std::uint8_t family = value[1];
      SStunMapped out;
      out.port = Read16(value, 2);
      if (xorred) {
        out.port = static_cast<std::uint16_t>(out.port ^ (kMagicCookie >> 16u));
      }
      if (family == 0x01u) {
        std::uint32_t ip = Read32(value, 4);
        if (xorred) {
          ip ^= kMagicCookie;
        }
        char text[16];
        std::snprintf(
          text, sizeof(text), "%u.%u.%u.%u", (ip >> 24u) & 0xFFu, (ip >> 16u) & 0xFFu, (ip >> 8u) & 0xFFu, ip & 0xFFu
        );
        out.host = text;
        return out;
      }
      if (family == 0x02u && value.size() >= 20) {
        IpAddress ip{};
        for (std::size_t i = 0; i < 16; ++i) {
          std::uint8_t mask = 0;
          if (xorred) {
            mask = i < 4 ? static_cast<std::uint8_t>(kMagicCookie >> (24u - 8u * i)) : id[i - 4];
          }
          ip[i] = static_cast<std::uint8_t>(value[4 + i] ^ mask);
        }
        out.host = AddressText(ip);
        return out;
      }
      return std::nullopt;
    }
  } // namespace

  std::vector<std::uint8_t> StunBindingRequest(
    const StunTransactionId& id
  )
  {
    std::vector<std::uint8_t> out(kHeader, 0u);
    out[0] = static_cast<std::uint8_t>(kBindingRequest >> 8u);
    out[1] = static_cast<std::uint8_t>(kBindingRequest & 0xFFu);
    // out[2..3]: no attributes
    for (std::size_t i = 0; i < 4; ++i) {
      out[4 + i] = static_cast<std::uint8_t>(kMagicCookie >> (24u - 8u * i));
    }
    std::copy(id.begin(), id.end(), out.begin() + 8);
    return out;
  }

  std::optional<SStunMapped> ParseStunBindingResponse(
    const std::span<const std::uint8_t> datagram,
    const StunTransactionId& id
  )
  {
    if (datagram.size() < kHeader || Read16(datagram, 0) != kBindingSuccess || Read32(datagram, 4) != kMagicCookie) {
      return std::nullopt;
    }
    if (!std::equal(id.begin(), id.end(), datagram.begin() + 8)) {
      return std::nullopt;
    }
    const std::size_t length = Read16(datagram, 2);
    if (length % 4u != 0u || kHeader + length > datagram.size()) {
      return std::nullopt;
    }
    std::optional<SStunMapped> plain;
    std::size_t at = kHeader;
    const std::size_t end = kHeader + length;
    while (at + 4 <= end) {
      const std::uint16_t type = Read16(datagram, at);
      const std::size_t size = Read16(datagram, at + 2);
      if (at + 4 + size > end) {
        return std::nullopt;
      }
      const auto value = datagram.subspan(at + 4, size);
      if (type == kXorMappedAddress || type == kXorMappedAddressOld) {
        if (auto mapped = ReadAddress(value, true, id)) {
          return mapped;
        }
      } else if (type == kMappedAddress && !plain) {
        plain = ReadAddress(value, false, id);
      }
      at += 4 + ((size + 3u) & ~std::size_t{3});
    }
    return plain;
  }

  void CStunProbe::SetServers(
    const std::vector<SEndpoint>& servers
  )
  {
    std::vector<SServer> next;
    for (const SEndpoint& at : servers) {
      if (next.size() == kMostServers) {
        break;
      }
      if (std::ranges::find(next, at, &SServer::at) != next.end()) {
        continue;
      }
      if (const auto known = std::ranges::find(mServers, at, &SServer::at); known != mServers.end()) {
        next.push_back(*known);
        continue;
      }
      SServer server;
      server.at = at;
      // Without a random id an answer could be forged: such a server isn't asked.
      if (FillRandom(server.id.data(), server.id.size())) {
        next.push_back(server);
      }
    }
    mServers = std::move(next);
  }

  void CStunProbe::Poll(
    const std::uint64_t nowUs,
    const Send& send
  )
  {
    for (SServer& server : mServers) {
      if (nowUs < server.nextUs) {
        continue;
      }
      send(StunBindingRequest(server.id), server.at);
      ++server.tries;
      server.nextUs = nowUs + (server.tries < kQuickTries ? kRetryUs : kAgainUs);
    }
  }

  bool CStunProbe::Take(
    const std::uint8_t* const data,
    const std::size_t size,
    const SEndpoint& from,
    const std::uint64_t nowUs
  )
  {
    const auto server = std::ranges::find(mServers, from, &SServer::at);
    if (server == mServers.end()) {
      return false;
    }
    const auto mapped = ParseStunBindingResponse(std::span<const std::uint8_t>(data, size), server->id);
    IpAddress address{};
    if (!mapped || !ParseAddress(mapped->host, address) || mapped->port == 0u) {
      return false;
    }
    server->outside = SEndpoint(address, mapped->port);
    server->tries = 0;
    server->nextUs = nowUs + kAgainUs;
    return true;
  }

  std::vector<CStunProbe::SAnswer> CStunProbe::Answers() const
  {
    std::vector<SAnswer> answers;
    for (const SServer& server : mServers) {
      if (server.outside) {
        answers.push_back({server.at, *server.outside});
      }
    }
    return answers;
  }
} // namespace scfa::remote::net
