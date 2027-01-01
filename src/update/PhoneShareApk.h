// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: signed release verification and cache revalidation for the Android APK served by
// Share to phone (src/moho/app/LauncherPhoneShare.cpp, docs/playing/PHONE_SHARE.md).
#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "online/Json.h"
#include "update/ReleaseSigning.h"
#include "update/ResumableDownload.h"

namespace scfa::update
{
  /**
   * One GitHub release that carries an APK, a signed release.json, and its release.json.sig.
   */
  struct ApkReleaseAsset
  {
    std::string tag;
    std::string manifestUrl;
    std::string signatureUrl;
    std::vector<std::pair<std::string, std::string>> apks; ///< (asset name, browser_download_url)
  };

  /**
   * A release.json verified against the project's Ed25519 release signing key for an Android APK.
   */
  struct VerifiedApkRelease
  {
    std::string tag;
    std::string name;
    std::string sha256; ///< lowercase 64-hex SHA-256 of the APK
    std::string manifestText;
    std::string signature;
  };

  /**
   * A cached APK whose companion release.json, signature, tag.txt and SHA-256 all checked out.
   */
  struct VerifiedCachedApk
  {
    std::string tag;
    std::string name;
    std::filesystem::path path;
    std::string sha256;
  };

  /**
   * Picks the newest non-draft release in GitHub's releases array that has release.json, release.json.sig and at least
   * one .apk asset, all passing `allowedUrl` (moho::AllowedReleaseUrl by default). Nightly/prerelease builds are
   * skipped unless `allowNightly` is true (matching updates.lua).
   */
  [[nodiscard]] std::optional<ApkReleaseAsset> PickApkReleaseAsset(
    const scfa::online::JsonNode& releases,
    const std::function<bool(std::string_view)>& allowedUrl = {},
    bool allowNightly = false
  );

  /**
   * Checks `manifestText` and `signature` with moho::CheckReleaseManifest, confirms `tag` matches `expectedTag` (when
   * non-empty), and extracts the `android-arm64` package entry and its SHA-256.
   */
  [[nodiscard]] std::expected<VerifiedApkRelease, std::string> VerifyApkRelease(
    std::string_view manifestText,
    std::string_view signature,
    std::string_view expectedTag,
    const moho::Ed25519Key& key = moho::kReleaseSigningKey
  );

  /**
   * Verifies the cached APK in `cacheFolder`: reads tag.txt, release.json and release.json.sig, verifies the manifest
   * signature and tag agreement (and `expectedTag` when non-empty), and checks the APK file's SHA-256.
   */
  [[nodiscard]] std::expected<VerifiedCachedApk, std::string> VerifyCachedApk(
    const std::filesystem::path& cacheFolder,
    std::string_view expectedTag = {},
    const moho::Ed25519Key& key = moho::kReleaseSigningKey
  );

  /**
   * Writes release.json, release.json.sig and tag.txt atomically and deletes older .apk files in `cacheFolder`.
   */
  [[nodiscard]] std::expected<void, std::string>
  SaveCachedApkMetadata(const std::filesystem::path& cacheFolder, const VerifiedApkRelease& release);

  /**
   * Fetches release.json and release.json.sig for `asset`, verifies the manifest and Android package entry, downloads
   * the matching APK via DownloadChecked (no unchecked fallback), and saves the signed metadata on success.
   */
  [[nodiscard]] std::expected<VerifiedCachedApk, std::string> FetchAndVerifyApk(
    const ApkReleaseAsset& asset,
    const std::filesystem::path& cacheFolder,
    const moho::DownloadWatch& watch,
    const moho::Ed25519Key& key = moho::kReleaseSigningKey,
    const moho::DownloadPolicy& policy = {},
    const std::function<void(const std::string&)>& onName = {}
  );
} // namespace scfa::update
