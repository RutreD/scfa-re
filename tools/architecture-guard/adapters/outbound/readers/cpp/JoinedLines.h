// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A text as a compiler sees it, and the lines it had: `\r` alone ends a line too, and a line that ends in `\` is joined
// to the next.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace architecture_guard
{
  /**
   * Whether `c` is a space that does not end a line.
   */
  bool IsSpace(char c);

  class JoinedLines
  {
  public:
    explicit JoinedLines(std::string_view text);
    JoinedLines(const JoinedLines&) = delete; ///< The text may lie in this one.
    JoinedLines& operator=(const JoinedLines&) = delete;

    std::string_view Text() const;
    /**
     * Moves on to `at`, which never lies before the last one, and returns its line.
     */
    int LineAt(std::size_t at);
    /**
     * Whether a line was joined to the next between the signs of `from` to `end`.
     */
    bool IsJoinedWithin(std::size_t from, std::size_t end) const;

  private:
    std::string ended_;
    std::string joined_;
    std::string_view text_;
    std::vector<std::size_t> joints_; ///< Where in the joined text a line went on.
    std::size_t at_ = 0;
    std::size_t joint_ = 0;
    int line_ = 1;
  };
} // namespace architecture_guard
