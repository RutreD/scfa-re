// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_FmaMath): the routines of legacy/math/X87Fma.h as an Implementation of
// X87Cases.h, so that the sets and hard cases recorded on an Intel x87 unit check them too. x86-64 only.
#pragma once

#include "X87Cases.h"

#include "legacy/math/X87Fma.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace x87_reference
{
  /**
   * The software, with every routine that X87Fma.h has in its place.
   */
  [[nodiscard]] inline Implementation FmaImplementation() noexcept
  {
    namespace fma = fa::x87::fma;
    Implementation table = kSoftware;
    table.sinf = fma::Sinf;
    table.cosf = fma::Cosf;
    table.tanf = fma::Tanf;
    table.exp = fma::IntrinsicExp;
    table.ln = fma::IntrinsicLn;
    table.log10 = fma::IntrinsicLog10;
    table.asin = fma::Asin;
    table.acos = fma::Acos;
    table.atan2f = fma::Atan2f;
    table.pow = fma::Pow;
    table.atan2Difference = fma::Atan2Difference;
    table.atan2Plus = fma::Atan2Plus;
    table.sinTimesCos = fma::SinTimesCos;
    table.sinOfProductTimes = fma::SinOfProductTimes;
    table.cosTimesCos = fma::CosTimesCos;
    table.slerpSphericalBlend = fma::SlerpSphericalBlend;
    table.lnQuotient = fma::IntrinsicLnQuotient;
    table.scaledLnQuotient = fma::ScaledLnQuotient;
    return table;
  }

  /**
   * Whether a routine's outputs come from one of them. atan2f_edges stores atan2f beside the bare fpatan.
   */
  [[nodiscard]] inline bool IsFmaRoutine(
    const Routine& routine
  ) noexcept
  {
    constexpr std::array<std::string_view, 19> kNames = {
      "sinf",
      "cosf",
      "tanf",
      "exp",
      "ln",
      "log10",
      "asin",
      "acos",
      "atan2f",
      "pow",
      "atan2_difference",
      "atan2_plus",
      "sin_times_cos",
      "sin_of_product_times",
      "cos_times_cos",
      "slerp_spherical_blend",
      "ln_quotient",
      "scaled_ln_quotient",
      "atan2f_edges",
    };
    return std::ranges::find(kNames, routine.name) != kNames.end();
  }
} // namespace x87_reference
