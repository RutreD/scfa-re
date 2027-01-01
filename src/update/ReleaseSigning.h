// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the key that signs this engine's releases, the signing and the check of a
// release's release.json against it, in one place for the game, scfa-re-setup and the release workflow's signing
// tool (issue #648).
//
// The release workflow writes release.json (tools/release/check/Manifest.h: the release's files with their
// SHA-256, and the FAF game versions it was tested on) and signs it with the project's Ed25519 key
// (tools/release-sign), publishing the 64-byte signature as release.json.sig. The game's updater
// (moho/app/LauncherUpdates.cpp) and scfa-re-setup (tools/setup) install a release by themselves only when that
// signature checks against kReleaseSigningKey, so a file someone else put on the release page never runs.
// tools/release/release-signing.pub.pem is the same key as a PEM file; tests/update checks that the two agree.

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "online/Json.h"

namespace moho
{
  using Ed25519Key = std::array<std::uint8_t, 32>;

  /**
   * The release signing key's public half (Ed25519, SHA-512).
   */
  inline constexpr Ed25519Key kReleaseSigningKey = {
    0x1b, 0x07, 0xb6, 0xdd, 0x80, 0xf0, 0xea, 0x08, 0x36, 0x7d, 0xd5, 0x95, 0xf6, 0x1a, 0x64, 0x39,
    0xb6, 0x92, 0xc2, 0xe7, 0x08, 0x69, 0xb5, 0x51, 0xe8, 0x83, 0x30, 0x90, 0x67, 0x44, 0x3f, 0x3c,
  };

  /**
   * Whether `signature` (64 bytes) is `key`'s signature of `data`.
   */
  [[nodiscard]] bool VerifyEd25519(const Ed25519Key& key, std::string_view data, std::string_view signature) noexcept;

  /**
   * Whether `signature` (64 bytes) is the release key's signature of `data`.
   */
  [[nodiscard]] bool VerifyReleaseSignature(std::string_view data, std::string_view signature) noexcept;

  /**
   * The public half of the key made from `seed` (an Ed25519 private key's 32 bytes).
   */
  [[nodiscard]] Ed25519Key Ed25519PublicKey(const Ed25519Key& seed) noexcept;

  /**
   * The 64-byte signature of `data` by the key made from `seed`.
   */
  [[nodiscard]] std::string SignEd25519(const Ed25519Key& seed, std::string_view data);

  /**
   * The seed of a PKCS #8 PEM Ed25519 private key (RFC 8410), as `openssl genpkey -algorithm ed25519` writes it, or why
   * the text isn't one.
   */
  [[nodiscard]] std::expected<Ed25519Key, std::string> ParseEd25519PrivateKeyPem(std::string_view text);

  /**
   * The key of a PEM Ed25519 public key (SubjectPublicKeyInfo, RFC 8410), or why the text isn't one.
   */
  [[nodiscard]] std::expected<Ed25519Key, std::string> ParseEd25519PublicKeyPem(std::string_view text);

  /**
   * A release's release.json, checked: `signature` is `key`'s signature of `text` (the release key unless a test gives
   * its own), the text is JSON, and of schema 1. The error says which failed.
   */
  [[nodiscard]] std::expected<scfa::online::JsonNode, std::string>
  CheckReleaseManifest(std::string_view text, std::string_view signature, const Ed25519Key& key = kReleaseSigningKey);

  /**
   * The SHA-256 (64 lowercase hex digits) release.json lists for the file `name`, or why it lists none.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  ReleaseManifestSha256(const scfa::online::JsonNode& manifest, const std::string& name);
} // namespace moho
