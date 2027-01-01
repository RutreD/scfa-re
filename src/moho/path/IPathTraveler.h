// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/containers/Rect2.h"
#include "moho/ai/IAiNavigator.h"
#include "scfa/core/containers/DList.h"
#include "moho/sim/SFootprint.h"

namespace moho
{
  struct HPathCell;
  struct SFlowFieldKey;

  /**
   * PathQueue traveler interface used by CAiPathFinder.
   *
   * links onto its pending and in-flight lists (both
   * `scfa::DList<IPathTraveler>`).
   */
  class IPathTraveler : public scfa::DListItem<IPathTraveler>
  {
  public:
    IPathTraveler() = default;

    /**
     * Unlinks the queue node (the `DListItem` base) from the path queue before base teardown, so a traveler destroyed
     * while still queued does not leave a dangling node behind.
     */
    ~IPathTraveler();

    [[nodiscard]]
    virtual const SFootprint* GetFootprint() const = 0;

    [[nodiscard]]
    virtual bool CanTraverseCell(const SOCellPos& cellPos) const = 0;

    /**
     * Edge-admission hook, called once per candidate step during expansion. `edgeCost` arrives holding the geometric
     * cost of the step and may be adjusted; returning false drops the edge.
     */
    [[nodiscard]]
    virtual bool IsInBounds(const SOCellPos& fromCell, const SOCellPos& toCell, float* edgeCost) const = 0;

    [[nodiscard]]
    virtual float GetHeuristicCost(const SOCellPos& cellPos) const = 0;

    virtual void GetAnchorCell(HPathCell* outCell) const = 0;

    [[nodiscard]]
    virtual bool IsGoalCandidateCell(const SOCellPos& cellPos) const = 0;

    /**
     * Default no-op hook for accepted path payloads.
     */
    virtual void OnPathAccepted(const SNavPath& path);

    [[nodiscard]]
    virtual bool ShouldSearchRect(const scfa::Rect2i& rect) const = 0;

    /**
     * Default no-op hook for cancelled path searches.
     */
    virtual void OnPathSearchCancelled();

    /**
     * Default no-op hook for rejected path payloads.
     */
    virtual void OnPathRejected(const SNavPath& path);

    [[nodiscard]]
    virtual std::int32_t GetPathcap() const = 0;

    virtual void GetResultCell(HPathCell* outCell) const = 0;

    // Additions made in our engine implementation (experimental flow-field pathing,
    // FlowField.h). A traveler that keeps the defaults never shares a field: its
    // searches run as the original A*.

    /**
     * Fills what this traveler's field depends on; false when this search should not use a field.
     */
    [[nodiscard]] virtual bool GetFlowFieldKey(SFlowFieldKey& outKey) const;

    /**
     * `CanTraverseCell` without the answers that change from one moment to the next (other units).
     */
    [[nodiscard]] virtual bool CanTraverseCellStatic(const SOCellPos& cellPos) const;

    /**
     * `ShouldSearchRect` with only the goal as the place of interest.
     */
    [[nodiscard]] virtual bool ShouldSearchGoalRect(const scfa::Rect2i& rect) const;
  };
} // namespace moho
