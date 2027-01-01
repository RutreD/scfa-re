// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: FAF's game files, as FAF's client brings them before a game
// (SimpleHttpFeaturedModUpdaterTask.java): the file list of a featured mod from FAF's API, each file downloaded and
// checked against the MD5 FAF lists, and fa_path.lua, which FAF's init file reads. One implementation for the game's
// launcher (moho/app/LauncherUpdates.cpp: a replay's game version, FAF's latest for the next start) and scfa-re-setup
// (tools/setup: FAF's latest on a computer without FAF's client), issue #648.

#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "platform/Http.h"
#include "update/ResumableDownload.h"

namespace scfa::update
{
  /**
   * `text` in lowercase (ASCII).
   */
  [[nodiscard]] std::string Lower(std::string text);

  /**
   * A file's MD5 as 32 lowercase hex digits; empty when it can't be read.
   */
  [[nodiscard]] std::string FileMd5(const std::filesystem::path& path);

  /**
   * A file's SHA-256 as 64 lowercase hex digits; empty when it can't be read.
   */
  [[nodiscard]] std::string FileSha256(const std::filesystem::path& path);

  /**
   * Renames a file this process has just written. A virus scanner may hold a new file for a moment while it reads it
   * (Windows then refuses the rename as "being used by another process"), so the rename is tried for up to 5 s.
   */
  void RenameNewFile(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& error);

  /**
   * A whole small download (a list, a signature): the body of a 200 answer, or why there is none.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  GetSmall(const std::string& url, const std::string& headers = {});

  /**
   * One entry of FAF's file list of a featured mod.
   */
  struct ModFile
  {
    std::string group; ///< the folder in FAF's data folder: bin, gamedata
    std::string name;
    std::string md5; ///< lowercase
    std::string url;
    std::string hmacParameter; ///< the header that carries the download's permission, when the file needs one
    std::string hmacToken;
    int version = 0;
  };

  /**
   * A file's address in an answer of the API at `apiBase`, on that server entry's own content address: FAF's API names
   * the usual one to everybody. As it is for an API that is none of FafServers().
   */
  [[nodiscard]] std::string FileUrlFrom(const std::string& apiBase, const std::string& url);

  /**
   * The files of featured mod `mod` at `version` ("latest" or a number) from FAF's API at `apiBase`, with an access
   * token of FAF's sign-in. Only entries whose group and name are plain names (one path element each) with an MD5.
   */
  [[nodiscard]] std::expected<std::vector<ModFile>, std::string> FetchModFiles(
    const std::string& apiBase,
    const std::string& accessToken,
    const std::string& mod,
    const std::string& version
  );

  /**
   * The game version a file list makes up: its newest file's, as FAF's client counts it.
   */
  [[nodiscard]] int ModFilesVersion(const std::vector<ModFile>& files) noexcept;

  [[nodiscard]] bool IsEngineFile(std::string_view name);

  /**
   * One entry per file: a featured mod's own file replaces faf's of the same group and name (its list comes after),
   * as FAF's client lays them out. Two entries for one file would move it twice.
   */
  void KeepLastOfEach(std::vector<ModFile>& files);

  /**
   * The request headers of `file`'s download: its permission, when it has one.
   */
  [[nodiscard]] std::string ModFileHeaders(const ModFile& file);

  /**
   * Why a checked download failed.
   */
  struct DownloadFailure
  {
    std::string message;
    /**
     * The HTTP status that refused it (ResumableDownload's DownloadWatch::refusal); 0 for any other failure.
     */
    long refusal = 0;

    /**
     * FAF's content server refused the file's download permission: it ran out, and a fresh file list has new ones.
     */
    [[nodiscard]] bool PermissionSpent() const noexcept
    {
      return refusal == 403 || refusal == 410;
    }
  };

  /**
   * Downloads `call` into `target`: `sha256` or else `md5` (hex) must match. The download goes into a part file beside
   * it (`target` + ".part") and survives the network (ResumableDownload.h): a failed name lookup.
   */
  [[nodiscard]] std::expected<void, DownloadFailure> DownloadChecked(
    const platform::http::Call& call,
    const std::filesystem::path& target,
    const std::string& sha256,
    const std::string& md5,
    const moho::DownloadWatch& watch,
    const moho::DownloadPolicy& policy = {},
    const std::function<void(const std::string&)>& log = {}
  );

  /**
   * A Lua string as FAF's client writes paths into fa_path.lua: forward slashes, quotes and backslashes escaped.
   */
  [[nodiscard]] std::string LuaQuote(std::string_view text);

  /**
   * `name = "value"` (or '...') from a Lua file's text such as FAF's fa_path.lua, with Lua's backslash escapes undone
   * (\\ \" \' \n \t), or why it has none.
   */
  [[nodiscard]] std::expected<std::string, std::string> ReadLuaString(std::string_view text, std::string_view name);

  /**
   * What fa_path.lua says beside what an earlier one kept.
   */
  struct FaPathLines
  {
    /**
     * The Forged Alliance folder; empty keeps the earlier file's fa_path line (it must have one).
     */
    std::string faPath;
    /**
     * The vault folder when the earlier file has no custom_vault_path line; empty adds none.
     */
    std::string defaultVault;
    /**
     * The featured mod and game version (GameType, GameVersion); 0 keeps the earlier file's version lines.
     */
    std::string mod;
    int version = 0;
    /**
     * ClientVersion, with `version`.
     */
    std::string clientVersion;
  };

  /**
   * fa_path.lua's text: FAF's own lines kept from `previous` (fa_path unless `lines.faPath` replaces it,
   * custom_vault_path and ForceAffinity), then the featured mod and version.
   */
  [[nodiscard]] std::expected<std::string, std::string> FaPathText(std::string_view previous, const FaPathLines& lines);
} // namespace scfa::update
