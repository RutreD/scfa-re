// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/881
#pragma once

struct objc_class;
struct objc_object;

namespace mac_quit_test
{
  /**
   * One stand-in for SDL's application per test program. Keep Apple's BOOL out of the engine's Windows headers.
   */
  struct QuitApplication
  {
    objc_class* type;
    objc_object* receiver;
    unsigned systemQuits;
  };

  [[nodiscard]] QuitApplication& Application();
  /**
   * @brief Run the platform's hook installer only if the dummy driver left the application slot empty.
   */
  [[nodiscard]] bool InstallOnStandIn(void (*install)());
  void RequestQuit();
} // namespace mac_quit_test
