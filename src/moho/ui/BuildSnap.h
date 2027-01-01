// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ui_SnapBlockedBuildings`): where a building goes when the place under the cursor
// is taken by another one. A place that can be built on is never changed. A blocked one gives way to the nearest place
// beside a neighbour, first one that gains adjacency; the cursor decides the side. Only places without a gap are
// offered: along the common edge the smaller building stands a multiple of its own size from a corner, so four storages
// fit on each side of a tech 3 generator, whatever the order they are placed in. (Half a cell stays between two whose
// skirts are half a cell apart on the build grid; the game counts that as touching.)

#include <optional>
#include <span>
#include <vector>

#include "moho/math/Vector3f.h"
#include "scfa/core/containers/Rect2.h"

namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  class CWldSession;
  struct RUnitBlueprint;
} // namespace moho

namespace moho::build_snap
{
  /**
   * A structure, or one that is queued, near the cursor.
   */
  struct Neighbour
  {
    scfa::Rect2f skirt;
    bool gains = false; // it and the new building would gain adjacency from each other, one way or both
  };

  /**
   * How far to move the building, in cells.
   */
  struct Shift
  {
    float x = 0.0f;
    float z = 0.0f;

    [[nodiscard]] bool operator==(const Shift& other) const = default;
  };

  /**
   * The engine's rule for adjacency (`Unit::OverlapsWith`): the skirts touch, and one edge lies within the other.
   */
  [[nodiscard]] bool Adjacent(const scfa::Rect2f& a, const scfa::Rect2f& b) noexcept;

  /**
   * How far a building whose skirt would be `wanted` may be moved: past the edge of the largest neighbour in its way.
   * 0 where none is.
   */
  [[nodiscard]] float Reach(const scfa::Rect2f& wanted, std::span<const Neighbour> neighbours) noexcept;

  /**
   * The places for a building whose skirt would be `wanted`, the best first; none unless a neighbour is in its way.
   * `cursor` is how far the cursor is from the middle of the place it picked, less than a cell. The ground, the map's
   * edge and what is not in `neighbours` are for the caller to check.
   */
  [[nodiscard]]
  std::vector<Shift> Places(const scfa::Rect2f& wanted, Shift cursor, std::span<const Neighbour> neighbours);

  /**
   * Whether a structure gains adjacency from another, by their blueprints as Lua has them: FAF's `Adjacency` names what
   * one gives, and `/lua/sim/AdjacencyBuffFunctions.lua` says who can use it. A name of a mod's own counts for
   * everybody.
   */
  [[nodiscard]] bool Gains(const LuaPlus::LuaObject& receiver, const LuaPlus::LuaObject& giver);

  /**
   * Where the building goes with the cursor at `cursor`, as the middle of its footprint on the ground. Nothing with the
   * switch off, where the place can be built on or only the ground is in the way, and where no place beside a neighbour
   * is free. Nor for fingers, whose controls put a building where it is tapped (docs/playing/TOUCH_CONTROLS.md).
   * `withinBuildDistance`: only places that every selected unit reaches from where it stands.
   */
  [[nodiscard]] std::optional<moho::math::Vector3f> PlaceFor(
    CWldSession& session,
    const RUnitBlueprint& blueprint,
    const moho::math::Vector3f& cursor,
    bool withinBuildDistance
  );
} // namespace moho::build_snap
