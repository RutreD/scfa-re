// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Text.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::replays
{
  namespace fs = std::filesystem;

  /**
   * Text here is UTF-8. A path made of one by itself would be read in the code page of Windows.
   */
  [[nodiscard]] fs::path PathOf(std::string_view text);
  /**
   * <path> with slashes.
   */
  [[nodiscard]] std::string TextOf(const fs::path& path);

  [[nodiscard]] std::string Load(const fs::path& path);
  /**
   * What is in the file, or nothing when there is none that can be read.
   */
  [[nodiscard]] std::optional<std::string> LoadIfThere(const fs::path& path);
  /**
   * Writes <bytes> into the file and makes its folder.
   */
  void Save(const fs::path& path, std::string_view bytes);
  void Append(const fs::path& path, std::string_view bytes);
  /**
   * Save for what no other user of this computer may read, such as the keys of somebody's account. The old file stays
   * whole until the new one is. On Windows the folder decides who reads it.
   */
  void SaveSecret(const fs::path& path, std::string_view bytes);
  /**
   * <path> in the checkout that this program lies in, from whatever folder it is started.
   */
  [[nodiscard]] fs::path InCheckout(std::string_view path);

  [[nodiscard]] JsonNode LoadJson(const fs::path& path);
  /**
   * The value on each line of the file.
   */
  [[nodiscard]] std::vector<JsonNode> LoadJsonLines(const fs::path& path);

  [[nodiscard]] std::string Gunzip(std::string_view packed);
  [[nodiscard]] std::string Gzip(std::string_view bytes);
  [[nodiscard]] std::string DigestOf(std::string_view bytes);
  /**
   * The SHA-256 of a file, which is read in pieces.
   */
  [[nodiscard]] std::string FileDigest(const fs::path& path);

  /**
   * The files named <name> at any depth of <folder>, sorted; not in a folder whose name begins with a point.
   */
  [[nodiscard]] std::vector<fs::path> FilesNamed(const fs::path& folder, std::string_view name);
  /**
   * The names in <folder>, sorted; none when it isn't there.
   */
  [[nodiscard]] Words NamesIn(const fs::path& folder);
  /**
   * The entry <name> of <folder> as the engine finds it, whatever its capitals; nothing when there is none.
   */
  [[nodiscard]] std::optional<fs::path> FindIn(const fs::path& folder, std::string_view name);

  void RemoveTree(const fs::path& path);
  /**
   * Moves a file or a folder; what is there goes.
   */
  void Replace(const fs::path& from, const fs::path& to);
  /**
   * Makes <to> as <from> is, each file by <file>.
   */
  void EachFile(
    const fs::path& from,
    const fs::path& to,
    const std::function<void(const fs::path& from, const fs::path& to)>& file
  );
  /**
   * A copy of the folder whose files are hard links: made at once, and takes no room.
   */
  void LinkTree(const fs::path& from, const fs::path& to);
  void CopyTree(const fs::path& from, const fs::path& to);

  /**
   * A new folder for files that nobody needs later, open to this user alone; it goes with this object.
   */
  class TemporaryFolder
  {
  public:
    explicit TemporaryFolder(std::string_view name);
    ~TemporaryFolder();
    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;

    [[nodiscard]] fs::path operator/(
      std::string_view name
    ) const
    {
      return path_ / PathOf(name);
    }

  private:
    fs::path path_;
  };

  /**
   * For the steps after this one of a job at GitHub; nothing elsewhere.
   */
  void TellGitHub(const char* variable, std::string_view text);
} // namespace scfa::replays
