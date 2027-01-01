// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the binary logarithm in a few double operations.
// A changed digit changes the bound the rounding decision relies on: run tools/x87-oracle/X87FastProof.cpp over
// every routine.
#pragma once

#include "legacy/math/x87/common/IntelConstants.h"
#include "legacy/math/x87/fast/Binary64.h"
#include "legacy/math/x87/fast/LogTable.h"

#include <bit>
#include <cstdint>
#include <type_traits>

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  /**
   * @brief (ln(1 + u) - u) / u^2, lowest order first, for the |u| <= 0.00777 the table leaves.
   *
   * Fitted for the least largest error of the logarithm, relative to it, over every interval of the table
   * ([Remez exchange](https://en.wikipedia.org/wiki/Remez_algorithm) at 95 digits).
   */
  struct alignas(
    kTableAlignment
  ) LogConstants
  {
    double store[4]; ///< Within 2^-41.4, for a result stored as a float.
    double ln2;
    double lg;   ///< lg e = 1 / ln 10.
    double log2; ///< log2 e = 1 / ln 2.
    double unused;
    double power[6]; ///< Within 2^-57.7, for a power's exponent.
  };
  inline constexpr LogConstants kLog = {
    {-0x1.fffffffd79e29p-2, 0x1.5555554fe494bp-2, -0x1.0003109cbcea2p-2, 0x1.99a0dee7fb31ep-3},
    0x1.62e42fefa39efp-1,
    0x1.bcb7b1526e50ep-2,
    0x1.71547652b82fep+0,
    0.0,
    {-0x1.0000000000011p-1,
     0x1.55555555555cap-2,
     -0x1.fffffff47a050p-3,
     0x1.999999863a023p-3,
     -0x1.555bd840751f1p-3,
     0x1.2499c3f8d81e9p-3}
  };
  static_assert(
    sizeof(kLog) == kTableAlignment,
    "Each kernel's constants must fill cache lines of their own (docs/development/X87_MATH.md, Compiler settings)"
  );

  /**
   * How exactly Ln() evaluates: enough for the result's own store, or for the exponent of a power.
   */
  enum class LogFor
  {
    Store,
    Power
  };

  /**
   * @brief ln(x) within 2^-41.3 for a store and 2^-49 for a power, relative, near x = 1 as well.
   *
   * After [Tang 1990](https://doi.org/10.1145/98267.98294): x = 2^e m, and with u = m inverse - 1 the result is
   * e ln 2 + ln(1 / inverse) + ln(1 + u).
   *
   * @pre x positive and normal in its own format, a float or a double.
   */
  template <LogFor kFor = LogFor::Store, class T>
  [[nodiscard, gnu::always_inline]] inline double Ln(
    const T x
  ) noexcept
  {
    static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>);
    using Word = std::conditional_t<sizeof(T) == 4, std::uint32_t, u64>;
    using Integer = std::make_signed_t<Word>;
    constexpr int kFractionBits = sizeof(T) == 4 ? 23 : 52;
    constexpr Word kStart =
      sizeof(T) == 4 ? static_cast<Word>((kLogStart >> 29) - (u64{1023 - 127} << 23)) : static_cast<Word>(kLogStart);

    const LogConstants* const k = Loaded(&kLog);
    const Word bits = std::bit_cast<Word>(x);
    const Word offset = bits - kStart;
    const LogEntry& entry = Loaded(kLogTable)[(offset >> (kFractionBits - 6)) & 63];
    const auto exponent = static_cast<double>(static_cast<Integer>(offset) >> kFractionBits);
    const double m = std::bit_cast<T>(bits - (offset & (~Word{0} << kFractionBits)));
    const double u = Fma(m, entry.inverse, -1.0);
    const double u2 = u * u;
    double p;
    if constexpr (kFor == LogFor::Store) {
      p = Fma(u2, Fma(k->store[3], u, k->store[2]), Fma(k->store[1], u, k->store[0]));
    } else {
      const double high = Fma(u2, Fma(k->power[5], u, k->power[4]), Fma(k->power[3], u, k->power[2]));
      p = Fma(u2, high, Fma(k->power[1], u, k->power[0]));
    }
    return Fma(exponent, k->ln2, entry.log) + Fma(u2, p, u);
  }
} // namespace fa::x87::fast
