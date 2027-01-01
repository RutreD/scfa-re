// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/BuildSnap.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "moho/unit/core/UserUnit.h"
#include "platform/sdl/TouchSdl.h"

namespace
{
  using moho::build_snap::Neighbour;
  using moho::build_snap::Shift;
  using scfa::Rect2f;

  /**
   * How far past the edge of what is in the way the cursor may be, in cells.
   */
  constexpr float kPastTheEdge = 1.5f;

  struct Candidate
  {
    Shift shift;
    bool gains;
    float score;
  };

  [[nodiscard]] bool Within(
    const float a0,
    const float a1,
    const float b0,
    const float b1
  ) noexcept
  {
    return (a0 >= b0 && a1 <= b1) || (b0 >= a0 && b1 <= a1);
  }

  [[nodiscard]] Rect2f Moved(
    const Rect2f& rect,
    const Shift shift
  ) noexcept
  {
    return {rect.x0 + shift.x, rect.z0 + shift.z, rect.x1 + shift.x, rect.z1 + shift.z};
  }

  /**
   * How far `[a0, a1]` moves along the edge `[b0, b1]` to stand there without a gap: from either corner in steps of the
   * smaller one's size, as long as one lies within the other. Whole cells: next to a corner at half a cell, both.
   */
  [[nodiscard]] std::vector<float> AlongEdge(
    const float a0,
    const float a1,
    const float b0,
    const float b1
  )
  {
    std::vector<float> moves;
    const float step = std::min(a1 - a0, b1 - b0);
    if (step < 1.0f) {
      return moves;
    }
    const auto add = [&moves](const float move) {
      for (const float whole : {std::floor(move), std::ceil(move)}) {
        if (std::ranges::find(moves, whole) == moves.end()) {
          moves.push_back(whole);
        }
      }
    };
    const auto [low, high] = std::minmax({b0 - a0, b1 - a1});
    for (float move = low; move <= high; move += step) {
      add(move);
    }
    for (float move = high; move >= low; move -= step) {
      add(move);
    }
    return moves;
  }

  [[nodiscard]] bool HasCategory(
    const LuaPlus::LuaObject& blueprint,
    const std::string_view category
  )
  {
    const LuaPlus::LuaObject categories = blueprint["Categories"];
    if (!categories.IsTable()) {
      return false;
    }
    for (int index = 1; index <= categories.GetN(); ++index) {
      const LuaPlus::LuaObject entry = categories[index];
      if (entry.IsString() && category == entry.GetString()) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool HasEntries(
    const LuaPlus::LuaObject& table
  )
  {
    return table.IsTable() && table.GetN() > 0;
  }

  /**
   * A field of the blueprint's economy, 0 where it has none.
   */
  [[nodiscard]] float Economy(
    const LuaPlus::LuaObject& blueprint,
    const char* const field
  )
  {
    const LuaPlus::LuaObject economy = blueprint["Economy"];
    if (!economy.IsTable()) {
      return 0.0f;
    }
    const LuaPlus::LuaObject value = economy[field];
    return value.IsNumber() ? static_cast<float>(value.GetNumber()) : 0.0f;
  }

  /**
   * A weapon that shoots. Generators and storages list the explosion of their death as one, which gains nothing.
   */
  [[nodiscard]] bool HasGun(
    const LuaPlus::LuaObject& blueprint
  )
  {
    const LuaPlus::LuaObject weapons = blueprint["Weapon"];
    if (!weapons.IsTable()) {
      return false;
    }
    for (int index = 1; index <= weapons.GetN(); ++index) {
      const LuaPlus::LuaObject weapon = weapons[index];
      if (!weapon.IsTable()) {
        continue;
      }
      const LuaPlus::LuaObject dummy = weapon["DummyWeapon"];
      const LuaPlus::LuaObject label = weapon["Label"];
      const bool death = label.IsString() && std::string_view{label.GetString()} == "DeathWeapon";
      if (!death && !(dummy.IsBoolean() && dummy.GetBoolean())) {
        return true;
      }
    }
    return false;
  }

  /**
   * EnergyWeaponBuffCheck: a weapon whose shots cost energy.
   */
  [[nodiscard]] bool ShootsWithEnergy(
    const LuaPlus::LuaObject& blueprint
  )
  {
    const LuaPlus::LuaObject weapons = blueprint["Weapon"];
    if (!weapons.IsTable()) {
      return false;
    }
    for (int index = 1; index <= weapons.GetN(); ++index) {
      const LuaPlus::LuaObject weapon = weapons[index];
      const LuaPlus::LuaObject energy = weapon.IsTable() ? weapon["EnergyRequired"] : LuaPlus::LuaObject{};
      if (energy.IsNumber() && energy.GetNumber() > 0.0) {
        return true;
      }
    }
    return false;
  }

  /**
   * MassActiveBuffCheck: what builds, upgrades or makes missiles.
   */
  [[nodiscard]] bool Builds(
    const LuaPlus::LuaObject& blueprint
  )
  {
    const LuaPlus::LuaObject economy = blueprint["Economy"];
    return (economy.IsTable() && HasEntries(economy["BuildableCategory"])) || HasCategory(blueprint, "SILO");
  }
} // namespace

bool moho::build_snap::Adjacent(
  const scfa::Rect2f& a,
  const scfa::Rect2f& b
) noexcept
{
  if (std::fabs(a.x0 - b.x1) < 1.0f || std::fabs(a.x1 - b.x0) < 1.0f) {
    return Within(a.z0, a.z1, b.z0, b.z1);
  }
  return (std::fabs(a.z0 - b.z1) < 1.0f || std::fabs(a.z1 - b.z0) < 1.0f) && Within(a.x0, a.x1, b.x0, b.x1);
}

float moho::build_snap::Reach(
  const scfa::Rect2f& wanted,
  const std::span<const Neighbour> neighbours
) noexcept
{
  float blocker = 0.0f;
  for (const Neighbour& neighbour : neighbours) {
    if (neighbour.skirt.Overlaps(wanted)) {
      const Rect2f& skirt = neighbour.skirt;
      blocker = std::max({blocker, skirt.x1 - skirt.x0, skirt.z1 - skirt.z0});
    }
  }
  return blocker == 0.0f ? 0.0f
                         : (std::max(wanted.x1 - wanted.x0, wanted.z1 - wanted.z0) + blocker) * 0.5f + kPastTheEdge;
}

std::vector<moho::build_snap::Shift> moho::build_snap::Places(
  const scfa::Rect2f& wanted,
  const Shift cursor,
  const std::span<const Neighbour> neighbours
)
{
  const float reach = Reach(wanted, neighbours);
  if (reach == 0.0f) {
    return {};
  }

  // All around what is in the way, and a cell more for what stands beside a place there.
  const float widest = 2.0f * reach + 1.0f;
  const Rect2f inReach{wanted.x0 - widest, wanted.z0 - widest, wanted.x1 + widest, wanted.z1 + widest};
  std::vector<Neighbour> around;
  std::ranges::copy_if(neighbours, std::back_inserter(around), [&inReach](const Neighbour& neighbour) {
    return neighbour.skirt.Overlaps(inReach);
  });

  std::vector<Candidate> candidates;
  const auto offer = [&](const Neighbour& beside, const bool blocks, const Shift shift) {
    const float x = shift.x - cursor.x;
    const float z = shift.z - cursor.z;
    const float distance = std::sqrt(x * x + z * z);
    // Around the one in the way that gains, any place is near enough: the last free one may be on its other side.
    if (distance > reach && !(blocks && beside.gains && Adjacent(Moved(wanted, shift), beside.skirt))) {
      return;
    }
    const Rect2f place = Moved(wanted, shift);
    int partners = 0;
    for (const Neighbour& neighbour : around) {
      if (neighbour.skirt.Overlaps(place)) {
        return;
      }
      partners += neighbour.gains && Adjacent(place, neighbour.skirt) ? 1 : 0;
    }
    if (partners > 0 || blocks) {
      // A second neighbour that gains is worth one cell. More change nothing, or the cursor would no longer decide.
      candidates.push_back({shift, partners > 0, partners >= 2 ? distance - 1.0f : distance});
    }
  };

  for (const Neighbour& neighbour : around) {
    const Rect2f& skirt = neighbour.skirt;
    const bool blocks = skirt.Overlaps(wanted);
    if (!neighbour.gains && !blocks) {
      continue;
    }
    // Buildings stand on whole cells, but most skirts begin at half ones and some don't (naval factories, walls, small
    // defences): between two of a different kind half a cell stays free, which counts as touching.
    const float left = std::floor(skirt.x0 - wanted.x1);
    const float right = std::ceil(skirt.x1 - wanted.x0);
    const float above = std::floor(skirt.z0 - wanted.z1);
    const float below = std::ceil(skirt.z1 - wanted.z0);
    for (const float z : AlongEdge(wanted.z0, wanted.z1, skirt.z0, skirt.z1)) {
      offer(neighbour, blocks, {left, z});
      offer(neighbour, blocks, {right, z});
    }
    for (const float x : AlongEdge(wanted.x0, wanted.x1, skirt.x0, skirt.x1)) {
      offer(neighbour, blocks, {x, above});
      offer(neighbour, blocks, {x, below});
    }
  }

  std::ranges::stable_sort(candidates, [](const Candidate& a, const Candidate& b) {
    return a.gains != b.gains ? a.gains : a.score < b.score;
  });
  std::vector<Shift> places;
  places.reserve(candidates.size());
  for (const Candidate& candidate : candidates) {
    places.push_back(candidate.shift);
  }
  return places;
}

bool moho::build_snap::Gains(
  const LuaPlus::LuaObject& receiver,
  const LuaPlus::LuaObject& giver
)
{
  if (!receiver.IsTable() || !giver.IsTable()) {
    return false;
  }
  const LuaPlus::LuaObject adjacency = giver["Adjacency"];
  if (!adjacency.IsString()) {
    return false;
  }

  const std::string_view name = adjacency.GetString();
  const auto gives = [name](const std::string_view what) {
    return name.find(what) != std::string_view::npos;
  };
  if (gives("PowerGenerator") || gives("Hydrocarbon")) {
    // Cheaper building, upkeep and shots, and a higher rate of fire; that one not for the smallest but artillery.
    return Builds(receiver) || Economy(receiver, "MaintenanceConsumptionPerSecondEnergy") > 0.0f ||
      ShootsWithEnergy(receiver) ||
      (HasGun(receiver) && (!HasCategory(receiver, "SIZE4") || HasCategory(receiver, "ARTILLERY")));
  }
  if (gives("MassExtractor") || gives("MassFabricator")) {
    return Builds(receiver);
  }
  if (gives("EnergyStorage")) {
    return Economy(receiver, "ProductionPerSecondEnergy") > 0.0f;
  }
  if (gives("MassStorage")) {
    return Economy(receiver, "ProductionPerSecondMass") > 0.0f;
  }
  return true;
}

std::optional<moho::math::Vector3f> moho::build_snap::PlaceFor(
  CWldSession& session,
  const RUnitBlueprint& blueprint,
  const moho::math::Vector3f& cursor,
  const bool withinBuildDistance
)
{
  if (!ui_SnapBlockedBuildings || platform::window::touch::TakesFingers()) {
    return std::nullopt;
  }

  const SFootprint& footprint = blueprint.mFootprint;
  const SOCellPos cell = footprint.ToCellPos(cursor);
  const SCoordsVec2 middle{
    static_cast<float>(cell.x) + static_cast<float>(footprint.mSizeX) * 0.5f,
    static_cast<float>(cell.z) + static_cast<float>(footprint.mSizeZ) * 0.5f
  };
  SOccupationResult occupation{};
  if (USERUNIT_CanBeBuiltAt(session, &blueprint, middle, false, &occupation)) {
    return std::nullopt;
  }

  const scfa::Rect2f skirt = blueprint.GetSkirtRect(middle);
  std::vector<Neighbour> neighbours;
  // All that can be in the way, or stand beside a place around a structure of up to 16 cells. What is further off is
  // asked for by the check of each place.
  const float around = std::max(skirt.x1 - skirt.x0, skirt.z1 - skirt.z0) + 17.0f;
  USERUNIT_CollectBuildNeighbours(
    session, blueprint, {skirt.x0 - around, skirt.z0 - around, skirt.x1 + around, skirt.z1 + around}, neighbours
  );

  for (const Shift shift : Places(skirt, {cursor.x - middle.x, cursor.z - middle.z}, neighbours)) {
    const SCoordsVec2 place{middle.x + shift.x, middle.z + shift.z};
    if (withinBuildDistance && !USERUNIT_WithinBuildDistance(session, &blueprint, place)) {
      continue;
    }
    if (USERUNIT_CanBeBuiltAt(session, &blueprint, place, false, &occupation)) {
      return moho::math::Vector3f{place.x, occupation.pos.y, place.z};
    }
  }
  return std::nullopt;
}
