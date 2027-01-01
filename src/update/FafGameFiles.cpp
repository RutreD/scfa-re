// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: FAF's game files (FafGameFiles.h).

#include "update/FafGameFiles.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <thread>
#include <utility>

#include "mbedtls/md5.h"
#include "mbedtls/sha256.h"
#include "online/Json.h"
#include "online/Url.h"
#include "platform/PlatformDefines.h"
#include "update/FafServers.h"
#include "update/Utf8Path.h"

namespace scfa::update
{
  namespace
  {
    std::string Hex(
      const unsigned char* const bytes,
      const std::size_t size
    )
    {
      static constexpr char kDigits[] = "0123456789abcdef";
      std::string text;
      text.reserve(size * 2);
      for (std::size_t i = 0; i < size; ++i) {
        text.push_back(kDigits[bytes[i] >> 4]);
        text.push_back(kDigits[bytes[i] & 15]);
      }
      return text;
    }

    /**
     * Feeds `path`'s bytes to `update`; false when it can't be read.
     */
    template <class Update>
    bool ReadInPieces(
      const std::filesystem::path& path,
      Update&& update
    )
    {
      std::ifstream in(path, std::ios::binary);
      if (!in) {
        return false;
      }
      std::vector<char> buffer(1 << 20);
      while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got > 0) {
          update(reinterpret_cast<const unsigned char*>(buffer.data()), got);
        }
      }
      return in.eof();
    }

    bool PlainName(
      const std::string& text
    )
    {
      return !text.empty() && text != "." && text != ".." && text.find_first_of("/\\:") == std::string::npos;
    }

    std::string Trim(
      std::string_view text
    )
    {
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
      }
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
      }
      return std::string(text);
    }

    std::string Unescape(
      const std::string_view text
    )
    {
      std::string out;
      for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) {
          out.push_back(text[i]);
          continue;
        }
        ++i;
        out.push_back(text[i] == 'n' ? '\n' : text[i] == 't' ? '\t' : text[i]);
      }
      return out;
    }

    /**
     * The text's lines, a "\r\n" ending read as "\n".
     */
    std::vector<std::string_view> Lines(
      const std::string_view text
    )
    {
      std::vector<std::string_view> lines;
      std::size_t at = 0;
      while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
          end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        if (line.ends_with('\r')) {
          line.remove_suffix(1);
        }
        lines.push_back(line);
        at = end + 1;
      }
      return lines;
    }
  } // namespace

  std::string Lower(
    std::string text
  )
  {
    std::ranges::transform(text, text.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return text;
  }

  std::string FileMd5(
    const std::filesystem::path& path
  )
  {
    mbedtls_md5_context md5;
    mbedtls_md5_init(&md5);
    mbedtls_md5_starts(&md5);
    const bool read = ReadInPieces(path, [&](const unsigned char* bytes, const std::size_t size) {
      mbedtls_md5_update(&md5, bytes, size);
    });
    unsigned char digest[16];
    mbedtls_md5_finish(&md5, digest);
    mbedtls_md5_free(&md5);
    return read ? Hex(digest, sizeof digest) : std::string();
  }

  std::string FileSha256(
    const std::filesystem::path& path
  )
  {
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    const bool read = ReadInPieces(path, [&](const unsigned char* bytes, const std::size_t size) {
      mbedtls_sha256_update(&sha, bytes, size);
    });
    unsigned char digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    return read ? Hex(digest, sizeof digest) : std::string();
  }

  void RenameNewFile(
    const std::filesystem::path& from,
    const std::filesystem::path& to,
    std::error_code& error
  )
  {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (;;) {
      error.clear();
      std::filesystem::rename(from, to, error);
      if (!error || std::chrono::steady_clock::now() >= until) {
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }

  std::expected<std::string, std::string> GetSmall(
    const std::string& url,
    const std::string& headers
  )
  {
    // A list or a small file: a server that sends more, or goes quiet in the middle, is refused instead of read for
    // ever (the Go installer this replaced capped its small requests at 4 MB and 60 s).
    constexpr std::size_t kMaxBytes = 16u << 20;
    platform::http::Call call;
    call.url = url;
    call.headers = headers;
    call.idleTimeoutMs = 60000;
    platform::http::Stream stream;
    const auto status = stream.Open(call);
    if (!status) {
      return std::unexpected("no answer from " + url + ": " + status.error());
    }
    if (*status != 200) {
      return std::unexpected(url + " answered HTTP " + std::to_string(*status));
    }
    std::string body;
    for (;;) {
      const auto part = stream.Read();
      if (!part) {
        return std::unexpected(url + ": " + part.error());
      }
      if (part->empty()) {
        return body;
      }
      if (body.size() + part->size() > kMaxBytes) {
        return std::unexpected(url + " answered more than " + std::to_string(kMaxBytes >> 20) + " MB");
      }
      body += *part;
    }
  }

  std::expected<std::vector<ModFile>, std::string> FetchModFiles(
    const std::string& apiBase,
    const std::string& accessToken,
    const std::string& mod,
    const std::string& version
  )
  {
    using scfa::online::JsonNode;
    const std::string headers = "Accept: application/vnd.api+json\r\nAuthorization: Bearer " + accessToken + "\r\n";
    const auto modList = GetSmall(
      apiBase + "/data/featuredMod?filter=technicalName==" + scfa::online::UrlEncode(mod) + "&page%5Bsize%5D=1", headers
    );
    if (!modList) {
      return std::unexpected("FAF's API didn't list the featured mod " + mod + ": " + modList.error());
    }
    const auto modJson = scfa::online::ParseJson(*modList);
    const JsonNode* const data = modJson ? modJson->Get("data") : nullptr;
    if (data == nullptr || data->kind != JsonNode::Kind::Array || data->items.empty()) {
      return std::unexpected("FAF has no featured mod " + mod);
    }
    const std::string id = data->items[0].String("id");
    const auto fileList = GetSmall(
      apiBase + "/featuredMods/" + scfa::online::UrlEncode(id) + "/files/" + scfa::online::UrlEncode(version), headers
    );
    if (!fileList) {
      return std::unexpected("FAF's API didn't list " + mod + " " + version + "'s files: " + fileList.error());
    }
    const auto filesJson = scfa::online::ParseJson(*fileList);
    const JsonNode* const items = filesJson ? filesJson->Get("data") : nullptr;
    std::vector<ModFile> files;
    if (items != nullptr && items->kind == JsonNode::Kind::Array) {
      for (const JsonNode& item : items->items) {
        const JsonNode* const a = item.Get("attributes");
        if (a == nullptr) {
          continue;
        }
        ModFile file{
          a->String("group"),
          a->String("name"),
          Lower(a->String("md5")),
          a->String("cacheableUrl"),
          a->String("hmacParameter"),
          a->String("hmacToken"),
          static_cast<int>(a->Number("version")),
        };
        if (file.url.empty()) {
          file.url = a->String("url");
        }
        file.url = FileUrlFrom(apiBase, file.url);
        // Names and groups become paths: one plain name in one plain folder each.
        if (PlainName(file.group) && PlainName(file.name) && file.md5.size() == 32 && !file.url.empty()) {
          files.push_back(std::move(file));
        }
      }
    }
    if (files.empty()) {
      return std::unexpected("FAF lists no files of " + mod + " " + version);
    }
    return files;
  }

  std::string FileUrlFrom(
    const std::string& apiBase,
    const std::string& url
  )
  {
    for (const FafServer& server : FafServers()) {
      if (apiBase == server.api) {
        return ContentUrlOn(server, url);
      }
    }
    return url;
  }

  int ModFilesVersion(
    const std::vector<ModFile>& files
  ) noexcept
  {
    int version = 0;
    for (const ModFile& file : files) {
      version = std::max(version, file.version);
    }
    return version;
  }

  bool IsEngineFile(
    const std::string_view name
  )
  {
    const std::string lower = Lower(std::string(name));
    return lower.ends_with(".exe") || lower.ends_with(".dll");
  }

  void KeepLastOfEach(
    std::vector<ModFile>& files
  )
  {
    std::vector<ModFile> kept;
    for (auto it = files.rbegin(); it != files.rend(); ++it) {
      const bool seen = std::ranges::any_of(kept, [&](const ModFile& k) {
        return Lower(k.group) == Lower(it->group) && Lower(k.name) == Lower(it->name);
      });
      if (!seen) {
        kept.push_back(*it);
      }
    }
    files.assign(kept.rbegin(), kept.rend());
  }

  std::string ModFileHeaders(
    const ModFile& file
  )
  {
    return file.hmacParameter.empty() ? std::string() : file.hmacParameter + ": " + file.hmacToken + "\r\n";
  }

  std::expected<void, DownloadFailure> DownloadChecked(
    const platform::http::Call& call,
    const std::filesystem::path& target,
    const std::string& sha256,
    const std::string& md5,
    const moho::DownloadWatch& watch,
    const moho::DownloadPolicy& policy,
    const std::function<void(const std::string&)>& log
  )
  {
    std::filesystem::path part = target;
    part += ".part";
    const std::string name = moho::PathToUtf8(target.filename());
    const std::string identity = !sha256.empty() ? "sha256 " + Lower(sha256) : "md5 " + Lower(md5);
    long refusal = 0;
    moho::DownloadWatch mine = watch;
    mine.refusal = &refusal;
    for (int fresh = 0;; ++fresh) {
      if (const auto got = moho::DOWNLOAD_ToPart(call, part, identity, mine, policy); !got) {
        if (watch.refusal != nullptr && refusal != 0) {
          *watch.refusal = refusal;
        }
        return std::unexpected(DownloadFailure{name + ": " + got.error(), refusal});
      }
      const bool matches = !sha256.empty() ? FileSha256(part) == Lower(sha256) : FileMd5(part) == Lower(md5);
      if (matches) {
        break;
      }
      moho::DOWNLOAD_DropPart(part);
      if (fresh == 1) {
        return std::unexpected(DownloadFailure{name + " didn't match its checksum", 0});
      }
      if (log) {
        log(name + " didn't match its checksum; downloading it again from the start");
      }
    }
    std::error_code error;
    RenameNewFile(part, target, error);
    if (error) {
      return std::unexpected(
        DownloadFailure{"can't put " + moho::PathToUtf8(target) + " in place: " + error.message(), 0}
      );
    }
    moho::DOWNLOAD_DropPart(part); // its identity file
    return {};
  }

  std::string LuaQuote(
    const std::string_view text
  )
  {
    std::string out = "\"";
    for (const char c : text) {
      if (c == '\\') {
#if SCFA_PLATFORM_WINDOWS
        out += '/'; // a separator, written as FAF's client writes them
#else
        out += "\\\\"; // a letter of a name
#endif
      } else if (c == '"') {
        out += "\\\"";
      } else {
        out += c;
      }
    }
    return out + "\"";
  }

  std::expected<std::string, std::string> ReadLuaString(
    const std::string_view text,
    const std::string_view name
  )
  {
    for (const std::string_view line : Lines(text)) {
      const std::size_t equals = line.find('=');
      if (equals == std::string_view::npos || Trim(line.substr(0, equals)) != name) {
        continue;
      }
      const std::string value = Trim(line.substr(equals + 1));
      if (value.size() < 2 || (value.front() != '"' && value.front() != '\'') || value.back() != value.front()) {
        continue;
      }
      return Unescape(std::string_view(value).substr(1, value.size() - 2));
    }
    return std::unexpected(std::string(name) + " isn't in the file");
  }

  std::expected<std::string, std::string> FaPathText(
    const std::string_view previous,
    const FaPathLines& lines
  )
  {
    std::vector<std::string> kept;
    std::vector<std::string> versionLines;
    bool hasFaPath = false;
    bool hasVault = false;
    for (const std::string_view line : Lines(previous)) {
      const std::size_t equals = line.find('=');
      if (equals == std::string_view::npos) {
        continue;
      }
      const std::string key = Trim(line.substr(0, equals));
      if (key == "fa_path") {
        if (lines.faPath.empty()) {
          kept.emplace_back(line);
          hasFaPath = true;
        }
      } else if (key == "custom_vault_path" || key == "ForceAffinity") {
        kept.emplace_back(line);
        hasVault = hasVault || key == "custom_vault_path";
      } else if (key == "GameType" || key == "GameVersion" || key == "ClientVersion") {
        versionLines.emplace_back(line);
      }
    }
    std::string text;
    if (!lines.faPath.empty()) {
      text += "fa_path = " + LuaQuote(lines.faPath) + "\n";
    } else if (!hasFaPath) {
      return std::unexpected(std::string("no Forged Alliance folder for fa_path.lua"));
    }
    for (const std::string& line : kept) {
      text += line + "\n";
    }
    if (!hasVault && !lines.defaultVault.empty()) {
      text += "custom_vault_path = " + LuaQuote(lines.defaultVault) + "\n";
    }
    if (lines.version > 0) {
      text += "GameType = " + LuaQuote(lines.mod) + "\n";
      text += "GameVersion = " + LuaQuote(std::to_string(lines.version)) + "\n";
      text += "ClientVersion = " + LuaQuote(lines.clientVersion) + "\n";
    } else {
      for (const std::string& line : versionLines) {
        text += line + "\n";
      }
    }
    return text;
  }
} // namespace scfa::update
