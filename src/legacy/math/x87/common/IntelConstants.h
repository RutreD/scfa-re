// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the constants an x87 unit has built in. The model computes with them and the fast kernels
// approximate with them.
#pragma once

#include "legacy/math/x87/common/WideInt.h"

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  /**
   * The significands of fldln2, fldlg2 and fldl2e: the real constants rounded to 64 bits.
   */
  constexpr u64 kFldLn2Significand = 0xB17217F7D1CF79ACull;
  constexpr u64 kFldLg2Significand = 0x9A209A84FBCFF799ull;
  constexpr u64 kFldL2eSignificand = 0xB8AA3B295C17F0BCull;

  /**
   * Intel's 66-bit pi used by fsin/fcos/fptan's reduction: pi truncated after 64 fraction bits,
   * here in units of 2^-64 (pi/2 is the same integer in units of 2^-65).
   */
  constexpr u128 kPi66 = (static_cast<u128>(0x3) << 64) | 0x243F6A8885A308D3ull;
} // namespace fa::x87::detail
