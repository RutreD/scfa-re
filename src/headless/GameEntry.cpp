// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/HeadlessMain.h"
#include "headless/LiveLockstep.h"
#include "moho/app/SimulateStart.h"

namespace
{
  /**
   * The game hands over to the replay player, and to the live lockstep player when this exe has it.
   */
  const bool sRegistered =
    (gGameReplayPlayerMain = &HEADLESS_Main, moho::SIMULATE_SetOwnExeSimulates(scfa::headless::LIVE_Available()), true);
} // namespace
