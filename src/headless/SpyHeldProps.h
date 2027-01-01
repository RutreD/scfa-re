// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <unordered_set>

#include "remote/VisibilityOracle.h"

// Added in our engine implementation, server mode: what `--spy` (ReplayViewFrameStats.h) knows of the props one view
// holds. A client keeps a destroyed prop until its army sees the spot, so its record stays in the view's frames after
// the oracle has stopped publishing it. That is right only for a prop the view already held: one that comes to it when
// it is destroyed, or later, tells of something the view never saw.

namespace scfa::headless
{
  class CSpyHeldProps
  {
  public:
    /**
     * Whether the view may hold the entity `id` this beat; `seen`: the oracle lets it have the entity.
     */
    [[nodiscard]] bool MayHold(
      const std::uint32_t id,
      const remote::SEntityFacts& facts,
      const bool seen
    )
    {
      if (facts.kind != remote::SEntityFacts::EKind::Prop) {
        return seen;
      }
      return Keep(id, seen || (facts.destroyed && mBefore.contains(id)));
    }

    /**
     * The same for a prop the sim no longer has: only one the view held the beat before.
     */
    [[nodiscard]] bool MayHoldGone(
      const std::uint32_t id
    )
    {
      return Keep(id, mBefore.contains(id));
    }

    /**
     * Every record of the view's frame has been asked about.
     */
    void EndBeat()
    {
      mBefore.swap(mNow);
      mNow.clear();
    }

  private:
    bool Keep(
      const std::uint32_t id,
      const bool may
    )
    {
      if (may) {
        mNow.insert(id);
      }
      return may;
    }

    std::unordered_set<std::uint32_t> mBefore; // the props it rightly held the beat before, the sim's ids
    std::unordered_set<std::uint32_t> mNow;
  };
} // namespace scfa::headless
