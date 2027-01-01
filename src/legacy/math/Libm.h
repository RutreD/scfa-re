// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace fa::libm
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.11): the double `exp`, `log` and `asin` the
   * simulation's float lanes (`fa::expf`, `logf`, `asinf`) round to float, in the engine instead of the host's libm.
   *
   * GUARDED(sim-parity): the doubles that fa::expf, logf and asinf round to float come from the engine.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/math-library.md#exponential-logarithm-arcsine
   * - **Differs:** each system's library may round the last bit of the double in another way.
   * - **Right:** the bits of tests/sim_math/golden.txt.
   * - **Use:** fa::expf, fa::logf, fa::asinf
   * - **Never:** std::exp and the like, also when the result becomes a float.
   * - **Test:** Existing_SimMath.GoldenParity
   */
  [[nodiscard]] double exp(double x) noexcept;
  [[nodiscard]] double log(double x) noexcept;
  [[nodiscard]] double asin(double x) noexcept;
} // namespace fa::libm
