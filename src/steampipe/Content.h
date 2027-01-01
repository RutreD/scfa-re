// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355): what Steam's content servers send. A depot (one part of a game) has
// a manifest that lists its files, and each file is made of chunks of up to 1 MB, encrypted with the depot's key,
// compressed, and named by the SHA-1 of what they unpack to.

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::steam
{
  using Sha1 = std::array<std::uint8_t, 20>;
  using DepotKey = std::array<std::uint8_t, 32>;

  /**
   * The largest chunk accepted, packed or not; Steam's are 1 MB.
   */
  inline constexpr std::uint32_t kMostChunk = 16U << 20;

  struct ManifestChunk
  {
    Sha1 sha{};
    std::uint64_t offset = 0;
    std::uint32_t size = 0;   ///< in the file
    std::uint32_t packed = 0; ///< as the server sends it
  };

  struct ManifestFile
  {
    std::string path; ///< '/'-separated
    std::uint64_t size = 0;
    bool plain = true; ///< a file with data: not a folder and not a link
    std::vector<ManifestChunk> chunks;
  };

  struct Manifest
  {
    std::uint32_t depot = 0;
    std::uint64_t id = 0;
    std::vector<ManifestFile> files;
  };

  [[nodiscard]] Sha1 Sha1Of(std::string_view bytes);
  /**
   * `bytes` as lowercase hex.
   */
  [[nodiscard]] std::string Hex(std::string_view bytes);
  [[nodiscard]] std::string Hex(const Sha1& sha);

  /**
   * A manifest as a content server sends it (a zip of one file) or as unpacked, its file names opened with the depot's
   * `key` when they are encrypted. Each file's chunks lie inside it; anything else is an error.
   */
  [[nodiscard]] std::expected<Manifest, std::string> ReadManifest(const std::string& bytes, const DepotKey& key);

  /**
   * Whether `path` stays below the folder it is written to on every system: no root, drive, "..", empty part, or
   * character that Windows gives another meaning.
   */
  [[nodiscard]] bool IsSafePath(std::string_view path);

  /**
   * A chunk's bytes from what the server sent; the error when they aren't the ones `chunk` names.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  OpenChunk(std::string_view sent, const DepotKey& key, const ManifestChunk& chunk);

  /**
   * What Steam encrypts with a key: the first 16 bytes hold the start value, AES-256 in ECB; the rest AES-256-CBC.
   */
  [[nodiscard]] std::expected<std::string, std::string> Decrypt(std::string_view sealed, const DepotKey& key);
} // namespace scfa::steam
