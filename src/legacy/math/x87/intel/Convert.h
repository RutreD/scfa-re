// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the x87's loads and stores: floats, doubles, integers and the constants it has built in.
#pragma once

#include "legacy/math/x87/common/IeeeBits.h"
#include "legacy/math/x87/common/IntelConstants.h"
#include "legacy/math/x87/intel/Round.h"

#include <bit>
#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  /**
   * A float or double register value, exact; a NaN keeps its quiet bit as it is in memory.
   */
  [[nodiscard]] inline Ext FromBinary(
    const u64 bits,
    const int mantissaBits,
    const int exponentBits
  ) noexcept
  {
    const int bias = (1 << (exponentBits - 1)) - 1;
    const bool negative = ((bits >> (mantissaBits + exponentBits)) & 1) != 0;
    const auto biased = static_cast<std::int32_t>((bits >> mantissaBits) & ((1u << exponentBits) - 1));
    const u64 fraction = bits & ((static_cast<u64>(1) << mantissaBits) - 1);
    if (biased == (1 << exponentBits) - 1) {
      if (fraction == 0) {
        return Infinity(negative);
      }
      return Ext{kIntegerBit | (fraction << (63 - mantissaBits)), kMaxExp + 1, negative, Class::NaN};
    }
    if (biased == 0) {
      if (fraction == 0) {
        return Zero(negative);
      }
      const int leading = std::countl_zero(fraction);
      return Finite(negative, 1 - bias - (leading - (63 - mantissaBits)), fraction << leading);
    }
    return Finite(negative, biased - bias, kIntegerBit | (fraction << (63 - mantissaBits)));
  }

  /**
   * fld m32 / m64: exact; a signalling NaN is quieted.
   */
  [[nodiscard]] inline Ext Load(
    const float value
  ) noexcept
  {
    Ext a = FromBinary(std::bit_cast<std::uint32_t>(value), 23, 8);
    return a.cls == Class::NaN ? Quiet(a) : a;
  }

  [[nodiscard]] inline Ext Load(
    const double value
  ) noexcept
  {
    Ext a = FromBinary(std::bit_cast<u64>(value), 52, 11);
    return a.cls == Class::NaN ? Quiet(a) : a;
  }

  /**
   * A memory operand of an arithmetic instruction (fmul m32, fadd m32, fdivr m32, ...): read
   * as it is, so a signalling NaN stays signalling for the NaN rules.
   */
  [[nodiscard]] inline Ext Operand(
    const float value
  ) noexcept
  {
    return FromBinary(std::bit_cast<std::uint32_t>(value), 23, 8);
  }

  /**
   * fild m32: exact.
   */
  [[nodiscard]] inline Ext LoadInteger(
    const std::int32_t value
  ) noexcept
  {
    if (value == 0) {
      return Zero(false);
    }
    const bool negative = value < 0;
    const u64 magnitude = negative ? static_cast<u64>(-static_cast<std::int64_t>(value)) : static_cast<u64>(value);
    const int leading = std::countl_zero(magnitude);
    return Finite(negative, 63 - leading, magnitude << leading);
  }

  /**
   * fstp m32 / m64: one rounding to the format, with its denormals and overflow to infinity.
   */
  [[nodiscard]] inline u64 ToBinary(
    const Ext& a,
    const int mantissaBits,
    const int exponentBits
  ) noexcept
  {
    const int bias = (1 << (exponentBits - 1)) - 1;
    const u64 signBit = static_cast<u64>(a.negative ? 1 : 0) << (mantissaBits + exponentBits);
    const u64 allOnes = static_cast<u64>((1u << exponentBits) - 1) << mantissaBits;
    const u64 fractionMask = (static_cast<u64>(1) << mantissaBits) - 1;
    switch (a.cls) {
    case Class::Zero:
      return signBit;
    case Class::Infinity:
      return signBit | allOnes;
    case Class::NaN:
      return signBit | allOnes | ((a.sig >> (63 - mantissaBits)) & fractionMask) |
        (static_cast<u64>(1) << (mantissaBits - 1));
    case Class::Finite:
      break;
    }
    const int significandBits = mantissaBits + 1;
    const std::int32_t minExp = 1 - bias;
    u128 m = static_cast<u128>(a.sig) << 64;
    std::int32_t exp = a.exp;
    if ((a.sig & kIntegerBit) == 0) {
      const int leading = std::countl_zero(a.sig);
      m <<= leading;
      exp -= leading;
    }
    if (exp < minExp) {
      m = ShiftRightJam(m, minExp - exp);
      exp = minExp;
    }
    if (RoundTopBits(m, significandBits, false)) {
      ++exp;
    }
    if (exp > bias) {
      return signBit | allOnes;
    }
    const u64 field = static_cast<u64>(m >> (128 - significandBits));
    if ((field >> mantissaBits) == 0) {
      return signBit | field; // denormal (or zero after rounding)
    }
    return signBit | (static_cast<u64>(exp + bias) << mantissaBits) | (field & fractionMask);
  }

  [[nodiscard]] inline float StoreFloat(
    const Ext& a
  ) noexcept
  {
    return std::bit_cast<float>(static_cast<std::uint32_t>(ToBinary(a, 23, 8)));
  }

  [[nodiscard]] inline double StoreDouble(
    const Ext& a
  ) noexcept
  {
    return std::bit_cast<double>(ToBinary(a, 52, 11));
  }

  /**
   * The x87 constant loads.
   */
  constexpr Ext kFldLn2 = Finite(false, -1, kFldLn2Significand);
  constexpr Ext kFldLg2 = Finite(false, -2, kFldLg2Significand);
  constexpr Ext kFldL2e = Finite(false, 0, kFldL2eSignificand);
  constexpr Ext kFld1 = Finite(false, 0, kIntegerBit);
} // namespace fa::x87::detail
