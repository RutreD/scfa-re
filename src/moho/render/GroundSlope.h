// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho::groundslope
{
  /**
   * Added in our engine implementation: whether the frame effect in use has the pass of GroundSlopePatch.h.
   */
  void SetBuilt(bool built) noexcept;

  /**
   * The frame.fx technique that turns the ground's normals with the slope (`ren_GroundSlopeRelief`).
   */
  [[nodiscard]] const char* BasisTechnique() noexcept;
} // namespace moho::groundslope
