// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>

namespace scfa::remote::client
{
  /**
   * Added in our engine implementation (issue #720): while a game waits for its players, one that comes to its host
   * again gets the game's start again. The first beat's view and Lua are taken once, as their sounds, effects and
   * script calls would otherwise happen twice. Later in a game every message counts.
   */
  class CStartOnce
  {
  public:
    [[nodiscard]] bool TakesView(
      const std::uint32_t beat
    ) noexcept
    {
      return Takes(mView, beat);
    }
    [[nodiscard]] bool TakesLua(
      const std::uint32_t beat
    ) noexcept
    {
      return Takes(mLua, beat);
    }

    /**
     * What is held isn't what the host sent (issue #721): the start asked for again counts.
     */
    void TakeAgain() noexcept
    {
      mGoesOn = true;
    }

  private:
    [[nodiscard]] bool Takes(
      std::optional<std::uint32_t>& first,
      const std::uint32_t beat
    ) noexcept
    {
      if (!first) {
        first = beat;
        return true;
      }
      mGoesOn = mGoesOn || beat != *first;
      return mGoesOn;
    }

    std::optional<std::uint32_t> mView; // the first one's beat
    std::optional<std::uint32_t> mLua;
    bool mGoesOn = false; // another beat has come, or the first is wanted again
  };
} // namespace scfa::remote::client
