// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87's transcendental routines behind one interface, the fast
// path beside the exact model, for the test that guards them (X87FastTests.cpp) and the tool that
// proves them (tools/x87-oracle/X87FastProof.cpp).
#pragma once

#include "legacy/math/X87Soft.h"
#include "legacy/math/x87/fast/AnglesAttempt.h"
#include "legacy/math/x87/fast/LogExpAttempt.h"
#include "legacy/math/x87/fast/TrigAttempt.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>

namespace x87check
{
  using Word = std::uint64_t;

  /**
   * The most operands a routine takes (the slerp blend) and the most results it stores.
   */
  constexpr std::size_t kMaxOperands = 11;
  using Operands = std::array<Word, kMaxOperands>; ///< Bit patterns, a float's in the low half.
  using Results = std::array<Word, 4>;

  template <class T>
  [[nodiscard]] constexpr T FromWord(
    const Word word
  ) noexcept
  {
    if constexpr (sizeof(T) == sizeof(float)) {
      return std::bit_cast<T>(static_cast<std::uint32_t>(word));
    } else {
      return std::bit_cast<T>(word);
    }
  }

  [[nodiscard]] constexpr Word ToWord(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(value);
  }

  [[nodiscard]] constexpr Word ToWord(
    const double value
  ) noexcept
  {
    return std::bit_cast<Word>(value);
  }

  /**
   * The ranges the game's operands come from, for the share of calls the fast path leaves undecided.
   */
  struct Range
  {
    double low;
    double high;
  };

  struct Routine
  {
    using Fast = bool (*)(const Operands&, Results&) noexcept;
    using Exact = void (*)(const Operands&, Results&) noexcept;

    const char* name;
    std::size_t operands;
    unsigned doubles;             ///< Bit i set: operand i is a double.
    Fast fast;                    ///< False when undecided.
    Fast withoutMargin;           ///< Decides every rounding: wrong on the hard cases.
    Fast decidesFarFromMidpoints; ///< The margins 64 times wider: false for every input near a midpoint.
    Exact engine;                 ///< The routine the engine calls.
    Exact exact;
    std::array<Range, kMaxOperands> game;
    unsigned undecidedPerMillion; ///< The budget over the game's ranges.
  };

  template <class R, class... Args>
  struct Signature
  {
    template <std::size_t... I>
    [[nodiscard]] static std::tuple<Args...> Unpack(
      const Operands& in,
      std::index_sequence<I...>
    ) noexcept
    {
      return {FromWord<Args>(in[I])...};
    }

    template <bool (*kFast)(Args..., R&) noexcept>
    static bool Fast(
      const Operands& in,
      Results& out
    ) noexcept
    {
      R result{};
      const bool decided = std::apply([&](const Args... args) {
        return kFast(args..., result);
      }, Unpack(in, std::index_sequence_for<Args...>{}));
      out = {ToWord(result)};
      return decided;
    }

    template <R (*kExact)(Args...) noexcept>
    static void Exact(
      const Operands& in,
      Results& out
    ) noexcept
    {
      out = {ToWord(std::apply(kExact, Unpack(in, std::index_sequence_for<Args...>{})))};
    }

    /**
     * The routine as the engine calls it, for operands and a result with the unit's NaNs (platform/NanSign.h).
     */
    template <R (*kEngine)(Args...) noexcept>
    static void Engine(
      const Operands& in,
      Results& out
    ) noexcept
    {
      const R result = std::apply([](const Args... args) {
        return kEngine(platform::NanFromPc(args)...);
      }, Unpack(in, std::index_sequence_for<Args...>{}));
      out = {ToWord(platform::NanToPc(result))};
    }

    static constexpr unsigned Doubles() noexcept
    {
      unsigned mask = 0;
      unsigned bit = 1;
      ((mask |= sizeof(Args) == sizeof(double) ? bit : 0, bit <<= 1), ...);
      return mask;
    }
  };

  template <class R, class... Args>
  Signature<R, Args...> SignatureOf(R (*)(Args...) noexcept);

  /**
   * The slerp blend's operands in order: q1[4], rhs[4], angle, oneMinusT, t.
   */
  template <class Blend>
  bool RunSlerp(
    const Operands& in,
    Results& out,
    Blend blend
  ) noexcept
  {
    float lanes[kMaxOperands];
    for (std::size_t i = 0; i < kMaxOperands; ++i) {
      lanes[i] = FromWord<float>(in[i]);
    }
    float result[4] = {};
    const bool decided = blend(result, lanes, lanes + 4, lanes[8], lanes[9], lanes[10]);
    for (std::size_t i = 0; i < 4; ++i) {
      out[i] = ToWord(result[i]);
    }
    return decided;
  }

  template <int kMarginScale>
  bool SlerpFast(
    const Operands& in,
    Results& out
  ) noexcept
  {
    return RunSlerp(in, out, [](auto... args) {
      return fa::x87::fast::SlerpSphericalBlend<kMarginScale>(args...);
    });
  }

  inline void SlerpEngine(
    const Operands& in,
    Results& out
  ) noexcept
  {
    Operands engine = in;
    for (std::size_t i = 0; i < kMaxOperands; ++i) {
      engine[i] = ToWord(platform::NanFromPc(FromWord<float>(in[i])));
    }
    (void)RunSlerp(engine, out, [](auto... args) {
      fa::x87::SlerpSphericalBlend(args...);
      return true;
    });
    for (std::size_t i = 0; i < 4; ++i) {
      out[i] = ToWord(platform::NanToPc(FromWord<float>(out[i])));
    }
  }

  inline void SlerpExact(
    const Operands& in,
    Results& out
  ) noexcept
  {
    (void)RunSlerp(in, out, [](auto... args) {
      fa::x87::testing::SlerpSphericalBlendExact(args...);
      return true;
    });
  }

  constexpr Range kAngle{-6.3, 6.3};
  constexpr Range kSmallAngle{-1.5, 1.5};
  constexpr Range kPosition{-1000.0, 1000.0};
  constexpr Range kUnit{-1.0, 1.0};
  constexpr Range kFraction{0.0, 1.0};
  constexpr Range kPositive{0.0001, 1.0e6};

#define SCFA_X87_ROUTINE(NAME, BUDGET, ...)                                                                            \
  Routine                                                                                                              \
  {                                                                                                                    \
    .name = #NAME, .operands = std::initializer_list<Range>{__VA_ARGS__}.size(),                                       \
    .doubles = decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::Doubles(),                                       \
    .fast = &decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::template Fast<&fa::x87::fast::NAME<1>>,            \
    .withoutMargin = &decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::template Fast<&fa::x87::fast::NAME<0>>,   \
    .decidesFarFromMidpoints =                                                                                         \
      &decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::template Fast<&fa::x87::fast::NAME<64>>,                 \
    .engine = &decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::template Engine<&fa::x87::NAME>,                 \
    .exact = &decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::template Exact<&fa::x87::testing::NAME##Exact>,   \
    .game = {__VA_ARGS__}, .undecidedPerMillion = BUDGET                                                               \
  }

  /**
   * Every routine with a fast path.
   */
  inline constexpr Routine kRoutines[] = {
    SCFA_X87_ROUTINE(Sinf, 5, kAngle),
    SCFA_X87_ROUTINE(Cosf, 5, kAngle),
    SCFA_X87_ROUTINE(Tanf, 1, kSmallAngle),
    SCFA_X87_ROUTINE(IntrinsicExp, 21, Range{-20.0, 20.0}),
    SCFA_X87_ROUTINE(IntrinsicLn, 37, kPositive),
    SCFA_X87_ROUTINE(IntrinsicLog10, 33, kPositive),
    SCFA_X87_ROUTINE(Acos, 3347, kUnit),
    SCFA_X87_ROUTINE(Asin, 3327, kUnit),
    SCFA_X87_ROUTINE(Acosf, 9, kUnit),
    SCFA_X87_ROUTINE(Asinf, 6, kUnit),
    SCFA_X87_ROUTINE(Atan2f, 33, kPosition, kPosition),
    SCFA_X87_ROUTINE(Pow, 44, Range{0.001, 100.0}, Range{-4.0, 4.0}),
    SCFA_X87_ROUTINE(IntrinsicLnQuotient, 34, kPositive, Range{1.5, 20.0}),
    SCFA_X87_ROUTINE(ScaledLnQuotient, 32, kPositive, kPositive, kAngle),
    SCFA_X87_ROUTINE(SinTimesCos, 7, kAngle, kSmallAngle),
    SCFA_X87_ROUTINE(CosTimesCos, 11, kAngle, kSmallAngle),
    SCFA_X87_ROUTINE(SinOfProductTimes, 5, kSmallAngle, kAngle, kPosition),
    SCFA_X87_ROUTINE(Atan2Plus, 1, kPosition, kPosition, kAngle),
    SCFA_X87_ROUTINE(Atan2Difference, 0, kPosition, kPosition, kPosition, kPosition),
    Routine{
      .name = "SlerpSphericalBlend",
      .operands = kMaxOperands,
      .doubles = 0,
      .fast = &SlerpFast<1>,
      .withoutMargin = &SlerpFast<0>,
      .decidesFarFromMidpoints = &SlerpFast<64>,
      .engine = &SlerpEngine,
      .exact = &SlerpExact,
      .game = {kUnit, kUnit, kUnit, kUnit, kUnit, kUnit, kUnit, kUnit, kSmallAngle, kFraction, kFraction},
      .undecidedPerMillion = 13
    },
  };

#undef SCFA_X87_ROUTINE

  [[nodiscard]] constexpr Word Mix(
    Word z
  ) noexcept
  {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }

  /**
   * Case `index` of the routine with every operand uniform over the game's range.
   */
  [[nodiscard]] inline Operands GameCase(
    const Routine& routine,
    const Word index
  ) noexcept
  {
    Operands in{};
    for (std::size_t i = 0; i < routine.operands; ++i) {
      const Word random = Mix((index * kMaxOperands + i + 1) * 0x9E3779B97F4A7C15ull);
      const Range range = routine.game[i];
      const double value = range.low + (range.high - range.low) * (static_cast<double>(random >> 11) * 0x1p-53);
      in[i] = (routine.doubles >> i & 1) != 0 ? ToWord(value) : ToWord(static_cast<float>(value));
    }
    return in;
  }
} // namespace x87check
