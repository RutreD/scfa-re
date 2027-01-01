// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What cmake/gates/MathCalls.cpp has to refuse, in each form that has nobody who calls it by name.
// cmake/ScfaPosix.cmake compiles it as the simulation is compiled and links it into nothing. That file holds the same
// list in Planted().
#include <cmath>

namespace libm_gate_planted
{
  /**
   * Volatile, so that no compiler computes a result itself. Two, so that none makes one call of a sine and a cosine.
   */
  volatile double angle = 0.5;
  volatile double otherAngle = 0.25;

  /**
   * Constants computed when the program starts.
   */
  volatile double sine = std::sin(angle);
  volatile double cosine = std::cos(otherAngle);

  /**
   * One computed when its function is called for the first time.
   */
  double GuardedSine()
  {
    static const double value = std::sin(angle);
    return value;
  }

  /**
   * A function of the library that no code names, only data.
   */
  extern double (*const volatile sineByAddress)(double);
  double (*const volatile sineByAddress)(double) = &std::sin;
} // namespace libm_gate_planted
