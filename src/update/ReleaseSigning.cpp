// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the release key's signature and its check
// (ReleaseSigning.h).

#include "update/ReleaseSigning.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "monocypher-ed25519.h"
#include "monocypher.h"

namespace moho
{
  namespace
  {
    /**
     * The bytes of the PEM block labelled `label` (base64 between its BEGIN and END lines), or why there is none.
     */
    std::expected<std::string, std::string> PemBlock(
      const std::string_view text,
      const std::string_view label
    )
    {
      const std::string begin = "-----BEGIN " + std::string(label) + "-----";
      const std::string end = "-----END " + std::string(label) + "-----";
      const std::size_t from = text.find(begin);
      const std::size_t to = from == std::string_view::npos ? from : text.find(end, from + begin.size());
      if (to == std::string_view::npos) {
        return std::unexpected("no " + std::string(label) + " PEM block in the key");
      }
      std::string out;
      std::uint32_t bits = 0;
      int count = 0;
      for (const char c : text.substr(from + begin.size(), to - from - begin.size())) {
        int value = -1;
        if (c >= 'A' && c <= 'Z') {
          value = c - 'A';
        } else if (c >= 'a' && c <= 'z') {
          value = c - 'a' + 26;
        } else if (c >= '0' && c <= '9') {
          value = c - '0' + 52;
        } else if (c == '+') {
          value = 62;
        } else if (c == '/') {
          value = 63;
        } else if (c == '=' || std::isspace(static_cast<unsigned char>(c)) != 0) {
          continue;
        } else {
          return std::unexpected(std::string("the key's PEM block isn't base64"));
        }
        bits = (bits << 6) | static_cast<std::uint32_t>(value);
        count += 6;
        if (count >= 8) {
          count -= 8;
          out.push_back(static_cast<char>((bits >> count) & 0xff));
        }
      }
      return out;
    }

    /**
     * The 32 bytes after `prefix` when `der` is `prefix` and 32 bytes (RFC 8410's fixed encodings).
     */
    std::expected<Ed25519Key, std::string> AfterPrefix(
      const std::string& der,
      const std::string_view prefix,
      const char* const what
    )
    {
      if (der.size() != prefix.size() + 32 || der.compare(0, prefix.size(), prefix) != 0) {
        return std::unexpected("the key isn't an Ed25519 " + std::string(what));
      }
      Ed25519Key key{};
      std::memcpy(key.data(), der.data() + prefix.size(), key.size());
      return key;
    }
  } // namespace

  bool VerifyEd25519(
    const Ed25519Key& key,
    const std::string_view data,
    const std::string_view signature
  ) noexcept
  {
    if (signature.size() != 64) {
      return false;
    }
    return crypto_ed25519_check(
             reinterpret_cast<const std::uint8_t*>(signature.data()),
             key.data(),
             reinterpret_cast<const std::uint8_t*>(data.data()),
             data.size()
           ) == 0;
  }

  bool VerifyReleaseSignature(
    const std::string_view data,
    const std::string_view signature
  ) noexcept
  {
    return VerifyEd25519(kReleaseSigningKey, data, signature);
  }

  Ed25519Key Ed25519PublicKey(
    const Ed25519Key& seed
  ) noexcept
  {
    Ed25519Key copy = seed; // the key pair call wipes the seed it is given
    std::uint8_t secret[64];
    Ed25519Key key{};
    crypto_ed25519_key_pair(secret, key.data(), copy.data());
    crypto_wipe(secret, sizeof secret);
    return key;
  }

  std::string SignEd25519(
    const Ed25519Key& seed,
    const std::string_view data
  )
  {
    Ed25519Key copy = seed;
    std::uint8_t secret[64];
    Ed25519Key key{};
    crypto_ed25519_key_pair(secret, key.data(), copy.data());
    std::string signature(64, '\0');
    crypto_ed25519_sign(
      reinterpret_cast<std::uint8_t*>(signature.data()),
      secret,
      reinterpret_cast<const std::uint8_t*>(data.data()),
      data.size()
    );
    crypto_wipe(secret, sizeof secret);
    return signature;
  }

  std::expected<Ed25519Key, std::string> ParseEd25519PrivateKeyPem(
    const std::string_view text
  )
  {
    // OneAsymmetricKey (RFC 5958, RFC 8410): SEQUENCE { version 0 or 1, AlgorithmIdentifier { id-Ed25519 },
    // OCTET STRING { OCTET STRING seed }, [0] attributes and [1] public key, both optional and only in version 1 }.
    // `openssl genpkey -algorithm ed25519` writes version 0 with nothing after the seed; other tools write version 1
    // with the public key. The fields after the seed aren't read: the signing tool compares the seed's public half
    // with the release key itself.
    static constexpr char kAfterVersion[] = "\x30\x05\x06\x03\x2b\x65\x70\x04\x22\x04\x20";
    const auto der = PemBlock(text, "PRIVATE KEY");
    if (!der) {
      return std::unexpected(der.error());
    }
    const std::string& d = *der;
    const auto byte = [&d](const std::size_t i) {
      return i < d.size() ? static_cast<unsigned char>(d[i]) : 0x100u;
    };
    const auto refuse = [] {
      return std::unexpected<std::string>("the key isn't an Ed25519 private key");
    };
    std::size_t at = 2;
    std::size_t length = byte(1);
    if (length == 0x81) { // a length of 128 to 255 bytes
      length = byte(2);
      at = 3;
    } else if (length >= 0x80) {
      return refuse();
    }
    if (byte(0) != 0x30 || at + length != d.size() || byte(at) != 0x02 || byte(at + 1) != 0x01) {
      return refuse();
    }
    const unsigned version = byte(at + 2);
    at += 3;
    constexpr std::size_t kAfterVersionSize = sizeof kAfterVersion - 1;
    if (
      version > 1 || d.size() < at + kAfterVersionSize + 32 ||
      d.compare(at, kAfterVersionSize, kAfterVersion, kAfterVersionSize) != 0
    ) {
      return refuse();
    }
    at += kAfterVersionSize;
    Ed25519Key seed{};
    std::memcpy(seed.data(), d.data() + at, seed.size());
    at += seed.size();
    // What may follow the seed: nothing in version 0; [0] attributes (0xa0) or [1] public key (0x81) in version 1.
    if (at != d.size() && (version == 0 || (byte(at) != 0xa0 && byte(at) != 0x81))) {
      return refuse();
    }
    return seed;
  }

  std::expected<Ed25519Key, std::string> ParseEd25519PublicKeyPem(
    const std::string_view text
  )
  {
    // SubjectPublicKeyInfo { AlgorithmIdentifier { id-Ed25519 }, BIT STRING { key } }.
    static constexpr char kPrefix[] = "\x30\x2a\x30\x05\x06\x03\x2b\x65\x70\x03\x21\x00";
    const auto der = PemBlock(text, "PUBLIC KEY");
    if (!der) {
      return std::unexpected(der.error());
    }
    return AfterPrefix(*der, std::string_view(kPrefix, sizeof kPrefix - 1), "public key");
  }

  std::expected<scfa::online::JsonNode, std::string> CheckReleaseManifest(
    const std::string_view text,
    const std::string_view signature,
    const Ed25519Key& key
  )
  {
    if (!VerifyEd25519(key, text, signature)) {
      return std::unexpected(std::string("release.json isn't signed by this project's release key"));
    }
    auto manifest = scfa::online::ParseJson(std::string(text));
    if (!manifest) {
      return std::unexpected("release.json: " + manifest.error());
    }
    if (const double schema = manifest->Number("schema"); schema != 1.0) {
      return std::unexpected(
        "release.json is of schema " + std::to_string(static_cast<int>(schema)) + ", which this program doesn't read"
      );
    }
    return manifest;
  }

  std::expected<std::string, std::string> ReleaseManifestSha256(
    const scfa::online::JsonNode& manifest,
    const std::string& name
  )
  {
    const scfa::online::JsonNode* const files = manifest.Get("files");
    const scfa::online::JsonNode* const entry = files != nullptr ? files->Get(name) : nullptr;
    std::string sha = entry != nullptr ? entry->String("sha256") : std::string();
    if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
      return std::unexpected("release.json doesn't list " + name);
    }
    std::ranges::transform(sha, sha.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return sha;
  }
} // namespace moho
