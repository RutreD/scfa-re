// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): X87Files.h.

#include "X87Files.h"

#include "X87Cases.h"

#include <cstdio>
#include <filesystem>
#include <format>
#include <print>
#include <random>
#include <system_error>

namespace x87_reference
{
  namespace
  {
    class DiskFiles final : public Files
    {
    public:
      bool Create(
        const std::string& name
      ) override
      {
        mFile = std::fopen(name.c_str(), "wbx"); // "x" refuses a file that exists
        return mFile != nullptr;
      }

      std::size_t Append(
        const std::string_view text
      ) override
      {
        return std::fwrite(text.data(), 1, text.size(), mFile);
      }

      bool Close() override
      {
        return std::fclose(mFile) == 0;
      }

      std::string Rename(
        const std::string& from,
        const std::string& to
      ) override
      {
        std::error_code error;
        std::filesystem::rename(from, to, error);
        return error ? error.message() : "";
      }

      bool Remove(
        const std::string& name
      ) override
      {
        std::error_code error;
        return std::filesystem::remove(name, error);
      }

      bool IsFolder(
        const std::string& path
      ) override
      {
        std::error_code error;
        return std::filesystem::is_directory(std::filesystem::symlink_status(path, error));
      }

    private:
      std::FILE* mFile = nullptr;
    };

    /**
     * The name a file has until it is complete, or "" when it cannot be created. A name of its own each time: two
     * writers of a path never share a file.
     */
    [[nodiscard]] std::string CreateUnfinished(
      Files& files,
      const std::string& path
    )
    {
      if (path.empty()) {
        return "";
      }
      std::random_device random;
      std::string name = std::format("{}.{:08x}{:08x}.unfinished", path, random(), random());
      return files.Create(name) ? name : "";
    }
  } // namespace

  Files& Disk()
  {
    static DiskFiles files;
    return files;
  }

  bool WriteFile(
    Files& files,
    const std::string& path,
    const std::string_view text
  )
  {
    const std::string unfinished = CreateUnfinished(files, path);
    if (unfinished.empty()) {
      return false;
    }
    const bool written = files.Append(text) == text.size();
    const bool stored = files.Close(); // also after a failure, before the file is removed
    if (!written || !stored) {
      static_cast<void>(files.Remove(unfinished));
      return false;
    }
    const std::string error = files.Rename(unfinished, path);
    if (!error.empty()) {
      std::println(stderr, "{} is complete, but cannot be renamed: {}", unfinished, error);
    }
    return error.empty();
  }

  bool CanWriteFile(
    Files& files,
    const std::string& path
  )
  {
    const std::string unfinished = CreateUnfinished(files, path);
    if (unfinished.empty()) {
      return false;
    }
    const bool closed = files.Close();
    // A link takes the new file's place itself, whatever it leads to.
    return files.Remove(unfinished) && closed && !files.IsFolder(path);
  }

  std::string ResultPath(
    const std::string& folder,
    const std::string_view name,
    const bool rehearsal
  )
  {
    return std::format("{}/{}{}.txt", folder, rehearsal ? "rehearsal-" : "", name);
  }

  std::string ResultMark(
    const bool rehearsal
  )
  {
    return rehearsal ? std::format("{}\n", kRehearsalLine) : "";
  }

  int WriteComputed(
    Files& files,
    const std::vector<std::string>& paths,
    const std::function<std::optional<std::vector<std::string>>()>& compute
  )
  {
    for (const std::string& path : paths) {
      if (!CanWriteFile(files, path)) {
        std::println(stderr, "cannot write {}", path);
        return 1;
      }
    }
    const std::optional<std::vector<std::string>> texts = compute();
    if (!texts || texts->size() != paths.size()) {
      return 2;
    }
    int status = 0;
    for (std::size_t i = 0; i < paths.size(); ++i) {
      if (!WriteFile(files, paths[i], (*texts)[i])) {
        std::println(stderr, "cannot write {}", paths[i]);
        status = 1;
      }
    }
    return status;
  }

  int WriteResults(
    Files& files,
    const std::string& folder,
    const std::vector<std::string>& names,
    const bool rehearsal,
    const std::function<std::optional<std::vector<std::string>>()>& compute
  )
  {
    if (folder.empty()) {
      std::println(stderr, "no folder for the results");
      return 1;
    }
    std::vector<std::string> paths;
    for (const std::string& name : names) {
      paths.push_back(ResultPath(folder, name, rehearsal));
    }
    return WriteComputed(files, paths, [&] {
      std::optional<std::vector<std::string>> texts = compute();
      if (texts) {
        for (std::string& text : *texts) {
          text.insert(0, ResultMark(rehearsal));
        }
      }
      return texts;
    });
  }
} // namespace x87_reference
