// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/containers/FastVector.h"
#include "moho/command/CmdDefs.h"

namespace moho
{
  class CWldSession;
  class UserUnit;
  struct UserCommandIssueHelper;
  struct UserTarget;

  /**
   * Added in our engine implementation (issue #1434): engineers that have finished at the attack-move waypoint of their
   * factory go along when the player drags it, by one ordinary attack-move for all of them. Who waits where:
   * `moho/ui/WaypointFollowers.h`; this is its way to the session, on the interface's thread.
   */
  extern bool ui_EngineersFollowWaypoint;

  /**
   * `engineer`'s queue is about to become the orders [`begin`, `end`) that the simulation reported.
   */
  void WAYPOINT_OnQueue(UserUnit& engineer, const CmdId* begin, const CmdId* end);

  /**
   * The player gives these units an order, or takes one from them.
   */
  void WAYPOINT_OnOrdered(const scfa::fastvector<UserUnit*>& units);
  void WAYPOINT_OnOrdered(const UserUnit& unit);

  /**
   * An order that engineers waited for (`UserCommandIssueHelper::mFollowed`) is gone.
   */
  void WAYPOINT_OnOrderGone(CmdId order);

  /**
   * `waypoint` was dragged to `target`: the engineers that wait there get their order.
   */
  void WAYPOINT_OnDragged(CWldSession& session, UserCommandIssueHelper& waypoint, const UserTarget& target);
} // namespace moho
