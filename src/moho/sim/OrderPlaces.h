// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>

#include "moho/command/SSTICommandIssueData.h"

namespace moho
{
  /**
   * Added in our engine implementation: whether every coordinate of a place is a number.
   */
  [[nodiscard]] inline bool IsFinitePosition(
    const math::Vector3f& position
  )
  {
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
  }

  /**
   * Added in our engine implementation: whether an order's places are numbers. An undefined one passes every range
   * check of the scripts, so a client could order what they forbid.
   */
  [[nodiscard]] inline bool OrderPlacesAreFinite(
    const SSTICommandIssueData& order
  )
  {
    const auto& facing = order.mOri;
    const bool finiteFacing = order.unk38 == -1 ||
      (std::isfinite(facing.w) && std::isfinite(facing.x) && std::isfinite(facing.y) && std::isfinite(facing.z) &&
       std::isfinite(order.unk4C));
    return finiteFacing && IsFinitePosition(order.mTarget.mPos) && IsFinitePosition(order.mTarget2.mPos);
  }
} // namespace moho
