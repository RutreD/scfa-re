// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace moho
{
  /**
   * The live segments of one trail buffer: the first, and how many.
   */
  struct TrailRun
  {
    std::uint32_t first = 0U;
    std::uint32_t count = 0U;
  };

  /**
   * Places the segments of a bucket's buffers in sheets of at most `capacity`. The shared indices draw a sheet's last
   * segment first, so each buffer goes in front of the ones before it: the order of one draw for each buffer.
   *
   * open(segments) starts a sheet that gets exactly that many and may fail; copy(buffer, from, to, count) fills it;
   * close(segments) ends it.
   */
  template <class Open, class Copy, class Close>
  [[nodiscard]] bool GatherTrailRuns(
    const std::span<const TrailRun> runs,
    const std::uint32_t capacity,
    const Open& open,
    const Copy& copy,
    const Close& close
  )
  {
    std::uint64_t left = 0U;
    for (const TrailRun& run : runs) {
      left += run.count;
    }
    std::uint32_t size = 0U; // of the open sheet
    std::uint32_t room = 0U; // its segments still to fill, from the back
    for (std::size_t buffer = 0U; buffer < runs.size(); ++buffer) {
      std::uint32_t remaining = runs[buffer].count;
      while (remaining > 0U) {
        if (room == 0U) {
          size = static_cast<std::uint32_t>(std::min<std::uint64_t>(left, capacity));
          if (!open(size)) {
            return false;
          }
          room = size;
        }
        const std::uint32_t take = std::min(remaining, room);
        remaining -= take;
        room -= take;
        left -= take;
        copy(buffer, runs[buffer].first + remaining, room, take);
        if (room == 0U) {
          close(size);
        }
      }
    }
    return true;
  }
} // namespace moho
