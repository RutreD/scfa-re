// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the picture stored in a map file (256 pixels a side) made sharp at a larger size.
// The stored picture gives the colours, what its author drew with trees, snow and shallows; the map painted from its
// heights and layers (MapPainter.h) gives what is finer than a stored pixel: cliffs, ramps, shores.

#include <cstdint>
#include <functional>
#include <vector>

#include "moho/render/mappicture/MapPictureFile.h"

namespace moho::mappicture
{
  /**
   * The side of the sharp picture for a stored one `stored` pixels wide that covers `covered` pixels of the display: a
   * few steps, whole multiples of the stored side, up to kMostSide. 0 when the stored picture has pixels enough.
   */
  [[nodiscard]] int SideFor(int stored, float covered);

  /**
   * Whether the stored picture shows the ground that was painted from the map, both `side` squared: their edges lie in
   * the same places. A map may hold any picture: a generated one that hides its ground until the match has an empty
   * one, and must not be given away.
   */
  [[nodiscard]] bool
  ShowsTheGround(const std::vector<std::uint32_t>& stored, const std::vector<std::uint32_t>& painted, int side);

  /**
   * Does rows [0, count) in parts, `part(first, last)`, on as many threads as it has, and returns when all are done:
   * false when the work was given up.
   */
  using RowRunner = std::function<bool(int count, const std::function<void(int first, int last)>& part)>;

  /**
   * The sharp picture of a map, `side` squared (SideFor of the stored side); false when the stored picture isn't square
   * or doesn't show the ground (ShowsTheGround), or when the work was given up.
   */
  [[nodiscard]] bool Sharpen(
    const MapPictureFile& file,
    const GroundColour::Colours& colours,
    int side,
    const RowRunner& run,
    std::vector<std::uint32_t>& out
  );
} // namespace moho::mappicture
