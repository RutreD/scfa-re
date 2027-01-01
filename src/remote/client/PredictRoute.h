// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

// Added in our engine implementation, server mode (issue #795): the route a server-mode client guesses for one of its
// own units the moment the player orders it, before the server's route for the order comes (wire/PathLane.h). A search
// on the map's cells, round what the client knows stands in the way (blocking terrain, slopes and water from the map,
// the structures it sees), from the unit's place to the order's point. The unit's prediction steers along it until the
// server's own route takes over (OwnUnitPredictor.h).
//
// Cells are the sim's: a footprint of `sizeX` x `sizeZ` cells stands at origin cell (x, z) and covers x .. x + sizeX -
// 1; its centre is (x + sizeX / 2, z + sizeZ / 2). Pure logic on a passability test, for the unit tests.

namespace scfa::remote::client
{
  /**
   * Whether a unit's footprint may stand with its origin at cell (x, z).
   */
  using CellPassable = std::function<bool(std::int32_t x, std::int32_t z)>;

  inline constexpr std::size_t kMostExpanded = 4000;

  struct SRouteRequest
  {
    float fromX = 0.0f;
    float fromZ = 0.0f;
    float toX = 0.0f;
    float toZ = 0.0f;
    std::int32_t sizeX = 1; // the unit's footprint in cells
    std::int32_t sizeZ = 1;
    std::size_t mostExpanded = kMostExpanded; // it gives up past this many cells and goes to the nearest it reached
    std::size_t* expanded = nullptr;          // gets how many cells it took
  };

  enum class ERouteResult : std::uint8_t
  {
    Straight, // nothing in the way: no route needed
    Found,    // a route to the order's point
    Nearest,  // the point can't be reached: a route to the nearest cell it can reach
    None,     // the unit's own cell is blocked all round
    Partial,  // the search ran out before reaching the point: a route to the nearest cell reached, then the point
  };

  inline constexpr std::size_t kMostGuessedCorners = 16;

  /**
   * The corners (world x, z) to go by from the unit's place to the order's point, the order's point last (with Found
   * and Partial), at most kMostGuessedCorners; empty with Straight and None.
   */
  ERouteResult
  PlanRoute(const SRouteRequest& request, const CellPassable& passable, std::vector<std::array<float, 2>>& corners);

  /**
   * Whether a footprint of `sizeX` x `sizeZ` cells has the same origin cell standing at (ax, az) and at (bx, bz).
   */
  [[nodiscard]] bool
  SameOriginCell(std::int32_t sizeX, std::int32_t sizeZ, float ax, float az, float bx, float bz) noexcept;

  /**
   * A blueprint's occupy rect: its centre's offset from the unit and its half sizes, in world units.
   */
  struct SOccupyRect
  {
    float centerX = 0.0f;
    float centerZ = 0.0f;
    float halfX = 0.0f;
    float halfZ = 0.0f;
  };

  /**
   * Cells x0 .. x1 - 1 by z0 .. z1 - 1.
   */
  struct SCellRect
  {
    std::int32_t x0 = 0;
    std::int32_t z0 = 0;
    std::int32_t x1 = 0;
    std::int32_t z1 = 0;
  };

  /**
   * The cells a structure standing at (x, z) takes, as the sim marks them: each of its blueprint's occupy rects, or
   * with none, its `sizeX` x `sizeZ` footprint. Written to `out`, which is cleared first.
   */
  void StructureCells(
    std::int32_t sizeX,
    std::int32_t sizeZ,
    const std::vector<SOccupyRect>& rects,
    float x,
    float z,
    std::vector<SCellRect>& out
  );

  /**
   * Whether any of the cells x0 .. x1 - 1 by z0 .. z1 - 1 is a structure's.
   */
  using CellsTaken = std::function<bool(const SCellRect& cells)>;

  /**
   * Whether a unit of `sizeX` x `sizeZ` cells going from (fromX, fromZ) by the points of `way` comes within two cells
   * of a structure. Between buildings the server may take another gap, or the unit bumps into one.
   */
  [[nodiscard]] bool PassesStructures(
    std::int32_t sizeX,
    std::int32_t sizeZ,
    float fromX,
    float fromZ,
    const std::vector<std::array<float, 2>>& way,
    const CellsTaken& taken
  );

  inline constexpr std::uint8_t kTakenTerrain = 1u; // a structure takes the cell's ground (land, seabed, sub caps)
  inline constexpr std::uint8_t kTakenWater = 2u;   // a structure takes the cell's water surface

  /**
   * The layers (kTakenTerrain, kTakenWater) a structure with these occupancy caps takes.
   */
  [[nodiscard]] std::uint8_t TakenLayers(std::uint8_t structureCaps) noexcept;

  /**
   * What a mover keeps of its caps on a cell whose layers `taken` structures hold: the ground takes land and seabed
   * (unless the mover ignores structures), the water surface takes water.
   */
  [[nodiscard]] std::uint8_t CapsLeft(std::uint8_t caps, std::uint8_t taken, bool ignoresStructures) noexcept;
} // namespace scfa::remote::client
