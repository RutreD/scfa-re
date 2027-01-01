// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/WaypointFollowers.h"

#include <algorithm>

namespace moho
{
  bool WaypointFollowers::OnQueueChanged(
    const UnitId engineer,
    const QueueChange& change,
    const IsWaypointFn& isWaypoint
  )
  {
    // The queue is older than what the player ordered last: OnOrdered or OnSent has told that already.
    if (change.ordered) {
      return false;
    }
    const auto entry = std::ranges::find(mWaiting, engineer, &Waiting::engineer);
    if (change.after != kNone) {
      if (entry != mWaiting.end() && entry->sent != change.after) {
        mWaiting.erase(entry);
      }
      return false;
    }
    if (entry != mWaiting.end() || change.before == kNone || !isWaypoint(change.before)) {
      return false;
    }
    mWaiting.push_back(Waiting{engineer, change.before, kNone});
    return true;
  }

  void WaypointFollowers::OnOrdered(
    const std::span<const UnitId> units
  )
  {
    std::erase_if(mWaiting, [&](const Waiting& entry) {
      return std::ranges::contains(units, entry.engineer);
    });
  }

  void WaypointFollowers::OnOrderGone(
    const CmdId order
  )
  {
    std::erase_if(mWaiting, [&](const Waiting& entry) {
      return entry.waypoint == order;
    });
    for (Waiting& entry : mWaiting) {
      if (entry.sent == order) {
        entry.sent = kNone;
      }
    }
  }

  std::vector<WaypointFollowers::UnitId> WaypointFollowers::TakeFollowers(
    const CmdId waypoint
  )
  {
    std::vector<UnitId> followers;
    std::erase_if(mWaiting, [&](const Waiting& entry) {
      if (entry.waypoint != waypoint) {
        return false;
      }
      followers.push_back(entry.engineer);
      return true;
    });
    return followers;
  }

  void WaypointFollowers::OnSent(
    const CmdId waypoint,
    const CmdId order,
    const std::span<const UnitId> engineers
  )
  {
    for (const UnitId engineer : engineers) {
      mWaiting.push_back(Waiting{engineer, waypoint, order});
    }
  }
} // namespace moho
