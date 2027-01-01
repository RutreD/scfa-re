// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/LanFiles.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <mutex>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

#include "online/Json.h"
#include "online/Url.h"
#include "platform/Http.h"

namespace scfa::online
{
  namespace
  {
    /**
     * The most that an answer to prepare-download may hold: a line for each of a few files.
     */
    constexpr std::size_t kMostAnswer = 1024 * 1024;
    /**
     * How long that answer may take from its first byte to its last.
     */
    constexpr std::chrono::seconds kAnswerTime{10};

    std::string Lower(
      const std::string_view text
    )
    {
      std::string lower(text);
      for (char& c : lower) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
      }
      return lower;
    }

    /**
     * An IPv4 address in dots as OwnNetwork has it.
     */
    std::optional<std::uint32_t> Bits(
      const std::string_view address
    )
    {
      std::uint32_t bits = 0;
      const char* at = address.data();
      const char* const end = at + address.size();
      for (int i = 0; i < 4; ++i) {
        int part = 0;
        const auto [next, error] = std::from_chars(at, end, part);
        if (error != std::errc() || next == at || part < 0 || part > 255) {
          return std::nullopt;
        }
        bits = bits << 8 | static_cast<std::uint32_t>(part);
        at = next;
        if (i < 3) {
          if (at == end || *at != '.') {
            return std::nullopt;
          }
          ++at;
        }
      }
      return at == end ? std::optional(bits) : std::nullopt;
    }

    /**
     * Whether the leading `prefix` bits are the same.
     */
    bool Shares(
      const std::uint32_t a,
      const std::uint32_t b,
      const int prefix
    )
    {
      return ((a ^ b) & ~std::uint32_t{0} << (32 - prefix)) == 0;
    }

    bool InPrivateRange(
      const std::uint32_t bits
    )
    {
      return Shares(bits, 0x0A000000, 8) || Shares(bits, 0x7F000000, 8) || Shares(bits, 0xAC100000, 12) ||
        Shares(bits, 0xC0A80000, 16) || Shares(bits, 0xA9FE0000, 16);
    }

    bool InNetworkOf(
      const std::uint32_t bits,
      const std::span<const OwnNetwork> own
    )
    {
      return std::ranges::any_of(own, [bits](const OwnNetwork& network) {
        // A shorter prefix would take in much of the internet; Share to phone in the app draws the line there too.
        return network.prefix >= 8 && network.prefix <= 32 && Shares(bits, network.address, network.prefix);
      });
    }

    /**
     * OwnNetworks, asked again after ten seconds: the lobby asks all the time, and a Wi-Fi may come up.
     */
    std::vector<OwnNetwork> KnownNetworks()
    {
      static std::mutex guard;
      static std::vector<OwnNetwork> known;
      static std::optional<std::chrono::steady_clock::time_point> asked;
      const std::scoped_lock lock(guard);
      const auto now = std::chrono::steady_clock::now();
      if (!asked || now - *asked >= std::chrono::seconds(10)) {
        known = OwnNetworks();
        asked = now;
      }
      return known;
    }

    /**
     * A name one file or folder may have on every system: Windows reads some as a device or drops their end.
     */
    bool SafePart(
      const std::string_view part
    )
    {
      if (part.empty() || part.front() == '.' || part.back() == '.' || part.back() == ' ') {
        return false;
      }
      if (std::ranges::any_of(part, [](const char c) {
        return static_cast<unsigned char>(c) < 0x20 ||
          std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos;
      })) {
        return false;
      }
      // A device on Windows, whatever follows its name after spaces and a dot.
      std::string stem = Lower(part.substr(0, part.find('.')));
      stem.erase(stem.find_last_not_of(' ') + 1);
      constexpr std::string_view kDevices[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
      if (std::ranges::find(kDevices, stem) != std::ranges::end(kDevices)) {
        return false;
      }
      if (!stem.starts_with("com") && !stem.starts_with("lpt")) {
        return true;
      }
      const std::string_view number = std::string_view(stem).substr(3);
      // The digits, and the small ones above the line, of which Windows takes 1 to 3.
      return !(number.size() == 1 && number[0] >= '0' && number[0] <= '9') && number != "\xC2\xB9" &&
        number != "\xC2\xB2" && number != "\xC2\xB3";
    }
  } // namespace

  bool OnLocalNetwork(
    const std::string_view address,
    const std::span<const OwnNetwork> own
  )
  {
    const auto bits = Bits(address);
    return bits && (InPrivateRange(*bits) || InNetworkOf(*bits, own));
  }

  bool OnLocalNetwork(
    const std::string_view address
  )
  {
    const auto bits = Bits(address);
    return bits && (InPrivateRange(*bits) || InNetworkOf(*bits, KnownNetworks()));
  }

  bool LanFileKind(
    const std::string_view name
  )
  {
    constexpr std::string_view kKinds[] = {".lua", ".scmap", ".bp",  ".dds", ".png", ".jpg", ".jpeg",
                                           ".tga", ".bmp",   ".txt", ".md",  ".scm", ".sca", ".xwb",
                                           ".xsb", ".xgs",   ".fx",  ".sfd", ".ttf", ".csv", ".json"};
    const std::string lower = Lower(name.substr(name.find_last_of('/') + 1));
    return std::ranges::any_of(kKinds, [&lower](const std::string_view kind) {
      return lower.size() > kind.size() && lower.ends_with(kind);
    });
  }

  std::expected<std::string, std::string> CheckLanFiles(
    const std::vector<ZipEntry>& entries,
    const LanKind kind,
    const std::string& folder
  )
  {
    if (entries.empty()) {
      return std::unexpected(std::string("there are no files in it"));
    }
    if (entries.size() > kLanMostFiles) {
      return std::unexpected("it has more than " + std::to_string(kLanMostFiles) + " files and folders");
    }
    std::string root;
    std::set<std::string> names; // the files, and every folder that one is in
    std::uint64_t total = 0;
    bool whole = false;
    for (const ZipEntry& entry : entries) {
      if (entry.name.size() > kLanMostPath) {
        return std::unexpected("the name of " + entry.name.substr(0, kLanMostPath) + "... is too long");
      }
      const bool isFolder = entry.name.ends_with("/");
      const std::string name = Lower(entry.name);
      const std::string_view path = std::string_view(entry.name).substr(0, entry.name.size() - (isFolder ? 1 : 0));
      std::size_t depth = 0;
      for (std::size_t from = 0, to = std::string_view::npos; to != path.size(); from = to + 1, ++depth) {
        to = std::min(path.find('/', from), path.size());
        const std::string_view part = path.substr(from, to - from);
        if (!SafePart(part)) {
          return std::unexpected("the name of " + entry.name + " isn't taken over the network");
        }
        if (depth == 0 && root.empty()) {
          root = part;
        } else if (depth == 0 && part != root) {
          return std::unexpected("it has more than one folder (" + root + ", " + std::string(part) + ")");
        }
        if (!names.insert(name.substr(0, to)).second && !isFolder && to == path.size()) {
          return std::unexpected("it has " + entry.name + " twice");
        }
        if (names.size() > kLanMostFiles) {
          return std::unexpected("it has more than " + std::to_string(kLanMostFiles) + " files and folders");
        }
      }
      if (isFolder) {
        continue;
      }
      if (depth < 2) {
        return std::unexpected(entry.name + " is outside its folder");
      }
      if (!LanFileKind(entry.name)) {
        return std::unexpected(entry.name + " is of a kind that isn't taken over the network");
      }
      // At a script's start, or after a first line that is a comment (#); source has no such byte anywhere.
      if (
        name.ends_with(".lua") || name.ends_with(".bp") ? entry.data.contains('\x1B') : entry.data.starts_with('\x1B')
      ) {
        return std::unexpected(entry.name + " is compiled Lua, which isn't taken over the network");
      }
      total += entry.data.size();
      if (total > kLanMostBytes) {
        return std::unexpected("it is larger than " + std::to_string(kLanMostBytes >> 20) + " MB");
      }
      const bool here =
        kind == LanKind::Map ? depth == 2 && name.ends_with("_scenario.lua") : name == Lower(root) + "/mod_info.lua";
      if (kind == LanKind::Mod && !here && name.ends_with("mod_info.lua")) {
        return std::unexpected(entry.name + " would be a second mod in it");
      }
      whole = whole || here;
    }
    if (kind == LanKind::Map && Lower(root) != Lower(folder)) {
      return std::unexpected("it is another map (" + root + ")");
    }
    if (!whole) {
      return std::unexpected(root + (kind == LanKind::Map ? " has no scenario" : " has no mod_info.lua"));
    }
    return root;
  }

  std::uint32_t LanKib(
    const std::uint64_t bytes
  )
  {
    return static_cast<std::uint32_t>(std::min(bytes, 2 * kLanMostBytes) / 1024 + (bytes % 1024 != 0 ? 1 : 0));
  }

  std::uint64_t LanBytes(
    const double kib
  )
  {
    constexpr double kMost = static_cast<double>(kLanMostBytes / 1024);
    return kib >= 1.0 && kib <= kMost ? static_cast<std::uint64_t>(kib) * 1024 : 0;
  }

  std::expected<LanContent, std::string> OpenLanArchive(
    const std::string& zip,
    const LanWanted& wanted,
    const std::atomic<bool>* const stop
  )
  {
    auto entries = ReadZip(zip, wanted.most, stop);
    if (!entries) {
      return std::unexpected(entries.error());
    }
    const bool map = wanted.kind == LanKind::Map;
    auto root = CheckLanFiles(*entries, wanted.kind, map ? wanted.name : std::string());
    if (!root) {
      return std::unexpected(root.error());
    }
    std::string modInfo;
    if (!map) {
      const auto file = std::ranges::find_if(*entries, [&root](const ZipEntry& entry) {
        return Lower(entry.name) == Lower(*root) + "/mod_info.lua";
      });
      const auto info = ReadModInfo(file->data); // CheckLanFiles has found it
      if (!info) {
        return std::unexpected(info.error());
      }
      if (info->uid != wanted.name || info->name.substr(0, kLanNameBytes) != wanted.title) {
        return std::unexpected("it is another mod than the host said (" + info->name + ", " + info->uid + ")");
      }
      if (info->uiOnly) {
        return std::unexpected(std::string("it is a UI mod, which nobody needs from the host"));
      }
      modInfo = file->data;
    }
    return LanContent{std::move(*root), std::move(*entries), std::move(modInfo)};
  }

  std::expected<LanFile, std::string> AskForLanFile(
    const std::string& address,
    const std::uint16_t port,
    const std::string& key,
    const std::string& name,
    const std::atomic<bool>* const stop
  )
  {
    const std::string base = "http://" + address + ":" + std::to_string(port) + "/api/localsend/v2/";
    platform::http::Call call;
    call.method = "POST";
    call.url = base + "prepare-download?pin=" + UrlEncode(key);
    call.idleTimeoutMs = static_cast<int>(std::chrono::milliseconds(kAnswerTime).count());
    call.followRedirects = false;
    call.direct = true;
    platform::http::Stream stream;
    const auto status = stream.Open(call);
    if (!status) {
      return std::unexpected("the host's computer can't be reached: " + status.error());
    }
    if (*status != 200) {
      return std::unexpected("the host's computer answered HTTP " + std::to_string(*status));
    }
    std::string body;
    const auto until = std::chrono::steady_clock::now() + kAnswerTime;
    for (;;) {
      if ((stop != nullptr && stop->load()) || std::chrono::steady_clock::now() > until) {
        return std::unexpected(std::string("the host's answer took too long"));
      }
      const auto piece = stream.Read();
      if (!piece) {
        return std::unexpected("the host's answer broke off: " + piece.error());
      }
      if (piece->empty()) {
        break;
      }
      body += *piece;
      if (body.size() > kMostAnswer) {
        return std::unexpected(std::string("the host's answer is too long"));
      }
    }
    const auto answer = ParseJson(body);
    const JsonNode* const files = answer ? answer->Get("files") : nullptr;
    const std::string session = answer ? answer->String("sessionId") : std::string();
    if (files == nullptr || files->kind != JsonNode::Kind::Object || session.empty()) {
      return std::unexpected(std::string("the host's answer isn't a list of files"));
    }
    for (const auto& [id, file] : files->members) {
      if (file.String("fileName") != name) {
        continue;
      }
      const double size = file.Number("size", -1.0);
      if (!(size > 0.0) || size > static_cast<double>(kLanMostBytes)) {
        return std::unexpected("the host's " + name + " is more than " + std::to_string(kLanMostBytes >> 20) + " MB");
      }
      return LanFile{
        base + "download?sessionId=" + UrlEncode(session) + "&fileId=" + UrlEncode(id), static_cast<std::uint64_t>(size)
      };
    }
    return std::unexpected("the host doesn't give " + name);
  }
} // namespace scfa::online
