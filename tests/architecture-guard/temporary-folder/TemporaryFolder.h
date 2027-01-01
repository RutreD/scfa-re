// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A folder on the disk for the few tests that are about files. It is removed with the test. What is in a file is tested
// in memory, because each written byte wears out the disk of whoever runs the tests.
#pragma once

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace architecture_guard
{
  /**
   * What the tests of one program may write by `TemporaryFolder::Write` in all.
   */
  constexpr std::size_t kMostBytesOfAllTests = 4096;

  class TemporaryFolder
  {
  public:
    TemporaryFolder()
      : path_(std::filesystem::temp_directory_path() / ("architecture-guard-" + std::to_string(std::random_device{}())))
    {
      std::filesystem::create_directories(path_);
    }

    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;

    ~TemporaryFolder()
    {
      std::error_code why;
      std::filesystem::remove_all(path_, why);
    }

    const std::filesystem::path& Path() const
    {
      return path_;
    }

    /**
     * @param name From the folder, in UTF-8.
     */
    std::filesystem::path Write(
      const std::string_view name,
      const std::string_view text
    ) const
    {
      if (text.size() > kMostBytesOfAllTests - written_) {
        throw std::length_error("The tests write too much to the disk: test the bytes in memory.");
      }
      written_ += text.size();
      const auto file = path_ / std::filesystem::path(std::u8string(name.begin(), name.end()));
      std::filesystem::create_directories(file.parent_path());
      std::ofstream(file, std::ios::binary) << text;
      return file;
    }

  private:
    static inline std::size_t written_ = 0;

    std::filesystem::path path_;
  };
} // namespace architecture_guard
