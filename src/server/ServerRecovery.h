// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

// Added in our engine implementation (issue #196): the server's autosaves. `--autosave-beats N` has the server save
// its game every N beats into <out>/autosave (multiplayer saves, .scfamp); only the newest kAutosavesKept stay, so a
// game whose server stops unexpectedly can go on from the newest one (`--recover`).

namespace scfa::server
{
  /**
   * The autosaves kept: the newest, and the one before in case the newest was cut short.
   */
  inline constexpr std::size_t kAutosavesKept = 2;

  /**
   * The finished saves in `dir` (`.scfamp`; a save still being written ends in `.NEW`), newest first.
   */
  [[nodiscard]] inline std::vector<std::filesystem::path> AutosavesNewestFirst(
    const std::filesystem::path& dir
  )
  {
    struct SFound
    {
      std::filesystem::path path;
      std::filesystem::file_time_type written;
    };
    std::vector<SFound> found;
    std::error_code error;
    for (std::filesystem::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
      std::error_code typeError;
      if (!it->is_regular_file(typeError) || it->path().extension() != ".scfamp") {
        continue;
      }
      std::error_code timeError;
      const std::filesystem::file_time_type written = it->last_write_time(timeError);
      if (!timeError) {
        found.push_back({it->path(), written});
      }
    }
    std::sort(found.begin(), found.end(), [](const SFound& a, const SFound& b) {
      return a.written != b.written ? a.written > b.written : a.path.filename() > b.path.filename();
    });
    std::vector<std::filesystem::path> out;
    out.reserve(found.size());
    for (SFound& one : found) {
      out.push_back(std::move(one.path));
    }
    return out;
  }

  /**
   * Removes all but the newest `keep` saves in `dir`; a file that can't go stays (the next autosave tries again).
   */
  inline void KeepNewestAutosaves(
    const std::filesystem::path& dir,
    const std::size_t keep
  )
  {
    const std::vector<std::filesystem::path> saves = AutosavesNewestFirst(dir);
    for (std::size_t i = keep; i < saves.size(); ++i) {
      std::error_code error;
      std::filesystem::remove(saves[i], error);
    }
  }
} // namespace scfa::server
