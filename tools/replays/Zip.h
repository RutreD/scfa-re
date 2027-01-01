// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace scfa::replays
{
  /**
   * A file or a folder (its name ends with a slash) of a zip file.
   */
  struct ZipEntry
  {
    std::string name;
    std::uint16_t system = 0; ///< the version and the system that made it
    std::uint16_t flags = 0;
    std::uint16_t method = 0;
    std::uint16_t time = 0;
    std::uint16_t date = 0;
    std::uint32_t checksum = 0;
    std::uint32_t packed = 0;
    std::uint32_t size = 0;
    std::uint32_t attributes = 0;
    std::uint32_t at = 0;

    [[nodiscard]] bool IsFolder() const
    {
      return name.ends_with('/');
    }
  };

  /**
   * Reads a zip file, stored or deflated. Failure for one that is damaged or of another kind.
   */
  class ZipReader
  {
  public:
    explicit ZipReader(const fs::path& path);

    [[nodiscard]] const std::vector<ZipEntry>& Entries() const
    {
      return entries_;
    }
    [[nodiscard]] std::string Read(const ZipEntry& entry);

  private:
    [[nodiscard]] std::string Bytes(std::uint64_t at, std::size_t size);

    std::string name_;
    std::ifstream file_;
    std::vector<ZipEntry> entries_;
  };

  class ZipWriter
  {
  public:
    explicit ZipWriter(const fs::path& path);

    /**
     * Adds <bytes> under the name, the time and the attributes of <like>, deflated or as they are.
     */
    void Add(const ZipEntry& like, std::string_view bytes, bool deflated);
    /**
     * Writes the list of entries: without it the file is none.
     */
    void Finish();

  private:
    std::string name_;
    std::ofstream file_;
    std::uint64_t written_ = 0;
    std::vector<ZipEntry> entries_;
  };

  /**
   * Unpacks all of the zip file into <folder>. Failure for a name that leads out of it.
   */
  void Unzip(const fs::path& path, const fs::path& folder);
} // namespace scfa::replays
