// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see XactClock.cpp.

#pragma once

#include <Windows.h>

namespace moho
{

  /**
   * Added in our engine implementation.
   */
  void SND_InstallXactClock(const GUID* engineClass);
} // namespace moho
