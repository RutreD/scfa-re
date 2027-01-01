// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): how scfa_x87_oracle and scfa_x87_hard_cases write what took them hours. Not part of the
// comparison with Intel, which only reads.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace x87_reference
{
  /**
   * What writing needs of a disk. The tests give one in memory: tests/x87_soft/X87FilesTests.cpp.
   */
  class Files
  {
  public:
    virtual ~Files() = default;

    /**
     * Creates `name` and opens it; false when it exists or its folder takes none. One file is open at a time.
     */
    [[nodiscard]] virtual bool Create(const std::string& name) = 0;
    /**
     * @return How many bytes of `text` the open file took.
     */
    [[nodiscard]] virtual std::size_t Append(std::string_view text) = 0;
    /**
     * Closes the open file. False when something of it was not stored: a full disk may tell only now.
     */
    [[nodiscard]] virtual bool Close() = 0;
    /**
     * Gives `from` the name `to`, in the place of what has it. @return Why not, or "".
     */
    [[nodiscard]] virtual std::string Rename(const std::string& from, const std::string& to) = 0;
    [[nodiscard]] virtual bool Remove(const std::string& name) = 0;
    /**
     * Whether `path` is a folder itself; a link to one is not.
     */
    [[nodiscard]] virtual bool IsFolder(const std::string& path) = 0;
  };

  [[nodiscard]] Files& Disk();

  /**
   * Replaces the file only once all of the text is written: a failure keeps the old one. A complete text that cannot
   * take the name stays beside it, and a message names it: it may be the result of hours.
   */
  [[nodiscard]] bool WriteFile(Files& files, const std::string& path, std::string_view text);
  /**
   * Whether `WriteFile` can write there now. Leaves no file and changes none.
   */
  [[nodiscard]] bool CanWriteFile(Files& files, const std::string& path);

  /**
   * The name of a result in `folder`. A rehearsal has names of its own, so that it never takes the place of what an
   * Intel CPU recorded.
   */
  [[nodiscard]] std::string ResultPath(const std::string& folder, std::string_view name, bool rehearsal);
  /**
   * The first line of a result's text: every rehearsal is marked, whatever processor it ran on.
   */
  [[nodiscard]] std::string ResultMark(bool rehearsal);

  /**
   * Runs `compute`, which may take hours, only when all `paths` can be written, and then writes its texts, one for
   * each path. One that cannot be written does not stop the others.
   * @return 0, or 1 when a file cannot be written, or 2 when `compute` gives nothing.
   */
  [[nodiscard]] int WriteComputed(
    Files& files,
    const std::vector<std::string>& paths,
    const std::function<std::optional<std::vector<std::string>>()>& compute
  );

  /**
   * `WriteComputed` for the results `names` in `folder`. A rehearsal gets its names and its mark here, so that no
   * caller can forget one.
   */
  [[nodiscard]] int WriteResults(
    Files& files,
    const std::string& folder,
    const std::vector<std::string>& names,
    bool rehearsal,
    const std::function<std::optional<std::vector<std::string>>()>& compute
  );
} // namespace x87_reference
