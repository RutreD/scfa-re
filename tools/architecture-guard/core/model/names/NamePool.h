// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Each text once, and a small number for it: facts hold and compare numbers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace architecture_guard
{
  enum class Name : std::uint32_t
  {
  };

  /**
   * Each text once. A pool that is moved keeps its texts where they are.
   */
  class NamePool
  {
  public:
    NamePool() = default;
    NamePool(NamePool&&) = default;
    NamePool& operator=(NamePool&&) = default;
    NamePool(const NamePool&) = delete; ///< The numbers point into the texts of this pool.
    NamePool& operator=(const NamePool&) = delete;

    /**
     * Takes a copy of `text` when it is new.
     */
    Name Keep(std::string_view text);
    /**
     * Takes no copy: `text` has to stay where it is for as long as the pool is asked.
     */
    Name Refer(std::string_view text);
    std::string_view Spelled(Name name) const;
    /**
     * How many texts there are. Their numbers count from 0.
     */
    std::size_t Size() const;

  private:
    std::deque<std::string> copies_; ///< A deque leaves each text where it is.
    std::vector<std::string_view> texts_;
    std::unordered_map<std::string_view, std::uint32_t> numbers_;
  };
} // namespace architecture_guard
