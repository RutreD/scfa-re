// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see ConsoleTrailSeal.h).
#include "moho/console/ConsoleTrailSeal.h"

#include <cstdlib>
#include <cstring>
#include <memory>

#include "monocypher.h"

namespace moho::console_trail
{
  namespace
  {
    constexpr std::uint32_t kArgonBlocks = 16384u; // 16 MiB of 1 KiB blocks.
    constexpr std::uint32_t kArgonPasses = 2u;
    constexpr std::uint8_t kArgonSalt[16] =
      {'s', 'c', 'f', 'a', '-', 't', 'r', 'a', 'i', 'l', '-', '6', '6', '6', '6', '!'};
    constexpr char kTextDomain[] = "scfa trail text";
    constexpr char kClaimDomain[] = "scfa trail claim";
    constexpr char kClaimAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    constexpr char kPartSeparator = '\x1e';

    using SubKey = std::array<std::uint8_t, 32>;

    /**
     * A key for one purpose and step, keyed by the line's secret.
     */
    [[nodiscard]] SubKey DeriveSubKey(
      const LineSecret& secret,
      const char* const domain,
      const std::uint8_t step
    )
    {
      std::uint8_t message[32]{};
      const std::size_t domainSize = std::strlen(domain);
      std::memcpy(message, domain, domainSize);
      message[domainSize] = step;
      SubKey key{};
      crypto_blake2b_keyed(key.data(), key.size(), secret.data(), secret.size(), message, domainSize + 1u);
      return key;
    }

    void PutTextAd(
      std::uint8_t (&ad)[sizeof(kTextDomain)],
      const std::uint8_t step
    )
    {
      std::memcpy(ad, kTextDomain, sizeof(kTextDomain) - 1u);
      ad[sizeof(kTextDomain) - 1u] = step;
    }
  } // namespace

  std::string NormalizeLine(
    const std::string_view line,
    std::int32_t& uid
  )
  {
    uid = -1;
    std::string_view rest = line;
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t')) {
      rest.remove_suffix(1);
    }

    // A trailing "@123" word names the player (the console cuts a line at '#').
    const std::size_t at = rest.rfind('@');
    if (at != std::string_view::npos && at + 1u < rest.size()) {
      std::int64_t value = 0;
      bool digits = true;
      for (std::size_t i = at + 1u; i < rest.size(); ++i) {
        const char c = rest[i];
        if (c < '0' || c > '9' || value > 0x7fffffffLL / 10) {
          digits = false;
          break;
        }
        value = value * 10 + (c - '0');
      }
      if (digits && value > 0 && value <= 0x7fffffffLL) {
        uid = static_cast<std::int32_t>(value);
        rest = rest.substr(0, at);
      }
    }

    std::string normalized;
    normalized.reserve(rest.size());
    for (const char c : rest) {
      if (c >= 'A' && c <= 'Z') {
        normalized.push_back(static_cast<char>(c - 'A' + 'a'));
      } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        normalized.push_back(c);
      }
    }
    return normalized;
  }

  bool DeriveLineSecret(
    const std::string_view normalized,
    LineSecret& out
  )
  {
    // malloc, not nothrow new: clang 18 (Linux, -O1 and up) folded the nothrow-new version to "return false".
    const std::unique_ptr<void, decltype(&std::free)> work(std::malloc(kArgonBlocks * 1024u), &std::free);
    if (work == nullptr) {
      return false;
    }

    const crypto_argon2_config config{CRYPTO_ARGON2_ID, kArgonBlocks, kArgonPasses, 1u};
    const crypto_argon2_inputs inputs{
      reinterpret_cast<const std::uint8_t*>(normalized.data()),
      kArgonSalt,
      static_cast<std::uint32_t>(normalized.size()),
      sizeof(kArgonSalt)
    };
    crypto_argon2(
      out.data(), static_cast<std::uint32_t>(out.size()), work.get(), config, inputs, crypto_argon2_no_extras
    );
    crypto_wipe(work.get(), kArgonBlocks * 1024u);
    return true;
  }

  std::vector<std::uint8_t> SealText(
    const LineSecret& secret,
    const std::uint8_t step,
    const SealNonce& nonce,
    const std::string_view text,
    SealMac& mac
  )
  {
    SubKey key = DeriveSubKey(secret, kTextDomain, step);
    std::uint8_t ad[sizeof(kTextDomain)]{};
    PutTextAd(ad, step);
    std::vector<std::uint8_t> cipher(text.size());
    crypto_aead_lock(
      cipher.data(),
      mac.data(),
      key.data(),
      nonce.data(),
      ad,
      sizeof(ad),
      reinterpret_cast<const std::uint8_t*>(text.data()),
      text.size()
    );
    crypto_wipe(key.data(), key.size());
    return cipher;
  }

  bool OpenText(
    const LineSecret& secret,
    const SealedText& sealed,
    std::string& text
  )
  {
    SubKey key = DeriveSubKey(secret, kTextDomain, sealed.step);
    std::uint8_t ad[sizeof(kTextDomain)]{};
    PutTextAd(ad, sealed.step);
    std::string plain(sealed.size, '\0');
    const int result = crypto_aead_unlock(
      reinterpret_cast<std::uint8_t*>(plain.data()),
      sealed.mac.data(),
      key.data(),
      sealed.nonce.data(),
      ad,
      sizeof(ad),
      sealed.cipher,
      sealed.size
    );
    crypto_wipe(key.data(), key.size());
    if (result != 0) {
      return false;
    }
    text = std::move(plain);
    return true;
  }

  std::string ClaimCode(
    const LineSecret& secret,
    const std::uint8_t step,
    const std::int32_t uid
  )
  {
    SubKey key = DeriveSubKey(secret, kClaimDomain, step);
    std::uint8_t message[sizeof(kClaimDomain) + 4u]{};
    std::memcpy(message, kClaimDomain, sizeof(kClaimDomain) - 1u);
    message[sizeof(kClaimDomain) - 1u] = step;
    const auto value = static_cast<std::uint32_t>(uid);
    for (std::size_t i = 0; i < 4u; ++i) {
      message[sizeof(kClaimDomain) + i] = static_cast<std::uint8_t>(value >> (8u * i));
    }
    std::uint8_t digest[8]{};
    crypto_blake2b_keyed(digest, sizeof(digest), key.data(), key.size(), message, sizeof(message));
    crypto_wipe(key.data(), key.size());

    std::uint64_t bits = 0;
    for (const std::uint8_t byte : digest) {
      bits = (bits << 8u) | byte;
    }
    std::string code;
    for (int i = 0; i < 10; ++i) {
      if (i == 5) {
        code.push_back('-');
      }
      code.push_back(kClaimAlphabet[(bits >> (59 - 5 * i)) & 31u]);
    }
    return code;
  }

  bool ParseStepText(
    const std::string_view text,
    StepText& out
  )
  {
    const std::size_t first = text.find(kPartSeparator);
    if (first == std::string_view::npos) {
      return false;
    }
    std::int64_t open = 0;
    for (std::size_t i = 0; i < first; ++i) {
      if (text[i] < '0' || text[i] > '9') {
        return false;
      }
      open = open * 10 + (text[i] - '0');
    }
    const std::size_t second = text.find(kPartSeparator, first + 1u);
    const std::size_t third = second == std::string_view::npos ? second : text.find(kPartSeparator, second + 1u);
    if (third == std::string_view::npos) {
      return false;
    }
    out.openUnix = open;
    out.beforeOpen.assign(text.substr(first + 1u, second - first - 1u));
    out.withUid.assign(text.substr(second + 1u, third - second - 1u));
    out.withoutUid.assign(text.substr(third + 1u));
    return true;
  }

  void ReplaceToken(
    std::string& text,
    const std::string_view token,
    const std::string_view value
  )
  {
    if (token.empty()) {
      return;
    }
    for (std::size_t at = text.find(token); at != std::string::npos; at = text.find(token, at + value.size())) {
      text.replace(at, token.size(), value);
    }
  }

  void WipeSecret(
    LineSecret& secret
  ) noexcept
  {
    crypto_wipe(secret.data(), secret.size());
  }
} // namespace moho::console_trail
