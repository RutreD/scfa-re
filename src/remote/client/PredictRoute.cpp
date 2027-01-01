// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/PredictRoute.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <utility>

namespace scfa::remote::client
{
  namespace
  {
    struct SCell
    {
      std::int32_t x = 0;
      std::int32_t z = 0;

      [[nodiscard]] bool operator==(const SCell& other) const noexcept = default;
    };

    [[nodiscard]] std::uint64_t Key(
      const SCell cell
    ) noexcept
    {
      return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cell.x)) << 32) |
        static_cast<std::uint32_t>(cell.z);
    }

    /**
     * To the nearest cell, ties to even, as the sim's footprints round (RUnitBlueprint::GetFootprintRect).
     */
    [[nodiscard]] std::int32_t Round(
      const float value
    ) noexcept
    {
      return static_cast<std::int16_t>(std::lrintf(value));
    }

    /**
     * The origin cell of a footprint centred at a world point, as the sim places one.
     */
    [[nodiscard]] SCell OriginAt(
      const float x,
      const float z,
      const SRouteRequest& request
    ) noexcept
    {
      return {Round(x - static_cast<float>(request.sizeX) * 0.5f), Round(z - static_cast<float>(request.sizeZ) * 0.5f)};
    }

    [[nodiscard]] std::array<float, 2> CentreOf(
      const SCell cell,
      const SRouteRequest& request
    ) noexcept
    {
      return {
        static_cast<float>(cell.x) + static_cast<float>(request.sizeX) * 0.5f,
        static_cast<float>(cell.z) + static_cast<float>(request.sizeZ) * 0.5f
      };
    }

    /**
     * Whether the footprint can go straight from origin `a` to origin `b`: every cell its origin passes on the way, in
     * quarter-cell steps, and both cells beside a step that changes both coordinates (no squeezing past a corner).
     */
    [[nodiscard]] bool Clear(
      const SCell a,
      const SCell b,
      const CellPassable& passable
    )
    {
      const float dx = static_cast<float>(b.x - a.x);
      const float dz = static_cast<float>(b.z - a.z);
      const auto steps = static_cast<std::int32_t>(std::ceil(std::max(std::abs(dx), std::abs(dz)) * 4.0f));
      SCell last = a;
      for (std::int32_t step = 1; step <= steps; ++step) {
        const float t = static_cast<float>(step) / static_cast<float>(steps);
        const SCell at{Round(static_cast<float>(a.x) + dx * t), Round(static_cast<float>(a.z) + dz * t)};
        if (at == last) {
          continue;
        }
        if (!passable(at.x, at.z)) {
          return false;
        }
        if (at.x != last.x && at.z != last.z && (!passable(at.x, last.z) || !passable(last.x, at.z))) {
          return false;
        }
        last = at;
      }
      return true;
    }

    struct SNode
    {
      SCell cell;
      float cost = 0.0f;
      std::int32_t parent = -1;
      bool closed = false;
    };

    [[nodiscard]] float Octile(
      const SCell a,
      const SCell b
    ) noexcept
    {
      const auto dx = static_cast<float>(std::abs(a.x - b.x));
      const auto dz = static_cast<float>(std::abs(a.z - b.z));
      return std::max(dx, dz) + (std::sqrt(2.0f) - 1.0f) * std::min(dx, dz);
    }
  } // namespace

  ERouteResult PlanRoute(
    const SRouteRequest& request,
    const CellPassable& passable,
    std::vector<std::array<float, 2>>& corners
  )
  {
    corners.clear();
    const SCell start = OriginAt(request.fromX, request.fromZ, request);
    const SCell goal = OriginAt(request.toX, request.toZ, request);
    if (start == goal || Clear(start, goal, passable)) {
      return ERouteResult::Straight;
    }

    // A* over the cells, 8 ways; a diagonal step needs both cells beside it free. The unit's own cell counts as free
    // (it stands there, though a structure's edge may touch it).
    std::vector<SNode> nodes;
    std::unordered_map<std::uint64_t, std::int32_t> index;
    using SOpen = std::pair<float, std::int32_t>;
    std::priority_queue<SOpen, std::vector<SOpen>, std::greater<SOpen>> open;
    nodes.push_back({start, 0.0f, -1, false});
    index.emplace(Key(start), 0);
    open.emplace(Octile(start, goal), 0);
    const auto free = [&](const SCell cell) {
      return cell == start || passable(cell.x, cell.z);
    };
    std::int32_t reached = -1;
    std::int32_t nearest = 0;
    float nearestLeft = Octile(start, goal);
    std::size_t expanded = 0;
    while (!open.empty() && expanded < request.mostExpanded) {
      const std::int32_t current = open.top().second;
      open.pop();
      if (nodes[static_cast<std::size_t>(current)].closed) {
        continue;
      }
      nodes[static_cast<std::size_t>(current)].closed = true;
      ++expanded;
      const SCell cell = nodes[static_cast<std::size_t>(current)].cell;
      const float left = Octile(cell, goal);
      if (left < nearestLeft) {
        nearestLeft = left;
        nearest = current;
      }
      if (cell == goal) {
        reached = current;
        break;
      }
      for (std::int32_t dz = -1; dz <= 1; ++dz) {
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dz == 0) {
            continue;
          }
          const SCell next{cell.x + dx, cell.z + dz};
          if (!free(next) || (dx != 0 && dz != 0 && (!free({cell.x + dx, cell.z}) || !free({cell.x, cell.z + dz})))) {
            continue;
          }
          const float cost =
            nodes[static_cast<std::size_t>(current)].cost + (dx != 0 && dz != 0 ? std::sqrt(2.0f) : 1.0f);
          const auto [found, added] = index.try_emplace(Key(next), static_cast<std::int32_t>(nodes.size()));
          if (added) {
            nodes.push_back({next, cost, current, false});
          } else {
            SNode& known = nodes[static_cast<std::size_t>(found->second)];
            if (known.closed || known.cost <= cost) {
              continue;
            }
            known.cost = cost;
            known.parent = current;
          }
          open.emplace(cost + Octile(next, goal), found->second);
        }
      }
    }
    if (request.expanded != nullptr) {
      *request.expanded = expanded;
    }
    const std::int32_t end = reached >= 0 ? reached : nearest;
    if (end == 0) {
      return ERouteResult::None;
    }

    // The cells from the unit to the end, then only the corners: from each corner, as far along as stays clear.
    std::vector<SCell> path;
    for (std::int32_t at = end; at >= 0; at = nodes[static_cast<std::size_t>(at)].parent) {
      path.push_back(nodes[static_cast<std::size_t>(at)].cell);
    }
    std::reverse(path.begin(), path.end());
    const CellPassable clearTest = [&](const std::int32_t x, const std::int32_t z) {
      return free({x, z});
    };
    SCell anchor = path.front();
    bool endKept = false;
    for (std::size_t at = 1; at < path.size() && corners.size() < kMostGuessedCorners; ++at) {
      const bool lastCell = at + 1u == path.size();
      if (!lastCell && Clear(anchor, path[at + 1u], clearTest)) {
        continue;
      }
      corners.push_back(CentreOf(path[at], request));
      anchor = path[at];
      endKept = lastCell;
    }
    if (reached >= 0 && endKept) {
      corners.back() = {request.toX, request.toZ}; // the order's own point, not its cell's centre
    }
    if (reached >= 0) {
      return ERouteResult::Found;
    }
    if (!open.empty()) {
      // Out of search, not of ground: from the nearest cell reached it goes on for the point (the server's route
      // comes long before it gets there), instead of stopping short.
      if (corners.size() == kMostGuessedCorners) {
        corners.back() = {request.toX, request.toZ};
      } else {
        corners.push_back({request.toX, request.toZ});
      }
      return ERouteResult::Partial;
    }
    return ERouteResult::Nearest;
  }

  bool SameOriginCell(
    const std::int32_t sizeX,
    const std::int32_t sizeZ,
    const float ax,
    const float az,
    const float bx,
    const float bz
  ) noexcept
  {
    const float halfX = static_cast<float>(sizeX) * 0.5f;
    const float halfZ = static_cast<float>(sizeZ) * 0.5f;
    return Round(ax - halfX) == Round(bx - halfX) && Round(az - halfZ) == Round(bz - halfZ);
  }

  void StructureCells(
    const std::int32_t sizeX,
    const std::int32_t sizeZ,
    const std::vector<SOccupyRect>& rects,
    const float x,
    const float z,
    std::vector<SCellRect>& out
  )
  {
    out.clear();
    if (rects.empty()) {
      // The footprint at the origin the sim rounds (to nearest, ties to even).
      const std::int32_t x0 = Round(x - static_cast<float>(sizeX) * 0.5f);
      const std::int32_t z0 = Round(z - static_cast<float>(sizeZ) * 0.5f);
      out.push_back(SCellRect{x0, z0, x0 + sizeX, z0 + sizeZ});
      return;
    }
    // Each rect's edges rounded half up, as the sim's occupy rects round.
    const auto edge = [](const float value) {
      return static_cast<std::int32_t>(std::floor(value + 0.5f));
    };
    for (const SOccupyRect& rect : rects) {
      out.push_back(
        SCellRect{
          edge((rect.centerX + x) - rect.halfX),
          edge((z + rect.centerZ) - rect.halfZ),
          edge((x + rect.halfX) + rect.centerX),
          edge((z + rect.halfZ) + rect.centerZ),
        }
      );
    }
  }

  namespace
  {
    /**
     * The sim's occupancy caps (moho::EOccupancyCaps); GuessRoute.cpp checks they agree.
     */
    constexpr std::uint8_t kCapLand = 0x1u;
    constexpr std::uint8_t kCapSeabed = 0x2u;
    constexpr std::uint8_t kCapSub = 0x4u;
    constexpr std::uint8_t kCapWater = 0x8u;
  } // namespace

  std::uint8_t TakenLayers(
    const std::uint8_t structureCaps
  ) noexcept
  {
    return static_cast<std::uint8_t>(
      ((structureCaps & (kCapLand | kCapSeabed | kCapSub)) != 0u ? kTakenTerrain : 0u) |
      ((structureCaps & kCapWater) != 0u ? kTakenWater : 0u)
    );
  }

  std::uint8_t CapsLeft(
    const std::uint8_t caps,
    const std::uint8_t taken,
    const bool ignoresStructures
  ) noexcept
  {
    std::uint8_t left = caps;
    if (!ignoresStructures && (taken & kTakenTerrain) != 0u) {
      left = static_cast<std::uint8_t>(left & ~(kCapLand | kCapSeabed));
    }
    if ((taken & kTakenWater) != 0u) {
      left = static_cast<std::uint8_t>(left & ~kCapWater);
    }
    return left;
  }

  bool PassesStructures(
    const std::int32_t sizeX,
    const std::int32_t sizeZ,
    const float fromX,
    const float fromZ,
    const std::vector<std::array<float, 2>>& way,
    const CellsTaken& taken
  )
  {
    constexpr float kBeside = 2.0f; // cells to each side of the unit
    const float reachX = static_cast<float>(sizeX) * 0.5f + kBeside;
    const float reachZ = static_cast<float>(sizeZ) * 0.5f + kBeside;
    float x = fromX;
    float z = fromZ;
    for (const std::array<float, 2>& point : way) {
      const float dx = point[0] - x;
      const float dz = point[1] - z;
      const int steps = std::max(1, static_cast<int>(std::ceil(std::sqrt(dx * dx + dz * dz))));
      for (int step = 0; step <= steps; ++step) {
        const float part = static_cast<float>(step) / static_cast<float>(steps);
        const float atX = x + dx * part;
        const float atZ = z + dz * part;
        if (
          taken(
            {static_cast<std::int32_t>(std::floor(atX - reachX)),
             static_cast<std::int32_t>(std::floor(atZ - reachZ)),
             static_cast<std::int32_t>(std::ceil(atX + reachX)),
             static_cast<std::int32_t>(std::ceil(atZ + reachZ))}
          )
        ) {
          return true;
        }
      }
      x = point[0];
      z = point[1];
    }
    return false;
  }
} // namespace scfa::remote::client
