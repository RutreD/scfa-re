// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UserWaypointFollowers.h"

#include <algorithm>
#include <span>
#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/sim/CWldSessionPrivate.h"
#include "moho/ui/WaypointFollowers.h"

namespace moho
{
  bool ui_EngineersFollowWaypoint = true;

  namespace
  {
    TConVar<bool> gTConVar_ui_EngineersFollowWaypoint(
      "ui_EngineersFollowWaypoint",
      "Engineers that have finished at their factory's attack-move waypoint go along when it is dragged",
      &ui_EngineersFollowWaypoint
    );

    WaypointFollowers sFollowers;

    /**
     * An engineer without a radius of its own for finding work.
     */
    constexpr float kLeastReach = 10.0f;

    /**
     * Whether the engineer stands where the order led. One that another player of the same army stopped on its way has
     * an empty queue as well.
     */
    [[nodiscard]] bool StandsAt(
      const UserUnit& engineer,
      const SSTITarget& target
    )
    {
      if (target.mType != EAiTargetType::AITARGET_Ground) {
        return false;
      }
      const REntityBlueprint* const blueprint = engineer.mParams.mBlueprint;
      const RUnitBlueprint* const unitBlueprint = blueprint != nullptr ? blueprint->IsUnitBlueprint() : nullptr;
      const float reach =
        std::max(kLeastReach, unitBlueprint != nullptr ? unitBlueprint->AI.GuardScanRadius : kLeastReach);
      const moho::math::Vector3f& place = engineer.GetPosition();
      const float dx = place.x - target.mPos.x;
      const float dz = place.z - target.mPos.z;
      return (dx * dx) + (dz * dz) <= reach * reach;
    }

    /**
     * An attack-move that a factory gives to the units it builds. A Fatboy that carries one out itself is no waypoint.
     */
    [[nodiscard]] bool IsFactoryWaypoint(
      UserCommandIssueHelper& order
    )
    {
      const EUnitCommandType type = ResolveCommandIssueHelperCommandType(order);
      if (
        type != EUnitCommandType::UNITCOMMAND_AggressiveMove && type != EUnitCommandType::UNITCOMMAND_FormAggressiveMove
      ) {
        return false;
      }
      return std::ranges::any_of(*ResolveCommandIssueCursorEntities(order), [&](UserUnit* const unit) {
        return unit->mIsFactory && UserUnitManagerContainsCommandIssueHelper(unit->GetFactoryCommandQueue(), &order);
      });
    }

    /**
     * Where a drag that the simulation hasn't confirmed yet puts the order; null without one.
     */
    [[nodiscard]] const UserTarget* DraggedTo(
      UserCommandIssueHelper& order
    )
    {
      const UserTarget* target = nullptr;
      for (const UserCommandIssueLocalEvent& event : order.mLocalQueue) {
        if (event.mType == ECommandIssueEvent::SetTarget) {
          target = &event.mTarget;
        }
      }
      return target;
    }
  } // namespace

  void WAYPOINT_OnQueue(
    UserUnit& engineer,
    const CmdId* const begin,
    const CmdId* const end
  )
  {
    const UserCommandQueue& queue = *engineer.mManager;
    UserCommandIssueHelper* const last =
      queue.primaryLinks.empty() ? nullptr : queue.primaryLinks.back().GetObjectPtr();
    const WaypointFollowers::QueueChange change{
      last != nullptr ? last->mConstantData.cmd : WaypointFollowers::kNone,
      begin != end ? end[-1] : WaypointFollowers::kNone,
      !queue.issueQueue.empty(),
    };
    if (change.before == change.after || (change.after != WaypointFollowers::kNone && sFollowers.Empty())) {
      return;
    }

    CWldSession& session = *WLD_GetActiveSession();
    const bool began =
      sFollowers.OnQueueChanged(static_cast<WaypointFollowers::UnitId>(engineer.mParams.mEntityId), change, [&](CmdId) {
      return ui_EngineersFollowWaypoint && !session.IsReplay && engineer.TakesOrders(session) &&
        StandsAt(engineer, last->mVariableData.mTarget1) && IsFactoryWaypoint(*last);
    });
    if (!began) {
      return;
    }
    last->mFollowed = 1u;
    // The player dragged the waypoint in the moment the engineer was done: it finished at the old place.
    if (const UserTarget* const target = DraggedTo(*last); target != nullptr) {
      const UserTarget dragged = *target;
      WAYPOINT_OnDragged(session, *last, dragged);
    }
  }

  void WAYPOINT_OnOrdered(
    const scfa::fastvector<UserUnit*>& units
  )
  {
    if (sFollowers.Empty()) {
      return;
    }
    std::vector<WaypointFollowers::UnitId> ids;
    ids.reserve(units.size());
    for (const UserUnit* const unit : units) {
      if (unit != nullptr && unit->mIsEngineer) {
        ids.push_back(static_cast<WaypointFollowers::UnitId>(unit->mParams.mEntityId));
      }
    }
    sFollowers.OnOrdered(ids);
  }

  void WAYPOINT_OnOrdered(
    const UserUnit& unit
  )
  {
    if (!sFollowers.Empty()) {
      const auto id = static_cast<WaypointFollowers::UnitId>(unit.mParams.mEntityId);
      sFollowers.OnOrdered(std::span(&id, 1u));
    }
  }

  void WAYPOINT_OnOrderGone(
    const CmdId order
  )
  {
    sFollowers.OnOrderGone(order);
  }

  void WAYPOINT_OnDragged(
    CWldSession& session,
    UserCommandIssueHelper& waypoint,
    const UserTarget& target
  )
  {
    if (sFollowers.Empty() || target.targetType != UserTargetType::Position) {
      return;
    }
    const CmdId waypointId = waypoint.mConstantData.cmd;
    std::vector<WaypointFollowers::UnitId> ids = sFollowers.TakeFollowers(waypointId);
    scfa::fastvector<UserUnit*> units{};
    std::erase_if(ids, [&](const WaypointFollowers::UnitId id) {
      UserEntity* const entity = session.LookupEntityId(static_cast<EntId>(id));
      UserUnit* const unit = entity != nullptr ? entity->IsUserUnit() : nullptr;
      if (unit == nullptr || !unit->TakesOrders(session)) {
        return true;
      }
      units.push_back(unit);
      return false;
    });
    if (units.empty() || !ui_EngineersFollowWaypoint || session.IsReplay) {
      return;
    }

    SSTICommandIssueData order(EUnitCommandType::UNITCOMMAND_AggressiveMove);
    order.mTarget.mType = EAiTargetType::AITARGET_Ground;
    order.mTarget.mEnt = 0xF0000000u;
    order.mTarget.mPos = target.position;
    UserCommandIssueHelper* const sent = ISSUE_Command(units, order, true, false);
    if (sent != nullptr) {
      sent->mFollowed = 1u;
    }
    sFollowers.OnSent(waypointId, sent != nullptr ? sent->mConstantData.cmd : WaypointFollowers::kNone, ids);
  }
} // namespace moho
