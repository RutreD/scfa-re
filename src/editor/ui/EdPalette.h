// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace scfa::editor
{
  class EdCommands;

  /**
   * Opens the command palette (Ctrl+K, Ctrl+Shift+P, or the title row's search box) at the next frame, with `query`
   * typed (test runs: `/palette <text>`).
   */
  void OpenCommandPalette(const char* query = "");
  [[nodiscard]] bool CommandPaletteOpen();

  /**
   * The command palette (design §3): every command of the registry found by typing a few of its letters (FuzzyScore),
   * the ones run last first when nothing is typed; each row says its keys.
   */
  void DrawCommandPalette(EdCommands& commands);
} // namespace scfa::editor
