// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11): the
// world session's process-global state and its accessors, moved unchanged out
// of CWldSession.cpp (see WldSessionState.h). Simulation code calls these
// accessors (SessionIsReplay, SetFocusArmy, SetFireState, ...); without a user
// world the session is null, as it is in headless.

#include "moho/sim/WldSessionState.h"

namespace moho
{
  CWldSession* gActiveWldSession = nullptr;
  EWldFrameAction gWldFrameAction = EWldFrameAction::Inactive;
  SessionSimDriverHook sSessionSimDriver = nullptr;

  EWldFrameAction WLD_GetFrameAction()
  {
    return gWldFrameAction;
  }

  bool WLD_IsLoading()
  {
    return gWldFrameAction == EWldFrameAction::Loading || gWldFrameAction == EWldFrameAction::Preload;
  }

  void WLD_SetFrameAction(
    const EWldFrameAction action
  )
  {
    gWldFrameAction = action;
  }

  /**
   * Returns the process-global active world-session pointer.
   */
  CWldSession* WLD_GetSession()
  {
    return gActiveWldSession;
  }

  /**
   * Returns the world session's simulation driver (`sSimDriver.get()`, asked
   * through sSessionSimDriver).
   */
  ISTIDriver* WLD_GetDriver()
  {
    return sSessionSimDriver != nullptr ? sSessionSimDriver() : nullptr;
  }

  CWldSession* WLD_GetActiveSession()
  {
    return gActiveWldSession;
  }
} // namespace moho
