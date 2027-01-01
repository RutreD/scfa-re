// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

/**
 * Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/978): the bits of a NaN, equal on every
 * machine of a game.
 *
 * An operation without a result, such as infinity times 0, gives FFC00000 on x86 and x86-64 and 7FC00000 on ARM64. Sums
 * and comparisons do not see the difference. The checksum does, and so does a script that prints the number.
 *
 * So one rule holds on ARM64: **the engine holds every NaN with the opposite sign of a PC.** The processor's own
 * operations keep it without any code: what they make has that sign, a minus turns it on both, a sum or a copy keeps it
 * on both. Where a number leaves the engine's arithmetic (the checksum, a script, an order, a saved game, a server's
 * message, a file) NanToPc turns it, and NanFromPc turns it on its way in. On x86 and x86-64 all of this is nothing.
 *
 * What sets a sign itself breaks the rule, so the simulation takes Abs() from here and never std::fabs, and
 * kPositiveNaN instead of a NaN of the C++ library. `NanSign` in tests/platform looks for the others.
 *
 * The newer ARM processors can give the PC's sign themselves (FPCR.AH). Apple's M1 and M2 and most phones cannot, so
 * nothing here uses it: a game must not depend on the processor.
 */
namespace platform
{
#if SCFA_ARCH_ARM64
  inline constexpr bool kNanSignDiffers = true;
#else
  inline constexpr bool kNanSignDiffers = false;
#endif

  /**
   * What an operation without a result gives on x86 and x86-64.
   */
  inline constexpr std::uint32_t kInvalidOnPc = 0xFFC00000u;

  /**
   * The same as the engine holds it, for a function that has to give it itself.
   */
  inline constexpr double kInvalidResult =
    std::bit_cast<double>(kNanSignDiffers ? 0x7FF8000000000000u : 0xFFF8000000000000u);

  /**
   * The engine's own "no value": 7FC00000 on a PC. Use it instead of std::numeric_limits<float>::quiet_NaN().
   */
  inline constexpr float kPositiveNaN = std::bit_cast<float>(kNanSignDiffers ? 0xFFC00000u : 0x7FC00000u);

  template <typename Real>
  concept FloatOrDouble = std::is_same_v<Real, float> || std::is_same_v<Real, double>;

  /**
   * A number of the engine, as a PC holds it.
   *
   * GUARDED(sim-parity): a NaN that leaves the engine has the sign that a PC gives it.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/nan-and-zero.md#the-sign-of-a-nan
   * - **Differs:** an invalid operation gives a negative NaN on x86 and x86-64, a positive one on ARM64.
   * - **Right:** the PC's sign, in checksums, files, messages and scripts.
   * - **Use:** platform::NanToPc and NanFromPc at the edge; platform::Abs, SignBit, CopySign and kPositiveNaN inside.
   * - **Never:** std::fabs, std::signbit, std::copysign or quiet_NaN in the simulation.
   * - **Test:** NanSign.EachOperationOfTheEngineLeavesWithTheBitsOfAPc, NanSignSource.TheSimulationTakesNoSignByItself
   */
  template <FloatOrDouble Real>
  [[nodiscard]] constexpr Real NanToPc(
    const Real value
  ) noexcept
  {
    if constexpr (kNanSignDiffers) {
      if (value != value) [[unlikely]] {
        using Bits = std::conditional_t<sizeof(Real) == 4, std::uint32_t, std::uint64_t>;
        return std::bit_cast<Real>(std::bit_cast<Bits>(value) ^ (Bits{1} << (sizeof(Real) * 8 - 1)));
      }
    }
    return value;
  }

  /**
   * A number as a PC holds it, for the engine. The same turn, named for its direction.
   */
  template <FloatOrDouble Real>
  [[nodiscard]] constexpr Real NanFromPc(
    const Real value
  ) noexcept
  {
    return NanToPc(value);
  }

  /**
   * Whether each word of a `Type` is a float, so that all of them may be turned. A structure says so beside itself:
   * `template <> inline constexpr bool platform::kFloatsAlone<Type> = true;`. A whole number among them would lose
   * bits.
   */
  template <class Type>
  inline constexpr bool kFloatsAlone = false;
  template <>
  inline constexpr bool kFloatsAlone<float> = true;
  template <class Item, std::size_t kCount>
  inline constexpr bool kFloatsAlone<std::array<Item, kCount>> = kFloatsAlone<Item>;

  /**
   * Whether no word of a `Type` is a float, so that its bytes are the same on each machine. A structure says so beside
   * itself, as with kFloatsAlone. One that says neither holds both, and each of its fields goes by itself.
   */
  template <class Type>
  inline constexpr bool kNoFloats = false;

  /**
   * NanToPc for a float, or for each one of a structure that holds floats and nothing else.
   */
  template <typename Floats>
  [[nodiscard]] inline Floats NansToPc(
    const Floats& value
  ) noexcept
  {
    static_assert(kFloatsAlone<Floats>, "say beside the structure that it holds floats alone: platform::kFloatsAlone");
    static_assert(
      (std::is_same_v<Floats, float> || std::is_class_v<Floats>) && std::is_standard_layout_v<Floats> &&
      alignof(Floats) == alignof(float) && sizeof(Floats) % sizeof(float) == 0
    );
    if constexpr (kNanSignDiffers) {
      std::uint32_t words[sizeof(Floats) / sizeof(float)];
      std::memcpy(words, &value, sizeof(words));
      for (std::uint32_t& word : words) {
        word ^= (word & 0x7FFFFFFFu) > 0x7F800000u ? 0x80000000u : 0u;
      }
      Floats turned = value;
      std::memcpy(static_cast<void*>(&turned), words, sizeof(words));
      return turned;
    } else {
      return value;
    }
  }

  /**
   * NanFromPc for a float, or for each one of a structure that holds floats and nothing else.
   */
  template <typename Floats>
  [[nodiscard]] inline Floats NansFromPc(
    const Floats& value
  ) noexcept
  {
    return NansToPc(value);
  }

  /**
   * `-value` as the original game has it: `-0.0 - value`. A number gets the other sign, a NaN keeps its own.
   *
   * Use it where a product stands beside the minus. A plain `-` turns a NaN too, and which one is left to the compiler:
   * LLVM writes `-(a * b)` as `a * (-b)` on every processor, and on ARM64 it joins both into one `fnmul`, which turns
   * the product. So for an invalid product a PC and a Mac would differ, and either could differ from the original.
   *
   * The `__asm__` is no instruction. It hides that the zero is one, because a compiler that sees it makes a plain minus
   * of the subtraction. cmake/ScfaCheckNanSign.cmake looks for an `fnmul` in the simulation's machine code.
   *
   * GUARDED(sim-parity): a minus beside a product keeps the sign of a NaN.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/nan-and-zero.md#minus
   * - **Differs:** ARM64 joins both into one instruction that turns the sign of the product, x86 does not.
   * - **Right:** a NaN keeps its sign.
   * - **Use:** platform::Minus(a) * b
   * - **Never:** -a * b, or -(a * b)
   * - **Test:** NanSign.MinusTurnsEveryNumber, and cmake/ScfaCheckNanSign.cmake at each link
   */
  template <FloatOrDouble Real>
  [[nodiscard]] constexpr Real Minus(
    const Real value
  ) noexcept
  {
    Real zero = static_cast<Real>(-0.0);
    if !consteval {
#if SCFA_ARCH_ARM64
      __asm__("" : "+w"(zero));
#else
      __asm__("" : "+x"(zero));
#endif
    }
    return zero - value;
  }

  /**
   * A product that a plain `-` follows, in code that takes the result for numbers only, such as the software x87's fast
   * paths: `Fma(a, b, -Product(c * d))`.
   *
   * It costs nothing. On ARM64 the compiler no longer sees the product, so the minus becomes part of the sum (`fnmsub`,
   * which is a * b - c) and not of the product (`fnmul`): the same bits in as many instructions. Without it the check
   * of the machine code (cmake/ScfaCheckNanSign.cmake) could tell this minus from a wrong one only by the name of the
   * function, and that name is lost when the compiler copies a fast path into its caller, as it does with a recorded
   * profile.
   */
  template <FloatOrDouble Real>
  [[nodiscard, gnu::always_inline]] constexpr Real Product(
    Real value
  ) noexcept
  {
#if SCFA_ARCH_ARM64
    if !consteval {
      __asm__("" : "+w"(value));
    }
#endif
    return value;
  }

  /**
   * std::fabs for the engine. It makes a NaN positive on a PC, so on ARM64 it makes it negative.
   */
  template <FloatOrDouble Real>
  [[nodiscard]] constexpr Real Abs(
    const Real value
  ) noexcept
  {
    if constexpr (kNanSignDiffers) {
      if (value != value) [[unlikely]] {
        return -__builtin_elementwise_abs(value);
      }
    }
    return __builtin_elementwise_abs(value);
  }

  /**
   * std::signbit for the engine: whether a PC's number has the sign bit.
   */
  template <FloatOrDouble Real>
  [[nodiscard]] constexpr bool SignBit(
    const Real value
  ) noexcept
  {
    const bool set = __builtin_signbit(value) != 0;
    return kNanSignDiffers && value != value ? !set : set;
  }

  /**
   * std::copysign for the engine. A NaN's sign can thus decide the sign of a number.
   */
  template <FloatOrDouble Real>
  [[nodiscard]] constexpr Real CopySign(
    const Real size,
    const Real sign
  ) noexcept
  {
    if constexpr (kNanSignDiffers) {
      const Real positive = Abs(size);
      return SignBit(sign) ? -positive : positive;
    } else {
      return __builtin_elementwise_copysign(size, sign);
    }
  }

  /**
   * `result` of an addition, subtraction, multiplication or division of two numbers that a script holds, so as a PC
   * holds them: the first NaN among the two goes on, and without one the operation gave it.
   */
  [[nodiscard]] constexpr float ScriptResult(
    const float result,
    const float first,
    const float second
  ) noexcept
  {
    if constexpr (kNanSignDiffers) {
      if (result != result) [[unlikely]] {
        const float taken = first != first ? first : second != second ? second : std::bit_cast<float>(kInvalidOnPc);
        return std::bit_cast<float>(std::bit_cast<std::uint32_t>(taken) | 0x00400000u); // an operation makes it quiet
      }
    }
    return result;
  }
} // namespace platform
