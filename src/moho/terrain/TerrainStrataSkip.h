// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (ren_TerrainStrataSkip): engine side of TerrainStrataPatch.h, the switch and the
 * live rebuild of terrain.fx when it changes.
 */
namespace moho::terrain
{
  /**
   * What the effect loader should build terrain.fx for: 0 every layer read, 1 only those that show, 2 the same as a
   * check, with a glaring colour in place of a layer that was skipped.
   */
  [[nodiscard]] int StrataSkipWanted();

  /**
   * Set by the effect loader when it builds terrain.fx: what it was built for.
   */
  void SetStrataSkipBuilt(int wanted);

  /**
   * Each frame, before anything is drawn: rebuilds terrain.fx when the switch changed since it was built.
   */
  bool ApplyStrataSkipLive();
} // namespace moho::terrain
