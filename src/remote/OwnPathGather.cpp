// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/OwnPathGather.h"

#include <cstddef>
#include <utility>

#include "moho/ai/CAiNavigatorLand.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/entity/EntityDb.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"

namespace scfa::remote
{
  void GatherArmyPaths(
    const moho::Sim& sim,
    const std::uint32_t armyMask,
    std::vector<wire::SPathPoint>& scratchRoute,
    std::array<std::vector<wire::SUnitPath>, wire::CDecalRoutes::kArmies>& outPaths
  )
  {
    static_assert(wire::CDecalRoutes::kArmies <= 32, "armyMask is 32-bit");
    for (std::size_t army = 0; army < outPaths.size(); ++army) {
      if (((armyMask >> army) & 1u) != 0u) {
        outPaths[army].clear();
      }
    }
    if (armyMask == 0u || sim.mEntityDB == nullptr) {
      return;
    }
    // Read from the navigator's fields only: its accessors (`GetTargetPos`) fold what they return into the checksum.
    for (const auto& [id, entity] : sim.mEntityDB->mAllUnits) {
      if (entity == nullptr || entity->mOnDestroyDispatched != 0u || entity->ArmyRef == nullptr) {
        continue;
      }
      const std::int32_t army = entity->ArmyRef->mConstDat.mArmyIndex;
      if (army < 0 || army >= static_cast<std::int32_t>(outPaths.size()) || ((armyMask >> army) & 1u) == 0u) {
        continue;
      }
      const moho::Unit* const unit = entity->IsUnit();
      if (unit == nullptr || unit->IsDead() || unit->AiNavigator == nullptr) {
        continue;
      }
      const auto* const land = dynamic_cast<const moho::CAiNavigatorLand*>(unit->AiNavigator);
      if (land == nullptr || land->mPathNavigator == nullptr) {
        continue;
      }
      const moho::CAiPathNavigator& navigator = *land->mPathNavigator;
      wire::SUnitPath path;
      path.id = static_cast<std::uint32_t>(id);
      // A unit keeping its place in a formation steers at that place, which moves with the formation every few beats:
      // it gets no route (its client follows the data's motion), or every member's would go again each time.
      const moho::math::Vector3f& leader = navigator.mLeaderTargetPos;
      const bool inFormation =
        navigator.mHasLeaderTargetPos != 0u && (leader.x != 0.0f || leader.y != 0.0f || leader.z != 0.0f);
      if (!inFormation && navigator.mState == moho::AIPATHNAVSTATE_HasPath) {
        const moho::SFootprint& footprint = unit->GetFootprint();
        const float halfX = static_cast<float>(footprint.mSizeX) * 0.5f;
        const float halfZ = static_cast<float>(footprint.mSizeZ) * 0.5f;
        const auto world = [halfX, halfZ](const moho::SOCellPos& cell) {
          return wire::QuantizePathPoint(static_cast<float>(cell.x) + halfX, static_cast<float>(cell.z) + halfZ);
        };
        // The cell it steers at, then the rest of the route.
        scratchRoute.clear();
        scratchRoute.push_back(world(navigator.mTargetPos));
        const moho::SNavPath& route = navigator.mPath;
        for (const moho::SOCellPos* cell = route.start; cell != nullptr && cell != route.finish; ++cell) {
          const wire::SPathPoint point = world(*cell);
          if (point != scratchRoute.back()) {
            scratchRoute.push_back(point);
          }
        }
        wire::PathCorners(scratchRoute, path.points);
      }
      if (!path.points.empty()) {
        outPaths[static_cast<std::size_t>(army)].push_back(std::move(path));
      }
    }
  }
} // namespace scfa::remote
