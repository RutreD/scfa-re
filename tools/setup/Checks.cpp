// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup: the checks before an install (Setup.h).

#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>

#include "Setup.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"

namespace scfa::setup
{
  namespace
  {
    /**
     * The space an install needs: the package unpacked, plus the download.
     */
    constexpr std::uint64_t kMinFreeBytes = 400ull << 20;

    std::string Mb(
      const std::uint64_t bytes
    )
    {
      return std::to_string(bytes >> 20);
    }

    /**
     * Undoes the backslash escapes of a VDF string: \\ \" \n \t.
     */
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
     * The "..." strings on a VDF line, escapes kept.
     */
    std::vector<std::string_view> QuotedFields(
      const std::string_view line
    )
    {
      std::vector<std::string_view> out;
      for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] != '"') {
          continue;
        }
        std::size_t j = i + 1;
        for (; j < line.size() && line[j] != '"'; ++j) {
          if (line[j] == '\\') {
            ++j;
          }
        }
        if (j >= line.size()) {
          break;
        }
        out.push_back(line.substr(i + 1, j - i - 1));
        i = j;
      }
      return out;
    }

    bool EqualFold(
      const std::string_view a,
      const std::string_view b
    )
    {
      return scfa::update::Lower(std::string(a)) == scfa::update::Lower(std::string(b));
    }

    /**
     * Forged Alliance in every Steam library this system knows of.
     */
    std::filesystem::path FindFaInSteam()
    {
      for (const std::filesystem::path& root : SteamRoots()) {
        std::vector<std::filesystem::path> libraries = {root};
        for (const std::string& library : SteamLibraries(ReadFile(root / "steamapps" / "libraryfolders.vdf"))) {
          libraries.push_back(moho::PathFromUtf8(library));
        }
        for (const std::filesystem::path& library : libraries) {
          const std::filesystem::path dir = library / "steamapps" / "common" / "Supreme Commander Forged Alliance";
          if (IsFaInstall(dir)) {
            return dir;
          }
        }
      }
      return {};
    }

    /**
     * `dir` or its nearest parent that exists, for asking about free space.
     */
    std::filesystem::path ExistingParent(
      std::filesystem::path dir
    )
    {
      std::error_code error;
      for (;;) {
        if (std::filesystem::exists(dir, error)) {
          return dir;
        }
        std::filesystem::path parent = dir.parent_path();
        if (parent.empty() || parent == dir) {
          return dir;
        }
        dir = std::move(parent);
      }
    }

    /**
     * Writes and removes a file in `dir`, or in its nearest existing parent, so a check run leaves nothing behind.
     */
    std::expected<void, std::string> CheckWritable(
      const std::filesystem::path& dir
    )
    {
      const std::filesystem::path target = ExistingParent(dir);
      std::error_code error;
      if (!std::filesystem::is_directory(target, error)) {
        return std::unexpected(moho::PathToUtf8(target) + " is not a folder");
      }
      const std::filesystem::path probe = target / ".scfa-re-setup-write-check";
      {
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        if (!out) {
          return std::unexpected("can't write into " + moho::PathToUtf8(target));
        }
      }
      std::filesystem::remove(probe, error);
      if (error) {
        return std::unexpected("unable to remove " + moho::PathToUtf8(probe) + ": " + error.message());
      }
      return {};
    }

    std::size_t CountNx2(
      const std::filesystem::path& gamedata
    )
    {
      std::size_t count = 0;
      std::error_code error;
      for (const auto& entry : std::filesystem::directory_iterator(gamedata, error)) {
        if (scfa::update::Lower(moho::PathToUtf8(entry.path().extension())) == ".nx2") {
          ++count;
        }
      }
      return count;
    }

    /**
     * Forged Alliance isn't there, and setup can bring it from Steam.
     */
    Check SteamOffer(
      System& s,
      std::string detail
    )
    {
      s.needGame = true;
      return {
        "Forged Alliance",
        false,
        true,
        std::move(detail),
        {"Setup can download it from Steam with an account that owns it; or stop here, install it from Steam or",
         "GOG, or name its folder with --fa-dir DIR."}
      };
    }

    Check FaInstallCheck(
      System& s
    )
    {
      const std::string name = "Forged Alliance";
      if (!s.faDir.empty()) {
        if (!IsFaInstall(s.faDir)) {
          if (s.offerSteam) {
            return SteamOffer(s, moho::PathToUtf8(s.faDir) + " (--fa-dir) has no gamedata folder");
          }
          return {
            name,
            false,
            false,
            moho::PathToUtf8(s.faDir) + " (--fa-dir) has no gamedata folder",
            {"Name the folder Forged Alliance is installed in, the one with gamedata and bin."}
          };
        }
        s.faInstall = s.faDir.lexically_normal();
        s.needFaPath = true;
        return {name, true, false, moho::PathToUtf8(s.faInstall) + " (--fa-dir)", {}};
      }
      std::string recorded;
      if (const auto value = scfa::update::ReadLuaString(ReadFile(s.fafData / "fa_path.lua"), "fa_path")) {
        recorded = *value;
      }
      if (!recorded.empty() && IsFaInstall(moho::PathFromUtf8(recorded))) {
        s.faInstall = moho::PathFromUtf8(recorded).lexically_normal();
        return {name, true, false, moho::PathToUtf8(s.faInstall), {}};
      }
      std::string where;
      if (std::filesystem::path found = FindFaInSteam(); !found.empty()) {
        s.faInstall = std::move(found);
        where = "Steam";
      } else if (std::filesystem::path gog = FindFaInGog(); !gog.empty()) {
        s.faInstall = std::move(gog);
        where = "GOG";
      }
      if (!s.faInstall.empty()) {
        // On Linux scfa-launch also looks in Steam's libraries itself; setup writes fa_path.lua for every start.
        s.needFaPath = true;
        return {name, true, false, moho::PathToUtf8(s.faInstall) + " (" + where + ")", {}};
      }
      if (IsFaInstall(SteamGameFolder(s))) {
        s.faInstall = SteamGameFolder(s).lexically_normal();
        s.needFaPath = true;
        return {name, true, false, moho::PathToUtf8(s.faInstall) + " (from setup)", {}};
      }
      Check c{name};
      c.detail = !recorded.empty()
        ? "fa_path.lua names " + recorded + ", which has no gamedata folder; none found in Steam or GOG"
        : "not found in Steam's or GOG's games";
      if (s.offerSteam) {
        return SteamOffer(s, c.detail);
      }
      c.fix = {
        "Install Forged Alliance from Steam or GOG, or name its folder with --fa-dir DIR.",
        "Run setup with --steam to download it with a Steam account that owns it."
      };
      return c;
    }
  } // namespace

  std::string ReadFile(
    const std::filesystem::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  bool FileExists(
    const std::filesystem::path& path
  )
  {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
  }

  bool IsFaInstall(
    const std::filesystem::path& dir
  )
  {
    std::error_code error;
    return !dir.empty() && std::filesystem::is_directory(dir / "gamedata", error);
  }

  std::vector<std::string> SteamLibraries(
    const std::string_view vdf
  )
  {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < vdf.size()) {
      std::size_t end = vdf.find('\n', at);
      if (end == std::string_view::npos) {
        end = vdf.size();
      }
      const std::vector<std::string_view> fields = QuotedFields(vdf.substr(at, end - at));
      if (fields.size() == 2 && EqualFold(fields[0], "path")) {
        out.push_back(Unescape(fields[1]));
      }
      at = end + 1;
    }
    return out;
  }

  std::expected<std::string, std::string> ParseLddVersion(
    const std::string_view output
  )
  {
    std::string_view first = output.substr(0, output.find('\n'));
    while (!first.empty() && (first.back() == '\r' || first.back() == ' ')) {
      first.remove_suffix(1);
    }
    const std::string lower = scfa::update::Lower(std::string(first));
    const std::size_t last = first.find_last_of(" \t");
    if (first.empty() || (!lower.contains("glibc") && !lower.contains("gnu libc"))) {
      std::string trimmed(first);
      while (!trimmed.empty() && trimmed.front() == ' ') {
        trimmed.erase(0, 1);
      }
      return std::unexpected("not glibc: \"" + trimmed + "\"");
    }
    return std::string(last == std::string_view::npos ? first : first.substr(last + 1));
  }

  bool GlibcAtLeast(
    const std::string_view version,
    const int major,
    const int minor
  )
  {
    const std::size_t dot = version.find('.');
    if (dot == std::string_view::npos) {
      return false;
    }
    const std::string_view a = version.substr(0, dot);
    std::string_view b = version.substr(dot + 1);
    b = b.substr(0, b.find('.'));
    const auto number = [](const std::string_view text) {
      return !text.empty() && text.size() < 6 && text.find_first_not_of("0123456789") == std::string_view::npos
        ? std::stoi(std::string(text))
        : -1;
    };
    const int ma = number(a);
    const int mi = number(b);
    if (ma < 0 || mi < 0) {
      return false;
    }
    return ma > major || (ma == major && mi >= minor);
  }

  VulkanDrivers FindVulkanDrivers(
    const std::vector<std::filesystem::path>& folders
  )
  {
    VulkanDrivers found = VulkanDrivers::None;
    for (const std::filesystem::path& folder : folders) {
      std::error_code error;
      for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const std::string name = scfa::update::Lower(moho::PathToUtf8(it->path().filename()));
        if (!name.ends_with(".json")) {
          continue;
        }
        // lvp_icd.json, lvp_icd.x86_64.json: Mesa's llvmpipe. vk_swiftshader_icd.json: Google's, as browsers carry it.
        if (!name.starts_with("lvp_icd") && !name.contains("swiftshader")) {
          return VulkanDrivers::Card;
        }
        found = VulkanDrivers::SoftwareOnly;
      }
    }
    return found;
  }

  std::vector<Check> RunChecks(
    System& s
  )
  {
    std::vector<Check> out;
    // FAF's game files: FAF's client downloads them when it first starts a game or replay; without it, setup
    // downloads them after a FAF sign-in.
    s.needFiles = NeedGameFiles(s.fafData);
    const std::filesystem::path gamedata = s.fafData / "gamedata";
    if (s.needFiles.empty()) {
      out.push_back(
        {"FAF's game files",
         true,
         false,
         std::to_string(CountNx2(gamedata)) + " .nx2 files in " + moho::PathToUtf8(gamedata),
         {}}
      );
    } else if (s.noGameFiles) {
      out.push_back(
        {"FAF's game files",
         false,
         false,
         s.needFiles,
         {"Run setup without --no-game-files to download them after a FAF sign-in, or start one game",
          "or replay with FAF's client; or name the folder that has them with --faf-data DIR."}}
      );
    } else {
      out.push_back(
        {"FAF's game files",
         false,
         true,
         s.needFiles,
         {"Setup downloads FAF's latest game files into " + moho::PathToUtf8(s.fafData) + " after you sign in to FAF."}}
      );
    }

    // Forged Alliance itself, from the path FAF's client wrote into fa_path.lua.
    out.push_back(FaInstallCheck(s));

    for (Check& c : PlatformChecks(s)) {
      out.push_back(std::move(c));
    }
    if (s.gameFilesOnly) {
      return out; // nothing is installed: the folder, its room and the running engine don't matter
    }

    // The install folder: writable, with room, and the engine in it not running.
    if (const auto writable = CheckWritable(s.installDir); !writable) {
      out.push_back({"Install folder", false, false, writable.error(), WriteHint(s)});
    } else {
      out.push_back({"Install folder", true, false, moho::PathToUtf8(s.installDir), {}});
    }
    if (const auto free = FreeBytes(ExistingParent(s.installDir))) {
      if (*free < kMinFreeBytes) {
        out.push_back({"Free space", false, false, Mb(*free) + " MB free, " + Mb(kMinFreeBytes) + " MB needed", {}});
      } else {
        out.push_back({"Free space", true, false, Mb(*free) + " MB free", {}});
      }
    }
    if (const auto running = InstallRunning(s); !running) {
      out.push_back(
        {"Engine not running",
         false,
         true,
         "can't tell: " + running.error(),
         {"Close the game if it is running; setup stops without changes if it can't replace the exe."}}
      );
    } else if (*running) {
      out.push_back(
        {"Engine not running",
         false,
         false,
         "a game runs from " + moho::PathToUtf8(s.installDir),
         {"Close the game, then run setup again."}}
      );
    } else {
      out.push_back({"Engine not running", true, false, "not running", {}});
    }
    return out;
  }

  int PrintChecks(
    const std::vector<Check>& results
  )
  {
    int failed = 0;
    for (const Check& c : results) {
      const char* mark = "[ok]";
      if (!c.ok && c.warn) {
        mark = "[--]";
      } else if (!c.ok) {
        mark = "[!!]";
        ++failed;
      }
      std::printf("  %s %s: %s\n", mark, c.name.c_str(), c.detail.c_str());
      if (!c.ok) {
        for (const std::string& line : c.fix) {
          std::printf("       %s\n", line.c_str());
        }
      }
    }
    return failed;
  }
} // namespace scfa::setup
