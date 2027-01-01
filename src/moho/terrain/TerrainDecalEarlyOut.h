// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (ren_DecalEarlyOut): engine side of TerrainDecalPatch.h, the switch and the live
 * rebuild of terrain.fx when it changes.
 */
namespace moho::terrain
{
  /**
   * True while the effect loader should give terrain.fx the decal early-out (ren_DecalEarlyOut on).
   */
  [[nodiscard]] bool DecalEarlyOutWanted();

  /**
   * Set by the effect loader when it builds terrain.fx: what it was built for.
   */
  void SetDecalEarlyOutBuilt(bool wanted);

  /**
   * Each frame, before anything is drawn: rebuilds terrain.fx when the switch, or ren_TerrainStrataSkip
   * (TerrainStrataSkip.h), changed since it was built.
   */
  bool ApplyDecalEarlyOutLive();
} // namespace moho::terrain
