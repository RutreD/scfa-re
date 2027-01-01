// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/model/names/NamePool.h"

namespace architecture_guard
{
  Name NamePool::Keep(
    const std::string_view text
  )
  {
    const auto known = numbers_.find(text);
    return known != numbers_.end() ? Name{known->second} : Refer(copies_.emplace_back(text));
  }

  Name NamePool::Refer(
    const std::string_view text
  )
  {
    const auto [known, isNew] = numbers_.try_emplace(text, static_cast<std::uint32_t>(texts_.size()));
    if (isNew) {
      texts_.push_back(text);
    }
    return Name{known->second};
  }

  std::string_view NamePool::Spelled(
    const Name name
  ) const
  {
    return texts_[static_cast<std::uint32_t>(name)];
  }

  std::size_t NamePool::Size() const
  {
    return texts_.size();
  }
} // namespace architecture_guard
