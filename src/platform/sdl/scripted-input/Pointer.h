// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/sdl/scripted-input/Arguments.h"

namespace platform::window::test::steps
{
  struct InputState;

  void RunMouse(InputState& script, Arguments words);
  [[nodiscard]] bool HasScriptCursor() noexcept;
  [[nodiscard]] bool AwaitButtonDispatch(InputState& script);
  /**
   * A native driver can retire our source between pumps even when no event reaches the queue.
   */
  [[nodiscard]] bool CheckMouseOwnership(InputState& script);
  void ReleaseMouseButtons(InputState& script);
} // namespace platform::window::test::steps
