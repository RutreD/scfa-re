// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/utils/NonCopyable.h"
#include "ISessionListener.h"
#include "SSelectionEvent.h"
#include "moho/misc/Listener.h"
#include "moho/sim/CWldSession.h"

namespace moho
{
  class CameraImpl;

  /**
   * IdleUnitSelector
   *
   * Layout evidence (multiple inheritance, matching the shape already
   * established for the sibling `SelectionListener`/`PauseListener` classes):
   * - Secondary base `Listener<SSelectionEvent>`.
   */
  class IdleUnitSelector : public ISessionListener, public Listener<SSelectionEvent>
  {
  public:
    /**
     * The two bases, then `mIdleSet` and `mFocusStep = 0`.
     */
    IdleUnitSelector();

    /**
     * Nothing of its own: `mIdleSet` is destroyed as a member, then the `Listener` base unlinks the node.
     */
    ~IdleUnitSelector();

    /**
     * Re-links this listener node into the provided session-listener lane.
     */
    void AttachToSessionListenerLane(CWldSession* session) override;

    /**
     * Unlinks this listener node from its current session-listener lane.
     */
    void DetachFromSessionListenerLane(CWldSession* session) override;

  public:
    /**
     * When the new selection is not the one the focus cycle holds, forgets it
     * and restarts the cycle.
     */
    void OnEvent(SSelectionEvent event) override;

    /**
     * One step of the idle-unit camera cycle over `selection`, the idle units `SelectUnitsByCategory` just picked: 0.
     * keep a copy of the selection in `mIdleSet` and arm the cycle; 1. frame all of them at the camera's target zoom.
     */
    static void CycleCameraFocus(const WeakSet<UserEntity>& selection, CameraImpl* camera);

  private:
    WeakSet<UserEntity> mIdleSet; // the selection the focus cycle is stepping through
    std::int32_t mFocusStep;      // 0, 1 or 2; see `CycleCameraFocus`
  };
} // namespace moho
