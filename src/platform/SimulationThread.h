// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/FpControl.h"
#include "platform/NumberText.h"
#include "platform/PlatformDefines.h"
#include "platform/X87Precision.h"

namespace platform
{
  /**
   * The first call of every thread that computes or loads for the simulation, so its numbers round and read as on every
   * other computer: 24 bits on the x87 unit, ARM64's control register, and the C locale. Not for a program's main
   * thread, see HoldCLocale. platforms.py refuses the parts of it without the whole.
   */
  inline void SetUpSimulationThread()
  {
#if SCFA_ARCH_X86
    SetX87PrecisionControl(_PC_24);
#else
    LoadSimFloatingPointControl();
#endif
    HoldCLocale();
  }
} // namespace platform
