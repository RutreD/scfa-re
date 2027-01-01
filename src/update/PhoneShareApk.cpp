// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "update/PhoneShareApk.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>

#include "platform/Http.h"
#include "update/FafGameFiles.h"
#include "update/UpdateRules.h"
#include "update/Utf8Path.h"

namespace scfa::update
{
  namespace
  {
    std::string ToLowerAscii(
      std::string text
    )
    {
      std::ranges::transform(text, text.begin(), [](const unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      return text;
    }

    std::string ReadFileBytes(
      const std::filesystem::path& path
    )
    {
      std::ifstream in(path, std::ios::binary);
      if (!in) {
        return {};
      }
      return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    std::string TrimLineEndings(
      std::string text
    )
    {
      while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) {
        text.pop_back();
      }
      return text;
    }

    bool IsRegularNonEmpty(
      const std::filesystem::path& path
    )
    {
      std::error_code error;
      return !path.empty() && std::filesystem::is_regular_file(path, error) && !error &&
        std::filesystem::file_size(path, error) > 0 && !error;
    }

    std::expected<void, std::string> WriteAtomic(
      const std::filesystem::path& path,
      const std::string_view bytes
    )
    {
      std::error_code error;
      std::filesystem::create_directories(path.parent_path(), error);
      std::filesystem::path part = path;
      part += ".part";
      {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
        if (!out) {
          std::filesystem::remove(part, error);
          return std::unexpected("can't write " + moho::PathToUtf8(part));
        }
      }
      std::filesystem::rename(part, path, error);
      if (error) {
        std::error_code removeError;
        std::filesystem::remove(part, removeError);
        return std::unexpected("can't save " + moho::PathToUtf8(path) + ": " + error.message());
      }
      return {};
    }

    std::expected<std::string, std::string> FetchSmall(
      const std::string& url,
      const std::string& what
    )
    {
      platform::http::Call call;
      call.url = url;
      long status = 0;
      std::string body;
      const auto got = platform::http::Request(call, status, body);
      if (!got) {
        return std::unexpected(what + ": " + got.error());
      }
      if (status < 200 || status >= 300) {
        return std::unexpected(what + ": HTTP " + std::to_string(status));
      }
      return body;
    }

    std::string FindAssetUrl(
      const std::vector<std::pair<std::string, std::string>>& apks,
      const std::string& name
    )
    {
      for (const auto& [assetName, url] : apks) {
        if (assetName == name) {
          return url;
        }
      }
      return {};
    }
  } // namespace

  std::optional<ApkReleaseAsset> PickApkReleaseAsset(
    const scfa::online::JsonNode& releases,
    const std::function<bool(std::string_view)>& allowedUrl,
    const bool allowNightly
  )
  {
    if (releases.kind != scfa::online::JsonNode::Kind::Array) {
      return std::nullopt;
    }
    const auto isAllowed = [&](const std::string_view url) {
      return allowedUrl ? allowedUrl(url) : moho::AllowedReleaseUrl(url);
    };
    for (const auto& release : releases.items) {
      if (release.Bool("draft")) {
        continue;
      }
      const std::string tag = release.String("tag_name");
      if (!allowNightly && (release.Bool("prerelease") || tag.ends_with("-nightly"))) {
        continue;
      }
      const auto* assets = release.Get("assets");
      if (assets == nullptr || assets->kind != scfa::online::JsonNode::Kind::Array) {
        continue;
      }
      ApkReleaseAsset candidate;
      candidate.tag = tag;
      for (const auto& asset : assets->items) {
        const std::string name = asset.String("name");
        const std::string url = asset.String("browser_download_url");
        if (!isAllowed(url)) {
          continue;
        }
        if (name == "release.json") {
          candidate.manifestUrl = url;
        } else if (name == "release.json.sig") {
          candidate.signatureUrl = url;
        } else if (ToLowerAscii(name).ends_with(".apk")) {
          candidate.apks.emplace_back(name, url);
        }
      }
      if (!candidate.manifestUrl.empty() && !candidate.signatureUrl.empty() && !candidate.apks.empty()) {
        return candidate;
      }
    }
    return std::nullopt;
  }

  std::expected<VerifiedApkRelease, std::string> VerifyApkRelease(
    const std::string_view manifestText,
    const std::string_view signature,
    const std::string_view expectedTag,
    const moho::Ed25519Key& key
  )
  {
    const auto manifest = moho::CheckReleaseManifest(manifestText, signature, key);
    if (!manifest) {
      return std::unexpected(manifest.error());
    }
    const std::string tag = manifest->String("tag");
    if (tag.empty()) {
      return std::unexpected(std::string("release.json has no tag"));
    }
    if (!expectedTag.empty() && tag != expectedTag) {
      return std::unexpected("release.json is for " + tag + ", not " + std::string(expectedTag));
    }
    const auto apkEntry = moho::ManifestFile(*manifest, "package", "android-arm64");
    if (!apkEntry) {
      return std::unexpected(apkEntry.error());
    }
    return VerifiedApkRelease{
      tag, apkEntry->first, apkEntry->second, std::string(manifestText), std::string(signature)
    };
  }

  std::expected<VerifiedCachedApk, std::string> VerifyCachedApk(
    const std::filesystem::path& cacheFolder,
    const std::string_view expectedTag,
    const moho::Ed25519Key& key
  )
  {
    const std::string tag = TrimLineEndings(ReadFileBytes(cacheFolder / "tag.txt"));
    const std::string manifestText = ReadFileBytes(cacheFolder / "release.json");
    const std::string signature = ReadFileBytes(cacheFolder / "release.json.sig");
    if (tag.empty() || manifestText.empty() || signature.empty()) {
      return std::unexpected(std::string("cached APK is missing signed release metadata"));
    }
    if (!expectedTag.empty() && tag != expectedTag) {
      return std::unexpected("cached APK is for " + tag + ", not " + std::string(expectedTag));
    }
    const auto verified = VerifyApkRelease(manifestText, signature, tag, key);
    if (!verified) {
      return std::unexpected(verified.error());
    }
    const std::filesystem::path apkPath = cacheFolder / verified->name;
    if (!IsRegularNonEmpty(apkPath)) {
      return std::unexpected("cached APK file is missing: " + verified->name);
    }
    const std::string digest = FileSha256(apkPath);
    if (digest != verified->sha256) {
      return std::unexpected("cached APK checksum mismatch for " + verified->name);
    }
    return VerifiedCachedApk{verified->tag, verified->name, apkPath, verified->sha256};
  }

  std::expected<void, std::string> SaveCachedApkMetadata(
    const std::filesystem::path& cacheFolder,
    const VerifiedApkRelease& release
  )
  {
    if (const auto r = WriteAtomic(cacheFolder / "release.json", release.manifestText); !r) {
      return r;
    }
    if (const auto r = WriteAtomic(cacheFolder / "release.json.sig", release.signature); !r) {
      return r;
    }
    if (const auto r = WriteAtomic(cacheFolder / "tag.txt", release.tag + "\n"); !r) {
      return r;
    }
    const std::filesystem::path target = cacheFolder / release.name;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(cacheFolder, error)) {
      if (error) {
        break;
      }
      if (
        entry.is_regular_file() && entry.path() != target &&
        ToLowerAscii(moho::PathToUtf8(entry.path().extension())) == ".apk"
      ) {
        std::error_code removeError;
        std::filesystem::remove(entry.path(), removeError);
      }
    }
    return {};
  }

  std::expected<VerifiedCachedApk, std::string> FetchAndVerifyApk(
    const ApkReleaseAsset& asset,
    const std::filesystem::path& cacheFolder,
    const moho::DownloadWatch& watch,
    const moho::Ed25519Key& key,
    const moho::DownloadPolicy& policy,
    const std::function<void(const std::string&)>& onName
  )
  {
    const auto manifestText = FetchSmall(asset.manifestUrl, "release.json");
    if (!manifestText) {
      return std::unexpected(manifestText.error());
    }
    if (watch.stop != nullptr && watch.stop->load()) {
      return std::unexpected(std::string("stopped"));
    }
    const auto signature = FetchSmall(asset.signatureUrl, "release.json.sig");
    if (!signature) {
      return std::unexpected(signature.error());
    }
    if (watch.stop != nullptr && watch.stop->load()) {
      return std::unexpected(std::string("stopped"));
    }
    const auto verified = VerifyApkRelease(*manifestText, *signature, asset.tag, key);
    if (!verified) {
      return std::unexpected(verified.error());
    }
    const std::string apkUrl = FindAssetUrl(asset.apks, verified->name);
    if (apkUrl.empty()) {
      return std::unexpected("release " + asset.tag + " has no asset named " + verified->name);
    }

    std::error_code error;
    std::filesystem::create_directories(cacheFolder, error);
    const std::filesystem::path target = cacheFolder / verified->name;
    if (
      const auto cached = VerifyCachedApk(cacheFolder, verified->tag, key); cached && cached->name == verified->name
    ) {
      return cached;
    }

    if (onName) {
      onName(verified->name);
    }
    platform::http::Call download;
    download.url = apkUrl;
    const auto checked = DownloadChecked(download, target, verified->sha256, {}, watch, policy);
    if (!checked) {
      return std::unexpected(checked.error().message);
    }
    if (const auto saved = SaveCachedApkMetadata(cacheFolder, *verified); !saved) {
      return std::unexpected(saved.error());
    }
    return VerifiedCachedApk{verified->tag, verified->name, target, verified->sha256};
  }
} // namespace scfa::update
