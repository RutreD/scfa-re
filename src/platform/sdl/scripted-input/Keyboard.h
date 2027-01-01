// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/sdl/scripted-input/Arguments.h"

namespace platform::window::test::steps
{
  struct InputState;

  void RunKey(InputState& script, Arguments words);
  void RunHold(InputState& script, Arguments words);
  void RunRelease(InputState& script);
  void RefreshHeldModifiers(InputState& script);
  [[nodiscard]] bool HasHeldModifiers();
} // namespace platform::window::test::steps
