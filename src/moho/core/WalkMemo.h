// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation: whether the walks below load ahead.
   */
  extern bool sim_WalkMemo;

  /**
   * Added in our engine implementation (`sim_WalkMemo`): the order a list was walked in last time, so a walk can tell
   * what comes a few places ahead and load it before it gets there. The notes are only ever given to the prefetch
   * instruction: it does not matter when an object in them is gone or the order changed.
   */
  class CWalkMemo
  {
  public:
    void Begin() noexcept
    {
      mLast.swap(mNow);
      mNow.clear();
      mAt = 0u;
    }

    /**
     * Notes `object` and returns what came `ahead` places behind it last time, or null.
     */
    [[nodiscard]] const void* Visit(
      const void* const object,
      const std::size_t ahead
    )
    {
      mNow.push_back(object);
      constexpr std::size_t kSearch = 16u; // a few objects came or went: find the place again
      for (std::size_t k = 0u; k < kSearch && mAt + k < mLast.size(); ++k) {
        if (mLast[mAt + k] == object) {
          mAt += k + 1u;
          const std::size_t at = mAt - 1u + ahead;
          return at < mLast.size() ? mLast[at] : nullptr;
        }
      }
      return nullptr;
    }

    /**
     * Asks for the cache lines at `offsets` behind `object`.
     */
    template <std::size_t N>
    static void Load(
      const void* const object,
      const std::size_t (&offsets)[N]
    ) noexcept
    {
      if (object != nullptr) {
        for (const std::size_t offset : offsets) {
          __builtin_prefetch(static_cast<const char*>(object) + offset, 0, 2);
        }
      }
    }

  private:
    std::vector<const void*> mLast;
    std::vector<const void*> mNow;
    std::size_t mAt = 0u;
  };
} // namespace moho
