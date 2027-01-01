// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/cpp/JoinedLines.h"

#include <algorithm>

namespace architecture_guard
{
  bool IsSpace(
    const char c
  )
  {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r';
  }

  JoinedLines::JoinedLines(
    std::string_view text
  )
  {
    if (text.contains('\r')) {
      ended_ = text;
      for (std::size_t at = 0; at < ended_.size(); ++at) {
        if (ended_[at] == '\r' && !text.substr(at).starts_with("\r\n")) {
          ended_[at] = '\n';
        }
      }
      text = ended_;
    }
    std::size_t from = 0;
    for (auto slash = text.find('\\'); slash != std::string_view::npos; slash = text.find('\\', slash + 1)) {
      auto end = slash + 1;
      while (end < text.size() && IsSpace(text[end])) { // compilers forgive spaces there
        ++end;
      }
      if (end < text.size() && text[end] == '\n') {
        joined_ += text.substr(from, slash - from);
        joints_.push_back(joined_.size());
        from = end + 1;
      }
    }
    if (from != 0) {
      joined_ += text.substr(from);
    }
    text_ = from == 0 ? text : std::string_view(joined_);
  }

  std::string_view JoinedLines::Text() const
  {
    return text_;
  }

  int JoinedLines::LineAt(
    const std::size_t at
  )
  {
    line_ += static_cast<int>(std::ranges::count(text_.substr(at_, at - at_), '\n'));
    for (; joint_ < joints_.size() && joints_[joint_] <= at; ++joint_) {
      ++line_;
    }
    at_ = at;
    return line_;
  }

  bool JoinedLines::IsJoinedWithin(
    const std::size_t from,
    const std::size_t end
  ) const
  {
    const auto joint = std::ranges::upper_bound(joints_, from);
    return joint != joints_.end() && *joint < end;
  }
} // namespace architecture_guard
