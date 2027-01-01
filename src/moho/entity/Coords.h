// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"

namespace moho
{
  /**
   * Builds an orientation quaternion whose forward axis follows `direction`,
   * with fixed fallback quaternions for zero-length and vertical vectors.
   */
  [[nodiscard]] moho::math::Quaternionf COORDS_Orient(const moho::math::Vector3f& direction) noexcept;

  /**
   * Tilts `orientation` so its local up-axis follows `surfaceNormal` while
   * preserving heading by pre-multiplying one shortest-arc tilt quaternion.
   */
  void COORDS_Tilt(moho::math::Quaternionf* orientation, moho::math::Vector3f surfaceNormal) noexcept;
} // namespace moho
