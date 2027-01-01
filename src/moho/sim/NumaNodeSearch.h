// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The `/NUMA` node search from CSimDriver::ThreadCreateSim, without the OS calls, so
// tests/sim/NumaNodeSearchTests.cpp can run it with any processor count (issue #639).

#include <cstdint>

namespace moho
{
  /**
   * Processors the search looks at: one 64-bit node mask covers no more.
   */
  inline constexpr std::uint32_t kNumaSearchMaxProcessors = 64;

  /**
   * Walks processors until one reports a node whose mask overlaps the first of the low 32 processors `processAffinity`
   * allows, and returns that node's mask limited to `processAffinity`; 0 when none does.
   */
  template <class NodeOf, class MaskOf>
  [[nodiscard]] std::uint64_t FindNumaNodeMask(
    const std::uint32_t processorCount,
    const std::uint64_t processAffinity,
    NodeOf&& nodeOf,
    MaskOf&& maskOf
  )
  {
    const std::uint32_t count = processorCount < kNumaSearchMaxProcessors ? processorCount : kNumaSearchMaxProcessors;
    for (std::uint32_t processor = 0; processor < count; ++processor) {
      std::uint8_t node = 0;
      if (!nodeOf(static_cast<std::uint8_t>(processor), &node) || node == 0xFF) {
        continue;
      }
      std::uint64_t nodeMask = 0;
      if (!maskOf(node, &nodeMask)) {
        continue;
      }

      nodeMask &= processAffinity;

      int firstAllowed = 0;
      while (firstAllowed < 32 && ((std::uint64_t{1} << firstAllowed) & processAffinity) == 0) {
        ++firstAllowed;
      }
      if (firstAllowed < 32 && (nodeMask & (std::uint64_t{1} << firstAllowed)) != 0) {
        return nodeMask;
      }
    }
    return 0;
  }
} // namespace moho
