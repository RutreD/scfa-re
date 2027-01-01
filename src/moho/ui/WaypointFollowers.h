// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "moho/command/CmdDefs.h"

namespace moho
{
  /**
   * Added in our engine implementation (issue #1434, `ui_EngineersFollowWaypoint`): the engineers that have carried out
   * the attack-move of their factory's waypoint and stand idle there, so that they go along when the player drags the
   * waypoint. An engineer waits until it is given anything else, or until nobody has the waypoint any more.
   *
   * Orders and units are known by their ids alone. Who calls it: `UserUnit::FinishUnitDataLinks` (a queue changed),
   * `ISSUE_Command` (the player gave an order), `ISSUE_SetCommandTarget` (a waypoint was dragged) and the end of an
   * order. Between those nothing runs, however many engineers wait.
   */
  class WaypointFollowers
  {
  public:
    using UnitId = std::int32_t;

    /**
     * No order: what an empty queue ends with.
     */
    static constexpr CmdId kNone = -1;

    /**
     * The last order of an engineer's queue, before and after the simulation changed it.
     */
    struct QueueChange
    {
      CmdId before = kNone;
      CmdId after = kNone;
      bool ordered = false; // an order or a removal of this player is still on its way to the engineer
    };

    /**
     * Whether an order is an attack-move that a factory has as its waypoint. Asked once, when a queue ran empty.
     */
    using IsWaypointFn = std::function<bool(CmdId)>;

    [[nodiscard]] bool Empty() const noexcept
    {
      return mWaiting.empty();
    }

    [[nodiscard]] std::size_t Count() const noexcept
    {
      return mWaiting.size();
    }

    /**
     * An engineer's queue changed. One that ran empty after a factory's waypoint waits there from now on; one that
     * ends with another order waits no longer, unless a drag gave it that order. Returns whether it began to wait.
     */
    bool OnQueueChanged(UnitId engineer, const QueueChange& change, const IsWaypointFn& isWaypoint);

    /**
     * The player gives these units an order, a stop or a removed order included: they wait no longer.
     */
    void OnOrdered(std::span<const UnitId> units);

    /**
     * Nobody has this order any more, and its id may be given to another one.
     */
    void OnOrderGone(CmdId order);

    /**
     * The waypoint was dragged: who has to go after it. They are out of the list until `OnSent` puts them back.
     */
    [[nodiscard]] std::vector<UnitId> TakeFollowers(CmdId waypoint);

    /**
     * `order` sends these after the waypoint. They wait there again once it is carried out.
     */
    void OnSent(CmdId waypoint, CmdId order, std::span<const UnitId> engineers);

  private:
    struct Waiting
    {
      UnitId engineer;
      CmdId waypoint;
      CmdId sent; // the last order that a drag gave it; kNone before the first drag
    };

    std::vector<Waiting> mWaiting; // one entry for each engineer at most
  };
} // namespace moho
