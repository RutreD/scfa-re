// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): Griff Enhanced's route to the enemy (docs/playing/TOUCH_CONTROLS.md,
// "Griff Enhanced"): one that ends at the enemy attacks the buildings its line meets, in the line's order, and nobody
// walks its waypoints in front of their guns. FAF's attack order brings each unit to its own range and no nearer. The
// game finds the buildings (src/moho/ui/Griff.cpp); here the choice alone, for its tests
// (tests/touch/GriffAttackTests.cpp).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace moho::griff::attack
{
  /**
   * The most attacks of one route, as many as a route has waypoints.
   */
  constexpr std::size_t kMostTargets = 32;

  /**
   * A place on the ground.
   */
  struct Place
  {
    float x = 0;
    float z = 0;
  };

  /**
   * Something to attack: its id and its middle, how far from there a line still meets it, and from how far the first
   * of the selected units can fire at it.
   */
  struct Target
  {
    int id = 0;
    Place at;
    float meets = 0;
    float range = 0;
  };

  /**
   * What a route ends on: the ground; a wall that is no friend's, which is ground too, as nobody means it; or an
   * enemy's unit or building.
   */
  enum class End
  {
    kGround,
    kWall,
    kEnemy,
  };

  /**
   * What the route orders instead of what was drawn: moves to its first `walked` waypoints, then an attack on each of
   * the targets, then with `goesOn` an attack-move to its end.
   */
  struct Plan
  {
    std::size_t walked = 0;
    std::vector<int> targets;
    bool goesOn = false;
  };

  [[nodiscard]] inline float Distance(
    const Place& one,
    const Place& other
  )
  {
    const float dx = other.x - one.x;
    const float dz = other.z - one.z;
    return std::sqrt(dx * dx + dz * dz);
  }

  /**
   * Where a line comes nearest to a place, the first time if it does so twice: how far along, in its points and the
   * part of the way from one to the next, and how near.
   */
  struct Meeting
  {
    float along = 0;
    float distance = 0;
  };

  /**
   * `line` has a point at least.
   */
  [[nodiscard]] inline Meeting MeetingOf(
    const std::vector<Place>& line,
    const Place& at
  )
  {
    Meeting nearest{.along = 0, .distance = Distance(line.front(), at)};
    for (std::size_t point = 0; point + 1 < line.size(); ++point) {
      const Place& from = line[point];
      const float dx = line[point + 1].x - from.x;
      const float dz = line[point + 1].z - from.z;
      const float length = dx * dx + dz * dz;
      const float part =
        length > 0 ? std::clamp(((at.x - from.x) * dx + (at.z - from.z) * dz) / length, 0.0f, 1.0f) : 0.0f;
      const float distance = Distance({from.x + part * dx, from.z + part * dz}, at);
      if (distance < nearest.distance) {
        nearest = {.along = static_cast<float>(point) + part, .distance = distance};
      }
    }
    return nearest;
  }

  /**
   * What a route orders at the enemy; none where it goes as drawn, as one does whose end is out of range of all it
   * met. `line`: where the finger began, the waypoints, the end; `buildings`: the enemy's but walls; `under`: at the
   * end.
   */
  [[nodiscard]] inline std::optional<Plan> PlanOf(
    const std::vector<Place>& line,
    const std::vector<Target>& buildings,
    const End end,
    const std::optional<Target>& under
  )
  {
    if (line.size() < 2) {
      return std::nullopt;
    }
    std::vector<std::pair<float, Target>> met;
    for (const Target& building : buildings) {
      const Meeting meeting = MeetingOf(line, building.at);
      const bool atEnd = under.has_value() && under->id == building.id;
      if (building.range > 0 && meeting.distance <= building.meets && !atEnd) {
        met.emplace_back(meeting.along, building);
      }
    }
    if (end == End::kGround && std::none_of(met.begin(), met.end(), [&line](const auto& one) {
      return Distance(line.back(), one.second.at) <= one.second.range;
    })) {
      return std::nullopt;
    }
    std::stable_sort(met.begin(), met.end(), [](const auto& one, const auto& other) {
      return one.first < other.first;
    });
    if (under.has_value()) {
      met.resize((std::min)(met.size(), kMostTargets - 1));
      met.emplace_back(static_cast<float>(line.size() - 1), *under);
    } else {
      met.resize((std::min)(met.size(), kMostTargets));
    }

    Plan plan;
    plan.goesOn = end != End::kEnemy;
    // The waypoints before the first target that lie out of range of all of them.
    const float first = met.empty() ? static_cast<float>(line.size()) : met.front().first;
    for (std::size_t point = 1; point + 1 < line.size() && static_cast<float>(point) <= first; ++point) {
      if (std::any_of(met.begin(), met.end(), [&line, point](const auto& one) {
        return Distance(line[point], one.second.at) <= one.second.range;
      })) {
        break;
      }
      ++plan.walked;
    }
    if (end == End::kWall && under.has_value()) {
      met.pop_back();
    }
    for (const auto& [along, target] : met) {
      plan.targets.push_back(target.id);
    }
    return plan;
  }
} // namespace moho::griff::attack
