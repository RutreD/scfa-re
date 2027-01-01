// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/FarTreeChoice.h"

#include <algorithm>
#include <bit>
#include <cstdint>

namespace moho::fartrees
{
  bool IsTreeModel(
    const std::string_view blueprintId
  ) noexcept
  {
    constexpr std::string_view kTrees = "/props/trees/";
    return !std::ranges::search(blueprintId, kTrees, [](const char a, const char b) {
      return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
    }).empty();
  }

  float Turn(
    const float x,
    const float z
  ) noexcept
  {
    // Trees stand on no grid, so the bits of a place are mixed until near ones share none.
    std::uint32_t mixed = std::bit_cast<std::uint32_t>(x) * 0x9E3779B1U ^ std::bit_cast<std::uint32_t>(z) * 0x85EBCA77U;
    mixed = (mixed ^ (mixed >> 15U)) * 0xC2B2AE3DU;
    mixed = (mixed ^ (mixed >> 13U)) * 0x27D4EB2FU;
    mixed ^= mixed >> 16U;
    return static_cast<float>(mixed >> 8U) / 16777216.0f;
  }
} // namespace moho::fartrees
