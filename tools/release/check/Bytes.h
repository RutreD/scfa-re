// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/942

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::release
{
  using Words = std::vector<std::string>;

  /**
   * Why a file could not be looked at. Nothing is published then: what nobody looked at is not right.
   */
  class Failure : public std::runtime_error
  {
  public:
    using std::runtime_error::runtime_error;
  };

  /**
   * The number at <at>, low byte first, as the programs of every system that we release for have it.
   */
  template <std::unsigned_integral Whole>
  [[nodiscard]] Whole NumberAt(
    std::string_view bytes,
    std::uint64_t at
  )
  {
    if (at > bytes.size() || bytes.size() - at < sizeof(Whole)) {
      throw Failure(std::format("the file ends before the number at {}", at));
    }
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < sizeof(Whole); ++index) {
      value |= std::uint64_t{static_cast<unsigned char>(bytes[static_cast<std::size_t>(at) + index])} << (8 * index);
    }
    return static_cast<Whole>(value);
  }
} // namespace scfa::release
