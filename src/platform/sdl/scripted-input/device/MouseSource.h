// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <SDL3/SDL_mouse.h>

namespace platform::window::test::steps
{
  /**
   * @brief Device used only for native script submissions. Absolute SDL events still carry the global ID.
   */
  [[nodiscard]] SDL_MouseID ScriptMouseId();

  /**
   * @brief Read only the script source on the SDL thread, before a release can fall back to a physical device.
   */
  [[nodiscard]] SDL_MouseButtonFlags ScriptMouseButtons();
} // namespace platform::window::test::steps
