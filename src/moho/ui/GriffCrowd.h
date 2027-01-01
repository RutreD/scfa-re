// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): Griff Enhanced's tap in a crowd (docs/playing/TOUCH_CONTROLS.md,
// "Griff Enhanced"): where units of several kinds stand under a fingertip, a tap takes the nearest, and a further tap
// there the nearest of another kind. The game finds the units (src/moho/ui/Griff.cpp); here the choice alone, for its
// tests (tests/touch/GriffCrowdTests.cpp).

#include <algorithm>
#include <optional>
#include <vector>

#include "moho/ui/GriffPlace.h"

namespace moho::griff::crowd
{
  /**
   * One of one's own units under a finger: its id, what stands for its kind, and its middle from the finger's place.
   */
  struct Unit
  {
    int id = 0;
    const void* kind = nullptr;
    float x = 0;
    float y = 0;
  };

  /**
   * Where a further tap comes down while `unit` is the one selected, from its middle.
   */
  struct FurtherTap
  {
    int unit = 0;
    float x = 0;
    float y = 0;

    /**
     * The unit's box on the screen (`units`, its middle at `middleX`, `middleY`) with that place and `reach` around
     * it, for the handle, which stands beside the box: there it would take the tap.
     */
    [[nodiscard]] place::Box KeptClear(
      const place::Box& units,
      const float middleX,
      const float middleY,
      const float reach
    ) const
    {
      return place::Box{
        std::min(units.left, middleX + x - reach),
        std::min(units.top, middleY + y - reach),
        std::max(units.right, middleX + x + reach),
        std::max(units.bottom, middleY + y + reach)
      };
    }
  };

  /**
   * The further tap after one that selected `unit` of those under it; none where they are all of its kind.
   */
  [[nodiscard]] inline std::optional<FurtherTap> FurtherTapFor(
    const std::vector<Unit>& under,
    const int unit
  )
  {
    const auto at = std::find_if(under.begin(), under.end(), [unit](const Unit& one) {
      return one.id == unit;
    });
    if (at == under.end() || std::all_of(under.begin(), under.end(), [at](const Unit& one) {
      return one.kind == at->kind;
    })) {
      return std::nullopt;
    }
    return FurtherTap{unit, -at->x, -at->y};
  }

  /**
   * The kinds that the taps on one crowd have had.
   */
  class Choice
  {
  public:
    /**
     * What a tap selects instead of what FAF's cursor is on, with the units under it (the nearest first) and the only
     * unit selected, if it is one alone. Nothing where it is no further tap, which is one on that unit, or one after
     * another that selected it here; nor where no unit of another kind is under it.
     */
    [[nodiscard]] std::optional<int> Next(
      const std::vector<Unit>& under,
      const std::optional<int> selected
    )
    {
      const auto at = std::find_if(under.begin(), under.end(), [selected](const Unit& unit) {
        return unit.id == selected;
      });
      const bool goesOn = selected.has_value() && selected == mLast;
      mLast.reset();
      if (at == under.end() || !(goesOn || at == under.begin())) {
        return std::nullopt;
      }
      if (!goesOn) {
        mHad.clear();
      }
      mHad.push_back(at->kind);
      mLast = NearestOfAnotherKind(under);
      if (!mLast.has_value()) {
        // Every kind there had its turn: from the start, but for the one selected.
        mHad = {at->kind};
        mLast = NearestOfAnotherKind(under);
      }
      return mLast;
    }

  private:
    [[nodiscard]] std::optional<int> NearestOfAnotherKind(
      const std::vector<Unit>& under
    ) const
    {
      for (const Unit& unit : under) {
        if (std::find(mHad.begin(), mHad.end(), unit.kind) == mHad.end()) {
          return unit.id;
        }
      }
      return std::nullopt;
    }

    std::vector<const void*> mHad;
    /**
     * What the last such tap selected.
     */
    std::optional<int> mLast;
  };
} // namespace moho::griff::crowd
