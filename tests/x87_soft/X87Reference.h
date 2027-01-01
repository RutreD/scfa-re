// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): exact integer arithmetic and the IEEE 754 roundings by their definition, the reference
// the software x87's helpers are checked against (X87*Tests.cpp here, tools/x87-oracle/X87HelperSweep.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <compare>
#include <cstdint>
#include <cstdlib>

/**
 * Nothing here includes or repeats the code under test, and nothing uses a floating-point operation: a value is
 * an integer times a power of two, however long the integer. Written to be read, not to be fast.
 */
namespace x87ref
{
  using u64 = std::uint64_t;
  using u128 = unsigned __int128;

  /**
   * An unsigned integer of 64 * kWords bits. An operation whose result does not fit ends the program.
   */
  template <int kWords>
  struct Wide
  {
    std::array<u64, kWords> word{}; ///< Least significant first.

    constexpr Wide() noexcept = default;
    constexpr Wide(
      const u128 value
    ) noexcept // NOLINT(google-explicit-constructor)
    {
      word[0] = static_cast<u64>(value);
      word[1] = static_cast<u64>(value >> 64);
    }

    /**
     * The number of bits up to the highest one set; 0 for zero.
     */
    [[nodiscard]] constexpr int Length() const noexcept
    {
      for (int i = kWords - 1; i >= 0; --i) {
        if (word[i] != 0) {
          return 64 * i + static_cast<int>(std::bit_width(word[i]));
        }
      }
      return 0;
    }

    [[nodiscard]] constexpr bool Bit(
      const int index
    ) const noexcept
    {
      return index >= 0 && index < 64 * kWords && ((word[index / 64] >> (index % 64)) & 1) != 0;
    }

    /**
     * Whether a bit below `index` is set.
     */
    [[nodiscard]] constexpr bool AnyBelow(
      const int index
    ) const noexcept
    {
      for (int i = 0; i < kWords && 64 * i < index; ++i) {
        const int bits = index - 64 * i;
        if ((bits >= 64 ? word[i] : word[i] << (64 - bits)) != 0) {
          return true;
        }
      }
      return false;
    }

    /**
     * The value, which must fit.
     */
    [[nodiscard]] constexpr u128 Low() const noexcept
    {
      Require(Length() <= 128);
      return static_cast<u128>(word[1]) << 64 | word[0];
    }

    [[nodiscard]] friend constexpr Wide operator<<(
      const Wide& a,
      const int shift
    ) noexcept
    {
      Require(shift >= 0 && (a.Length() == 0 || a.Length() + shift <= 64 * kWords));
      Wide out;
      for (int i = kWords - 1; i >= shift / 64; --i) {
        const int from = i - shift / 64;
        out.word[i] = a.word[from] << (shift % 64);
        if (shift % 64 != 0 && from > 0) {
          out.word[i] |= a.word[from - 1] >> (64 - shift % 64);
        }
      }
      return out;
    }

    [[nodiscard]] friend constexpr Wide operator>>(
      const Wide& a,
      const int shift
    ) noexcept
    {
      Require(shift >= 0);
      Wide out;
      for (int i = 0; i + shift / 64 < kWords; ++i) {
        const int from = i + shift / 64;
        out.word[i] = a.word[from] >> (shift % 64);
        if (shift % 64 != 0 && from + 1 < kWords) {
          out.word[i] |= a.word[from + 1] << (64 - shift % 64);
        }
      }
      return out;
    }

    [[nodiscard]] friend constexpr Wide operator+(
      const Wide& a,
      const Wide& b
    ) noexcept
    {
      Wide out;
      u128 carry = 0;
      for (int i = 0; i < kWords; ++i) {
        carry += static_cast<u128>(a.word[i]) + b.word[i];
        out.word[i] = static_cast<u64>(carry);
        carry >>= 64;
      }
      Require(carry == 0);
      return out;
    }

    /**
     * @pre a >= b.
     */
    [[nodiscard]] friend constexpr Wide operator-(
      const Wide& a,
      const Wide& b
    ) noexcept
    {
      Wide out;
      u64 borrow = 0;
      for (int i = 0; i < kWords; ++i) {
        const u128 taken = static_cast<u128>(b.word[i]) + borrow;
        borrow = a.word[i] < taken ? 1 : 0;
        out.word[i] = static_cast<u64>(a.word[i] - taken);
      }
      Require(borrow == 0);
      return out;
    }

    [[nodiscard]] friend constexpr Wide operator*(
      const Wide& a,
      const Wide& b
    ) noexcept
    {
      Require(a.Length() + b.Length() <= 64 * kWords);
      Wide out;
      for (int i = 0; i < kWords; ++i) {
        u64 carry = 0;
        for (int j = 0; a.word[i] != 0 && i + j < kWords; ++j) {
          const u128 sum = static_cast<u128>(a.word[i]) * b.word[j] + out.word[i + j] + carry;
          out.word[i + j] = static_cast<u64>(sum);
          carry = static_cast<u64>(sum >> 64);
        }
      }
      return out;
    }

    [[nodiscard]] friend constexpr bool operator==(const Wide& a, const Wide& b) noexcept = default;
    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(
      const Wide& a,
      const Wide& b
    ) noexcept
    {
      for (int i = kWords - 1; i >= 0; --i) {
        if (a.word[i] != b.word[i]) {
          return a.word[i] <=> b.word[i];
        }
      }
      return std::strong_ordering::equal;
    }

  private:
    static constexpr void Require(
      const bool holds
    ) noexcept
    {
      if (!holds) {
        std::abort();
      }
    }
  };

  /**
   * The real number +-magnitude * 2^lsb.
   */
  template <int kWords>
  struct Dyadic
  {
    bool negative = false;
    int lsb = 0;
    Wide<kWords> magnitude;

    [[nodiscard]] constexpr bool IsZero() const noexcept
    {
      return magnitude.Length() == 0;
    }
  };

  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> Negated(
    Dyadic<kWords> a
  ) noexcept
  {
    a.negative = !a.negative;
    return a;
  }

  /**
   * The magnitude in units of 2^lsb. @pre lsb <= a.lsb.
   */
  template <int kWords>
  [[nodiscard]] constexpr Wide<kWords> InUnits(
    const Dyadic<kWords>& a,
    const int lsb
  ) noexcept
  {
    return a.IsZero() ? Wide<kWords>{} : a.magnitude << (a.lsb - lsb);
  }

  /**
   * The lower of the two units; a zero has none.
   */
  template <int kWords>
  [[nodiscard]] constexpr int CommonLsb(
    const Dyadic<kWords>& a,
    const Dyadic<kWords>& b
  ) noexcept
  {
    return a.IsZero() ? b.lsb : b.IsZero() ? a.lsb : std::min(a.lsb, b.lsb);
  }

  template <int kWords>
  [[nodiscard]] constexpr std::strong_ordering CompareMagnitudes(
    const Dyadic<kWords>& a,
    const Dyadic<kWords>& b
  ) noexcept
  {
    const int lsb = CommonLsb(a, b);
    return InUnits(a, lsb) <=> InUnits(b, lsb);
  }

  /**
   * Whether a and b are the same real number; both zeros are.
   */
  template <int kWords>
  [[nodiscard]] constexpr bool SameValue(
    const Dyadic<kWords>& a,
    const Dyadic<kWords>& b
  ) noexcept
  {
    return CompareMagnitudes(a, b) == 0 && (a.IsZero() || a.negative == b.negative);
  }

  /**
   * a + b, exactly. An exact zero has a's sign.
   */
  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> operator+(
    const Dyadic<kWords>& a,
    const Dyadic<kWords>& b
  ) noexcept
  {
    const int lsb = CommonLsb(a, b);
    const Wide<kWords> x = InUnits(a, lsb);
    const Wide<kWords> y = InUnits(b, lsb);
    if (a.negative == b.negative) {
      return {a.negative, lsb, x + y};
    }
    return x >= y ? Dyadic<kWords>{a.negative, lsb, x - y} : Dyadic<kWords>{b.negative, lsb, y - x};
  }

  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> operator*(
    const Dyadic<kWords>& a,
    const Dyadic<kWords>& b
  ) noexcept
  {
    return {a.negative != b.negative, a.lsb + b.lsb, a.magnitude * b.magnitude};
  }

  /**
   * @brief a / b to at least `bits` bits, with a last bit of 1 below them when it is inexact.
   *
   * That bit keeps the quotient on its side of every number of fewer bits, so rounding this to at most
   * `bits` - 1 bits rounds the exact quotient.
   */
  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> QuotientWithSticky(
    const Dyadic<kWords>& a,
    const Dyadic<kWords>& b,
    const int bits
  ) noexcept
  {
    const int shift = std::max(0, bits + b.magnitude.Length() - a.magnitude.Length());
    const Wide<kWords> numerator = a.magnitude << shift;
    Wide<kWords> quotient;
    Wide<kWords> rest;
    for (int i = numerator.Length() - 1; i >= 0; --i) {
      rest = (rest << 1) + Wide<kWords>(numerator.Bit(i) ? 1 : 0);
      quotient = quotient << 1;
      if (rest >= b.magnitude) {
        rest = rest - b.magnitude;
        quotient = quotient + Wide<kWords>(1);
      }
    }
    const Wide<kWords> sticky(rest.Length() != 0 ? 1 : 0);
    return {a.negative != b.negative, a.lsb - b.lsb - shift - 1, (quotient << 1) + sticky};
  }

  constexpr int kNoLowestBit = INT_MIN / 2;

  /**
   * The number of low bits a rounding to `bits` significant bits and to multiples of 2^lowest drops.
   */
  template <int kWords>
  [[nodiscard]] constexpr int DroppedBits(
    const Dyadic<kWords>& a,
    const int bits,
    const int lowest
  ) noexcept
  {
    return std::max({0, a.magnitude.Length() - bits, a.IsZero() ? 0 : lowest - a.lsb});
  }

  /**
   * a cut toward zero to `bits` significant bits.
   */
  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> TruncateTo(
    const Dyadic<kWords>& a,
    const int bits
  ) noexcept
  {
    const int dropped = DroppedBits(a, bits, kNoLowestBit);
    return {a.negative, a.lsb + dropped, a.magnitude >> dropped};
  }

  /**
   * a rounded once to nearest, ties to even, to `bits` significant bits and to multiples of 2^lowest.
   */
  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> RoundTo(
    const Dyadic<kWords>& a,
    const int bits,
    const int lowest = kNoLowestBit
  ) noexcept
  {
    const int dropped = DroppedBits(a, bits, lowest);
    const Wide<kWords> kept = a.magnitude >> dropped;
    const bool half = a.magnitude.Bit(dropped - 1);
    const bool up = half && (a.magnitude.AnyBelow(dropped - 1) || kept.Bit(0));
    return {a.negative, a.lsb + dropped, kept + Wide<kWords>(up ? 1 : 0)};
  }

  /**
   * An IEEE 754 binary interchange format.
   */
  struct Format
  {
    int fractionBits;
    int exponentBits;

    [[nodiscard]] constexpr int Bias() const noexcept
    {
      return (1 << (exponentBits - 1)) - 1;
    }
    /**
     * The exponent of the smallest denormal.
     */
    [[nodiscard]] constexpr int LowestBit() const noexcept
    {
      return 1 - Bias() - fractionBits;
    }
    [[nodiscard]] constexpr u64 Infinity() const noexcept
    {
      return ((u64{1} << exponentBits) - 1) << fractionBits;
    }
    [[nodiscard]] constexpr u64 Sign() const noexcept
    {
      return u64{1} << (fractionBits + exponentBits);
    }
  };
  constexpr Format kBinary32{23, 8};
  constexpr Format kBinary64{52, 11};

  /**
   * The value of a finite number's bits.
   */
  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> Decode(
    const u64 bits,
    const Format format
  ) noexcept
  {
    const u64 fraction = bits & ((u64{1} << format.fractionBits) - 1);
    const int biased = static_cast<int>((bits & format.Infinity()) >> format.fractionBits);
    const u64 leading = biased != 0 ? u64{1} << format.fractionBits : 0;
    return {
      (bits & format.Sign()) != 0, format.LowestBit() + std::max(biased, 1) - 1, Wide<kWords>(fraction | leading)
    };
  }

  /**
   * a rounded once to the format, to nearest, ties to even: its denormals below, infinity above.
   */
  template <int kWords>
  [[nodiscard]] constexpr u64 Encode(
    const Dyadic<kWords>& a,
    const Format format
  ) noexcept
  {
    const u64 sign = a.negative ? format.Sign() : 0;
    const Dyadic<kWords> rounded = RoundTo(a, format.fractionBits + 1, format.LowestBit());
    if (rounded.IsZero()) {
      return sign;
    }
    const int top = rounded.lsb + rounded.magnitude.Length() - 1;
    if (top > format.Bias()) {
      return sign | format.Infinity();
    }
    // The significand, in units of its binade's last bit; the leading one adds the last 1 to the exponent field.
    const int unit = std::max(top - format.fractionBits, format.LowestBit());
    const int shift = rounded.lsb - unit;
    const u64 significand =
      static_cast<u64>((shift >= 0 ? rounded.magnitude << shift : rounded.magnitude >> -shift).Low());
    return sign | ((static_cast<u64>(unit - format.LowestBit()) << format.fractionBits) + significand);
  }

  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> Decode(
    const double value
  ) noexcept
  {
    return Decode<kWords>(std::bit_cast<u64>(value), kBinary64);
  }

  template <int kWords>
  [[nodiscard]] constexpr Dyadic<kWords> Decode(
    const float value
  ) noexcept
  {
    return Decode<kWords>(std::bit_cast<std::uint32_t>(value), kBinary32);
  }

  /**
   * The operands of the random checks: a fixed sequence, the same on every host.
   */
  class Sequence
  {
  public:
    explicit constexpr Sequence(
      const u64 seed
    ) noexcept
      : mState(seed)
    {}

    /**
     * [SplitMix64](https://doi.org/10.1145/2660193.2660195).
     */
    [[nodiscard]] constexpr u64 Next() noexcept
    {
      u64 z = mState += 0x9E3779B97F4A7C15ull;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      return z ^ (z >> 31);
    }

    /**
     * An integer in [low, high].
     */
    [[nodiscard]] constexpr int Between(
      const int low,
      const int high
    ) noexcept
    {
      return low + static_cast<int>(Next() % static_cast<u64>(high - low + 1));
    }

    /**
     * 128 bits, half the time long runs of equal ones, where carries travel and ties occur.
     */
    [[nodiscard]] constexpr u128 Pattern() noexcept
    {
      const u128 random = static_cast<u128>(Next()) << 64 | Next();
      const u64 kind = Next();
      const u128 run = (~u128{0} >> (kind >> 8 & 127)) & (~u128{0} << (kind >> 16 & 127));
      switch (kind & 7) {
      case 0:
        return run;
      case 1:
        return ~run;
      case 2:
        return run ^ (u128{1} << (kind >> 24 & 127));
      case 3:
        return run ^ (random & (random << 1) & (random << 2) & (random << 3) & (random << 5));
      default:
        return random;
      }
    }

  private:
    u64 mState;
  };

  // ---- Conversions to int32 ------------------------------------------------------------------------

  constexpr std::int32_t kIntegerIndefinite = INT_MIN;

  enum class IntegerRounding
  {
    Down,
    Up,
    NearestEven,
  };

  /**
   * A float to an integer as `frndint` and `fistp m32` store it: the integer indefinite outside int32's range.
   * @pre `bits` is not a NaN.
   */
  [[nodiscard]] constexpr std::int32_t ToInt32(
    const std::uint32_t bits,
    const IntegerRounding rounding
  ) noexcept
  {
    const bool negative = (bits >> 31) != 0;
    const int biased = static_cast<int>(bits >> 23 & 0xFF);
    const u64 significand = (bits & 0x7FFFFF) | (biased != 0 ? 0x800000 : 0);
    const int lsb = std::max(biased, 1) - 150;
    if (lsb > 8) { // 2^32 and more
      return kIntegerIndefinite;
    }
    u64 whole = 0;
    u64 rest = 0; // in units of 2^-32, cut to a last bit of 1 when it is not zero
    if (lsb >= 0) {
      whole = significand << lsb;
    } else if (lsb >= -32) {
      whole = significand >> -lsb;
      rest = (significand << (32 + lsb)) & 0xFFFFFFFF;
    } else {
      rest = significand != 0 ? 1 : 0;
    }
    constexpr u64 kHalf = u64{1} << 31;
    switch (rounding) {
    case IntegerRounding::Down:
      whole += negative && rest != 0 ? 1 : 0;
      break;
    case IntegerRounding::Up:
      whole += !negative && rest != 0 ? 1 : 0;
      break;
    case IntegerRounding::NearestEven:
      whole += rest > kHalf || (rest == kHalf && (whole & 1) != 0) ? 1 : 0;
      break;
    }
    if (whole > (negative ? u64{1} << 31 : (u64{1} << 31) - 1)) {
      return kIntegerIndefinite;
    }
    const auto value = static_cast<std::int64_t>(whole);
    return static_cast<std::int32_t>(negative ? -value : value);
  }

  // ---- The reference against known values -----------------------------------------------------------

  static_assert(Encode(Decode<2>(0x1.000001p0), kBinary32) == 0x3F800000);        // a tie, to even
  static_assert(Encode(Decode<2>(0x1.000003p0), kBinary32) == 0x3F800002);        // a tie, to even
  static_assert(Encode(Decode<2>(0x1.0000010000001p0), kBinary32) == 0x3F800001); // just above it
  static_assert(Encode(Decode<2>(0x1.ffffffp127), kBinary32) == 0x7F800000);      // the first to overflow
  static_assert(Encode(Decode<2>(0x1.fffffefffffffp127), kBinary32) == 0x7F7FFFFF);
  static_assert(Encode(Decode<2>(0x1p-150), kBinary32) == 0);
  static_assert(Encode(Decode<2>(-0x1.8p-149), kBinary32) == 0x80000002);
  static_assert(Encode(Decode<2>(0x1.fffffep-127), kBinary32) == 0x00800000); // the largest denormal's upper tie
  static_assert(Encode(QuotientWithSticky(Decode<4>(1.0), Decode<4>(3.0), 60), kBinary64) == 0x3FD5555555555555);
  static_assert(ToInt32(std::bit_cast<std::uint32_t>(2.5f), IntegerRounding::NearestEven) == 2);
  static_assert(ToInt32(std::bit_cast<std::uint32_t>(-0.25f), IntegerRounding::Down) == -1);
  static_assert(ToInt32(std::bit_cast<std::uint32_t>(-0x1p31f), IntegerRounding::Up) == INT_MIN);
} // namespace x87ref
