// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

struct ImFont;

namespace scfa::editor
{
  /**
   * Fonts the panels use besides the default (Segoe UI): headings, and codes to read out. Null when missing.
   */
  inline ImFont* gBoldFont = nullptr;
  inline ImFont* gMonoFont = nullptr;
} // namespace scfa::editor
